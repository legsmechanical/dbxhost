/* seq8_song.c — the Song mode store: sections, scene lengths and the loop
 * range, their verbs, their readback and their section of the state file.
 * Part of the seq8.c single translation unit; never compiled on its own.
 *
 * Everything here runs on the SPI thread except song_parse (the load path) and
 * song_serialize (a save). No allocation, no file I/O, no logging. */

/* ---- THE ONE PLACE sections change position or length ------------------
 *
 * Insert, delete, move and a length change all end in song_commit, which calls
 * song_remap_after_edit. Anything stored by section index or on the song's
 * timeline must be moved THERE, so it cannot be left behind by one of the
 * four. The loop range and recorded mute/solo events are remapped today; song
 * lanes join them when they exist. */
typedef enum {
    SONG_EDIT_INSERT,    /* a section appeared at `at` */
    SONG_EDIT_DELETE,    /* the section at `at` is gone */
    SONG_EDIT_MOVE,      /* the section at `from` now sits at `at` */
    SONG_EDIT_LENGTH     /* the section at `at` changed length */
} song_edit_kind_t;

typedef struct {
    song_edit_kind_t kind;
    int at, from;
} song_edit_t;

/* The loop is a run of sections, so it keeps holding the same ones: a section
 * added inside it joins it, one removed leaves it, and a loop whose last
 * section is deleted is gone. */
static void song_remap_loop(song_t *s, const song_edit_t *e) {
    int a = s->loop_a, b = s->loop_b;
    if (!s->loop_set) return;
    switch (e->kind) {
    case SONG_EDIT_INSERT:
        if (e->at <= a) { a++; b++; }
        else if (e->at <= b) b++;
        break;
    case SONG_EDIT_DELETE:
        if (e->at < a) { a--; b--; }
        else if (e->at <= b) b--;
        if (b < a) { s->loop_set = 0; s->loop_on = 0; a = b = 0; }
        break;
    case SONG_EDIT_MOVE: {
        int member = e->from >= a && e->from <= b;
        if (member && a == b) { a = b = e->at; break; }
        if (e->from < a) { a--; b--; }
        else if (member) b--;
        if (member && e->at >= a && e->at <= b + 1) b++;   /* moved within it */
        else if (e->at <= a) { a++; b++; }
        else if (e->at <= b) b++;
        break;
    }
    case SONG_EDIT_LENGTH:
        break;           /* the range counts sections, not bars */
    }
    s->loop_a = (uint8_t)a;
    s->loop_b = (uint8_t)b;
}

/* The playing section and a waiting jump are indexes too. The playing section
 * deleted: whatever took its place plays from the next bar, and if nothing did
 * the song ends there. */
static int song_remap_index(int i, const song_edit_t *e) {
    switch (e->kind) {
    case SONG_EDIT_INSERT: return i >= e->at ? i + 1 : i;
    case SONG_EDIT_DELETE: return i > e->at ? i - 1 : i;
    case SONG_EDIT_MOVE:
        if (i == e->from) return e->at;
        if (i > e->from) i--;
        return i >= e->at ? i + 1 : i;
    case SONG_EDIT_LENGTH: break;
    }
    return i;
}

static void song_remap_run(song_t *s, const song_edit_t *e) {
    int cur = s->cur, jump = s->jump ? s->jump - 1 : -1;
    if (s->run == SONG_OFF || e->kind == SONG_EDIT_LENGTH) return;
    if (s->run == SONG_ENDED) {
        /* Nothing is playing it: the position moves with its section, and the
         * section that takes a deleted one's place carries on from there. */
        if (s->past) return;
        if (jump >= 0) {
            if (e->kind == SONG_EDIT_DELETE && jump == e->at) jump = -1;
            else jump = song_remap_index(jump, e);
        }
        if (e->kind == SONG_EDIT_DELETE && cur == e->at) {
            if (e->at >= s->count) { s->past = 1; s->resume = 0; jump = -1; }
            else cur = e->at;
        } else {
            cur = song_remap_index(cur, e);
        }
        s->cur = (uint8_t)cur;
        s->jump = (uint8_t)(jump + 1);
        return;
    }
    if (jump >= 0) {
        if (e->kind == SONG_EDIT_DELETE && jump == e->at) jump = -1;
        else jump = song_remap_index(jump, e);
    }
    if (e->kind == SONG_EDIT_DELETE && cur == e->at) {
        if (jump < 0) jump = e->at;      /* == count: the end */
        cur = e->at < s->count ? e->at : (s->count ? s->count - 1 : 0);
    } else {
        cur = song_remap_index(cur, e);
    }
    s->cur = (uint8_t)cur;
    s->jump = (uint8_t)(jump + 1);
}

/* ---- recorded mute and solo --------------------------------------------- */

static uint32_t song_ms_key(int sec, uint32_t step) { return (uint32_t)sec << 16 | step; }

/* The first event at or after (sec, step). */
static int song_ms_lower(const song_t *s, int sec, uint32_t step) {
    const uint32_t k = song_ms_key(sec, step > 0xFFFFu ? 0xFFFFu : step);
    int lo = 0, hi = s->ms_n;
    while (lo < hi) {
        int mid = (lo + hi) / 2;
        if (song_ms_key(s->ms[mid].sec, s->ms[mid].step) < k) lo = mid + 1;
        else hi = mid;
    }
    return lo;
}

