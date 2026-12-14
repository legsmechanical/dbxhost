/* seq8_bake_post.c — the OFFLINE bake of a clip whose track has a POST MIDI
 * FX module in play (Josh, 2026-10-15: "making post midifx module bake
 * offline"). #include'd into seq8.c's translation unit after seq8_bake.c.
 *
 * Live, a POST module runs FIRST: what the clip plays goes into it raw (its
 * timing, direction, ratchets, trig conditions and note length already
 * decided), and what it plays back goes through the track's own effects.
 * The print does the same. It is a bake job (seq8_bake.c, "The bake job",
 * bk_print), so a clip of any length prints whole, as far as it can grow:
 *
 *   0. room, as the bake's: the clip grown to the span, its Undo room made;
 *   1. the feeder copies the clip and collects its RAW notes for N passes
 *      (bp_collect), as on/off events, on the heap;
 *   2. the SPI thread hands them to the host's offline job
 *      (move_host_ext_v1_t.midi_fx_offline_begin, which borrows them), which
 *      runs a private copy of the module against a virtual transport on its
 *      own thread, and polls it (bp_step);
 *   3. the feeder takes the module's output (midi_fx_offline_take) and
 *      finishes it (bp_finish): pairs it into notes, runs the track's own
 *      effects on them as the offline bake does (NOTE FX / HARMZ, then MIDI
 *      delay and SEQ ARP over the whole span) into a bake result;
 *   4. the SPI thread writes it as the bake job writes its own, once what
 *      it was collected from is unchanged (the hash) — one undo step. The UI
 *      then bypasses the module, so the clip does not play through it twice.
 *
 * A DRUM clip the same way, as the drum bake does: every lane's hits go in
 * as the lane's note; what comes back plays on the lane whose note it is
 * (a pitch no lane has is dropped, as it is live), with that lane's effects,
 * over a span as long as the longest lane's cycle times N. */

#define BAKE_POST_TAIL_TICKS  (TICKS_PER_STEP * 16)   /* a bar past the Stop, for late note-offs */

typedef struct { uint32_t on, off; uint8_t pitch, vel; } bake_post_note_t;
/* FEEDER: a list grown on the heap as it fills */
typedef struct { bake_post_note_t *v; int n, cap; } bp_list_t;
static int bp_put(bp_list_t *l, uint32_t on, uint32_t off, uint8_t pitch, uint8_t vel) {
    if (l->n >= l->cap) {
        const int cap = l->cap ? l->cap * 2 : 1024;
        bake_post_note_t *g = (bake_post_note_t *)realloc(l->v, (size_t)cap * sizeof *g);
        if (!g) return 0;
        l->v = g; l->cap = cap;
    }
    l->v[l->n++] = (bake_post_note_t){ on, off, pitch, vel };
    return 1;
}

static int bake_post_note_cmp(const void *a, const void *b) {
    const bake_post_note_t *x = a, *y = b;
    if (x->on != y->on) return x->on < y->on ? -1 : 1;
    return (int)x->pitch - (int)y->pitch;
}
/* tick order; at one tick, note-offs first (a note re-struck on its own
 * end lands after its release) */
static int bake_post_ev_cmp(const void *a, const void *b) {
    const move_midi_fx_offline_ev_t *x = a, *y = b;
    int xo, yo;
    if (x->tick != y->tick) return x->tick < y->tick ? -1 : 1;
    xo = (x->status & 0xF0) == 0x80; yo = (y->status & 0xF0) == 0x80;
    return yo - xo;
}

/* The span a print of clip cl covers, N passes: its length in steps (at most
 * `max_len`, the steps its clip grows to) and ticks. */
static void bake_post_span(const clip_t *cl, int loops, uint32_t max_len, uint16_t *len_steps, uint32_t *ticks, uint16_t *tps_out) {
    const uint16_t tps = cl->ticks_per_step ? cl->ticks_per_step : (uint16_t)TICKS_PER_STEP;
    const uint16_t cycle_steps = playback_cycle_steps(cl->playback_dir, cl->playback_audio_reverse, cl->length);
    *len_steps = (uint16_t)clamp_i((int)cycle_steps * loops, 1, (int)max_len);
    *ticks = (uint32_t)*len_steps * tps;
    *tps_out = tps;
}

