/* seq8_bake_region.c — BAKE of a unique region's own copy: the bake key (and
 * print_offline) on a hidden row. #include'd into seq8.c's translation unit
 * after seq8_bake_post.c.
 *
 * A Session clip loops, so its bake asks how many passes and whether the
 * tails wrap. A region's copy plays once, over the region: its bake is what
 * the region plays and nothing else —
 *   - every pass of the clip the region holds, each with its own Iter and
 *     Random, through the clip's effects, written into the same copy at its
 *     own ticks, the copy then as long as the region (song_copy_span);
 *   - an echo due past the region's end is kept past the copy's length as its
 *     TAIL (FL_PAD_TAIL), as a Combine keeps it: the song hands it on as it
 *     leaves the region (song_tail_out), so it rings into what comes next;
 *   - a note a Combine wrote in (an echo's, an arpeggio's: FL_PAD_OWN) is
 *     past the effects already, so it goes through as it plays: moved by NOTE
 *     FX's pitch, never echoed or arpeggiated again.
 *
 * Always a bake job (seq8_bake.c, "The bake job"; bk_span), whatever the
 * clip's size: the feeder bakes a snapshot, the SPI thread grows the copy (or
 * each lane) to what came out and writes it, one clip Undo step. The region,
 * its row and its start in the copy (off) stay as they are. */

/* The step size a copy `span` ticks long keeps: the clip's own, or the next
 * that fits the longest clip. */
static uint16_t bkr_tps(uint32_t span, uint16_t tps) {
    if (!tps) tps = (uint16_t)TICKS_PER_STEP;
    for (int k = 0; k < 6 && (span + tps - 1u) / tps > CLIP_CAP_MAX; k++)
        if (TPS_VALUES[k] > tps) tps = TPS_VALUES[k];
    return tps;
}
static uint16_t bkr_len(uint32_t span, uint16_t tps) {
    const uint32_t n = (span + tps - 1u) / tps;
    return (uint16_t)(n < 1 ? 1 : n > CLIP_CAP_MAX ? CLIP_CAP_MAX : n);
}

/* FEEDER: notes on the heap, grown as they fill. `ord`: the pass, then the
 * clip's own order (playback's, on one tick). */
typedef struct { bake_note_t b; uint32_t pass, ord, st; } bkr_note_t;   /* (st: a ratchet's hit, its strike) */
typedef struct { bkr_note_t *v; int n, cap; } bkr_list_t;
static int bkr_put(bkr_list_t *l, const bake_note_t *b, uint32_t pass) {
    if (l->n >= l->cap) {
        const int cap = l->cap ? l->cap * 2 : 512;
        bkr_note_t *g = (bkr_note_t *)realloc(l->v, (size_t)cap * sizeof *g);
        if (!g) return 0;
        l->v = g; l->cap = cap;
    }
    l->v[l->n] = (bkr_note_t){ *b, pass, (uint32_t)l->n, b->tick };
    l->n++;
    return 1;
}
static int bkr_cmp(const void *a, const void *b) {
    const bkr_note_t *x = a, *y = b;
    if (x->b.tick != y->b.tick) return x->b.tick < y->b.tick ? -1 : 1;
    return x->ord < y->ord ? -1 : x->ord > y->ord;
}

static int fl_set_val(const clip_pfx_params_t *p, int k);      /* seq8_flatten.c */
static int fl_pfx_same(const clip_pfx_params_t *a, const clip_pfx_params_t *b);

/* ---- the clip's automation of its own effects and Direction ----
 * Playback applies a "seq:" lane ahead of each tick's notes (pa_seq_apply),
 * so the bake reads it there too; what it did is in the notes then, and the
 * lanes go with the effects (bkr_sets_drop). A Combine's copy carries its
 * regions' effects this way. Every other lane stays. A lane alone (BK_LANE)
 * leaves all_lanes_playback_dir be: it plays on over the baked lane, as it did. */
static void bkr_sets_free(bkr_sets_t *s) {
    for (int k = 0; k < BAKE_SETS; k++) { free(s->e[k]); free(s->p[k]); }
    memset(s, 0, sizeof *s);
}
/* Which setting a lane of clip (t,c) holds that this bake writes in: 0..25,
 * or -1. */
static int bkr_set_of(const seq8_instance_t *inst, const pa_entry_t *e, int t, int c, int kind) {
    int trk, idx;
    if (!e->used || e->track != t || e->clip != c || !e->count || !(e->flags & PA_FLAG_ACTIVE) || e->target >= PA_MAX_TARGETS) return -1;
    if (!pa_target_is_seq(inst->pa_targets[e->target], &trk, &idx) || trk != t || idx < 0) return -1;
    if (kind == BK_MEL) return idx < BAKE_SETS ? idx : -1;
    return kind == BK_DCLIP && idx == PA_SEQ_IDX_LANES_DIR ? BKR_DIR : -1;
}
static uint64_t bkr_set_hash(const pa_entry_t *e, int k, const pa_point_t *pt, int n) {
    const uint32_t hd[8] = { (uint32_t)k, e->flags, (uint32_t)n, (uint32_t)e->loop_len, (uint32_t)e->loop_off,
                             (uint32_t)e->resolution, (uint32_t)(uint8_t)e->scale_off, e->scale_ctr1 };
    uint64_t h = bk_mix(BK_H0, hd, sizeof hd);
    for (int i = 0; i < n; i++) { const uint32_t w[2] = { pt[i].tick, pt[i].val }; h = bk_mix(h, w, sizeof w); }
    return h ^ (h >> 31);
}
/* SPI: those lanes as one number, whatever order the store has them in */
static uint64_t bkr_sets_hash(const seq8_instance_t *inst, int t, int c, int kind) {
    seq8_instance_t *w = (seq8_instance_t *)inst;          /* (the lock only) */
    uint64_t h = 0;
    pa_lock(w);
    for (int i = 0; i < PA_MAX_ENTRIES; i++) {
        const pa_entry_t *e = &inst->pa_entries[i];
        const int k = bkr_set_of(inst, e, t, c, kind);
        if (k >= 0) h += bkr_set_hash(e, k, e->points, e->count);
    }
    pa_unlock(w);
    return h;
}
/* FEEDER: copied, and hashed the same. The store is read as playback reads it
 * (the seqlock: never pa_lock, the SPI thread spins on that). 0 = no room, or
 * it would not hold still. */
