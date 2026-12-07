/* seq8_bake.c — Print/Bake: offline pfx-chain apply (NOTEFX+HARMZ, MIDI_DLY,
 * ARP_OUT stages), conductor bake offset, melodic/drum-lane/drum-clip bakes.
 * #include'd verbatim into seq8.c's single translation unit at the original
 * block position. Not compiled standalone — relies on seq8.c's prior context. */
/* ------------------------------------------------------------------ */
/* Print/Bake: offline apply pfx chain (NOTEFX+HARMZ → MIDI_DLY →    */
/* ARP_OUT) to a clip's notes and clear the pfx params.               */
/* Stage order is defined by BAKE_STAGES[]; swap the two entries to   */
/* reorder MIDI_DLY and ARP_OUT when chain-position switching arrives. */
/* ------------------------------------------------------------------ */

#define BAKE_STAGE_MIDI_DLY  0
#define BAKE_STAGE_ARP_OUT   1
static const int BAKE_STAGES[2] = { BAKE_STAGE_MIDI_DLY, BAKE_STAGE_ARP_OUT };

typedef struct {
    uint32_t tick; uint16_t gate; uint8_t pitch; uint8_t vel;
    uint8_t prim;   /* group-primary pitch: scale-aware delay feedback applies the
                       PRIMARY notes degree-delta to every harmony copy (live:
                       seq8_pfx.c pfx_sched_delay_ons) */
    uint8_t xrev, xsemi, xstart, xlen;   /* a Slicer step's own sound, carried to the step it lands on */
} bake_note_t;

#define BAKE_BUF  MAX_NOTES_PER_CLIP

/* A bake computed off the SPI thread (the feeder: a grown clip's, bk_*):
 * every stage takes its room on the heap, never the static room the SPI
 * thread's own bakes use, and a refusal of that room fails the bake
 * (g_bake_fail) rather than fall back to it. */
static __thread int g_bake_off, g_bake_fail;

/* A drum hit's length as playback sounds it: its own gate, or 12 ticks x the
 * lane's Gate %, whichever is longer (drum_pfx_note_off holds the off to
 * that; ruled intended, A8) — a ratchet's sub-hit too. Bake wrote the gate
 * alone, so a short hit baked shorter than it plays. As Flatten (fl_wi_note). */
static uint16_t bake_drum_hit_len(uint32_t g, int gate_time) {
    const uint32_t lg = (GATE_TICKS * (uint32_t)gate_time + 50u) / 100u;
    if (lg > g) g = lg;
    return (uint16_t)(g > 65535u ? 65535u : g);
}

/* A baked drum lane keeps its Gate %, so a hit shorter than 12 ticks stays
 * short (with Gate back at 100 % ruling A8 holds every hit to 12 ticks). A
 * note that sounded `len` ticks is written as the gate that Gate % plays back
 * at that length: the smallest g with g x Gate % >= len, as
 * compute_effective_gate_ticks rounds. Below the lane's own floor (12 x
 * Gate %) the floor is what plays either way, live and baked. */
static uint16_t bake_drum_gate_for(uint32_t len, int gate_time) {
    if (gate_time <= 0 || len < 1) return (uint16_t)(len < 1 ? 1 : len > 65535u ? 65535u : len);
    uint32_t g = (len * 100u + (uint32_t)gate_time / 2u) / (uint32_t)gate_time;
    if (g < 1) g = 1;
    while (g > 1 && ((g - 1) * (uint32_t)gate_time + 50u) / 100u >= len) g--;
    while ((g * (uint32_t)gate_time + 50u) / 100u < len && g < 65535u) g++;
    return (uint16_t)(g > 65535u ? 65535u : g);
}

/* Same-pitch notes as playback sounds them (melodic, SEQ ARP off). The output
 * keeps a count per pitch: a note-on of a pitch already sounding is swallowed,
 * and the pitch ends only when its count falls to 0 — overlapping notes of a
 * pitch merge into one. (A Retrig drain sends no off for an echo that never
 * sounded: pfx_retrig_drop.) Events in playback's order on a tick: the queue first
 * (in the order it was filled), then the sequencer (note-offs, then each strike
 * in turn — its drain's offs, its note-on). A wrapped (steady) loop is run
 * over enough passes and one kept, so what rings over the loop point — from
 * as many loops back as echoes reach — counts. */
typedef struct { int64_t tick; uint32_t key; uint8_t on, pitch; int src; } bake_ev_t;
static int bake_ev_cmp(const void *a, const void *b) {
    const bake_ev_t *x = a, *y = b;
    if (x->tick != y->tick) return x->tick < y->tick ? -1 : 1;
    if (x->key != y->key) return x->key < y->key ? -1 : 1;
    return 0;
}
#define BAKE_SP_PASSES 10                       /* passes run for a wrapped loop: as far as echoes ring, up to 8 loops back */
#define BAKE_EV_MAX (BAKE_SP_PASSES * 4 * BAKE_BUF)
static int bake_same_pitch(bake_note_t *out, int oc, int out_max, int n_src, const uint8_t *paired,
                           uint32_t cyc, int wrapped) {
    static bake_ev_t ev_s[BAKE_EV_MAX];
    static bake_note_t res_s[BAKE_BUF];
    /* a grown clip's export (more than 512 notes a cycle): room on the heap
     * for this call; every bake of a 256-step clip stays in the static room */
    bake_ev_t *ev = ev_s;
    bake_note_t *res = res_s;
    void *ev_h = NULL, *res_h = NULL;
    size_t ev_cap = BAKE_EV_MAX;
    int res_cap = BAKE_BUF;
    {
        const size_t ev_need = (size_t)BAKE_SP_PASSES * 2u * (size_t)(oc > 0 ? oc : 0) + 2u;
        if ((g_bake_off || ev_need > BAKE_EV_MAX) && (ev_h = malloc(ev_need * sizeof *ev))) { ev = ev_h; ev_cap = ev_need; }
        if ((g_bake_off || out_max > BAKE_BUF) && (res_h = malloc((size_t)(out_max > 0 ? out_max : 1) * sizeof *res))) { res = res_h; res_cap = out_max; }
        if (g_bake_off && (!ev_h || !res_h)) { free(ev_h); free(res_h); g_bake_fail = 1; return 0; }
    }
    int en = 0, k, i, rn = 0;
    /* a wrapped loop: the passes before as far back as anything rings into
     * this one (an echo can land loops after its note), and one after */
    int k0 = 0, k1 = 0;
    if (wrapped && cyc) {
        uint64_t far = 0;
        for (i = 0; i < oc; i++) if ((uint64_t)out[i].tick + out[i].gate > far) far = (uint64_t)out[i].tick + out[i].gate;
        k0 = -(int)(far / cyc) - 1;
        if (k0 < -(BAKE_SP_PASSES - 2)) k0 = -(BAKE_SP_PASSES - 2);
        k1 = 1;
    }
    /* on a tick: the queue first, in the order it was filled — at each
     * strike, a pass after the one before, its echoes in turn (out[] holds
     * them in that order), a fixed-Gate echo's off with its note-on, before
     * the next one's; every other echo's off went in at its note's end,
     * after them all — then the sequencer (note-offs, then each strike: its
     * note-on) */
    const uint32_t qspan = 2u * (uint32_t)oc + 2u, q_other = (uint32_t)(k1 - k0 + 1) * qspan, seq0 = q_other + 1u;
    for (k = k0; k <= k1; k++) {
        const int64_t sh = (int64_t)k * (int64_t)cyc;
        const uint32_t qk = (uint32_t)(k - k0) * qspan;
        for (i = 0; i < oc && (size_t)en + 2 <= ev_cap; i++) {
            const int src = i < n_src;
            ev[en++] = (bake_ev_t){ (int64_t)out[i].tick + sh, src ? seq0 + 5u + 2u * (uint32_t)i : qk + 2u * (uint32_t)i, 1, out[i].pitch, i };
            /* a note of the clip ends at its gate — or where the same key
             * strikes again, sooner: playback ends it there, just before the
             * new note-on (pfx_note_on's retrigger guard) */
            uint32_t g = out[i].gate, key = src ? seq0 + 3u : (paired[i] ? qk + 2u * (uint32_t)i + 1u : q_other);
            if (src) {
                int j;
                for (j = 0; j < n_src; j++) {
                    if (out[j].prim != out[i].prim) continue;
                    uint32_t tj = out[j].tick;
                    if (tj <= out[i].tick) { if (!(wrapped && cyc)) continue; tj += cyc; }
                    if (tj - out[i].tick < g) { g = tj - out[i].tick; key = seq0 + 5u + 2u * (uint32_t)j - 1u; }
                }
            }
            ev[en++] = (bake_ev_t){ (int64_t)out[i].tick + g + sh, key, 0, out[i].pitch, i };
        }
    }
    qsort(ev, (size_t)en, sizeof *ev, bake_ev_cmp);
    int cnt[128] = { 0 }, from[128];
    int64_t start[128];
    for (i = 0; i < en; i++) {
        const int p = ev[i].pitch & 0x7F;
        if (ev[i].on) {
            if (cnt[p]++ == 0) { start[p] = ev[i].tick; from[p] = ev[i].src; }
        } else if (cnt[p] > 0 && --cnt[p] == 0) {
            const int64_t len = ev[i].tick - start[p];
            const int64_t lo = (wrapped && cyc) ? 0 : INT64_MIN, hi = (wrapped && cyc) ? (int64_t)cyc : INT64_MAX;
            if (len > 0 && start[p] >= lo && start[p] < hi && rn < res_cap) {   /* a zero-length note never sounds */
                bake_note_t nt = out[from[p]];
                nt.tick = (uint32_t)start[p];
                nt.gate = (uint16_t)(len > 65535 ? 65535 : len);
                res[rn++] = nt;
            } else if (wrapped && cyc && len > (int64_t)cyc && start[p] < lo && ev[i].tick > lo && rn < res_cap) {
                /* (exactly one loop is the previous pass's image of a note
                 * this pass already wrote: not again) */
                /* held a whole loop or more, from passes before into this one:
                 * a looping clip cannot hold a note past its own next pass, so
                 * it lasts the whole loop, from where it started */
                bake_note_t nt = out[from[p]];
                int64_t st = start[p] % (int64_t)cyc;
                if (st < 0) st += cyc;
                nt.tick = (uint32_t)st;
                nt.gate = (uint16_t)(cyc > 65535 ? 65535 : cyc);
                res[rn++] = nt;
            }
        }
    }
    /* still sounding at the end: a pitch held without a break, loop after
     * loop. A looping clip cannot hold a note past its own next pass, so it
     * lasts the whole loop, from where it started (brought into this one) */
    for (i = 0; i < 128; i++) {
        if (!cnt[i] || rn >= res_cap) continue;
        int64_t st = start[i];
        if (wrapped && cyc) { st %= (int64_t)cyc; if (st < 0) st += cyc; }
        bake_note_t nt = out[from[i]];
        nt.tick = (uint32_t)st;
        nt.gate = (uint16_t)((wrapped && cyc) ? (cyc > 65535 ? 65535 : cyc) : 65535);
        res[rn++] = nt;
    }
    if (rn > out_max) rn = out_max;
    memcpy(out, res, (size_t)rn * sizeof *out);
    free(ev_h);
    free(res_h);
    return rn;
}

/* note_gate: 0 drum lanes / POST (the track's default echo gate); 1 a
 * sequenced melodic clip; 2 the same, where this one cycle is the whole loop
 * (a wrapped tail folds onto its own start) */