/* FEEDER, step 1: what the clip PLAYS into the module, N passes over
 * `total` ticks: the notes in the loop window at their directional
 * positions, ratchets, quantize and trig conditions, each at its own length
 * (Len, Gate) — and none of the track's pitch / velocity effects, which come
 * after the module. Read from the feeder's copy, into `raw`. 0 = no room. */
static int bake_post_collect(const clip_t *cl, int loops, uint32_t total, bp_list_t *raw) {
    play_fx_t fx;
    const uint16_t tps = cl->ticks_per_step ? cl->ticks_per_step : (uint16_t)TICKS_PER_STEP;
    const uint16_t cycle_steps = playback_cycle_steps(cl->playback_dir, cl->playback_audio_reverse, cl->length);
    const uint32_t clip_ticks  = (uint32_t)cl->length * tps;
    const uint32_t win_start   = (uint32_t)cl->loop_start * tps;
    const uint32_t cycle_ticks = (uint32_t)cycle_steps * tps;
    int i, loop;

    pfx_init_defaults(&fx);
    pfx_apply_params(&fx, &cl->pfx_params);
    fx.rng = 0xDEADBEEFu;                 /* the offline bake's own seed */
    for (loop = 0; loop < loops; loop++) {
        const uint32_t loop_off = (uint32_t)loop * cycle_ticks;
        for (i = 0; i < cl->note_count; i++) {
            const note_t *n = &cl->notes[i];
            uint32_t rel, gate, pos[2];
            uint16_t sidx, sub_interval, final_gate;
            uint8_t  ratch;
            int ei, k, np;
            if (n->suppress_until_wrap) continue;
            if (n->tick < win_start || n->tick >= win_start + clip_ticks) continue;
            sidx = note_step(n->tick, cl->cap, tps);
            if (!step_trig_pass(cl, sidx, (uint32_t)loop, &fx.rng)) continue;
            rel  = n->tick - win_start;
            gate = compute_effective_gate_ticks(tps, n->gate, cl->pfx_params.note_length_mode, fx.gate_time);
            if (gate < 1) gate = 1;
            np = compute_bake_emit_positions(cl->playback_dir, cl->playback_audio_reverse, cl->length, tps, rel, gate, pos);
            ratch = cl->step_ratchet[sidx]; if (ratch < 2) ratch = 1;
            sub_interval = ratch > 1 ? (uint16_t)(tps / ratch) : 0;
            final_gate   = ratch > 1 ? (sub_interval ? sub_interval : 1) : (uint16_t)gate;
            for (ei = 0; ei < np; ei++) {
                const uint32_t q = bake_apply_quantize(pos[ei], tps, cycle_steps, fx.quantize);
                for (k = 0; k < ratch; k++) {
                    const uint32_t at = q + (uint32_t)k * sub_interval;
                    if (at >= cycle_ticks) break;
                    if (loop_off + at >= total) continue;
                    if (!bp_put(raw, loop_off + at, loop_off + at + final_gate, n->pitch, n->vel)) return 0;
                }
            }
        }
    }
    return 1;
}

/* FEEDER: the notes as on/off events, tick order, on the heap. A pitch
 * struck again while it still sounds is released first (the live raw path
 * does the same: the module never holds two of one note). NULL = no room. */
static move_midi_fx_offline_ev_t *bp_events(bp_list_t *raw, uint8_t ch, int *ne_out) {
    move_midi_fx_offline_ev_t *ev;
    int i, ne = 0;
    *ne_out = 0;
    qsort(raw->v, (size_t)raw->n, sizeof raw->v[0], bake_post_note_cmp);
    for (i = 0; i < raw->n; i++) {         /* one of a pitch at a time: a re-strike cuts the one before it short */
        int j;
        for (j = i + 1; j < raw->n; j++) {
            if (raw->v[j].on >= raw->v[i].off) break;
            if (raw->v[j].pitch == raw->v[i].pitch) { raw->v[i].off = raw->v[j].on; break; }
        }
    }
    ev = (move_midi_fx_offline_ev_t *)malloc((size_t)(raw->n ? raw->n * 2 : 1) * sizeof *ev);
    if (!ev) return NULL;
    for (i = 0; i < raw->n; i++) {
        ev[ne++] = (move_midi_fx_offline_ev_t){ raw->v[i].on,  (uint8_t)(0x90 | ch), raw->v[i].pitch, raw->v[i].vel, 3 };
        ev[ne++] = (move_midi_fx_offline_ev_t){ raw->v[i].off, (uint8_t)(0x80 | ch), raw->v[i].pitch, 0, 3 };
    }
    qsort(ev, (size_t)ne, sizeof ev[0], bake_post_ev_cmp);
    *ne_out = ne;
    return ev;
}

