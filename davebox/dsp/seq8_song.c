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

/* Song lanes, further on. */
static void song_pa_remap(seq8_instance_t *inst, const song_edit_t *e);
static void song_pa_rest(seq8_instance_t *inst, song_pa_lane_t *l);
static int  song_pa_has_data(const song_t *s);
static void song_pa_play(seq8_instance_t *inst);
static void song_pa_rest_check(seq8_instance_t *inst);
static void song_pa_serialize(const seq8_instance_t *inst, FILE *fp);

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
    song_t *s = &inst->song;
    if (s->job_on && e->kind != SONG_EDIT_LENGTH) {
        if (e->kind == SONG_EDIT_DELETE && s->job_sec == e->at) {
            s->drop |= 1ull << s->job_row;    /* what it copied goes */
            s->job_on = 0;
            s->uq_err = SONG_UQ_BUSY;
            s->uq_seq++;
        } else {
            s->job_sec = (uint8_t)song_remap_index(s->job_sec, e);
        }
    }
    song_remap_loop(&inst->song, e);
    song_remap_run(&inst->song, e);
    song_ms_remap(inst, e);
    song_pa_remap(inst, e);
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
    if (s->sec[at].uniq) s->drop |= 1ull << (s->sec[at].uniq - 1);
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
    uint64_t drop = song_hid_mask(&inst->song) | inst->song.drop;
    if (inst->song.job_on) drop |= 1ull << inst->song.job_row;
    for (int i = 0; i < SONG_PA_LANES; i++) song_pa_rest(inst, &inst->song.pa[i]);
    memset(&inst->song, 0, sizeof(inst->song));
    inst->song.rev = rev;
    inst->song.drop = drop;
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

static void song_row_release(seq8_instance_t *inst, int h);

static void song_reset(seq8_instance_t *inst) {
    uint32_t rev = inst->song.rev;
    uint64_t rows = song_hid_mask(&inst->song) | inst->song.drop;
    if (inst->song.job_on) rows |= 1ull << inst->song.job_row;
    for (int h = 0; h < SONG_MAX_SECTIONS; h++)
        if ((rows >> h) & 1u) song_row_release(inst, h);
    memset(&inst->song, 0, sizeof(inst->song));
    inst->song.rev = rev + 1;
}