static int bake_stage_midi_dly(seq8_instance_t *inst, int scale_aware, int note_gate,
                                play_fx_t *fx, uint32_t clip_ticks,
                                uint32_t max_echo_tick,
                                const bake_note_t *in, int in_count,
                                bake_note_t *out, int out_max) {
    int oc = 0, ni;
    static uint8_t paired_s[BAKE_BUF];             /* out[i]: a fixed-Gate echo whose off went with its on */
    uint8_t *paired = paired_s;
    void *paired_h = NULL;
    if ((g_bake_off || out_max > BAKE_BUF) && (paired_h = calloc((size_t)(out_max > 0 ? out_max : 1), 1))) paired = paired_h;   /* a grown clip's */
    else if (g_bake_off) { g_bake_fail = 1; return 0; }
    else { memset(paired_s, 0, sizeof paired_s); if (out_max > BAKE_BUF) out_max = BAKE_BUF; }
    for (ni = 0; ni < in_count && oc < out_max; ni++)
        out[oc++] = in[ni];
    const int dclk_master = CLOCK_VALUES[fx->delay_time_idx] / 5; /* 480→96 PPQN */
    const int echoes = fx->repeat_times > 0 && fx->delay_level > 0 && dclk_master > 0;
    /* melodic, SEQ ARP off: same-pitch notes merge as playback's output
     * count merges them (bake_same_pitch) — echoes or none: a HARMONY or
     * NOTE FX copy landing on a pitch still sounding is one held note live,
     * and was two overlapping notes baked with DELAY off */
    const int merge = note_gate && fx->arp.style == 0
                   && !(fx->track_idx < NUM_TRACKS && pad_mode_sampled(inst->tracks[fx->track_idx].pad_mode));
    for (ni = 0; echoes && ni < in_count && oc < out_max; ni++) {
        int rep_vel     = (int)in[ni].vel * fx->delay_level / 127;
        int cumul_pitch = 0, cumul_deg = 0, fb_walk = 0;
        double cur_delay = (double)dclk_master, cumul = 0.0;
        int rep;
        /* delay_retrig (default ON): a new note-on drops in-flight echoes live,
         * so truncate this note's echo train at the next note onset. The next
         * onset wraps to the first note + clip_ticks, matching the steady-state
         * loop. (delay_retrig=0 = legacy overlapping tails, no truncation.) */
        uint32_t echo_limit = max_echo_tick;
        if (fx->delay_retrig) {
            uint32_t src = in[ni].tick, nextOn = UINT32_MAX, firstOn = UINT32_MAX;
            int j;
            for (j = 0; j < in_count; j++) {
                uint32_t tj = in[j].tick;
                if (tj < firstOn) firstOn = tj;
                if (tj > src && tj < nextOn) nextOn = tj;
            }
            if (nextOn == UINT32_MAX && firstOn != UINT32_MAX) nextOn = firstOn + clip_ticks;
            if (nextOn < echo_limit) echo_limit = nextOn;
        }
        for (rep = 0; rep < fx->repeat_times && oc < out_max; rep++) {
            cumul += cur_delay;
            uint32_t echo_tick = in[ni].tick + (uint32_t)(cumul + 0.5);
            /* an echo due on the very tick of the next note: playback mostly
             * drops it (or sends its on and off together) — by a sample it can
             * go either way, and dropping is the closer rule */
            const int gone = echo_tick >= echo_limit;   /* drained before it sounds: silently (its draws still taken, as live) */
            if (fx->fb_note_random > 0) {
                int rng = fx->fb_note_random;
                int lim = rng;
                if (scale_aware) {
                    int sc = (int)SCALE_SIZES[eff_pad_scale(inst)];
                    if (lim > sc) lim = sc;
                }
                switch (fx->fb_note_random_mode) {
                default:
                case 0: /* Uniform */
                    if (scale_aware) cumul_deg   = pfx_rand(fx, -lim, lim);
                    else             cumul_pitch = pfx_rand(fx, -rng, rng);
                    break;
                case 1: /* Gaussian */
                    {
                        int s = pfx_rand(fx, -lim, lim) + pfx_rand(fx, -lim, lim) + pfx_rand(fx, -lim, lim);
                        int g = (s < 0 ? s - 1 : s + 1) / 3;
                        if (scale_aware) cumul_deg   = g;
                        else             cumul_pitch = g;
                    }
                    break;
                case 2: /* Walk */
                    fb_walk = clamp_i(fb_walk + pfx_rand(fx, -2, 2), -lim, lim);
                    if (scale_aware) cumul_deg   = fb_walk;
                    else             cumul_pitch = fb_walk;
                    break;
                }
            } else {
                if (scale_aware) cumul_deg   += fx->fb_note;
                else             cumul_pitch += fx->fb_note;
            }
            int echo_pitch;
            if (fx->track_idx < NUM_TRACKS && pad_mode_sampled(inst->tracks[fx->track_idx].pad_mode)) {
                cumul_pitch = 0; cumul_deg = 0;            /* Audio: an echo replays its slice */
            }
            if (scale_aware) {
                /* live computes the degree delta from the group PRIMARY and
                 * applies it to every copy (pfx_sched_delay_ons) */
                int _prim = (int)in[ni].prim;
                int _delta = scale_transpose(inst, _prim, cumul_deg) - _prim;
                echo_pitch = clamp_i((int)in[ni].pitch + _delta, 0, 127);
            } else {
                echo_pitch = clamp_i((int)in[ni].pitch + cumul_pitch, 0, 127);
            }
            if (rep > 0) rep_vel += fx->fb_velocity;
            rep_vel = clamp_i(rep_vel, 1, 127);
            if (gone) {
                cur_delay *= (1.0 + fx->fb_clock / 100.0);
                if (cur_delay < 1.0) cur_delay = 1.0;
                continue;
            }
            /* Echo gate, as playback sends it (pfx_sched_delay_offs): a fixed
             * Gate (fb_gate_time>0) when set; else a SEQUENCED melodic note's
             * echo is as long as the note itself (render sets the note's own
             * gate, pfx_set_gate_override, ruled 2026-11-25: baked sounds like
             * live); else — drum lanes, POST's returning notes — the track's
             * default gate, GATE_TICKS * gate_time% (0 = instant off live; 1
             * tick is the closest bakeable). */
            uint32_t eg = fx->fb_gate_time > 0
                ? (uint32_t)GATE_FIXED_TICKS[fx->fb_gate_time - 1]
                : note_gate ? (uint32_t)in[ni].gate
                : fx->gate_time > 0 ? (uint32_t)((GATE_TICKS * fx->gate_time) / 100)
                : 1;
            /* The note ends at its gate, or sooner where it strikes again
             * (playback ends it there: its next pass, or the same key). A
             * fixed-Gate echo's off is queued with its on — unless it waits
             * for that end, as every echo did (pfx_echo_waits): on a pitch
             * its note sounds, or under SEQ ARP. Under SEQ ARP a waiting echo
             * also rings on to that end (the arp holds it till then); on its
             * note's own pitch how long it rings is the open same-pitch
             * question. Melodic, as the cut below. */
            uint32_t src_end = in[ni].tick + in[ni].gate;
            int waits = 1;
            if (note_gate) {
                int j;
                for (j = 0; j < in_count; j++) {
                    if (in[j].prim != in[ni].prim) continue;
                    uint32_t tj = in[j].tick;
                    while (tj <= in[ni].tick) { if (!clip_ticks) { tj = UINT32_MAX; break; } tj += clip_ticks; }
                    if (tj < src_end) src_end = tj;
                }
                if (fx->fb_gate_time > 0) {
                    const int arp = fx->arp.style != 0 && !(fx->track_idx < NUM_TRACKS &&
                                        pad_mode_sampled(inst->tracks[fx->track_idx].pad_mode));
                    int k;
                    waits = arp;
                    for (k = 0; k < in_count && !waits; k++)
                        waits = in[k].tick == in[ni].tick && in[k].prim == in[ni].prim && in[k].pitch == echo_pitch;
                    /* a waiting echo rings to its note's end (its off goes then):
                     * under SEQ ARP, and where same-pitch notes merge */
                    if ((arp || merge) && waits && src_end > echo_tick && src_end - echo_tick > eg) eg = src_end - echo_tick;
                }
            }
            /* Retrig also CUTS an echo already sounding: playback queues an
             * echo's note-off when the note it echoes ends (or with its on),
             * and the next note after that drains the queue — sending those
             * offs at once. So the echo ends at the first onset that is past
             * both its start and (if it waits) its note's end, wrapping to
             * the next pass, as the loop plays. Melodic only, like the chord
             * rule above: a drum lane's echoes repeat its hit's own pitch and
             * are an open question of their own (checked against playback:
             * tests/test_bake_echo_live.c). */
            if (note_gate && fx->delay_retrig) {
                if (!waits) src_end = 0;
                uint32_t cut = UINT32_MAX;
                int j;
                for (j = 0; j < in_count; j++) {
                    uint32_t tj = in[j].tick;
                    while (tj <= echo_tick || tj < src_end) {
                        if (!clip_ticks) { tj = UINT32_MAX; break; }
                        tj += clip_ticks;
                    }
                    if (tj < cut) cut = tj;
                }
                if (cut != UINT32_MAX && cut - echo_tick < eg) eg = cut - echo_tick;
            }
            if (eg < 1) eg = 1; if (eg > 65535u) eg = 65535u;
            paired[oc] = (uint8_t)(fx->fb_gate_time > 0 && !waits);
            out[oc++] = (bake_note_t){ echo_tick, (uint16_t)eg,
                                       (uint8_t)echo_pitch, (uint8_t)rep_vel,
                                       (uint8_t)echo_pitch };
            cur_delay *= (1.0 + fx->fb_clock / 100.0);
            if (cur_delay < 1.0) cur_delay = 1.0;
        }
    }
    /* folded on itself only where this one cycle is the loop (note_gate 2):
     * a multi-loop bake wraps its last loop's tail into its first itself */
    if (merge) oc = bake_same_pitch(out, oc, out_max, in_count, paired, clip_ticks,
                                    note_gate == 2 && max_echo_tick == UINT32_MAX);
    free(paired_h);
    return oc;
}

/* One tick of the baked arp, after this tick's notes are in: the step it
 * plays here, if any (bake_stage_arp_out). */
static void bake_arp_fire(seq8_instance_t *inst, play_fx_t *fx, arp_engine_t *a, uint16_t rate,
                          uint32_t tick, uint32_t master_tick, bake_note_t *out, int *oc, int out_max) {
    if (a->held_count == 0) return;

    if (a->pending_first_note) {
        /* A phrase begins (nothing was held), as arp_tick starts one: Sync
         * waits for the clock's rate boundary (the clock restarts with the
         * transport: the clip's top), free starts on the note (ruled
         * 2026-11-21); either way the Arp Steps column re-anchors there. */
        if (fx->seq_arp_sync && (master_tick % rate) != 0) return;
        a->master_anchor = master_tick;
        a->pending_first_note = 0;
        /* fall through to fire */
    } else {
        a->ticks_until_next--;
        if (a->ticks_until_next > 0) return;
    }

    /* Compute step_pos from master position */
    uint32_t mp = master_tick - a->master_anchor;
    a->step_pos  = (uint8_t)((mp / rate) % a->step_loop_len);
    uint8_t slevel = a->step_vel[a->step_pos];
    if (a->steps_mode == 0) slevel = 255;   /* Off mode: treat as Thru */
    int step_off   = (a->steps_mode != 0) && (slevel == 0);

    if (step_off && a->steps_mode == 2) {
        a->ticks_until_next = (int32_t)rate;
        return;
    }
    uint8_t pitch, vel;
    if (!step_off && arp_compute_step(a, fx, &pitch, &vel)) {
        /* ABSOLUTE step velocity, Thru (255) = incoming — mirrors arp_fire_step. */
        int v = (int)vel;
        if (a->steps_mode != 0 && slevel >= 1 && slevel <= 127)
            v = (int)slevel;
        if (v < 1) v = 1; if (v > 127) v = 127;
        /* Arp Steps per-step interval offset (scale-degree), as in arp_fire_step. */
        if (a->step_int[a->step_pos])
            pitch = (uint8_t)scale_transpose(inst, (int)pitch, (int)a->step_int[a->step_pos]);
        uint32_t gate = ((uint32_t)rate * a->gate_pct) / 100u;
        if (gate < 1) gate = 1;
        if (a->gate_pct <= 100 && gate >= rate) gate = rate - 1;   /* as arp_fire_step */
        /* Above 100 %: a same-pitch note still ringing ends at this one
         * (the legato hand-over arp_fire_step makes). */
        {
            int pi;
            for (pi = (*oc) - 1; pi >= 0 && pi >= (*oc) - 2; pi--) {
                if (out[pi].pitch == pitch && out[pi].tick + out[pi].gate > tick)
                    out[pi].gate = (uint16_t)(tick - out[pi].tick);
            }
        }
        if (*oc < out_max)
            out[(*oc)++] = (bake_note_t){ tick, (uint16_t)gate, pitch, (uint8_t)v, pitch };
    } else if (step_off) {
        /* Mute mode: advance cycle */
        uint8_t dp, dv;
        arp_compute_step(a, fx, &dp, &dv);
    }
    a->cycle_step_count++;
    a->ticks_until_next = (int32_t)rate;
}

/* steady: this cycle is the loop as it plays over and over (a wrapped
 * cycle). The arp then runs two passes, every note folded into the cycle, and
 * the second is kept: what is held over the loop point, echoes landing past
 * the end, and Retrigger off's place in the pattern carry in from the pass
 * before, as they do live. Run alone, the arp started each pass empty and the
 * top of the loop lost its steps. */
static int bake_stage_arp_out(seq8_instance_t *inst, play_fx_t *fx, uint32_t clip_ticks,
                               const bake_note_t *in, int in_count,
                               bake_note_t *out, int out_max, int steady) {
    int n, i;
    if (fx->arp.style == 0) {
        n = in_count < out_max ? in_count : out_max;
        for (i = 0; i < n; i++) out[i] = in[i];
        return n;
    }
    static bake_note_t two_s[2 * BAKE_BUF], got_s[2 * BAKE_BUF];
    bake_note_t *two = two_s, *got = got_s;
    void *two_h = NULL, *got_h = NULL;
    int tcap = 2 * BAKE_BUF;
    if (g_bake_off || (steady && clip_ticks && (in_count > BAKE_BUF || out_max > BAKE_BUF))) {   /* a grown clip's */
        size_t n2 = 2u * (size_t)(in_count > out_max ? in_count : out_max);
        if (n2 < 2u * BAKE_BUF) n2 = 2u * BAKE_BUF;
        two_h = malloc(n2 * sizeof *two); got_h = malloc(n2 * sizeof *got);
        if (two_h && got_h) { two = two_h; got = got_h; tcap = (int)n2; }
        else {
            free(two_h); free(got_h); two_h = got_h = NULL;
            if (g_bake_off) { g_bake_fail = 1; return 0; }
        }
    }
    const bake_note_t *src = in;
    bake_note_t *dst = out;
    int dst_max = out_max;
    uint32_t keep_from = 0;
    if (steady && clip_ticks) {
        int k = 0;
        for (int pass = 0; pass < 2; pass++)
            for (i = 0; i < in_count && k < tcap; i++) {
                two[k] = in[i];
                two[k++].tick = in[i].tick % clip_ticks + (uint32_t)pass * clip_ticks;
            }
        src = two; in_count = k;
        dst = got; dst_max = tcap;
        keep_from = clip_ticks;
        clip_ticks *= 2;
    }
    in = src;
    /* Tick-by-tick ARP simulation. Retrigger always ON for bake. */
    arp_engine_t a;
    memset(&a, 0, sizeof(a));
    a.style      = fx->arp.style;
    a.rate_idx   = fx->arp.rate_idx;
    a.octaves    = fx->arp.octaves;
    a.gate_pct   = fx->arp.gate_pct;
    a.steps_mode = fx->arp.steps_mode;
    a.retrigger  = fx->arp.retrigger ? 1 : 0;   /* honor the param (was forced ON) */
    memcpy(a.step_vel, fx->arp.step_vel, sizeof(a.step_vel));
    memcpy(a.step_int, fx->arp.step_int, sizeof(a.step_int));   /* Arp Steps interval offsets */
    a.step_loop_len = fx->arp.step_loop_len ? fx->arp.step_loop_len : 8;
    if (a.step_loop_len > 8) a.step_loop_len = 8;

    uint16_t rate = ARP_RATE_TICKS[a.rate_idx];
    if (rate == 0) rate = 24;

    int oc = 0;
    uint32_t master_tick = 0, tick;
    for (tick = 0; tick < clip_ticks; tick++, master_tick++) {
        /* A note ending on this tick lets go AFTER the arp's step here, as
         * playback's does (its note-off is queued for the gate's end and goes
         * out after the tick's arp step) — unless a note starts on this tick:
         * its note-on sends what is due first, so then the off goes before
         * the on. Releasing first lost the step a note ends on. */
        int ni, has_on = 0;
        for (ni = 0; ni < in_count && !has_on; ni++) has_on = in[ni].tick == tick;
        if (has_on)
            for (ni = 0; ni < in_count; ni++)
                if ((uint32_t)(in[ni].tick + in[ni].gate) == tick)
                    arp_release_note(&a, in[ni].pitch);
        /* Note-ons */
        for (ni = 0; ni < in_count; ni++) {
            if (in[ni].tick != tick) continue;
            int was_empty = (a.held_count == 0);
            arp_add_note(&a, in[ni].pitch, in[ni].vel);
            if (was_empty || a.retrigger)
                arp_retrigger(&a, master_tick);
        }
        bake_arp_fire(inst, fx, &a, rate, tick, master_tick, dst, &oc, dst_max);
        if (!has_on)
            for (ni = 0; ni < in_count; ni++)
                if ((uint32_t)(in[ni].tick + in[ni].gate) == tick)
                    arp_release_note(&a, in[ni].pitch);
    }
    if (dst != out) {                              /* steady: the second pass, back to the cycle */
        int kept = 0;
        for (i = 0; i < oc && kept < out_max; i++)
            if (dst[i].tick >= keep_from) { out[kept] = dst[i]; out[kept++].tick -= keep_from; }
        free(two_h); free(got_h);
        return kept;
    }
    free(two_h); free(got_h);
    return oc;
}