/* The room a print's notes take, at a span of `len` steps: what its clip
 * holds grown that far (at least the 256-step clip's four bakes' worth). */
static int bp_room(uint16_t len) {
    const size_t n = CLIP_NOTE_CAP(bk_round(len > SEQ_STEPS ? len : SEQ_STEPS));
    return n > (size_t)BAKE_BUF * 4 ? (int)n : BAKE_BUF * 4;
}

/* FEEDER, step 3: the module's output, through the track's own effects, as
 * the clip's bake result (its notes, the span's length). 0 = no room. */
static int bp_finish_mel(seq8_instance_t *inst, bk_res_t *res, const move_midi_fx_offline_ev_t *out, int n) {
    const clip_t *cl = res->ps;
    const uint32_t total = res->ptotal;
    const int wrap = res->wrap, cap = bp_room(res->plen);
    const int scale_aware = (int)inst->scale_aware;
    play_fx_t fx;
    int i, si, a = 0, k = 0;
    uint32_t open_at[128];
    uint8_t  open_vel[128], is_open[128];
    bake_note_t *bp_a = (bake_note_t *)malloc((size_t)cap * sizeof *bp_a);
    bake_note_t *bp_b = (bake_note_t *)malloc((size_t)cap * sizeof *bp_b);
    if (!bp_a || !bp_b) { free(bp_a); free(bp_b); return 0; }

    pfx_init_defaults(&fx);
    pfx_apply_params(&fx, &cl->pfx_params);
    fx.track_idx = (uint8_t)res->t;
    fx.route     = ROUTE_SCHWUNG;
    fx.rng       = 0xDEADBEEFu;
    fx.note_random_walk = 0;
    memset(is_open, 0, sizeof is_open);

    /* pair the module's notes; each through NOTE FX / HARMZ as it is closed */
#define BP_CLOSE(p, at) do {                                                         \
        uint32_t _on = open_at[p], _off = (at);                                       \
        uint8_t gen[MAX_GEN_NOTES];                                                   \
        int gc, gi, v;                                                                \
        is_open[p] = 0;                                                               \
        if (_on >= total) break;                                                      \
        if (_off <= _on) _off = _on + 1;                                              \
        if (_off - _on > 0xFFFF) _off = _on + 0xFFFF;                                 \
        v = clamp_i((int)open_vel[p] + fx.velocity_offset, 1, 127);                  \
        gc = pfx_build_gen_notes(inst, scale_aware, &fx, (p), 0 /* transpose is not baked */, gen); \
        for (gi = 0; gi < gc && a < cap; gi++)                                        \
            bp_a[a++] = (bake_note_t){ _on, (uint16_t)(_off - _on), gen[gi], (uint8_t)v, gen[0] }; \
    } while (0)
    for (i = 0; i < n; i++) {
        const uint8_t type = (uint8_t)(out[i].status & 0xF0), p = out[i].d1;
        if (p > 127) continue;
        if (type == 0x90 && out[i].d2 > 0) {
            if (is_open[p]) BP_CLOSE(p, out[i].tick);
            if (out[i].tick >= total) continue;
            is_open[p] = 1; open_at[p] = out[i].tick; open_vel[p] = out[i].d2;
        } else if ((type == 0x80 || type == 0x90) && is_open[p]) {
            BP_CLOSE(p, out[i].tick);
        }
    }
    for (i = 0; i < 128; i++) if (is_open[i]) BP_CLOSE(i, total);
#undef BP_CLOSE

    /* MIDI delay and SEQ ARP, over the whole span (the module's output is not
     * a repeat of one pass), as the offline bake runs them */
    {
        bake_note_t *in_buf = bp_a, *out_buf = bp_b;
        int in_n = a;
        for (si = 0; si < 2; si++) {
            int on;
            if (BAKE_STAGES[si] == BAKE_STAGE_MIDI_DLY)
                on = bake_stage_midi_dly(inst, scale_aware, 0, &fx, total, wrap ? UINT32_MAX : total,
                                         in_buf, in_n, out_buf, cap);
            else
                on = bake_stage_arp_out(inst, &fx, total, in_buf, in_n, out_buf, cap, 0);
            { bake_note_t *tmp = in_buf; in_buf = out_buf; out_buf = tmp; }
            in_n = on;
        }
        free(out_buf);
        if (g_bake_fail) { free(in_buf); return 0; }
        for (i = 0; i < in_n; i++) {             /* the tails past the span: wrapped, or let go */
            bake_note_t bn = in_buf[i];
            if (bn.tick >= total) { if (!wrap) continue; bn.tick %= total; }
            in_buf[k++] = bn;
        }
        memset(&res->r, 0, sizeof res->r);
        res->r.out = in_buf; res->r.n = k; res->r.heap = in_buf;
        res->r.new_length = res->plen; res->r.tps = res->ptps; res->r.total_ticks = total;
        res->r.loops = res->loops; res->r.eff_loops = res->loops; res->r.out_cap = cap;
    }
    return 1;
}

