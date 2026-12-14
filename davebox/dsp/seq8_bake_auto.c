/* seq8_bake_auto.c — BAKE of a Session clip whose own effects are automated:
 * NOTE FX, HARMONY, the delay and SEQ ARP, or its Direction ("seq:" lanes).
 * #include'd into seq8.c's translation unit after seq8_bake_region.c.
 *
 * The plain bake (seq8_bake.c) takes each effect as it stands, over one pass
 * of the clip at a time. With a lane on one of them that is not what plays:
 * the value changes under the notes, and an echo or an arpeggio goes on over
 * the passes with the values it meets. So such a clip is read as a region's
 * copy is (bkr_collect: tick by tick, every lane at its value), over all the
 * passes the bake asks for at once, through the same stages; what comes out
 * is the plain bake's kind of result and is written by its writers. The lanes
 * are then in the notes, and go (bkr_sets_drop): left on the clip they would
 * play on it a second time.
 *
 * Unlike a region's copy a Session clip loops. With its tails wrapped the
 * whole bake is the loop (bake_sim_t.loop): an echo past the end lands at the
 * start, under the values there.
 *
 * Always a bake job, whatever the clip's size (bk_wanted). The Ableton and
 * MIDI exports and the offline print read an automated clip here as well. */

/* Lane value v as setting `def`'s, as pa_seq_apply reads it */
static int bka_seq_val(int def, uint16_t v) {
    const pa_seq_def_t *d = &pa_seq_defs[def];
    if (v > PA_VAL_MAX) v = PA_VAL_MAX;
    return (int)pa_round_half_up((double)d->min + (double)(d->max - d->min) * (double)v / (double)PA_VAL_MAX);
}
static int bka_any(const bkr_sets_t *s) {
    for (int k = 0; k < BAKE_SETS; k++) if (s->e[k]) return 1;
    return 0;
}
static int bka_wanted(const seq8_instance_t *inst, int t, int c, int kind) {
    for (int i = 0; i < PA_MAX_ENTRIES; i++)
        if (bkr_set_of(inst, &inst->pa_entries[i], t, c, kind) >= 0) return 1;
    return 0;
}

/* Does a scene bake's Undo step hold clip (t,c) in a clip slot? Every clip
 * but a drum one — its row image has the notes, and no automation, so a drum
 * clip whose Direction lane the bake takes out needs a slot as well. */
static int undo_scene_takes(const seq8_instance_t *inst, int t, int c) {
    return inst->tracks[t].pad_mode != PAD_MODE_DRUM || bka_wanted(inst, t, c, BK_DCLIP);
}

/* Clip (t,c)'s Direction lane, or NULL */
static const pa_entry_t *bka_dir_lane(const seq8_instance_t *inst, int t, int c) {
    const int kind = inst->tracks[t].pad_mode == PAD_MODE_DRUM ? BK_DCLIP : BK_MEL;
    for (int i = 0; i < PA_MAX_ENTRIES; i++)
        if (bkr_set_of(inst, &inst->pa_entries[i], t, c, kind) == BKR_DIR) return &inst->pa_entries[i];
    return NULL;
}
static int bk_dir_own(const seq8_instance_t *inst, int t, int c) {
    const pa_entry_t *e = bka_dir_lane(inst, t, c);
    uint16_t v;
    if (!e || !pa_rest_value(inst, e, &v)) return -1;
    return bka_seq_val(inst->tracks[t].pad_mode == PAD_MODE_DRUM ? PA_SEQ_IDX_LANES_DIR : PA_SEQ_IDX_CLIP_DIR, v);
}
/* The Direction one pass of an automated clip is measured in: the lane's,
 * where it holds one value throughout (a Ping Pong lane's pass is a Ping
 * Pong pass), else the clip's own. */
static int bka_dir_pass(const pa_entry_t *e, int def, int own) {
    int v = -1;
    for (uint32_t i = 0; e && i < e->count; i++) {
        const int x = bka_seq_val(def, pa_scaled(e, e->points[i].val));
        if (v >= 0 && x != v) return own;
        v = x;
    }
    return v < 0 ? own : v;
}
/* ...asked of the live clip: how far its bake reaches (-1: as the clip holds it) */
static int bk_dir_pass(const seq8_instance_t *inst, int t, int c) {
    const int own = bk_dir_own(inst, t, c);
    return own < 0 ? -1 : bka_dir_pass(bka_dir_lane(inst, t, c),
        inst->tracks[t].pad_mode == PAD_MODE_DRUM ? PA_SEQ_IDX_LANES_DIR : PA_SEQ_IDX_CLIP_DIR, own);
}