/* Apply NOTE FX quantize to a raw clip tick, mirroring the effective_note_tick playback formula. */
static uint32_t bake_apply_quantize(uint32_t tick, uint16_t tps, uint16_t length, int quantize) {
    if (quantize <= 0) return tick;
    uint32_t clip_ticks = (uint32_t)length * tps;
    uint32_t sn = (tick + (uint32_t)(tps / 2)) / (uint32_t)tps % (uint32_t)length;
    int32_t step_grid = (int32_t)(sn * (uint32_t)tps);
    int32_t delta = (int32_t)tick - step_grid;
    if (delta > (int32_t)clip_ticks / 2) delta -= (int32_t)clip_ticks;
    else if (delta < -((int32_t)clip_ticks / 2)) delta += (int32_t)clip_ticks;
    if (delta == 0) return tick;
    int32_t eff_delta = (quantize >= 100) ? 0 : delta * (100 - quantize) / 100;
    int32_t eff = step_grid + eff_delta;
    if (eff < 0) eff += (int32_t)clip_ticks;
    if (eff >= (int32_t)clip_ticks) eff -= (int32_t)clip_ticks;
    return (uint32_t)eff;
}

/* Scratch file for the Ableton-export note transfer. The host get_param buffer
 * is 16KB, too small for big clips (drum LCM merges, multi-cycle bakes); the
 * render writes notes here and get_param returns only the small header, JS reads
 * this file (host_read_file handles up to 4MB; a single clip is well under). */
#define EXPORT_STAGING_DIR SEQ8_DBX_DIR "/davebox-exports/staging"
#define EXPORT_RENDER_PATH SEQ8_DBX_DIR "/davebox-exports/staging/render.txt"
/* Companion to the note render: every automation lane's points, same staging
 * dir so the export's existing cleanup removes it too. See `pa_export`. */
#define EXPORT_PA_PATH     SEQ8_DBX_DIR "/davebox-exports/staging/automation.txt"

/* Non-destructive melodic clip render for Ableton export. MIRROR of the
 * bake_clip compute (lines ~6160-6250) — KEEP IN SYNC if the bake math changes.
 * Runs the same pfx pipeline (NOTE FX / HARMZ / SEQ ARP / MIDI DLY) and writes
 * the resulting "what you hear" notes into `out` (caller buffer, out_cap
 * entries), returning the count. Does NOT mutate the clip / undo / state.
 * `out_total_ticks` (nullable) receives the rendered span (new_length * tps). */
/* `loops` = number of cycles (each clip-length L); `wrap_from` = first cycle
 * index that wraps (Phase 4b loop-brace layout). Cycles [0,wrap_from) are "open"
 * (clean first pass — delay tails cut at L); cycles [wrap_from,loops) are
 * "wrapped" (steady-state — echoes folded modulo L). The RNG persists across
 * cycles (so randomized clips give a DISTINCT pass per cycle) while the per-pass
 * walk resets. *out_total_ticks = loops*L (content extent), *out_cycle_ticks = L
 * (one cycle — the default loop brace). */
static uint32_t u32_gcd(uint32_t a, uint32_t b); /* fwd decl; defined below */
static int conductor_bake_offset(seq8_instance_t *inst, clip_t *cc,
                                 play_fx_t *cond_fx, uint32_t abs_tick,
                                 uint32_t *cond_rng, int *deg, int *semi); /* fwd decl */

/* `sink`: when not NULL, each rendered note is written to it as
 * "<tick>:<pitch>:<vel>:<gate>;" instead of into `out` (the export's file), so
 * a grown clip's render is never held to an output buffer; `out` may then be
 * NULL. The per-cycle work buffers hold the clip's own note capacity (512 per
 * 256 steps), so a grown clip renders whole. */
#define RMC_CAP ((int)CLIP_NOTE_CAP(CLIP_CAP_MAX))
static int render_melodic_clip(seq8_instance_t *inst, int t, int c, int loops,
                               int wrap_from, bake_note_t *out, int out_cap,
                               uint32_t *out_total_ticks, uint32_t *out_cycle_ticks,
                               int apply_conductor, FILE *sink) {
    seq8_track_t *tr = &inst->tracks[t];
    clip_t *cl;
    int ni, si, ri;
    if (out_total_ticks) *out_total_ticks = 0;
    if (out_cycle_ticks) *out_cycle_ticks = 0;
    if (tr->pad_mode == PAD_MODE_DRUM) return 0;
    cl = &tr->clips[c];
    if (cl->note_count == 0) return 0;
    if (loops < 1) loops = 1;
    if (loops > 8) loops = 8;

    play_fx_t fx;
    pfx_init_defaults(&fx);
    pfx_apply_params(&fx, &cl->pfx_params);
    fx.track_idx = (uint8_t)t;
    fx.route     = ROUTE_SCHWUNG;
    fx.rng       = 0xDEADBEEFu;

    int scale_aware = (int)inst->scale_aware;
    uint16_t tps    = cl->ticks_per_step ? cl->ticks_per_step : (uint16_t)TICKS_PER_STEP;
    uint16_t length = cl->length;
    uint32_t clip_ticks     = (uint32_t)length * tps;
    uint32_t win_start_tick = (uint32_t)cl->loop_start * tps;

    /* Direction- and style-aware cycle for export. */
    uint8_t pdir = cl->playback_dir;
    uint8_t paud = cl->playback_audio_reverse;
    uint16_t cycle_steps = playback_cycle_steps(pdir, paud, length);
    uint32_t cycle_ticks = (uint32_t)cycle_steps * tps;
    if (out_cycle_ticks) *out_cycle_ticks = cycle_ticks;
    if (cycle_ticks == 0) return 0;

    /* Apply-Conductor on export (non-destructive): fold the Conductor's
     * transposition into this responder clip against the Conductor's clip at
     * the SAME scene index. Mirrors bake_clip's SCENE-bake conductor path, but
     * writes only the scratch out[] buffer (the session clip is never touched).
     * Gated on: requested, a Conductor exists, this isn't the Conductor track,
     * this track responds in the Conductor's clip C, and that conductor clip is
     * non-empty. cond_fx built once (NOTE FX random re-rolls per occurrence). */
    int do_cond = 0;
    clip_t *cond_cl = NULL;
    play_fx_t cond_fx;
    uint32_t cond_rng = 0xC04D1234u;
    if (apply_conductor && inst->conductor_track >= 0 &&
        t != inst->conductor_track) {
        cond_cl = &inst->tracks[inst->conductor_track].clips[c];
        if (cond_cl->note_count > 0 && cond_cl->cond_resp[t]) {
            pfx_init_defaults(&cond_fx);
            pfx_apply_params(&cond_fx, &cond_cl->pfx_params);
            cond_fx.track_idx = (uint8_t)inst->conductor_track;
            cond_fx.route     = ROUTE_SCHWUNG;
            cond_fx.rng       = 0xC04DBEEFu;
            do_cond = 1;
        }
    }

    /* Polymeter LCM extension (matches bake_clip): a short responder under a
     * longer conductor must be extended to LCM(respWin, condWin) so every
     * conductor page is captured. Only when do_cond; otherwise loops unchanged. */
    int effectiveLoops = loops;
    if (do_cond && cond_cl) {
        uint32_t respWinTicks = cycle_ticks;
        uint16_t cond_tps = cond_cl->ticks_per_step ? cond_cl->ticks_per_step
                                                     : (uint16_t)TICKS_PER_STEP;
        uint32_t condWinTicks = (uint32_t)cond_cl->length * cond_tps;
        if (respWinTicks > 0 && condWinTicks > respWinTicks) {
            uint32_t g = u32_gcd(respWinTicks, condWinTicks);
            uint32_t repeats = g ? (condWinTicks / g) : 1; /* lcm/respWin */
            if (repeats < 1) repeats = 1;
            effectiveLoops = loops * (int)repeats;
        }
    }
    if (out_total_ticks) *out_total_ticks = cycle_ticks * (uint32_t)effectiveLoops;

    static bake_note_t rmc_a[RMC_CAP];
    static bake_note_t rmc_b[RMC_CAP];
    const int rcap = cl->note_cap > BAKE_BUF ? (int)cl->note_cap : BAKE_BUF;   /* a cycle's notes */
    int total_out = 0;

    int loop;
    for (loop = 0; loop < effectiveLoops; loop++) {
        int wrapped = (loop >= wrap_from);
        uint32_t loop_offset = (uint32_t)loop * cycle_ticks;
        int a_count = 0;
        fx.note_random_walk = 0;   /* fresh walk; fx.rng persists → distinct pass per cycle */
        for (ni = 0; ni < cl->note_count && a_count < rcap; ni++) {
            const note_t *nn = &cl->notes[ni];
            if (nn->suppress_until_wrap) continue;
            if (nn->tick < win_start_tick || nn->tick >= win_start_tick + clip_ticks)
                continue;
            /* v=34 trig conditions: iter gates by bake cycle index, random rolls per-note */
            uint16_t _sidx = note_step(nn->tick, cl->cap, tps);
            if (!step_trig_pass(cl, _sidx, (uint32_t)loop, &fx.rng)) continue;
            uint32_t rel_tick = nn->tick - win_start_tick;
            uint32_t gate = compute_effective_gate_ticks(
                tps, nn->gate, cl->pfx_params.note_length_mode, fx.gate_time);
            int vel = (int)nn->vel + fx.velocity_offset;
            if (vel < 1) vel = 1; if (vel > 127) vel = 127;
            uint8_t gen[MAX_GEN_NOTES];
            int gc = pfx_build_gen_notes(inst, scale_aware, &fx, (int)nn->pitch, 0 /* track transpose is NOT baked */, gen);

            /* Apply Conductor (export, Next-style): each rendered responder note
             * takes the conductor offset at its OWN onset (abs tick across the
             * effective loops). Mirrors bake_clip's SCENE-bake fold. Scratch
             * buffer only — never mutates the session clip. */
            if (do_cond) {
                int cdeg = 0, csemi = 0;
                uint32_t resp_abs = loop_offset + rel_tick;
                if (conductor_bake_offset(inst, cond_cl, &cond_fx, resp_abs,
                                          &cond_rng, &cdeg, &csemi)) {
                    int coct = cond_cl->cond_oct[t];
                    int gj;
                    for (gj = 0; gj < gc; gj++) {
                        if (inst->scale_aware) {
                            int sn = (int)SCALE_SIZES[eff_pad_scale(inst)];
                            gen[gj] = (uint8_t)scale_transpose(inst, gen[gj],
                                          cdeg + coct * sn);
                        } else {
                            gen[gj] = (uint8_t)clamp_i((int)gen[gj] +
                                          csemi + coct * 12, 0, 127);
                        }
                    }
                }
            }

            uint32_t emit_ticks[2];
            int emit_count = compute_bake_emit_positions(pdir, paud, length, tps,
                                                          rel_tick, gate, emit_ticks);

            /* v=34 Ratchet bake: r evenly-spaced sub-hits at TPS/r within one
             * step; sub-hit gate = sub-interval. ratchet<2 => single emit. */
            uint8_t  _ratch = cl->step_ratchet[_sidx];
            if (_ratch < 2) _ratch = 1;
            uint16_t _sub_interval = (_ratch > 1) ? (uint16_t)(tps / _ratch) : 0;
            uint16_t _final_gate   = (_ratch > 1) ? (_sub_interval ? _sub_interval : 1)
                                                  : (uint16_t)gate;
            int ei, _k, gi;
            for (ei = 0; ei < emit_count && a_count < rcap; ei++) {
                uint32_t eff_tick = bake_apply_quantize(emit_ticks[ei], tps, cycle_steps, fx.quantize);
                for (_k = 0; _k < _ratch && a_count < rcap; _k++) {
                    uint32_t _sub_tick = eff_tick + (uint32_t)_k * _sub_interval;
                    if (_sub_tick >= cycle_ticks) break;
                    for (gi = 0; gi < gc && a_count < rcap; gi++)
                        rmc_a[a_count++] = (bake_note_t){ _sub_tick, _final_gate,
                                                          gen[gi], (uint8_t)vel, gen[0],
                                                          cl->step_xrev[_sidx], cl->step_xsemi[_sidx],
                                                          cl->step_xstart[_sidx], cl->step_xlen[_sidx] };
                }
            }
        }

        bake_note_t *in_buf = rmc_a, *out_buf = rmc_b;
        int in_count = a_count;
        for (si = 0; si < 2; si++) {
            int out_count;
            if (BAKE_STAGES[si] == BAKE_STAGE_MIDI_DLY)
                /* Wrapped cycle: generate all echoes (UINT32_MAX), fold mod cycle
                 * below → steady-state. Open cycle: stop echoes at cycle_ticks → clean
                 * first pass (tail cut by the loop brace anyway). */
                out_count = bake_stage_midi_dly(inst, scale_aware, 2, &fx, cycle_ticks,
                                                wrapped ? UINT32_MAX : cycle_ticks,
                                                in_buf, in_count, out_buf, rcap);
            else
                out_count = bake_stage_arp_out(inst, &fx, cycle_ticks,
                                               in_buf, in_count, out_buf, rcap, wrapped);
            bake_note_t *tmp = in_buf; in_buf = out_buf; out_buf = tmp;
            in_count = out_count;
        }

        for (ri = 0; ri < in_count && (sink || total_out < out_cap); ri++) {
            uint32_t tick = in_buf[ri].tick;
            if (wrapped) tick %= cycle_ticks;          /* fold within this cycle */
            else if (tick >= cycle_ticks) continue;    /* open: drop tail past cycle */
            if (sink) {
                fprintf(sink, "%u:%d:%d:%u;", (unsigned)(tick + loop_offset), (int)in_buf[ri].pitch,
                        (int)in_buf[ri].vel, (unsigned)in_buf[ri].gate);
                total_out++;
                continue;
            }
            out[total_out].tick  = tick + loop_offset;
            out[total_out].gate  = in_buf[ri].gate;
            out[total_out].pitch = in_buf[ri].pitch;
            out[total_out].vel   = in_buf[ri].vel;
            out[total_out].xrev = in_buf[ri].xrev; out[total_out].xsemi = in_buf[ri].xsemi;
            out[total_out].xstart = in_buf[ri].xstart; out[total_out].xlen = in_buf[ri].xlen;
            total_out++;
        }
    }
    return total_out;
}

