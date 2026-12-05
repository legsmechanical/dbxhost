/* seq8_song_lanes.c — song lanes: automation of targets no track owns (master
 * and send FX, a global macro's bus legs), owned by the song and played only
 * while it runs; their part of the state file, and a lane target read from a
 * key's value.
 * Part of seq8_song.c, in the seq8.c single translation unit; never compiled
 * on its own. */

/* ---- song lanes -----------------------------------------------------------
 *
 * Automation of targets no track owns (master / send FX, a global macro's bus
 * legs), owned by the song and played only while it runs. Played once per
 * master step on the audio thread, through the same door as clip lanes; the
 * target goes back to its resting value when the song is not playing. */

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

static int song_pa_lower(const song_pa_lane_t *l, uint32_t k) {
    int lo = 0, hi = l->count;
    while (lo < hi) {
        int mid = (lo + hi) / 2;
        if (l->pts[mid].tick < k) lo = mid + 1;
        else hi = mid;
    }
    return lo;
}

/* The lane's value at a tick: linear between points, held after the last,
 * nothing before the first (*defined = 0). */
static uint16_t song_pa_eval(const song_pa_lane_t *l, uint32_t tick, int *defined) {
    const int i = song_pa_lower(l, tick + 1);
    *defined = 0;
    if (i == 0) return 0;
    const song_pa_pt_t *a = &l->pts[i - 1];
    *defined = 1;
    if (i >= l->count) return a->val;
    const song_pa_pt_t *b = &l->pts[i];
    if (b->tick <= a->tick) return a->val;
    return (uint16_t)(a->val + ((int32_t)b->val - (int32_t)a->val) * (int64_t)(tick - a->tick)
                                / (int64_t)(b->tick - a->tick));
}

static uint32_t song_pa_tick_now(const seq8_instance_t *inst) {
    return song_pos(inst) * (TICKS_PER_STEP / SONG_PA_TICK) + inst->master_tick_in_step / SONG_PA_TICK;
}

static void song_pa_play(seq8_instance_t *inst, uint32_t pos) {
    song_t *s = &inst->song;
    const uint32_t now = pos * (TICKS_PER_STEP / SONG_PA_TICK);
    for (int i = 0; i < SONG_PA_LANES; i++) {
        song_pa_lane_t *l = &s->pa[i];
        int def;
        if (!l->used || !l->count) continue;
        const uint16_t v = song_pa_eval(l, now, &def);
        if (!def || (l->last_valid && l->last_sent == v)) continue;
        pa_emit_chain(inst, l->target, v);
        l->last_sent = v;
        l->last_valid = 1;
    }
}

static void song_pa_rest(seq8_instance_t *inst, song_pa_lane_t *l) {
    if (!l->last_valid) return;
    l->last_valid = 0;
    if (l->target < PA_MAX_TARGETS && ((inst->pa_knob_valid >> l->target) & 1u))
        pa_emit_chain(inst, l->target, inst->pa_knob[l->target]);
}

static void song_pa_rest_check(seq8_instance_t *inst) {
    song_t *s = &inst->song;
    if (s->run == SONG_RUNNING && inst->playing) return;
    for (int i = 0; i < SONG_PA_LANES; i++) song_pa_rest(inst, &s->pa[i]);
}

static void song_pa_free(seq8_instance_t *inst, song_pa_lane_t *l) {
    song_pa_rest(inst, l);
    memset(l, 0, sizeof *l);
}

static int song_pa_put(seq8_instance_t *inst, int target, uint32_t tick, uint16_t val) {
    song_t *s = &inst->song;
    song_pa_lane_t *l;
    int i;
    if (target < 0) return 0;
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
    i = song_pa_lower(l, tick);
    if (i < l->count && l->pts[i].tick == tick) {
        l->pts[i].val = val;
    } else {
        if (l->count >= SONG_PA_POINTS) { inst->pa_store_full = PA_FULL_POINTS; return 0; }
        memmove(&l->pts[i + 1], &l->pts[i], (size_t)(l->count - i) * sizeof l->pts[0]);
        l->pts[i].tick = tick;
        l->pts[i].val = val;
        l->pts[i].pad = 0;
        __atomic_store_n(&l->count, (uint16_t)(l->count + 1), __ATOMIC_RELEASE);
    }
    inst->state_dirty = 1;
    return 1;
}

