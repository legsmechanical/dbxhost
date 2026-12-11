/* seq8_song_verbs.c — the song_ keys: the verb table (song_verbs), a handler
 * per key, the dispatch that answers each edit and owns its undo step
 * (song_set_param), and the readback (song_get_param).
 * Part of seq8_song.c, in the seq8.c single translation unit; never compiled
 * on its own. */

/* ---- verbs ------------------------------------------------------------- */

/* ---- the song_ verbs ------------------------------------------------------
 * One row per key (song_verbs, after the handlers): its handler and what the
 * dispatch (song_set_param) does around it. */
enum {
    SONG_V_UNDO     = 1u << 0,  /* an edit of the song screen: one undo step (song_ud_*) */
    SONG_V_BUILD    = 1u << 1,  /* that step rebuilds a region's content (Combine, Make unique):
                                 * the step's `build` */
    SONG_V_KEEP     = 1u << 2,  /* not an edit of the regions: a new region keeps growing
                                 * (sr_fresh survives it) */
    SONG_V_GROW     = 1u << 3,  /* a link: part of the step of the region its gesture is
                                 * making, when it lands in that region (song_ud_grows) */
    SONG_V_GROW_END = 1u << 4,  /* the end of that gesture: part of that step */
    SONG_V_SQ       = 1u << 6,  /* taken while a recording from Session runs or waits to be
                                 * written in (every other key: an edit answers BUSY, the
                                 * rest are ignored) */
    SONG_V_HISTORY  = 1u << 5,  /* Undo, Redo, dropping the step: run on their own, before
                                 * any step is taken or growth ended */
};
typedef int (*song_verb_fn)(seq8_instance_t *inst, const char *key, const char *val);
typedef struct {
    const char  *key;           /* matched exactly */
    uint8_t      flags;         /* SONG_V_* */
    song_verb_fn fn;
} song_verb_t;

/* A link into the region its gesture is still making: part of that step. */
static int song_ud_grows(const song_t *s, const song_verb_t *v, const char *val) {
    if (v->flags & SONG_V_GROW_END) return s->sr_fresh && s->ud[SONG_UD_UNDO].ok;
    if (!(v->flags & SONG_V_GROW) || !s->sr_fresh || !s->ud[SONG_UD_UNDO].ok) return 0;
    const int k = song_sr_at(s, (uint32_t)(my_atoi(val) < 0 ? 0 : my_atoi(val)));
    return k >= 0 && s->sr[k].id == s->sr_fresh;
}
/* Nothing being built: no job queued, no copy written out, no unique edit, no row held. */
static int song_ud_idle(const seq8_instance_t *inst) {
    const song_t *s = &inst->song;
    if (s->job_head != s->job_tail || s->ur.busy || s->fl.busy || s->uq.op || s->bk_on || s->tk) return 0;
    for (int t = 0; t < SONG_TRACKS; t++) if (s->hold[t] || s->rel_after[t] || inst->cv[t].run) return 0;
    return 1;
}
/* A refusal that more rows or memory would have let through. */
static int song_ud_room(int err) {
    return err == SONG_JOB_FULL || err == SONG_JOB_UFULL || err == SONG_JOB_NOROW || err == SONG_JOB_ROWS;
}
/* Do the kept undo / redo tables hold rows the song itself does not use? Only
 * then can dropping them make room: a step that holds no row of its own (the
 * edit before it linked, resized, or made a region unique whose rows are all
 * still in the song) took none, and stays. */
static int song_ud_holds_room(const seq8_instance_t *inst) {
    const song_t *s = &inst->song;
    for (int t = 0; t < SONG_TRACKS; t++) {
        const uint64_t used = s->prows[t] | s->hold[t] | song_rg_rows(s, t);
        if (s->ukeep[t] & ~used) return 1;
    }
    return 0;
}
/* ---- the verbs' handlers: one per song_ key (Insert and Remove share one,
 * as do Undo and Redo). Each returns its answer (SONG_ANS_*: the code its
 * branch of the dispatch always answered, or none) and song_set_param
 * answers it. */