static int bkr_sets_snap(const seq8_instance_t *inst, int t, int c, int kind, bkr_sets_t *s, uint64_t *hash) {
    for (int tries = 0; tries < 2000; tries++) {
        const uint32_t seq = pa_read_seq(inst);
        int ok = !(seq & 1u);
        uint64_t h = 0;
        for (int i = 0; ok && i < PA_MAX_ENTRIES; i++) {
            const pa_entry_t *e = &inst->pa_entries[i];
            const int k = bkr_set_of(inst, e, t, c, kind);
            if (k < 0) continue;
            const uint32_t n = __atomic_load_n(&e->count, __ATOMIC_RELAXED), cap = __atomic_load_n(&e->pcap, __ATOMIC_ACQUIRE);
            if (n > cap) { ok = 0; break; }
            free(s->e[k]); free(s->p[k]);
            s->e[k] = (pa_entry_t *)calloc(1, sizeof *s->e[k]);
            s->p[k] = (pa_point_t *)malloc((n + 1u) * sizeof *s->p[k]);
            if (!s->e[k] || !s->p[k]) { bkr_sets_free(s); return 0; }
            memcpy(s->e[k], e, offsetof(pa_entry_t, points));
            memcpy(s->p[k], e->points, n * sizeof *s->p[k]);
            s->e[k]->points = s->p[k]; s->e[k]->pcap = n; s->e[k]->count = (uint16_t)n;
            h += bkr_set_hash(s->e[k], k, s->p[k], (int)n);
        }
        if (ok && pa_read_seq_after(inst) == seq) { *hash = h; return 1; }
        bkr_sets_free(s);
        usleep(200);
    }
    return 0;
}
/* SPI: written into the notes, so they go (the clip's Undo step, taken
 * first, has them) */
static void bkr_sets_drop(seq8_instance_t *inst, int t, int c, int kind) {
    int any = 0;
    pa_lock(inst);
    pa_write_begin(inst);
    for (int i = 0; i < PA_MAX_ENTRIES; i++)
        if (bkr_set_of(inst, &inst->pa_entries[i], t, c, kind) >= 0) { pa_entry_free(inst, &inst->pa_entries[i]); any = 1; }
    if (any) { pa_targets_gc(inst); inst->pa_dirty = 1; }
    pa_write_end(inst);
    pa_unlock(inst);
}
/* SPI: every lane of clip (t,c) that plays the sequencer's own settings (an
 * Audio clip's too), gone: what they did is in the file the clip now plays
 * (song_bake_land). Lanes of the track's effects stay. */
static void bkr_lanes_clear(seq8_instance_t *inst, int t, int c) {
    int any = 0, trk, idx;
    pa_lock(inst);
    pa_write_begin(inst);
    for (int i = 0; i < PA_MAX_ENTRIES; i++) {
        pa_entry_t *e = &inst->pa_entries[i];
        if (!e->used || e->track != t || e->clip != c || e->target >= PA_MAX_TARGETS) continue;
        if (!pa_target_is_seq(inst->pa_targets[e->target], &trk, &idx) || trk != t) continue;
        pa_entry_free(inst, e);
        any = 1;
    }
    if (any) { pa_targets_gc(inst); inst->pa_dirty = 1; }
    pa_write_end(inst);
    pa_unlock(inst);
}
/* Setting k's value at clip tick ct (its window ws, wl; the clip's `pass`-th
 * time round; `abs` ticks from the copy's start), as pa_playback_scan_lead
 * and pa_seq_apply work it out. `own` where the lane says nothing. */
static int bkr_set_val(const seq8_track_t *tr, const bkr_sets_t *s, int k, int def, uint32_t ct, uint32_t ws, uint32_t wl,
                       uint32_t pass, uint64_t abs, int own) {
    const pa_entry_t *e = s->e[k];
    const pa_seq_def_t *d = &pa_seq_defs[def];
    uint32_t lws, lwl;
    uint16_t v;
    pa_lane_window(tr, e, ws, wl, &lws, &lwl);
    if (!pa_eval_from(e, pa_lane_tick_at(tr, e, ct, wl, pass, abs), lws, lwl, d->stepped, &v)) return own;
    v = pa_scaled(e, v);
    if (v > PA_VAL_MAX) v = PA_VAL_MAX;
    return (int)pa_round_half_up((double)d->min + (double)(d->max - d->min) * (double)v / (double)PA_VAL_MAX);
}

/* The clip's notes by the tick each plays at (quantize as it stands, Audio's
 * reversed notes from their ends), its own order on one tick. */
typedef struct { uint32_t t, i; } bkr_at_t;
static int bkr_at_cmp(const void *a, const void *b) {
    const bkr_at_t *x = a, *y = b;
    return x->t != y->t ? (x->t < y->t ? -1 : 1) : x->i < y->i ? -1 : x->i > y->i;
}
static int bkr_at_list(const clip_t *cl, int quantize, bkr_at_t *at) {
    int n = 0;
    for (uint32_t i = 0; i < cl->note_count; i++)
        if (cl->notes[i].active && !cl->notes[i].suppress_until_wrap)
            at[n++] = (bkr_at_t){ note_audio_reverse_cmp_tick(&cl->notes[i], cl, quantize), i };
    qsort(at, (size_t)n, sizeof *at, bkr_at_cmp);
    return n;
}

