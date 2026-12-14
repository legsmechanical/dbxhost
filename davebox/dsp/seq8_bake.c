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
    uint8_t xvg, p0, p1;                 /* p0: BAKE_ECHO, an echo on its way to SEQ ARP; else a region copy's bake (seq8_bake_region.c): a written-in note's level and marks (note_t.pad) */
} bake_note_t;
#define BAKE_ECHO 1
#define BAKE_SUB  3        /* a ratchet's hit after its first: out ahead of its tick's automation */
#define BAKE_OFF  2        /* only a note-off, at its end: of a note SEQ ARP let go of before it (seq8_bake_region.c) */

#define BAKE_BUF  MAX_NOTES_PER_CLIP

/* A bake computed off the SPI thread (the feeder: a grown clip's, bk_*):
 * every stage takes its room on the heap, never the static room the SPI
 * thread's own bakes use, and a refusal of that room fails the bake
 * (g_bake_fail) rather than fall back to it. */
static __thread int g_bake_off, g_bake_fail;
/* SEQ ARP's clock (Sync) at the bake's tick 0, under a rate's cycle: 0, the
 * clip's top, but a region's copy, whose region starts where it does */
static __thread uint32_t g_bake_arp_at;
/* A clip as it plays, tick by tick (a region's copy, seq8_bake_region.c; a
 * Session clip whose effects are automated, seq8_bake_auto.c): where its
 * loop wraps, where its Direction automation cuts what sounds, and what its
 * automation holds each play effect at. NULL: no such bake; each stage then
 * takes the effects as they stand. */
#define BAKE_SETS     26                                   /* (pa_seq_defs 1..25: the play effects) */
#define BAKE_SIM_WRAP 1
#define BAKE_SIM_CUT  2
typedef struct {
    uint32_t n;                                            /* ticks */
    uint8_t *fl;                                           /* BAKE_SIM_* a tick */
    int16_t *v[BAKE_SETS];                                 /* an automated setting, a tick (NULL: it is not) */
    int16_t  end[BAKE_SETS];                               /* ...and from there on: the last it played (nothing gives it back) */
    uint8_t  sets, cuts;                                   /* any of either */
    uint8_t  loop;                                         /* its ticks come round again (a Session clip's tails wrapped): tick n is tick 0 */
    uint8_t  dir0;                                         /* the Direction it starts in */
} bake_sim_t;
static __thread const bake_sim_t *g_bake_sim;
static inline uint32_t bake_sim_tick(const bake_sim_t *m, uint32_t tick) { return m->loop && m->n ? tick % m->n : tick; }
static void bake_fx_put(play_fx_t *fx, int k, int v) {
    switch (k) {
    case 1:  fx->octave_shift = v; return;
    case 2:  fx->note_offset = v; return;
    case 3:  fx->velocity_offset = v; return;
    case 4:  fx->quantize = v; return;
    case 5:  fx->gate_time = v; return;
    case 6:  fx->note_random = v; return;
    case 7:  fx->octaver = v; return;
    case 8:  fx->harmonize_1 = v; return;
    case 9:  fx->harmonize_2 = v; return;
    case 10: fx->harmonize_3 = v; return;
    case 11: fx->delay_time_idx = v; return;
    case 12: fx->delay_level = v; return;
    case 13: fx->repeat_times = v; return;
    case 14: fx->fb_velocity = v; return;
    case 15: fx->fb_note = v; return;
    case 16: fx->fb_gate_time = v; return;
    case 17: fx->delay_retrig = v; return;
    case 18: fx->fb_note_random = v; return;
    case 19: fx->fb_clock = v; return;
    case 20: fx->arp.style = (uint8_t)v; return;
    case 21: fx->arp.rate_idx = (uint8_t)v; return;
    case 22: fx->arp.octaves = (int8_t)v; return;
    case 23: fx->arp.gate_pct = (uint16_t)v; return;
    case 24: fx->arp.retrigger = (uint8_t)v; return;
    case 25: fx->seq_arp_sync = (uint8_t)v; return;
    }
}
/* the effects as they stand at `tick` */
static inline void bake_fx_at(play_fx_t *fx, uint32_t tick) {
    const bake_sim_t *m = g_bake_sim;
    if (!m || !m->sets) return;
    tick = bake_sim_tick(m, tick);
    for (int k = 1; k < BAKE_SETS; k++) if (m->v[k]) bake_fx_put(fx, k, tick < m->n ? m->v[k][tick] : m->end[k]);
}
static inline int bake_set_at(int k, uint32_t tick, int own) {
    const bake_sim_t *m = g_bake_sim;
    if (!m || !m->v[k]) return own;
    tick = bake_sim_tick(m, tick);
    return tick < m->n ? m->v[k][tick] : m->end[k];
}
/* ...when note n is struck */
static inline uint32_t bake_fx_tick(const bake_note_t *n) { return n->tick - (n->p0 == BAKE_SUB && n->tick ? 1u : 0u); }
/* the first tick after `tick` where Direction cuts what sounds */
static uint32_t bake_cut_after(uint32_t tick) {
    const bake_sim_t *m = g_bake_sim;
    if (!m || !m->cuts) return UINT32_MAX;
    const uint32_t end = m->loop ? tick + 1 + m->n : m->n;
    for (uint32_t x = tick + 1; x < end; x++) if (m->fl[bake_sim_tick(m, x)] & BAKE_SIM_CUT) return x;
    return UINT32_MAX;
}
/* the feeder's copy of the Conductor's clip, read by a scene job's
 * Apply-Conductor bake in place of the live one (NULL: the live one) */