/* ---- drum clips ---- */

static void bake_post_drum_fx(const drum_lane_t *dl, int t, play_fx_t *fx) {
    const drum_pfx_params_t *dp = &dl->pfx_params;
    pfx_init_defaults(fx);
    fx->gate_time       = dp->gate_time;
    fx->velocity_offset = dp->velocity_offset;
    fx->quantize        = dp->quantize;
    fx->delay_time_idx  = dp->delay_time_idx;
    fx->delay_level     = dp->delay_level;
    fx->repeat_times    = dp->repeat_times;
    fx->fb_velocity     = dp->fb_velocity;
    fx->fb_gate_time    = dp->fb_gate_time;
    fx->fb_clock        = dp->fb_clock;
    fx->delay_retrig    = dp->delay_retrig;
    fx->track_idx = (uint8_t)t;
    fx->route     = ROUTE_SCHWUNG;
    fx->rng       = 0xDEADBEEFu;
}

/* The drum print's span: the longest non-empty lane's cycle, N times (as
 * far as a lane grows). */
static void bake_post_drum_span(drum_lane_t *const *lanes, int loops, uint16_t *len_steps, uint32_t *ticks, uint16_t *tps_out) {
    uint16_t ref_tps = (uint16_t)TICKS_PER_STEP;
    uint32_t ref = 0;
    int l;
    for (l = 0; l < DRUM_LANES; l++) {
        const clip_t *cl = &lanes[l]->clip;
        if (cl->note_count > 0 && cl->ticks_per_step > 0 && cl->length > 0) {
            const uint32_t ct = (uint32_t)playback_cycle_steps(cl->playback_dir, cl->playback_audio_reverse, cl->length) * cl->ticks_per_step;
            if (ct > ref) { ref = ct; ref_tps = cl->ticks_per_step; }
        }
    }
    if (ref == 0) ref = (uint32_t)SEQ_STEPS_DEFAULT * ref_tps;
    *len_steps = (uint16_t)clamp_i((int)(ref * (uint32_t)loops / ref_tps), 1, CLIP_CAP_MAX);
    *ticks = (uint32_t)*len_steps * ref_tps;
    *tps_out = ref_tps;
}

/* FEEDER, step 1, drums: every lane's hits, raw, as the lane's note, each
 * lane looping on its own cycle across the span. From the feeder's copies. */