/* The next one to play, after anything that moved the events. */
static void song_ms_reseek(seq8_instance_t *inst) {
    song_t *s = &inst->song;
    uint32_t el = inst->global_tick >= s->sec_start ? inst->global_tick - s->sec_start : 0;
    s->ms_cur = (uint16_t)song_ms_lower(s, s->cur, el + 1);
}

/* Events go with their section; those of a deleted section go with it. */
static void song_ms_remap(seq8_instance_t *inst, const song_edit_t *e) {
    song_t *s = &inst->song;
    int i, n = 0;
    if (!s->ms_n || e->kind == SONG_EDIT_LENGTH) return;
    for (i = 0; i < s->ms_n; i++) {
        song_ms_ev_t ev = s->ms[i];
        if (e->kind == SONG_EDIT_DELETE && ev.sec == e->at) continue;
        ev.sec = (uint8_t)song_remap_index(ev.sec, e);
        s->ms[n++] = ev;
    }
    s->ms_n = (uint16_t)n;
    s->ms_full = 0;
    if (e->kind == SONG_EDIT_MOVE) {
        /* stable: events on one step keep the order they were played in */
        for (i = 1; i < n; i++) {
            song_ms_ev_t ev = s->ms[i];
            uint32_t k = song_ms_key(ev.sec, ev.step);
            int j = i;
            while (j > 0 && song_ms_key(s->ms[j - 1].sec, s->ms[j - 1].step) > k) {
                s->ms[j] = s->ms[j - 1];
                j--;
            }
            s->ms[j] = ev;
        }
    }
    song_ms_reseek(inst);
}

static void song_remap_after_edit(seq8_instance_t *inst, const song_edit_t *e) {
    song_remap_loop(&inst->song, e);
    song_remap_run(&inst->song, e);
    song_ms_remap(inst, e);
    /* Song lanes are remapped here. */
}

static void song_commit(seq8_instance_t *inst, const song_edit_t *e) {
    if (e) song_remap_after_edit(inst, e);
    inst->song.rev++;
    inst->state_dirty = 1;
}

static void song_section_defaults(song_section_t *sc, int scene) {
    memset(sc, 0, sizeof(*sc));
    sc->scene = (uint8_t)scene;
    sc->reps = 1;
    memset(sc->cell, SONG_CELL_FOLLOW, sizeof(sc->cell));
}

/* Insert a copy of `src` so it sits at `at` (0..count). Refused at the cap. */
static int song_store_insert(seq8_instance_t *inst, int at, const song_section_t *src) {
    song_t *s = &inst->song;
    song_section_t copy;
    song_edit_t e;
    if (s->count >= SONG_MAX_SECTIONS || at < 0 || at > s->count) return 0;
    copy = *src;
    copy.uniq = 0;       /* a copy is linked: it owns no hidden row */
    memmove(&s->sec[at + 1], &s->sec[at], (size_t)(s->count - at) * sizeof(s->sec[0]));
    s->sec[at] = copy;
    s->count++;
    s->sel = (uint8_t)at;
    e.kind = SONG_EDIT_INSERT; e.at = at; e.from = -1;
    song_commit(inst, &e);
    return 1;
}

static int song_store_delete(seq8_instance_t *inst, int at) {
    song_t *s = &inst->song;
    song_edit_t e;
    if (at < 0 || at >= s->count) return 0;
    memmove(&s->sec[at], &s->sec[at + 1], (size_t)(s->count - at - 1) * sizeof(s->sec[0]));
    s->count--;
    memset(&s->sec[s->count], 0, sizeof(s->sec[0]));
    if (s->sel > at) s->sel--;
    if (s->count == 0) s->sel = 0;
    else if (s->sel >= s->count) s->sel = (uint8_t)(s->count - 1);
    e.kind = SONG_EDIT_DELETE; e.at = at; e.from = -1;
    song_commit(inst, &e);
    return 1;
}

/* Move `from` to just before the section now at `to` (0..count, count = the
 * end). Never changes the count, so it is allowed at the cap. */
static int song_store_move(seq8_instance_t *inst, int from, int to) {
    song_t *s = &inst->song;
    song_section_t moved;
    song_edit_t e;
    int at;
    if (from < 0 || from >= s->count || to < 0 || to > s->count) return 0;
    at = to > from ? to - 1 : to;
    if (at == from) { s->sel = (uint8_t)from; s->rev++; return 1; }
    moved = s->sec[from];
    memmove(&s->sec[from], &s->sec[from + 1], (size_t)(s->count - from - 1) * sizeof(s->sec[0]));
    memmove(&s->sec[at + 1], &s->sec[at], (size_t)(s->count - 1 - at) * sizeof(s->sec[0]));
    s->sec[at] = moved;
    s->sel = (uint8_t)at;
    e.kind = SONG_EDIT_MOVE; e.at = at; e.from = from;
    song_commit(inst, &e);
    return 1;
}

static void song_clear_all(seq8_instance_t *inst) {
    uint32_t rev = inst->song.rev;
    memset(&inst->song, 0, sizeof(inst->song));
    inst->song.rev = rev;
    song_commit(inst, NULL);
}

/* A project load or reset: nothing to save, only the mirror to refresh. */
/* Rows in mask back to empty clips, on every track. Costs only what the song
 * owned: a project without unique sections touches nothing. */