/* FEEDER: the copy `cl` (the feeder's own) played as the track plays it
 * (track_play_tick, track_advance_tick) from its tick `from` up to `span`:
 * every note struck, at its length (Len, Gate) — before the effects that make
 * or move notes — into out, and into sim what the stages after read a tick at
 * a time. `drum`: a lane's hits, as long as a lane sounds them (ruling A8). A
 * note a Combine wrote in is as long as it says, and one past the clip's end
 * (its tail) goes with it when the copy ends where the region does. */
static int bkr_collect(const seq8_instance_t *inst, int t, int c, const bkr_sets_t *sets, clip_t *cl, uint32_t from, uint32_t span,
                       int len_mode, play_fx_t *fx, int drum, bake_sim_t *sim, bkr_list_t *out) {
    const seq8_track_t *tr = &inst->tracks[t];
    const uint16_t tps = cl->ticks_per_step ? cl->ticks_per_step : (uint16_t)TICKS_PER_STEP;
    const uint32_t clip_ticks = (uint32_t)cl->length * tps, win = (uint32_t)cl->loop_start * tps;
    const int n0 = out->n;
    uint32_t dws = win, dwl = clip_ticks, dtps;            /* (a drum clip's automation runs over its longest lane) */
    if (drum) pa_drum_window(tr, c, &dws, &dwl, &dtps);
    const int sampled = !drum && pad_mode_sampled(tr->pad_mode);
    bkr_at_t *at = (bkr_at_t *)malloc(((size_t)cl->note_count + 1) * sizeof *at);
    int ok = at != NULL;
    bake_sim_free(sim);
    sim->n = span;
    sim->dir0 = cl->playback_dir;
    ok = ok && (sim->fl = (uint8_t *)calloc(span + 1u, 1)) != NULL;
    for (int k = 1; ok && k < BAKE_SETS; k++) {
        if (!sets->e[k] || (sampled && k >= 11)) continue;   /* (no MIDI DLY, no SEQ ARP on Audio) */
        ok = (sim->v[k] = (int16_t *)malloc((span + 1u) * sizeof *sim->v[k])) != NULL;
        sim->end[k] = (int16_t)fl_set_val(&cl->pfx_params, k);
        sim->sets = 1;
    }
    uint16_t step = initial_clip_step(cl->loop_start, cl->length, cl->playback_dir);
    cl->pp_dir_state = initial_pp_dir(cl->playback_dir);
    uint32_t tis = 0, pass = 0, lpass = 0, lct = 0;
    int na = 0, aq = -1, arev = -1;
    g_bake_sim = sim;
    for (uint32_t x = 0; ok && x < span; x++) {
        const uint32_t ct = (uint32_t)step * tps + tis;
        if (x && ct < lct) lpass++;
        lct = ct;
        if (x >= from && sets->e[BKR_DIR]) {
            const int v = drum ? bkr_set_val(tr, sets, BKR_DIR, PA_SEQ_IDX_LANES_DIR, dws + (dwl ? x % dwl : 0), dws, dwl, dwl ? x / dwl : 0, x, cl->playback_dir)
                               : bkr_set_val(tr, sets, BKR_DIR, PA_SEQ_IDX_CLIP_DIR, ct, win, clip_ticks, lpass, x, cl->playback_dir);
            if (v != (int)cl->playback_dir) {
                cl->playback_dir = (uint8_t)v;
                cl->pp_dir_state = initial_pp_dir(cl->playback_dir);
                if (x > from) { sim->fl[x] |= BAKE_SIM_CUT; sim->cuts = 1; }
            }
            if (x == from) sim->dir0 = cl->playback_dir;
        }
        for (int k = 1; k < BAKE_SETS; k++)
            if (sim->v[k]) sim->v[k][x] = sim->end[k] = (int16_t)bkr_set_val(tr, sets, k, k, ct, win, clip_ticks, lpass, x, sim->end[k]);
        if (x >= from) {
            bake_fx_at(fx, x);
            const int rev = cl->playback_audio_reverse && clip_in_reverse_motion(cl);
            if (aq != fx->quantize || arev != rev) { na = bkr_at_list(cl, fx->quantize, at); aq = fx->quantize; arev = rev; }
            const uint32_t cct = playback_audible_cct(cl, step, (uint16_t)tis);
            int lo = 0, hi = na;
            while (lo < hi) { const int m = (lo + hi) / 2; if (at[m].t < cct) lo = m + 1; else hi = m; }
            for (; ok && lo < na && at[lo].t == cct; lo++) {
                const note_t *n = &cl->notes[at[lo].i];
                const uint16_t sidx = note_step(n->tick, cl->cap, tps);
                if (!step_trig_pass(cl, sidx, pass, &fx->rng)) continue;
                const int wri = (n->pad[1] & (FL_PAD_KEY | FL_PAD_OWN)) != 0;
                uint32_t gate = drum && wri ? n->gate : compute_effective_gate_ticks(tps, n->gate, (uint8_t)len_mode, fx->gate_time);
                if (gate < 1) gate = 1;
                const uint8_t r = cl->step_ratchet[sidx] < 2 ? 1 : cl->step_ratchet[sidx];
                const uint32_t sub = r > 1 ? tps / r : 0;
                uint32_t g = r > 1 ? (sub ? sub : 1) : gate;
                if (drum && !wri) g = bake_drum_hit_len(g, fx->gate_time);
                if (g > 65535u) g = 65535u;
                bake_note_t b = { x, (uint16_t)g, n->pitch, n->vel, n->pitch, cl->step_xrev[sidx], cl->step_xsemi[sidx],
                                  cl->step_xstart[sidx], cl->step_xlen[sidx] };
                b.p0 = n->pad[0]; b.p1 = n->pad[1];
                if (!drum && n->pad[0] && n->pad[0] <= cl->xs_n) {     /* a Slicer note's own sound */
                    const uint8_t *xs = cl->xs[n->pad[0] - 1];
                    b.xrev = xs[0]; b.xsemi = xs[1]; b.xstart = xs[2]; b.xlen = xs[3]; b.xvg = xs[4];
                }
                for (int k = 0; ok && k < r; k++) {        /* (a late note's last hits ring into the next pass, as they play) */
                    b.tick = x + (uint32_t)k * sub;
                    if (b.tick >= span) break;
                    ok = bkr_put(out, &b, pass);
                    if (ok) out->v[out->n - 1].st = x;
                }
            }
        }
        if (++tis >= tps) {
            uint16_t ns; int8_t pp; uint8_t wrapped;
            tis = 0;
            advance_clip_step(step, cl->loop_start, cl->length, cl->playback_dir, cl->playback_audio_reverse, cl->pp_dir_state, &ns, &pp, &wrapped);
            cl->pp_dir_state = pp;
            step = ns;
            if (wrapped) { pass++; sim->fl[x + 1] |= BAKE_SIM_WRAP; }
        }
    }
    free(at);
    if (ok && sim->cuts) {                                 /* (a ratchet's hits still to come when Direction turns: gone) */
        int k = n0;
        for (int i = n0; i < out->n; i++)
            if (bake_cut_after(out->v[i].st) > out->v[i].b.tick) out->v[k++] = out->v[i];
        out->n = k;
    }
    g_bake_sim = NULL;
    if (!ok) return 0;
    if (span <= clip_ticks && clip_ticks - span < tps)
        for (uint32_t i = 0; i < cl->note_count; i++) {
            const note_t *n = &cl->notes[i];
            if (!n->active || n->tick < clip_ticks || (n->pad[1] & FL_PAD_TAIL) != FL_PAD_TAIL) continue;
            bake_note_t b = { span + (n->tick - clip_ticks), n->gate, n->pitch, n->vel, n->pitch };
            b.p0 = n->pad[0]; b.p1 = n->pad[1];
            if (!bkr_put(out, &b, 0)) return 0;
        }
    return 1;
}