/* Offline conductor-offset reconstruction for SCENE bake "Apply Conductor?".
 * Replicates the live transpose chain (conductor note -> NOTE FX gen[0] ->
 * degree/semitone offset relative to R) for a responder note whose absolute
 * tick across the N baked loops is `abs_tick`. Returns 1 and sets *deg/*semi
 * when a conductor note governs that tick (per gate-hold vs CdLk Lock + the
 * conductor clip's iteration/probability trig conditions), else 0 (snap to
 * zero -> no transpose).
 *
 * `cc`      = the conductor's clip at the scene index.
 * `cond_fx` = a play_fx_t built once from cc->pfx_params (conductor NOTE FX).
 * Polymeter: the conductor wraps at ITS OWN window length, independent of the
 *   responder. We compute the conductor-relative tick `rel = abs_tick %
 *   condWindowTicks` and the conductor trig cycle `condCycle = abs_tick /
 *   condWindowTicks`, so iteration trig advances per conductor wrap.
 * NoteFX random / step probability re-roll per call (per responder occurrence);
 *   acceptable freeze behavior — a flattened clip can't reproduce live S&H of
 *   a single RNG draw across all responders. */
static int conductor_bake_offset(seq8_instance_t *inst, clip_t *cc,
                                 play_fx_t *cond_fx, uint32_t abs_tick,
                                 uint32_t *cond_rng, int *deg, int *semi) {
    uint16_t ctps = cc->ticks_per_step ? cc->ticks_per_step
                                       : (uint16_t)TICKS_PER_STEP;
    uint32_t cond_win = (uint32_t)cc->length * ctps;
    if (cond_win == 0) return 0;
    /* Conductor wraps at its own window (polymeter). The conductor window is
     * anchored at loop_start, mirroring melodic playback. */
    uint32_t cwin_start = (uint32_t)cc->loop_start * ctps;
    uint32_t condCycle  = abs_tick / cond_win;
    uint32_t rel        = (abs_tick % cond_win) + cwin_start;

    note_t *chosen = NULL;
    if (cc->cond_lock) {
        /* Lock (sample-and-hold): most-recent conductor note onset <= rel that
         * passes trig; hold its offset. None at/before rel -> no transpose. */
        uint32_t best_tick = 0; int have = 0;
        uint16_t ni;
        for (ni = 0; ni < cc->note_count; ni++) {
            note_t *nn = &cc->notes[ni];
            if (!nn->active || nn->suppress_until_wrap) continue;
            if (nn->tick < cwin_start || nn->tick >= cwin_start + cond_win) continue;
            if (nn->tick > rel) continue;
            if (!have || nn->tick > best_tick) {
                uint16_t sidx = note_step(nn->tick, cc->cap, ctps);
                if (step_trig_pass(cc, sidx, condCycle, cond_rng)) {
                    best_tick = nn->tick; chosen = nn; have = 1;
                }
            }
        }
    } else {
        /* gate-hold: a conductor note active over [tick, tick+gate) covering rel
         * whose trig passes. */
        uint16_t ni;
        for (ni = 0; ni < cc->note_count; ni++) {
            note_t *nn = &cc->notes[ni];
            if (!nn->active || nn->suppress_until_wrap) continue;
            if (nn->tick < cwin_start || nn->tick >= cwin_start + cond_win) continue;
            if (!(nn->tick <= rel && rel < (uint32_t)nn->tick + nn->gate)) continue;
            uint16_t sidx = note_step(nn->tick, cc->cap, ctps);
            if (step_trig_pass(cc, sidx, condCycle, cond_rng)) { chosen = nn; break; }
        }
    }
    int R = eff_pad_key(inst) + 60;
    int gen0 = 0, _ap = chosen ? 1 : 0;
    if (chosen) {
        /* Conductor effective note = post-NOTE-FX gen[0]. Conductor is scale-aware
         * (offset math uses scale degrees) when global Scale-Aware is on. */
        int sa = (int)inst->scale_aware;
        uint8_t tmp[MAX_GEN_NOTES];
        int gc = pfx_build_gen_notes(inst, sa, cond_fx, (int)chosen->pitch, 0 /* not baked */, tmp);
        if (gc < 1) { _ap = 0; }
        else {
            gen0  = (int)tmp[0];
            *semi = gen0 - R;
            *deg  = note_abs_degree(inst, gen0) - note_abs_degree(inst, R);
        }
    }
    return _ap;
}

static uint32_t u32_gcd(uint32_t a, uint32_t b); /* fwd decl; defined below */

static void au_rmx_slicer_build(seq8_instance_t *inst, int t, int c);   /* setparam/sp_track_audio.c */

/* A Slicer clip's REMIX made its own: the remixed steps — what playback
 * builds — become the clip's notes, each step's sound its source step's with
 * the remix's reverse / pitch on top, and REMIX turns off. Bake and the
 * Ableton export both start here. Returns the notes it left. */
static int rmx_slicer_apply(seq8_instance_t *inst, int t, int c) {
    clip_t *cl = &inst->tracks[t].clips[c];
    {
        au_track_t *at = &inst->au_trk[t];
        /* (as long as the longest clip: a grown one's steps reach past 256) */
        static uint8_t xr[CLIP_CAP_MAX], xs[CLIP_CAP_MAX], xa[CLIP_CAP_MAX], xl[CLIP_CAP_MAX];
        const size_t ncap = cl->cap;
        uint16_t tps0 = cl->ticks_per_step ? cl->ticks_per_step : (uint16_t)TICKS_PER_STEP;
        int k, n;
        au_rmx_slicer_build(inst, t, c);
        n = at->rmx_sn_n < cl->note_cap ? at->rmx_sn_n : cl->note_cap;
        /* each remixed step's sound: its source step's own, the remix's on top */
        memset(xr, 0, ncap); memset(xs, 0, ncap); memset(xa, 0, ncap); memset(xl, 0, ncap);
        for (k = 0; k < n; k++) {
            const note_t *rn = &inst->rmx_sn[t][k];
            uint16_t id = (uint16_t)(rn->pad[0] | (rn->pad[1] << 8));
            uint16_t ss = id < cl->note_count ? note_step(cl->notes[id].tick, cl->cap, tps0) : 0;
            uint16_t d = note_step(rn->tick, cl->cap, tps0);
            int semi = (int)(int8_t)cl->step_xsemi[ss] + inst->rmx_ss[t][k];
            /* the step's Dir with REMIX's flip baked in: a flip turns a set
             * Dir round, and turns a step that followed its slice into the
             * slice's opposite, written out (a Dir has no "follow, flipped") */
            {
                uint8_t dir = cl->step_xrev[ss] <= AU_SDIR_REV ? cl->step_xrev[ss] : AU_SDIR_SLICE;
                if (inst->rmx_sr[t][k]) {
                    if (dir == AU_SDIR_SLICE) {
                        int sl = (int)rn->pitch - AU_NOTE_BASE;
                        const au_clip_t *sc = au_slot(inst, t, AU_SLC);
                        int srev = sl >= 0 && sl < AU_MAX_SLICES ? sc->sl[sl].rev : 0;
                        dir = srev ? AU_SDIR_FWD : AU_SDIR_REV;
                    } else dir = dir == AU_SDIR_FWD ? AU_SDIR_REV : AU_SDIR_FWD;
                }
                xr[d] = dir;
            }
            xs[d] = (uint8_t)(int8_t)(semi < -48 ? -48 : semi > 48 ? 48 : semi);
            xa[d] = cl->step_xstart[ss]; xl[d] = cl->step_xlen[ss];
        }
        for (k = 0; k < n; k++) {
            cl->notes[k] = inst->rmx_sn[t][k];
            cl->notes[k].pad[0] = cl->notes[k].pad[1] = 0;
            cl->notes[k].suppress_until_wrap = 0;
        }
        cl->note_count = (uint16_t)n;
        memcpy(cl->step_xrev, xr, ncap); memcpy(cl->step_xsemi, xs, ncap);
        memcpy(cl->step_xstart, xa, ncap); memcpy(cl->step_xlen, xl, ncap);
        cl->pfx_params.rmx_on = 0;
        at->rmx_sclip = 0xFF; at->rmx_slive = 0;           /* playback takes the clip as it is now */
    }
    return cl->note_count;
}

/* A melodic bake's result: the notes over total_ticks, the clip's new
 * length and step size (and, for the log, how it was made). `heap`: the
 * notes' room when computed off the SPI thread (the feeder frees it). */
typedef struct {
    bake_note_t *out; int n;
    uint16_t new_length, tps; uint32_t total_ticks;
    int capped, eff_loops, loops, cycle_steps, do_cond, out_cap;
    void *heap;
} bake_res_t;

/* Clip c of track t baked into r, nothing written to it: its notes through
 * the stages over `loops` passes, at most `max_len` steps (256 inline; a
 * grown clip's bake job: the size its clip was grown to). Inline on the SPI
 * thread in static room; with g_bake_off (the feeder) on the heap. 0 = no
 * result (the heap refused room). */