static void song_hid_rows_reset(seq8_instance_t *inst, uint64_t mask) {
    for (int h = 0; h < SONG_MAX_SECTIONS; h++) {
        if (!((mask >> h) & 1u)) continue;
        const int c = CLIP_HID0 + h;
        for (int t = 0; t < NUM_TRACKS; t++) {
            seq8_track_t *tr = &inst->tracks[t];
            clip_init(&tr->clips[c]);
            at_clear(tr, c);
            if (tr->drum_clips[c]) drum_lanes_init(tr->drum_clips[c]);
            au_clip_reset(inst, t, c);
            if (tr->active_clip == c) tr->active_clip = 0;
        }
    }
}

static void song_reset(seq8_instance_t *inst) {
    uint32_t rev = inst->song.rev;
    song_hid_rows_reset(inst, song_hid_mask(&inst->song));
    memset(&inst->song, 0, sizeof(inst->song));
    inst->song.rev = rev + 1;
}

static int song_has_data(const seq8_instance_t *inst) {
    const song_t *s = &inst->song;
    int r;
    if (s->count || s->loop_set || s->ms_n) return 1;
    for (r = 0; r < SONG_SCENES; r++) if (s->scene_bars[r]) return 1;
    return 0;
}

/* ---- length ------------------------------------------------------------ */

/* A scene's length when nobody set one: its longest sounding clip, rounded up
 * to bars. A scene with nothing in it is one bar. */
static int song_scene_auto_bars(const seq8_instance_t *inst, int r) {
    uint32_t longest = 0;
    int t;
    for (t = 0; t < NUM_TRACKS; t++) {
        uint32_t span = rs_clip_span(inst, t, r);
        if (span > longest) longest = span;
    }
    if (!longest) return 1;
    return (int)((longest + 16u * TICKS_PER_STEP - 1u) / (16u * TICKS_PER_STEP));
}

/* Only a scene a section uses is measured: this runs on every UI poll while
 * Song mode is open, and an unused scene's length is never shown. */
static int song_scene_bars_effective(const seq8_instance_t *inst, int r, uint32_t used) {
    if (inst->song.scene_bars[r]) return inst->song.scene_bars[r];
    return (used >> r) & 1u ? song_scene_auto_bars(inst, r) : 1;
}

static int song_parse_num(const char **pp) {
    const char *p = *pp;
    int v = 0, n = 0;
    while (*p >= '0' && *p <= '9' && n < 5) { v = v * 10 + (*p++ - '0'); n++; }
    *pp = p;
    return n ? v : -1;
}

/* ---- playback ---------------------------------------------------------- */

/* Defined further on, in the set_param and render files. */
static void follow_request_start(seq8_instance_t *inst, uint8_t kind);
static void follow_request_stop(seq8_instance_t *inst);
static void transport_restart(seq8_instance_t *inst);
static void track_launch_at(seq8_instance_t *inst, int t, int clip, uint32_t elapsed);

static int song_section_bars(const seq8_instance_t *inst, int i) {
    const song_section_t *sc = &inst->song.sec[i];
    if (sc->bars) return sc->bars;
    return song_scene_bars_effective(inst, sc->scene, 1u << sc->scene);
}

/* A change the song plays. Not an edit: nothing to save. */
static void song_ms_changed(seq8_instance_t *inst) {
    inst->song.ms_rev++;
    silence_muted_tracks(inst);
    rui_touch(inst);
}

/* Play what is due in section `sec` up to and including step `el`. */
static void song_ms_fire(seq8_instance_t *inst, int sec, uint32_t el) {
    song_t *s = &inst->song;
    int changed = 0;
    while (s->ms_cur < s->ms_n && s->ms[s->ms_cur].sec == sec && s->ms[s->ms_cur].step <= el) {
        uint8_t b = s->ms[s->ms_cur++].bits;
        int t = b >> 2, v = b & 1;
        uint8_t *to = (b & 2) ? &inst->solo[t] : &inst->mute[t];
        if (*to != v) { *to = (uint8_t)v; changed = 1; }
    }
    if (changed) song_ms_changed(inst);
}

/* Landing somewhere other than the next step in order (a start, jump, wrap or
 * resume): the state the recorded events leave at that point. */
static void song_ms_chase(seq8_instance_t *inst, int sec, uint32_t el) {
    song_t *s = &inst->song;
    uint8_t m = s->ms_base_mute, so = s->ms_base_solo;
    int i, idx, t, changed = 0;
    if (!s->ms_n) { s->ms_cur = 0; return; }
    idx = song_ms_lower(s, sec, el);
    for (i = 0; i < idx; i++) {
        uint8_t b = s->ms[i].bits, bit = (uint8_t)(1u << (b >> 2));
        uint8_t *to = (b & 2) ? &so : &m;
        *to = (b & 1) ? (uint8_t)(*to | bit) : (uint8_t)(*to & ~bit);
    }
    for (t = 0; t < NUM_TRACKS; t++) {
        uint8_t wm = (m >> t) & 1, ws = (so >> t) & 1;
        if (inst->mute[t] != wm) { inst->mute[t] = wm; changed = 1; }
        if (inst->solo[t] != ws) { inst->solo[t] = ws; changed = 1; }
    }
    s->ms_cur = (uint16_t)idx;
    if (changed) song_ms_changed(inst);
}

/* A hand is about to set this mute or solo. Call BEFORE the change: the first
 * event keeps the state it found. Lands on the nearest step of the section. */