static int song_has_data(const seq8_instance_t *inst) {
    const song_t *s = &inst->song;
    int r;
    if (s->count || s->loop_set || s->ms_n || song_pa_has_data(s)) return 1;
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
static int song_cell_clip(const song_section_t *sc, int t);
static void song_rec_enter(seq8_instance_t *inst, int i);
static void song_rec_prepare(seq8_instance_t *inst);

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
    song_rec_enter(inst, i);
    s->cur = (uint8_t)i;
    s->sec_start = inst->global_tick - el_steps;
    s->enter = 0;
    s->edge = 0;
    for (t = 0; t < NUM_TRACKS; t++) {
        seq8_track_t *tr = &inst->tracks[t];
        /* A take mid-copy never gets here unfinished: song_rec_enter completed it. */
        const int clip = song_cell_clip(sc, t);
        if (tr->recording) {
            /* The take stays open. A note still held stays pending: it is one
             * note, in the clip it began in, closed when it is let go. */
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
    if (next < 0) { song_rec_prepare(inst); return; }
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
    if (s->run == SONG_RUNNING && !s->enter) song_pa_play(inst);
    if (s->swap) {
        s->swap = 0;
        if (s->run == SONG_RUNNING && !s->enter)
            song_enter(inst, s->cur, 1, inst->global_tick - s->sec_start);
    }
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

/* ---- unique sections --------------------------------------------------- */

/* The Session row a track plays in this section, or -1 for a silent cell. */
static int song_cell_row(const song_section_t *sc, int t) {
    if (sc->cell[t] == SONG_CELL_SILENT) return -1;
    return sc->cell[t] == SONG_CELL_FOLLOW ? sc->scene : sc->cell[t];
}

/* What the track plays in this section: its hidden row once unique. */
static int song_cell_clip(const song_section_t *sc, int t) {
    int row = song_cell_row(sc, t);
    if (row < 0) return -1;
    return sc->uniq ? CLIP_HID0 + sc->uniq - 1 : row;
}

/* A clip's length once unrolled to the section, in its own steps. */
static uint32_t song_unroll_steps(const clip_t *cl, uint32_t sec_ticks) {
    const uint32_t tps = cl->ticks_per_step ? cl->ticks_per_step : TICKS_PER_STEP;
    const uint32_t want = (sec_ticks + tps - 1) / tps;
    int any = 0;
    if (cl->playback_dir != 0) return cl->length;      /* non-forward: copied as it is */
    for (uint32_t i = 0; i < cl->note_count && !any; i++) any = cl->notes[i].active;
    /* An empty clip has nothing to repeat: it opens as long as it can be. */
    if (!any && want > SEQ_STEPS) return SEQ_STEPS;
    return want > cl->length ? want : cl->length;
}

/* The notes the unrolled clip will hold. */
static uint32_t song_unroll_notes(const clip_t *cl, uint32_t sec_ticks) {
    const uint32_t tps = cl->ticks_per_step ? cl->ticks_per_step : TICKS_PER_STEP;
    const uint32_t a = (uint32_t)cl->loop_start * tps, w = (uint32_t)cl->length * tps;
    const uint32_t end = song_unroll_steps(cl, sec_ticks) * tps;
    uint32_t n = 0;
    if (cl->playback_dir != 0 || !w) return cl->note_count;
    for (uint32_t i = 0; i < cl->note_count; i++) {
        const note_t *no = &cl->notes[i];
        if (!no->active || no->tick < a || no->tick >= a + w) continue;
        const uint8_t it = cl->step_iter[note_step(no->tick, cl->length, (uint16_t)tps)];
        for (uint32_t k = 0, nt = no->tick - a; nt < end; k++, nt += w)
            if (!it || (k % (it >> 4)) + 1 == (uint32_t)(it & 15)) n++;
    }
    return n;
}

/* The loop window repeated to the section's length and re-anchored at 0. Each
 * repeat is a real pass, so an Iter condition is decided here and goes. */
static void song_unroll_clip(seq8_instance_t *inst, clip_t *cl, uint32_t sec_ticks) {
    clip_t *o = &inst->song_scratch;
    const uint32_t tps = cl->ticks_per_step ? cl->ticks_per_step : TICKS_PER_STEP;
    const uint32_t steps = song_unroll_steps(cl, sec_ticks);
    uint32_t a, w, end, count = 0;
    if (cl->playback_dir != 0 || (steps == cl->length && cl->loop_start == 0)) return;
    memcpy(o, cl, sizeof *o);
    a = (uint32_t)o->loop_start * tps;
    w = (uint32_t)o->length * tps;
    end = steps * tps;
    if (!w) return;
    memset(cl->notes, 0, sizeof cl->notes);
    clip_clear_conds(cl);
    cl->length = (uint16_t)steps;
    cl->loop_start = 0;
    for (uint32_t k = 0; k * w < end; k++) {
        for (uint32_t i = 0; i < o->note_count && count < MAX_NOTES_PER_CLIP; i++) {
            const note_t *no = &o->notes[i];
            if (!no->active || no->tick < a || no->tick >= a + w) continue;
            const uint32_t nt = no->tick - a + k * w;
            if (nt >= end) continue;
            const uint16_t s0 = note_step(no->tick, o->length, (uint16_t)tps);
            const uint8_t it = o->step_iter[s0];
            if (it && (k % (it >> 4)) + 1 != (uint32_t)(it & 15)) continue;
            cl->notes[count] = *no;
            cl->notes[count].tick = nt;
            cl->notes[count].suppress_until_wrap = 0;
            {
                const uint16_t ns = note_step(nt, cl->length, (uint16_t)tps);
#define _SU(f) cl->f[ns] = o->f[s0];
                _SU(step_random) _SU(step_ratchet) _SU(step_xrev) _SU(step_xsemi) _SU(step_xstart) _SU(step_xlen)
#undef _SU
            }
            count++;
        }
    }
    cl->note_count = (uint16_t)count;
    clip_build_steps_from_notes(cl);
}

/* Aftertouch and automation repeat with the clip they follow. */
static uint32_t song_reps(const clip_t *src, uint32_t sec_ticks) {
    uint32_t steps = song_unroll_steps(src, sec_ticks);
    if (src->playback_dir != 0 || !src->length) return 1;
    return (steps + src->length - 1) / src->length;
}

static void song_unroll_at(at_auto_t *at, uint32_t a, uint32_t w, uint32_t reps, uint32_t end) {
    for (int l = 0; l < AT_MAX_LANES; l++) {
        uint16_t t0[AT_MAX_POINTS];
        uint8_t v0[AT_MAX_POINTS];
        uint32_t n0 = 0, n = 0;
        if (at->pitch[l] == AT_LANE_FREE) continue;
        for (uint32_t i = 0; i < at->count[l]; i++)
            if (at->ticks[l][i] >= a && at->ticks[l][i] < a + w) { t0[n0] = (uint16_t)(at->ticks[l][i] - a); v0[n0++] = at->vals[l][i]; }
        for (uint32_t k = 0; k < reps; k++)
            for (uint32_t i = 0; i < n0 && n < AT_MAX_POINTS; i++) {
                const uint32_t nt = t0[i] + k * w;
                if (nt >= end) continue;
                at->ticks[l][n] = (uint16_t)nt;
                at->vals[l][n++] = v0[i];
            }
        at->count[l] = (uint16_t)n;
    }
}

static void song_unroll_pa(seq8_instance_t *inst, int t, int c, uint32_t a, uint32_t w, uint32_t reps, uint32_t end) {
    pa_lock(inst);
    pa_write_begin(inst);
    for (int e = 0; e < PA_MAX_ENTRIES; e++) {
        pa_entry_t *pe = &inst->pa_entries[e];
        pa_point_t src[PA_ENTRY_POINTS];
        uint32_t n0 = 0, n = 0;
        if (!pe->used || pe->track != t || pe->clip != c) continue;
        if (pe->loop_len || pe->step_ticks) continue;          /* its own cycle: copied as it is */
        for (uint32_t i = 0; i < pe->count; i++)
            if (pe->points[i].tick >= a && pe->points[i].tick < a + w) {
                src[n0] = pe->points[i];
                src[n0++].tick = (uint16_t)(pe->points[i].tick - a);
            }
        for (uint32_t k = 0; k < reps; k++)
            for (uint32_t i = 0; i < n0 && n < PA_ENTRY_POINTS; i++) {
                const uint32_t nt = src[i].tick + k * w;
                if (nt >= end) continue;
                pe->points[n] = src[i];
                pe->points[n++].tick = (uint16_t)nt;
            }
        pe->count = (uint16_t)n;
    }
    pa_write_end(inst);
    pa_unlock(inst);
    pa_mark_dirty(inst);
}

/* Would this track fit, unrolled? 0 or a SONG_UQ_ reason. Nothing is changed. */
static int song_uniq_check_clip(const clip_t *cl, uint32_t sec_ticks) {
    if (song_unroll_steps(cl, sec_ticks) > SEQ_STEPS) return SONG_UQ_LENGTH;
    if (song_unroll_notes(cl, sec_ticks) > MAX_NOTES_PER_CLIP) return SONG_UQ_NOTES;
    return SONG_UQ_OK;
}

static int song_uniq_check(const seq8_instance_t *inst, const song_section_t *sc, uint32_t sec_ticks) {
    int need = 0, have = 0, err, e;
    for (e = 0; e < PA_MAX_ENTRIES; e++) if (!inst->pa_entries[e].used) have++;
    for (int t = 0; t < NUM_TRACKS; t++) {
        const seq8_track_t *tr = &inst->tracks[t];
        const int row = song_cell_row(sc, t);
        uint32_t reps;
        if (row < 0) continue;
        if (tr->pad_mode == PAD_MODE_DRUM && tr->drum_clips[row]) {
            for (int l = 0; l < DRUM_LANES; l++) {
                if (!dl_owned(tr->drum_clips[row], l)) continue;
                if ((err = song_uniq_check_clip(&dl_r(tr->drum_clips[row], l)->clip, sec_ticks))) return err;
            }
            reps = 1;
        } else if (tr->pad_mode == PAD_MODE_AUDIO) {
            reps = 1;
        } else {
            if ((err = song_uniq_check_clip(&tr->clips[row], sec_ticks))) return err;
            reps = song_reps(&tr->clips[row], sec_ticks);
        }
        {
            const at_auto_t *at = at_r(tr, row);
            for (int l = 0; l < AT_MAX_LANES; l++)
                if (at->pitch[l] != AT_LANE_FREE && (uint32_t)at->count[l] * reps > AT_MAX_POINTS) return SONG_UQ_POINTS;
        }
        for (e = 0; e < PA_MAX_ENTRIES; e++) {
            const pa_entry_t *pe = &inst->pa_entries[e];
            if (!pe->used || pe->track != t || pe->clip != row) continue;
            need++;
            if (!pe->loop_len && !pe->step_ticks && (uint32_t)pe->count * reps > PA_ENTRY_POINTS) return SONG_UQ_POINTS;
        }
    }
    return need > have ? SONG_UQ_AUTO : SONG_UQ_OK;
}

/* A row that is in RAM and nobody holds. -1: the feeder has not got there. */
static int song_free_row(const seq8_instance_t *inst) {
    const song_t *s = &inst->song;
    uint64_t busy = song_hid_mask(s) | s->drop;
    if (s->job_on) busy |= 1ull << s->job_row;
    const uint64_t free_rows = __atomic_load_n(&inst->hid_locked, __ATOMIC_ACQUIRE) & ~busy;
    for (int h = 0; h < SONG_MAX_SECTIONS; h++) if ((free_rows >> h) & 1u) return h;
    return -1;
}

static int song_uniq_start(seq8_instance_t *inst, int i) {
    song_t *s = &inst->song;
    int err, row;
    uint32_t bars;
    if (i < 0 || i >= s->count || s->sec[i].uniq) return 0;
    if (s->job_on) { s->uq_err = SONG_UQ_BUSY; s->uq_seq++; return 0; }
    bars = (uint32_t)song_section_bars(inst, i);
    err = song_uniq_check(inst, &s->sec[i], bars * 16u * TICKS_PER_STEP);
    if (!err && (row = song_free_row(inst)) < 0) err = SONG_UQ_PREPARING;
    if (err) { s->uq_err = (uint8_t)err; s->uq_seq++; return 0; }
    hid_row_ensure(inst, row);
    song_hid_rows_reset(inst, 1ull << row);
    s->uq_err = SONG_UQ_OK;
    s->job_on = 1;
    s->job_sec = (uint8_t)i;
    s->job_row = (uint8_t)row;
    s->job_t = 0;
    s->job_done = 0;
    s->job_bars = (uint16_t)bars;
    return 1;
}

/* One track's clip into the row. 0 = not yet (too few spare lanes this block). */
static int song_job_track(seq8_instance_t *inst, int t) {
    song_t *s = &inst->song;
    const song_section_t *sc = &s->sec[s->job_sec];
    seq8_track_t *tr = &inst->tracks[t];
    const int row = song_cell_row(sc, t), c = CLIP_HID0 + s->job_row;
    const uint32_t sec_ticks = (uint32_t)s->job_bars * 16u * TICKS_PER_STEP;
    uint32_t reps = 1, a = 0, w = 0, end = 0;
    if (row < 0) return 1;
    if (tr->pad_mode == PAD_MODE_DRUM && tr->drum_clips[row]) {
        drum_clip_t *src = tr->drum_clips[row], *dst = tr->drum_clips[c];
        uint32_t have = inst->lane_ring_head - inst->lane_ring_tail, want = 0;
        for (lane_blk_t *b = inst->lane_free; b && have < DRUM_LANES; b = b->free_next) have++;
        for (int l = 0; l < DRUM_LANES; l++) want += (uint32_t)dl_owned(src, l);
        if (have < want) return 0;
        if (!dst) {
            if (!(dst = dc_ring_take(inst))) return 0;
            __atomic_store_n(&tr->drum_clips[c], dst, __ATOMIC_RELEASE);
        }
        tr->clips[c] = tr->clips[row];
        for (int l = 0; l < DRUM_LANES; l++) {
            drum_lane_t *dl = drum_lane_copy_into(inst, dst, l, src, l, 1);
            if (dl && dl_owned(src, l)) {
                song_unroll_clip(inst, &dl->clip, sec_ticks);
                dl->clip.loop_cycle = 0;
            }
        }
    } else {
        tr->clips[c] = tr->clips[row];
        if (tr->pad_mode != PAD_MODE_AUDIO) {
            const clip_t *cl = &tr->clips[row];
            const uint32_t tps = cl->ticks_per_step ? cl->ticks_per_step : TICKS_PER_STEP;
            reps = song_reps(cl, sec_ticks);
            a = (uint32_t)cl->loop_start * tps;
            w = (uint32_t)cl->length * tps;
            end = song_unroll_steps(cl, sec_ticks) * tps;
            song_unroll_clip(inst, &tr->clips[c], sec_ticks);
        }
    }
    tr->clips[c].loop_cycle = 0;
    at_put(inst, tr, c, at_r(tr, row));
    pa_copy_clip(inst, t, row, t, c);
    if (tr->pad_mode == PAD_MODE_AUDIO) au_copy_clip(inst, t, row, t, c, 0);
    if (w && (reps > 1 || a)) {
        if (tr->clip_at_auto[c]) song_unroll_at(tr->clip_at_auto[c], a, w, reps, end);
        song_unroll_pa(inst, t, c, a, w, reps, end);
    }
    return 1;
}

/* A drum row's lanes go back on the free stack: the blocks are never freed,
 * because the save worker may be reading one. */
static void song_dc_release(seq8_instance_t *inst, drum_clip_t *dc) {
    for (int l = 0; l < DRUM_LANES; l++) {
        drum_lane_t *dl;
        lane_blk_t *b;
        if (!dl_owned(dc, l)) continue;
        dl = dc->lane_p[l];
        dc->real_mask &= ~(1u << l);
        __atomic_store_n(&dc->lane_p[l], &g_drum_empty[l], __ATOMIC_RELEASE);
        b = lane_blk_of(dl);
        b->free_next = inst->lane_free;
        inst->lane_free = b;
    }
}

static void song_row_release(seq8_instance_t *inst, int h) {
    const int c = CLIP_HID0 + h;
    for (int t = 0; t < NUM_TRACKS; t++) {
        seq8_track_t *tr = &inst->tracks[t];
        if (tr->active_clip == c) {
            silence_track_notes_v2(inst, tr);
            tr->clip_playing = 0;
            tr->will_relaunch = 0;
        }
        if (tr->queued_clip == c) tr->queued_clip = -1;
        pa_clear_track_clip(inst, t, c);
        if (tr->drum_clips[c]) song_dc_release(inst, tr->drum_clips[c]);
    }
    song_hid_rows_reset(inst, 1ull << h);
}

static void song_job_finish(seq8_instance_t *inst);

/* Once per audio block, on the SPI thread. */
static void song_job_step(seq8_instance_t *inst) {
    song_t *s = &inst->song;
    song_pa_rest_check(inst);
    if (s->drop) {
        for (int h = 0; h < SONG_MAX_SECTIONS; h++) {
            int held = 0;
            if (!((s->drop >> h) & 1u)) continue;
            if (inst->playing)
                for (int t = 0; t < NUM_TRACKS; t++)
                    if (inst->tracks[t].active_clip == CLIP_HID0 + h && inst->tracks[t].clip_playing) held = 1;
            if (held) continue;
            song_row_release(inst, h);
            s->drop &= ~(1ull << h);
        }
    }
    if (!s->job_on) return;
    while (s->job_t < NUM_TRACKS && ((s->job_done >> s->job_t) & 1u)) s->job_t++;
    if (s->job_t < NUM_TRACKS) {
        if (song_job_track(inst, s->job_t)) s->job_t++;
        return;
    }
    song_job_finish(inst);
}

static void song_job_finish(seq8_instance_t *inst) {
    song_t *s = &inst->song;
    s->sec[s->job_sec].bars = s->job_bars;
    s->sec[s->job_sec].uniq = (uint8_t)(s->job_row + 1);
    s->job_on = 0;
    s->uq_seq++;
    if (s->run == SONG_RUNNING && s->cur == s->job_sec) s->swap = 1;
    rui_touch(inst);
    song_commit(inst, NULL);
}

/* The whole job now, this block. 0: a drum track found too few spare lanes. */
static int song_job_run_all(seq8_instance_t *inst) {
    song_t *s = &inst->song;
    while (s->job_on) {
        while (s->job_t < NUM_TRACKS && ((s->job_done >> s->job_t) & 1u)) s->job_t++;
        if (s->job_t >= NUM_TRACKS) { song_job_finish(inst); break; }
        if (!song_job_track(inst, s->job_t)) return 0;
        s->job_t++;
    }
    return 1;
}

/* ---- recording across sections ------------------------------------------- */

static int song_any_recording(const seq8_instance_t *inst) {
    for (int t = 0; t < NUM_TRACKS; t++) if (inst->tracks[t].recording) return 1;
    return 0;
}

/* A take that cannot go on: closed as Record-off closes it. */
static void song_rec_stop(seq8_instance_t *inst, seq8_track_t *tr) {
    finalize_pending_notes(&tr->clips[tr->active_clip], tr);
    clip_clear_suppress(&tr->clips[tr->active_clip]);
    tr->recording = 0;
    tr->record_armed = 0;
    tr->recording_pending_page = 0;
    tr->recording_adaptive_arm = 0;
    inst->state_dirty = 1;
}

static void song_rec_refused(song_t *s, int err) {
    s->rec_err = (uint8_t)err;
    s->rec_seq++;
}

/* Record armed on track t while the song plays a linked section: the take must
 * go into that section's own copy. This track is copied now and moved onto it;
 * the others follow over the next blocks. 0: refused, nothing changed. */
static int song_rec_arm(seq8_instance_t *inst, int t) {
    song_t *s = &inst->song;
    seq8_track_t *tr = &inst->tracks[t];
    const song_section_t *sc;
    int c;
    if (s->run != SONG_RUNNING || s->enter || !inst->playing || s->cur >= s->count) return 1;
    sc = &s->sec[s->cur];
    if (sc->uniq || song_cell_row(sc, t) < 0) return 1;
    if (s->job_on && s->job_sec != s->cur && !song_job_run_all(inst)) {
        song_rec_refused(s, SONG_UQ_BUSY);
        return 0;
    }
    if (!s->job_on && !song_uniq_start(inst, s->cur)) { song_rec_refused(s, s->uq_err); return 0; }
    if (!((s->job_done >> t) & 1u)) {
        if (!song_job_track(inst, t)) { song_rec_refused(s, SONG_UQ_PREPARING); return 0; }
        s->job_done |= (uint8_t)(1u << t);
    }
    c = CLIP_HID0 + s->job_row;
    track_launch_at(inst, t, c, (inst->global_tick - s->sec_start) * (uint32_t)TICKS_PER_STEP
                                + inst->master_tick_in_step);
    (void)tr;
    return 1;
}

/* The next section a running song plays, or -1 at the end. */
static int song_next_index(const song_t *s) {
    int next = (s->loop_set && s->loop_on && s->cur == s->loop_b) ? s->loop_a : s->cur + 1;
    return next < s->count ? next : -1;
}

/* In the last bar of a section, with a take running: copy the next section so
 * the boundary has nothing left to do. */
static void song_rec_prepare(seq8_instance_t *inst) {
    song_t *s = &inst->song;
    int next, t, needed = 0;
    if (s->run != SONG_RUNNING || s->enter || s->job_on || !song_any_recording(inst)) return;
    if (inst->global_tick - s->sec_start + 16u < (uint32_t)song_section_bars(inst, s->cur) * 16u) return;
    if ((next = song_next_index(s)) < 0 || s->sec[next].uniq) return;
    for (t = 0; t < NUM_TRACKS; t++)
        if (inst->tracks[t].recording && song_cell_row(&s->sec[next], t) >= 0) needed = 1;
    (void)(needed && song_uniq_start(inst, next));   /* a refusal is reported at the boundary */
}

/* Entering section i with a take running: a recording track lands on the
 * section's own copy, made now if it is not ready. A section that cannot be
 * copied ends the take there. */
static void song_rec_enter(seq8_instance_t *inst, int i) {
    song_t *s = &inst->song;
    const song_section_t *sc;
    int t, needed = 0, ok = 1;
    if (s->run != SONG_RUNNING || i < 0 || i >= s->count || !song_any_recording(inst)) return;
    sc = &s->sec[i];
    if (sc->uniq) return;
    for (t = 0; t < NUM_TRACKS; t++)
        if (inst->tracks[t].recording && song_cell_row(sc, t) >= 0) needed = 1;
    if (!needed) return;
    if (s->job_on && s->job_sec != i) ok = song_job_run_all(inst);
    if (ok && !s->job_on) ok = song_uniq_start(inst, i);
    if (ok) ok = song_job_run_all(inst);
    if (ok && s->sec[i].uniq) return;
    song_rec_refused(s, s->uq_err ? s->uq_err : SONG_UQ_PREPARING);
    for (t = 0; t < NUM_TRACKS; t++)
        if (inst->tracks[t].recording && song_cell_row(sc, t) >= 0) song_rec_stop(inst, &inst->tracks[t]);
}

/* Back to the scene's clips; its row is released when nothing plays it. */
static void song_relink(seq8_instance_t *inst, int i) {
    song_t *s = &inst->song;
    if (i < 0 || i >= s->count || !s->sec[i].uniq) return;
    s->drop |= 1ull << (s->sec[i].uniq - 1);
    s->sec[i].uniq = 0;
    if (s->run == SONG_RUNNING && s->cur == i) s->swap = 1;
    rui_touch(inst);
    song_commit(inst, NULL);
}

/* The clip a track opens for editing. Stopped, it becomes the active clip. */
static void song_focus(seq8_instance_t *inst, int i, int t) {
    const song_t *s = &inst->song;
    seq8_track_t *tr;
    int clip;
    if (i < 0 || i >= s->count || t < 0 || t >= NUM_TRACKS || inst->playing) return;
    clip = song_cell_clip(&s->sec[i], t);
    if (clip < 0) return;
    tr = &inst->tracks[t];
    pa_switch_request(inst, t, (int)tr->active_clip, clip);
    tr->active_clip = (uint8_t)clip;
    tr->queued_clip = -1;
    pfx_sync_from_clip(tr);
    rui_touch(inst);
}

/* ---- song lanes -----------------------------------------------------------
 *
 * Automation of targets no track owns (master / send FX, a global macro's bus
 * legs), owned by the song and played only while it runs. A point sits at a
 * place in its section, so lanes move with their sections as recorded mutes
 * do. Played once per master step on the audio thread, through the same door
 * as clip lanes; the target goes back to its resting value when the song is
 * not playing. */

static uint32_t song_pa_key(int sec, uint32_t tick) { return (uint32_t)sec << 16 | tick; }

static int song_pa_holds(const seq8_instance_t *inst, int target) {
    if (target < 0) return 0;
    for (int i = 0; i < SONG_PA_LANES; i++)
        if (inst->song.pa[i].used && inst->song.pa[i].count && inst->song.pa[i].target == target) return 1;
    return 0;
}

static song_pa_lane_t *song_pa_find(song_t *s, int target) {
    for (int i = 0; i < SONG_PA_LANES; i++)
        if (s->pa[i].used && s->pa[i].target == target) return &s->pa[i];
    return NULL;
}

/* The first point at or after (sec, tick). */
static int song_pa_lower(const song_pa_lane_t *l, uint32_t k) {
    int lo = 0, hi = l->count;
    while (lo < hi) {
        int mid = (lo + hi) / 2;
        if (song_pa_key(l->pts[mid].sec, l->pts[mid].tick) < k) lo = mid + 1;
        else hi = mid;
    }
    return lo;
}

/* The lane's value at a place in the song: linear between two points of one
 * section, held after the last one, nothing before the first (*defined = 0). */
static uint16_t song_pa_eval(const song_pa_lane_t *l, int sec, uint32_t tick, int *defined) {
    const uint32_t k = song_pa_key(sec, tick);
    const int i = song_pa_lower(l, k + 1);       /* first point after k */
    *defined = 0;
    if (i == 0) return 0;
    const song_pa_pt_t *a = &l->pts[i - 1];
    *defined = 1;
    if (i >= l->count) return a->val;
    const song_pa_pt_t *b = &l->pts[i];
    if (a->sec != sec || b->sec != sec || b->tick <= a->tick) return a->val;
    return (uint16_t)(a->val + ((int32_t)b->val - (int32_t)a->val) * (int32_t)(tick - a->tick)
                                / (int32_t)(b->tick - a->tick));
}

/* Where the song is, in lane units. */
static uint32_t song_pa_tick_now(const seq8_instance_t *inst) {
    const song_t *s = &inst->song;
    const uint32_t el = inst->global_tick >= s->sec_start ? inst->global_tick - s->sec_start : 0;
    return el * (TICKS_PER_STEP / SONG_PA_TICK) + inst->master_tick_in_step / SONG_PA_TICK;
}

/* Audio thread, once per master step while the song runs. */
static void song_pa_play(seq8_instance_t *inst) {
    song_t *s = &inst->song;
    const uint32_t now = song_pa_tick_now(inst);
    for (int i = 0; i < SONG_PA_LANES; i++) {
        song_pa_lane_t *l = &s->pa[i];
        int def;
        if (!l->used || !l->count) continue;
        const uint16_t v = song_pa_eval(l, s->cur, now, &def);
        if (!def || (l->last_valid && l->last_sent == v)) continue;
        pa_emit_chain(inst, l->target, v);
        l->last_sent = v;
        l->last_valid = 1;
    }
}

/* A lane lets its target go: back to the value it rested at, if one is known. */
static void song_pa_rest(seq8_instance_t *inst, song_pa_lane_t *l) {
    if (!l->last_valid) return;
    l->last_valid = 0;
    if (l->target < PA_MAX_TARGETS && ((inst->pa_knob_valid >> l->target) & 1u))
        pa_emit_chain(inst, l->target, inst->pa_knob[l->target]);
}

/* Once per block: nothing the song set is left standing once it is not playing. */
static void song_pa_rest_check(seq8_instance_t *inst) {
    song_t *s = &inst->song;
    if (s->run == SONG_RUNNING && inst->playing) return;
    for (int i = 0; i < SONG_PA_LANES; i++) song_pa_rest(inst, &s->pa[i]);
}

static void song_pa_free(seq8_instance_t *inst, song_pa_lane_t *l) {
    song_pa_rest(inst, l);
    memset(l, 0, sizeof *l);
}

/* A point at (sec, tick): an existing one there takes the value. */
static int song_pa_put(seq8_instance_t *inst, int target, int sec, uint32_t tick, uint16_t val) {
    song_t *s = &inst->song;
    song_pa_lane_t *l;
    int i;
    if (target < 0 || sec < 0 || sec >= s->count || tick > 0xFFFFu) return 0;
    if (pa_owner_of(inst, target) >= 0) {
        inst->pa_owner_conflict = (uint8_t)(pa_owner_of(inst, target) + 1);
        return 0;
    }
    if (val > PA_VAL_MAX) val = PA_VAL_MAX;
    if (!(l = song_pa_find(s, target))) {
        for (i = 0; i < SONG_PA_LANES && s->pa[i].used; i++) {}
        if (i == SONG_PA_LANES) { inst->pa_store_full = PA_FULL_ENTRIES; return 0; }
        l = &s->pa[i];
        memset(l, 0, sizeof *l);
        l->target = (uint16_t)target;
        l->used = 1;
    }
    i = song_pa_lower(l, song_pa_key(sec, tick));
    if (i < l->count && l->pts[i].sec == sec && l->pts[i].tick == tick) {
        l->pts[i].val = val;
    } else {
        if (l->count >= SONG_PA_POINTS) { inst->pa_store_full = PA_FULL_POINTS; return 0; }
        memmove(&l->pts[i + 1], &l->pts[i], (size_t)(l->count - i) * sizeof l->pts[0]);
        l->pts[i].sec = (uint8_t)sec;
        l->pts[i].pad = 0;
        l->pts[i].tick = (uint16_t)tick;
        l->pts[i].val = val;
        __atomic_store_n(&l->count, (uint16_t)(l->count + 1), __ATOMIC_RELEASE);
    }
    inst->state_dirty = 1;
    return 1;
}

/* Lanes go with their sections; the points of a deleted section go with it. */
static void song_pa_remap(seq8_instance_t *inst, const song_edit_t *e) {
    song_t *s = &inst->song;
    if (e->kind == SONG_EDIT_LENGTH) return;
    for (int li = 0; li < SONG_PA_LANES; li++) {
        song_pa_lane_t *l = &s->pa[li];
        int n = 0;
        if (!l->used) continue;
        for (int i = 0; i < l->count; i++) {
            song_pa_pt_t p = l->pts[i];
            if (e->kind == SONG_EDIT_DELETE && p.sec == e->at) continue;
            p.sec = (uint8_t)song_remap_index(p.sec, e);
            l->pts[n++] = p;
        }
        l->count = (uint16_t)n;
        if (e->kind == SONG_EDIT_MOVE)               /* stable: same-place points keep their order */
            for (int i = 1; i < n; i++) {
                song_pa_pt_t p = l->pts[i];
                const uint32_t k = song_pa_key(p.sec, p.tick);
                int j = i;
                while (j > 0 && song_pa_key(l->pts[j - 1].sec, l->pts[j - 1].tick) > k) { l->pts[j] = l->pts[j - 1]; j--; }
                l->pts[j] = p;
            }
        if (!n) song_pa_free(inst, l);
    }
}

static int song_pa_has_data(const song_t *s) {
    for (int i = 0; i < SONG_PA_LANES; i++) if (s->pa[i].used && s->pa[i].count) return 1;
    return 0;
}

/* `"sgp":"<target>|sec:tick:val;…~<target>|…"`. Read once and bounded: the save
 * worker runs this against a live song. */
static void song_pa_serialize(const seq8_instance_t *inst, FILE *fp) {
    const song_t *s = &inst->song;
    int first = 1;
    if (!song_pa_has_data(s)) return;
    fputs(",\"sgp\":\"", fp);
    for (int li = 0; li < SONG_PA_LANES; li++) {
        const song_pa_lane_t *l = &s->pa[li];
        const int n = __atomic_load_n(&l->count, __ATOMIC_ACQUIRE);
        if (!l->used || n <= 0 || l->target >= PA_MAX_TARGETS) continue;
        fprintf(fp, "%s%.*s|", first ? "" : "~", PA_TARGET_LEN - 1, inst->pa_targets[l->target]);
        first = 0;
        for (int i = 0; i < n && i < SONG_PA_POINTS; i++)
            fprintf(fp, "%d:%d:%d;", l->pts[i].sec, l->pts[i].tick, l->pts[i].val);
    }
    fputc('"', fp);
}

static void song_pa_parse(seq8_instance_t *inst, const char *buf) {
    song_t *s = &inst->song;
    const char *p;
    char name[PA_TARGET_LEN];
    const uint8_t dirty = inst->state_dirty;     /* a load is not an edit */
    for (int i = 0; i < SONG_PA_LANES; i++) memset(&s->pa[i], 0, sizeof s->pa[i]);
    if (!json_str_value(buf, "sgp", &p)) return;
    while (*p && *p != '"') {
        int n = 0, target;
        while (*p && *p != '|' && *p != '"' && n < PA_TARGET_LEN - 1) name[n++] = *p++;
        name[n] = '\0';
        if (*p != '|') break;
        p++;
        target = pa_target_id(inst, name);
        while (*p && *p != '~' && *p != '"') {
            int sec = song_parse_num(&p), tick = -1, val = -1;
            if (*p == ':') { p++; tick = song_parse_num(&p); }
            if (*p == ':') { p++; val = song_parse_num(&p); }
            if (*p == ';') p++;
            if (target >= 0 && sec >= 0 && tick >= 0 && val >= 0) song_pa_put(inst, target, sec, (uint32_t)tick, (uint16_t)val);
            else if (sec < 0) break;
        }
        if (*p == '~') p++;
    }
    inst->state_dirty = dirty;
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
    if (!strncmp(key, "song_uniq", 9)) {
        song_uniq_start(inst, song_key_index(key + 9, 0, NULL));
        return 1;
    }
    if (!strncmp(key, "song_link", 9)) {
        song_relink(inst, song_key_index(key + 9, 0, NULL));
        return 1;
    }
    if (!strcmp(key, "song_focus")) {
        const char *p = val;
        i = song_parse_num(&p);
        while (*p == ' ') p++;
        song_focus(inst, i, song_parse_num(&p));
        return 1;
    }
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
    if (!strcmp(key, "song_pa_rec")) {
        /* "<target> <val>": a point where the song is now (the UI calls this
         * while the song plays with Record on) */
        char tg[PA_TARGET_LEN];
        int n = 0;
        const char *p = val;
        while (*p && *p != ' ' && n < PA_TARGET_LEN - 1) tg[n++] = *p++;
        tg[n] = '\0';
        while (*p == ' ') p++;
        if (s->run == SONG_RUNNING && !s->enter && inst->playing && s->cur < s->count)
            song_pa_put(inst, pa_target_id(inst, tg), s->cur, song_pa_tick_now(inst), (uint16_t)clamp_i(my_atoi(p), 0, PA_VAL_MAX));
        return 1;
    }
    if (!strcmp(key, "song_pa_set")) {
        /* "<target> <section> <tick> <val>" */
        char tg[PA_TARGET_LEN];
        int n = 0, sec, tick;
        const char *p = val;
        while (*p && *p != ' ' && n < PA_TARGET_LEN - 1) tg[n++] = *p++;
        tg[n] = '\0';
        while (*p == ' ') p++;
        sec = song_parse_num(&p); while (*p == ' ') p++;
        tick = song_parse_num(&p); while (*p == ' ') p++;
        if (sec >= 0 && tick >= 0)
            song_pa_put(inst, pa_target_id(inst, tg), sec, (uint32_t)tick, (uint16_t)clamp_i(my_atoi(p), 0, PA_VAL_MAX));
        return 1;
    }
    if (!strcmp(key, "song_pa_rest")) {
        /* "<target> <val> [1]": where a bus parameter rests (what the song
         * gives back when it stops). Without the 1 only a first value is kept. */
        char tg[PA_TARGET_LEN];
        int n = 0, id, v, move;
        const char *p = val;
        while (*p && *p != ' ' && n < PA_TARGET_LEN - 1) tg[n++] = *p++;
        tg[n] = '\0';
        while (*p == ' ') p++;
        v = clamp_i(song_parse_num(&p), 0, PA_VAL_MAX);
        while (*p == ' ') p++;
        move = *p == '1';
        id = pa_target_id(inst, tg);
        if (id < 0 || v < 0) return 1;
        if (!move && ((inst->pa_knob_valid >> id) & 1u)) return 1;
        if (((inst->pa_knob_valid >> id) & 1u) && inst->pa_knob[id] == (uint16_t)v) return 1;
        inst->pa_knob[id] = (uint16_t)v;
        inst->pa_knob_valid |= 1ull << id;
        pa_mark_dirty(inst);
        return 1;
    }
    if (!strcmp(key, "song_pa_del")) {
        song_pa_lane_t *l = song_pa_find(s, pa_target_lookup(inst, val));
        if (l) { song_pa_free(inst, l); song_commit(inst, NULL); }
        return 1;
    }
    if (!strcmp(key, "song_pa_clear")) {
        int any = 0;
        for (int li = 0; li < SONG_PA_LANES; li++)
            if (s->pa[li].used) { song_pa_free(inst, &s->pa[li]); any = 1; }
        if (any) song_commit(inst, NULL);
        return 1;
    }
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
        } else if (!s->sec[i].uniq && !(s->job_on && s->job_sec == i)) {   /* relink first */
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
        if (s->sec[i].uniq || (s->job_on && s->job_sec == i)) return 1;   /* relink first */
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
    if (!strcmp(key, "song_pa")) {
        /* "n|target,count;…": the song lanes */
        int lanes = 0, n;
        for (int li = 0; li < SONG_PA_LANES; li++) if (s->pa[li].used && s->pa[li].count) lanes++;
        n = snprintf(out, (size_t)out_len, "%d|", lanes);
        for (int li = 0; li < SONG_PA_LANES && n < out_len - 1; li++) {
            const song_pa_lane_t *l = &s->pa[li];
            if (!l->used || !l->count || l->target >= PA_MAX_TARGETS) continue;
            n += snprintf(out + n, (size_t)(out_len - n), "%s,%d;", inst->pa_targets[l->target], l->count);
        }
        return n < out_len ? n : out_len - 1;
    }
    if (!strcmp(key, "song_uniq_state")) {
        /* "busy err seq" */
        int n = snprintf(out, (size_t)out_len, "%d %d %u", s->job_on, s->uq_err, (unsigned)s->uq_seq);
        return n < out_len ? n : out_len - 1;
    }
    if (!strncmp(key, "song_clip_", 10)) {
        /* song_clip_<i>_<t>: the clip that track plays in that section, -1 silent */
        const char *q = key + 10;
        int i = song_parse_num(&q), t = -1, clip = -1;
        if (*q == '_') { q++; t = song_parse_num(&q); }
        if (i >= 0 && i < s->count && t >= 0 && t < NUM_TRACKS) clip = song_cell_clip(&s->sec[i], t);
        return snprintf(out, (size_t)out_len, "%d", clip);
    }
    if (!strcmp(key, "song_ms")) {
        /* "events full record rev rseq rerr": rev moves when playback changed a
         * mute; rseq moves when a take was refused or cut, rerr says why */
        int n = snprintf(out, (size_t)out_len, "%d %d %d %u %u %d", s->ms_n, s->ms_full, s->rec,
                         (unsigned)s->ms_rev, (unsigned)s->rec_seq, s->rec_err);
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
    song_pa_serialize(inst, fp);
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