/* The end of the bake is its start again: the loop wraps there, and Direction
 * cuts what sounds if it ended in another one. `end`: the clip as bkr_collect
 * left it. */
static void bka_loop(bake_sim_t *sim, const clip_t *end) {
    sim->loop = 1;
    sim->fl[0] |= BAKE_SIM_WRAP;
    if (end->playback_dir != sim->dir0) { sim->fl[0] |= BAKE_SIM_CUT; sim->cuts = 1; }
}

static int bka_out(bake_res_t *r, const bake_note_t *b, uint32_t total, int wrap, int lane) {
    if (b->tick >= total && !wrap) return 1;               /* (a tail let go) */
    if (r->n >= r->out_cap) {
        const int cap = r->out_cap ? r->out_cap * 2 : 1024;
        bake_note_t *g = (bake_note_t *)realloc(r->out, (size_t)cap * sizeof *g);
        if (!g) return 0;
        r->out = g; r->heap = g; r->out_cap = cap;
    }
    bake_note_t *o = &r->out[r->n++];
    *o = *b;
    o->tick %= total;
    o->p0 = o->p1 = 0;
    if (lane >= 0) { o->xrev = (uint8_t)lane; r->lmask |= 1u << lane; }
    return 1;
}

/* FEEDER: notes as they are struck, through the track's effects over `total`
 * ticks at the values `sim` holds, into r. `lane`: a drum lane's hits, all on
 * its note (no pitch effects, no arpeggio), for the lane they are written to;
 * -1 melodic. `note_gate`: as bake_stage_midi_dly's. `cc`: the Conductor's
 * clip to fold in, or NULL. 0 = no room. */
static int bka_effects(seq8_instance_t *inst, int t, bkr_list_t *in, const bake_sim_t *sim, play_fx_t *fx, int lane,
                       int note_gate, uint32_t total, int wrap, clip_t *cc, bake_res_t *r) {
    const int sa = (int)inst->scale_aware, drum = lane >= 0;
    const int arp = !drum && (fx->arp.style || sim->v[20]);      /* (on the whole way, or now and then) */
    play_fx_t cfx;
    uint32_t crng = 0xC04D1234u, pass = UINT32_MAX;
    int na = 0, ok = 1;
    if (cc) {
        pfx_init_defaults(&cfx);
        pfx_apply_params(&cfx, &cc->pfx_params);
        cfx.track_idx = (uint8_t)inst->conductor_track;
        cfx.route     = ROUTE_SCHWUNG;
        cfx.rng       = 0xC04DBEEFu;
    }
    qsort(in->v, (size_t)in->n, sizeof in->v[0], bkr_cmp);
    size_t cap = ((size_t)in->n * (drum ? 1 : MAX_GEN_NOTES) + 1) * (size_t)(1 + bkr_reps(fx, sim)) + 1;
    if (arp && cap < LP_ROOM) cap = LP_ROOM;
    /* (a[]: an off of its own for a note that ends past the arpeggiator; b[]:
     * every note, and those offs, through bake_stage_midi_dly's split) */
    bake_note_t *a = (bake_note_t *)malloc(2u * cap * sizeof *a), *b = (bake_note_t *)malloc(2u * cap * sizeof *b);
    if (!a || !b) ok = 0;
    g_bake_sim = sim;
    for (int i = 0; ok && i < in->n; i++) {
        bake_note_t s = in->v[i].b;
        uint8_t gen[MAX_GEN_NOTES];
        int gc = 1;
        const int sub = in->v[i].st != s.tick;             /* (a ratchet's later hit: out ahead of its tick's automation) */
        if (s.tick >= total || (s.p1 & (uint8_t)~FL_PAD_WAIT) == FL_PAD_OFF) continue;
        bake_fx_at(fx, s.tick - (uint32_t)sub);
        if (in->v[i].pass != pass) { pass = in->v[i].pass; fx->note_random_walk = 0; }   /* a fresh walk each pass */
        if (s.p1 && !(s.p1 & FL_PAD_KEY)) {                /* a written-in echo or arpeggio note: past the effects */
            if (!drum && pfx_build_gen_notes(inst, sa, fx, (int)s.pitch, 0, gen) > 0) s.pitch = gen[0];
            ok = bka_out(r, &s, total, wrap, lane);
            continue;
        }
        s.vel = (uint8_t)clamp_i((int)s.vel + fx->velocity_offset, 1, 127);
        if (drum) gen[0] = s.pitch;
        else gc = pfx_build_gen_notes(inst, sa, fx, (int)s.pitch, 0 /* transpose is not baked */, gen);
        if (cc) bake_cond_fold(inst, cc, &cfx, &crng, t, s.tick, gen, gc);
        for (int g = 0; g < gc; g++) {
            a[na] = s;
            a[na].pitch = gen[g]; a[na].prim = gen[0];
            a[na].p1 = 0; a[na++].p0 = sub ? BAKE_SUB : 0;
        }
    }
    if (ok && na) {
        const int n = bake_stage_midi_dly(inst, sa, note_gate, fx, total, wrap ? UINT32_MAX : total, a, na, b, (int)cap);
        int k = 0;
        for (int i = 0; ok && i < n; i++) {
            if (arp && bake_set_at(20, bake_fx_tick(&b[i]), fx->arp.style)) { a[k++] = b[i]; continue; }
            const uint8_t p0 = b[i].p0;
            b[i].p0 = 0;
            ok = bka_out(r, &b[i], total, wrap, lane);               /* (not the arpeggiator's) */
            if (arp && bake_set_at(20, b[i].tick + b[i].gate, fx->arp.style)) {
                a[k] = b[i]; a[k++].p0 = BAKE_OFF;                   /* (its off goes to one come on since) */
            }
            b[i].p0 = p0;
        }
        if (ok && arp && k && !g_bake_fail) {
            const int m = bake_stage_arp_out(inst, fx, total, a, k, b, (int)(2u * cap), wrap);
            for (int i = 0; ok && i < m; i++) ok = bka_out(r, &b[i], total, wrap, lane);
        }
    }
    g_bake_sim = NULL;
    free(a); free(b);
    return ok && !g_bake_fail;
}