static void song_ms_note(seq8_instance_t *inst, int t, int kind, int val) {
    song_t *s = &inst->song;
    uint32_t el, step, last;
    uint8_t bits;
    int i, armed = s->rec;
    if (s->run != SONG_RUNNING || s->enter || !inst->playing) return;
    if ((kind ? inst->solo[t] : inst->mute[t]) == (val ? 1 : 0)) return;
    for (i = 0; i < NUM_TRACKS && !armed; i++) armed = inst->tracks[i].recording;
    if (!armed) return;
    el = inst->global_tick >= s->sec_start ? inst->global_tick - s->sec_start : 0;
    step = el + (inst->master_tick_in_step >= TICKS_PER_STEP / 2 ? 1u : 0u);
    last = (uint32_t)song_section_bars(inst, s->cur) * 16u - 1u;
    if (step > last) step = last;
    bits = (uint8_t)(t << 2 | kind << 1 | (val ? 1 : 0));
    for (i = song_ms_lower(s, s->cur, step);
         i < s->ms_n && s->ms[i].sec == s->cur && s->ms[i].step == step; i++) {
        if ((s->ms[i].bits >> 1) == (bits >> 1)) {  /* the same track and kind: replaced */
            s->ms[i].bits = bits;
            inst->state_dirty = 1;
            return;
        }
    }
    if (s->ms_n >= SONG_MS_MAX) { s->ms_full = 1; return; }
    if (!s->ms_n) {
        int o;
        s->ms_base_mute = s->ms_base_solo = 0;
        for (o = 0; o < NUM_TRACKS; o++) {
            if (inst->mute[o]) s->ms_base_mute |= (uint8_t)(1u << o);
            if (inst->solo[o]) s->ms_base_solo |= (uint8_t)(1u << o);
        }
    }
    memmove(&s->ms[i + 1], &s->ms[i], (size_t)(s->ms_n - i) * sizeof(s->ms[0]));
    s->ms[i].step = (uint16_t)step;
    s->ms[i].sec = s->cur;
    s->ms[i].bits = bits;
    s->ms_n++;
    song_ms_reseek(inst);
    inst->state_dirty = 1;
}

/* Every track to its cell, from the top, on this tick. A cell on an empty clip
 * still launches: it plays nothing, and a step added to it is heard.
 * ring_over = the song got here by itself (the next section, a loop wrap): what
 * is sounding finishes its gate, also into a silent cell. Otherwise (a jump, a
 * start) it ends now. el_steps = how far into the section this lands (a rejoin);
 * the clips come in where they would be had the song never been left. */
static void song_enter(seq8_instance_t *inst, int i, int ring_over, uint32_t el_steps) {
    song_t *s = &inst->song;
    const song_section_t *sc = &s->sec[i];
    int t;
    s->cur = (uint8_t)i;
    s->sec_start = inst->global_tick - el_steps;
    s->enter = 0;
    s->edge = 0;
    for (t = 0; t < NUM_TRACKS; t++) {
        seq8_track_t *tr = &inst->tracks[t];
        int clip = sc->cell[t] == SONG_CELL_FOLLOW ? sc->scene : sc->cell[t];
        if (tr->recording) {
            /* The take stays open; what it holds is closed on the clip it
             * was played into. */
            finalize_pending_notes(&tr->clips[tr->active_clip], tr);
            clip_clear_suppress(&tr->clips[tr->active_clip]);
            memset(tr->drum_last_rec_step, 0xFF, sizeof(tr->drum_last_rec_step));
        }
        song_carry_hand_off(inst, tr);
        if (!ring_over) song_carry_silence(inst, tr);
        if (sc->cell[t] == SONG_CELL_SILENT) {
            tr->clip_playing       = 0;
            tr->will_relaunch      = 0;
            tr->queued_clip        = -1;
            tr->pending_page_stop  = 0;
            tr->step_dispatch_mask = 0;
            tr->next_early_mask    = 0;
            continue;
        }
        track_launch_at(inst, t, clip, el_steps * (uint32_t)TICKS_PER_STEP);
    }
}

/* The end of the song stops the transport. Following Move's clock the stop has
 * to travel through Move, so the tracks go quiet now and the transport edge
 * arrives when Move answers. */
static void song_end(seq8_instance_t *inst) {
    song_t *s = &inst->song;
    s->run = SONG_OFF;
    s->jump = 0;
    s->resume = 0;
    s->past = 0;
    s->enter = 0;
    s->edge = 0;
    if (!inst->clock_follow_on) { ext_transport_stop(inst); return; }
    if (inst->ext_transport_running) {
        int t;
        for (t = 0; t < NUM_TRACKS; t++) {
            seq8_track_t *tr = &inst->tracks[t];
            silence_track_notes_v2(inst, tr);
            if (tr->clip_playing) { tr->clip_playing = 0; tr->will_relaunch = 1; }
        }
    }
    follow_request_stop(inst);
}

/* A launch or stop by hand: the song lets go and the transport plays on. Its
 * position keeps counting, so it can be rejoined. Mute and solo never come
 * here. A song still waiting for Move's start has no position to keep. */
static void song_end_by_hand(seq8_instance_t *inst) {
    song_t *s = &inst->song;
    if (s->run == SONG_OFF) return;
    s->jump = 0;
    s->resume = 0;
    s->edge = 0;
    if (s->run == SONG_ENDED) return;
    s->enter = 0;
    s->past = 0;
    s->run = inst->playing ? SONG_ENDED : SONG_OFF;
}

/* Back on the song, on this bar line. A hand launch still waiting gives way. */
static void song_rejoin(seq8_instance_t *inst, int i, uint32_t el_steps) {
    song_t *s = &inst->song;
    int t;
    for (t = 0; t < NUM_TRACKS; t++) {
        inst->tracks[t].queued_clip = -1;
        inst->tracks[t].pending_page_stop = 0;
    }
    s->run = SONG_RUNNING;
    s->jump = 0;
    s->resume = 0;
    song_enter(inst, i, 0, el_steps);
    song_ms_chase(inst, i, el_steps);
}