static int songv_undo_drop(seq8_instance_t *inst, const char *key, const char *val) {
    /* the Undo button went to something else: the step and its rows go */
    song_ud_drop(inst);
    return SONG_ANS_NONE;
}
static int songv_undo(seq8_instance_t *inst, const char *key, const char *val) {
    /* answered at once, as an edit is. (song_ud_apply runs song_changed
     * itself: the rows the step stops keeping go only after it — song_ud_keep
     * — so it cannot hand that back as SONG_ANS_CHANGED) */
    return song_ud_apply(inst, key[5] == 'r');
}
static int songv_clear(seq8_instance_t *inst, const char *key, const char *val) {
    for (int i = 0; i < SONG_PA_LANES; i++) song_pa_rest(inst, &inst->song.pa[i]);
    song_reset(inst);       /* (moves rev itself: song_reset's own bump, kept) */
    return SONG_ANS_NONE | SONG_ANS_CHANGED;   /* (not answered: it never was) */
}
static int songv_link(seq8_instance_t *inst, const char *key, const char *val) {
    song_t *s = &inst->song;
    int a[6];
    int slot[SONG_TRACKS] = {0};
    song_nums(val, a, 4);
    if (a[0] < 0 || a[1] < 0 || a[1] >= NUM_TRACKS || a[2] < 0 || a[2] >= NUM_CLIPS) return SONG_JOB_EMPTY;
    if ((uint32_t)a[0] >= SONG_MAX_STEPS) return SONG_JOB_BARS;
    const int empty = !song_slot_has_content(inst, a[1], a[2]);
    if (empty && !(a[3] == 1 && song_sr_at(s, (uint32_t)a[0]) >= 0)) return SONG_JOB_EMPTY;
    {   /* another region than the one being made: that gesture is over */
        const int k = song_sr_at(s, (uint32_t)a[0]);
        if (k < 0 || s->sr[k].id != s->sr_fresh) s->sr_fresh = 0;
    }
    slot[a[1]] = a[2];
    return song_link_apply(inst, (uint32_t)a[0], (uint8_t)(1u << a[1]), slot, a[3] == 1 ? (uint8_t)(1u << a[1]) : 0);
}
static int songv_link_row(seq8_instance_t *inst, const char *key, const char *val) {
    song_t *s = &inst->song;
    int a[6];
    int slot[SONG_TRACKS];
    uint8_t mask = 0;
    song_nums(val, a, 2);
    if (a[0] < 0 || a[1] < 0 || a[1] >= NUM_CLIPS) return SONG_JOB_EMPTY;
    if ((uint32_t)a[0] >= SONG_MAX_STEPS) return SONG_JOB_BARS;
    for (int t = 0; t < SONG_TRACKS; t++) {
        slot[t] = a[1];
        if (song_slot_has_content(inst, t, a[1])) mask |= (uint8_t)(1u << t);
    }
    if (!mask) return SONG_JOB_EMPTY;
    {
        const int k = song_sr_at(s, (uint32_t)a[0]);
        if (k < 0 || s->sr[k].id != s->sr_fresh) s->sr_fresh = 0;
    }
    return song_link_apply(inst, (uint32_t)a[0], mask, slot, 0);
}
static int songv_link_done(seq8_instance_t *inst, const char *key, const char *val) {
    return SONG_ANS_NONE;     /* (sr_fresh cleared by the caller) */
}
static int songv_unique(seq8_instance_t *inst, const char *key, const char *val) {
    int a[6];
    /* "pos": Make unique — the linked region over step pos, every track a
     * copy of its own; answered once, when the copies are in */
    song_nums(val, a, 1);
    if (a[0] < 0) return SONG_JOB_OK;
    return song_uq_make(inst, (uint32_t)a[0]);
}
static int songv_color(seq8_instance_t *inst, const char *key, const char *val) {
    song_t *s = &inst->song;
    int a[6];
    /* "pos color": the region over step pos takes that step color (a pad
     * palette index, 0 the default for its kind); answered at once */
    song_nums(val, a, 2);
    if (a[0] >= 0 && a[1] >= 0 && a[1] <= 127) {
        const int k = song_sr_at(s, (uint32_t)a[0]);
        if (k >= 0 && s->sr[k].color != (uint8_t)a[1]) {
            song_sr_t x = s->sr[k];
            x.color = (uint8_t)a[1];
            song_sr_set(s, k, &x);
            return SONG_JOB_OK | SONG_ANS_CHANGED;
        }
    }
    return SONG_JOB_OK;
}
static int songv_split(seq8_instance_t *inst, const char *key, const char *val) {
    int a[6];
    /* "pos": the region over step pos split there (on the beat); a
     * linked region's second half linked, a unique one's unique. At its
     * start or end: nothing (answered) */
    song_nums(val, a, 1);
    if (a[0] < 0) return SONG_JOB_OK;
    return song_uq_split(inst, (uint32_t)a[0]);
}
static int songv_paste(seq8_instance_t *inst, const char *key, const char *val) {
    int a[6];
    /* "src at mode cut": the region starting at step src pasted at step
     * at; mode 0 overwrites what is there, 1 extends (ripple); cut 1:
     * the source goes, its gap left */
    song_nums(val, a, 4);
    if (a[0] < 0 || a[1] < 0 || a[2] < 0 || a[2] > 1 || a[3] < 0 || a[3] > 1) return SONG_JOB_OK;
    return song_paste_do(inst, (uint32_t)a[0], (uint32_t)a[1], a[2], a[3]);
}
static int songv_combine(seq8_instance_t *inst, const char *key, const char *val) {
    int a[6];
    /* "a b": the regions over steps a and b, and everything between,
     * made one unique region, baked; answered once, when it is in */
    song_nums(val, a, 2);
    if (a[0] < 0 || a[1] < 0) return SONG_JOB_MOVED;
    return song_combine(inst, (uint32_t)a[0], (uint32_t)a[1]);
}
static int songv_play(seq8_instance_t *inst, const char *key, const char *val) {
    song_play(inst, (uint32_t)(my_atoi(val) < 0 ? 0 : my_atoi(val)));
    return SONG_ANS_NONE;
}
static int songv_jump(seq8_instance_t *inst, const char *key, const char *val) {
    song_t *s = &inst->song;
    /* a held step's Play while the song plays: the jump waits for the
     * launch grid (Launch quantize; Now jumps now, as song_play) */
    const uint32_t to = (uint32_t)(my_atoi(val) < 0 ? 0 : my_atoi(val));
    if (inst->playing && s->run == SONG_RUNNING && !s->enter && inst->launch_quant > 0) { s->jump_on = 1; s->jump_to = to; }
    else song_play(inst, to);
    return SONG_ANS_NONE;
}
static int songv_back(seq8_instance_t *inst, const char *key, const char *val) {
    song_t *s = &inst->song;
    /* hold Note/Session + Play: every track back on the song, next step */
    if (s->run == SONG_RUNNING && s->off) s->back = 1;
    return SONG_ANS_NONE;
}
static int songv_blank(seq8_instance_t *inst, const char *key, const char *val) {
    song_t *s = &inst->song;
    int a[6];
    /* "start t": track t, with no clip in the unique region over step
     * `start`, gets an EMPTY clip of its own there, as long as the region
     * (Josh, 2026-12-02: the region clip editor opening on a track with no
     * clip, so an empty region can be filled); answered once it is in, as
     * a copy is. An Audio or Slicer track (its copy is never recorded
     * into): SONG_JOB_EMPTY. No region, a linked one, or a track already in
     * it: nothing (answered). */
    song_nums(val, a, 2);
    if (a[0] < 0 || a[1] < 0 || a[1] >= NUM_TRACKS) return SONG_JOB_OK;
    {
        const int k = song_sr_at(s, (uint32_t)a[0]);
        const int pm = inst->tracks[a[1]].pad_mode;
        if (k < 0 || !(s->sr[k].flags & SONG_SR_UNIQUE) || ((s->sr[k].tracks >> a[1]) & 1u)) return SONG_JOB_OK;
        if (pm == PAD_MODE_AUDIO || pm == PAD_MODE_SLICER) return SONG_JOB_EMPTY;
        int slot[SONG_TRACKS] = {0};
        const uint8_t m = (uint8_t)(1u << a[1]);
        return song_uq_assign(inst, k, m, slot, m, m);
    }
}
static int songv_new(seq8_instance_t *inst, const char *key, const char *val) {
    song_t *s = &inst->song;
    int a[6];
    /* "start len": an EMPTY unique region from step `start` (Josh,
     * 2026-12-02: "a way to create empty unique regions"), no track in it
     * yet — kept so (SONG_SR_KEEP) until deleted; tracks take copies into
     * it as into any unique region. Never past the next region or the
     * song's end. On a region, or no length: nothing (answered). A full
     * table (SONG_JOB_REGIONS), or no unique region left (SONG_JOB_UFULL). */
    song_nums(val, a, 2);
    if (a[0] < 0 || a[1] < 1 || (uint32_t)a[0] >= SONG_MAX_STEPS || song_sr_at(s, (uint32_t)a[0]) >= 0) return SONG_JOB_OK;
    if (s->sr_n >= SONG_SR_MAX) return SONG_JOB_REGIONS;
    if (song_uq_full(s, 1, 0)) return SONG_JOB_UFULL;
    {
        song_sr_t w;
        const int nk = song_sr_after(s, (uint32_t)a[0]);
        uint32_t room = (nk < s->sr_n ? s->sr[nk].start : SONG_MAX_STEPS) - (uint32_t)a[0];
        memset(&w, 0, sizeof w);
        w.start = (uint32_t)a[0];
        w.len = (uint32_t)a[1] < room ? (uint32_t)a[1] : room;
        w.id = song_sr_take_id(s);
        w.flags = SONG_SR_UNIQUE | SONG_SR_KEEP;
        song_sr_put(s, &w);
    }
    return SONG_JOB_OK | SONG_ANS_CHANGED;
}
static int songv_out(seq8_instance_t *inst, const char *key, const char *val) {
    song_t *s = &inst->song;
    int a[6];
    /* "pos t": track t out of the region over pos (a held step's region,
     * Josh 2026-12-02), the span found here so a screen a link behind
     * cannot clear the wrong steps. Silent there; a unique copy's row is
     * freed; a region left with no track goes (a kept one stays). A
     * region its hold is still making (sr_fresh) keeps growing, and
     * shrinks back to its longest clip left. Answered always. */
    song_nums(val, a, 2);
    const int k = a[0] < 0 || a[1] < 0 || a[1] >= SONG_TRACKS ? -1 : song_sr_at(s, (uint32_t)a[0]);
    if (k < 0 || !((s->sr[k].tracks >> a[1]) & 1u)) return SONG_JOB_OK;
    const int t = a[1];
    const uint32_t st = s->sr[k].start, en = st + s->sr[k].len;
    {
        const int e = song_split_err(inst, t, t + 1, st, en);
        if (e) return e;
    }
    (void)song_clear_range_track(inst, t, st, en);
    {
        song_sr_t x = s->sr[k];
        x.tracks &= (uint8_t)~(1u << t);
        x.lnk[t] = 0;
        song_sr_set(s, k, &x);
    }
    if (s->sr_fresh && s->sr[k].id == s->sr_fresh && s->sr[k].tracks) {
        uint32_t longest = 0;
        for (int u = 0; u < SONG_TRACKS; u++)
            if (((s->sr[k].tracks >> u) & 1u) && s->sr[k].lnk[u]) {
                const uint32_t n = song_content_steps(&inst->tracks[u], s->sr[k].lnk[u] - 1);
                if (n > longest) longest = n;
            }
        if (longest && longest < s->sr[k].len) {
            for (int u = 0; u < SONG_TRACKS; u++)
                if ((s->sr[k].tracks >> u) & 1u) (void)song_clear_range_track(inst, u, st + longest, en);
            song_sr_t x = s->sr[k];
            x.len = longest;
            song_sr_set(s, k, &x);
        }
    }
    song_recur(inst);
    return SONG_JOB_OK | SONG_ANS_CHANGED;
}
static int songv_clr(seq8_instance_t *inst, const char *key, const char *val) {
    int a[6];
    /* "-1 a b": clear steps [a, b) on every track, the regions cut as
     * their entries are, as a paste clears (a region across the range
     * splits, its second part a region of its own). Anything but -1 for
     * the track: nothing (answered). */
    song_nums(val, a, 3);
    if (a[0] != -1 || a[1] < 0 || a[2] <= a[1]) return SONG_JOB_OK;
    /* into a unique region: its parts written first */
    {
        const int u = song_uq_edit(inst, SONG_UQE_CLR, (uint32_t)a[1], (uint32_t)a[2], 0);
        if (u != SONG_ANS_PASS) return u;
    }
    {
        const int e = song_split_err(inst, 0, NUM_TRACKS, (uint32_t)a[1], (uint32_t)a[2]);
        if (e) return e;
    }
    song_sr_clear(inst, (uint32_t)a[1], (uint32_t)a[2]);
    song_recur(inst);
    return SONG_JOB_OK | SONG_ANS_CHANGED;
}
static int songv_len(seq8_instance_t *inst, const char *key, const char *val) {
    song_t *s = &inst->song;
    int a[6];
    /* "start len": the song-wide region covering step `start` lasts `len`
     * steps (at least one). Lengthening stops at the next region's start
     * (regions never overlap) and the song's end; anything else a track
     * holds in the new part makes way. Every entry of the region takes the
     * new length: a link loops to fill it, a copy plays as it loops. */
    song_nums(val, a, 2);
    if (a[0] < 0 || a[1] < 1) return SONG_JOB_OK;
    const int k = song_sr_at(s, (uint32_t)a[0]);
    if (k < 0) return SONG_JOB_OK;
    const song_sr_t *w = &s->sr[k];
    const uint32_t lim = (k + 1 < s->sr_n ? s->sr[k + 1].start : SONG_MAX_STEPS) - w->start;
    const uint32_t len = (uint32_t)a[1] < lim ? (uint32_t)a[1] : lim;
    const uint32_t end = w->start + w->len;
    if (len == w->len) return SONG_JOB_OK;
    if (len > w->len) {
        const int e = song_split_err_m(inst, w->tracks, end, w->start + len);
        if (e) return e;
        for (int t = 0; t < SONG_TRACKS; t++)
            if ((w->tracks >> t) & 1u) (void)song_clear_range_track(inst, t, end, w->start + len);
    }
    for (int t = 0; t < SONG_TRACKS; t++)
        for (int i = 0; i < s->rg_n[t]; i++)
            if (s->rg[t][i].id == w->id) {
                song_pl_t r = song_pl(s, t, i);
                r.len = len;
                song_rg_put(s, t, i, &r);
            }
    {
        song_sr_t x = *w;
        x.len = len;
        song_sr_set(s, k, &x);
    }
    song_recur(inst);
    return SONG_JOB_OK | SONG_ANS_CHANGED;
}
static int songv_ins(seq8_instance_t *inst, const char *key, const char *val) {
    song_t *s = &inst->song;
    int a[6];
    /* "-1 at n": insert / remove n steps at `at` on every track and the
     * song's own data. Anything but -1 for the track: nothing (answered). */
    song_nums(val, a, 3);
    if (a[0] != -1 || a[1] < 0 || a[2] < 1) return SONG_JOB_OK;
    if (key[5] == 'i' && (uint64_t)song_reach(s, (uint32_t)a[1]) + (uint32_t)a[2] > SONG_MAX_STEPS) return SONG_JOB_BARS;
    /* into a unique region: its parts written first */
    {
        const int u = song_uq_edit(inst, key[5] == 'i' ? SONG_UQE_INS : SONG_UQE_RM, (uint32_t)a[1],
                                   key[5] == 'i' ? (uint32_t)a[1] : (uint32_t)(a[1] + a[2]), (uint32_t)a[2]);
        if (u != SONG_ANS_PASS) return u;
    }
    {
        const int64_t by = key[5] == 'i' ? (int64_t)a[2] : -(int64_t)a[2];
        const int e = song_shift_err(inst, -1, (uint32_t)a[1], by);
        if (e || !song_shift(inst, -1, (uint32_t)a[1], by)) return e ? e : SONG_JOB_ROWS;
    }
    song_recur(inst);
    return SONG_JOB_OK | SONG_ANS_CHANGED;
}
static int songv_take(seq8_instance_t *inst, const char *key, const char *val) {
    song_take_launch(inst, val, 1);
    return SONG_ANS_NONE;
}
static int songv_au_bake(seq8_instance_t *inst, const char *key, const char *val) {
    song_t *s = &inst->song;
    s->bake_ok = (uint8_t)song_au_bake(inst, val);   /* 1: loading (song_bake_land answers) */
    s->bake_seq++;
    return SONG_ANS_NONE;
}
static int songv_aud(seq8_instance_t *inst, const char *key, const char *val) {
    song_t *s = &inst->song;
    int a[6];
    /* "a b": the region clip editor's loop, in place of the song loop;
     * anything else (or b <= a) ends it */
    a[0] = a[1] = -1;
    song_nums(val, a, 2);
    if (a[0] >= 0 && a[1] > a[0]) { s->aud = 1; s->aud_a = (uint32_t)a[0]; s->aud_b = (uint32_t)a[1]; }
    else { s->aud = 0; s->aud_a = s->aud_b = 0; }
    return SONG_ANS_NONE;
}
static int songv_edit(seq8_instance_t *inst, const char *key, const char *val) {
    song_t *s = &inst->song;
    int a[6];
    /* "t id": the region clip editor is open on track t's clip in region
     * id (stopped: that clip now); "t 0" (or nothing) closes it */
    a[0] = a[1] = 0;
    song_nums(val, a, 2);
    if (a[0] >= 0 && a[0] < NUM_TRACKS && a[1] > 0 && a[1] < 256) {
        s->ed_t = (uint8_t)a[0]; s->ed_id = (uint8_t)a[1];
        /* only with nothing playing: under a playing clip (the song off,
         * clips running) the clip would switch under it */
        if (s->run == SONG_OFF && !inst->playing) song_ed_focus(inst);
    }
    else song_ed_close(inst);
    return SONG_ANS_NONE;
}
static int songv_rec(seq8_instance_t *inst, const char *key, const char *val) {
    song_t *s = &inst->song;
    s->rec = val[0] == '1';
    return SONG_ANS_NONE;
}
static int songv_pa_rec(seq8_instance_t *inst, const char *key, const char *val) {
    song_t *s = &inst->song;
    /* "<target> <val>": a point where the song is now */
    char tg[PA_TARGET_LEN];
    const char *p = val;
    song_lane_target(&p, tg);
    if (s->run == SONG_RUNNING && !s->enter && inst->playing)
        song_pa_put(inst, pa_target_id(inst, tg), song_pa_tick_now(inst), (uint16_t)clamp_i(my_atoi(p), 0, PA_VAL_MAX));
    return SONG_ANS_NONE;
}
static int songv_pa_set(seq8_instance_t *inst, const char *key, const char *val) {
    int a[6];
    /* "<target> <tick> <val>" */
    char tg[PA_TARGET_LEN];
    const char *p = val;
    song_lane_target(&p, tg);
    song_nums(p, a, 2);
    if (a[0] >= 0 && a[1] >= 0)
        song_pa_put(inst, pa_target_id(inst, tg), (uint32_t)a[0], (uint16_t)clamp_i(a[1], 0, PA_VAL_MAX));
    return SONG_ANS_NONE;
}
static int songv_pa_rest(seq8_instance_t *inst, const char *key, const char *val) {
    /* "<target> <val> [1]": where a bus parameter rests (what the song
     * gives back when it stops). Without the 1 only a first value is kept. */
    char tg[PA_TARGET_LEN];
    int id, v, move;
    const char *p = val;
    song_lane_target(&p, tg);
    v = clamp_i(song_parse_num(&p), 0, PA_VAL_MAX);
    while (*p == ' ') p++;
    move = *p == '1';
    id = pa_target_id(inst, tg);
    if (id < 0 || v < 0) return SONG_ANS_NONE;
    if (!move && ((inst->pa_knob_valid >> id) & 1u)) return SONG_ANS_NONE;
    if (((inst->pa_knob_valid >> id) & 1u) && inst->pa_knob[id] == (uint16_t)v) return SONG_ANS_NONE;
    inst->pa_knob[id] = (uint16_t)v;
    inst->pa_knob_valid |= 1ull << id;
    pa_mark_dirty(inst);
    return SONG_ANS_NONE;
}
static int songv_pa_del(seq8_instance_t *inst, const char *key, const char *val) {
    song_t *s = &inst->song;
    song_pa_lane_t *l = song_pa_find(s, pa_target_lookup(inst, val));
    if (l) { song_pa_free(inst, l); return SONG_ANS_NONE | SONG_ANS_CHANGED; }
    return SONG_ANS_NONE;
}
static int songv_pa_clear(seq8_instance_t *inst, const char *key, const char *val) {
    song_t *s = &inst->song;
    int any = 0;
    for (int li = 0; li < SONG_PA_LANES; li++)
        if (s->pa[li].used) { song_pa_free(inst, &s->pa[li]); any = 1; }
    return any ? SONG_ANS_NONE | SONG_ANS_CHANGED : SONG_ANS_NONE;
}
static int songv_ms_clear(seq8_instance_t *inst, const char *key, const char *val) {
    song_t *s = &inst->song;
    int r = SONG_ANS_NONE;
    if (s->ms_n) {
        s->ms_n = s->ms_cur = 0;
        s->ms_base_mute = s->ms_base_solo = 0;
        r |= SONG_ANS_CHANGED;  /* (song_changed now runs after ms_full is cleared: it never reads it) */
    }
    s->ms_full = 0;
    return r;
}
static int songv_loop_clear(seq8_instance_t *inst, const char *key, const char *val) {
    song_t *s = &inst->song;
    if (s->loop_set) {
        s->loop_set = s->loop_on = 0;
        s->loop_a = s->loop_b = 0;
        return SONG_ANS_NONE | SONG_ANS_CHANGED;
    }
    return SONG_ANS_NONE;
}
static int songv_loop_on(seq8_instance_t *inst, const char *key, const char *val) {
    song_t *s = &inst->song;
    const int v = val[0] == '1' && s->loop_set;
    if (s->loop_on != v) { s->loop_on = (uint8_t)v; return SONG_ANS_NONE | SONG_ANS_CHANGED; }
    return SONG_ANS_NONE;
}
static int songv_loop(seq8_instance_t *inst, const char *key, const char *val) {
    song_t *s = &inst->song;
    int a[6];
    /* "a b": steps, b exclusive. The on/off state is kept. */
    song_nums(val, a, 2);
    if (a[0] >= 0 && a[1] > a[0] && (uint32_t)a[1] <= SONG_MAX_STEPS) {
        s->loop_set = 1;
        s->loop_a = (uint32_t)a[0];
        s->loop_b = (uint32_t)a[1];
        return SONG_ANS_NONE | SONG_ANS_CHANGED;
    }
    return SONG_ANS_NONE;
}
/* Recording Session into the song (seq8_song_sq.c). "song_sq <mode>" arms
 * it, 0 Layer, 1 Overwrite: the song running, from its next step; the clips
 * playing, the song started at the next bar; stopped, after a bar's
 * count-in. Its outcome comes later, through the song_sq readback. */