static int bake_post_collect_drum(const seq8_instance_t *inst, drum_lane_t *const *lanes, int t, uint32_t total,
                                  uint16_t ref_tps, bp_list_t *raw) {
    int l, i;
    for (l = 0; l < DRUM_LANES; l++) {
        const drum_lane_t *dl = lanes[l];
        const uint8_t lane_note = __atomic_load_n(&inst->tracks[t].drum_lane_note[l], __ATOMIC_RELAXED);
        const clip_t *cl = &dl->clip;
        play_fx_t fx;
        uint16_t tps, length, cycle_steps;
        uint32_t clip_ticks, win_start, cycle_ticks;
        int lane_loops, loop;
        if (cl->note_count == 0) continue;
        bake_post_drum_fx(dl, t, &fx);
        tps = cl->ticks_per_step ? cl->ticks_per_step : ref_tps;
        length = cl->length ? cl->length : (uint16_t)SEQ_STEPS_DEFAULT;
        clip_ticks = (uint32_t)length * tps;
        win_start = (uint32_t)cl->loop_start * tps;
        cycle_steps = playback_cycle_steps(cl->playback_dir, cl->playback_audio_reverse, length);
        cycle_ticks = (uint32_t)cycle_steps * tps;
        if (!cycle_ticks) continue;
        lane_loops = (int)((total + cycle_ticks - 1u) / cycle_ticks);
        for (loop = 0; loop < lane_loops; loop++) {
            const uint32_t loop_off = (uint32_t)loop * cycle_ticks;
            for (i = 0; i < cl->note_count; i++) {
                const note_t *n = &cl->notes[i];
                uint32_t rel, gate, pos[2];
                uint16_t sidx, sub_interval, final_gate;
                uint8_t ratch;
                int ei, k, np;
                if (n->suppress_until_wrap) continue;
                if (n->tick < win_start || n->tick >= win_start + clip_ticks) continue;
                sidx = note_step(n->tick, cl->cap, tps);
                if (!step_trig_pass(cl, sidx, (uint32_t)loop, &fx.rng)) continue;
                rel = n->tick - win_start;
                gate = compute_effective_gate_ticks(tps, n->gate, dl->pfx_params.note_length_mode, fx.gate_time);
                if (gate < 1) gate = 1;
                np = compute_bake_emit_positions(cl->playback_dir, cl->playback_audio_reverse, length, tps, rel, gate, pos);
                ratch = cl->step_ratchet[sidx]; if (ratch < 2) ratch = 1;
                sub_interval = ratch > 1 ? (uint16_t)(tps / ratch) : 0;
                final_gate   = ratch > 1 ? (sub_interval ? sub_interval : 1) : (uint16_t)gate;
                for (ei = 0; ei < np; ei++) {
                    const uint32_t q = bake_apply_quantize(pos[ei], tps, cycle_steps, fx.quantize);
                    for (k = 0; k < ratch; k++) {
                        const uint32_t at = q + (uint32_t)k * sub_interval;
                        if (at >= cycle_ticks) break;
                        if (loop_off + at >= total) continue;
                        if (!bp_put(raw, loop_off + at, loop_off + at + final_gate, lane_note, n->vel)) return 0;
                    }
                }
            }
        }
    }
    return 1;
}

/* FEEDER, step 3, drums: the module's notes, each on the lane whose note it
 * is (the first), with that lane's effects (velocity, then delay and SEQ ARP
 * over the span), as the drum clip's bake result (each note's lane in xrev,
 * the lanes hit in lmask). 0 = no room. */
static int bp_finish_drum(seq8_instance_t *inst, bk_res_t *res, const move_midi_fx_offline_ev_t *out, int n) {
    const uint32_t total = res->ptotal;
    const int wrap = res->wrap, lcap = bp_room(res->plen);
    const int scale_aware = (int)inst->scale_aware;
    int8_t lane_of[128];
    bp_list_t got = { 0 };
    bake_note_t *la = NULL, *lb = NULL, *pool = NULL;
    int np = 0, pcap = 0, i, l, si, ok = 1;
    uint32_t lmask = 0;
    uint32_t open_at[128];
    uint8_t open_vel[128], is_open[128];

    uint8_t lnote[DRUM_LANES];                       /* the track's lane notes, read once */
    for (l = 0; l < DRUM_LANES; l++) lnote[l] = __atomic_load_n(&inst->tracks[res->t].drum_lane_note[l], __ATOMIC_RELAXED);
    for (i = 0; i < 128; i++) {
        lane_of[i] = -1;
        for (l = 0; l < DRUM_LANES; l++) if (lnote[l] == i) { lane_of[i] = (int8_t)l; break; }
    }
    memset(is_open, 0, sizeof is_open);
    /* pair the module's notes (a pitch no lane plays is dropped) */
#define BPD_CLOSE(p, at) do {                                                          \
        uint32_t _on = open_at[p], _off = (at);                                         \
        is_open[p] = 0;                                                                 \
        if (_on >= total || lane_of[p] < 0) break;                                      \
        if (_off <= _on) _off = _on + 1;                                                \
        if (!bp_put(&got, _on, _off, (uint8_t)(p), open_vel[p])) ok = 0;                \
    } while (0)
    for (i = 0; i < n; i++) {
        const uint8_t type = (uint8_t)(out[i].status & 0xF0), p = out[i].d1;
        if (p > 127) continue;
        if (type == 0x90 && out[i].d2 > 0) {
            if (is_open[p]) BPD_CLOSE(p, out[i].tick);
            if (out[i].tick >= total) continue;
            is_open[p] = 1; open_at[p] = out[i].tick; open_vel[p] = out[i].d2;
        } else if ((type == 0x80 || type == 0x90) && is_open[p]) {
            BPD_CLOSE(p, out[i].tick);
        }
    }
    for (i = 0; i < 128; i++) if (is_open[i]) BPD_CLOSE(i, total);