/* A clip's effects leave its notes as they are (no copy, no echo, no
 * arpeggio, no change of pitch or level): the marks of written-in notes can
 * stay as well. (Len, Gate and quantize move a note, not how it is struck.) */
static int bkr_plain_fx(const clip_pfx_params_t *p) {
    clip_pfx_params_t a = *p, d;
    clip_pfx_params_init(&d);
    a.gate_time = d.gate_time; a.note_length_mode = d.note_length_mode; a.quantize = d.quantize;
    return fl_pfx_same(&a, &d);
}

static int bkr_reps(const play_fx_t *fx, const bake_sim_t *sim) {      /* the most echoes one note makes */
    int reps = fx->repeat_times > 0 && fx->delay_level > 0 ? fx->repeat_times : 0;
    if (sim->v[12] || sim->v[13]) {
        reps = sim->v[13] ? 0 : fx->repeat_times;
        for (uint32_t x = 0; sim->v[13] && x < sim->n; x++) if (sim->v[13][x] > reps) reps = sim->v[13][x];
    }
    return reps;
}
/* FEEDER: notes (as they are struck) through the track's effects: NOTE FX and
 * HARMONY, then the delay over the whole span, then SEQ ARP — into r->out,
 * ticks up to `span`, an echo past it as the copy's tail. `drum`: a lane's (no
 * pitch effects, no arpeggio; `lane` noted in xrev). `note_gate`: as
 * bake_stage_midi_dly's. `plain`: the effects change nothing, so a written-in
 * note's mark stays. Appended to r (a drum clip: one call per lane). 0 = no
 * room. */