static int songv_sq(seq8_instance_t *inst, const char *key, const char *val) {
    song_t *s = &inst->song;
    song_sq_t *q = &s->sq;
    if (q->st != SONG_SQ_IDLE) return SONG_ANS_NONE;
    if (s->aud || inst->count_in_ticks || inst->merge_state || inst->print_state) { song_sq_done(s, SONG_JOB_BUSY); return SONG_ANS_NONE; }
    q->mode = val[0] == '1' ? SONG_SQ_OVERWRITE : SONG_SQ_LAYER;
    q->err = SONG_JOB_OK;
    q->n = 0;
    q->last = 0;
    if (s->run == SONG_RUNNING) q->st = SONG_SQ_ARM;
    else if (inst->playing) q->st = SONG_SQ_WAIT;
    else {
        q->st = SONG_SQ_COUNT;
        inst->count_in_song = 1;
        inst->count_in_merge = 0;
        inst->count_in_ticks = 4 * PPQN;         /* one bar, as Record's count-in */
        inst->tick_accum = 0;
        if (inst->metro_on >= 1) inst->metro_beat_count++;
        if (inst->clock_follow_on) follow_request_start(inst, 2);
    }
    return SONG_ANS_NONE;
}
/* "song_sq_end": it ends here, or — not started yet — is called off. */
static int songv_sq_end(seq8_instance_t *inst, const char *key, const char *val) {
    song_t *s = &inst->song;
    song_sq_finish(inst, s->sq.last + 1);
    return SONG_ANS_NONE;
}
/* The log written in: the job step sends it once nothing is building. */
static int songv_sq_apply(seq8_instance_t *inst, const char *key, const char *val) {
    if (inst->song.sq.st != SONG_SQ_DUE || inst->song.uq.op) return SONG_ANS_NONE;   /* (once: not while its copies build) */
    return song_sq_apply(inst);
}
static int songv_none(seq8_instance_t *inst, const char *key, const char *val) {
    return SONG_ANS_NONE;       /* an unknown song_ key: a no-op */
}