#undef BPD_CLOSE

    la = (bake_note_t *)malloc((size_t)lcap * sizeof *la);
    lb = (bake_note_t *)malloc((size_t)lcap * sizeof *lb);
    if (!la || !lb) ok = 0;
    /* each lane's notes through that lane's effects, into one pool */
    for (l = 0; ok && l < DRUM_LANES; l++) {
        const drum_lane_t *dl = res->pl[l];
        play_fx_t fx;
        bake_note_t *in_buf = la, *out_buf = lb;
        int a = 0, in_n;
        bake_post_drum_fx(dl, res->t, &fx);
        fx.note_random_walk = 0;
        for (i = 0; i < got.n && a < lcap; i++) {
            uint32_t g;
            if (lane_of[got.v[i].pitch] != l) continue;
            g = got.v[i].off - got.v[i].on;
            if (g > 0xFFFF) g = 0xFFFF;
            la[a++] = (bake_note_t){ got.v[i].on, (uint16_t)g, lnote[l],
                                     (uint8_t)clamp_i((int)got.v[i].vel + fx.velocity_offset, 1, 127), lnote[l] };
        }
        if (!a) continue;
        in_n = a;
        for (si = 0; si < 2; si++) {
            int on;
            if (BAKE_STAGES[si] == BAKE_STAGE_MIDI_DLY)
                on = bake_stage_midi_dly(inst, scale_aware, 0, &fx, total, wrap ? UINT32_MAX : total, in_buf, in_n, out_buf, lcap);
            else
                on = bake_stage_arp_out(inst, &fx, total, in_buf, in_n, out_buf, lcap, 0);
            { bake_note_t *tmp = in_buf; in_buf = out_buf; out_buf = tmp; }
            in_n = on;
        }
        if (g_bake_fail) { ok = 0; break; }
        for (i = 0; i < in_n; i++) {
            uint32_t tk = in_buf[i].tick;
            if (tk >= total) { if (!wrap) continue; tk %= total; }
            if (np >= pcap) {
                const int c2 = pcap ? pcap * 2 : lcap;
                bake_note_t *g = (bake_note_t *)realloc(pool, (size_t)c2 * sizeof *g);
                if (!g) { ok = 0; break; }
                pool = g; pcap = c2;
            }
            pool[np] = in_buf[i]; pool[np].tick = tk; pool[np].pitch = lnote[l];
            pool[np].prim = (uint8_t)l; pool[np].xrev = (uint8_t)l;          /* (bake_drum_clip_write: the lane) */
            np++;
            lmask |= 1u << l;
        }
    }
    free(la); free(lb); free(got.v);
    if (!ok) { free(pool); return 0; }
    memset(&res->r, 0, sizeof res->r);
    res->r.out = pool; res->r.n = np; res->r.heap = pool;
    res->r.new_length = res->plen; res->r.tps = res->ptps; res->r.total_ticks = total;
    res->r.loops = res->loops; res->r.eff_loops = res->loops; res->r.out_cap = pcap; res->r.lmask = lmask;
    return 1;
}

/* FEEDER: a copy keeps only its own storage once collected (the clip's
 * block may go before the finish, which reads its settings alone). */
static void bp_detach(clip_t *s) { s->ext = NULL; clip_bind(s); }

/* seq8_bake_auto.c: a Session clip whose effects are automated */
static int bka_print_collect(seq8_instance_t *inst, bk_res_t *res, const bkr_sets_t *sets, bp_list_t *raw);
static int bka_print_finish(seq8_instance_t *inst, bk_res_t *res, const move_midi_fx_offline_ev_t *out, int n);
/* seq8_bake_region.c */
static int bkr_print_collect(seq8_instance_t *inst, bk_res_t *res, uint8_t ch);
static int bkr_print_finish(seq8_instance_t *inst, bk_res_t *res, const move_midi_fx_offline_ev_t *out, int n);

/* FEEDER, step 1: the job's clip copied, hashed (as bk_hash_now hashes the
 * live one) and collected, on the heap. 0 = no room. */