static int bkr_effects(seq8_instance_t *inst, bkr_list_t *in, const bk_res_t *res, play_fx_t *fx, int drum,
                       int lane, int note_gate, int plain, uint8_t lane_note, bake_res_t *r) {
    const uint32_t span = res->span;
    const int sa = (int)inst->scale_aware;
    const bake_sim_t *sim = &res->sim;
    const int arp = !drum && (fx->arp.style || sim->v[20]);      /* (on the whole way, or now and then) */
    const int reps = bkr_reps(fx, sim);
    bake_note_t *a = NULL, *b = NULL;
    int na = 0, ok = 1;
    for (int k = 1; k < BAKE_SETS; k++) if (sim->v[k] && k != 4 && k != 5) plain = 0;
    qsort(in->v, (size_t)in->n, sizeof in->v[0], bkr_cmp);
    const size_t gcap = (size_t)in->n * (drum ? 1 : MAX_GEN_NOTES) + 1;
    size_t cap = gcap * (size_t)(1 + reps) + 1;
    if (arp && cap < LP_ROOM) cap = LP_ROOM;
    if (arp) cap *= 2;                                 /* (a[]: an off of its own for a note that ends past the arpeggiator) */
    a = (bake_note_t *)malloc(cap * sizeof *a);
    b = (bake_note_t *)malloc(cap * sizeof *b);
#define BKR_OUT(note) do {                                                            \
        if (r->n >= r->out_cap) {                                                      \
            const int c2 = r->out_cap ? r->out_cap * 2 : 1024;                         \
            bake_note_t *g2 = (bake_note_t *)realloc(r->out, (size_t)c2 * sizeof *g2); \
            if (!g2) { ok = 0; break; }                                                \
            r->out = g2; r->heap = g2; r->out_cap = c2;                                \
        }                                                                              \
        r->out[r->n] = (note);                                                         \
        if (drum) r->out[r->n].xrev = (uint8_t)lane;                                   \
        r->n++;                                                                        \
    } while (0)
    if (!a || !b) ok = 0;
    g_bake_sim = sim;
    uint32_t pass = UINT32_MAX;
    for (int i = 0; ok && i < in->n; i++) {
        bake_note_t s = in->v[i].b;
        uint8_t gen[MAX_GEN_NOTES];
        int gc = 1;
        const int sub = in->v[i].st != s.tick;
        bake_fx_at(fx, s.tick - (uint32_t)sub);
        if (in->v[i].pass != pass) { pass = in->v[i].pass; fx->note_random_walk = 0; }   /* a fresh walk each pass */
        if (s.p1 == 0 || (s.p1 & FL_PAD_KEY)) {
            s.vel = (uint8_t)clamp_i((int)s.vel + fx->velocity_offset, 1, 127);
            if (drum) gen[0] = lane_note;
            else gc = pfx_build_gen_notes(inst, sa, fx, (int)s.pitch, 0 /* transpose is not baked */, gen);
            for (int g = 0; g < gc; g++) {
                bake_note_t x = s;
                x.pitch = gen[g]; x.prim = gen[0];
                if (!plain) x.p1 = 0;
                if (plain && x.p1) { BKR_OUT(x); continue; }   /* (its own strike, as it is: no echo to make) */
                x.p0 = sub ? BAKE_SUB : 0;
                a[na++] = x;
            }
            continue;
        }
        /* a written-in echo's or arpeggio's note, a stray off, a tail: past
         * the effects (a tail past NOTE FX too, as song_tail_out sends it) */
        if (!drum && s.tick < span && pfx_build_gen_notes(inst, sa, fx, (int)s.pitch, 0, gen) > 0) s.pitch = gen[0];
        BKR_OUT(s);
    }
    if (ok && na) {
        uint32_t aend = span;
        /* the span plays once: nothing wraps onto its start (clip_ticks 0) */
        const int n = bake_stage_midi_dly(inst, sa, note_gate, fx, 0, UINT32_MAX, a, na, b, (int)(arp ? cap / 2 : cap));
        bake_note_t *gh = a + cap / 2;
        int k = 0, ng = 0, nd = 0;
        for (int i = 0; ok && i < n; i++) {
            const uint32_t end = b[i].tick + b[i].gate;
            if (!arp || !bake_set_at(20, bake_fx_tick(&b[i]), fx->arp.style)) {        /* (not the arpeggiator's) */
                if (arp && bake_set_at(20, end, fx->arp.style)) {            /* (its off goes to one come on since) */
                    gh[ng] = b[i]; gh[ng++].p0 = BAKE_OFF;
                    if (end + 1u > aend) aend = end + 1u;
                }
                b[i].p0 = 0;
                if (b[i].tick >= span) { b[i].p1 = FL_PAD_TAIL; BKR_OUT(b[i]); }   /* (tails first, as a copy baked again has them) */
                else b[nd++] = b[i];
                continue;
            }
            if (end >= span && b[i].tick < span) {
                /* SEQ ARP lets go of all it holds as the song leaves the
                 * region, before its step there; the note's own off still
                 * comes at its end, and takes one source of its pitch from
                 * what the echoes hold by then */
                bake_note_t e = b[i];
                e.tick = span; e.gate = (uint16_t)(end - span); e.p0 = BAKE_OFF;
                gh[ng++] = e;
                b[i].gate = (uint16_t)(span - b[i].tick > 1u ? span - b[i].tick - 1u : 1u);
            }
            if (b[i].tick + b[i].gate + 1u > aend) aend = b[i].tick + b[i].gate + 1u;
            a[k++] = b[i];
        }
        for (int i = 0; ok && i < nd; i++) BKR_OUT(b[i]);
        for (int i = 0; i < ng; i++) a[k++] = gh[i];
        if (ok && arp && k && !g_bake_fail) {
            /* its clock the song's at the copy's tick 0 (under a cycle of every
             * rate, 384 ticks), its pattern afresh on each pass of the clip */
            g_bake_arp_at = (res->at % 384u + 384u - res->from % 384u) % 384u;
            const int m = bake_stage_arp_out(inst, fx, aend, a, k, b, (int)cap, 0);
            g_bake_arp_at = 0;
            for (int i = 0; ok && i < m; i++) {
                /* (past the end SEQ ARP still plays the echoes it holds: its
                 * notes, handed on past the arpeggiator as they went out) */
                if (b[i].tick >= span) { b[i].p1 = FL_PAD_TAIL | FL_PAD_ARPT; b[i].p0 = 0; }
                else if (b[i].tick + b[i].gate > span) b[i].gate = (uint16_t)(span - b[i].tick);   /* (a Gate over 100 %: let go there as well) */
                BKR_OUT(b[i]);
            }
        }
    }
    g_bake_sim = NULL;
#undef BKR_OUT
    free(a); free(b);
    return ok && !g_bake_fail;
}

/* The steps clip storage needs for what r holds in lane `l` (-1: a melodic
 * clip): its length, its tail, and its notes. */
static uint32_t bkr_need(const bake_res_t *r, int l, uint32_t span, uint16_t tps) {
    const uint32_t len = bkr_len(span, tps);
    uint32_t steps = len, n = 0;
    for (int i = 0; i < r->n; i++) {
        const bake_note_t *b = &r->out[i];
        if (l >= 0 && b->xrev != l) continue;
        n++;
        if (b->tick >= span) {
            const uint32_t s = len + (b->tick - span) / tps + 1u;
            if (s > steps) steps = s;
        }
    }
    const uint32_t ns = lp_note_steps(n);
    return ns > steps ? ns : steps;
}

/* FEEDER: the notes of r are the job's result: the room each lane takes; a
 * tail past what a clip can ever reach goes. 0 = more notes than a clip
 * grown all the way holds. */