/* `src`: the clip read (the feeder's snapshot of it), NULL = clip c itself. */
static int bake_clip_compute(seq8_instance_t *inst, int t, int c, int loops, int wrap,
                             int apply_conductor, uint32_t max_len, const clip_t *src, bake_res_t *r) {
    seq8_track_t *tr = &inst->tracks[t];
    const clip_t *cl = src ? src : &tr->clips[c];
    int ni, si, ri;
    g_bake_fail = 0;
    memset(r, 0, sizeof *r);
    /* SCENE-bake "Apply Conductor?": fold the Conductor's transposition into
     * this responder clip against the Conductor's clip at the same scene index.
     * Only when requested, a Conductor exists, this isn't the Conductor track,
     * and this track responds in the Conductor's clip C. cond_fx is built once
     * (NOTE FX random re-rolls per responder occurrence — freeze behavior). */
    int do_cond = 0;
    clip_t *cond_cl = NULL;
    play_fx_t cond_fx;
    uint32_t cond_rng = 0xC04D1234u;
    if (apply_conductor && inst->conductor_track >= 0 &&
        t != inst->conductor_track) {
        cond_cl = &inst->tracks[inst->conductor_track].clips[c];
        if (cond_cl->cond_resp[t]) {
            pfx_init_defaults(&cond_fx);
            pfx_apply_params(&cond_fx, &cond_cl->pfx_params);
            cond_fx.track_idx = (uint8_t)inst->conductor_track;
            cond_fx.route     = ROUTE_SCHWUNG;
            cond_fx.rng       = 0xC04DBEEFu;
            do_cond = 1;
        }
    }
    play_fx_t fx;
    pfx_init_defaults(&fx);
    pfx_apply_params(&fx, &cl->pfx_params);
    fx.track_idx = (uint8_t)t;
    fx.route     = ROUTE_SCHWUNG;
    fx.rng       = 0xDEADBEEFu;

    int scale_aware = (int)inst->scale_aware;
    uint16_t tps    = cl->ticks_per_step ? cl->ticks_per_step : (uint16_t)TICKS_PER_STEP;
    uint16_t length = cl->length;
    uint32_t clip_ticks  = (uint32_t)length * tps;
    /* Window-only bake: notes outside [loop_start, loop_start+length) are
     * not played and therefore not baked. Tick math below operates in
     * window-relative space so the baked output anchors at step 0. */
    uint32_t win_start_tick = (uint32_t)cl->loop_start * tps;

    /* Direction- and style-aware bake. cycle_steps:
     *   Forward / Backward         = length
     *   PPf / PPb step style       = 2L-2 (endpoint plays once)
     *   PPf / PPb audio style      = 2L   (endpoint plays twice; fugue cycle)
     * Per source note we emit 1 or 2 directional positions inside one cycle;
     * the BAKE_STAGES operate on cycle_ticks (not clip_ticks) so MIDI DLY /
     * SEQ ARP wrap semantics match what live playback would do. */
    uint8_t pdir = cl->playback_dir;
    uint8_t paud = cl->playback_audio_reverse;
    uint16_t cycle_steps = playback_cycle_steps(pdir, paud, length);
    uint32_t cycle_ticks = (uint32_t)cycle_steps * tps;

    /* Polymeter LCM extension for Apply-Conductor scene bakes:
     * In live playback a short responder loops repeatedly under a longer
     * conductor (e.g. 1-page responder, 4-page conductor), each pass
     * transposed by the conductor offset at that absolute tick. A single
     * bake pass (cycle_ticks long) only overlaps the conductor's first
     * stretch, so the later conductor pages never get captured. To freeze
     * the full polymeter we must extend the baked responder to the LCM of
     * the two window lengths (in ticks). respWin = the responder's per-loop
     * window (cycle_ticks); condWin = the conductor clip's window. The
     * conductor offset path (conductor_bake_offset) already wraps each note
     * by abs_tick % condWin, so a baked span of LCM length sweeps every
     * conductor page across the extra repetitions.
     * Only applies when do_cond (apply_conductor + responder + conductor
     * present); otherwise effectiveLoops == loops and behavior is unchanged. */
    int effectiveLoops = loops;
    if (do_cond && cond_cl) {
        uint32_t respWinTicks = cycle_ticks;
        uint16_t cond_tps = cond_cl->ticks_per_step ? cond_cl->ticks_per_step
                                                     : (uint16_t)TICKS_PER_STEP;
        uint32_t condWinTicks = (uint32_t)cond_cl->length * cond_tps;
        if (respWinTicks > 0 && condWinTicks > respWinTicks) {
            uint32_t g = u32_gcd(respWinTicks, condWinTicks);
            uint32_t repeats = g ? (condWinTicks / g) : 1; /* lcm/respWin */
            if (repeats < 1) repeats = 1;
            effectiveLoops = loops * (int)repeats;
        }
    }

    uint16_t new_length  = (uint16_t)clamp_i((int)cycle_steps * effectiveLoops, 1, (int)max_len);
    uint32_t total_ticks = (uint32_t)new_length * tps;

    static bake_note_t bake_a_s[BAKE_BUF];
    static bake_note_t bake_b_s[BAKE_BUF];
    static bake_note_t bake_out_s[BAKE_BUF * 4]; /* accumulates all cycles */
    bake_note_t *bake_a = bake_a_s, *bake_b = bake_b_s, *bake_out = bake_out_s;
    int rcap = BAKE_BUF;          /* a cycle's notes */
    int total_out = 0;
    int out_cap   = BAKE_BUF * 4; /* bake_out capacity; effectiveLoops may exceed `loops` */
    int _bake_capped = 0;
    if (g_bake_off) {             /* off the SPI thread: a grown clip's room, on the heap */
        rcap = cl->note_cap > BAKE_BUF ? (int)cl->note_cap : BAKE_BUF;
        const int ncap = (int)CLIP_NOTE_CAP(max_len > SEQ_STEPS ? max_len : SEQ_STEPS);
        out_cap = ncap > BAKE_BUF * 4 ? ncap : BAKE_BUF * 4;
        bake_a = malloc((size_t)rcap * sizeof *bake_a);
        bake_b = malloc((size_t)rcap * sizeof *bake_b);
        bake_out = malloc((size_t)out_cap * sizeof *bake_out);
        if (!bake_a || !bake_b || !bake_out) { free(bake_a); free(bake_b); free(bake_out); return 0; }
    }

    int loop;
    for (loop = 0; loop < effectiveLoops; loop++) {
        uint32_t loop_offset = (uint32_t)loop * cycle_ticks;
        int a_count = 0;
        fx.note_random_walk = 0; /* fresh walk each cycle so loops produce independent pitch sequences */

        /* Stage 0: NOTEFX + HARMZ — reads cl->notes (unmodified until clip_init below).
         * For each source note we compute the directional position(s) inside
         * this cycle and emit there. PP yields up to 2 positions per source
         * note (ascending + descending), endpoints only emit once. */
        for (ni = 0; ni < cl->note_count && a_count < rcap; ni++) {
            note_t *nn = &cl->notes[ni];
            if (nn->suppress_until_wrap) continue;
            if (nn->tick < win_start_tick || nn->tick >= win_start_tick + clip_ticks)
                continue;
            /* v=34 trig conditions: iter gates by bake cycle index, random rolls per-note */
            uint16_t _sidx = note_step(nn->tick, cl->cap, tps);
            if (!step_trig_pass(cl, _sidx, (uint32_t)loop, &fx.rng)) continue;
            uint32_t rel_tick = nn->tick - win_start_tick;

            uint32_t gate = compute_effective_gate_ticks(
                tps, nn->gate, cl->pfx_params.note_length_mode, fx.gate_time);
            int vel = (int)nn->vel + fx.velocity_offset;
            if (vel < 1) vel = 1; if (vel > 127) vel = 127;
            uint8_t gen[MAX_GEN_NOTES];
            int gc = pfx_build_gen_notes(inst, scale_aware, &fx, (int)nn->pitch, 0 /* track transpose is NOT baked */, gen);

            /* Apply Conductor (SCENE bake, Next-style): each baked responder
             * note takes the conductor offset at its OWN onset (loop_offset +
             * rel_tick = abs tick across the N baked loops). Mirrors
             * conductor_transpose_gen: scale-aware degree / chromatic semitone +
             * per-track Octave (cond_oct). */
            if (do_cond) {
                int cdeg = 0, csemi = 0;
                uint32_t resp_abs = loop_offset + rel_tick;
                if (conductor_bake_offset(inst, cond_cl, &cond_fx, resp_abs,
                                          &cond_rng, &cdeg, &csemi)) {
                    int coct = cond_cl->cond_oct[t];
                    int gj;
                    for (gj = 0; gj < gc; gj++) {
                        if (inst->scale_aware) {
                            int sn = (int)SCALE_SIZES[eff_pad_scale(inst)];
                            gen[gj] = (uint8_t)scale_transpose(inst, gen[gj],
                                          cdeg + coct * sn);
                        } else {
                            gen[gj] = (uint8_t)clamp_i((int)gen[gj] +
                                          csemi + coct * 12, 0, 127);
                        }
                    }
                }
            }

            uint32_t emit_ticks[2];
            int emit_count = compute_bake_emit_positions(pdir, paud, length, tps,
                                                          rel_tick, gate, emit_ticks);

            /* v=34 Ratchet bake: r sub-hits tiling one step, gate=sub-interval. */
            uint8_t  _ratch = cl->step_ratchet[_sidx];
            if (_ratch < 2) _ratch = 1;
            uint16_t _sub_interval = (_ratch > 1) ? (uint16_t)(tps / _ratch) : 0;
            uint16_t _final_gate   = (_ratch > 1) ? (_sub_interval ? _sub_interval : 1)
                                                  : (uint16_t)gate;

            int ei, _k, gi;
            for (ei = 0; ei < emit_count && a_count < rcap; ei++) {
                uint32_t eff_tick = bake_apply_quantize(emit_ticks[ei], tps, cycle_steps, fx.quantize);
                for (_k = 0; _k < _ratch && a_count < rcap; _k++) {
                    uint32_t _sub_tick = eff_tick + (uint32_t)_k * _sub_interval;
                    if (_sub_tick >= cycle_ticks) break;
                    for (gi = 0; gi < gc && a_count < rcap; gi++)
                        bake_a[a_count++] = (bake_note_t){ _sub_tick, _final_gate,
                                                           gen[gi], (uint8_t)vel, gen[0],
                                                           cl->step_xrev[_sidx], cl->step_xsemi[_sidx],
                                                           cl->step_xstart[_sidx], cl->step_xlen[_sidx] };
                }
            }
        }

        /* Process BAKE_STAGES — clip_ticks param = cycle_ticks for PP (so
         * delay echo wrap math matches live playback's cycle). */
        bake_note_t *in_buf = bake_a, *out_buf = bake_b;
        int in_count = a_count;
        for (si = 0; si < 2; si++) {
            int out_count;
            if (BAKE_STAGES[si] == BAKE_STAGE_MIDI_DLY)
                out_count = bake_stage_midi_dly(inst, scale_aware, effectiveLoops == 1 ? 2 : 1, &fx, cycle_ticks,
                                                (wrap && loop == effectiveLoops - 1) ? UINT32_MAX
                                                    : (uint32_t)(effectiveLoops - loop) * cycle_ticks,
                                                in_buf, in_count, out_buf, rcap);
            else
                out_count = bake_stage_arp_out(inst, &fx, cycle_ticks,
                                               in_buf, in_count, out_buf, rcap, wrap && loop == effectiveLoops - 1);
            bake_note_t *tmp = in_buf; in_buf = out_buf; out_buf = tmp;
            in_count = out_count;
        }

        /* Accumulate this cycle with loop_offset; wrap overflow back to start if requested */
        if (in_count > 0 && total_out >= out_cap) _bake_capped = 1;
        for (ri = 0; ri < in_count && total_out < out_cap; ri++) {
            if (total_out + 1 >= out_cap) _bake_capped = 1;
            uint32_t tick = in_buf[ri].tick + loop_offset;
            if (tick >= total_ticks) {
                if (!wrap) continue;
                tick %= total_ticks;
            }
            bake_out[total_out].tick  = tick;
            bake_out[total_out].gate  = in_buf[ri].gate;
            bake_out[total_out].pitch = in_buf[ri].pitch;
            bake_out[total_out].vel   = in_buf[ri].vel;
            bake_out[total_out].xrev = in_buf[ri].xrev; bake_out[total_out].xsemi = in_buf[ri].xsemi;
            bake_out[total_out].xstart = in_buf[ri].xstart; bake_out[total_out].xlen = in_buf[ri].xlen;
            total_out++;
        }
    }
    if (g_bake_off) {
        free(bake_a); free(bake_b);
        if (g_bake_fail) { free(bake_out); return 0; }
    }
    r->out = bake_out; r->n = total_out; r->heap = g_bake_off ? bake_out : NULL;
    r->new_length = new_length; r->tps = tps; r->total_ticks = total_ticks;
    r->capped = _bake_capped; r->eff_loops = effectiveLoops; r->loops = loops;
    r->cycle_steps = cycle_steps; r->do_cond = do_cond; r->out_cap = out_cap;
    return 1;
}

/* ...and written into it (the SPI thread): what the bake leaves. */
static void bake_clip_write(seq8_instance_t *inst, int t, int c, const bake_res_t *r) {
    seq8_track_t *tr = &inst->tracks[t];
    clip_t *cl = &tr->clips[c];
    const uint16_t new_length = r->new_length, tps = r->tps;
    const uint32_t total_ticks = r->total_ticks;
    const bake_note_t *bake_out = r->out;
    const int total_out = r->n;
    int ri;
    /* Write results back; clip_init also clears pfx_params + resets playback_dir
     * to Forward (direction is now "frozen" into the note positions). */
    /* P7: the PARAM AUTOMATION store's entries are pinned to the PRE-bake
     * length BEFORE the length change — a clip-following entry would otherwise
     * stretch across the unrolled clip and lose the note<->automation alignment
     * the user heard. (The old CC lanes that once shared this pin left in P8.) */
    /* ...and whenever the loop did not start at step 1: the length may be
     * unchanged, but clip_init below resets loop_start and the notes were
     * rebased to 0, so a clip-following entry would look in the wrong place. */
    if (new_length != cl->length || cl->loop_start != 0)
        pa_pin_clip_length(inst, t, c, (uint32_t)cl->loop_start * (uint32_t)cl->ticks_per_step,
                           (uint32_t)cl->length * (uint32_t)cl->ticks_per_step);
    clip_init(cl);
    cl->ticks_per_step = tps;
    cl->length         = new_length;
    for (ri = 0; ri < total_out; ri++) {
        bake_note_t *bn = &bake_out[ri];
        if (bn->tick < total_ticks)
            clip_insert_note(cl, bn->tick, bn->gate, bn->pitch, bn->vel);
    }
    clip_build_steps_from_notes(cl);
    /* a Slicer's steps keep their own sound: each on the step its note lands on */
    if (tr->pad_mode == PAD_MODE_SLICER)
        for (ri = 0; ri < total_out; ri++) {
            const bake_note_t *bn = &bake_out[ri];
            if (bn->tick >= total_ticks) continue;
            uint16_t d = note_step(bn->tick, cl->cap, tps);
            cl->step_xrev[d] = bn->xrev; cl->step_xsemi[d] = bn->xsemi;
            cl->step_xstart[d] = bn->xstart; cl->step_xlen[d] = bn->xlen;
        }
    if (c == tr->active_clip)
        pfx_sync_from_clip(tr);
    inst->state_dirty = 1;
    /* Conductor-LCM extension may push the baked span past the bake_out
     * buffer cap (or the 256-step clip length clamp). The existing guards
     * truncate safely; surface it so the silent cap is visible. */
    if (r->do_cond && (r->capped ||
            r->cycle_steps * r->eff_loops > new_length)) {
        char _bcap[120];
        snprintf(_bcap, sizeof(_bcap),
            "  bakeclip t=%d CAPPED effLoops=%d (loops=%d) newLen=%d out=%d/%d",
            t, r->eff_loops, r->loops, (int)new_length, total_out, r->out_cap);
        seq8_ilog(inst, _bcap);
    }
}

static void bake_clip(seq8_instance_t *inst, int t, int c, int loops, int wrap,
                      int apply_conductor) {
    seq8_track_t *tr = &inst->tracks[t];
    clip_t *cl;
    if (tr->pad_mode == PAD_MODE_DRUM) return;
    if (tr->pad_mode == PAD_MODE_CONDUCT) return; /* Conductor has no bake output */
    cl = &tr->clips[c];
    if (cl->ext) return;                          /* a grown clip: bake holds 256 steps */
    if (cl->note_count == 0) return;
    if (loops < 1) loops = 1;
    if (loops > 4) loops = 4;

    undo_begin_single(inst, t, c);

    /* REMIX on a Slicer: it comes first in the signal (the remix makes the
     * notes NOTE FX then plays with), so the bake takes the remixed steps —
     * exactly what playback builds — as the clip's, and turns REMIX off; the
     * stages below then bake NOTE FX over them (Josh, 2026-11-11: "the idea
     * behind bake is flatten what you hear in the context of the track type") */
    if (tr->pad_mode == PAD_MODE_SLICER && cl->pfx_params.rmx_on) {
        if (!rmx_slicer_apply(inst, t, c)) { clip_build_steps_from_notes(cl); inst->state_dirty = 1; return; }
    }
    bake_res_t r;
    if (!bake_clip_compute(inst, t, c, loops, wrap, apply_conductor, SEQ_STEPS, NULL, &r)) return;
    bake_clip_write(inst, t, c, &r);
}

/* ---- The bake job: a grown clip's bake ----
 * The SPI thread never allocates, and a clip grown past 256 steps bakes into
 * more notes than the static buffers hold, in more time than a block has. So
 * its bake is a job, one at a time (a new bake ends the one before):
 *   BK_ROOM     the clip grows as far as the result reaches (a bake unrolls
 *               loops), and its Undo step's room is made. A Slicer's REMIX is
 *               applied then (the step taken first), as the inline bake does.
 *   BK_COMPUTE  the feeder bakes a snapshot of the clip on the heap
 *               (bk_service) and hands the result over, with a hash of what
 *               it read. The SPI thread writes it once the clip still hashes
 *               the same (the Undo step taken first) — an edit since: baked
 *               again — and gives the result back for the feeder to free.
 *   BK_DONE, BK_REFUSED (the song's memory) or BK_BUSY (the clip kept
 *   changing under it: BK_TRIES bakes thrown away).
 * The UI sends the bake with a sequence number and waits on bake_ready
 * "<seq> <state>": 1 done, 0 working, -1 refused, -2 busy. A bake that is not a job
 * answers 1 at once. bake_cancel ends a job (a clip it grew stays grown). */