/* The song's clock with nobody following it. Past the end it stays ended and
 * the transport keeps running: the hand that took over is still playing. */
static void song_tick_ended(seq8_instance_t *inst) {
    song_t *s = &inst->song;
    const uint32_t now = inst->global_tick;
    if (s->past) return;
    if (!s->count) { s->past = 1; s->resume = s->jump = 0; return; }
    if (now < s->sec_start) { s->run = SONG_OFF; s->resume = s->jump = s->edge = 0; return; }
    if (now % 16 != 0) {
        if (now % 16 == 15) s->edge = s->jump || s->resume;
        return;
    }
    s->edge = 0;
    if (s->jump) { song_rejoin(inst, s->jump - 1, 0); return; }
    if (now - s->sec_start >= (uint32_t)song_section_bars(inst, s->cur) * 16u) {
        int next = (s->loop_set && s->loop_on && s->cur == s->loop_b) ? s->loop_a : s->cur + 1;
        if (next >= s->count) { s->past = 1; s->resume = 0; return; }
        s->cur = (uint8_t)next;
        s->sec_start = now;
    }
    if (s->resume) song_rejoin(inst, s->cur, now - s->sec_start);
}

static void song_tick_move(seq8_instance_t *inst) {
    song_t *s = &inst->song;
    const uint32_t now = inst->global_tick;
    int next = -1, jumped = 0;
    if (s->run == SONG_ENDED) { song_tick_ended(inst); return; }
    if (!s->count) { song_end(inst); return; }
    if (s->enter || now < s->sec_start) {      /* first step, or the clock went back */
        song_enter(inst, s->cur < s->count ? s->cur : 0, 0, 0);
        song_ms_chase(inst, s->cur, 0);
        return;
    }
    if (now % 16 != 0) {
        /* The last step before a change plays nothing ahead of its tick. */
        if (now % 16 == 15)
            s->edge = s->jump || now + 1 - s->sec_start >= (uint32_t)song_section_bars(inst, s->cur) * 16u;
        return;
    }
    s->edge = 0;
    if (s->jump) {
        next = s->jump - 1;
        s->jump = 0;
        jumped = 1;
    } else if (now - s->sec_start >= (uint32_t)song_section_bars(inst, s->cur) * 16u) {
        next = (s->loop_set && s->loop_on && s->cur == s->loop_b) ? s->loop_a : s->cur + 1;
    }
    if (next < 0) return;
    if (next >= s->count) { song_end(inst); return; }
    if (!jumped && next == s->cur + 1) {
        /* in order: anything left past a shortened section's end lands now */
        song_ms_fire(inst, s->cur, 0xFFFFu);
        song_enter(inst, next, 1, 0);
    } else {
        song_enter(inst, next, !jumped, 0);
        song_ms_chase(inst, next, 0);
    }
}

/* Once per master step while the song runs, before the tracks play it. */
static void song_tick(seq8_instance_t *inst) {
    song_t *s = &inst->song;
    song_tick_move(inst);
    if (s->run == SONG_RUNNING && !s->enter)
        song_ms_fire(inst, s->cur, inst->global_tick - s->sec_start);
}

/* Play from a section. Playing already: back to bar 1 of the clock, so bars
 * stay on the master grid. */
static void song_play(seq8_instance_t *inst, int i) {
    song_t *s = &inst->song;
    if (i < 0 || i >= s->count) return;
    s->run = SONG_RUNNING;
    s->cur = (uint8_t)i;
    s->jump = 0;
    s->resume = 0;
    s->past = 0;
    s->edge = 0;
    s->enter = 1;
    s->sec_start = 0;
    {
        int t;
        for (t = 0; t < NUM_TRACKS; t++) inst->tracks[t].song_origin = 0;
    }
    /* a clip picked while stopped was for plain Play, not this section */
    if (!inst->playing) {
        int t;
        for (t = 0; t < NUM_TRACKS; t++) {
            inst->tracks[t].queued_clip = -1;
            inst->tracks[t].pending_page_stop = 0;
        }
    }
    if (inst->playing) transport_restart(inst);
    else if (inst->clock_follow_on) follow_request_start(inst, 1);
    else ext_transport_start(inst);
}

/* ---- verbs ------------------------------------------------------------- */

/* Digits, then the end of the string or `stop`. Returns the value or -1. */
static int song_key_index(const char *p, char stop, const char **end) {
    int v = 0, n = 0;
    while (*p >= '0' && *p <= '9' && n < 4) { v = v * 10 + (*p++ - '0'); n++; }
    if (!n || (*p && *p != stop)) return -1;
    if (end) *end = p;
    return v;
}