static int bkr_settle(bk_res_t *res, const uint16_t *tps) {
    bake_res_t *r = &res->r;
    const int drum = res->kind != BK_MEL;
    int k = 0;
    for (int i = 0; i < r->n; i++) {
        const uint16_t tp = tps[drum ? r->out[i].xrev : 0];
        if (r->out[i].tick >= res->span && bkr_len(res->span, tp) + (r->out[i].tick - res->span) / tp + 1u > CLIP_CAP_MAX) continue;
        r->out[k++] = r->out[i];
        if (drum) r->lmask |= 1u << r->out[i].xrev;
    }
    r->n = k;
    for (int l = 0; l < (drum ? DRUM_LANES : 1); l++) {
        if (drum && !((r->lmask >> l) & 1u)) continue;
        res->lane_n[l] = bkr_need(r, drum ? l : -1, res->span, tps[l]);
        if (res->lane_n[l] > CLIP_CAP_MAX) return 0;
    }
    return 1;
}

static void bkr_mel_fx(const clip_t *cl, int t, play_fx_t *fx) {
    pfx_init_defaults(fx);
    pfx_apply_params(fx, &cl->pfx_params);
    fx->track_idx = (uint8_t)t;
    fx->route     = ROUTE_SCHWUNG;
    fx->rng       = 0xDEADBEEFu;
    if (g_inst && bake_no_echo(g_inst, t)) { fx->arp.style = 0; fx->repeat_times = 0; }   /* (no SEQ ARP on Audio either) */
}
static int bkr_lane_plain(const drum_pfx_params_t *p) {
    return p->velocity_offset == 0 && !(p->repeat_times > 0 && p->delay_level > 0);
}

/* FEEDER: the job's copy baked (bk_bake). 0 = no room (res->over: too many
 * notes). */
static int bkr_bake(seq8_instance_t *inst, bk_res_t *res) {
    uint16_t tps[DRUM_LANES] = { 0 };
    bkr_list_t raw = { 0 };
    bkr_sets_t sets = { 0 };
    uint64_t sh = 0;
    play_fx_t fx;
    int ok = bkr_sets_snap(inst, res->t, res->c, res->kind, &sets, &sh);
    if (!ok) return 0;
    g_bake_off = 1; g_bake_fail = 0;
    if (res->kind == BK_MEL) {
        clip_t *s = bk_clip_snap(&inst->tracks[res->t].clips[res->c]);
        if (s) {
            bk_clip_own(inst, res->t, res->c, s);
            res->hash = bk_clip_hash(BK_H0, inst, s, -1);
            bkr_mel_fx(s, res->t, &fx);
            tps[0] = bkr_tps(res->span, s->ticks_per_step);
            ok = bkr_collect(inst, res->t, res->c, &sets, s, res->from, res->span, s->pfx_params.note_length_mode, &fx, 0, &res->sim, &raw)
              && bkr_effects(inst, &raw, res, &fx, 0, 0, 1, bkr_plain_fx(&s->pfx_params), 0, &res->r);
            free(s);
        } else ok = 0;
    } else {
        const drum_clip_t *dc = __atomic_load_n(&inst->tracks[res->t].drum_clips[res->c], __ATOMIC_ACQUIRE);
        uint64_t h = BK_H0;
        for (int l = 0; dc && ok && l < DRUM_LANES; l++) {
            if (res->kind == BK_LANE && l != res->lane) continue;
            drum_lane_t *s = bk_lane_snap(dc, l);
            if (!s) { ok = 0; break; }
            bk_clip_own(inst, res->t, res->c, &s->clip);
            h = bk_lane_hash(h, inst, s, res->t, l, -1);
            bake_post_drum_fx(s, res->t, &fx);
            tps[l] = bkr_tps(res->span, s->clip.ticks_per_step);
            raw.n = 0;
            ok = bkr_collect(inst, res->t, res->c, &sets, &s->clip, res->from, res->span, s->pfx_params.note_length_mode, &fx, 1, &res->sim, &raw)
              && bkr_effects(inst, &raw, res, &fx, 1, l, 0, bkr_lane_plain(&s->pfx_params),
                             __atomic_load_n(&inst->tracks[res->t].drum_lane_note[l], __ATOMIC_RELAXED), &res->r);
            free(s);
        }
        if (!dc) ok = 0;
        res->hash = h;
    }
    res->hash += sh;
    g_bake_off = 0;
    free(raw.v);
    bkr_sets_free(&sets);
    if (ok && !bkr_settle(res, tps)) { res->over = 1; ok = 0; }
    return ok;
}

/* ---- through the track's POST MIDI FX module (seq8_bake_post.c) ---- */

/* FEEDER, step 1: what the region's copy plays, as the module's events. A
 * written-in echo or tail is past the module as it is past the effects: kept
 * aside in r. */