enum { BK_IDLE = 0, BK_ROOM = 1, BK_COMPUTE = 2, BK_DONE = 3, BK_REFUSED = -1, BK_BUSY = -2 };
#define BK_TRIES 8
typedef struct {
    bake_res_t r;
    uint64_t hash;                     /* of what the bake read (bk_src_hash) */
    uint32_t seq, cap;                 /* the job it was baked for */
    uint8_t  t, c, loops, wrap, fail;
} bk_res_t;

static void pa_long_lanes(const seq8_instance_t *inst, int t, int c, uint32_t *n, uint32_t *most);   /* seq8_param_auto.c */
static int undo_slots_room(seq8_instance_t *inst, int ns, const uint32_t *need, const uint32_t *lane_n,
                           const uint32_t *lane_cap, int ask, int lslot);

static uint64_t bk_mix(uint64_t h, const void *p, size_t n) {
    const uint8_t *b = (const uint8_t *)p;
    for (; n >= 8; b += 8, n -= 8) { uint64_t w; memcpy(&w, b, 8); h = (h ^ w) * 0x100000001b3ull; h ^= h >> 29; }
    for (; n; n--) h = (h ^ *b++) * 0x100000001b3ull;
    return h;
}
/* What a melodic bake of cl reads: its settings, its notes, its step arrays.
 * The feeder hashes it before baking, the SPI thread before writing. */
static uint64_t bk_src_hash(const seq8_instance_t *inst, const clip_t *cl) {
    const uint32_t cap = cl->cap;
    const uint32_t nc = cl->note_count < cl->note_cap ? cl->note_count : cl->note_cap;
    const uint32_t hd[4] = { cap, nc, ((uint32_t)cl->length << 16) | cl->loop_start,
                             ((uint32_t)cl->ticks_per_step << 16) | ((uint32_t)cl->playback_dir << 8) | cl->playback_audio_reverse };
    const uint8_t *arr[7] = { cl->step_iter, cl->step_random, cl->step_ratchet, cl->step_xrev,
                              cl->step_xsemi, cl->step_xstart, cl->step_xlen };
    uint64_t h = bk_mix(1469598103934665603ull, hd, sizeof hd);
    h = bk_mix(h, &cl->pfx_params, sizeof cl->pfx_params);
    h = bk_mix(h, &inst->scale_aware, sizeof inst->scale_aware);
    h = bk_mix(h, cl->notes, (size_t)nc * sizeof(note_t));
    for (int i = 0; i < 7; i++) h = bk_mix(h, arr[i], cap);
    return h;
}

/* FEEDER: clip (t,c) as it stands, on the heap, bound to the storage it has.
 * The SPI thread may change it meanwhile, so every bound is the block's or
 * clamped to it (the block is not freed under the feeder: cb_service frees on
 * this thread). What it reads torn, the hash tells. */
static clip_t *bk_snapshot(seq8_instance_t *inst, int t, int c) {
    const clip_t *o = &inst->tracks[t].clips[c];
    clip_t *s = (clip_t *)malloc(sizeof *s);
    if (!s) return NULL;
    memcpy(s, o, sizeof *s);
    s->ext = __atomic_load_n(&o->ext, __ATOMIC_ACQUIRE);
    if (s->ext) {
        uint32_t have = ((const cb_hdr_t *)s->ext)->cap;
        if (have > CLIP_CAP_MAX) have = CLIP_CAP_MAX;
        if (s->cap > have || s->cap < SEQ_STEPS || s->cap % SEQ_STEPS) s->cap = (uint16_t)(have - have % SEQ_STEPS);
    }
    clip_bind(s);
    if (s->note_count > s->note_cap) s->note_count = s->note_cap;
    if (s->length < 1) s->length = 1;
    if (s->length > s->cap) s->length = s->cap;
    if ((uint32_t)s->loop_start + s->length > s->cap) s->loop_start = (uint16_t)(s->cap - s->length);
    return s;
}

/* FEEDER: free what the SPI thread gave back; bake the job waiting. */
static void bk_service(seq8_instance_t *inst) {
    bk_res_t *f = (bk_res_t *)__atomic_exchange_n(&inst->bk_free, NULL, __ATOMIC_ACQ_REL);
    if (f) { free(f->r.heap); free(f); }
    if (__atomic_load_n(&inst->bk_state, __ATOMIC_ACQUIRE) != BK_COMPUTE) return;
    if (__atomic_load_n(&inst->bk_res, __ATOMIC_ACQUIRE)) return;          /* one not taken yet */
    bk_res_t *res = (bk_res_t *)calloc(1, sizeof *res);
    if (!res) return;                                                     /* next time */
    res->seq = __atomic_load_n(&inst->bk_seq, __ATOMIC_ACQUIRE);
    res->t = inst->bk_t; res->c = inst->bk_c; res->loops = inst->bk_loops; res->wrap = inst->bk_wrap;
    res->cap = inst->bk_cap;
    if (res->t >= NUM_TRACKS || !clip_idx_ok(res->c)) { free(res); return; }
    clip_t *s = bk_snapshot(inst, res->t, res->c);
    if (!s) res->fail = 1;
    else {
        res->hash = bk_src_hash(inst, s);
        g_bake_off = 1;
        if (!bake_clip_compute(inst, res->t, res->c, res->loops, res->wrap, 0, res->cap, s, &res->r)) res->fail = 1;
        g_bake_off = 0;
        free(s);
    }
    __atomic_store_n(&inst->bk_res, res, __ATOMIC_RELEASE);
}

/* The feeder stopped: what it held. */
static void bk_shutdown(seq8_instance_t *inst) {
    bk_res_t *r[2] = { (bk_res_t *)inst->bk_res, (bk_res_t *)inst->bk_free };
    for (int i = 0; i < 2; i++) if (r[i]) { free(r[i]->r.heap); free(r[i]); }
    inst->bk_res = inst->bk_free = NULL;
}

/* The steps a bake of cl over `loops` passes reaches (at most the longest clip). */
static uint32_t bk_reach(const clip_t *cl, int loops) {
    const uint32_t n = (uint32_t)playback_cycle_steps(cl->playback_dir, cl->playback_audio_reverse, cl->length) * (uint32_t)loops;
    return n > CLIP_CAP_MAX ? CLIP_CAP_MAX : n;
}
/* SPI thread: does the clip need a job to bake? A melodic clip with notes,
 * grown, or unrolled past 256 steps. */
static int bk_wanted(const seq8_instance_t *inst, int t, int c, int loops) {
    const seq8_track_t *tr = &inst->tracks[t];
    const clip_t *cl = &tr->clips[c];
    return tr->pad_mode != PAD_MODE_DRUM && tr->pad_mode != PAD_MODE_CONDUCT && cl->note_count
        && (cl->ext || bk_reach(cl, loops) > SEQ_STEPS);
}
/* SPI thread: the bake key, for a grown clip. */
static void bk_start(seq8_instance_t *inst, int t, int c, int loops, int wrap, uint32_t seq) {
    const clip_t *cl = &inst->tracks[t].clips[c];
    uint32_t need = bk_reach(cl, loops);
    if (need < cl->cap) need = cl->cap;
    inst->bk_seq = seq;
    inst->bk_t = (uint8_t)t; inst->bk_c = (uint8_t)c;
    inst->bk_loops = (uint8_t)loops; inst->bk_wrap = (uint8_t)wrap;
    inst->bk_cap = (need + SEQ_STEPS - 1) / SEQ_STEPS * SEQ_STEPS;
    inst->bk_tries = 0; inst->bk_asked = 0; inst->bk_undone = 0;
    __atomic_store_n(&inst->bk_state, (int8_t)BK_ROOM, __ATOMIC_RELEASE);
}
/* SPI thread: a bake answered at once (not a job), or a job ended. */
static void bk_answer(seq8_instance_t *inst, uint32_t seq, int state) {
    inst->bk_seq = seq;
    __atomic_store_n(&inst->bk_state, (int8_t)state, __ATOMIC_RELEASE);
}

/* SPI thread: the room for the clip's Undo step. 1 in, 0 not yet, -1 refused. */
static int bk_undo_room(seq8_instance_t *inst, int t, int c) {
    uint32_t need = inst->tracks[t].clips[c].cap, ln = 0, lc = 0;
    if (song_hid_mask(&inst->song)) return 1;          /* (the song keeps no Undo meanwhile) */
    pa_long_lanes(inst, t, c, &ln, &lc);
    return undo_slots_room(inst, 1, &need, &ln, &lc, 1, -1);
}

/* SPI thread, once a block. */
static void bk_step(seq8_instance_t *inst) {
    const int t = inst->bk_t, c = inst->bk_c;
    bk_res_t *r = (bk_res_t *)__atomic_load_n(&inst->bk_res, __ATOMIC_ACQUIRE);
    if (r && !__atomic_load_n(&inst->bk_free, __ATOMIC_ACQUIRE)) {
        const int mine = inst->bk_state == BK_COMPUTE && r->seq == inst->bk_seq && r->t == t && r->c == c
                      && r->loops == inst->bk_loops && r->wrap == inst->bk_wrap && r->cap == inst->bk_cap;
        if (mine && !r->fail) {
            const int u = bk_undo_room(inst, t, c);
            if (u == 0) return;                          /* kept until its Undo room is back */
            if (u < 0) bk_answer(inst, inst->bk_seq, BK_REFUSED);
            else if (bk_src_hash(inst, &inst->tracks[t].clips[c]) != r->hash) {
                if (++inst->bk_tries >= BK_TRIES) bk_answer(inst, inst->bk_seq, BK_BUSY);   /* else baked again */
            } else {
                if (!inst->bk_undone) undo_begin_single(inst, t, c);
                bake_clip_write(inst, t, c, &r->r);
                bk_answer(inst, inst->bk_seq, BK_DONE);
            }
        } else if (mine) bk_answer(inst, inst->bk_seq, BK_REFUSED);
        __atomic_store_n(&inst->bk_res, NULL, __ATOMIC_RELEASE);
        __atomic_store_n(&inst->bk_free, r, __ATOMIC_RELEASE);   /* the feeder frees it */
        return;
    }
    if (inst->bk_state != BK_ROOM) return;
    seq8_track_t *tr = &inst->tracks[t];
    clip_t *cl = &tr->clips[c];
    if (cl->cap < inst->bk_cap) {                        /* grown as far as the result */
        if (inst->cb_refused[t][c] && inst->bk_asked) { bk_answer(inst, inst->bk_seq, BK_REFUSED); return; }
        if ((!inst->cb_pending[t][c] || inst->cb_refused[t][c]) && clip_grow_request(inst, t, c, inst->bk_cap))
            inst->bk_asked = 1;
        return;
    }
    {
        const int u = bk_undo_room(inst, t, c);
        if (u < 0) { bk_answer(inst, inst->bk_seq, BK_REFUSED); return; }
        if (!u) return;
    }
    /* REMIX on a Slicer first, as the inline bake: its step taken now */
    if (tr->pad_mode == PAD_MODE_SLICER && cl->pfx_params.rmx_on) {
        undo_begin_single(inst, t, c);
        inst->bk_undone = 1;
        if (!rmx_slicer_apply(inst, t, c)) {
            clip_build_steps_from_notes(cl); inst->state_dirty = 1;
            bk_answer(inst, inst->bk_seq, BK_DONE);
            return;
        }
    }
    __atomic_store_n(&inst->bk_state, (int8_t)BK_COMPUTE, __ATOMIC_RELEASE);
}

/* Per-lane drum bake: applies vel/gate/timing/arp effects per lane.
 * HARMZ and pitch transforms are discarded — drum lanes play at their
 * fixed midi_note regardless of stored pitch.
 * Undo restores notes/steps; pfx_params are not saved in drum undo snapshots. */