/* Consumes the whole song_ / scene_bars_ prefix: an unknown key is a no-op. */
static int song_set_param(seq8_instance_t *inst, const char *key, const char *val) {
    song_t *s = &inst->song;
    int i, v;

    if (!strncmp(key, "scene_bars_", 11)) {
        i = song_key_index(key + 11, 0, NULL);
        if (i < 0 || i >= SONG_SCENES) return 1;
        v = clamp_i(my_atoi(val), 0, SONG_MAX_BARS);
        if (s->scene_bars[i] != v) { s->scene_bars[i] = (uint16_t)v; song_commit(inst, NULL); }
        return 1;
    }
    if (!strcmp(key, "song_clear")) { song_clear_all(inst); return 1; }
    if (!strcmp(key, "song_play")) { song_play(inst, my_atoi(val)); return 1; }
    if (!strcmp(key, "song_jump")) {
        /* Lands on the next bar line (song_tick). The section is selected too. */
        v = my_atoi(val);
        if (v >= 0 && v < s->count) {
            /* A tap that raced the song's end is a plain selection. */
            if (s->run == SONG_RUNNING || (s->run == SONG_ENDED && !s->past)) {
                s->jump = (uint8_t)(v + 1);
                s->resume = 0;
            }
            if (s->sel != v) { s->sel = (uint8_t)v; s->rev++; }
        }
        return 1;
    }
    if (!strcmp(key, "song_rec")) { s->rec = val[0] == '1'; return 1; }
    if (!strcmp(key, "song_ms_clear")) {
        if (s->ms_n) {
            s->ms_n = s->ms_cur = 0;
            s->ms_base_mute = s->ms_base_solo = 0;
            song_commit(inst, NULL);
        }
        s->ms_full = 0;
        return 1;
    }
    if (!strcmp(key, "song_resume")) {
        /* val = the step tapped. The position may have moved on since it was
         * drawn: the tap still means "back to where the song is". Past the end
         * it is a plain selection. */
        v = my_atoi(val);
        if (s->run == SONG_ENDED && !s->past) {
            s->resume = 1;
            s->jump = 0;
            v = s->cur;
        }
        if (v >= 0 && v < s->count && s->sel != v) { s->sel = (uint8_t)v; s->rev++; }
        return 1;
    }
    if (!strcmp(key, "song_loop_clear")) {
        if (s->loop_set) {
            s->loop_set = s->loop_on = s->loop_a = s->loop_b = 0;
            song_commit(inst, NULL);
        }
        return 1;
    }
    if (!strcmp(key, "song_loop_on")) {
        v = val[0] == '1' && s->loop_set;
        if (s->loop_on != v) { s->loop_on = (uint8_t)v; song_commit(inst, NULL); }
        return 1;
    }
    if (!strcmp(key, "song_loop")) {
        /* "a b", inclusive. The on/off state is kept. */
        const char *p = val;
        int a = song_parse_num(&p), b = -1;
        while (*p == ' ') p++;
        b = song_parse_num(&p);
        if (a >= 0 && b >= a && b < s->count) {
            s->loop_set = 1;
            s->loop_a = (uint8_t)a;
            s->loop_b = (uint8_t)b;
            song_commit(inst, NULL);
        }
        return 1;
    }
    if (!strcmp(key, "song_sel")) {
        v = my_atoi(val);
        if (v >= 0 && v < s->count && v != s->sel) { s->sel = (uint8_t)v; s->rev++; }
        return 1;
    }
    if (!strncmp(key, "song_del", 8)) {
        song_store_delete(inst, song_key_index(key + 8, 0, NULL));
        return 1;
    }
    if (!strncmp(key, "song_ins", 8)) {
        /* val = the section to copy; the copy lands at the key's index */
        i = song_key_index(key + 8, 0, NULL);
        v = my_atoi(val);
        if (i >= 0 && v >= 0 && v < s->count) {
            song_section_t src = s->sec[v];
            song_store_insert(inst, i, &src);
        }
        return 1;
    }
    if (!strncmp(key, "song_mv", 7)) {
        i = song_key_index(key + 7, 0, NULL);
        if (i >= 0) song_store_move(inst, i, my_atoi(val));
        return 1;
    }
    if (!strncmp(key, "song_s", 6)) {
        /* Sets a section's scene; i == count appends, a hole is refused. */
        i = song_key_index(key + 6, 0, NULL);
        v = my_atoi(val);
        if (i < 0 || i > s->count || i >= SONG_MAX_SECTIONS || v < 0 || v >= SONG_SCENES) return 1;
        if (i == s->count) {
            song_section_t sc;
            uint8_t keep = s->sel;       /* filling slots does not move the selection */
            song_section_defaults(&sc, v);
            song_store_insert(inst, i, &sc);
            s->sel = keep;
        } else {
            s->sec[i].scene = (uint8_t)v;
            memset(s->sec[i].cell, SONG_CELL_FOLLOW, sizeof(s->sec[i].cell));
            song_commit(inst, NULL);
        }
        return 1;
    }
    if (!strncmp(key, "song_c", 6)) {
        const char *e = NULL;
        int t;
        i = song_key_index(key + 6, '_', &e);
        if (i < 0 || i >= s->count || !e || *e != '_') return 1;
        t = song_key_index(e + 1, 0, NULL);
        if (t < 0 || t >= SONG_TRACKS) return 1;
        if (val[0] == 'x') v = SONG_CELL_FOLLOW;
        else if (!strcmp(val, "-")) v = SONG_CELL_SILENT;
        else { v = my_atoi(val); if (v < 0 || v >= SONG_SCENES) return 1; }
        s->sec[i].cell[t] = (uint8_t)v;
        song_commit(inst, NULL);
        return 1;
    }
    if (!strncmp(key, "song_b", 6)) {
        song_edit_t e;
        i = song_key_index(key + 6, 0, NULL);
        if (i < 0 || i >= s->count) return 1;
        s->sec[i].bars = (uint16_t)clamp_i(my_atoi(val), 0, SONG_MAX_BARS);
        e.kind = SONG_EDIT_LENGTH; e.at = i; e.from = -1;
        song_commit(inst, &e);
        return 1;
    }
    return 1;
}