static int bkr_print_collect(seq8_instance_t *inst, bk_res_t *res, uint8_t ch) {
    const seq8_track_t *tr = &inst->tracks[res->t];
    bp_list_t ev = { 0 };
    bkr_list_t raw = { 0 };
    bkr_sets_t sets = { 0 };
    uint64_t sh = 0;
    play_fx_t fx;
    int ok = bkr_sets_snap(inst, res->t, res->c, res->kind, &sets, &sh);
    const int drum = res->kind == BK_DCLIP;
    if (!ok) return 0;
    if (drum) {
        const drum_clip_t *dc = __atomic_load_n(&tr->drum_clips[res->c], __ATOMIC_ACQUIRE);
        uint64_t h = BK_H0;
        if (!dc) { bkr_sets_free(&sets); return 0; }
        for (int l = 0; l < DRUM_LANES; l++) if (!(res->pl[l] = bk_lane_snap(dc, l))) { bkr_sets_free(&sets); return 0; }   /* (bk_res_free) */
        bk_lanes_own(inst, res->t, res->c, res->pl);
        for (int l = 0; l < DRUM_LANES; l++) h = bk_lane_hash(h, inst, res->pl[l], res->t, l, -1);
        res->hash = h;
    } else {
        if (!(res->ps = bk_clip_snap(&tr->clips[res->c]))) { bkr_sets_free(&sets); return 0; }
        bk_clip_own(inst, res->t, res->c, res->ps);
        res->hash = bk_clip_hash(BK_H0, inst, res->ps, -1);
    }
    res->hash += sh;
    for (int l = 0; ok && l < (drum ? DRUM_LANES : 1); l++) {
        const uint8_t note = drum ? __atomic_load_n(&tr->drum_lane_note[l], __ATOMIC_RELAXED) : 0;
        raw.n = 0;
        if (drum) bake_post_drum_fx(res->pl[l], res->t, &fx); else bkr_mel_fx(res->ps, res->t, &fx);
        ok = bkr_collect(inst, res->t, res->c, &sets, drum ? &res->pl[l]->clip : res->ps, res->from, res->span,
                         drum ? res->pl[l]->pfx_params.note_length_mode : res->ps->pfx_params.note_length_mode, &fx, drum, &res->sim, &raw);
        int own = 0;
        for (int i = 0; ok && i < raw.n; i++) {
            const bake_note_t *b = &raw.v[i].b;
            if (b->p1 && !(b->p1 & FL_PAD_KEY)) { raw.v[own++] = raw.v[i]; continue; }
            ok = bp_put(&ev, b->tick, b->tick + b->gate, drum ? note : b->pitch, b->vel);
        }
        raw.n = own;
        if (ok && own) ok = bkr_effects(inst, &raw, res, &fx, drum, l, 0, 0, note, &res->r);
    }
    bkr_sets_free(&sets);
    for (int l = 0; l < DRUM_LANES; l++) if (res->pl[l]) bp_detach(&res->pl[l]->clip);
    if (res->ps) bp_detach(res->ps);
    res->ptotal = res->span;
    if (ok) ok = (res->pev = bp_events(&ev, ch, &res->pev_n)) != NULL;
    free(ev.v); free(raw.v);
    return ok;
}

/* The module's output as notes; whatever is still open ends at `end`. 0 = no
 * room. */
static int bkr_pair(const move_midi_fx_offline_ev_t *out, int n, uint32_t end, bkr_list_t *got) {
    uint32_t open_at[128];
    uint8_t open_vel[128], is_open[128] = { 0 };
    int ok = 1;
    for (int i = 0; ok && i <= n + 127; i++) {
        /* (the last 128: the ones still open) */
        const uint8_t st = i < n ? (uint8_t)(out[i].status & 0xF0) : 0x80, p = i < n ? out[i].d1 : (uint8_t)(i - n);
        const uint32_t at = i < n ? out[i].tick : end;
        if (p > 127 || (st != 0x90 && st != 0x80)) continue;
        if (is_open[p]) {
            uint32_t g = at > open_at[p] ? at - open_at[p] : 1;
            if (g > 65535u) g = 65535u;
            const bake_note_t b = { open_at[p], (uint16_t)g, p, open_vel[p], p };
            ok = bkr_put(got, &b, 0);
            is_open[p] = 0;
        }
        if (st == 0x90 && out[i].d2 > 0) { is_open[p] = 1; open_at[p] = at; open_vel[p] = out[i].d2; }
    }
    return ok;
}

/* FEEDER, step 3: the module's output through the track's effects. What it
 * still plays past the region's end rings on as the copy's tail, as live. */
static int bkr_print_finish(seq8_instance_t *inst, bk_res_t *res, const move_midi_fx_offline_ev_t *out, int n) {
    const int drum = res->kind == BK_DCLIP;
    bkr_list_t got = { 0 }, one = { 0 };
    uint16_t tps[DRUM_LANES] = { 0 };
    play_fx_t fx;
    int ok = bkr_pair(out, n, res->span, &got);
    if (!drum) {
        bkr_mel_fx(res->ps, res->t, &fx);
        tps[0] = bkr_tps(res->span, res->ps->ticks_per_step);
        ok = ok && bkr_effects(inst, &got, res, &fx, 0, 0, 0, 0, 0, &res->r);
    } else {
        uint8_t note[DRUM_LANES];
        for (int l = 0; l < DRUM_LANES; l++) note[l] = __atomic_load_n(&inst->tracks[res->t].drum_lane_note[l], __ATOMIC_RELAXED);
        uint32_t seen[4] = { 0 };
        for (int l = 0; ok && l < DRUM_LANES; l++) {
            tps[l] = bkr_tps(res->span, res->pl[l]->clip.ticks_per_step);
            const uint8_t p = note[l] & 0x7F;
            if ((seen[p >> 5] >> (p & 31)) & 1u) continue;         /* (a note two lanes have: the first's) */
            seen[p >> 5] |= 1u << (p & 31);
            one.n = 0;
            for (int i = 0; ok && i < got.n; i++)
                if (got.v[i].b.pitch == p) ok = bkr_put(&one, &got.v[i].b, 0);
            if (!one.n) continue;
            bake_post_drum_fx(res->pl[l], res->t, &fx);
            ok = ok && bkr_effects(inst, &one, res, &fx, 1, l, 0, 0, p, &res->r);
        }
    }
    free(got.v); free(one.v);
    if (ok && !bkr_settle(res, tps)) { res->over = 1; ok = 0; }
    return ok;
}

/* ---- the SPI thread's side ---- */

/* The copy (each lane the result hits) holds it? 1 yes, 0 asked (next block),
 * -1 the song's memory refused. */
static int bkr_grown(seq8_instance_t *inst, const bk_res_t *r) {
    const int t = inst->bk_t, c = inst->bk_c;
    if (r->kind != BK_MEL) {
        int wait = 0;
        for (int l = 0; l < DRUM_LANES; l++) {
            if (!((r->r.lmask >> l) & 1u)) continue;
            const int g = bk_lane_grown(inst, t, c, l, r->lane_n[l]);
            if (g < 0) return -1;
            if (!g) wait = 1;
        }
        return !wait;
    }
    const clip_t *cl = &inst->tracks[t].clips[c];
    const uint32_t need = bk_round(r->lane_n[0]);
    if (cl->cap >= need) return 1;
    if (inst->cb_refused[t][c] && inst->bk_asked) return -1;
    if ((!inst->cb_pending[t][c] || inst->cb_refused[t][c]) && clip_grow_request(inst, t, c, need)) inst->bk_asked = 1;
    return 0;
}