static void bake_drum_lane(seq8_instance_t *inst, int t, int c, int lane, int loops, int wrap) {
    seq8_track_t *tr = &inst->tracks[t];
    int ni;
    if (!tr->drum_clips[c]) return;               /* not a drum clip: nothing to bake */
    if (dl_r(tr->drum_clips[c], lane)->clip.ext) return;   /* a grown lane: bake holds 256 steps */
    if (dl_r(tr->drum_clips[c], lane)->clip.note_count == 0) return;
    if (loops < 1) loops = 1;
    if (loops > 4) loops = 4;

    undo_begin_drum_clip(inst, t, c);

    int scale_aware = (int)inst->scale_aware;
    static bake_note_t dl_a[BAKE_BUF];
    static bake_note_t dl_b[BAKE_BUF];
    static bake_note_t dl_out[BAKE_BUF * 4];

    {
        drum_lane_t *dl = dl_w(inst, tr->drum_clips[c], lane);   /* has notes: owned */
        if (!dl) return;
        clip_t *cl = &dl->clip;

        play_fx_t fx;
        pfx_init_defaults(&fx);
        { const drum_pfx_params_t *_dp = &dl->pfx_params;
          fx.gate_time       = _dp->gate_time;
          fx.velocity_offset = _dp->velocity_offset;
          fx.quantize        = _dp->quantize;
          fx.delay_time_idx  = _dp->delay_time_idx;
          fx.delay_level     = _dp->delay_level;
          fx.repeat_times    = _dp->repeat_times;
          fx.fb_velocity     = _dp->fb_velocity;
          fx.fb_gate_time    = _dp->fb_gate_time;
          fx.fb_clock        = _dp->fb_clock;
          fx.delay_retrig    = _dp->delay_retrig; }
        fx.track_idx = (uint8_t)t;
        fx.route     = ROUTE_SCHWUNG;
        fx.rng       = 0xDEADBEEFu;

        uint16_t tps    = cl->ticks_per_step ? cl->ticks_per_step : (uint16_t)TICKS_PER_STEP;
        uint16_t length = cl->length;
        uint32_t clip_ticks  = (uint32_t)length * tps;
        uint32_t win_start_tick = (uint32_t)cl->loop_start * tps;

        /* Direction- and style-aware bake — see bake_clip above for full design. */
        uint8_t pdir = cl->playback_dir;
        uint8_t paud = cl->playback_audio_reverse;
        uint16_t cycle_steps = playback_cycle_steps(pdir, paud, length);
        uint32_t cycle_ticks = (uint32_t)cycle_steps * tps;

        uint16_t new_length  = (uint16_t)clamp_i((int)cycle_steps * loops, 1, 256);
        uint32_t total_ticks = (uint32_t)new_length * tps;
        int total_out = 0;
        int out_cap   = BAKE_BUF * loops;
        int loop, si, ri;

        for (loop = 0; loop < loops; loop++) {
            uint32_t loop_offset = (uint32_t)loop * cycle_ticks;
            fx.note_random_walk = 0;
            int a_count = 0;

            /* Stage 0: vel/gate from NOTE FX — no pitch/HARMZ expansion.
             * Window-only: skip notes outside [loop_start, loop_start+length).
             * Each source note yields 1 or 2 directional positions inside the
             * cycle (PP middle steps emit twice; endpoints once). */
            for (ni = 0; ni < cl->note_count && a_count < BAKE_BUF; ni++) {
                note_t *nn = &cl->notes[ni];
                if (nn->suppress_until_wrap) continue;
                if (nn->tick < win_start_tick || nn->tick >= win_start_tick + clip_ticks)
                    continue;
                /* v=34 trig conditions: iter gates by bake cycle index, random rolls per-note */
                uint16_t _sidx = note_step(nn->tick, SEQ_STEPS, tps);
                if (!step_trig_pass(cl, _sidx, (uint32_t)loop, &fx.rng)) continue;
                uint32_t rel_tick = nn->tick - win_start_tick;
                uint32_t gate = compute_effective_gate_ticks(
                    tps, nn->gate, dl->pfx_params.note_length_mode, fx.gate_time);
                int vel = (int)nn->vel + fx.velocity_offset;
                if (vel < 1) vel = 1; if (vel > 127) vel = 127;

                uint32_t emit_ticks[2];
                int emit_count = compute_bake_emit_positions(pdir, paud, length, tps,
                                                              rel_tick, gate, emit_ticks);

                /* v=34 Ratchet bake: r sub-hits tiling one step, gate=sub-interval. */
                uint8_t  _ratch = cl->step_ratchet[_sidx];
                if (_ratch < 2) _ratch = 1;
                uint16_t _sub_interval = (_ratch > 1) ? (uint16_t)(tps / _ratch) : 0;
                uint16_t _final_gate   = (_ratch > 1) ? (_sub_interval ? _sub_interval : 1)
                                                      : (uint16_t)gate;
                _final_gate = bake_drum_hit_len(_final_gate, fx.gate_time);   /* ruling A8 */
                int ei, _k;
                for (ei = 0; ei < emit_count && a_count < BAKE_BUF; ei++) {
                    uint32_t eff_tick = bake_apply_quantize(emit_ticks[ei], tps, cycle_steps, fx.quantize);
                    for (_k = 0; _k < _ratch && a_count < BAKE_BUF; _k++) {
                        uint32_t _sub_tick = eff_tick + (uint32_t)_k * _sub_interval;
                        if (_sub_tick >= cycle_ticks) break;
                        dl_a[a_count++] = (bake_note_t){ _sub_tick, _final_gate,
                                                         dl->midi_note, (uint8_t)vel, dl->midi_note };
                    }
                }
            }

            bake_note_t *in_buf = dl_a, *out_buf = dl_b;
            int in_count = a_count;
            for (si = 0; si < 2; si++) {
                int out_count;
                if (BAKE_STAGES[si] == BAKE_STAGE_MIDI_DLY)
                    out_count = bake_stage_midi_dly(inst, scale_aware, 0, &fx, cycle_ticks,
                                                    (wrap && loop == loops - 1) ? UINT32_MAX
                                                        : (uint32_t)(loops - loop) * cycle_ticks,
                                                    in_buf, in_count, out_buf, BAKE_BUF);
                else
                    out_count = bake_stage_arp_out(inst, &fx, cycle_ticks,
                                                   in_buf, in_count, out_buf, BAKE_BUF, 0);
                bake_note_t *tmp = in_buf; in_buf = out_buf; out_buf = tmp;
                in_count = out_count;
            }

            for (ri = 0; ri < in_count && total_out < out_cap; ri++) {
                uint32_t tick = in_buf[ri].tick + loop_offset;
                if (tick >= total_ticks) {
                    if (!wrap) continue;
                    tick %= total_ticks;
                }
                dl_out[total_out].tick  = tick;
                dl_out[total_out].gate  = in_buf[ri].gate;
                dl_out[total_out].pitch = dl->midi_note;
                dl_out[total_out].vel   = in_buf[ri].vel;
                total_out++;
            }
        }

        clip_init(cl);  /* also resets playback_dir to Forward */
        cl->ticks_per_step = tps;
        cl->length = new_length;
        for (ri = 0; ri < total_out; ri++) {
            bake_note_t *bn = &dl_out[ri];
            if (bn->tick < total_ticks)
                clip_insert_note(cl, bn->tick, bake_drum_gate_for(bn->gate, fx.gate_time), dl->midi_note, bn->vel);
        }
        clip_build_steps_from_notes(cl);
        drum_pfx_params_init(&dl->pfx_params);
        dl->pfx_params.gate_time = fx.gate_time;    /* kept: the lengths above are written for it */
    }
    if (c == (int)tr->active_clip)
        drum_pfx_apply_params(&tr->drum_lane_pfx[lane],
                              &dl_r(tr->drum_clips[c], lane)->pfx_params);
    inst->state_dirty = 1;
}

/* Cap for the exported drum-clip span (LCM of lane loop-lengths). Coprime lane
 * lengths blow the LCM up; cap at 64 bars and snap to a clean multiple of the
 * longest lane so that lane still loops seamlessly (rare degenerate case). */
#define EXPORT_DRUM_MAX_TICKS 24576u   /* 64 bars * 384 ticks/bar */

/* SCENE bake "Apply Conductor?" on an Audio clip (Josh, 2026-10-30: "a").
 * Its notes are chops, so they are never transposed: the Conductor repitches
 * an Audio track (au_cond_now). The shift is folded into the clip's Pitch
 * only when it is ONE shift wherever the clip takes it — a Slice clip at each
 * chop's onset, a Loop clip at its wrap (Next) or all through (Now), over
 * every pass until both windows line up. Returns 1 and sets *semis then, 0
 * when it changes (or the Pitch cannot hold it): the clip is left alone and
 * the track keeps following live. Call before bake_clip changes the clip. */
#define AU_BAKE_PASSES 64      /* what bounds the work: bake_scene runs on the SPI thread, and
                                 * the Audio fold walks every note of every pass of the span */
static int au_bake_cond(seq8_instance_t *inst, int t, int c, int *semis) {
    clip_t *cl = &inst->tracks[t].clips[c];
    clip_t *cc;
    au_clip_t *ac = au_slot(inst, t, c);      /* an Audio clip's own (the caller checked) */
    play_fx_t cfx;
    uint32_t rng = 0xC04D1234u;
    int have = 0, v0 = 0, k, ni, oct;
    *semis = 0;
    if (inst->conductor_track < 0 || t == inst->conductor_track) return 0;
    cc = &inst->tracks[inst->conductor_track].clips[c];   /* the caller checked it responds */
    oct = cc->cond_oct[t];
    pfx_init_defaults(&cfx);
    pfx_apply_params(&cfx, &cc->pfx_params);
    cfx.track_idx = (uint8_t)inst->conductor_track;
    cfx.route     = ROUTE_SCHWUNG;
    cfx.rng       = 0xC04DBEEFu;
    uint32_t tps  = cl->ticks_per_step ? cl->ticks_per_step : TICKS_PER_STEP;
    uint32_t ctps = cc->ticks_per_step ? cc->ticks_per_step : TICKS_PER_STEP;
    uint32_t rwin = (uint32_t)cl->length * tps, cwin = (uint32_t)cc->length * ctps;
    uint32_t span, g;
    if (!rwin) return 0;
    if (!cwin) cwin = rwin;
    g = u32_gcd(rwin, cwin);
    span = rwin / g * cwin;                                  /* both windows line up */
    if (span / rwin > AU_BAKE_PASSES) span = rwin * AU_BAKE_PASSES;

#define AU_BAKE_AT(abs) do {                                                   \
        int _d = 0, _s = 0, _v;                                                \
        if (!conductor_bake_offset(inst, cc, &cfx, (abs), &rng, &_d, &_s)) _d = _s = 0; \
        if (inst->scale_aware) {                                               \
            int _R = eff_pad_key(inst) + 60, _n = (int)SCALE_SIZES[eff_pad_scale(inst)]; \
            _v = scale_transpose(inst, _R, _d + oct * _n) - _R;                \
        } else _v = _s + oct * 12;                                             \
        if (!have) { v0 = _v; have = 1; } else if (_v != v0) return 0;         \
    } while (0)

    if (ac->mode == AU_MODE_SLICE) {
        uint32_t ws = (uint32_t)cl->loop_start * tps;
        for (k = 0; (uint32_t)k * rwin < span; k++)
            for (ni = 0; ni < cl->note_count; ni++) {
                const note_t *n = &cl->notes[ni];
                if (!n->active || n->tick < ws || n->tick >= ws + rwin) continue;
                AU_BAKE_AT((uint32_t)k * rwin + (n->tick - ws));
            }
    } else if (cc->cond_when[t] != 1) {
        for (k = 0; (uint32_t)k * rwin < span; k++) AU_BAKE_AT((uint32_t)k * rwin);
    } else {
        /* Now: the shift moves only where a Conductor note starts or ends */
        uint32_t cs = (uint32_t)cc->loop_start * ctps;
        for (k = 0; (uint32_t)k * cwin < span; k++) {
            AU_BAKE_AT((uint32_t)k * cwin);
            for (ni = 0; ni < cc->note_count; ni++) {
                const note_t *n = &cc->notes[ni];
                if (!n->active || n->tick < cs || n->tick >= cs + cwin) continue;
                AU_BAKE_AT((uint32_t)k * cwin + (n->tick - cs));
                if (n->tick - cs + n->gate < cwin) AU_BAKE_AT((uint32_t)k * cwin + (n->tick - cs + n->gate));
            }
        }
    }
#undef AU_BAKE_AT
    if (!have) v0 = 0;                                        /* no chop plays: nothing to move */
    if ((int)ac->pitch + v0 < -24 || (int)ac->pitch + v0 > 24) return 0;
    *semis = v0;
    return 1;
}

static uint32_t u32_gcd(uint32_t a, uint32_t b) {
    while (b) { uint32_t t = a % b; a = b; b = t; }
    return a;
}

/* Non-destructive single-cycle drum-lane render for Ableton export. MIRROR of
 * the bake_drum_lane compute — KEEP IN SYNC. Emits notes at dl->midi_note (no
 * pitch/HARMZ), one cycle, into `out`; returns count. *out_lane_ticks = the
 * lane's loop span (length*tps) for LCM tiling. No clip mutation / undo / state. */
/* `loops` = number of lane cycles to render (>= 1). Output ticks span
 * [0, loops*clip_ticks). v=34 trig conditions (Iter/Random/Ratchet) apply
 * per-cycle inside the loop. `*out_lane_ticks` = loops * clip_ticks. */
static int render_drum_lane_nd(seq8_instance_t *inst, int t, int c, int lane,
                               int loops,
                               bake_note_t *out, int out_cap, uint32_t *out_lane_ticks) {
    seq8_track_t *tr = &inst->tracks[t];
    int ni, si, ri;
    if (out_lane_ticks) *out_lane_ticks = 0;
    const drum_lane_t *dl = dl_r(tr->drum_clips[c], lane);
    const clip_t *cl = &dl->clip;
    if (cl->note_count == 0) return 0;
    if (loops < 1) loops = 1;

    play_fx_t fx;
    pfx_init_defaults(&fx);
    { const drum_pfx_params_t *_dp = &dl->pfx_params;
      fx.gate_time       = _dp->gate_time;
      fx.velocity_offset = _dp->velocity_offset;
      fx.quantize        = _dp->quantize;
      fx.delay_time_idx  = _dp->delay_time_idx;
      fx.delay_level     = _dp->delay_level;
      fx.repeat_times    = _dp->repeat_times;
      fx.fb_velocity     = _dp->fb_velocity;
      fx.fb_gate_time    = _dp->fb_gate_time;
      fx.fb_clock        = _dp->fb_clock;
      fx.delay_retrig    = _dp->delay_retrig; }
    fx.track_idx = (uint8_t)t;
    fx.route     = ROUTE_SCHWUNG;
    fx.rng       = 0xDEADBEEFu;

    int scale_aware = (int)inst->scale_aware;
    uint16_t tps    = cl->ticks_per_step ? cl->ticks_per_step : (uint16_t)TICKS_PER_STEP;
    uint16_t length = cl->length;
    uint32_t clip_ticks     = (uint32_t)length * tps;
    uint32_t win_start_tick = (uint32_t)cl->loop_start * tps;

    /* Direction- and style-aware cycle for export — see bake_clip. */
    uint8_t pdir = cl->playback_dir;
    uint8_t paud = cl->playback_audio_reverse;
    uint16_t cycle_steps = playback_cycle_steps(pdir, paud, length);
    uint32_t cycle_ticks = (uint32_t)cycle_steps * tps;

    if (out_lane_ticks) *out_lane_ticks = cycle_ticks * (uint32_t)loops;
    if (clip_ticks == 0 || cycle_ticks == 0) return 0;

    int wrapped = (fx.delay_level > 0);
    static bake_note_t dnd_a[BAKE_BUF];
    static bake_note_t dnd_b[BAKE_BUF];
    int n = 0;
    int loop;
    for (loop = 0; loop < loops; loop++) {
        uint32_t loop_offset = (uint32_t)loop * cycle_ticks;
        fx.note_random_walk = 0;   /* fresh walk; fx.rng persists for distinct passes */
        int a_count = 0;
        for (ni = 0; ni < cl->note_count && a_count < BAKE_BUF; ni++) {
            const note_t *nn = &cl->notes[ni];
            if (nn->suppress_until_wrap) continue;
            if (nn->tick < win_start_tick || nn->tick >= win_start_tick + clip_ticks)
                continue;
            /* v=34 trig conditions: iter gates by cycle index, random rolls per-note */
            uint16_t _sidx = note_step(nn->tick, SEQ_STEPS, tps);
            if (!step_trig_pass(cl, _sidx, (uint32_t)loop, &fx.rng)) continue;
            uint32_t rel_tick = nn->tick - win_start_tick;
            uint32_t gate = compute_effective_gate_ticks(
                tps, nn->gate, dl->pfx_params.note_length_mode, fx.gate_time);
            int vel = (int)nn->vel + fx.velocity_offset;
            if (vel < 1) vel = 1; if (vel > 127) vel = 127;

            uint32_t emit_ticks[2];
            int emit_count = compute_bake_emit_positions(pdir, paud, length, tps,
                                                          rel_tick, gate, emit_ticks);

            /* v=34 Ratchet: r sub-hits tiling one step, gate=sub-interval. */
            uint8_t  _ratch = cl->step_ratchet[_sidx];
            if (_ratch < 2) _ratch = 1;
            uint16_t _sub_interval = (_ratch > 1) ? (uint16_t)(tps / _ratch) : 0;
            uint16_t _final_gate   = (_ratch > 1) ? (_sub_interval ? _sub_interval : 1)
                                                  : (uint16_t)gate;
            _final_gate = bake_drum_hit_len(_final_gate, fx.gate_time);   /* ruling A8 */
            int ei, _k;
            for (ei = 0; ei < emit_count && a_count < BAKE_BUF; ei++) {
                uint32_t eff_tick = bake_apply_quantize(emit_ticks[ei], tps, cycle_steps, fx.quantize);
                for (_k = 0; _k < _ratch && a_count < BAKE_BUF; _k++) {
                    uint32_t _sub_tick = eff_tick + (uint32_t)_k * _sub_interval;
                    if (_sub_tick >= cycle_ticks) break;
                    dnd_a[a_count++] = (bake_note_t){ _sub_tick, _final_gate,
                                                      dl->midi_note, (uint8_t)vel, dl->midi_note };
                }
            }
        }

        bake_note_t *in_buf = dnd_a, *out_buf = dnd_b;
        int in_count = a_count;
        for (si = 0; si < 2; si++) {
            int out_count;
            if (BAKE_STAGES[si] == BAKE_STAGE_MIDI_DLY)
                out_count = bake_stage_midi_dly(inst, scale_aware, 0, &fx, cycle_ticks,
                                                wrapped ? UINT32_MAX : cycle_ticks,
                                                in_buf, in_count, out_buf, BAKE_BUF);
            else
                out_count = bake_stage_arp_out(inst, &fx, cycle_ticks,
                                               in_buf, in_count, out_buf, BAKE_BUF, 0);
            bake_note_t *tmp = in_buf; in_buf = out_buf; out_buf = tmp;
            in_count = out_count;
        }

        for (ri = 0; ri < in_count && n < out_cap; ri++) {
            uint32_t tick = in_buf[ri].tick;
            if (wrapped) tick %= cycle_ticks;
            else if (tick >= cycle_ticks) continue;
            out[n].tick  = tick + loop_offset;
            out[n].gate  = in_buf[ri].gate;
            out[n].pitch = dl->midi_note;
            out[n].vel   = in_buf[ri].vel;
            n++;
        }
    }
    return n;
}