/* Every song_ key the engine takes. A key is matched exactly (none is matched
 * by prefix; the caller claims the whole song_ prefix), and no key appears
 * twice, so the order does not matter. A key not listed is song_verb_none: no
 * flags, so it still ends a new region's growth. Comments mark memberships
 * kept as they were that might look odd. */
static const song_verb_t song_verbs[] = {
    { "song_undo_drop",  SONG_V_HISTORY | SONG_V_SQ,            songv_undo_drop },
    { "song_sq",         SONG_V_SQ,                             songv_sq },        /* (ends growth) */
    { "song_sq_end",     SONG_V_SQ,                             songv_sq_end },
    { "song_sq_apply",   SONG_V_UNDO | SONG_V_SQ,               songv_sq_apply },
    { "song_undo",       SONG_V_HISTORY,                        songv_undo },
    { "song_redo",       SONG_V_HISTORY,                        songv_undo },
    { "song_clear",      0,                                     songv_clear },     /* (leaves no step) */
    { "song_link",       SONG_V_UNDO | SONG_V_KEEP | SONG_V_GROW, songv_link },
    { "song_link_row",   SONG_V_UNDO | SONG_V_KEEP | SONG_V_GROW, songv_link_row },
    { "song_link_done",  SONG_V_GROW_END,                       songv_link_done }, /* (no step of its own; ends growth) */
    { "song_unique",     SONG_V_UNDO | SONG_V_BUILD,            songv_unique },
    { "song_color",      SONG_V_UNDO,                           songv_color },
    { "song_split",      SONG_V_UNDO,                           songv_split },
    { "song_paste",      SONG_V_UNDO,                           songv_paste },
    { "song_combine",    SONG_V_UNDO | SONG_V_BUILD,            songv_combine },
    { "song_play",       SONG_V_KEEP,                           songv_play },
    { "song_jump",       SONG_V_KEEP,                           songv_jump },
    { "song_back",       SONG_V_KEEP,                           songv_back },
    { "song_blank",      SONG_V_UNDO,                           songv_blank },
    { "song_new",        SONG_V_UNDO,                           songv_new },
    /* (taking a mis-tapped clip back out is part of the gesture) */
    { "song_out",        SONG_V_UNDO | SONG_V_KEEP,             songv_out },
    { "song_clr",        SONG_V_UNDO,                           songv_clr },
    { "song_len",        SONG_V_UNDO,                           songv_len },
    { "song_ins",        SONG_V_UNDO,                           songv_ins },
    { "song_rm",         SONG_V_UNDO,                           songv_ins },
    { "song_take",       0,                                     songv_take },      /* (ends growth) */
    { "song_au_bake",    0,                                     songv_au_bake },   /* (ends growth) */
    { "song_aud",        SONG_V_KEEP,                           songv_aud },
    { "song_edit",       SONG_V_KEEP,                           songv_edit },
    { "song_rec",        SONG_V_SQ,                             songv_rec },       /* (ends growth) */
    /* the lane, mute / solo and loop edits leave no undo step; the lane and
     * mute / solo ones end growth, the loop ones do not */
    { "song_pa_rec",     SONG_V_SQ,                             songv_pa_rec },
    { "song_pa_set",     SONG_V_SQ,                             songv_pa_set },
    { "song_pa_rest",    SONG_V_SQ,                             songv_pa_rest },
    { "song_pa_del",     SONG_V_SQ,                             songv_pa_del },
    { "song_pa_clear",   SONG_V_SQ,                             songv_pa_clear },
    { "song_ms_clear",   0,                                     songv_ms_clear },
    { "song_loop_clear", SONG_V_KEEP,                           songv_loop_clear },
    { "song_loop_on",    SONG_V_KEEP,                           songv_loop_on },
    { "song_loop",       SONG_V_KEEP,                           songv_loop },
};
static const song_verb_t song_verb_none = { "", 0, songv_none };

