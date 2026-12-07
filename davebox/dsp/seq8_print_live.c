/* seq8_print_live.c — the LIVE print: Bake of a clip whose track has a POST
 * MIDI FX module, by playing it (print_arm, Shift held on the bake's
 * confirm). #include'd into seq8.c's translation unit after
 * seq8_bake_post.c.
 *
 * The engine plays the clip — a solo Live Merge of its track, the same
 * count-in, a clean take from the top — and records what the track puts
 * out, which already has the module in it (a POST module runs first). It
 * ends itself after N passes, to the tick, and the take replaces the clip.
 *
 * It is a bake job (seq8_bake.c, "The bake job", bk_print 2), so a take is
 * as long as the clip can grow, not as long as a merge holds:
 *   0. room, as a bake's: a melodic clip grown as far as the take reaches,
 *      its Undo step's room made;
 *   1. the feeder gives the take its room on the heap (lp_room): four
 *      times the notes the clip holds (eight, a drum clip's), as far as a
 *      clip grown all the way holds;
 *   2. the SPI thread arms the merge (lp_step) and the take is captured
 *      straight into that room as it plays (lp_capture, from merge_capture),
 *      a note's length closed by its note-off, or by the same pitch struck
 *      again, as the offline print pairs them;
 *   3. at its end (lp_finish, from the render) the notes still open close
 *      there, the transport stops, and the take is the job's result;
 *   4. the SPI thread writes it as the bake job writes its own — one Undo
 *      step. The clip (each lane the take hits) is grown first to hold the
 *      take: its length, and its notes — a clip holds MAX_NOTES_PER_CLIP
 *      for every 256 steps of its size, so a dense take grows it further
 *      (lp_grown).
 *      It is what played, so it replaces whatever the clip is by then (no
 *      hash).
 * The track's own effects are in the take already (they played), so none is
 * applied again; the clip's effects are reset as a bake resets them. A take
 * with more notes than a clip grown all the way holds is not written (TOO
 * MANY NOTES): a print never drops notes silently. */

enum { LP_READY = 0, LP_TAKING = 1, LP_TAKEN = 2 };   /* bk_res_t.pstage, a live print's */
#define LP_ROOM      4                                /* a take's room: clips' worth of notes */
#define LP_DRUM_ROOM 8                                /* ...a drum clip's */

/* The steps a clip grows to for n notes (CLIP_NOTE_CAP's inverse). */
static uint32_t lp_note_steps(uint32_t n) {
    return (n + MAX_NOTES_PER_CLIP - 1) / MAX_NOTES_PER_CLIP * SEQ_STEPS;
}

/* FEEDER: the take's room. 0 = none. */
static int lp_room(seq8_instance_t *inst, bk_res_t *res) {
    (void)inst;
    size_t n = CLIP_NOTE_CAP(res->cap) * (res->kind == BK_DCLIP ? LP_DRUM_ROOM : LP_ROOM);
    if (res->kind != BK_DCLIP && n > CLIP_NOTE_CAP(CLIP_CAP_MAX)) n = CLIP_NOTE_CAP(CLIP_CAP_MAX);
    bake_note_t *b = n ? (bake_note_t *)malloc(n * sizeof *b) : NULL;
    if (!b) return 0;
    res->r.out = b; res->r.heap = b; res->r.out_cap = (int)n;
    res->pstage = LP_READY;
    return 1;
}

/* SPI thread: the take stops where it is (cancelled, failed, or done): its
 * room let go of, the transport stopped, the merge and its count-in gone. */
static void lp_halt(seq8_instance_t *inst) {
    int t;
    if (!inst->lp_res) return;
    inst->lp_res = NULL;
    if (inst->playing) ext_transport_stop(inst);
    if (inst->count_in_merge) {
        inst->count_in_ticks = 0;
        inst->count_in_merge = 0;
        for (t = 0; t < NUM_TRACKS; t++) inst->tracks[t].will_relaunch = 0;
    }
    for (t = 0; t < NUM_TRACKS; t++) inst->merge_pending_count[t] = 0;
    inst->merge_state      = MERGE_STATE_IDLE;
    inst->merge_solo_track = 0xFF;
    merge_stems_abandon(inst);
}

/* SPI thread (merge_capture): one message of the print's track, `rel` ticks
 * into the take. */
static void lp_capture(seq8_instance_t *inst, uint8_t st, uint8_t d1, uint8_t d2, uint32_t rel) {
    bk_res_t *r = (bk_res_t *)inst->lp_res;
    bake_res_t *b = &r->r;
    int lane = 0;
    if (d1 > 127) return;
    if (inst->lp_open[d1] >= 0) {               /* its note-off, or the pitch struck again: the open one ends */
        bake_note_t *o = &b->out[inst->lp_open[d1]];
        const uint32_t g = rel > o->tick ? rel - o->tick : 1;
        o->gate = (uint16_t)(g > 65535u ? 65535u : g);
        inst->lp_open[d1] = -1;
    }
    if (st != 0x90 || d2 == 0 || rel >= inst->print_end) return;
    if (r->kind == BK_DCLIP && (lane = r->lane_of[d1]) < 0) return;   /* a note no lane plays: dropped, as live */
    if (b->n >= b->out_cap) { r->over = 1; return; }
    r->lane_n[lane]++;
    b->out[b->n] = (bake_note_t){ rel, 0 /* open */, d1, d2, d1, (uint8_t)lane, 0, 0, 0 };
    if (r->kind == BK_DCLIP) b->lmask |= 1u << lane;
    inst->lp_open[d1] = b->n++;
}