/* The Conductor's clip a responder's notes fold against, or NULL */
static clip_t *bka_cond(seq8_instance_t *inst, int t, int c, int cond) {
    if (!cond || inst->conductor_track < 0 || t == inst->conductor_track) return NULL;
    clip_t *cc = g_bake_cond_src ? g_bake_cond_src : &inst->tracks[inst->conductor_track].clips[c];
    return cc->cond_resp[t] ? cc : NULL;
}
/* ...and the passes of `cyc` ticks that meet every page of it */
static int bka_cond_passes(const clip_t *cc, uint32_t cyc) {
    const uint32_t cw = cc ? (uint32_t)cc->length * (cc->ticks_per_step ? cc->ticks_per_step : TICKS_PER_STEP) : 0;
    return cyc && cw > cyc ? (int)(cw / u32_gcd(cyc, cw)) : 1;
}

/* FEEDER: melodic clip s (the feeder's own copy; played, so left elsewhere)
 * over `total` ticks, into r */
static int bka_mel_run(seq8_instance_t *inst, int t, int c, uint32_t total, int wrap, clip_t *cc, clip_t *s,
                       const bkr_sets_t *sets, bake_res_t *r) {
    bake_sim_t sim = { 0 };
    bkr_list_t raw = { 0 };
    play_fx_t fx;
    bkr_mel_fx(s, t, &fx);
    int ok = bkr_collect(inst, t, c, sets, s, 0, total, s->pfx_params.note_length_mode, &fx, 0, &sim, &raw);
    if (ok && wrap < 0) wrap = bkr_reps(&fx, &sim) > 0;             /* (an export: the echoes at their steady state) */
    if (ok && wrap) bka_loop(&sim, s);
    ok = ok && bka_effects(inst, t, &raw, &sim, &fx, -1, 2, total, wrap, cc, r);
    bake_sim_free(&sim);
    free(raw.v);
    return ok;
}
static int bka_mel(seq8_instance_t *inst, int t, int c, int loops, int wrap, int cond, uint32_t max_len,
                   clip_t *s, const bkr_sets_t *sets, bake_res_t *r) {
    g_bake_fail = 0;
    memset(r, 0, sizeof *r);
    s->playback_dir = (uint8_t)bka_dir_pass(sets->e[BKR_DIR], PA_SEQ_IDX_CLIP_DIR, s->playback_dir);
    const uint16_t tps = s->ticks_per_step ? s->ticks_per_step : (uint16_t)TICKS_PER_STEP;
    const uint16_t cyc = playback_cycle_steps(s->playback_dir, s->playback_audio_reverse, s->length);
    clip_t *cc = bka_cond(inst, t, c, cond);
    const int eff = loops * bka_cond_passes(cc, (uint32_t)cyc * tps);
    r->new_length = (uint16_t)clamp_i((int)cyc * eff, 1, (int)max_len);
    r->tps = tps; r->total_ticks = (uint32_t)r->new_length * tps;
    r->loops = loops; r->eff_loops = eff; r->cycle_steps = cyc; r->do_cond = cc != NULL;
    if (bka_mel_run(inst, t, c, r->total_ticks, wrap, cc, s, sets, r)) return 1;
    free(r->heap); memset(r, 0, sizeof *r);
    return 0;
}