static int bp_collect(seq8_instance_t *inst, bk_res_t *res) {
    const seq8_track_t *tr = &inst->tracks[res->t];
    const uint8_t ch = (uint8_t)(__atomic_load_n(&tr->channel, __ATOMIC_RELAXED) & 0x0F);
    bp_list_t raw = { 0 };
    bkr_sets_t sets = { 0 };                     /* the clip's automation of its own effects */
    uint64_t sh = 0;
    int ok, l;
    if (res->span) return bkr_print_collect(inst, res, ch);
    if (res->kind == BK_DCLIP) {
        const drum_clip_t *dc = __atomic_load_n(&tr->drum_clips[res->c], __ATOMIC_ACQUIRE);
        uint64_t h = BK_H0;
        if (!dc) return 0;
        for (l = 0; l < DRUM_LANES; l++) if (!(res->pl[l] = bk_lane_snap(dc, l))) return 0;   /* (bk_res_free) */
        bk_lanes_own(inst, res->t, res->c, res->pl);
        if (!bkr_sets_snap(inst, res->t, res->c, BK_DCLIP, &sets, &sh)) return 0;
        for (l = 0; l < DRUM_LANES; l++) h = bk_lane_hash(h, inst, res->pl[l], res->t, l, -1);
        res->hash = h + sh;
        bake_post_drum_span(res->pl, res->loops, &res->plen, &res->ptotal, &res->ptps);
        ok = bka_any(&sets) ? bka_print_collect(inst, res, &sets, &raw)
                            : bake_post_collect_drum(inst, res->pl, res->t, res->ptotal, res->ptps, &raw);
        for (l = 0; l < DRUM_LANES; l++) bp_detach(&res->pl[l]->clip);
    } else {
        if (!(res->ps = bk_clip_snap(&tr->clips[res->c]))) return 0;
        bk_clip_own(inst, res->t, res->c, res->ps);
        if (!bkr_sets_snap(inst, res->t, res->c, BK_MEL, &sets, &sh)) return 0;
        res->hash = bk_clip_hash(BK_H0, inst, res->ps, -1) + sh;
        bake_post_span(res->ps, res->loops, res->cap, &res->plen, &res->ptotal, &res->ptps);
        ok = bka_any(&sets) ? bka_print_collect(inst, res, &sets, &raw)
                            : bake_post_collect(res->ps, res->loops, res->ptotal, &raw);
        bp_detach(res->ps);
    }
    bkr_sets_free(&sets);
    if (ok) ok = (res->pev = bp_events(&raw, ch, &res->pev_n)) != NULL;
    free(raw.v);
    return ok;
}

/* FEEDER, step 3: the host has rendered it (BP_TAKE): its output taken over
 * and finished into the job's result. Its events are let go (the host is
 * done with them). BP_DONE either way; fail and perr say what went wrong. */
static void bp_finish(seq8_instance_t *inst, bk_res_t *res) {
    move_midi_fx_offline_ev_t *out = NULL;
    int n = 0, ok = 0;
    const int st = g_ext && g_ext->midi_fx_offline_take ? g_ext->midi_fx_offline_take(&out, &n)
                                                       : MOVE_MIDI_FX_OFFLINE_IDLE;
    free(res->pev); res->pev = NULL;
    if (st == MOVE_MIDI_FX_OFFLINE_DONE) {
        g_bake_off = 1; g_bake_fail = 0;
        ok = res->span ? bkr_print_finish(inst, res, out, n) : res->autom ? bka_print_finish(inst, res, out, n) : res->kind == BK_DCLIP ? bp_finish_drum(inst, res, out, n) : bp_finish_mel(inst, res, out, n);
        g_bake_off = 0;
        if (!ok) res->perr = res->over ? PRINT_ERR_TOO_MANY : PRINT_ERR_MEMORY;
    } else {
        res->perr = st == MOVE_MIDI_FX_OFFLINE_FAILED ? PRINT_ERR_FAILED + n : PRINT_ERR_STOPPED;   /* (cancelled under it) */
    }
    if (!ok) res->fail = 1;
    free(out);
    __atomic_store_n(&res->pstage, BP_DONE, __ATOMIC_RELEASE);
}

/* SPI thread, once a block while a print's result is out: the host's turn.
 * 0 kept (the host or the feeder has it), 1 done with, 2 to be written
 * (bk_apply). A result no longer the job's (cancelled, another bake asked)
 * is kept until the host has let go of its events. */