/* The key's row: one linear scan, no allocation (set_param is on the SPI thread). */
static const song_verb_t *song_verb_find(const char *key) {
    for (size_t i = 0; i < sizeof song_verbs / sizeof song_verbs[0]; i++)
        if (!strcmp(key, song_verbs[i].key)) return &song_verbs[i];
    return &song_verb_none;
}

/* Runs the verb's handler, ending a new region's growth first unless the
 * verb keeps it. */
static int song_verb_run(seq8_instance_t *inst, const song_verb_t *v, const char *key, const char *val) {
    /* a region made by song_link grows only while its gesture lasts: any
     * EDIT of the song ends it. Transport and loop keys are not edits — Play
     * with a step held is part of the same gesture (and its song_play is sent
     * at once, so it may land between the links that make the region). */
    if (!(v->flags & SONG_V_KEEP)) inst->song.sr_fresh = 0;
    return v->fn(inst, key, val);
}

/* A handler's answer (SONG_ANS_*), given: the song changed first (rev moves,
 * song_changed), then the answer recorded (job_err, job_seq), unless there is
 * none to give now. The one place an edit's answer is recorded; the job layer
 * answers the edits that queued jobs, when they end. */
static void song_ans(seq8_instance_t *inst, int r) {
    if (r & SONG_ANS_CHANGED) song_changed(inst);
    if (SONG_ANS_CODE(r) != SONG_ANS_NONE) song_refuse(&inst->song, SONG_ANS_CODE(r));
}