/* The lane a hit of lane l's note is written to: the first with that note */
static int bka_lane_to(const uint8_t *note, int l) {
    for (int k = 0; k < l; k++) if (note[k] == note[l]) return k;
    return l;
}
static void bka_lane_notes(const seq8_instance_t *inst, int t, uint8_t *note) {
    for (int l = 0; l < DRUM_LANES; l++) note[l] = __atomic_load_n(&inst->tracks[t].drum_lane_note[l], __ATOMIC_RELAXED);
}
/* FEEDER: lane s (the feeder's own copy) over `total` ticks, into r */
static int bka_lane_run(seq8_instance_t *inst, int t, int c, uint32_t total, int wrap, int to, uint8_t note,
                        drum_lane_t *s, const bkr_sets_t *sets, bake_res_t *r) {
    bake_sim_t sim = { 0 };
    bkr_list_t raw = { 0 };
    play_fx_t fx;
    bake_post_drum_fx(s, t, &fx);
    int ok = bkr_collect(inst, t, c, sets, &s->clip, 0, total, s->pfx_params.note_length_mode, &fx, 1, &sim, &raw);
    for (int i = 0; ok && i < raw.n; i++) raw.v[i].b.pitch = raw.v[i].b.prim = note;     /* (the lane's note, whatever it was recorded at) */
    if (ok && wrap < 0) wrap = bkr_reps(&fx, &sim) > 0;
    if (ok && wrap) bka_loop(&sim, &s->clip);
    ok = ok && bka_effects(inst, t, &raw, &sim, &fx, to, 0, total, wrap, NULL, r);
    bake_sim_free(&sim);
    free(raw.v);
    return ok;
}
static int bka_drum(seq8_instance_t *inst, int t, int c, drum_lane_t *const *lanes, int loops, int wrap,
                    uint32_t max_len, const bkr_sets_t *sets, bake_res_t *r) {
    uint8_t note[DRUM_LANES];
    g_bake_fail = 0;
    memset(r, 0, sizeof *r);
    bka_lane_notes(inst, t, note);
    for (int l = 0; l < DRUM_LANES; l++)
        lanes[l]->clip.playback_dir = (uint8_t)bka_dir_pass(sets->e[BKR_DIR], PA_SEQ_IDX_LANES_DIR, lanes[l]->clip.playback_dir);
    bake_post_drum_span(lanes, loops, &r->new_length, &r->total_ticks, &r->tps);
    if (r->new_length > max_len) { r->new_length = (uint16_t)max_len; r->total_ticks = max_len * r->tps; }
    r->loops = r->eff_loops = loops;
    int ok = 1;
    for (int l = 0; ok && l < DRUM_LANES; l++)
        if (lanes[l]->clip.note_count)
            ok = bka_lane_run(inst, t, c, r->total_ticks, wrap, bka_lane_to(note, l), note[l], lanes[l], sets, r);
    if (ok) return 1;
    free(r->heap); memset(r, 0, sizeof *r);
    return 0;
}

/* ---- the exports: rendered as they play, nothing written ---- */

/* How many ticks of the clip lane e takes to come round, as num/den (0: it
 * stays inside the clip) */