/* ---- readback ---------------------------------------------------------- */

static int song_write_section(const song_section_t *sc, char *out, int len) {
    int n = snprintf(out, (size_t)len, "%d:%d:%d:", sc->scene, sc->bars, sc->uniq), c;
    for (c = 0; c < SONG_TRACKS && n < len; c++) {
        if (sc->cell[c] == SONG_CELL_FOLLOW)
            n += snprintf(out + n, (size_t)(len - n), "x%s", c < SONG_TRACKS - 1 ? "." : "");
        else if (sc->cell[c] == SONG_CELL_SILENT)
            n += snprintf(out + n, (size_t)(len - n), "-%s", c < SONG_TRACKS - 1 ? "." : "");
        else
            n += snprintf(out + n, (size_t)(len - n), "%d%s", sc->cell[c], c < SONG_TRACKS - 1 ? "." : "");
    }
    return n;
}

/* song_digest = "rev count sel loopset loopon a b|e0.e1…e15", e = each scene's
 * effective length in bars. song_page_<p> = that page's sections. Returns -2
 * for a key that is not the song's. */
static int song_get_param(const seq8_instance_t *inst, const char *key, char *out, int out_len) {
    const song_t *s = &inst->song;
    if (!strcmp(key, "song_digest")) {
        int n = snprintf(out, (size_t)out_len, "%u %d %d %d %d %d %d|", (unsigned)s->rev, s->count,
                         s->sel, s->loop_set, s->loop_on, s->loop_a, s->loop_b), r;
        uint32_t used = 0;
        for (r = 0; r < s->count; r++) used |= 1u << s->sec[r].scene;
        for (r = 0; r < SONG_SCENES && n < out_len; r++)
            n += snprintf(out + n, (size_t)(out_len - n), "%d%s",
                          song_scene_bars_effective(inst, r, used), r < SONG_SCENES - 1 ? "." : "");
        return n < out_len ? n : out_len - 1;
    }
    if (!strncmp(key, "song_src_", 9)) {
        /* song_src_<t>_<c>: the Session row a hidden clip was made from. */
        const char *q = key + 9;
        int t = song_parse_num(&q), c = -1, row = 0;
        if (*q == '_') { q++; c = song_parse_num(&q); }
        if (t >= 0 && t < NUM_TRACKS && c >= CLIP_HID0 && c < CLIP_SLOTS)
            for (int i = 0; i < s->count; i++)
                if (s->sec[i].uniq == c - CLIP_HID0 + 1) {
                    const uint8_t cell = s->sec[i].cell[t];
                    row = cell < SONG_SCENES ? cell : s->sec[i].scene;
                    break;
                }
        return snprintf(out, (size_t)out_len, "%d", row);
    }
    if (!strcmp(key, "song_pos")) {
        /* "run section bar bars jump": the bar counts from 0, jump is -1 for
         * none. run: 0 off, 1 playing, 2 ended (the position is where it would
         * be), 3 ended with a resume waiting for the bar. */
        if (s->run == SONG_OFF || s->past || s->cur >= s->count)
            return snprintf(out, (size_t)out_len, "0 0 0 0 -1");
        {
            uint32_t el = inst->global_tick >= s->sec_start ? inst->global_tick - s->sec_start : 0;
            int code = s->run == SONG_RUNNING ? 1 : s->resume ? 3 : 2;
            int n = snprintf(out, (size_t)out_len, "%d %d %u %d %d", code, s->cur, (unsigned)(el / 16u),
                             song_section_bars(inst, s->cur), s->jump ? s->jump - 1 : -1);
            return n < out_len ? n : out_len - 1;
        }
    }
    if (!strcmp(key, "song_ms")) {
        /* "events full record rev"; rev moves when playback changed a mute */
        int n = snprintf(out, (size_t)out_len, "%d %d %d %u", s->ms_n, s->ms_full, s->rec,
                         (unsigned)s->ms_rev);
        return n < out_len ? n : out_len - 1;
    }
    if (!strncmp(key, "song_page_", 10)) {
        int p = song_key_index(key + 10, 0, NULL), n = 0, i;
        out[0] = '\0';
        if (p < 0 || p >= SONG_MAX_SECTIONS / SONG_PAGE_SECTIONS) return 0;
        for (i = p * SONG_PAGE_SECTIONS; i < (p + 1) * SONG_PAGE_SECTIONS && i < s->count; i++) {
            if (n + 48 >= out_len) break;
            n += song_write_section(&s->sec[i], out + n, out_len - n);
            out[n++] = ';';
            out[n] = '\0';
        }
        return n;
    }
    return -2;
}

/* ---- the state file ---------------------------------------------------- */

/* Writes nothing without song data, which is what keeps a project with no song
 * byte-identical to one saved before Song mode existed. */