/* Bars inserted or removed at step `at`: points move with the song. */
static void song_pa_shift(seq8_instance_t *inst, uint32_t at, int64_t by) {
    song_t *s = &inst->song;
    const uint32_t k = at * (TICKS_PER_STEP / SONG_PA_TICK);
    const int64_t kb = by * (TICKS_PER_STEP / SONG_PA_TICK);
    for (int li = 0; li < SONG_PA_LANES; li++) {
        song_pa_lane_t *l = &s->pa[li];
        int n = 0;
        if (!l->used) continue;
        for (int i = 0; i < l->count; i++) {
            song_pa_pt_t p = l->pts[i];
            if (kb < 0 && p.tick >= k && p.tick < k + (uint32_t)(-kb)) continue;
            if (p.tick >= k) p.tick = (uint32_t)((int64_t)p.tick + kb);
            l->pts[n++] = p;
        }
        l->count = (uint16_t)n;
        if (!n) song_pa_free(inst, l);
    }
}

static int song_pa_has_data(const song_t *s) {
    for (int i = 0; i < SONG_PA_LANES; i++) if (s->pa[i].used && s->pa[i].count) return 1;
    return 0;
}

/* `"sga":"<target>|tick:val;…~<target>|…"`. Read once and bounded: the save
 * worker runs this against a live song. (Saved as "sgp" before, the key a
 * composite's part rows also use: song_sgp_find tells an older file's two
 * apart by their text.) */
static void song_pa_serialize(const seq8_instance_t *inst, FILE *fp) {
    const song_t *s = &inst->song;
    int first = 1;
    if (!song_pa_has_data(s)) return;
    fputs(",\"sga\":\"", fp);
    for (int li = 0; li < SONG_PA_LANES; li++) {
        const song_pa_lane_t *l = &s->pa[li];
        const int n = __atomic_load_n(&l->count, __ATOMIC_ACQUIRE);
        if (!l->used || n <= 0 || l->target >= PA_MAX_TARGETS) continue;
        fprintf(fp, "%s%.*s|", first ? "" : "~", PA_TARGET_LEN - 1, inst->pa_targets[l->target]);
        first = 0;
        for (int i = 0; i < n && i < SONG_PA_POINTS; i++)
            fprintf(fp, "%u:%d;", (unsigned)l->pts[i].tick, l->pts[i].val);
    }
    fputc('"', fp);
}

/* "sgp" in a file: a composite's part rows ("n.n.…", digits and dots), or
 * — written by a build before "sga" — the song lanes (they hold a '|'). A
 * file may hold both under that one key. The value of the first "sgp" of
 * that kind, or NULL. */
static const char *song_sgp_find(const char *buf, int lanes) {
    static const char K[] = "\"sgp\":\"";
    for (const char *p = strstr(buf, K); p; p = strstr(p + 1, K)) {
        const char *v = p + sizeof K - 1, *e = v;
        int bar = 0;
        while (*e && *e != '"') bar |= *e++ == '|';
        if (bar == lanes) return v;
    }
    return NULL;
}
static void song_pa_parse(seq8_instance_t *inst, const char *buf) {
    song_t *s = &inst->song;
    const char *p;
    char name[PA_TARGET_LEN];
    const uint8_t dirty = inst->state_dirty;     /* a load is not an edit */
    for (int i = 0; i < SONG_PA_LANES; i++) memset(&s->pa[i], 0, sizeof s->pa[i]);
    if (!json_str_value(buf, "sga", &p) && !(p = song_sgp_find(buf, 1))) return;
    while (*p && *p != '"') {
        int n = 0, target;
        while (*p && *p != '|' && *p != '"' && n < PA_TARGET_LEN - 1) name[n++] = *p++;
        name[n] = '\0';
        if (*p != '|') break;
        p++;
        target = pa_target_id(inst, name);
        while (*p && *p != '~' && *p != '"') {
            int tick = song_parse_num(&p);
            const int val = song_parse_next(&p, ':');
            if (*p == ';') p++;
            if (target >= 0 && tick >= 0 && val >= 0) song_pa_put(inst, target, (uint32_t)tick, (uint16_t)val);
            else if (tick < 0) break;
        }
        if (*p == '~') p++;
    }
    inst->state_dirty = dirty;
}

static int song_lane_target(const char **pp, char *tg) {
    int n = 0;
    const char *p = *pp;
    while (*p && *p != ' ' && n < PA_TARGET_LEN - 1) tg[n++] = *p++;
    tg[n] = '\0';
    while (*p == ' ') p++;
    *pp = p;
    return n;
}