static uint64_t bka_round(const seq8_track_t *tr, const pa_entry_t *e, uint32_t ws, uint32_t wl, uint32_t *den) {
    uint32_t mul = 1, div = 1, s, l;
    *den = 1;
    if (!pa_lane_cycled(tr, e) && !e->resolution) return 0;
    if (e->resolution) pa_rate(e->resolution, &mul, &div);
    pa_lane_window(tr, e, ws, wl, &s, &l);
    *den = mul;
    return (uint64_t)(l ? l : wl) * div;
}
static int bka_put(const bake_res_t *r, FILE *f, const uint8_t *note) {
    for (int i = 0; i < r->n; i++)
        fprintf(f, "%u:%d:%d:%u;", (unsigned)r->out[i].tick, note ? (int)*note : (int)r->out[i].pitch, (int)r->out[i].vel, (unsigned)r->out[i].gate);
    return r->n;
}
static int bka_export_mel(seq8_instance_t *inst, int t, int c, int cond, clip_t *s, const bkr_sets_t *sets,
                          FILE *f, uint32_t *span) {
    const seq8_track_t *tr = &inst->tracks[t];
    bake_res_t r = { 0 };
    const int style = sets->e[20] ? -1 : s->pfx_params.seq_arp_style;
    int rnd = sets->e[6] || sets->e[18] || s->pfx_params.note_random > 0 || style == 8 || style == 9
              || (s->pfx_params.fb_note_random > 0 && (s->pfx_params.delay_level > 0 || sets->e[12]));
    for (uint32_t i = 0; sets->e[20] && i < sets->e[20]->count; i++) {       /* (a Rnd / RnO arp, now and then) */
        const int v = bka_seq_val(20, pa_scaled(sets->e[20], sets->e[20]->points[i].val));
        if (v >= 8) rnd = 1;
    }
    s->playback_dir = (uint8_t)bka_dir_pass(sets->e[BKR_DIR], PA_SEQ_IDX_CLIP_DIR, s->playback_dir);
    const uint32_t tps = s->ticks_per_step ? s->ticks_per_step : (uint32_t)TICKS_PER_STEP;
    const uint32_t cyc = (uint32_t)playback_cycle_steps(s->playback_dir, s->playback_audio_reverse, s->length) * tps;
    /* every lane whole: as many passes as bring them all round, at most 8 */
    int loops = rnd ? 8 : 1;
    for (int ok = 0; !ok && loops < 8; loops += !ok) {
        ok = 1;
        for (int k = 0; k < BAKE_SETS; k++) {
            uint32_t den;
            const uint64_t num = sets->e[k] ? bka_round(tr, sets->e[k], (uint32_t)s->loop_start * tps, (uint32_t)s->length * tps, &den) : 0;
            if (num && ((uint64_t)cyc * (uint64_t)loops * den) % num) ok = 0;
        }
    }
    clip_t *cc = bka_cond(inst, t, c, cond);
    if (cc && !cc->note_count) cc = NULL;
    *span = cyc * (uint32_t)(loops * bka_cond_passes(cc, cyc));
    int n = 0;
    if (bka_mel_run(inst, t, c, *span, -1, cc, s, sets, &r)) n = bka_put(&r, f, NULL);
    else g_bake_fail = 1;
    free(r.heap);
    return n;
}
/* ...a drum clip's lanes, over `span` (ex_render_drum), its Direction lane
 * whole as well where that fits */
static uint32_t bka_export_span(const seq8_instance_t *inst, int t, const bkr_sets_t *sets, uint32_t span, uint32_t most) {
    uint32_t den;
    const uint64_t num = sets->e[BKR_DIR] ? bka_round(&inst->tracks[t], sets->e[BKR_DIR], 0, span, &den) : 0;
    if (!num || num % den || num / den > most) return span;
    const uint32_t p = (uint32_t)(num / den);
    const uint64_t l = (uint64_t)(span / u32_gcd(span, p)) * p;
    return l <= most ? (uint32_t)l : span;
}
static int bka_export_lane(seq8_instance_t *inst, int t, int c, int l, drum_lane_t *s, const bkr_sets_t *sets,
                           FILE *f, uint32_t span) {
    const uint8_t note = __atomic_load_n(&inst->tracks[t].drum_lane_note[l], __ATOMIC_RELAXED);
    bake_res_t r = { 0 };
    int n = 0;
    if (bka_lane_run(inst, t, c, span, -1, l, note, s, sets, &r)) n = bka_put(&r, f, &note);
    else g_bake_fail = 1;
    free(r.heap);
    return n;
}

/* ---- through the track's POST MIDI FX module (seq8_bake_post.c) ---- */