/* While the transport runs, only what rebuilds a region's content under the
 * playhead is refused (Josh, 2026-12-04): Combine and Make unique,
 * each answered SONG_JOB_PLAYING with nothing changed, and Undo or Redo of a
 * step one of them made (song_ud_apply, the step's `build`). Every other
 * timeline edit and its Undo and Redo run while playing. */
/* Consumes the whole song_ prefix: an unknown key is a no-op. Positions and
 * lengths are master steps. */
static int song_set_param(seq8_instance_t *inst, const char *key, const char *val) {
    song_t *s = &inst->song;
    const song_verb_t *v = song_verb_find(key);
    SONG_GEN_VERIFY(s, key);
    song_ud_commit(inst);           /* (an edit before this one whose job has since answered) */
    if (s->sq.st != SONG_SQ_IDLE && !(v->flags & SONG_V_SQ)) {
        /* a recording from Session runs, or waits to be written in: an
         * edit, Undo or Redo answers BUSY; Play, a jump, a take... wait */
        if (v->flags & (SONG_V_UNDO | SONG_V_HISTORY)) song_ans(inst, SONG_JOB_BUSY);
        return 1;
    }
    if (v->flags & SONG_V_HISTORY) {
        song_ans(inst, v->fn(inst, key, val));
        return 1;
    }
    /* the song screen's edits are each one undo step; a region still being
     * made (its step held, its tracks tapped in) is one step with all its
     * links. Anything else that changes the regions (Clear Song, a load)
     * leaves no step: the table no longer hashes to it */
    const int grows = song_ud_grows(s, v, val);
    const int begun = (v->flags & SONG_V_UNDO) && !s->ud_pend && !grows
                    ? song_ud_begin(inst, (v->flags & SONG_V_BUILD) != 0) : 0;
    const uint32_t jseq0 = s->job_seq;
    song_ans(inst, song_verb_run(inst, v, key, val));
    if (begun && s->job_seq != jseq0 && song_ud_room(s->job_err)
        && (s->ud[SONG_UD_UNDO].ok || s->ud[SONG_UD_REDO].ok) && song_ud_holds_room(inst)
        && song_ud_same(s, &s->ud[SONG_UD_STAGE])) {
        /* refused for room while an undo step keeps rows the song does not
         * use: the step goes, and the edit is tried once more — its refusal
         * taken back (job_seq as it was before it; job_err cleared to OK,
         * which an edit that then queues a job leaves showing until that
         * job answers — kept as it always was) */
        song_ud_drop(inst);
        s->job_seq = jseq0;
        s->job_err = SONG_JOB_OK;
        song_ans(inst, song_verb_run(inst, v, key, val));
    }
    if (begun && s->job_seq == jseq0 && s->ud_pend && song_ud_idle(inst)) {
        /* begun, then neither answered nor anything left building: an edit
         * that did nothing. It answers, so the begun step commits away and
         * Undo is not left BUSY behind it */
        song_ans(inst, SONG_JOB_EMPTY);
    }
    if (grows) song_ud_extend(inst);
    song_ud_commit(inst);
    song_ud_check(inst);
    SONG_GEN_VERIFY(s, key);
    return 1;
}