/* SPI thread (the render): the take has run its N passes. The notes still
 * open close at its end, the transport stops, and the take is the job's to
 * write (lp_step). */
static void lp_finish(seq8_instance_t *inst) {
    bk_res_t *r = (bk_res_t *)inst->lp_res;
    const uint32_t end = inst->print_end;
    int p;
    if (!r) { lp_halt(inst); return; }
    for (p = 0; p < 128; p++) {
        if (inst->lp_open[p] < 0) continue;
        bake_note_t *o = &r->r.out[inst->lp_open[p]];
        const uint32_t g = end > o->tick ? end - o->tick : 1;
        o->gate = (uint16_t)(g > 65535u ? 65535u : g);
        inst->lp_open[p] = -1;
    }
    lp_halt(inst);
    r->r.new_length  = (uint16_t)((end + TICKS_PER_STEP - 1) / TICKS_PER_STEP);
    r->r.tps         = (uint16_t)TICKS_PER_STEP;
    r->r.total_ticks = end;
    r->r.loops = r->r.eff_loops = r->loops;
    r->pstage = LP_TAKEN;
}

/* SPI thread, once a block while the take's result is out: 0 kept (the take
 * is being made), 1 done with, 2 to be written (bk_apply). */
static int lp_step(seq8_instance_t *inst, bk_res_t *r, int mine) {
    if (!mine) { if (inst->lp_res == r) lp_halt(inst); return 1; }
    if (r->fail) { inst->print_err = PRINT_ERR_MEMORY; bk_fail(inst, BK_REFUSED); return 1; }
    if (r->pstage == LP_TAKING) return 0;
    if (r->pstage == LP_TAKEN) {
        if (r->over) { inst->print_err = PRINT_ERR_TOO_MANY; bk_fail(inst, BK_REFUSED); return 1; }
        return 2;
    }
    /* LP_READY, its room made: the count-in, as print_arm would have begun it */
    {
        const int t = r->t, c = r->c;
        seq8_track_t *tr = &inst->tracks[t];
        const drum_clip_t *dc = tr->drum_clips[c];
        char tv[8];
        int p, l;
        if (inst->playing || inst->merge_state != MERGE_STATE_IDLE || (int)tr->active_clip != c
            || (tr->pad_mode == PAD_MODE_DRUM) != (r->kind == BK_DCLIP) || (r->kind == BK_DCLIP && !dc)) {
            inst->print_err = PRINT_ERR_REFUSED;
            bk_fail(inst, BK_REFUSED);
            return 1;
        }
        for (p = 0; p < 128; p++) { r->lane_of[p] = -1; inst->lp_open[p] = -1; }
        if (r->kind == BK_DCLIP)
            for (l = DRUM_LANES - 1; l >= 0; l--) {        /* (the first lane a note is on takes it) */
                const uint8_t mn = dl_r(dc, l)->midi_note;
                if (mn < 128) r->lane_of[mn] = (int8_t)l;
            }
        r->r.n = 0; r->r.lmask = 0; r->over = 0;
        memset(r->lane_n, 0, sizeof r->lane_n);
        r->pstage = LP_TAKING;
        inst->lp_res = r;
        snprintf(tv, sizeof tv, "t%d", t);
        set_param(inst, "merge_arm", tv);
        return 0;
    }
}

/* SPI thread (bk_apply): the clip — a drum clip's lanes the take hits — holds
 * the take, its length and its notes? 1 yes, 0 asked (next block), -1 the
 * song's memory refused, -2 more notes than a clip grown all the way holds. */
static int lp_grown(seq8_instance_t *inst, const bk_res_t *r) {
    const int t = inst->bk_t, c = inst->bk_c;
    const uint32_t len = r->r.new_length;
    if (r->kind == BK_DCLIP) {
        int l, wait = 0;
        for (l = 0; l < DRUM_LANES; l++) {
            if (!((r->r.lmask >> l) & 1u)) continue;
            const uint32_t ns = lp_note_steps(r->lane_n[l]);
            if (ns > CLIP_CAP_MAX) return -2;
            const int g = bk_lane_grown(inst, t, c, l, ns > len ? ns : len);
            if (g < 0) return -1;
            if (!g) wait = 1;
        }
        return !wait;
    }
    {
        const clip_t *cl = &inst->tracks[t].clips[c];
        const uint32_t ns = lp_note_steps((uint32_t)r->r.n), need = bk_round(ns > len ? ns : len);
        if (ns > CLIP_CAP_MAX) return -2;
        if (cl->cap >= need) return 1;
        if (inst->cb_refused[t][c] && inst->bk_asked) return -1;
        if ((!inst->cb_pending[t][c] || inst->cb_refused[t][c]) && clip_grow_request(inst, t, c, need))
            inst->bk_asked = 1;
        return 0;
    }
}