/* One note into clip cl, a tail past its length (the copy ends on a step, the
 * region maybe before it: a tail is as far past either). */
static int bkr_insert(clip_t *cl, const bake_note_t *b, uint32_t span, uint16_t gate) {
    const uint32_t end = (uint32_t)cl->length * cl->ticks_per_step;
    const uint32_t tick = b->tick >= span ? end + (b->tick - span) : b->tick;
    if (tick >= (uint32_t)cl->cap * cl->ticks_per_step) return -1;
    const int k = clip_insert_note(cl, tick, gate, b->pitch, b->vel);
    if (k >= 0) { cl->notes[k].pad[0] = b->p1 ? b->p0 : 0; cl->notes[k].pad[1] = b->p1; }
    return k;
}

/* The result written into the copy: its notes, the region's length, its
 * effects reset (a lane's Gate kept, as any drum bake keeps it). */
static void bkr_write(seq8_instance_t *inst, const bk_res_t *res) {
    const int t = res->t, c = res->c;
    const bake_res_t *r = &res->r;
    seq8_track_t *tr = &inst->tracks[t];
    bkr_sets_drop(inst, t, c, res->kind);
    if (res->kind == BK_MEL) {
        clip_t *cl = &tr->clips[c];
        const uint16_t tps = bkr_tps(res->span, cl->ticks_per_step), len = bkr_len(res->span, tps);
        const int slc = tr->pad_mode == PAD_MODE_SLICER;
        /* (its automation keeps the window it was written over: bake_clip_write) */
        if (len != cl->length || cl->loop_start != 0 || tps != cl->ticks_per_step)
            pa_pin_clip_length(inst, t, c, (uint32_t)cl->loop_start * cl->ticks_per_step, (uint32_t)cl->length * cl->ticks_per_step);
        clip_init(cl);
        cl->ticks_per_step = tps;
        cl->length = len;
        for (int i = 0; i < r->n; i++) bkr_insert(cl, &r->out[i], res->span, r->out[i].gate);
        clip_build_steps_from_notes(cl);
        if (slc) {
            /* each note's own sound: its step's, where the step is free to
             * hold it, else its own in the clip's list */
            int k = 0;
            for (int i = 0; i < r->n; i++) {
                const bake_note_t *b = &r->out[i];
                if (b->tick >= res->span) continue;
                const uint16_t d = note_step(b->tick, cl->cap, tps);
                cl->step_xrev[d] = b->xrev; cl->step_xsemi[d] = b->xsemi; cl->step_xstart[d] = b->xstart; cl->step_xlen[d] = b->xlen;
            }
            for (int i = 0; i < r->n && k < cl->note_count; i++, k++) {
                const bake_note_t *b = &r->out[i];
                const uint8_t x[5] = { b->xrev, b->xsemi, b->xstart, b->xlen, b->xvg };
                note_t *n = &cl->notes[k];
                const uint16_t d = note_step(n->tick, cl->cap, tps);
                n->pad[0] = 0;
                if (b->tick >= res->span) continue;
                if (x[0] == cl->step_xrev[d] && x[1] == cl->step_xsemi[d] && x[2] == cl->step_xstart[d] && x[3] == cl->step_xlen[d] && !x[4]) continue;
                int q = 0;
                while (q < cl->xs_n && memcmp(cl->xs[q], x, 5)) q++;
                if (q == cl->xs_n) {
                    if (cl->xs_n >= CLIP_XS) continue;
                    memcpy(cl->xs[cl->xs_n++], x, 5);
                }
                n->pad[0] = (uint8_t)(q + 1);
            }
        }
    } else {
        drum_clip_t *dc = tr->drum_clips[c];
        for (int l = 0; l < DRUM_LANES; l++) {
            if (res->kind == BK_LANE && l != res->lane) continue;
            if (!((r->lmask >> l) & 1u) && !dl_owned(dc, l)) continue;   /* (never used) */
            drum_lane_t *dl = dl_w(inst, dc, l);
            if (!dl) continue;
            const uint16_t tps = bkr_tps(res->span, dl->clip.ticks_per_step), len = bkr_len(res->span, tps);
            const int gate = res->print ? 100 : dl->pfx_params.gate_time;
            clip_init(&dl->clip);
            dl->clip.ticks_per_step = tps;
            dl->clip.length = len <= dl->clip.cap ? len : dl->clip.cap;
            drum_pfx_params_init(&dl->pfx_params);
            dl->pfx_params.gate_time = gate;
            for (int i = 0; i < r->n; i++) {
                const bake_note_t *b = &r->out[i];
                if (b->xrev == l) bkr_insert(&dl->clip, b, res->span, b->p1 ? b->gate : bake_drum_gate_for(b->gate, gate));
            }
            clip_build_steps_from_notes(&dl->clip);
        }
    }
    if (c == (int)tr->active_clip) pfx_sync_from_clip(tr);
    inst->state_dirty = 1;
}

/* What the job bakes of clip c of track t, a region's copy (bk_span, bk_from,
 * bk_at): its span, 0 = no region plays it. */
static uint32_t bkr_aim(seq8_instance_t *inst, int t, int c) {
    return inst->bk_span = song_copy_span(inst, t, c, &inst->bk_from, &inst->bk_at);
}

/* The bake key on a hidden row. 0 = no region plays it. */
static int bkr_start(seq8_instance_t *inst, int kind, int t, int c, int lane, uint32_t seq) {
    if (!song_copy_span(inst, t, c, NULL, NULL)) return 0;
    bk_start(inst, kind, t, c, lane, 1, 0, 0, seq);
    bkr_aim(inst, t, c);
    inst->bk_cap = 0;                              /* (grown once its result is known: bkr_grown) */
    return 1;
}