/* ---- readback ---------------------------------------------------------- */

/* Returns -2 for a key that is not the song's. */
static int song_get_param(const seq8_instance_t *inst, const char *key, char *out, int out_len) {
    const song_t *s = &inst->song;
    if (!strncmp(key, "song_src_", 9)) {
        /* "song_src_<t>_<c>": the Session clip track t came from when the song
         * (or the region clip editor) put it on hidden row c — the one it goes
         * back to when the song lets go (song_release_tracks). The UI's
         * sidecar saves it in the hidden row's place: a hidden row is not a
         * clip the project can reopen on. 0 for none. */
        const char *q = key + 9;
        const int t = song_parse_num(&q);
        if (t < 0 || t >= NUM_TRACKS || *q != '_') return -2;
        q++;
        const int c = song_parse_num(&q);
        if (c < 0 || *q) return -2;
        const int src = c < NUM_CLIPS ? c : (s->prev_clip[t] < NUM_CLIPS ? s->prev_clip[t] : 0);
        return snprintf(out, (size_t)out_len, "%d", src);
    }
    if (!strcmp(key, "song_sq")) {
        /* a recording from Session: "st mode a seq err" (seq moves with each
         * outcome, err its SONG_JOB_* code) */
        return snprintf(out, (size_t)out_len, "%d %d %u %u %d", s->sq.st, s->sq.mode, (unsigned)s->sq.a,
                        (unsigned)s->sq.seq, s->sq.err);
    }
    if (!strcmp(key, "song_digest")) {
        /* "rev length loopset loopon a b jobs jerr jseq udseq udowner|" — read
         * every few ticks in Song mode, so nothing here walks the clips */
        int n = snprintf(out, (size_t)out_len, "%u %u %d %d %u %u %d %d %u %u %d|", (unsigned)s->rev,
                         (unsigned)song_length(s), s->loop_set, s->loop_on, (unsigned)s->loop_a,
                         (unsigned)s->loop_b, (int)(uint8_t)(s->job_head - s->job_tail), s->job_err,
                         (unsigned)s->job_seq, (unsigned)s->ud_seq, (int)s->ud_owner);
        return n < out_len ? n : out_len - 1;
    }
    if (!strcmp(key, "song_comps")) {
        /* the composites (Audio tracks' combined regions, each still several
         * samples): "bake_seq bake_ok|t:id:start:len:off:span;…" */
        int n = snprintf(out, (size_t)out_len, "%u %d|", (unsigned)s->bake_seq, s->bake_ok);
        for (int t = 0; t < SONG_TRACKS; t++)
            for (int i = 0; i < s->rg_n[t] && n < out_len - 64; i++) {
                const song_rg_t *r = &s->rg[t][i];
                const song_span_t sp = song_sp(s, t, i);
                const au_clip_t *ca = song_comp(inst, t, r);
                if (!ca) continue;
                n += snprintf(out + n, (size_t)(out_len - n), "%d:%d:%u:%u:%u:%u;", t, r->id, (unsigned)sp.start,
                              (unsigned)sp.len, (unsigned)r->off, (unsigned)ca->pspan);
            }
        return n < out_len ? n : out_len - 1;
    }
    if (!strncmp(key, "song_rg_", 8)) {
        /* song_rg_<t> = "n|start:len:off:loop:row;…" (loop: always 1) */
        const char *q = key + 8;
        int t = song_parse_num(&q), n;
        if (t < 0 || t >= NUM_TRACKS) return snprintf(out, (size_t)out_len, "0|");
        n = snprintf(out, (size_t)out_len, "%d|", s->rg_n[t]);
        for (int i = 0; i < s->rg_n[t] && n < out_len - 48; i++) {
            const song_rg_t *r = &s->rg[t][i];
            const song_span_t sp = song_sp(s, t, i);
            /* (loop retired: every entry loops; kept so the format does not move) */
            n += snprintf(out + n, (size_t)(out_len - n), "%u:%u:%u:%d:%d;", (unsigned)sp.start,
                          (unsigned)sp.len, (unsigned)r->off, 1, r->row);
        }
        return n < out_len ? n : out_len - 1;
    }
    if (!strcmp(key, "song_sr")) {
        /* the song-wide regions: "n|id:start:len:flags:tracks:s0.s1.s2.s3.s4.s5.s6.s7:color;…",
         * tracks a bit per track with a region in it, sT its linked Session
         * slot (-1: none, or a copy), color its step color (0: its kind's) */
        int n = snprintf(out, (size_t)out_len, "%d|", s->sr_n);
        for (int k = 0; k < s->sr_n && n < out_len - 96; k++) {
            const song_sr_t *w = &s->sr[k];
            n += snprintf(out + n, (size_t)(out_len - n), "%d:%u:%u:%d:%d:", w->id, (unsigned)w->start,
                          (unsigned)w->len, w->flags, w->tracks);
            for (int t = 0; t < SONG_TRACKS; t++)
                n += snprintf(out + n, (size_t)(out_len - n), "%d%c", (int)w->lnk[t] - 1, t < SONG_TRACKS - 1 ? '.' : ':');
            n += snprintf(out + n, (size_t)(out_len - n), "%d;", w->color);
        }
        return n < out_len ? n : out_len - 1;
    }
    if (!strncmp(key, "song_rgx_", 9)) {
        /* song_rgx_<t> = "n|slot:id;…", beside song_rg_<t> entry for entry:
         * slot the Session slot a link plays (-1: a copy, its own row), id
         * its song-wide region (0: none) */
        const char *q = key + 9;
        int t = song_parse_num(&q), n;
        if (t < 0 || t >= NUM_TRACKS) return snprintf(out, (size_t)out_len, "0|");
        n = snprintf(out, (size_t)out_len, "%d|", s->rg_n[t]);
        for (int i = 0; i < s->rg_n[t] && n < out_len - 16; i++)
            n += snprintf(out + n, (size_t)(out_len - n), "%d:%d;", SONG_RG_SLOT(&s->rg[t][i]), s->rg[t][i].id);
        return n < out_len ? n : out_len - 1;
    }
    if (!strcmp(key, "song_cs")) {
        /* "n n …": each track's Session slots' content length in master steps
         * (song_content_steps: the loop window at the clip's resolution, a
         * drum clip's longest lane), track by track — what a new region
         * made from that slot lasts */
        int n = 0;
        out[0] = '\0';
        for (int t = 0; t < NUM_TRACKS && n < out_len - 12; t++)
            for (int c = 0; c < NUM_CLIPS && n < out_len - 12; c++)
                n += snprintf(out + n, (size_t)(out_len - n), "%s%u", n ? " " : "",
                              (unsigned)song_content_steps(&inst->tracks[t], c));
        return n < out_len ? n : out_len - 1;
    }
    if (!strcmp(key, "song_pos")) {
        /* "run pos off": run 0 off, 1 playing; off = tracks off the song */
        if (s->run == SONG_OFF) return snprintf(out, (size_t)out_len, "0 0 0");
        return snprintf(out, (size_t)out_len, "1 %u %d", (unsigned)(s->enter ? s->from : song_pos(inst)), s->off);
    }
    if (!strcmp(key, "song_pa")) {
        /* "n|target,count;…": the song lanes */
        int lanes = 0, n;
        for (int li = 0; li < SONG_PA_LANES; li++) if (s->pa[li].used && s->pa[li].count) lanes++;
        n = snprintf(out, (size_t)out_len, "%d|", lanes);
        /* (room left for one more entry: a target name, its count and the separators) */
        for (int li = 0; li < SONG_PA_LANES && n < out_len - (PA_TARGET_LEN + 16); li++) {
            const song_pa_lane_t *l = &s->pa[li];
            if (!l->used || !l->count || l->target >= PA_MAX_TARGETS) continue;
            n += snprintf(out + n, (size_t)(out_len - n), "%s,%d;", inst->pa_targets[l->target], l->count);
        }
        return n < out_len ? n : out_len - 1;
    }
    if (!strcmp(key, "song_ms")) {
        /* "events full record rev rseq rerr" */
        int n = snprintf(out, (size_t)out_len, "%d %d %d %u %u %d", s->ms_n, s->ms_full, s->rec,
                         (unsigned)s->ms_rev, (unsigned)s->rec_seq, s->rec_err);
        return n < out_len ? n : out_len - 1;
    }
    return -2;
}