static __thread clip_t *g_bake_cond_src;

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
            if (out[i].p0 != BAKE_OFF)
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
    int cnt[128] = { 0 }, from[128], at[128];
    int64_t start[128];
    const int64_t lo = (wrapped && cyc) ? 0 : INT64_MIN, hi = (wrapped && cyc) ? (int64_t)cyc : INT64_MAX;
    /* written as they are STRUCK (its place taken at the note-on, its gate
     * filled at the off; 0 = it never sounded, dropped below): a chord's notes
     * stay in the order they play in, which a mono instrument hears */
    for (i = 0; i < en; i++) {
        const int p = ev[i].pitch & 0x7F;
        if (ev[i].on) {
            if (cnt[p]++ == 0) {
                start[p] = ev[i].tick; from[p] = ev[i].src; at[p] = -1;
                if (start[p] >= lo && start[p] < hi && rn < res_cap) {
                    res[rn] = out[from[p]];
                    res[rn].tick = (uint32_t)start[p];
                    res[rn].gate = 0;
                    at[p] = rn++;
                }
            }
        } else if (cnt[p] > 0 && --cnt[p] == 0) {
            const int64_t len = ev[i].tick - start[p];
            if (at[p] >= 0) {
                res[at[p]].gate = (uint16_t)(len > 65535 ? 65535 : len);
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
        if (!cnt[i] || (at[i] < 0 && rn >= res_cap)) continue;
        int64_t st = start[i];
        if (wrapped && cyc) { st %= (int64_t)cyc; if (st < 0) st += cyc; }
        bake_note_t nt = out[from[i]];
        nt.tick = (uint32_t)st;
        nt.gate = (uint16_t)((wrapped && cyc) ? (cyc > 65535 ? 65535 : cyc) : 65535);
        res[at[i] >= 0 ? at[i] : rn++] = nt;
    }
    for (i = k = 0; i < rn; i++) if (res[i].gate) res[k++] = res[i];
    rn = k;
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
    /* melodic, SEQ ARP off: same-pitch notes merge as playback's output
     * count merges them (bake_same_pitch) — echoes or none: a HARMONY or
     * NOTE FX copy landing on a pitch still sounding is one held note live,
     * and was two overlapping notes baked with DELAY off */
    const int pitched = !(fx->track_idx < NUM_TRACKS && pad_mode_sampled(inst->tracks[fx->track_idx].pad_mode));
    const int drum_lane = !note_gate && fx->track_idx < NUM_TRACKS
                       && inst->tracks[fx->track_idx].pad_mode == PAD_MODE_DRUM;
    for (ni = 0; ni < in_count && oc < out_max; ni++) {
        bake_fx_at(fx, bake_fx_tick(&in[ni]));                      /* (every DELAY setting is the strike's) */
        const int dclk_master = CLOCK_VALUES[fx->delay_time_idx] / 5; /* 480→96 PPQN */
        if (!(fx->repeat_times > 0 && fx->delay_level > 0 && dclk_master > 0)) continue;
        const int merge = note_gate && pitched && fx->arp.style == 0;
        int rep_vel     = (int)in[ni].vel * fx->delay_level / 127;
        int cumul_pitch = 0, cumul_deg = 0, fb_walk = 0;
        double cur_delay = (double)dclk_master, cumul = 0.0;
        int rep;
        /* delay_retrig (default ON): a new note-on drops in-flight echoes live,
         * so truncate this note's echo train at the next note onset. The next
         * onset wraps to the first note + clip_ticks, matching the steady-state
         * loop. (delay_retrig=0 = legacy overlapping tails, no truncation.) */
        uint32_t echo_limit = max_echo_tick;
        {
            const uint32_t ct = bake_cut_after(in[ni].tick);
            if (ct < echo_limit) echo_limit = ct;
        }
        if (fx->delay_retrig || (g_bake_sim && g_bake_sim->v[17])) {   /* (automated: the new note's Retrig is what drops them) */
            uint32_t src = in[ni].tick, nextOn = UINT32_MAX, firstOn = UINT32_MAX;
            int j;
            for (j = 0; j < in_count; j++) {
                uint32_t tj = in[j].tick;
                if (!bake_set_at(17, bake_fx_tick(&in[j]), fx->delay_retrig)) continue;
                if (tj < firstOn) firstOn = tj;
                if (tj > src && tj < nextOn) nextOn = tj;
                /* a drum lane is one voice: a later hit on the same tick
                 * drops this one's echoes before any sounds (the lane's
                 * retrigger, drum_pfx_note_on) */
                if (tj == src && j > ni && drum_lane) nextOn = src;
            }
            if (nextOn == UINT32_MAX && firstOn != UINT32_MAX && clip_ticks) nextOn = firstOn + clip_ticks;   /* (0: it plays once) */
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
            if (note_gate && (fx->delay_retrig || (g_bake_sim && g_bake_sim->v[17]))) {
                if (!waits) src_end = 0;
                uint32_t cut = UINT32_MAX;
                int j;
                for (j = 0; j < in_count; j++) {
                    uint32_t tj = in[j].tick;
                    if (!bake_set_at(17, bake_fx_tick(&in[j]), fx->delay_retrig)) continue;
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
            out[oc - 1].p0 = BAKE_ECHO;
            cur_delay *= (1.0 + fx->fb_clock / 100.0);
            if (cur_delay < 1.0) cur_delay = 1.0;
        }
    }
    /* folded on itself only where this one cycle is the loop (note_gate 2):
     * a multi-loop bake wraps its last loop's tail into its first itself */
    if (g_bake_sim && g_bake_sim->cuts)
        for (ni = 0; ni < oc; ni++) {
            const uint32_t ct = bake_cut_after(out[ni].tick);
            if (ct != UINT32_MAX && ct - out[ni].tick < out[ni].gate) out[ni].gate = (uint16_t)(ct - out[ni].tick);
        }
    if (note_gate && pitched && g_bake_sim && g_bake_sim->v[20]) {
        /* SEQ ARP comes and goes: what goes past it merges so, the rest is
         * the arpeggiator's */
        bake_note_t *q = (bake_note_t *)malloc((size_t)(oc + 1) * sizeof *q);
        uint8_t *qp = (uint8_t *)malloc((size_t)oc + 1);
        int d = 0, src = 0, g, e;
        if (!q || !qp) { free(q); free(qp); free(paired_h); g_bake_fail = 1; return 0; }
#define BAKE_ARPD(n) bake_set_at(20, bake_fx_tick(n), fx->arp.style)
        for (ni = 0; ni < oc; ni++) if (!BAKE_ARPD(&out[ni])) { src += ni < in_count; qp[d] = paired[ni]; q[d++] = out[ni]; }
        g = d;                                         /* (one the arpeggiator took, its off coming after it went off: out it goes, and counts) */
        for (ni = 0; ni < oc; ni++)
            if (BAKE_ARPD(&out[ni]) && !bake_set_at(20, out[ni].tick + out[ni].gate, fx->arp.style)) { qp[g] = 0; q[g] = out[ni]; q[g++].p0 = BAKE_OFF; }
        const int m = bake_same_pitch(q, g, out_max, src, qp, clip_ticks, note_gate == 2 && max_echo_tick == UINT32_MAX);
        for (ni = e = 0; ni < oc; ni++) if (BAKE_ARPD(&out[ni])) out[e++] = out[ni];
        if (m + e > out_max) { g_bake_fail = 1; e = out_max - m; }
        memcpy(out + e, q, (size_t)m * sizeof *q);
        oc = m + e;
#undef BAKE_ARPD
        free(q); free(qp);
    } else if (note_gate && pitched && fx->arp.style == 0)
        oc = bake_same_pitch(out, oc, out_max, in_count, paired, clip_ticks,
                             note_gate == 2 && max_echo_tick == UINT32_MAX);
    free(paired_h);
    return oc;
}

/* One tick of the baked arp, after this tick's notes are in: the step it
 * plays here, if any (bake_stage_arp_out). */
static void bake_arp_fire(seq8_instance_t *inst, play_fx_t *fx, arp_engine_t *a, uint16_t rate,
                          uint32_t tick, uint32_t master_tick, int late, bake_note_t *out, int *oc, int out_max) {
    uint32_t pos = 0;
    if (a->held_count == 0) return;

    if (a->pending_first_note) {
        /* A phrase begins (nothing was held), as arp_tick starts one: Sync
         * waits for the clock's rate boundary (the clock restarts with the
         * transport: the clip's top), free starts on the note (ruled
         * 2026-11-21); either way the Arp Steps column re-anchors there. */
        /* (a note a tick or two past the boundary takes it, a moment late, and
         * the steps after stay on the grid: ARP_SYNC_GRACE, as arp_tick; an
         * echo — late — reaches the arp a tick after its own) */
        pos = fx->seq_arp_sync ? (master_tick + g_bake_arp_at) % rate : 0;
        if (pos + (late ? 1u : 0u) > ARP_SYNC_GRACE) return;
        a->master_anchor = master_tick - pos;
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
        a->ticks_until_next = (int32_t)(rate - pos);
        return;
    }
    /* As arp_fire_step: the note before the last ends here (it can outlast
     * one step, not two), and at a Gate up to 100 % the last one does as
     * well — still sounding where Sync off starts a phrase sooner than its
     * step, or Rate went up. */
    for (int pi = *oc - 1; pi >= 0 && pi >= *oc - 3; pi--)
        if ((pi < *oc - 1 || a->gate_pct <= 100) && out[pi].tick < tick && out[pi].tick + out[pi].gate > tick)
            out[pi].gate = (uint16_t)(tick - out[pi].tick);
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
    a->ticks_until_next = (int32_t)(rate - pos);
}

/* Note-ons and note-offs of the arp's simulation in tick order, the notes'
 * own order on a tick. (Heapsort: the SPI thread bakes a short clip itself,
 * and may not allocate.) */
typedef struct { uint32_t t; int32_t i; } bake_tk_t;
static inline int bake_tk_lt(const bake_tk_t *a, const bake_tk_t *b) { return a->t != b->t ? a->t < b->t : a->i < b->i; }
static void bake_tk_sort(bake_tk_t *v, int n) {
    for (int lo = n / 2, hi = n; hi > 1; ) {
        bake_tk_t x;
        if (lo > 0) x = v[--lo];
        else { x = v[--hi]; v[hi] = v[0]; }
        int k = lo;
        for (int c; (c = 2 * k + 1) < hi; k = c) {
            if (c + 1 < hi && bake_tk_lt(&v[c], &v[c + 1])) c++;
            if (!bake_tk_lt(&x, &v[c])) break;
            v[k] = v[c];
        }
        v[k] = x;
    }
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
    const int autom = g_bake_sim && g_bake_sim->sets;      /* (its settings are read a tick at a time) */
    if (fx->arp.style == 0 && !autom) {
        n = in_count < out_max ? in_count : out_max;
        for (i = 0; i < n; i++) out[i] = in[i];
        return n;
    }
    /* automated (the feeder's): as many passes as bring the last echo round,
     * each note where its own pass struck it, so the first starts empty as the
     * transport's does (Retrigger off's place in the pattern counts from it);
     * and one after, as the settings the loop starts again with can end what
     * its last steps left sounding */
    int keep = 1, passes = 2;
    if (g_bake_sim && steady && clip_ticks) {
        uint32_t far = 0;
        for (i = 0; i < in_count; i++) if (in[i].tick + in[i].gate > far) far = in[i].tick + in[i].gate;
        keep = clamp_i((int)(far / clip_ticks), 1, BAKE_SP_PASSES - 2);
        passes = keep + 2;
    }
    static bake_note_t two_s[2 * BAKE_BUF], got_s[2 * BAKE_BUF];
    bake_note_t *two = two_s, *got = got_s;
    void *two_h = NULL, *got_h = NULL;
    int tcap = 2 * BAKE_BUF;
    if (g_bake_off || (steady && clip_ticks && (in_count > BAKE_BUF || out_max > BAKE_BUF))) {   /* a grown clip's */
        size_t n2 = 2u * (size_t)(in_count > out_max ? in_count : out_max);
        if (n2 < 2u * BAKE_BUF) n2 = 2u * BAKE_BUF;
        n2 = n2 / 2 * (size_t)passes;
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
    uint32_t keep_from = 0, keep_end = 0;
    if (steady && clip_ticks) {
        int k = 0;
        for (int pass = 0; pass < passes; pass++)
            for (i = 0; i < in_count && k < tcap; i++) {
                two[k] = in[i];
                two[k++].tick = (g_bake_sim ? in[i].tick : in[i].tick % clip_ticks) + (uint32_t)pass * clip_ticks;
            }
        src = two; in_count = k;
        dst = got; dst_max = tcap;
        keep_end = (uint32_t)(keep + 1) * clip_ticks;
        keep_from = (uint32_t)keep * clip_ticks;
        clip_ticks *= (uint32_t)passes;
    }
    const uint32_t wrap = src == two ? keep_end - keep_from : 0;
    in = src;
    /* Tick-by-tick ARP simulation. */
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
    arp_retrigger(&a, 0);                          /* (its pattern from its first note) */

    uint16_t rate = ARP_RATE_TICKS[a.rate_idx];
    if (rate == 0) rate = 24;

    static bake_tk_t ons_s[2 * BAKE_BUF], offs_s[2 * BAKE_BUF];
    bake_tk_t *ons = ons_s, *offs = offs_s;
    void *tk_h = NULL;
    if (g_bake_off || in_count > 2 * BAKE_BUF) {
        tk_h = malloc(2u * (size_t)(in_count > 0 ? in_count : 1) * sizeof *ons);
        if (tk_h) { ons = (bake_tk_t *)tk_h; offs = ons + in_count; }
        else { if (g_bake_off) g_bake_fail = 1; free(two_h); free(got_h); return 0; }
    }
    for (i = 0; i < in_count; i++) ons[i] = offs[i] = (bake_tk_t){ in[i].tick, i };
    bake_tk_sort(ons, in_count);
    /* a key struck again ends its note there (never an echo's: it is another
     * source of its pitch) */
    {
        uint32_t nx[128], at[128], tk;
        memset(nx, 0xFF, sizeof nx); memset(at, 0xFF, sizeof at);      /* (the key's next strike, and the one after it) */
        for (i = in_count - 1; i >= 0; i--) {
            const bake_note_t *x = &in[ons[i].i];
            const uint8_t key = x->prim & 0x7F;
            tk = x->tick + x->gate;
            if (x->p0 == 0 || x->p0 == BAKE_SUB) {
                if (nx[key] != x->tick) { at[key] = nx[key]; nx[key] = x->tick; }
                if (at[key] < tk) tk = at[key];
            }
            offs[ons[i].i].t = tk;
        }
    }
    bake_tk_sort(offs, in_count);

    int oc = 0, on_i = 0, off_i = 0, late = 0;
    uint32_t master_tick = 0, tick;
    for (tick = 0; tick < clip_ticks; tick++, master_tick++) {
        if (g_bake_sim) {
            const int was = a.style;
            if (autom) {
                bake_fx_at(fx, tick);
                a.style = fx->arp.style; a.rate_idx = fx->arp.rate_idx; a.octaves = fx->arp.octaves;
                a.gate_pct = fx->arp.gate_pct; a.retrigger = fx->arp.retrigger ? 1 : 0;
                rate = ARP_RATE_TICKS[a.rate_idx];
                if (rate == 0) rate = 24;
            }
            const uint32_t sx = bake_sim_tick(g_bake_sim, tick);
            const int cut = sx < g_bake_sim->n && (g_bake_sim->fl[sx] & BAKE_SIM_CUT);
            if (cut || (was && !a.style)) {                /* (turned off, or Direction turns: what it plays ends, what it holds goes) */
                for (i = oc - 1; i >= 0 && i >= oc - 2; i--)
                    if (dst[i].tick < tick && dst[i].tick + dst[i].gate > tick) dst[i].gate = (uint16_t)(tick - dst[i].tick);
                arp_clear_runtime(&a);
            }
        }
        /* A note ending on this tick lets go AFTER the arp's step here, as
         * playback's does (its note-off is queued for the gate's end and goes
         * out after the tick's arp step) — unless a note starts on this tick:
         * its note-on sends what is due first, so then the off goes before
         * the on. Releasing first lost the step a note ends on. */
        const int has_on = on_i < in_count && ons[on_i].t == tick;
        if (has_on)
            for (; off_i < in_count && offs[off_i].t <= tick; off_i++) arp_release_note(&a, in[offs[off_i].i].pitch);
        /* Note-ons */
        for (; on_i < in_count && ons[on_i].t <= tick; on_i++) {
            const bake_note_t *x = &in[ons[on_i].i];
            if (x->p0 == BAKE_OFF || !a.style) continue;
            const int held = a.held_count;
            arp_add_note(&a, x->pitch, x->vel);
            if (!held) late = x->p0 == BAKE_ECHO;
            /* (a pitch held already is another source of it, not a new
             * note, and with Retrigger off the pattern goes on over a gap:
             * arp_add_note) */
            if (a.retrigger && a.held_count > held) arp_retrigger(&a, master_tick);
        }
        {
            const uint32_t sx = g_bake_sim ? bake_sim_tick(g_bake_sim, tick) : 0;
            /* (the wrap is the end of the tick before: Retrigger as it was there) */
            if (tick && (g_bake_sim ? bake_set_at(24, tick - 1, a.retrigger) : a.retrigger) && (g_bake_sim ? sx < g_bake_sim->n && (g_bake_sim->fl[sx] & BAKE_SIM_WRAP)
                                                   : wrap && tick % wrap == 0)) arp_retrigger(&a, master_tick);
        }
        if (a.style) bake_arp_fire(inst, fx, &a, rate, tick, master_tick, late, dst, &oc, dst_max);
        for (; off_i < in_count && offs[off_i].t <= tick; off_i++) arp_release_note(&a, in[offs[off_i].i].pitch);
    }
    free(tk_h);
    if (dst != out) {                              /* steady: the second pass, back to the cycle */
        int kept = 0;
        for (i = 0; i < oc && kept < out_max; i++)
            if (dst[i].tick >= keep_from && dst[i].tick < keep_end) { out[kept] = dst[i]; out[kept++].tick -= keep_from; }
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

/* The export's scratch room. The host get_param buffer is 16KB, too small for
 * big clips and long automation, so the notes (EXPORT_RENDER_DIR, "The export
 * render" below) and the automation go to files the UI reads. */
#define EXPORT_STAGING_DIR SEQ8_DBX_DIR "/davebox-exports/staging"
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
/* A responder note struck at `at` (ticks from the bake's start) takes the
 * Conductor's shift there: its copies gen[0..gc) moved, scale degrees or
 * semitones as conductor_transpose_gen moves them, with the track's Octave. */
static void bake_cond_fold(seq8_instance_t *inst, clip_t *cc, play_fx_t *cfx, uint32_t *rng, int t, uint32_t at,
                           uint8_t *gen, int gc) {
    int cdeg = 0, csemi = 0;
    if (!conductor_bake_offset(inst, cc, cfx, at, rng, &cdeg, &csemi)) return;
    const int coct = cc->cond_oct[t];
    for (int gj = 0; gj < gc; gj++) {
        if (inst->scale_aware) {
            const int sn = (int)SCALE_SIZES[eff_pad_scale(inst)];
            gen[gj] = (uint8_t)scale_transpose(inst, gen[gj], cdeg + coct * sn);
        } else {
            gen[gj] = (uint8_t)clamp_i((int)gen[gj] + csemi + coct * 12, 0, 127);
        }
    }
}

/* An Audio or Slicer track plays no DELAY echo (pfx_emit): settings left on
 * its clip by an older project, or from before it was converted, stay as
 * quiet baked. */
static int bake_no_echo(const seq8_instance_t *inst, int t) {
    return pad_mode_sampled(inst->tracks[t].pad_mode);
}

/* `sink`: when not NULL, each rendered note is written to it as
 * "<tick>:<pitch>:<vel>:<gate>;" instead of into `out` (the export's file), so
 * a grown clip's render is never held to an output buffer; `out` may then be
 * NULL. The per-cycle work buffers hold the clip's own note capacity (512 per
 * 256 steps), so a grown clip renders whole. `src`: the clip as read (the
 * feeder's copy, the export render); NULL = the live one. With g_bake_off
 * (the feeder) the work buffers are the heap's, and the Conductor's clip
 * g_bake_cond_src; no room = g_bake_fail. */
#define RMC_CAP ((int)CLIP_NOTE_CAP(CLIP_CAP_MAX))
static int render_melodic_clip(seq8_instance_t *inst, int t, int c, int loops,
                               int wrap_from, bake_note_t *out, int out_cap,
                               uint32_t *out_total_ticks, uint32_t *out_cycle_ticks,
                               int apply_conductor, FILE *sink, const clip_t *src) {
    seq8_track_t *tr = &inst->tracks[t];
    const clip_t *cl;
    int ni, si, ri;
    if (out_total_ticks) *out_total_ticks = 0;
    if (out_cycle_ticks) *out_cycle_ticks = 0;
    if (tr->pad_mode == PAD_MODE_DRUM) return 0;
    cl = src ? src : &tr->clips[c];
    if (cl->note_count == 0) return 0;
    if (loops < 1) loops = 1;
    if (loops > 8) loops = 8;

    play_fx_t fx;
    pfx_init_defaults(&fx);
    pfx_apply_params(&fx, &cl->pfx_params);
    fx.track_idx = (uint8_t)t;
    fx.route     = ROUTE_SCHWUNG;
    fx.rng       = 0xDEADBEEFu;
    if (bake_no_echo(inst, t)) fx.repeat_times = 0;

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
        cond_cl = g_bake_cond_src ? g_bake_cond_src : &inst->tracks[inst->conductor_track].clips[c];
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

    static bake_note_t rmc_as[RMC_CAP];
    static bake_note_t rmc_bs[RMC_CAP];
    const int rcap = cl->note_cap > BAKE_BUF ? (int)cl->note_cap : BAKE_BUF;   /* a cycle's notes */
    bake_note_t *rmc_a = rmc_as, *rmc_b = rmc_bs;
    int total_out = 0;
    if (g_bake_off) {                                     /* the feeder: never the SPI thread's room */
        rmc_a = (bake_note_t *)malloc((size_t)rcap * sizeof *rmc_a);
        rmc_b = (bake_note_t *)malloc((size_t)rcap * sizeof *rmc_b);
        if (!rmc_a || !rmc_b) { free(rmc_a); free(rmc_b); g_bake_fail = 1; return 0; }
    }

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
             * effective loops), as bake_clip's SCENE-bake fold. Scratch buffer
             * only — never mutates the session clip. */
            if (do_cond) bake_cond_fold(inst, cond_cl, &cond_fx, &cond_rng, t, loop_offset + rel_tick, gen, gc);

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
    if (g_bake_off) { free(rmc_a); free(rmc_b); }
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
    uint32_t lmask;               /* a drum clip's: the lanes the result hits */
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
        cond_cl = g_bake_cond_src ? g_bake_cond_src : &inst->tracks[inst->conductor_track].clips[c];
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
    if (bake_no_echo(inst, t)) fx.repeat_times = 0;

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
             * rel_tick = abs tick across the N baked loops) */
            if (do_cond) bake_cond_fold(inst, cond_cl, &cond_fx, &cond_rng, t, loop_offset + rel_tick, gen, gc);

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

/* Per-lane drum bake: applies vel/gate/timing/arp effects per lane.
 * HARMZ and pitch transforms are discarded — drum lanes play at their
 * track's lane note regardless of stored pitch.
 * Undo restores notes/steps; pfx_params are not saved in drum undo snapshots. */
/* Drum lane `dl` of track t baked into r, nothing written: its hits through
 * the stages over `loops` passes, at most `max_len` steps. Inline in static
 * room; with g_bake_off (the feeder, a snapshot of the lane) on the heap.
 * 0 = no result (the heap refused room). */
static int bake_drum_lane_compute(seq8_instance_t *inst, int t, const drum_lane_t *dl, int lane, int loops, int wrap,
                                  uint32_t max_len, bake_res_t *r) {
    const clip_t *cl = &dl->clip;
    const uint8_t lane_note = inst->tracks[t].drum_lane_note[lane];   /* the track's note for the lane */
    int ni;
    g_bake_fail = 0;
    memset(r, 0, sizeof *r);
    int scale_aware = (int)inst->scale_aware;
    static bake_note_t dl_a_s[BAKE_BUF];
    static bake_note_t dl_b_s[BAKE_BUF];
    static bake_note_t dl_out_s[BAKE_BUF * 4];
    bake_note_t *dl_a = dl_a_s, *dl_b = dl_b_s, *dl_out = dl_out_s;
    int rcap = BAKE_BUF;
    int out_cap = BAKE_BUF * loops;
    if (g_bake_off) {             /* off the SPI thread: a grown lane's room, on the heap */
        rcap = cl->note_cap > BAKE_BUF ? (int)cl->note_cap : BAKE_BUF;
        const int ncap = (int)CLIP_NOTE_CAP(max_len > SEQ_STEPS ? max_len : SEQ_STEPS);
        out_cap = ncap > BAKE_BUF * loops ? ncap : BAKE_BUF * loops;
        dl_a = malloc((size_t)rcap * sizeof *dl_a);
        dl_b = malloc((size_t)rcap * sizeof *dl_b);
        dl_out = malloc((size_t)out_cap * sizeof *dl_out);
        if (!dl_a || !dl_b || !dl_out) { free(dl_a); free(dl_b); free(dl_out); return 0; }
    }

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

    uint16_t new_length  = (uint16_t)clamp_i((int)cycle_steps * loops, 1, (int)max_len);
    uint32_t total_ticks = (uint32_t)new_length * tps;
    int total_out = 0;
    int loop, si, ri;

    for (loop = 0; loop < loops; loop++) {
        uint32_t loop_offset = (uint32_t)loop * cycle_ticks;
        fx.note_random_walk = 0;
        int a_count = 0;

        /* Stage 0: vel/gate from NOTE FX — no pitch/HARMZ expansion.
         * Window-only: skip notes outside [loop_start, loop_start+length).
         * Each source note yields 1 or 2 directional positions inside the
         * cycle (PP middle steps emit twice; endpoints once). */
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
            for (ei = 0; ei < emit_count && a_count < rcap; ei++) {
                uint32_t eff_tick = bake_apply_quantize(emit_ticks[ei], tps, cycle_steps, fx.quantize);
                for (_k = 0; _k < _ratch && a_count < rcap; _k++) {
                    uint32_t _sub_tick = eff_tick + (uint32_t)_k * _sub_interval;
                    if (_sub_tick >= cycle_ticks) break;
                    dl_a[a_count++] = (bake_note_t){ _sub_tick, _final_gate,
                                                     lane_note, (uint8_t)vel, lane_note };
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
                                                in_buf, in_count, out_buf, rcap);
            else
                out_count = bake_stage_arp_out(inst, &fx, cycle_ticks,
                                               in_buf, in_count, out_buf, rcap, 0);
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
            dl_out[total_out].pitch = lane_note;
            dl_out[total_out].vel   = in_buf[ri].vel;
            total_out++;
        }
    }
    if (g_bake_off) {
        free(dl_a); free(dl_b);
        if (g_bake_fail) { free(dl_out); return 0; }
    }
    r->out = dl_out; r->n = total_out; r->heap = g_bake_off ? dl_out : NULL;
    r->new_length = new_length; r->tps = tps; r->total_ticks = total_ticks;
    r->loops = loops; r->out_cap = out_cap;
    return 1;
}

/* ...and written into it (the SPI thread). */
static void bake_drum_lane_write(seq8_instance_t *inst, int t, int c, int lane, const bake_res_t *r) {
    seq8_track_t *tr = &inst->tracks[t];
    drum_lane_t *dl = dl_w(inst, tr->drum_clips[c], lane);   /* has notes: owned */
    if (!dl) return;
    clip_t *cl = &dl->clip;
    const int gate_time = dl->pfx_params.gate_time;
    clip_init(cl);  /* also resets playback_dir to Forward */
    cl->ticks_per_step = r->tps;
    cl->length = r->new_length;
    for (int ri = 0; ri < r->n; ri++) {
        const bake_note_t *bn = &r->out[ri];
        if (bn->tick < r->total_ticks)
            clip_insert_note(cl, bn->tick, bake_drum_gate_for(bn->gate, gate_time), tr->drum_lane_note[lane], bn->vel);
    }
    clip_build_steps_from_notes(cl);
    drum_pfx_params_init(&dl->pfx_params);
    dl->pfx_params.gate_time = gate_time;    /* kept: the lengths above are written for it */
    if (c == (int)tr->active_clip)
        drum_pfx_apply_params(&tr->drum_lane_pfx[lane], &dl->pfx_params);
    inst->state_dirty = 1;
}

static void bake_drum_lane(seq8_instance_t *inst, int t, int c, int lane, int loops, int wrap) {
    seq8_track_t *tr = &inst->tracks[t];
    if (!tr->drum_clips[c]) return;               /* not a drum clip: nothing to bake */
    if (dl_r(tr->drum_clips[c], lane)->clip.ext) return;   /* a grown lane: a job (bk_wanted) */
    if (dl_r(tr->drum_clips[c], lane)->clip.note_count == 0) return;
    if (loops < 1) loops = 1;
    if (loops > 4) loops = 4;

    undo_begin_drum_clip(inst, t, c);
    bake_res_t r;
    if (!bake_drum_lane_compute(inst, t, dl_r(tr->drum_clips[c], lane), lane, loops, wrap, SEQ_STEPS, &r)) return;
    bake_drum_lane_write(inst, t, c, lane, &r);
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
 * the bake_drum_lane compute — KEEP IN SYNC. Emits notes at the lane's note (no
 * pitch/HARMZ), one cycle, into `out`; returns count. *out_lane_ticks = the
 * lane's loop span (length*tps) for LCM tiling. No clip mutation / undo / state. */
/* `loops` = number of lane cycles to render (>= 1). Output ticks span
 * [0, loops*clip_ticks). v=34 trig conditions (Iter/Random/Ratchet) apply
 * per-cycle inside the loop. `*out_lane_ticks` = loops * clip_ticks.
 * `src`: the lane as read (the feeder's copy); NULL = the live one. A cycle
 * holds the lane's own note capacity (a grown lane whole), each note's step
 * found in the lane's own storage; with g_bake_off its room is the heap's.
 * `sink`: when not NULL, each note before tick `lim` is written to it as
 * "<tick>:<pitch>:<vel>:<gate>;" instead of into `out` (the export's file),
 * so a lane tiled over the export's span is never held to a buffer. */
static int render_drum_lane_nd(seq8_instance_t *inst, int t, int c, int lane,
                               int loops,
                               bake_note_t *out, int out_cap, uint32_t *out_lane_ticks,
                               const drum_lane_t *src, FILE *sink, uint32_t lim) {
    seq8_track_t *tr = &inst->tracks[t];
    int ni, si, ri;
    if (out_lane_ticks) *out_lane_ticks = 0;
    const drum_lane_t *dl = src ? src : dl_r(tr->drum_clips[c], lane);
    const clip_t *cl = &dl->clip;
    const uint8_t lane_note = tr->drum_lane_note[lane];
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
    static bake_note_t dnd_as[BAKE_BUF];
    static bake_note_t dnd_bs[BAKE_BUF];
    bake_note_t *dnd_a = dnd_as, *dnd_b = dnd_bs;
    int rcap = BAKE_BUF;                                  /* a cycle's notes */
    if (g_bake_off) {                                     /* the feeder: never the SPI thread's room */
        if (cl->note_cap > BAKE_BUF) rcap = (int)cl->note_cap;
        dnd_a = (bake_note_t *)malloc((size_t)rcap * sizeof *dnd_a);
        dnd_b = (bake_note_t *)malloc((size_t)rcap * sizeof *dnd_b);
        if (!dnd_a || !dnd_b) { free(dnd_a); free(dnd_b); g_bake_fail = 1; return 0; }
    }
    int n = 0;
    int loop;
    for (loop = 0; loop < loops; loop++) {
        uint32_t loop_offset = (uint32_t)loop * cycle_ticks;
        fx.note_random_walk = 0;   /* fresh walk; fx.rng persists for distinct passes */
        int a_count = 0;
        for (ni = 0; ni < cl->note_count && a_count < rcap; ni++) {
            const note_t *nn = &cl->notes[ni];
            if (nn->suppress_until_wrap) continue;
            if (nn->tick < win_start_tick || nn->tick >= win_start_tick + clip_ticks)
                continue;
            /* v=34 trig conditions: iter gates by cycle index, random rolls per-note */
            uint16_t _sidx = note_step(nn->tick, cl->cap, tps);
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
            for (ei = 0; ei < emit_count && a_count < rcap; ei++) {
                uint32_t eff_tick = bake_apply_quantize(emit_ticks[ei], tps, cycle_steps, fx.quantize);
                for (_k = 0; _k < _ratch && a_count < rcap; _k++) {
                    uint32_t _sub_tick = eff_tick + (uint32_t)_k * _sub_interval;
                    if (_sub_tick >= cycle_ticks) break;
                    dnd_a[a_count++] = (bake_note_t){ _sub_tick, _final_gate,
                                                      lane_note, (uint8_t)vel, lane_note };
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
                                                in_buf, in_count, out_buf, rcap);
            else
                out_count = bake_stage_arp_out(inst, &fx, cycle_ticks,
                                               in_buf, in_count, out_buf, rcap, 0);
            bake_note_t *tmp = in_buf; in_buf = out_buf; out_buf = tmp;
            in_count = out_count;
        }

        for (ri = 0; ri < in_count && (sink || n < out_cap); ri++) {
            uint32_t tick = in_buf[ri].tick;
            if (wrapped) tick %= cycle_ticks;
            else if (tick >= cycle_ticks) continue;
            if (sink) {
                if (tick + loop_offset >= lim) continue;
                fprintf(sink, "%u:%d:%d:%u;", (unsigned)(tick + loop_offset), (int)lane_note,
                        (int)in_buf[ri].vel, (unsigned)in_buf[ri].gate);
                n++;
                continue;
            }
            out[n].tick  = tick + loop_offset;
            out[n].gate  = in_buf[ri].gate;
            out[n].pitch = lane_note;
            out[n].vel   = in_buf[ri].vel;
            n++;
        }
    }
    if (g_bake_off) { free(dnd_a); free(dnd_b); }
    return n;
}

/* Per-clip drum bake: applies full effects chain per lane including HARMZ.
 * Output notes are routed to lanes by pitch — HARMZ can redistribute hits
 * across lanes. Notes with no matching lane are dropped.
 * Pool cap: DRUM_BAKE_POOL notes; overflowing notes are silently dropped.
 * Undo restores notes/steps; pfx_params are not saved in drum undo snapshots. */
#define DRUM_BAKE_POOL 2048
/* A drum clip's bake: every lane's hits through its own effects (HARMZ too),
 * routed back to the lane whose note each lands on, into r: the notes (`xrev`
 * holds each one's lane), the clip's new length and step size, and which
 * lanes hit (`lmask`). `lanes`: the clip's 32 lanes as read (the feeder's
 * snapshots). Inline in static room (DRUM_BAKE_POOL notes; the rest dropped);
 * with g_bake_off on the heap, as many as the lanes hold. 0 = no result. */
static int bake_drum_clip_compute(seq8_instance_t *inst, int t, const drum_lane_t *const *lanes, int loops, int wrap,
                                  uint32_t max_len, bake_res_t *r) {
    int l, ni;
    g_bake_fail = 0;
    memset(r, 0, sizeof *r);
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
            const clip_t *cl = &lanes[l]->clip;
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
    uint16_t new_length  = (uint16_t)clamp_i((int)(new_ticks_raw / ref_tps), 1, (int)max_len);
    uint32_t new_ticks   = (uint32_t)new_length * ref_tps;

    static bake_note_t dc_pool_s[DRUM_BAKE_POOL];
    static bake_note_t dc_a_s[BAKE_BUF];
    static bake_note_t dc_b_s[BAKE_BUF];
    bake_note_t *dc_pool = dc_pool_s, *dc_a = dc_a_s, *dc_b = dc_b_s;
    int pool_count = 0, pool_cap = DRUM_BAKE_POOL, rcap = BAKE_BUF;
    uint32_t lmask = 0;
    if (g_bake_off) {             /* off the SPI thread: as much as the lanes hold, on the heap */
        uint32_t most = 0;
        for (l = 0; l < DRUM_LANES; l++) if (lanes[l]->clip.note_cap > most) most = lanes[l]->clip.note_cap;
        rcap = most > BAKE_BUF ? (int)most : BAKE_BUF;
        pool_cap = DRUM_BAKE_POOL;
        dc_a = malloc((size_t)rcap * sizeof *dc_a);
        dc_b = malloc((size_t)rcap * sizeof *dc_b);
        dc_pool = malloc((size_t)pool_cap * sizeof *dc_pool);
        if (!dc_a || !dc_b || !dc_pool) { free(dc_a); free(dc_b); free(dc_pool); return 0; }
    }

    /* Pass 1: bake each lane with N loops, collect into pool */
    for (l = 0; l < DRUM_LANES; l++) {
        const drum_lane_t *dl = lanes[l];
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
                    tps, nn->gate, dl->pfx_params.note_length_mode, fx.gate_time);
                int vel = (int)nn->vel + fx.velocity_offset;
                if (vel < 1) vel = 1; if (vel > 127) vel = 127;
                uint8_t gen[MAX_GEN_NOTES];
                /* Live drum playback ignores stored note pitch and always
                 * emits the lane's CURRENT note (render_block) — use it
                 * here too, so notes survive a lane re-tune instead of being
                 * dropped by the stale-pitch route-back below. */
                int gc = pfx_build_gen_notes(inst, scale_aware, &fx, (int)inst->tracks[t].drum_lane_note[l], 0 /* not baked */, gen);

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
                for (ei = 0; ei < emit_count && a_count < rcap; ei++) {
                    uint32_t eff_tick = bake_apply_quantize(emit_ticks[ei], tps, cycle_steps, fx.quantize);
                    for (_k = 0; _k < _ratch && a_count < rcap; _k++) {
                        uint32_t _sub_tick = eff_tick + (uint32_t)_k * _sub_interval;
                        if (_sub_tick >= cycle_ticks) break;
                        for (gi = 0; gi < gc && a_count < rcap; gi++)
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
                                                    in_buf, in_count, out_buf, rcap);
                else
                    out_count = bake_stage_arp_out(inst, &fx, cycle_ticks,
                                                   in_buf, in_count, out_buf, rcap, 0);
                bake_note_t *tmp = in_buf; in_buf = out_buf; out_buf = tmp;
                in_count = out_count;
            }

            for (ri = 0; ri < in_count; ri++) {
                bake_note_t *bn = &in_buf[ri];
                uint32_t tick = bn->tick + loop_offset;
                if (tick >= new_ticks) {
                    if (!wrap) continue;
                    tick %= new_ticks;
                }
                int tl = -1;           /* routed to the lane whose note it is; none: dropped */
                for (int k = 0; k < DRUM_LANES; k++) if (inst->tracks[t].drum_lane_note[k] == bn->pitch) { tl = k; break; }
                if (tl < 0) continue;
                if (pool_count >= pool_cap) {
                    if (!g_bake_off) break;
                    bake_note_t *np = realloc(dc_pool, (size_t)pool_cap * 2 * sizeof *dc_pool);
                    if (!np) { g_bake_fail = 1; break; }
                    dc_pool = np; pool_cap *= 2;
                }
                bake_note_t pooled = *bn;
                pooled.tick = tick;
                pooled.xrev = (uint8_t)tl;
                dc_pool[pool_count++] = pooled;
                lmask |= 1u << tl;
            }
            if (g_bake_fail) break;
            if (pool_count >= pool_cap) {
                if (!g_bake_off) seq8_ilog(inst, "bake_drum_clip: pool full, notes dropped");
                break;
            }
        }
    }

    if (g_bake_off) {
        free(dc_a); free(dc_b);
        if (g_bake_fail) { free(dc_pool); return 0; }
    }
    r->out = dc_pool; r->n = pool_count; r->heap = g_bake_off ? dc_pool : NULL;
    r->new_length = new_length; r->tps = ref_tps; r->total_ticks = new_ticks;
    r->loops = loops; r->out_cap = pool_cap; r->lmask = lmask;
    return 1;
}

/* ...and written into clip c (the SPI thread): every lane cleared, its
 * effects reset but its Gate kept (bake_drum_gate_for), the new length set,
 * each note onto its lane. A lane hit by a result past what it holds was
 * grown first (a grown clip's bake job) and keeps its block; a lane the bake
 * leaves empty lets its block go and takes the new length as far as 256
 * steps reach. */
/* `keep_gate` 0: every lane's Gate reset too (an offline print's: its notes
 * already carry the length the Gate made, as they went into the module). */
static void bake_drum_clip_write(seq8_instance_t *inst, int t, int c, const bake_res_t *r, int keep_gate) {
    seq8_track_t *tr = &inst->tracks[t];
    drum_clip_t *dc = tr->drum_clips[c];
    int l;
    { char _bl[64]; snprintf(_bl, sizeof(_bl), "bake_drum_clip pool=%d", r->n); seq8_ilog(inst, _bl); }
    int keep_g[DRUM_LANES];
    for (l = 0; l < DRUM_LANES; l++) keep_g[l] = keep_gate ? dl_r(dc, l)->pfx_params.gate_time : 100;
    for (l = 0; l < DRUM_LANES; l++) {         /* (drum_clip_reset_to_grid, its blocks kept where hit) */
        drum_lane_t *ol = dl_rt(dc, l);
        if (!ol) continue;
        if (!(((r->lmask >> l) & 1u) && ol->clip.ext && ol->clip.cap >= r->new_length)) lane_release(inst, ol);
        clip_init(&ol->clip);
        drum_pfx_params_init(&ol->pfx_params);
    }
    dc->empty_loop_cycle = 0;
    for (l = 0; l < DRUM_LANES; l++) {
        const drum_lane_t *rl = dl_r(dc, l);
        const uint16_t len = r->new_length <= rl->clip.cap ? r->new_length : rl->clip.cap;
        if (!dl_owned(dc, l) && r->tps == TICKS_PER_STEP && len == SEQ_STEPS_DEFAULT) continue;
        drum_lane_t *wl = dl_w(inst, dc, l);
        if (!wl) continue;
        wl->clip.ticks_per_step = r->tps;
        wl->clip.length = len;
    }
    for (l = 0; l < DRUM_LANES; l++) {
        if (keep_g[l] == dl_r(dc, l)->pfx_params.gate_time) continue;
        drum_lane_t *kl = dl_w(inst, dc, l);
        if (kl) kl->pfx_params.gate_time = keep_g[l];
        else keep_g[l] = dl_r(dc, l)->pfx_params.gate_time;   /* not kept: write for what it has */
    }
    if (c == (int)tr->active_clip)
        pfx_sync_from_clip(tr);

    for (int pi = 0; pi < r->n; pi++) {
        const bake_note_t *bn = &r->out[pi];
        if (bn->tick >= r->total_ticks) continue;
        l = bn->xrev;
        drum_lane_t *dl = dl_w(inst, dc, l);
        if (dl && bn->tick < (uint32_t)dl->clip.cap * dl->clip.ticks_per_step)
            clip_insert_note(&dl->clip, bn->tick, bake_drum_gate_for(bn->gate, keep_g[l]), bn->pitch, bn->vel);
    }

    for (l = 0; l < DRUM_LANES; l++) {
        drum_lane_t *bl = dl_rt(dc, l);
        if (bl && bl->clip.note_count > 0)
            clip_build_steps_from_notes(&bl->clip);
    }
    inst->state_dirty = 1;
}

static void bake_drum_clip(seq8_instance_t *inst, int t, int c, int loops, int wrap) {
    seq8_track_t *tr = &inst->tracks[t];
    int l;
    int any = 0;
    if (!tr->drum_clips[c]) return;
    if (drum_clip_grown(tr->drum_clips[c])) return;   /* a grown lane: a job (bk_wanted) */
    for (l = 0; l < DRUM_LANES; l++) {
        if (dl_r(tr->drum_clips[c], l)->clip.note_count > 0) { any = 1; break; }
    }
    if (!any) return;
    if (loops < 1) loops = 1;
    if (loops > 4) loops = 4;

    undo_begin_drum_clip(inst, t, c);
    const drum_lane_t *lanes[DRUM_LANES];
    for (l = 0; l < DRUM_LANES; l++) lanes[l] = dl_r(tr->drum_clips[c], l);
    bake_res_t r;
    if (!bake_drum_clip_compute(inst, t, lanes, loops, wrap, SEQ_STEPS, &r)) return;
    bake_drum_clip_write(inst, t, c, &r, 1);
}

/* A scene bake's end, inline or as a job: the bakes counted, the Audio
 * tracks left following said (bake_au_kept), and with Apply Conductor the
 * Conductor clip's responder flags cleared for the tracks folded, so live
 * playback won't apply the shift twice. */
static void bake_scene_finish(seq8_instance_t *inst, int sc, int sa, uint8_t au_kept) {
    inst->bake_au_kept = au_kept;
    inst->bake_seq++;
    if (sa && inst->conductor_track >= 0) {
        clip_t *ccl = &inst->tracks[inst->conductor_track].clips[sc];
        for (int t = 0; t < NUM_TRACKS; t++) {
            if (t == inst->conductor_track) continue;
            if (inst->tracks[t].pad_mode == PAD_MODE_DRUM) continue;
            if (inst->tracks[t].pad_mode == PAD_MODE_CONDUCT) continue;
            if (au_kept & (1u << t)) continue;      /* not folded: it keeps following */
            if (ccl->cond_resp[t]) ccl->cond_resp[t] = 0;
        }
    }
    inst->state_dirty = 1;
}
/* ...and before it: each Audio track that responds, one Conductor shift
 * folded into its Pitch (au_fold, added at the write) or, a changing one,
 * left following (the returned mask); a Slicer always keeps following. */
static uint8_t bake_scene_au_fold(seq8_instance_t *inst, int sc, int sa, int *au_fold) {
    uint8_t au_kept = 0;
    for (int t = 0; t < NUM_TRACKS; t++) {
        au_fold[t] = 0;
        if (sa && inst->tracks[t].pad_mode == PAD_MODE_AUDIO && inst->conductor_track >= 0 &&
            inst->tracks[inst->conductor_track].clips[sc].cond_resp[t] &&
            !au_bake_cond(inst, t, sc, &au_fold[t]))
            au_kept |= (uint8_t)(1u << t);
        /* a Slicer's pitch is every clip's: one scene's shift cannot be
         * folded into it — it keeps following */
        if (sa && inst->tracks[t].pad_mode == PAD_MODE_SLICER &&
            inst->conductor_track >= 0 && inst->tracks[inst->conductor_track].clips[sc].cond_resp[t])
            au_kept |= (uint8_t)(1u << t);
    }
    return au_kept;
}
static void bake_scene_au_write(seq8_instance_t *inst, int t, int sc, int sa, const int *au_fold) {
    if (sa && au_fold[t] && inst->tracks[t].pad_mode == PAD_MODE_AUDIO) {
        au_clip_t *ac = au_slot(inst, t, sc);
        ac->pitch = (int8_t)(ac->pitch + au_fold[t]);
        rui_mark(inst, t, sc);
    }
}

/* ---- The bake job: a long clip's bake ----
 * The SPI thread never allocates, and a clip grown past 256 steps (or a bake
 * unrolling past 256) bakes into more notes than the static buffers hold, in
 * more time than a block has. So its bake is a job, one at a time (a new bake
 * ends the one before) — a melodic clip, a drum lane, or a whole drum clip:
 *   BK_ROOM     what the result reaches is made to fit: the clip (a lane)
 *               grows as far, and its Undo step's room is made. A Slicer's
 *               REMIX is applied then (its step taken first), as inline.
 *   BK_COMPUTE  the feeder bakes a snapshot on the heap (bk_service) and
 *               hands the result over with a hash of what it read. A drum
 *               clip's lanes are known once baked: those it hits grow then
 *               (and the Undo room follows them), the result held meanwhile.
 *               The SPI thread writes it once the source still hashes the
 *               same (the Undo step taken first) — an edit since: baked again
 *               — and gives the result back for the feeder to free.
 *   BK_DONE, BK_REFUSED (the song's memory) or BK_BUSY (the source kept
 *   changing under it: BK_TRIES bakes thrown away).
 * The UI sends the bake with a sequence number and waits on bake_ready
 * "<seq> <state>": 1 done, 0 working, -1 refused, -2 busy, -3 too many notes. A bake that is not
 * a job answers 1 at once. bake_cancel ends a job (what it grew stays grown). */
enum { BK_IDLE = 0, BK_ROOM = 1, BK_COMPUTE = 2, BK_DONE = 3, BK_REFUSED = -1, BK_BUSY = -2,
       BK_MANY = -3 };   /* a region copy's: more notes than a clip grown all the way holds */
enum { BK_MEL = 0, BK_LANE = 1, BK_DCLIP = 2, BK_SCENE = 3 };    /* the bake key's M; a scene: bake_scene */
#define BK_TRIES 8
/* print_err: why the last print did not run, or failed (0 = it did). A live
 * print's take: TOO_LONG longer than a clip can grow, TOO_MANY more notes
 * than a clip (a lane) can hold grown as far as it goes. */
enum { PRINT_ERR_REFUSED = 1, PRINT_ERR_NO_HOST = 2, PRINT_ERR_TOO_LONG = 3, PRINT_ERR_HOST_REFUSED = 4, PRINT_ERR_STOPPED = 5,
       PRINT_ERR_MEMORY = 6, PRINT_ERR_BUSY = 7, PRINT_ERR_TOO_MANY = 8, PRINT_ERR_FAILED = 10 /* + the host's reason */ };
/* an offline print's result, stage by stage (bk_res_t.pstage): the feeder
 * collected what goes into the module; the host renders it (the events
 * lent); the feeder takes the module's output and finishes; done. */
enum { BP_COLLECTED = 0, BP_RENDER = 1, BP_TAKE = 2, BP_DONE = 3 };
typedef struct {
    bake_res_t r;
    bake_res_t sr[NUM_TRACKS];         /* a scene's: each track's (smask) */
    uint64_t hash;                     /* of what the bake read (bk_hash) */
    uint32_t seq, cap;                 /* the job it was baked for */
    uint8_t  kind, t, c, lane, loops, wrap, cond, fail, smask;
    /* an offline print's (print, seq8_bake_post.c) */
    uint8_t  print, perr;
    int      pstage;                   /* BP_*, atomic: the feeder's and the SPI thread's turns */
    move_midi_fx_offline_ev_t *pev;    /* what goes into the module (lent to the host in BP_RENDER) */
    int      pev_n;
    uint32_t ptotal;                   /* the span, ticks */
    uint16_t plen, ptps;               /* ...in steps, and their size */
    clip_t  *ps;                       /* the copy it was collected from (its own storage only) */
    drum_lane_t *pl[DRUM_LANES];
    /* a live print's (seq8_print_live.c): its take is captured into r.out */
    int8_t   lane_of[128];             /* a drum clip's: the lane each note plays on (-1 none) */
    uint32_t lane_n[DRUM_LANES];       /* ...and how many each lane got (a melodic clip's: lane 0); a region
                                        * copy's bake: the steps each lane grows to */
    uint8_t  over;                     /* the take outran its room; a region copy's: more notes than a clip holds */
    bake_sim_t sim;                    /* ...as it plays, tick by tick */
    uint8_t  autom;                    /* a Session clip's print whose effects are automated (seq8_bake_auto.c): `sim` is how */
    uint32_t span, from, at;           /* a region copy's bake (seq8_bake_region.c): the ticks of it the region plays, and where the region starts */
} bk_res_t;
static void bake_sim_free(bake_sim_t *m) {
    free(m->fl);
    for (int k = 0; k < BAKE_SETS; k++) free(m->v[k]);
    memset(m, 0, sizeof *m);
}
static void bk_res_free(bk_res_t *r) {
    if (!r) return;
    free(r->r.heap);
    for (int t = 0; t < NUM_TRACKS; t++) free(r->sr[t].heap);
    free(r->pev);
    free(r->ps);
    for (int l = 0; l < DRUM_LANES; l++) free(r->pl[l]);
    bake_sim_free(&r->sim);
    free(r);
}
/* seq8_bake_post.c: an offline print's turns */
static int  bp_collect(seq8_instance_t *inst, bk_res_t *res);          /* FEEDER */
static void bp_finish(seq8_instance_t *inst, bk_res_t *res);           /* FEEDER */
static int  bp_step(seq8_instance_t *inst, bk_res_t *r, int mine);     /* SPI */
/* seq8_print_live.c: a live print's */
static int  lp_room(seq8_instance_t *inst, bk_res_t *res);             /* FEEDER */
static int  lp_step(seq8_instance_t *inst, bk_res_t *r, int mine);     /* SPI */
static int  lp_grown(seq8_instance_t *inst, const bk_res_t *r);       /* SPI */
/* seq8_bake_region.c: a unique region's own copy */
static uint32_t bkr_aim(seq8_instance_t *inst, int t, int c);         /* SPI */
static int  bkr_bake(seq8_instance_t *inst, bk_res_t *res);           /* FEEDER */
static int  bkr_grown(seq8_instance_t *inst, const bk_res_t *r);      /* SPI */
static void bkr_write(seq8_instance_t *inst, const bk_res_t *res);    /* SPI */
/* ...and any clip's automation of its own effects, which a bake writes in */
#define BKR_DIR 0                                          /* (PA_SEQ_IDX_CLIP_DIR, or a drum clip's PA_SEQ_IDX_LANES_DIR) */
typedef struct { pa_entry_t *e[BAKE_SETS]; pa_point_t *p[BAKE_SETS]; } bkr_sets_t;     /* a copy of each, by setting */
static void bkr_sets_free(bkr_sets_t *s);
static int  bkr_sets_snap(const seq8_instance_t *inst, int t, int c, int kind, bkr_sets_t *s, uint64_t *hash);   /* FEEDER */
static uint64_t bkr_sets_hash(const seq8_instance_t *inst, int t, int c, int kind);   /* SPI */
static void bkr_sets_drop(seq8_instance_t *inst, int t, int c, int kind);             /* SPI */
/* seq8_bake_auto.c: a Session clip whose effects are automated */
static int  bka_any(const bkr_sets_t *s);
static int  bka_wanted(const seq8_instance_t *inst, int t, int c, int kind);          /* SPI */
static int  bka_mel(seq8_instance_t *inst, int t, int c, int loops, int wrap, int cond, uint32_t max_len,
                    clip_t *s, const bkr_sets_t *sets, bake_res_t *r);                /* FEEDER */
static int  bka_drum(seq8_instance_t *inst, int t, int c, drum_lane_t *const *lanes, int loops, int wrap,
                     uint32_t max_len, const bkr_sets_t *sets, bake_res_t *r);        /* FEEDER */
static int  bka_export_mel(seq8_instance_t *inst, int t, int c, int cond, clip_t *s, const bkr_sets_t *sets,
                           FILE *f, uint32_t *span);                                  /* FEEDER */
static int  bka_export_lane(seq8_instance_t *inst, int t, int c, int l, drum_lane_t *s, const bkr_sets_t *sets,
                            FILE *f, uint32_t span);                                  /* FEEDER */
/* The Direction clip c of track t (each lane of a drum clip) goes back to
 * when playback lets go of it: while its Direction lane plays, the clip holds
 * the value played last, which is not the clip's own. -1: it holds its own.
 * (A bake asked while the clip plays reads and hashes it at this.) */
static int  bk_dir_own(const seq8_instance_t *inst, int t, int c);
static int  bk_dir_pass(const seq8_instance_t *inst, int t, int c);     /* ...and the one its bake's pass is measured in */
static uint32_t bka_export_span(const seq8_instance_t *inst, int t, const bkr_sets_t *sets, uint32_t span, uint32_t most);

static void pa_long_lanes(const seq8_instance_t *inst, int t, int c, uint32_t *n, uint32_t *most);   /* seq8_param_auto.c */
static int undo_slots_room(seq8_instance_t *inst, int ns, const uint32_t *need, const uint32_t *lane_n,
                           const uint32_t *lane_cap, int ask, int lslot);

static uint64_t bk_mix(uint64_t h, const void *p, size_t n) {
    const uint8_t *b = (const uint8_t *)p;
    for (; n >= 8; b += 8, n -= 8) { uint64_t w; memcpy(&w, b, 8); h = (h ^ w) * 0x100000001b3ull; h ^= h >> 29; }
    for (; n; n--) h = (h ^ *b++) * 0x100000001b3ull;
    return h;
}
/* What a bake of cl reads: its settings, its notes, and its step arrays over
 * its loop window (a lane grown meanwhile, steps past it empty, hashes the
 * same). The feeder hashes it before baking, the SPI thread before writing. */
/* `dir`: its Direction (bk_dir_own), -1 = as it holds it. */
static uint64_t bk_clip_hash(uint64_t h, const seq8_instance_t *inst, const clip_t *cl, int dir) {
    const uint32_t nc = cl->note_count < cl->note_cap ? cl->note_count : cl->note_cap;
    /* the window and the step after it — that one empty past the storage,
     * so a lane grown since (its window full) hashes the same */
    uint32_t win = (uint32_t)cl->loop_start + cl->length;
    if (win > cl->cap) win = cl->cap;
    const int past = win < cl->cap;
    const uint32_t hd[4] = { win, nc, ((uint32_t)cl->length << 16) | cl->loop_start,
                             ((uint32_t)cl->ticks_per_step << 16) | ((uint32_t)(dir < 0 ? cl->playback_dir : dir) << 8) | cl->playback_audio_reverse };
    const uint8_t *arr[7] = { cl->step_iter, cl->step_random, cl->step_ratchet, cl->step_xrev,
                              cl->step_xsemi, cl->step_xstart, cl->step_xlen };
    h = bk_mix(h, hd, sizeof hd);
    h = bk_mix(h, &cl->pfx_params, sizeof cl->pfx_params);
    h = bk_mix(h, &inst->scale_aware, sizeof inst->scale_aware);
    {   /* the key and scale the effects read (eff_pad_key / eff_pad_scale) */
        const int ks[2] = { inst->xpose_preview_active ? (int)inst->xpose_preview_key : (int)inst->pad_key,
                            inst->xpose_preview_active ? (int)inst->xpose_preview_scale : (int)inst->pad_scale };
        h = bk_mix(h, ks, sizeof ks);
    }
    h = bk_mix(h, cl->notes, (size_t)nc * sizeof(note_t));
    if (cl->xs_n) h = bk_mix(h, cl->xs, sizeof cl->xs);
    for (int i = 0; i < 7; i++) {
        const uint8_t after = past ? arr[i][win] : 0;
        h = bk_mix(h, arr[i], win);
        h = bk_mix(h, &after, 1);
    }
    return h;
}
/* A drum lane, and the note it plays (its track's, for lane `l` of track `t`). */
static uint64_t bk_lane_hash(uint64_t h, const seq8_instance_t *inst, const drum_lane_t *dl, int t, int l, int dir) {
    h = bk_clip_hash(h, inst, &dl->clip, dir);
    h = bk_mix(h, &dl->pfx_params, sizeof dl->pfx_params);
    const uint8_t note = __atomic_load_n(&inst->tracks[t].drum_lane_note[l], __ATOMIC_RELAXED);
    return bk_mix(h, &note, 1);
}
#define BK_H0 1469598103934665603ull
/* A scene's source: each track's type, then each melodic clip (mel[t]) or
 * each drum lane (lanes[t * DRUM_LANES + l]), and with Apply Conductor the
 * Conductor's clip with its responder settings. The feeder hashes its
 * copies, the SPI thread the live ones. `dir`: each track's Direction, as
 * bk_clip_hash's. */
static uint64_t bk_scene_hash(const seq8_instance_t *inst, const uint8_t *pm, const clip_t *const *mel,
                              const drum_lane_t *const *lanes, const clip_t *cc, const int *dir) {
    uint64_t h = bk_mix(BK_H0, pm, NUM_TRACKS);
    h = bk_mix(h, &inst->conductor_track, sizeof inst->conductor_track);
    for (int t = 0; t < NUM_TRACKS; t++) {
        if (mel[t]) h = bk_clip_hash(h, inst, mel[t], dir[t]);
        for (int l = 0; l < DRUM_LANES; l++)
            if (lanes[t * DRUM_LANES + l]) h = bk_lane_hash(h, inst, lanes[t * DRUM_LANES + l], t, l, dir[t]);
    }
    if (cc) {
        h = bk_clip_hash(h, inst, cc, -1);             /* (a Conductor's lanes never play) */
        h = bk_mix(h, cc->cond_resp, (size_t)((const uint8_t *)&cc->cond_lock - (const uint8_t *)cc->cond_resp) + 1);
    }
    return h;
}

/* FEEDER: a copy of clip o, bound to the storage o has. The SPI thread may
 * change o meanwhile, so every bound is the block's or clamped to it (a block
 * is never freed under the feeder: cb_service frees on this thread). What is
 * read torn, the hash tells. */
static void bk_clip_fix(clip_t *s, const clip_t *o) {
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
}
static clip_t *bk_clip_snap(const clip_t *o) {
    clip_t *s = (clip_t *)malloc(sizeof *s);
    if (s) { memcpy(s, o, sizeof *s); bk_clip_fix(s, o); }
    return s;
}
static drum_lane_t *bk_lane_snap(const drum_clip_t *dc, int l) {
    const drum_lane_t *o = __atomic_load_n(&dc->lane_p[l], __ATOMIC_ACQUIRE);
    drum_lane_t *s = (drum_lane_t *)malloc(sizeof *s);
    if (s) { memcpy(s, o, sizeof *s); bk_clip_fix(&s->clip, &o->clip); }
    return s;
}

/* ...with the Direction that is the clip's own, not the one its lane plays */
static void bk_clip_own(const seq8_instance_t *inst, int t, int c, clip_t *s) {
    const int d = bk_dir_own(inst, t, c);
    if (d >= 0) s->playback_dir = (uint8_t)d;
}
static void bk_lanes_own(const seq8_instance_t *inst, int t, int c, drum_lane_t *const *s) {
    const int d = bk_dir_own(inst, t, c);
    for (int l = 0; d >= 0 && l < DRUM_LANES; l++) s[l]->clip.playback_dir = (uint8_t)d;
}

/* FEEDER: bake the job's snapshot into res. 0 = no room for it. */
static int bk_bake(seq8_instance_t *inst, bk_res_t *res) {
    const drum_clip_t *dc = __atomic_load_n(&inst->tracks[res->t].drum_clips[res->c], __ATOMIC_ACQUIRE);
    bkr_sets_t sets = { 0 };                       /* the clip's automation of its own effects */
    uint64_t sh = 0;
    int ok = 0;
    if (res->print == 1) return bp_collect(inst, res);   /* (the rest once the host has rendered it) */
    if (res->print == 2) return lp_room(inst, res);      /* (its notes as it plays) */
    if (res->span) return bkr_bake(inst, res);
    if (res->kind == BK_MEL) {
        clip_t *s = bk_clip_snap(&inst->tracks[res->t].clips[res->c]);
        if (!s) return 0;
        bk_clip_own(inst, res->t, res->c, s);
        if (!bkr_sets_snap(inst, res->t, res->c, BK_MEL, &sets, &sh)) { free(s); return 0; }
        res->hash = bk_clip_hash(BK_H0, inst, s, -1) + sh;
        g_bake_off = 1;
        ok = bka_any(&sets) ? bka_mel(inst, res->t, res->c, res->loops, res->wrap, 0, res->cap, s, &sets, &res->r)
                            : bake_clip_compute(inst, res->t, res->c, res->loops, res->wrap, 0, res->cap, s, &res->r);
        g_bake_off = 0;
        bkr_sets_free(&sets);
        free(s);
    } else if (res->kind == BK_LANE) {
        drum_lane_t *s = dc ? bk_lane_snap(dc, res->lane) : NULL;
        if (!s) return 0;
        bk_clip_own(inst, res->t, res->c, &s->clip);   /* (a clip's Direction lane plays on over the baked lane) */
        res->hash = bk_lane_hash(BK_H0, inst, s, res->t, res->lane, -1);
        g_bake_off = 1;
        ok = bake_drum_lane_compute(inst, res->t, s, res->lane, res->loops, res->wrap, res->cap, &res->r);
        g_bake_off = 0;
        free(s);
    } else if (res->kind == BK_DCLIP && dc) {
        drum_lane_t *s[DRUM_LANES];
        uint64_t h = BK_H0;
        int l, got = 1;
        for (l = 0; l < DRUM_LANES; l++) if (!(s[l] = bk_lane_snap(dc, l))) got = 0;
        if (got) bk_lanes_own(inst, res->t, res->c, s);
        if (got && bkr_sets_snap(inst, res->t, res->c, BK_DCLIP, &sets, &sh)) {
            for (l = 0; l < DRUM_LANES; l++) h = bk_lane_hash(h, inst, s[l], res->t, l, -1);
            res->hash = h + sh;
            g_bake_off = 1;
            ok = bka_any(&sets) ? bka_drum(inst, res->t, res->c, s, res->loops, res->wrap, res->cap, &sets, &res->r)
                                : bake_drum_clip_compute(inst, res->t, (const drum_lane_t *const *)s, res->loops, res->wrap, res->cap, &res->r);
            g_bake_off = 0;
            bkr_sets_free(&sets);
        }
        for (l = 0; l < DRUM_LANES; l++) free(s[l]);
    } else if (res->kind == BK_SCENE) {
        /* every track's clip at row c (a drum track's 32 lanes), and the
         * Conductor's: copied, hashed, baked as the inline scene bake does */
        clip_t *ms[NUM_TRACKS] = { 0 }, *cs = NULL;
        drum_lane_t *ls[NUM_TRACKS * DRUM_LANES] = { 0 };
        uint8_t pm[NUM_TRACKS];
        const int ct = inst->conductor_track;
        int own[NUM_TRACKS];                       /* (each copy holds its own Direction) */
        int got = 1, t, l;
        for (t = 0; t < NUM_TRACKS; t++) {
            pm[t] = __atomic_load_n(&inst->tracks[t].pad_mode, __ATOMIC_RELAXED);
            if (pm[t] == PAD_MODE_DRUM) {
                const drum_clip_t *d = __atomic_load_n(&inst->tracks[t].drum_clips[res->c], __ATOMIC_ACQUIRE);
                for (l = 0; d && l < DRUM_LANES; l++) if (!(ls[t * DRUM_LANES + l] = bk_lane_snap(d, l))) got = 0;
                if (d && got) bk_lanes_own(inst, t, res->c, &ls[t * DRUM_LANES]);
            } else if (pm[t] != PAD_MODE_CONDUCT) {
                if (!(ms[t] = bk_clip_snap(&inst->tracks[t].clips[res->c]))) got = 0;
                else bk_clip_own(inst, t, res->c, ms[t]);
            }
            own[t] = -1;
        }
        if (res->cond && ct >= 0 && ct < NUM_TRACKS && !(cs = bk_clip_snap(&inst->tracks[ct].clips[res->c]))) got = 0;
        if (got) {
            res->hash = bk_scene_hash(inst, pm, (const clip_t *const *)ms, (const drum_lane_t *const *)ls, cs, own);
            g_bake_off = 1; g_bake_cond_src = cs;
            ok = 1;
            for (t = 0; t < NUM_TRACKS && ok; t++) {
                drum_lane_t **tl = &ls[t * DRUM_LANES];
                if (!tl[0] && !ms[t]) continue;
                bkr_sets_free(&sets);              /* (the track before's) */
                if (!bkr_sets_snap(inst, t, res->c, tl[0] ? BK_DCLIP : BK_MEL, &sets, &sh)) { ok = 0; break; }
                res->hash += sh;
                const int autom = bka_any(&sets);
                if (tl[0]) {
                    int any = 0;
                    for (l = 0; l < DRUM_LANES; l++) if (tl[l]->clip.note_count) any = 1;
                    if (!any) continue;
                    ok = autom ? bka_drum(inst, t, res->c, tl, res->loops, res->wrap, CLIP_CAP_MAX, &sets, &res->sr[t])
                               : bake_drum_clip_compute(inst, t, (const drum_lane_t *const *)tl, res->loops, res->wrap,
                                                        CLIP_CAP_MAX, &res->sr[t]);
                } else if (ms[t] && ms[t]->note_count) {
                    /* a sampled track's notes are chops: never transposed (au_bake_cond) */
                    const int cond = res->cond && !pad_mode_sampled(pm[t]);
                    ok = autom ? bka_mel(inst, t, res->c, res->loops, res->wrap, cond, ms[t]->cap, ms[t], &sets, &res->sr[t])
                               : bake_clip_compute(inst, t, res->c, res->loops, res->wrap, cond, ms[t]->cap, ms[t], &res->sr[t]);
                } else continue;
                res->smask |= (uint8_t)(1u << t);
            }
            g_bake_off = 0; g_bake_cond_src = NULL;
            bkr_sets_free(&sets);
        }
        for (t = 0; t < NUM_TRACKS; t++) free(ms[t]);
        for (t = 0; t < NUM_TRACKS * DRUM_LANES; t++) free(ls[t]);
        free(cs);
    }
    return ok;
}

/* FEEDER: free what the SPI thread gave back; bake the job waiting. */
static void bk_service(seq8_instance_t *inst) {
    bk_res_t *f = (bk_res_t *)__atomic_exchange_n(&inst->bk_free, NULL, __ATOMIC_ACQ_REL);
    bk_res_free(f);
    {   /* a print the host has rendered: its output, finished here */
        bk_res_t *cur = (bk_res_t *)__atomic_load_n(&inst->bk_res, __ATOMIC_ACQUIRE);
        if (cur) {
            if (cur->print == 1 && __atomic_load_n(&cur->pstage, __ATOMIC_ACQUIRE) == BP_TAKE) bp_finish(inst, cur);
            return;                                                       /* one not taken yet */
        }
    }
    if (__atomic_load_n(&inst->bk_state, __ATOMIC_ACQUIRE) != BK_COMPUTE) return;
    bk_res_t *res = (bk_res_t *)calloc(1, sizeof *res);
    if (!res) return;                                                     /* next time */
    res->seq = __atomic_load_n(&inst->bk_seq, __ATOMIC_ACQUIRE);
    res->kind = inst->bk_kind; res->t = inst->bk_t; res->c = inst->bk_c; res->lane = inst->bk_lane;
    res->loops = inst->bk_loops; res->wrap = inst->bk_wrap; res->cap = inst->bk_cap; res->cond = inst->bk_cond;
    res->print = inst->bk_print; res->span = inst->bk_span; res->from = inst->bk_from; res->at = inst->bk_at;
    if (res->t >= NUM_TRACKS || !clip_idx_ok(res->c) || res->lane >= DRUM_LANES) { free(res); return; }
    if (!bk_bake(inst, res)) res->fail = 1;
    __atomic_store_n(&inst->bk_res, res, __ATOMIC_RELEASE);
}

/* The feeder stopped: what it held. */
static void bk_shutdown(seq8_instance_t *inst) {
    bk_res_t *r[2] = { (bk_res_t *)inst->bk_res, (bk_res_t *)inst->bk_free };
    for (int i = 0; i < 2; i++) bk_res_free(r[i]);
    inst->bk_res = inst->bk_free = NULL;
}

/* The steps a bake of cl over `loops` passes reaches (at most the longest
 * clip). `dir`: its Direction (bk_dir_pass), -1 = as it holds it. */
static uint32_t bk_reach(const clip_t *cl, int loops, int dir) {
    const uint32_t n = (uint32_t)playback_cycle_steps(dir < 0 ? cl->playback_dir : (uint8_t)dir, cl->playback_audio_reverse, cl->length) * (uint32_t)loops;
    return n > CLIP_CAP_MAX ? CLIP_CAP_MAX : n;
}
/* ...and of a drum clip: its longest lane's, in that lane's steps. */
static uint32_t bk_dclip_reach(const drum_clip_t *dc, int loops, int dir, int *any) {
    uint32_t most = 0;
    *any = 0;
    for (int l = 0; dc && l < DRUM_LANES; l++) {
        const clip_t *cl = &dl_r(dc, l)->clip;
        if (!cl->note_count) continue;
        *any = 1;
        const uint32_t n = bk_reach(cl, loops, dir);
        if (n > most) most = n;
    }
    return most;
}
/* SPI thread: does the bake need a job? Something to bake, and grown, or
 * unrolling past 256 steps, or automated (its effects read a tick at a time:
 * seq8_bake_auto.c). */
static int bk_wanted(const seq8_instance_t *inst, int kind, int t, int c, int lane, int loops) {
    const seq8_track_t *tr = &inst->tracks[t];
    const drum_clip_t *dc = tr->drum_clips[c];
    const int dir = kind == BK_LANE ? bk_dir_own(inst, t, c) : bk_dir_pass(inst, t, c);
    if (kind == BK_LANE) {
        if (!dc) return 0;
        const clip_t *cl = &dl_r(dc, lane)->clip;
        return cl->note_count && (cl->ext || bk_reach(cl, loops, dir) > SEQ_STEPS || dir >= 0);
    }
    if (kind == BK_DCLIP) {
        int any;
        const uint32_t n = bk_dclip_reach(dc, loops, dir, &any);
        return any && (drum_clip_grown(dc) || n > SEQ_STEPS || bka_wanted(inst, t, c, kind));
    }
    const clip_t *cl = &tr->clips[c];
    return tr->pad_mode != PAD_MODE_DRUM && tr->pad_mode != PAD_MODE_CONDUCT && cl->note_count
        && (cl->ext || bk_reach(cl, loops, dir) > SEQ_STEPS || bka_wanted(inst, t, c, kind));
}
static uint32_t bk_round(uint32_t n) { return (n + SEQ_STEPS - 1) / SEQ_STEPS * SEQ_STEPS; }
/* Apply Conductor: the responder passes one bake of track t's clip spans
 * under the Conductor's clip c (the LCM of the two windows over the
 * responder's), as bake_clip_compute counts them; 1 = no fold. */
static uint32_t bk_cond_repeats(const seq8_instance_t *inst, int t, int c, const clip_t *cl, int cond) {
    if (!cond || inst->conductor_track < 0 || t == inst->conductor_track) return 1;
    const clip_t *cc = &inst->tracks[inst->conductor_track].clips[c];
    if (!cc->cond_resp[t]) return 1;
    const uint32_t tps = cl->ticks_per_step ? cl->ticks_per_step : TICKS_PER_STEP;
    const uint32_t ctps = cc->ticks_per_step ? cc->ticks_per_step : TICKS_PER_STEP;
    const uint32_t rw = bk_reach(cl, 1, bk_dir_pass(inst, t, c)) * tps;
    const uint32_t cw = (uint32_t)cc->length * ctps;
    if (!rw || cw <= rw) return 1;
    const uint32_t g = u32_gcd(rw, cw);
    return g ? cw / g : 1;
}
/* A scene's melodic (or sampled) track t: the steps its bake reaches, the
 * Conductor's LCM in (0: nothing to bake there — empty, drum, Conductor). */
static uint32_t bk_scene_reach(const seq8_instance_t *inst, int t, int c, int loops, int cond) {
    const seq8_track_t *tr = &inst->tracks[t];
    if (tr->pad_mode == PAD_MODE_DRUM || tr->pad_mode == PAD_MODE_CONDUCT) return 0;
    const clip_t *cl = &tr->clips[c];
    if (!cl->note_count) return 0;
    const uint64_t n = (uint64_t)bk_reach(cl, loops, bk_dir_pass(inst, t, c)) * bk_cond_repeats(inst, t, c, cl, cond && !pad_mode_sampled(tr->pad_mode));
    return n > CLIP_CAP_MAX ? CLIP_CAP_MAX : (uint32_t)n;
}
/* SPI thread: does a scene bake need a job? A track's clip grown, or its
 * bake reaching past 256 steps (unrolled, or the Conductor's LCM), or its
 * effects automated. */
static int bk_scene_wanted(const seq8_instance_t *inst, int c, int loops, int cond) {
    for (int t = 0; t < NUM_TRACKS; t++) {
        const seq8_track_t *tr = &inst->tracks[t];
        if (tr->pad_mode == PAD_MODE_DRUM) {
            int any;
            const uint32_t n = bk_dclip_reach(tr->drum_clips[c], loops, bk_dir_pass(inst, t, c), &any);
            if (any && (drum_clip_grown(tr->drum_clips[c]) || n > SEQ_STEPS || bka_wanted(inst, t, c, BK_DCLIP))) return 1;
            continue;
        }
        const uint32_t n = bk_scene_reach(inst, t, c, loops, cond);
        if (n && (tr->clips[c].ext || n > SEQ_STEPS || bka_wanted(inst, t, c, BK_MEL))) return 1;
    }
    return 0;
}
/* SPI thread: the bake key, for a bake that is a job. */
static void bk_fail(seq8_instance_t *inst, int state);
/* SPI thread: another bake asked, so a job still working ends (one at a time) */
static void bk_stop(seq8_instance_t *inst) {
    if (inst->bk_state != BK_ROOM && inst->bk_state != BK_COMPUTE) return;
    if (inst->bk_print && !inst->print_err) inst->print_err = PRINT_ERR_STOPPED;
    bk_fail(inst, BK_REFUSED);
}
static void bk_start(seq8_instance_t *inst, int kind, int t, int c, int lane, int loops, int wrap, int cond, uint32_t seq) {
    bk_stop(inst);
    uint32_t need = CLIP_CAP_MAX;                  /* a drum clip: its lanes grow once baked; a scene: per track */
    if (kind == BK_MEL || kind == BK_LANE) {
        const clip_t *cl = kind == BK_MEL ? &inst->tracks[t].clips[c] : &dl_r(inst->tracks[t].drum_clips[c], lane)->clip;
        need = bk_reach(cl, loops, kind == BK_LANE ? bk_dir_own(inst, t, c) : bk_dir_pass(inst, t, c));
        if (need < cl->cap) need = cl->cap;
        need = bk_round(need);
    }
    inst->bk_seq = seq;
    inst->bk_kind = (uint8_t)kind; inst->bk_lane = (uint8_t)lane;
    inst->bk_t = (uint8_t)t; inst->bk_c = (uint8_t)c;
    inst->bk_loops = (uint8_t)loops; inst->bk_wrap = (uint8_t)wrap;
    inst->bk_cap = need;
    inst->bk_cond = (uint8_t)(cond ? 1 : 0);
    inst->bk_tries = 0; inst->bk_asked = 0; inst->bk_undone = 0; inst->bk_rmx = 0; inst->bk_print = 0;
    inst->bk_span = inst->bk_from = inst->bk_at = 0;
    __atomic_store_n(&inst->bk_state, (int8_t)BK_ROOM, __ATOMIC_RELEASE);
}
/* SPI thread: a bake answered at once (not a job), or a job ended. A
 * print's ends its print too: written (print_state 3, the UI then bypasses
 * the module), or not (0, print_err says why; a live one's take stops at the
 * next block, lp_step). */
static void bk_answer(seq8_instance_t *inst, uint32_t seq, int state) {
    inst->bk_seq = seq;
    if (inst->bk_print && state != BK_ROOM && state != BK_COMPUTE) {
        inst->bk_print = 0;
        inst->print_offline = 0;
        if (state == BK_DONE) inst->print_state = 3;
        else {
            if (!inst->print_err) inst->print_err = state == BK_BUSY ? PRINT_ERR_BUSY : state == BK_MANY ? PRINT_ERR_TOO_MANY : PRINT_ERR_MEMORY;
            inst->print_state = 0;
        }
    }
    __atomic_store_n(&inst->bk_state, (int8_t)state, __ATOMIC_RELEASE);
}
/* SPI thread: the Undo step a Slicer's REMIX took for this job is still the
 * one Undo restores (no clip step opened since, the song's not taken the
 * button, not undone). */
static int bk_own_step(const seq8_instance_t *inst) {
    return inst->bk_undone && inst->undo_valid && inst->undo_opens == inst->bk_uopen
        && !song_holds_undo(&inst->song);
}
static void set_param(void *instance, const char *key, const char *val);   /* seq8_set_param.c */
/* SPI thread: a job ends without its result (refused, busy, cancelled, or
 * another bake asked). A Slicer's REMIX applied for it is taken back, so
 * nothing changed: its step restored and gone, with no Redo (the step it
 * replaced is gone too). A REMIX that is no longer the last step is left. */
/* SPI thread: while a scene job runs, the Undo room it asked for is its own
 * (cp_step lets go of room no edit holds, every block — and so of the job's
 * once it ends) */
static int bk_holds_undo_room(const seq8_instance_t *inst) {
    return inst->bk_kind == BK_SCENE && (inst->bk_state == BK_ROOM || inst->bk_state == BK_COMPUTE);
}
static void bk_fail(seq8_instance_t *inst, int state) {
    if (bk_own_step(inst)) {
        set_param(inst, "undo_restore", "1");
        inst->redo_valid = 0;
    }
    inst->bk_undone = 0;
    bk_answer(inst, inst->bk_seq, state);
}

/* SPI thread: the room for the job's Undo step. 1 in, 0 not yet, -1 refused.
 * A melodic clip: its slot's blocks; a drum clip: the drum image's, one per
 * grown lane (sized ahead to the longest); both: its long automation lanes'. */
/* A scene's: a slot per clip its step takes (undo_begin_scene_bake's order),
 * and for the drum row image a rub block per grown lane, on each side. */
static int bk_scene_undo_room(seq8_instance_t *inst, int c) {
    uint32_t need[UNDO_MAX_CLIPS] = { 0 }, ln[UNDO_MAX_CLIPS] = { 0 }, lc[UNDO_MAX_CLIPS] = { 0 };
    uint32_t cnt = 0, cap = 0;
    int mc = 0, res = 1;
    for (int t = 0; t < NUM_TRACKS; t++) {
        const seq8_track_t *tr = &inst->tracks[t];
        if (tr->pad_mode == PAD_MODE_DRUM) {
            const drum_clip_t *dc = tr->drum_clips[c];
            for (int l = 0; dc && l < DRUM_LANES; l++)
                if (dl_owned(dc, l) && dc->lane_p[l]->clip.ext) {
                    cnt++;
                    if (dc->lane_p[l]->clip.cap > cap) cap = dc->lane_p[l]->clip.cap;
                }
            if (!undo_scene_takes(inst, t, c)) continue;
        }
        const clip_t *cl = &tr->clips[c];
        need[mc] = cl->ext ? cl->cap : 0;
        pa_long_lanes(inst, t, c, &ln[mc], &lc[mc]);
        mc++;
    }
    const int u = undo_slots_room(inst, mc, need, ln, lc, 1, -1);
    if (u < 0) return -1;
    if (cnt && cap > SEQ_STEPS) {
        if (cnt > RUB_MAX) return -1;
        if (inst->rub_want_n < cnt) inst->rub_want_n = (uint16_t)cnt;
        if (inst->rub_want_cap < cap) inst->rub_want_cap = cap;
        const int drop = __atomic_load_n(&inst->ub_drop, __ATOMIC_ACQUIRE);
        for (int i = 0; i < 2; i++)
            for (uint32_t k = 0; k < cnt; k++)
                if (drop || __atomic_load_n(&inst->rub_cap[i][k], __ATOMIC_ACQUIRE) < cap) {
                    if (!cb_retry_ok(&g_memo_ub)) return -1;
                    res = 0;
                }
    }
    return u && res;
}
static int bk_undo_room(seq8_instance_t *inst, int t, int c) {
    uint32_t need = 0, ln = 0, lc = 0;
    int res = 1;
    if (inst->bk_kind == BK_SCENE) return bk_scene_undo_room(inst, c);
    pa_long_lanes(inst, t, c, &ln, &lc);
    if (inst->bk_kind == BK_MEL) {
        need = inst->tracks[t].clips[c].cap;
        return undo_slots_room(inst, 1, &need, &ln, &lc, 1, -1);
    }
    const drum_clip_t *dc = inst->tracks[t].drum_clips[c];
    uint32_t n = 0, cap = 0;
    for (int l = 0; dc && l < DRUM_LANES; l++)
        if (dl_owned(dc, l) && dc->lane_p[l]->clip.ext) { n++; if (dc->lane_p[l]->clip.cap > cap) cap = dc->lane_p[l]->clip.cap; }
    const int drop = __atomic_load_n(&inst->ub_drop, __ATOMIC_ACQUIRE);
    for (int i = 0; i < 2 && cap > SEQ_STEPS; i++)
        for (uint32_t k = 0; k < n; k++)
            if (drop || __atomic_load_n(&inst->dub_cap[i][k], __ATOMIC_ACQUIRE) < cap) {
                if (!cb_retry_ok(&g_memo_ub)) return -1;
                res = 0;
            }
    const int u = undo_slots_room(inst, 1, &need, &ln, &lc, 1, LUB_DRUM);
    return u < 0 ? -1 : (u && res);
}
/* SPI thread: lane l of the job's drum clip holds `cap` steps? 1 yes, 0 asked
 * (or the lane pool short: next block), -1 refused. */
static int bk_lane_grown(seq8_instance_t *inst, int t, int c, int l, uint32_t cap) {
    drum_clip_t *dc = inst->tracks[t].drum_clips[c];
    if (cap <= SEQ_STEPS) return 1;
    drum_lane_t *dl = dl_owned(dc, l) ? dc->lane_p[l] : dl_w(inst, dc, l);
    if (!dl) return 0;
    if (dl->clip.ext && dl->clip.cap >= cap) return 1;
    if (dl->cb_refused && inst->bk_asked) return -1;
    if ((!dl->cb_pending || dl->cb_refused) && lane_grow_request(inst, t, c, l, bk_round(cap))) inst->bk_asked = 1;
    return 0;
}
/* SPI thread: the job's source, hashed as the feeder hashed it. */
static uint64_t bk_hash_clips(const seq8_instance_t *inst);
static uint64_t bk_hash_now(const seq8_instance_t *inst) {
    uint64_t h = bk_hash_clips(inst);
    if (inst->bk_kind != BK_SCENE) return h + bkr_sets_hash(inst, inst->bk_t, inst->bk_c, inst->bk_kind);
    for (int t = 0; t < NUM_TRACKS; t++)
        if (inst->tracks[t].pad_mode != PAD_MODE_CONDUCT)
            h += bkr_sets_hash(inst, t, inst->bk_c, inst->tracks[t].pad_mode == PAD_MODE_DRUM ? BK_DCLIP : BK_MEL);
    return h;
}
static uint64_t bk_hash_clips(const seq8_instance_t *inst) {
    const int t = inst->bk_t, c = inst->bk_c;
    if (inst->bk_kind == BK_SCENE) {
        const clip_t *ms[NUM_TRACKS] = { 0 }, *cs = NULL;
        const drum_lane_t *ls[NUM_TRACKS * DRUM_LANES] = { 0 };
        uint8_t pm[NUM_TRACKS];
        int dir[NUM_TRACKS];
        const int ct = inst->conductor_track;
        for (int k = 0; k < NUM_TRACKS; k++) {
            dir[k] = bk_dir_own(inst, k, c);
            pm[k] = inst->tracks[k].pad_mode;
            if (pm[k] == PAD_MODE_DRUM) {
                const drum_clip_t *d = inst->tracks[k].drum_clips[c];
                for (int l = 0; d && l < DRUM_LANES; l++) ls[k * DRUM_LANES + l] = dl_r(d, l);
            } else if (pm[k] != PAD_MODE_CONDUCT) ms[k] = &inst->tracks[k].clips[c];
        }
        if (inst->bk_cond && ct >= 0 && ct < NUM_TRACKS) cs = &inst->tracks[ct].clips[c];
        return bk_scene_hash(inst, pm, ms, ls, cs, dir);
    }
    const int dir = bk_dir_own(inst, t, c);
    if (inst->bk_kind == BK_MEL) return bk_clip_hash(BK_H0, inst, &inst->tracks[t].clips[c], dir);
    const drum_clip_t *dc = inst->tracks[t].drum_clips[c];
    if (!dc) return 0;
    if (inst->bk_kind == BK_LANE) return bk_lane_hash(BK_H0, inst, dl_r(dc, inst->bk_lane), t, inst->bk_lane, dir);
    uint64_t h = BK_H0;
    for (int l = 0; l < DRUM_LANES; l++) h = bk_lane_hash(h, inst, dl_r(dc, l), t, l, dir);
    return h;
}

/* SPI thread: a scene's Slicer clip with REMIX on and notes (its REMIX is
 * applied first, as the inline bake's) */
static int bk_scene_rmx(const seq8_instance_t *inst, int c) {
    for (int t = 0; t < NUM_TRACKS; t++)
        if (inst->tracks[t].pad_mode == PAD_MODE_SLICER && inst->tracks[t].clips[c].pfx_params.rmx_on
            && inst->tracks[t].clips[c].note_count) return 1;
    return 0;
}
/* SPI thread: grow each of a scene's melodic clips as far as its bake reaches.
 * 1 all in, 0 asked, -1 refused. bk_asked: a bit per track asked. */
static int bk_scene_grow(seq8_instance_t *inst, int c) {
    int res = 1;
    for (int t = 0; t < NUM_TRACKS; t++) {
        const uint32_t n = bk_scene_reach(inst, t, c, inst->bk_loops, inst->bk_cond);
        clip_t *cl = &inst->tracks[t].clips[c];
        if (!n || (!cl->ext && n <= SEQ_STEPS)) continue;
        const uint32_t want = bk_round(n > cl->cap ? n : cl->cap);
        if (cl->cap >= want) continue;
        if (inst->cb_refused[t][c] && ((inst->bk_asked >> t) & 1u)) return -1;
        if ((!inst->cb_pending[t][c] || inst->cb_refused[t][c]) && clip_grow_request(inst, t, c, want))
            inst->bk_asked |= (uint8_t)(1u << t);
        res = 0;
    }
    return res;
}
/* SPI thread: a scene's result written — the drum row's lanes grown as far
 * as each track's result first (0 not yet, -1 refused), then its step. */
static int bk_scene_apply(seq8_instance_t *inst, bk_res_t *r) {
    const int c = inst->bk_c, sa = inst->bk_cond;
    int wait = 0, t;
    for (t = 0; t < NUM_TRACKS; t++) {
        if (!((r->smask >> t) & 1u)) continue;
        if (inst->tracks[t].pad_mode == PAD_MODE_DRUM) {
            for (int l = 0; l < DRUM_LANES; l++) {
                if (!((r->sr[t].lmask >> l) & 1u)) continue;
                const int g = bk_lane_grown(inst, t, c, l, r->sr[t].new_length);
                if (g < 0) { bk_fail(inst, BK_REFUSED); return 1; }
                if (!g) wait = 1;
            }
        }
    }
    for (t = 0; t < NUM_TRACKS; t++)
        if (bk_scene_reach(inst, t, c, inst->bk_loops, sa) > inst->tracks[t].clips[c].cap) {
            /* a clip lengthened since its room was made (its bake would be
             * cut at its storage): grown again, then baked again */
            inst->bk_asked = 0;
            if (++inst->bk_tries >= BK_TRIES) bk_fail(inst, BK_BUSY);
            else __atomic_store_n(&inst->bk_state, (int8_t)BK_ROOM, __ATOMIC_RELEASE);
            return 1;
        }
    if (wait) return 0;
    const int u = bk_undo_room(inst, 0, c);
    if (u == 0) return 0;
    if (u < 0) { bk_fail(inst, BK_REFUSED); return 1; }
    if (bk_hash_now(inst) != r->hash) {
        if (++inst->bk_tries >= BK_TRIES) bk_fail(inst, BK_BUSY);
        return 1;
    }
    int au_fold[NUM_TRACKS];
    const uint8_t au_kept = bake_scene_au_fold(inst, c, sa, au_fold);
    if (!bk_own_step(inst)) undo_begin_scene_bake(inst, c);
    else {
        /* the REMIX's step is the bake's: every clip in it taken again, as
         * baked from (an edit that opened no step of its own since is kept,
         * a drum lane grown since too) — but a Slicer's whose REMIX the job
         * applied, which Undo puts back as before the REMIX */
        uint8_t in = 0;
        for (int k = 0; k < (int)inst->undo_clip_count; k++) {
            t = inst->undo_clip_tracks[k];
            in |= (uint8_t)(1u << t);
            if (!((inst->bk_rmx >> t) & 1u)) undo_take_clip(inst, k, t, c);
        }
        for (t = 0; t < NUM_TRACKS; t++)                 /* (a drum clip automated since) */
            if (!((in >> t) & 1u) && undo_scene_takes(inst, t, c) && inst->undo_clip_count < UNDO_MAX_CLIPS)
                undo_take_clip(inst, inst->undo_clip_count++, t, c);
        drum_row_snap(inst, c, &inst->drum_row_undo_lanes[0]);
    }
    inst->undo_locked = 1;
    for (t = 0; t < NUM_TRACKS; t++) {
        if ((r->smask >> t) & 1u) {
            bkr_sets_drop(inst, t, c, inst->tracks[t].pad_mode == PAD_MODE_DRUM ? BK_DCLIP : BK_MEL);
            if (inst->tracks[t].pad_mode == PAD_MODE_DRUM) bake_drum_clip_write(inst, t, c, &r->sr[t], 1);
            else bake_clip_write(inst, t, c, &r->sr[t]);
        }
        bake_scene_au_write(inst, t, c, sa, au_fold);
    }
    inst->undo_locked = 0;
    bake_scene_finish(inst, c, sa, au_kept);
    inst->note_epoch++;                                  /* (the row's notes changed under the note index, while it may play) */
    inst->bk_undone = 0;
    rui_content(inst);
    bk_answer(inst, inst->bk_seq, BK_DONE);
    return 1;
}

/* SPI thread: a result handed over for this job — written (1), kept for room
 * still coming (0), or done with (the state says how). */
static int bk_apply(seq8_instance_t *inst, bk_res_t *r) {
    const int t = inst->bk_t, c = inst->bk_c;
    if (r->fail) { bk_fail(inst, r->over ? BK_MANY : BK_REFUSED); return 1; }
    if ((inst->bk_kind == BK_MEL && !inst->bk_print && inst->tracks[t].pad_mode == PAD_MODE_SLICER
         && inst->tracks[t].clips[c].pfx_params.rmx_on)
        || (inst->bk_kind == BK_SCENE && bk_scene_rmx(inst, c))) {
        /* its REMIX taken back meanwhile (Undo): applied again first */
        inst->bk_undone = 0;
        if (++inst->bk_tries >= BK_TRIES) bk_fail(inst, BK_BUSY);
        else __atomic_store_n(&inst->bk_state, (int8_t)BK_ROOM, __ATOMIC_RELEASE);
        return 1;
    }
    if (inst->bk_print == 2) {                           /* a live take: grown to hold it, length and notes */
        const int g = lp_grown(inst, r);
        if (g < 0) { inst->print_err = g == -2 ? PRINT_ERR_TOO_MANY : PRINT_ERR_MEMORY; bk_fail(inst, BK_REFUSED); return 1; }
        if (!g) return 0;
    }
    if (r->span) {                                       /* a region's copy: the region as it was, and grown to the result */
        bkr_aim(inst, t, c);
        if (inst->bk_span != r->span || inst->bk_from != r->from || inst->bk_at != r->at) {   /* (moved: baked again; gone: nothing to bake) */
            inst->bk_asked = 0;
            if (!inst->bk_span || ++inst->bk_tries >= BK_TRIES) bk_fail(inst, BK_BUSY);
            return 1;
        }
        const int g = bkr_grown(inst, r);
        if (g < 0) { bk_fail(inst, BK_REFUSED); return 1; }
        if (!g) return 0;
    }
    if (inst->bk_kind == BK_DCLIP && !r->span) {         /* the lanes it hits, grown as far */
        int wait = 0;
        for (int l = 0; l < DRUM_LANES; l++) {
            if (!((r->r.lmask >> l) & 1u)) continue;
            const int g = bk_lane_grown(inst, t, c, l, r->r.new_length);
            if (g < 0) { bk_fail(inst, BK_REFUSED); return 1; }
            if (!g) wait = 1;
        }
        if (wait) return 0;
    }
    if (inst->bk_kind == BK_SCENE) return bk_scene_apply(inst, r);
    if ((inst->bk_kind == BK_MEL || inst->bk_kind == BK_LANE) && inst->bk_print != 2 && !r->span) {
        /* the clip (lane) lengthened since its room was made, so its bake is
         * cut at bk_cap: grown again, then baked again (a live print's take
         * is what played: its length is its own) */
        const clip_t *cl = inst->bk_kind == BK_MEL ? &inst->tracks[t].clips[c]
                         : &dl_r(inst->tracks[t].drum_clips[c], inst->bk_lane)->clip;
        const uint32_t n = bk_reach(cl, inst->bk_loops, bk_dir_pass(inst, t, c));
        if (n > inst->bk_cap) {
            inst->bk_cap = bk_round(n > cl->cap ? n : cl->cap);
            inst->bk_asked = 0;
            if (++inst->bk_tries >= BK_TRIES) bk_fail(inst, BK_BUSY);
            else __atomic_store_n(&inst->bk_state, (int8_t)BK_ROOM, __ATOMIC_RELEASE);
            return 1;
        }
    }
    const int u = bk_undo_room(inst, t, c);
    if (u == 0) return 0;
    if (u < 0) { bk_fail(inst, BK_REFUSED); return 1; }
    /* a live take replaces whatever the clip is by now (lp_grown made it fit) */
    if (inst->bk_print != 2 && bk_hash_now(inst) != r->hash) {
        if (++inst->bk_tries >= BK_TRIES) bk_fail(inst, BK_BUSY);   /* else baked again */
        return 1;
    }
    if (inst->bk_kind == BK_MEL) {
        if (!bk_own_step(inst)) undo_begin_single(inst, t, c);   /* (else the REMIX's step is the bake's) */
        if (r->span) bkr_write(inst, r);
        else { bkr_sets_drop(inst, t, c, BK_MEL); bake_clip_write(inst, t, c, &r->r); }   /* (its effects' automation is in the notes; the step has it) */
    } else {
        undo_begin_drum_clip(inst, t, c);
        if (!r->span) bkr_sets_drop(inst, t, c, inst->bk_kind);
        if (r->span) bkr_write(inst, r);
        else if (inst->bk_kind == BK_LANE) bake_drum_lane_write(inst, t, c, inst->bk_lane, &r->r);
        else bake_drum_clip_write(inst, t, c, &r->r, !inst->bk_print);   /* (a print resets each lane's Gate) */
    }
    inst->note_epoch_t[t]++;                             /* (its notes changed under the note index, while it may play) */
    inst->bk_undone = 0;
    rui_content(inst);                                   /* (the browser editor re-reads: the write lands after its pull) */
    bk_answer(inst, inst->bk_seq, BK_DONE);
    return 1;
}

/* SPI thread, once a block. */
static void bk_step(seq8_instance_t *inst) {
    const int t = inst->bk_t, c = inst->bk_c;
    bk_res_t *r = (bk_res_t *)__atomic_load_n(&inst->bk_res, __ATOMIC_ACQUIRE);
    if (r && !__atomic_load_n(&inst->bk_free, __ATOMIC_ACQUIRE)) {
        const int mine = inst->bk_state == BK_COMPUTE && r->seq == inst->bk_seq && r->kind == inst->bk_kind
                      && r->t == t && r->c == c && r->lane == inst->bk_lane
                      && r->loops == inst->bk_loops && r->wrap == inst->bk_wrap && r->cap == inst->bk_cap
                      && r->cond == inst->bk_cond && r->print == inst->bk_print
                      && r->span == inst->bk_span && r->from == inst->bk_from && r->at == inst->bk_at;
        if (r->print) {                                  /* a print: the host's turn (offline), or the take's (live) */
            const int k = r->print == 2 ? lp_step(inst, r, mine) : bp_step(inst, r, mine);
            if (!k) return;                              /* kept: the host or the feeder has it */
            if (k == 2 && !bk_apply(inst, r)) return;
        } else if (mine && !bk_apply(inst, r)) return;   /* kept until its room is in */
        __atomic_store_n(&inst->bk_res, NULL, __ATOMIC_RELEASE);
        __atomic_store_n(&inst->bk_free, r, __ATOMIC_RELEASE);   /* the feeder frees it */
        return;
    }
    if (inst->bk_state != BK_ROOM) return;
    seq8_track_t *tr = &inst->tracks[t];
    if (inst->bk_kind == BK_MEL) {
        clip_t *cl = &tr->clips[c];
        if (cl->cap < inst->bk_cap) {                    /* grown as far as the result */
            if (inst->cb_refused[t][c] && inst->bk_asked) { bk_answer(inst, inst->bk_seq, BK_REFUSED); return; }
            if ((!inst->cb_pending[t][c] || inst->cb_refused[t][c]) && clip_grow_request(inst, t, c, inst->bk_cap))
                inst->bk_asked = 1;
            return;
        }
    } else if (inst->bk_kind == BK_LANE) {
        const int g = bk_lane_grown(inst, t, c, inst->bk_lane, inst->bk_cap);
        if (g < 0) { bk_answer(inst, inst->bk_seq, BK_REFUSED); return; }
        if (!g) return;
    } else if (inst->bk_kind == BK_SCENE) {
        const int g = bk_scene_grow(inst, c);
        if (g < 0) { bk_fail(inst, BK_REFUSED); return; }
        if (!g) return;
    }
    {
        const int u = bk_undo_room(inst, t, c);
        if (u < 0) { bk_fail(inst, BK_REFUSED); return; }
        if (!u) return;
    }
    /* a scene: each Slicer's REMIX applied first, under the bake's step */
    if (inst->bk_kind == BK_SCENE && bk_scene_rmx(inst, c)) {
        undo_begin_scene_bake(inst, c);
        inst->bk_undone = 1; inst->bk_uopen = inst->undo_opens; inst->bk_rmx = 0;
        rui_content(inst);
        for (int k = 0; k < NUM_TRACKS; k++) {
            seq8_track_t *x = &inst->tracks[k];
            if (x->pad_mode != PAD_MODE_SLICER || !x->clips[c].pfx_params.rmx_on || !x->clips[c].note_count) continue;
            inst->bk_rmx |= (uint8_t)(1u << k);
            if (!rmx_slicer_apply(inst, k, c)) { clip_build_steps_from_notes(&x->clips[c]); inst->state_dirty = 1; }
        }
    }
    /* REMIX on a Slicer first, as the inline bake: its step taken now (a
     * print takes the clip as it plays into the module) */
    if (inst->bk_kind == BK_MEL && !inst->bk_print && tr->pad_mode == PAD_MODE_SLICER && tr->clips[c].pfx_params.rmx_on) {
        undo_begin_single(inst, t, c);
        inst->bk_undone = 1; inst->bk_uopen = inst->undo_opens;
        rui_content(inst);
        if (!rmx_slicer_apply(inst, t, c)) {
            clip_build_steps_from_notes(&tr->clips[c]); inst->state_dirty = 1;
            bk_answer(inst, inst->bk_seq, BK_DONE);
            return;
        }
    }
    __atomic_store_n(&inst->bk_state, (int8_t)BK_COMPUTE, __ATOMIC_RELEASE);
}

/* ==== The export render ==================================================
 * The Ableton export and Export to MIDI take each clip's notes as it plays
 * (NOTE FX, HARMZ, MIDI delay, SEQ ARP; with Apply Conductor its fold) from a
 * file the engine writes per clip. A render — a grown clip's whole — takes
 * heap room and file I/O, so it never runs on the SPI thread:
 *   export_render "<seq> <cond> <tmask> <cmask>" (SPI): the clips asked (the
 *     rows in cmask of each track in tmask) posted to the feeder;
 *   the feeder copies each (bk_clip_snap / bk_lane_snap; the Conductor's clip
 *     too when it folds), hashes the copy, renders it to
 *     EXPORT_RENDER_DIR/t<T>c<C>.txt and keeps its header;
 *   the SPI thread checks one rendered clip a block: still as copied, or it
 *     is rendered again (BK_TRIES rounds, then busy);
 *   export_ready answers "<seq> <state>" (0 working, 1 done, -1 no room, -2
 *   busy); tN_cC_export_hdr "<span> <notes> <span>" (notes -1: not written).
 * Nothing in the project changes. */
#define EXPORT_RENDER_DIR SEQ8_DBX_DIR "/davebox-exports/render"

static void ex_render_path(char *b, size_t n, int t, int c) {
    snprintf(b, n, EXPORT_RENDER_DIR "/t%dc%d.txt", t, c);
}

/* What a clip's render reads: the track's type, the clip or every lane, and
 * when it folds, the Conductor's clip with its responder settings. The feeder
 * hashes its copies, the SPI thread the live ones. */
static uint64_t ex_hash(const seq8_instance_t *inst, int t, uint8_t pm, const clip_t *mel,
                        const drum_lane_t *const *lanes, const clip_t *cc, int dir) {
    uint64_t h = bk_mix(BK_H0, &pm, 1);
    if (mel) h = bk_clip_hash(h, inst, mel, dir);
    for (int l = 0; lanes && l < DRUM_LANES; l++) h = bk_lane_hash(h, inst, lanes[l], t, l, dir);
    if (cc) {
        h = bk_mix(h, &inst->conductor_track, sizeof inst->conductor_track);
        h = bk_clip_hash(h, inst, cc, -1);             /* (a Conductor's lanes never play) */
        h = bk_mix(h, cc->cond_resp, (size_t)((const uint8_t *)&cc->cond_lock - (const uint8_t *)cc->cond_resp) + 1);
    }
    return h;
}
/* a melodic clip's render folds against the Conductor's clip in its row */
static int ex_folds(const seq8_instance_t *inst, int t, int cond, uint8_t pm) {
    const int ct = inst->conductor_track;
    return cond && pm != PAD_MODE_DRUM && ct >= 0 && ct < NUM_TRACKS && t != ct;
}
/* SPI thread: the live clip's hash, as ex_render_one hashed its copy */
static uint64_t ex_hash_live(const seq8_instance_t *inst, int t, int c, int cond) {
    const uint8_t pm = inst->tracks[t].pad_mode;
    const int dir = bk_dir_own(inst, t, c);
    const uint64_t sh = bkr_sets_hash(inst, t, c, pm == PAD_MODE_DRUM ? BK_DCLIP : BK_MEL);
    if (pm == PAD_MODE_DRUM) {
        const drum_clip_t *dc = inst->tracks[t].drum_clips[c];
        const drum_lane_t *ls[DRUM_LANES];
        if (!dc) return 0;
        for (int l = 0; l < DRUM_LANES; l++) ls[l] = dl_r(dc, l);
        return ex_hash(inst, t, pm, NULL, ls, NULL, dir) + sh;
    }
    return ex_hash(inst, t, pm, &inst->tracks[t].clips[c], NULL,
                   ex_folds(inst, t, cond, pm) ? &inst->tracks[inst->conductor_track].clips[c] : NULL, dir) + sh;
}

/* FEEDER: a drum clip's lanes (copies), every one on its own MIDI note,
 * tiled over the clip's length: the LCM of the lanes' cycles (at most
 * EXPORT_DRUM_MAX_TICKS, kept a whole number of the longest), straight to f.
 * `sets`: clip c's automation of its own effects. Returns the notes written. */
static int ex_render_drum(seq8_instance_t *inst, int t, int c, drum_lane_t *const *ls, const bkr_sets_t *sets, FILE *f, uint32_t *span_out) {
    uint64_t span64 = 0;
    uint32_t max_lt = 0, span;
    int lane, any = 0, n = 0;
    *span_out = 0;
    for (lane = 0; lane < DRUM_LANES; lane++) {
        const clip_t *lc = &ls[lane]->clip;
        if (lc->note_count == 0) continue;
        const uint16_t ltps = lc->ticks_per_step ? lc->ticks_per_step : (uint16_t)TICKS_PER_STEP;
        const uint32_t lt = (uint32_t)lc->length * ltps;
        if (lt == 0) continue;
        any = 1;
        if (lt > max_lt) max_lt = lt;
        if (span64 == 0) span64 = lt;
        else {
            const uint32_t g = u32_gcd((uint32_t)span64, lt);
            span64 = (span64 / g) * (uint64_t)lt;
            if (span64 > EXPORT_DRUM_MAX_TICKS) span64 = EXPORT_DRUM_MAX_TICKS;
        }
    }
    if (!any) return 0;
    span = (uint32_t)span64;
    if (span > EXPORT_DRUM_MAX_TICKS && max_lt > 0) span = (EXPORT_DRUM_MAX_TICKS / max_lt) * max_lt;
    if (span < max_lt) span = max_lt;                     /* at least one whole longest cycle */
    span = bka_export_span(inst, t, sets, span, EXPORT_DRUM_MAX_TICKS);   /* (its Direction lane whole as well) */
    *span_out = span;
    for (lane = 0; lane < DRUM_LANES; lane++) {
        const clip_t *lc = &ls[lane]->clip;
        if (lc->note_count == 0) continue;
        const uint16_t ltps = lc->ticks_per_step ? lc->ticks_per_step : (uint16_t)TICKS_PER_STEP;
        const uint32_t lct = (uint32_t)lc->length * ltps;
        if (lct == 0) continue;
        if (bka_any(sets)) {
            n += bka_export_lane(inst, t, c, lane, ls[lane], sets, f, span);
            if (g_bake_fail) return 0;
            continue;
        }
        /* enough cycles to fill the span, so Iter trig conditions resolve
         * across them (as bake_drum_clip's lane_loops) */
        int lane_loops = (int)(span / lct);
        uint32_t lt = 0;
        if (lane_loops < 1) lane_loops = 1;
        n += render_drum_lane_nd(inst, t, 0, lane, lane_loops, NULL, 0, &lt, ls[lane], f, span);
        if (g_bake_fail) return 0;
    }
    return n;
}

/* FEEDER: one clip's render into its file, and its header. 0 = no room. */
static int ex_render_one(seq8_instance_t *inst, int t, int c, int cond) {
    seq8_track_t *tr = &inst->tracks[t];
    const uint8_t pm = __atomic_load_n(&tr->pad_mode, __ATOMIC_RELAXED);
    char path[256];
    uint32_t span = 0;
    bkr_sets_t sets = { 0 };
    uint64_t sh = 0;
    int n = 0, ok = 1;
    FILE *f;
    inst->ex_hdr[t][c].span = 0; inst->ex_hdr[t][c].n = 0; inst->ex_hdr[t][c].hash = 0;
    ex_render_path(path, sizeof path, t, c);
    g_bake_fail = 0;
    if (pm == PAD_MODE_DRUM) {
        const drum_clip_t *dc = __atomic_load_n(&tr->drum_clips[c], __ATOMIC_ACQUIRE);
        drum_lane_t *ls[DRUM_LANES] = { 0 };
        int l, any = 0;
        if (!dc) return 1;
        for (l = 0; l < DRUM_LANES; l++) if (!(ls[l] = bk_lane_snap(dc, l))) ok = 0;
        if (ok) bk_lanes_own(inst, t, c, ls);
        if (ok && !bkr_sets_snap(inst, t, c, BK_DCLIP, &sets, &sh)) ok = 0;
        if (ok) {
            inst->ex_hdr[t][c].hash = ex_hash(inst, t, pm, NULL, (const drum_lane_t *const *)ls, NULL, -1) + sh;
            for (l = 0; l < DRUM_LANES; l++) if (ls[l]->clip.note_count) any = 1;
            if (any) {
                if ((f = fopen(path, "w"))) {
                    g_bake_off = 1;
                    n = ex_render_drum(inst, t, c, ls, &sets, f, &span);
                    g_bake_off = 0;
                    if (fclose(f) != 0) n = -1;
                } else n = -1;
            }
        }
        for (l = 0; l < DRUM_LANES; l++) free(ls[l]);
    } else {
        const int fold = ex_folds(inst, t, cond, pm);
        clip_t *s = bk_clip_snap(&tr->clips[c]), *cs = NULL;
        if (!s) return 0;
        if (fold && !(cs = bk_clip_snap(&inst->tracks[inst->conductor_track].clips[c]))) { free(s); return 0; }
        bk_clip_own(inst, t, c, s);
        if (!bkr_sets_snap(inst, t, c, BK_MEL, &sets, &sh)) { free(s); free(cs); return 0; }
        inst->ex_hdr[t][c].hash = ex_hash(inst, t, pm, s, NULL, cs, -1) + sh;
        if (s->note_count) {
            /* as it plays: randomness -> 8 distinct cycles (NOTE FX Pitch
             * Random, a Rnd/RnO arp, the delay's feedback Pitch Random); a
             * delay -> every cycle wrapped (echoes at their steady state) */
            const clip_pfx_params_t *cp = &s->pfx_params;
            const int dly = cp->delay_level > 0;
            const int rnd = cp->note_random > 0 || cp->seq_arp_style == 8 || cp->seq_arp_style == 9
                            || (cp->fb_note_random > 0 && dly);
            const int loops = rnd ? 8 : 1;
            uint32_t cyc = 0;
            if ((f = fopen(path, "w"))) {
                g_bake_off = 1; g_bake_cond_src = cs;
                n = bka_any(&sets) ? bka_export_mel(inst, t, c, fold, s, &sets, f, &span)
                                   : render_melodic_clip(inst, t, c, loops, dly ? 0 : loops, NULL, 0, &span, &cyc, fold, f, s);
                g_bake_off = 0; g_bake_cond_src = NULL;
                if (fclose(f) != 0) n = -1;
            } else n = -1;
        }
        free(s); free(cs);
    }
    bkr_sets_free(&sets);
    if (g_bake_fail) { g_bake_fail = 0; ok = 0; }
    if (!ok) return 0;
    inst->ex_hdr[t][c].span = span;
    inst->ex_hdr[t][c].n = n;
    return 1;
}

/* FEEDER: the clips posted, rendered; back to the SPI thread. Asked again
 * meanwhile: back at once (the SPI thread posts the new one). */
static void ex_service(seq8_instance_t *inst) {
    if (__atomic_load_n(&inst->ex_turn, __ATOMIC_ACQUIRE) != 1) return;
    au_mkdirs(EXPORT_RENDER_DIR);
    for (int t = 0; t < NUM_TRACKS; t++)
        for (int c = 0; c < NUM_CLIPS; c++) {
            if (!((inst->ex_redo[t] >> c) & 1u)) continue;
            if (__atomic_load_n(&inst->ex_pend, __ATOMIC_ACQUIRE)) goto back;
            if (!ex_render_one(inst, t, c, inst->ex_job_cond)) { inst->ex_nomem = 1; goto back; }
        }
back:
    __atomic_store_n(&inst->ex_turn, 2, __ATOMIC_RELEASE);
}

/* SPI thread: post the clips in ex_redo (all: every one asked) */
static void ex_post(seq8_instance_t *inst, int all) {
    if (all)
        for (int t = 0; t < NUM_TRACKS; t++) inst->ex_redo[t] = ((inst->ex_tmask >> t) & 1u) ? inst->ex_cmask : 0;
    inst->ex_job_seq = inst->ex_seq;
    inst->ex_job_cond = inst->ex_cond;
    inst->ex_nomem = 0;
    inst->ex_cur = 0;
    __atomic_store_n(&inst->ex_pend, 0, __ATOMIC_RELAXED);
    __atomic_store_n(&inst->ex_turn, 1, __ATOMIC_RELEASE);
}

/* SPI thread (export_render): a render asked. One the feeder still works on
 * is dropped: it comes back at once, and this one is posted then. */
static void ex_request(seq8_instance_t *inst, uint32_t seq, int cond, unsigned tmask, unsigned cmask) {
    inst->ex_seq = seq;
    inst->ex_cond = cond ? 1 : 0;
    inst->ex_tmask = (uint8_t)tmask;
    inst->ex_cmask = (uint16_t)cmask;
    inst->ex_ans = 0;
    inst->ex_tries = 0;
    if (__atomic_load_n(&inst->ex_turn, __ATOMIC_ACQUIRE) == 1) __atomic_store_n(&inst->ex_pend, 1, __ATOMIC_RELEASE);
    else ex_post(inst, 1);
}

/* SPI thread, once a block: a render back from the feeder checked, one clip
 * a block; changed ones rendered again. */
static void ex_step(seq8_instance_t *inst) {
    if (__atomic_load_n(&inst->ex_turn, __ATOMIC_ACQUIRE) != 2) return;
    if (__atomic_load_n(&inst->ex_pend, __ATOMIC_RELAXED)) { ex_post(inst, 1); return; }   /* asked again meanwhile */
    if (inst->ex_nomem) { inst->ex_ans = -1; __atomic_store_n(&inst->ex_turn, 0, __ATOMIC_RELEASE); return; }
    while (inst->ex_cur < NUM_TRACKS * NUM_CLIPS) {
        const int t = inst->ex_cur / NUM_CLIPS, c = inst->ex_cur % NUM_CLIPS;
        const uint16_t b = (uint16_t)(1u << c);
        inst->ex_cur++;
        if (!(inst->ex_redo[t] & b)) continue;
        if (inst->ex_hdr[t][c].n <= 0) { inst->ex_redo[t] &= (uint16_t)~b; continue; }   /* nothing written: nothing to check */
        if (ex_hash_live(inst, t, c, inst->ex_job_cond) == inst->ex_hdr[t][c].hash) inst->ex_redo[t] &= (uint16_t)~b;
        return;                                           /* one clip a block */
    }
    {
        int any = 0;
        for (int t = 0; t < NUM_TRACKS; t++) if (inst->ex_redo[t]) any = 1;
        if (!any) { inst->ex_ans = 1; __atomic_store_n(&inst->ex_turn, 0, __ATOMIC_RELEASE); return; }
    }
    if (++inst->ex_tries >= BK_TRIES) { inst->ex_ans = -2; __atomic_store_n(&inst->ex_turn, 0, __ATOMIC_RELEASE); return; }
    ex_post(inst, 0);                                     /* the changed ones again */
}