static int bp_step(seq8_instance_t *inst, bk_res_t *r, int mine) {
    const move_host_ext_v1_t *x = g_ext;
    const int ps = __atomic_load_n(&r->pstage, __ATOMIC_ACQUIRE);
    int err = 0;
    if (ps == BP_DONE) {
        if (!mine) return 1;
        if (!r->fail) return 2;
        if (!inst->print_err) inst->print_err = r->perr ? r->perr : PRINT_ERR_MEMORY;
        bk_fail(inst, BK_REFUSED);
        return 1;
    }
    if (ps == BP_TAKE) {                         /* the feeder's turn, ending in BP_DONE */
        if (!mine && x) x->midi_fx_offline_cancel();   /* (not taken yet: nothing to take) */
        return 0;
    }
    if (ps == BP_RENDER) {
        if (!mine) {
            x->midi_fx_offline_cancel();
            return x->midi_fx_offline_poll(NULL) == MOVE_MIDI_FX_OFFLINE_IDLE;
        }
        const int st = x->midi_fx_offline_poll(&err);
        if (st == MOVE_MIDI_FX_OFFLINE_QUEUED || st == MOVE_MIDI_FX_OFFLINE_RUNNING) return 0;
        if (st == MOVE_MIDI_FX_OFFLINE_DONE) { __atomic_store_n(&r->pstage, BP_TAKE, __ATOMIC_RELEASE); return 0; }
        if (st == MOVE_MIDI_FX_OFFLINE_FAILED) {
            x->midi_fx_offline_take(NULL, &err);           /* (back to IDLE; nothing handed over) */
            inst->print_err = (uint8_t)(PRINT_ERR_FAILED + err);
        } else inst->print_err = PRINT_ERR_STOPPED;        /* gone from under it */
        bk_fail(inst, BK_REFUSED);
        return 1;
    }
    /* BP_COLLECTED: handed to the host */
    if (!mine) return 1;
    if (r->fail) { inst->print_err = PRINT_ERR_MEMORY; bk_fail(inst, BK_REFUSED); return 1; }
    {
        const seq8_track_t *tr = &inst->tracks[r->t];
        float bpm = (float)tr->pfx.cached_bpm;
        if (!(bpm > 0.0f)) bpm = (float)BPM_DEFAULT;
        if (!x || !x->midi_fx_offline_begin(tr->pfx.slot, bpm, r->ptotal, BAKE_POST_TAIL_TICKS, r->pev, r->pev_n)) {
            inst->print_err = PRINT_ERR_HOST_REFUSED;
            bk_fail(inst, BK_REFUSED);
            return 1;
        }
    }
    __atomic_store_n(&r->pstage, BP_RENDER, __ATOMIC_RELEASE);
    return 0;
}

/* print_offline "T C N W": start one, as a bake job (bk_print). Refused
 * (print_state stays 0, and print_err says why) for anything but a POST
 * track's clip. */
static void bake_post_start(seq8_instance_t *inst, int t, int c, int loops, int wrap) {
    seq8_track_t *tr;
    inst->print_err = 0;
    if (inst->print_state || inst->merge_state != MERGE_STATE_IDLE) { inst->print_err = PRINT_ERR_REFUSED; return; }
    uint32_t span = 0;                        /* (a hidden row: the region whose copy it is) */
    if (t < 0 || t >= NUM_TRACKS || c < 0 || (c >= NUM_CLIPS && !(span = song_copy_span(inst, t, c, NULL, NULL)))) { inst->print_err = PRINT_ERR_REFUSED; return; }
    tr = &inst->tracks[t];
    if (!tr->fx_post || tr->pad_mode == PAD_MODE_CONDUCT) { inst->print_err = PRINT_ERR_REFUSED; return; }
    if (tr->pad_mode == PAD_MODE_DRUM && !tr->drum_clips[c]) { inst->print_err = PRINT_ERR_REFUSED; return; }
    if (!g_ext || !g_ext->midi_fx_offline_begin || !g_ext->midi_fx_offline_poll || !g_ext->midi_fx_offline_take
        || !g_ext->midi_fx_offline_cancel) { inst->print_err = PRINT_ERR_NO_HOST; return; }
    bk_start(inst, tr->pad_mode == PAD_MODE_DRUM ? BK_DCLIP : BK_MEL, t, c, 0, clamp_i(loops, 1, 4), wrap ? 1 : 0, 0, 0);
    if (span) { bkr_aim(inst, t, c); inst->bk_cap = 0; }
    inst->bk_print    = 1;
    inst->print_track = (uint8_t)t;
    inst->print_clip  = (uint8_t)c;
    inst->print_offline = 1;
    inst->print_state = 2;
}