static void song_serialize(const seq8_instance_t *inst, FILE *fp) {
    const song_t *s = &inst->song;
    char b[64];
    int i, last = -1;
    if (!song_has_data(inst)) return;
    fputs(",\"sgv\":1,\"sg\":\"", fp);
    /* Read once and bounded: the save worker runs this against a live song. */
    const int saved_count = __atomic_load_n(&s->count, __ATOMIC_RELAXED);
    for (i = 0; i < saved_count && i < SONG_MAX_SECTIONS; i++) {
        song_write_section(&s->sec[i], b, (int)sizeof(b));
        fprintf(fp, "%s%s", i ? ";" : "", b);
    }
    fputc('"', fp);
    for (i = 0; i < SONG_SCENES; i++) if (s->scene_bars[i]) last = i;
    if (last >= 0) {
        fputs(",\"scb\":\"", fp);
        for (i = 0; i <= last; i++) fprintf(fp, "%s%d", i ? "." : "", s->scene_bars[i]);
        fputc('"', fp);
    }
    if (s->loop_set)
        fprintf(fp, ",\"sgl\":\"%d:%d:%d\"", s->loop_on, s->loop_a, s->loop_b);
    {
        /* Read once and bounded, as the sections are. */
        const int ms_n = __atomic_load_n(&s->ms_n, __ATOMIC_RELAXED);
        if (ms_n > 0) {
            fprintf(fp, ",\"sgm\":\"%d.%d|", s->ms_base_mute, s->ms_base_solo);
            for (i = 0; i < ms_n && i < SONG_MS_MAX; i++)
                fprintf(fp, "%s%d:%d:%d", i ? ";" : "", s->ms[i].sec, s->ms[i].step, s->ms[i].bits);
            fputc('"', fp);
        }
    }
}

/* One "scene:bars:uniq:c0.c1…c7". Returns 0 on anything malformed. */
static int song_parse_section(const char **pp, song_section_t *sc) {
    const char *p = *pp;
    int scene, bars, uniq, c;
    scene = song_parse_num(&p); if (scene < 0 || scene >= SONG_SCENES || *p++ != ':') return 0;
    bars  = song_parse_num(&p); if (bars < 0 || *p++ != ':') return 0;
    uniq  = song_parse_num(&p); if (uniq < 0 || uniq > SONG_MAX_SECTIONS || *p++ != ':') return 0;
    song_section_defaults(sc, scene);
    sc->bars = (uint16_t)clamp_i(bars, 0, SONG_MAX_BARS);
    sc->uniq = (uint8_t)uniq;
    for (c = 0; c < SONG_TRACKS; c++) {
        if (*p == 'x') p++;
        else if (*p == '-') { p++; sc->cell[c] = SONG_CELL_SILENT; }
        else {
            int v = song_parse_num(&p);
            if (v < 0 || v >= SONG_SCENES) return 0;
            sc->cell[c] = (uint8_t)v;
        }
        if (c < SONG_TRACKS - 1 && *p++ != '.') return 0;
    }
    *pp = p;
    return 1;
}

static void song_parse(seq8_instance_t *inst, const char *buf) {
    song_t *s = &inst->song;
    const char *p;
    song_reset(inst);
    if (json_str_value(buf, "sg", &p)) {
        while (*p && *p != '"' && s->count < SONG_MAX_SECTIONS) {
            if (!song_parse_section(&p, &s->sec[s->count])) {
                memset(&s->sec[s->count], 0, sizeof(s->sec[0]));
                break;
            }
            /* A hidden row belongs to one section: a second claim is linked. */
            if (s->sec[s->count].uniq) {
                const uint64_t bit = 1ull << (s->sec[s->count].uniq - 1);
                if (song_hid_mask(s) & bit) s->sec[s->count].uniq = 0;
                else hid_row_ensure(inst, s->sec[s->count].uniq - 1);
            }
            s->count++;
            if (*p == ';') p++;
        }
    }
    if (json_str_value(buf, "scb", &p)) {
        int r;
        for (r = 0; r < SONG_SCENES && *p && *p != '"'; r++) {
            int v = song_parse_num(&p);
            if (v < 0) break;
            s->scene_bars[r] = (uint16_t)clamp_i(v, 0, SONG_MAX_BARS);
            if (*p == '.') p++;
        }
    }
    if (json_str_value(buf, "sgl", &p)) {
        int on = song_parse_num(&p), a = -1, b = -1;
        if (*p == ':') { p++; a = song_parse_num(&p); }
        if (*p == ':') { p++; b = song_parse_num(&p); }
        if (on >= 0 && a >= 0 && b >= a && b < s->count) {
            s->loop_set = 1;
            s->loop_on = on ? 1 : 0;
            s->loop_a = (uint8_t)a;
            s->loop_b = (uint8_t)b;
        }
    }
    if (json_str_value(buf, "sgm", &p)) {
        int bm = song_parse_num(&p), bs = -1;
        uint32_t prev = 0;
        if (*p == '.') { p++; bs = song_parse_num(&p); }
        if (bm >= 0 && bm <= 255 && bs >= 0 && bs <= 255 && *p == '|') {
            p++;
            s->ms_base_mute = (uint8_t)bm;
            s->ms_base_solo = (uint8_t)bs;
            while (*p && *p != '"' && s->ms_n < SONG_MS_MAX) {
                int sec = song_parse_num(&p), step = -1, bits = -1;
                uint32_t k;
                if (*p == ':') { p++; step = song_parse_num(&p); }
                if (*p == ':') { p++; bits = song_parse_num(&p); }
                if (sec < 0 || sec >= s->count || step < 0 || step > 0xFFFF ||
                    bits < 0 || bits >= NUM_TRACKS << 2) break;
                k = song_ms_key(sec, (uint32_t)step);
                if (k < prev) break;             /* the store relies on the order */
                prev = k;
                s->ms[s->ms_n].sec = (uint8_t)sec;
                s->ms[s->ms_n].step = (uint16_t)step;
                s->ms[s->ms_n].bits = (uint8_t)bits;
                s->ms_n++;
                if (*p == ';') p++;
            }
        }
    }
}