/* Per-clip drum bake: applies full effects chain per lane including HARMZ.
 * Output notes are routed to lanes by pitch — HARMZ can redistribute hits
 * across lanes. Notes with no matching lane are dropped.
 * Pool cap: DRUM_BAKE_POOL notes; overflowing notes are silently dropped.
 * Undo restores notes/steps; pfx_params are not saved in drum undo snapshots. */
#define DRUM_BAKE_POOL 2048
static void bake_drum_clip(seq8_instance_t *inst, int t, int c, int loops, int wrap) {
    seq8_track_t *tr = &inst->tracks[t];
    int l, ni;
    int any = 0;
    if (drum_clip_grown(tr->drum_clips[c])) return;   /* a grown lane: bake holds 256 steps */
    for (l = 0; l < DRUM_LANES; l++) {
        if (dl_r(tr->drum_clips[c], l)->clip.note_count > 0) { any = 1; break; }
    }
    if (!any) return;
    if (loops < 1) loops = 1;
    if (loops > 4) loops = 4;

    undo_begin_drum_clip(inst, t, c);

    int scale_aware = (int)inst->scale_aware;

    /* Use the LONGEST non-empty lane's *playback cycle* as the bake's unit so
     * a PP lane (cycle = 2L-2 steps) extends the output's total extent
     * accordingly. Shorter lanes (by cycle) loop more times to stay in phase
     * across the full extent — same way they play live with each lane
     * wrapping independently against its own cycle. */
    uint16_t ref_tps = (uint16_t)TICKS_PER_STEP;
    uint32_t ref_cycle_ticks = 0;
    {
        for (l = 0; l < DRUM_LANES; l++) {
            const clip_t *cl = &dl_r(tr->drum_clips[c], l)->clip;
            if (cl->note_count > 0 && cl->ticks_per_step > 0 && cl->length > 0) {
                uint16_t cs = playback_cycle_steps(cl->playback_dir,
                                                    cl->playback_audio_reverse,
                                                    cl->length);
                uint32_t ct = (uint32_t)cs * cl->ticks_per_step;
                if (ct > ref_cycle_ticks) {
                    ref_cycle_ticks = ct;
                    ref_tps = cl->ticks_per_step;
                }
            }
        }
        if (ref_cycle_ticks == 0)
            ref_cycle_ticks = (uint32_t)SEQ_STEPS_DEFAULT * ref_tps;
    }

    uint32_t new_ticks_raw = ref_cycle_ticks * (uint32_t)loops;
    uint16_t new_length  = (uint16_t)clamp_i((int)(new_ticks_raw / ref_tps), 1, 256);
    uint32_t new_ticks   = (uint32_t)new_length * ref_tps;

    static bake_note_t dc_pool[DRUM_BAKE_POOL];
    static bake_note_t dc_a[BAKE_BUF];
    static bake_note_t dc_b[BAKE_BUF];
    int pool_count = 0;

    /* Pass 1: bake each lane with N loops, collect into pool */
    for (l = 0; l < DRUM_LANES; l++) {
        const drum_lane_t *dl = dl_r(tr->drum_clips[c], l);
        const clip_t *cl = &dl->clip;
        if (cl->note_count == 0) continue;

        play_fx_t fx;
        pfx_init_defaults(&fx);
        { const drum_pfx_params_t *_dp = &dl->pfx_params;
          fx.gate_time       = _dp->gate_time;
          fx.velocity_offset = _dp->velocity_offset;
          fx.quantize        = _dp->quantize;
          fx.delay_time_idx  = _dp->delay_time_idx;
          fx.delay_level     = _dp->delay_level;
          fx.repeat_times    = _dp->repeat_times;
          fx.fb_velocity     = _dp->fb_velocity;
          fx.fb_gate_time    = _dp->fb_gate_time;
          fx.fb_clock        = _dp->fb_clock;
          fx.delay_retrig    = _dp->delay_retrig; }
        fx.track_idx = (uint8_t)t;
        fx.route     = ROUTE_SCHWUNG;
        fx.rng       = 0xDEADBEEFu;

        uint16_t tps    = cl->ticks_per_step ? cl->ticks_per_step : ref_tps;
        uint16_t length = cl->length ? cl->length : (uint16_t)SEQ_STEPS_DEFAULT;
        uint32_t clip_ticks = (uint32_t)length * tps;
        uint32_t win_start_tick = (uint32_t)cl->loop_start * tps;

        /* Direction- and style-aware per-lane bake. */
        uint8_t pdir = cl->playback_dir;
        uint8_t paud = cl->playback_audio_reverse;
        uint16_t cycle_steps = playback_cycle_steps(pdir, paud, length);
        uint32_t cycle_ticks = (uint32_t)cycle_steps * tps;
        int loop, si, ri;
        /* Cover the full output extent — ceil so partial trailing cycle still
         * emits content (truncated at new_ticks by the accumulate loop). */
        int lane_loops = (cycle_ticks > 0)
                         ? (int)((new_ticks + cycle_ticks - 1u) / cycle_ticks)
                         : loops;
        if (lane_loops < 1) lane_loops = 1;

        for (loop = 0; loop < lane_loops; loop++) {
            uint32_t loop_offset = (uint32_t)loop * cycle_ticks;
            fx.note_random_walk = 0;
            int a_count = 0;

            /* Window-only bake: each lane filters by its own loop_start.
             * Per source note: emit 1 or 2 directional positions in cycle. */
            for (ni = 0; ni < cl->note_count && a_count < BAKE_BUF; ni++) {
                const note_t *nn = &cl->notes[ni];
                if (nn->suppress_until_wrap) continue;
                if (nn->tick < win_start_tick || nn->tick >= win_start_tick + clip_ticks)
                    continue;
                /* v=34 trig conditions: iter gates by bake cycle index, random rolls per-note */
                uint16_t _sidx = note_step(nn->tick, SEQ_STEPS, tps);
                if (!step_trig_pass(cl, _sidx, (uint32_t)loop, &fx.rng)) continue;
                uint32_t rel_tick = nn->tick - win_start_tick;
                uint32_t gate = compute_effective_gate_ticks(
                    tps, nn->gate, dl->pfx_params.note_length_mode, fx.gate_time);
                int vel = (int)nn->vel + fx.velocity_offset;
                if (vel < 1) vel = 1; if (vel > 127) vel = 127;
                uint8_t gen[MAX_GEN_NOTES];
                /* Live drum playback ignores stored note pitch and always
                 * emits the lane's CURRENT midi_note (render_block) — use it
                 * here too, so notes survive a lane re-tune instead of being
                 * dropped by the stale-pitch route-back below. */
                int gc = pfx_build_gen_notes(inst, scale_aware, &fx, (int)dl->midi_note, 0 /* not baked */, gen);

                uint32_t emit_ticks[2];
                int emit_count = compute_bake_emit_positions(pdir, paud, length, tps,
                                                              rel_tick, gate, emit_ticks);

                /* v=34 Ratchet bake: r sub-hits tiling one step, gate=sub-interval. */
                uint8_t  _ratch = cl->step_ratchet[_sidx];
                if (_ratch < 2) _ratch = 1;
                uint16_t _sub_interval = (_ratch > 1) ? (uint16_t)(tps / _ratch) : 0;
                uint16_t _final_gate   = (_ratch > 1) ? (_sub_interval ? _sub_interval : 1)
                                                      : (uint16_t)gate;
                _final_gate = bake_drum_hit_len(_final_gate, fx.gate_time);   /* ruling A8 */
                int ei, _k, gi;
                for (ei = 0; ei < emit_count && a_count < BAKE_BUF; ei++) {
                    uint32_t eff_tick = bake_apply_quantize(emit_ticks[ei], tps, cycle_steps, fx.quantize);
                    for (_k = 0; _k < _ratch && a_count < BAKE_BUF; _k++) {
                        uint32_t _sub_tick = eff_tick + (uint32_t)_k * _sub_interval;
                        if (_sub_tick >= cycle_ticks) break;
                        for (gi = 0; gi < gc && a_count < BAKE_BUF; gi++)
                            dc_a[a_count++] = (bake_note_t){ _sub_tick, _final_gate,
                                                             gen[gi], (uint8_t)vel, gen[0] };
                    }
                }
            }

            bake_note_t *in_buf = dc_a, *out_buf = dc_b;
            int in_count = a_count;
            for (si = 0; si < 2; si++) {
                int out_count;
                if (BAKE_STAGES[si] == BAKE_STAGE_MIDI_DLY)
                    out_count = bake_stage_midi_dly(inst, scale_aware, 0, &fx, cycle_ticks,
                                                    (wrap && loop == lane_loops - 1) ? UINT32_MAX
                                                        : (uint32_t)(lane_loops - loop) * cycle_ticks,
                                                    in_buf, in_count, out_buf, BAKE_BUF);
                else
                    out_count = bake_stage_arp_out(inst, &fx, cycle_ticks,
                                                   in_buf, in_count, out_buf, BAKE_BUF, 0);
                bake_note_t *tmp = in_buf; in_buf = out_buf; out_buf = tmp;
                in_count = out_count;
            }

            for (ri = 0; ri < in_count && pool_count < DRUM_BAKE_POOL; ri++) {
                bake_note_t *bn = &in_buf[ri];
                uint32_t tick = bn->tick + loop_offset;
                if (tick >= new_ticks) {
                    if (!wrap) continue;
                    tick %= new_ticks;
                }
                bake_note_t pooled = *bn;
                pooled.tick = tick;
                dc_pool[pool_count++] = pooled;
            }
            if (pool_count >= DRUM_BAKE_POOL) {
                seq8_ilog(inst, "bake_drum_clip: pool full, notes dropped");
                break;
            }
        }
    }

    { char _bl[64]; snprintf(_bl, sizeof(_bl), "bake_drum_clip pool=%d", pool_count); seq8_ilog(inst, _bl); }

    /* Pass 2: clear all lanes, reset pfx_params (each lane's Gate % kept:
     * bake_drum_gate_for), set new length, route pool notes */
    int keep_g[DRUM_LANES];
    for (l = 0; l < DRUM_LANES; l++) keep_g[l] = dl_r(tr->drum_clips[c], l)->pfx_params.gate_time;
    drum_clip_reset_to_grid(inst, tr->drum_clips[c], ref_tps, new_length);
    for (l = 0; l < DRUM_LANES; l++) {
        if (keep_g[l] == dl_r(tr->drum_clips[c], l)->pfx_params.gate_time) continue;
        drum_lane_t *kl = dl_w(inst, tr->drum_clips[c], l);
        if (kl) kl->pfx_params.gate_time = keep_g[l];
        else keep_g[l] = dl_r(tr->drum_clips[c], l)->pfx_params.gate_time;   /* not kept: write for what it has */
    }
    if (c == (int)tr->active_clip)
        pfx_sync_from_clip(tr);

    int pi;
    for (pi = 0; pi < pool_count; pi++) {
        bake_note_t *bn = &dc_pool[pi];
        if (bn->tick < new_ticks) {
            for (l = 0; l < DRUM_LANES; l++) {
                if (dl_r(tr->drum_clips[c], l)->midi_note == bn->pitch) {
                    drum_lane_t *dl = dl_w(inst, tr->drum_clips[c], l);
                    if (dl) clip_insert_note(&dl->clip, bn->tick, bake_drum_gate_for(bn->gate, keep_g[l]), bn->pitch, bn->vel);
                    break;
                }
            }
        }
    }

    for (l = 0; l < DRUM_LANES; l++) {
        drum_lane_t *bl = dl_rt(tr->drum_clips[c], l);
        if (bl && bl->clip.note_count > 0)
            clip_build_steps_from_notes(&bl->clip);
    }
    inst->state_dirty = 1;
}
