/* seq8_song_mutes.c — the song's recorded mute / solo events: kept in step
 * order, fired and chased as the song plays, and recorded from a hand's
 * mute or solo while it runs.
 * Part of seq8_song.c, in the seq8.c single translation unit; never compiled
 * on its own. */

/* ---- mute / solo events --------------------------------------------- */

static int song_ms_lower(const song_t *s, uint32_t step) {
    int lo = 0, hi = s->ms_n;
    while (lo < hi) {
        int mid = (lo + hi) / 2;
        if (s->ms[mid].step < step) lo = mid + 1;
        else hi = mid;
    }
    return lo;
}

/* The song's step now. Unsigned wrap is the point: origin may be "before" 0. */
static uint32_t song_pos(const seq8_instance_t *inst) {
    return inst->global_tick - inst->song.origin;
}

static void song_ms_changed(seq8_instance_t *inst) {
    inst->song.ms_rev++;
    silence_muted_tracks(inst);
    rui_touch(inst);
}

/* Play what is due up to and including step pos. */
static void song_ms_fire(seq8_instance_t *inst, uint32_t pos) {
    song_t *s = &inst->song;
    int changed = 0;
    while (s->ms_cur < s->ms_n && s->ms[s->ms_cur].step <= pos) {
        uint8_t b = s->ms[s->ms_cur++].bits;
        int t = b >> 2, v = b & 1;
        uint8_t *to = (b & 2) ? &inst->solo[t] : &inst->mute[t];
        if (*to != v) { *to = (uint8_t)v; changed = 1; }
    }
    if (changed) song_ms_changed(inst);
}

/* Landing somewhere other than the next step in order: the state the recorded
 * events leave at pos (exclusive). */
static void song_ms_chase(seq8_instance_t *inst, uint32_t pos) {
    song_t *s = &inst->song;
    uint8_t m = s->ms_base_mute, so = s->ms_base_solo;
    int i, idx, t, changed = 0;
    if (!s->ms_n) { s->ms_cur = 0; return; }
    idx = song_ms_lower(s, pos);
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
 * event keeps the state it found. Lands on the nearest step. Recorded only
 * under song record (s->rec) — a track overdubbing in a region's editor
 * records none (Josh 2026-12-11: "let's leave mute record out for now"). */
static void song_ms_note(seq8_instance_t *inst, int t, int kind, int val) {
    song_t *s = &inst->song;
    uint32_t step;
    uint8_t bits;
    int i;
    if (!s->rec || s->run != SONG_RUNNING || s->enter || !inst->playing) return;
    if ((kind ? inst->solo[t] : inst->mute[t]) == (val ? 1 : 0)) return;
    step = song_pos(inst) + (inst->master_tick_in_step >= TICKS_PER_STEP / 2 ? 1u : 0u);
    bits = (uint8_t)(t << 2 | kind << 1 | (val ? 1 : 0));
    for (i = song_ms_lower(s, step); i < s->ms_n && s->ms[i].step == step; i++) {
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
    memset(&s->ms[i], 0, sizeof s->ms[i]);
    s->ms[i].step = step;
    s->ms[i].bits = bits;
    s->ms_n++;
    s->ms_cur = (uint16_t)song_ms_lower(s, song_pos(inst) + 1);
    inst->state_dirty = 1;
}