static void bka_print_head(bk_res_t *res) {
    res->r.new_length = res->plen; res->r.tps = res->ptps; res->r.total_ticks = res->ptotal;
    res->r.loops = res->loops; res->r.eff_loops = res->loops;
}
/* FEEDER, step 1: what the automated clip plays into the module. A written-in
 * echo is past the module as it is past the effects: kept aside in r. */
static int bka_print_collect(seq8_instance_t *inst, bk_res_t *res, const bkr_sets_t *sets, bp_list_t *raw) {
    const int drum = res->kind == BK_DCLIP;
    uint8_t note[DRUM_LANES];
    bkr_list_t ev = { 0 };
    play_fx_t fx;
    int ok = 1;
    bka_lane_notes(inst, res->t, note);
    res->autom = 1;
    if (drum) {
        for (int l = 0; l < DRUM_LANES; l++)
            res->pl[l]->clip.playback_dir = (uint8_t)bka_dir_pass(sets->e[BKR_DIR], PA_SEQ_IDX_LANES_DIR, res->pl[l]->clip.playback_dir);
        bake_post_drum_span(res->pl, res->loops, &res->plen, &res->ptotal, &res->ptps);
    } else {
        res->ps->playback_dir = (uint8_t)bka_dir_pass(sets->e[BKR_DIR], PA_SEQ_IDX_CLIP_DIR, res->ps->playback_dir);
        bake_post_span(res->ps, res->loops, res->cap, &res->plen, &res->ptotal, &res->ptps);
    }
    for (int l = 0; ok && l < (drum ? DRUM_LANES : 1); l++) {
        clip_t *cl = drum ? &res->pl[l]->clip : res->ps;
        if (!cl->note_count) continue;
        if (drum) bake_post_drum_fx(res->pl[l], res->t, &fx); else bkr_mel_fx(cl, res->t, &fx);
        ev.n = 0;
        ok = bkr_collect(inst, res->t, res->c, sets, cl, 0, res->ptotal,
                         drum ? res->pl[l]->pfx_params.note_length_mode : cl->pfx_params.note_length_mode, &fx, drum, &res->sim, &ev);
        if (ok && res->wrap) bka_loop(&res->sim, cl);
        int own = 0;
        for (int i = 0; ok && i < ev.n; i++) {
            const bake_note_t *b = &ev.v[i].b;
            if (b->p1 && !(b->p1 & FL_PAD_KEY)) { ev.v[own] = ev.v[i]; if (drum) ev.v[own].b.pitch = note[l]; own++; continue; }
            if (b->tick >= res->ptotal) continue;
            ok = bp_put(raw, b->tick, b->tick + b->gate, drum ? note[l] : b->pitch, b->vel);
        }
        ev.n = own;
        if (ok && own) ok = bka_effects(inst, res->t, &ev, &res->sim, &fx, drum ? bka_lane_to(note, l) : -1, 0, res->ptotal, res->wrap, NULL, &res->r);
    }
    free(ev.v);
    return ok;
}
/* FEEDER, step 3: the module's output, through the track's effects at the
 * values its automation holds them at. */
static int bka_print_finish(seq8_instance_t *inst, bk_res_t *res, const move_midi_fx_offline_ev_t *out, int n) {
    bkr_list_t got = { 0 }, one = { 0 };
    play_fx_t fx;
    int ok = bkr_pair(out, n, res->ptotal, &got);
    bka_print_head(res);
    if (res->kind != BK_DCLIP) {
        bkr_mel_fx(res->ps, res->t, &fx);
        ok = ok && bka_effects(inst, res->t, &got, &res->sim, &fx, -1, 0, res->ptotal, res->wrap, NULL, &res->r);
    } else {
        uint8_t note[DRUM_LANES];
        bka_lane_notes(inst, res->t, note);
        for (int l = 0; ok && l < DRUM_LANES; l++) {
            if (bka_lane_to(note, l) != l) continue;               /* (a note two lanes have: the first's) */
            one.n = 0;
            for (int i = 0; ok && i < got.n; i++) if (got.v[i].b.pitch == note[l]) ok = bkr_put(&one, &got.v[i].b, 0);
            if (!ok || !one.n) continue;
            bake_post_drum_fx(res->pl[l], res->t, &fx);
            ok = bka_effects(inst, res->t, &one, &res->sim, &fx, l, 0, res->ptotal, res->wrap, NULL, &res->r);
        }
    }
    free(got.v); free(one.v);
    return ok;
}
