/* tests/test_song_combine_fuzz.c — Combine, random songs (fixed seeds): two
 * melodic tracks, two Session clips each (step size, length, loop start,
 * direction, Audio style, quantize, notes off the grid, an Iter, a ratchet,
 * NOTE FX — octave, offset, velocity, gate, Len, a harmony and octaver — and
 * a cc lane), placed as two to four song-wide regions (each a random set of
 * tracks, lengths on the beat, gaps between some, some made unique). The song
 * plays, two of its regions are combined (either order), it plays again, and
 * must sound the same: note-ons and note-offs exact, cc lanes within a step
 * (unroll_fuzz.h). FUZZFX=1 adds echoes, 2 arpeggios, 3 both (an echo is
 * timed in samples, so one landing within a tick of its tick is counted).
 * A linked region carrying its clip straight on across the combined span's
 * edge (the same Session slot, end to start) is never launched again there
 * live: the combined region goes on across it unlaunched too (song_rg_t.cin /
 * cout) and must sound the same — those songs are counted, and fail like any.
 * FUZZAT=1 adds pad pressure, FUZZNOREST=1 cc targets with no resting value.
 * FUZZDRUM=1: track 2 a drum track (lanes of their own geometry, Iter,
 * ratchet, gate, velocity; the second clip some of the first's notes on other
 * lanes; FUZZDRUM=2 also other notes on some of the first's lanes): a unit
 * of the suite of its own (test_song_combine_fuzz_drum.c).
 * Every unit also holds the song's LIVE play to leave no note sounding once
 * its stop has run (sn_stuck, unroll_fuzz.h): a lost note-off, a stuck note
 * on the user's synth — and the combined song's play the same. */
#include "unroll_fuzz.h"
#ifndef FUZZ_AT                            /* the suite's other two runs set these (test_song_combine_fuzz_at.c, _norest.c) */
#define FUZZ_AT 0
#endif
#ifndef FUZZ_NOREST
#define FUZZ_NOREST 0
#endif
#ifndef FUZZ_DRUM
#define FUZZ_DRUM 0
#endif
#ifndef FUZZ_FX
#define FUZZ_FX 0
#endif
#ifndef FUZZ_RECOMB
#define FUZZ_RECOMB 0
#endif

static long g_total, g_jitter, g_edge, g_loaded;
static int g_fail[512], g_failn, g_recomb;
static long g_recombined;
static uint8_t g_live_end[16][128];   /* what the live play had sounding at its end (sn_held) */
static int g_stuck, g_stuck_comb;   /* songs whose live play, and whose combined song's play, left a note sounding (sn_stuck): suite rules, at 0 */

static int g_fx, g_at, g_norest, g_drum;
/* note-ons AND note-offs (pitch, tick), exact. FUZZFX: an echo is timed in
 * samples, a note in ticks, so the two plays may put one event on
 * neighbouring ticks — only that is forgiven (tie()): the same event (pitch,
 * on or off, velocity), its ticks one apart, and where it went out in the two
 * plays less than a tick's samples apart, but for the block it goes out in
 * (128 frames): the one rounding a tick-stored copy of a sample-timed event
 * makes. */
static int tie(const ev_t *x, const ev_t *y) {
    const double spt = 44100.0 * 60.0 / (120.0 * 96.0);   /* samples a tick (the fuzz plays at 120) */
    const double ds = ((double)x->blk - (double)y->blk) * 128.0;
    return (ds < 0 ? -ds : ds) < spt + 128.0;
}
/* FUZZAUDIBLE (a measure, not a suite rule): compare what a synth would
 * SOUND. Each play becomes notes per pitch: an on starts one (ending one
 * still sounding: a re-attack), an off ends the sounding one, an off with
 * nothing sounding is silent. Notes match on pitch and velocity, start and
 * end each within a tick. */
typedef struct { uint32_t s, e; uint8_t p, v, used; } an_t;
static int an_build(const ev_t *E, int n, an_t *N) {
    static int open_[128]; int nn = 0;
    for (int k = 0; k < 128; k++) open_[k] = -1;
    for (int i = 0; i < n; i++) {
        const ev_t *x = &E[i];
        if (x->kind == 0) {
            if (open_[x->a] >= 0) N[open_[x->a]].e = x->tick;
            N[nn] = (an_t){ x->tick, 0xFFFFFFFFu, x->a, x->b, 0 }; open_[x->a] = nn++;
        } else if (x->kind == 3 && open_[x->a] >= 0) { N[open_[x->a]].e = x->tick; open_[x->a] = -1; }
    }
    return nn;
}
static uint32_t ad(uint32_t a, uint32_t b) { return a > b ? a - b : b - a; }
static int cmp_audible(int verbose) {
    static ev_t A[EV_MAX], B[EV_MAX]; static an_t NA[EV_MAX], NB[EV_MAX]; int an = 0, bn = 0, bad = 0;
    for (int i = 0; i < g_an; i++) if (g_a[i].kind == 0 || g_a[i].kind == 3) A[an++] = g_a[i];
    for (int i = 0; i < g_bn; i++) if (g_b[i].kind == 0 || g_b[i].kind == 3) B[bn++] = g_b[i];
    qsort(A, an, sizeof *A, evcmp); qsort(B, bn, sizeof *B, evcmp);
    const int na = an_build(A, an, NA), nb = an_build(B, bn, NB);
    for (int i = 0; i < na; i++) {
        int k = -1;
        for (int j = 0; j < nb && k < 0; j++)
            if (!NB[j].used && NB[j].p == NA[i].p && NB[j].v == NA[i].v && ad(NB[j].s, NA[i].s) <= 1 && ad(NB[j].e, NA[i].e) <= 1) k = j;
        if (k >= 0) { NB[k].used = 1; NA[i].used = 1; }
    }
    for (int i = 0; i < na; i++) if (!NA[i].used) { bad++; if (verbose && bad <= 20) printf("    heard only before: %u v%u %u..%u\n", NA[i].p, NA[i].v, NA[i].s, NA[i].e); }
    for (int j = 0; j < nb; j++) if (!NB[j].used) { bad++; if (verbose && bad <= 20) printf("    heard only combined: %u v%u %u..%u\n", NB[j].p, NB[j].v, NB[j].s, NB[j].e); }
    return bad;
}
static int cmp_live(int verbose) {
    if (getenv("FUZZAUDIBLE")) return cmp_audible(verbose);
    static ev_t A[EV_MAX], B[EV_MAX]; int an = 0, bn = 0, bad = 0;
    for (int i = 0; i < g_an; i++) if (g_a[i].kind == 0 || g_a[i].kind == 3) A[an++] = g_a[i];
    for (int i = 0; i < g_bn; i++) if (g_b[i].kind == 0 || g_b[i].kind == 3) B[bn++] = g_b[i];
    qsort(A, an, sizeof *A, evcmp); qsort(B, bn, sizeof *B, evcmp);
    int i = 0, j = 0;
    for (;;) {
        while (i < an && (A[i].kind & 8)) i++;             /* (accounted for) */
        while (j < bn && (B[j].kind & 8)) j++;
        if (i >= an && j >= bn) break;
        const int c = i >= an ? 1 : j >= bn ? -1 : evcmp(&A[i], &B[j]);
        if (c == 0) { i++; j++; continue; }
        /* FUZZFX: an echo a tick from where the other play has it */
        ev_t *x = c > 0 ? &B[j] : &A[i], *Y = c > 0 ? A : B;
        const int yn = c > 0 ? an : bn, y0 = c > 0 ? i : j;
        if (g_fx && !getenv("FUZZNOTIE")) {   /* (FUZZNOTIE: no tie forgiven, to count what it forgives) */
            int k = -1;
            for (int q = y0; q < yn && Y[q].tick <= x->tick + 1 && k < 0; q++)
                if (Y[q].kind < 8 && Y[q].a == x->a && Y[q].kind == x->kind && (x->kind || Y[q].b == x->b) && Y[q].tick + 1 >= x->tick && tie(x, &Y[q])) k = q;
            if (k >= 0) {
                Y[k].kind |= 8;
                g_jitter++;
                if (c > 0) j++; else i++;
                continue;
            }
        }
        bad++;
        if (verbose && bad <= 30)
            printf("    only %s: %s %u v%u @%u (step %u+%u)\n", c < 0 ? "before" : "combined", x->kind ? "off" : "on",
                   x->a, x->b, x->tick, x->tick / 24, x->tick % 24);
        if (c < 0) i++; else j++;
    }
    return bad;
}
/* play(), then what its stop dropped settled: it empties the queues (an echo
 * still queued would sound at the next play's start), note-offs a long note
 * still had queued with them, so the pitches they would have ended still
 * count as sounding — and the next play's note-ons of those pitches would not
 * go out (playback never strikes a sounding pitch again). */
static void fplay(hx_t *h, uint32_t end, ev_t *out, int *n) {
    seq8_instance_t *I = (seq8_instance_t *)h->inst;
    play(h, end, out, n);
    for (int t = 0; t < NUM_TRACKS; t++) memset(I->tracks[t].pfx.pitch_refcount, 0, sizeof I->tracks[t].pfx.pitch_refcount);
}
static void wait_jobs(hx_t *h) {
    seq8_instance_t *I = (seq8_instance_t *)h->inst;
    for (int k = 0; k < 60000 && (I->song.fl.busy || I->song.ur.busy || I->song.job_head != I->song.job_tail); k++) hx_render(h, 1);
}
static int fuzz(int s0, int s1, int verbose) {
    static const int TPS[] = { 12, 24, 48, 96 };
    int fails = 0, refused = 0;
    for (int seed = s0; seed <= s1; seed++) {
        rs = (uint32_t)seed * 2654435761u;
        hx_t *h = hx_create(NULL);
        seq8_instance_t *I = (seq8_instance_t *)h->inst;
        HX_NO_LEAD(h);
        hx_set_param(h, "bpm", "120");
        char desc[2048]; int dn = 0;
        if (g_drum) hx_set_param(h, "t2_l0_note_add", "0 100 6");   /* FUZZDRUM: track 2 a drum track */
        for (int t = 1; t <= 2; t++)
            for (int c = 0; c < 2; c++) {
                char k[48];
                if (g_drum && t == 2) {
                    /* its lanes: each its own step, length, loop start,
                     * direction, Audio style, quantize, Iter, ratchet, gate
                     * and velocity (FUZZFX: echoes); the second clip plays
                     * some of the first's notes on other lanes */
                    static int nts[4], ntn;
                    if (!c) ntn = 0;
                    drum_clip_t *dc = I->tracks[2].drum_clips[c];
                    HX_ASSERT(dc, "setup: the drum clip");
                    const int nl = 1 + rnd(3);
                    for (int q = 0; q < nl; q++) {
                        /* (the second clip's lanes: sometimes the first's own lanes,
                         * playing another note on them — FUZZDRUM=2) */
                        const int same = c && g_drum > 1 && rnd(3) == 0;
                        const int l = c && !same ? 6 + 2 * q : 1 + 2 * q;
                        drum_lane_t *ln = dl_w(I, dc, l);
                        HX_ASSERT(ln, "setup: a lane");
                        if (same) ln->midi_note = (uint8_t)(48 + rnd(8));
                        else if (c && ntn && rnd(2)) ln->midi_note = (uint8_t)nts[rnd((uint32_t)ntn)];
                        if (!c && ntn < 4) nts[ntn++] = ln->midi_note;
                        clip_t *cl = &ln->clip;
                        const int tps = TPS[rnd(4)];
                        const int L = 1 + rnd(tps >= 96 ? 6 : 12), ls = rnd(3) ? 0 : rnd(5);
                        const int dir = rnd(3) ? 0 : rnd(4), aud = rnd(2);
                        cl->note_count = 0;
                        cl->ticks_per_step = tps; cl->length = L; cl->loop_start = ls;
                        cl->playback_dir = dir; cl->playback_audio_reverse = aud;
                        cl->pp_dir_state = initial_pp_dir(dir);
                        const int nn = 1 + rnd(4);
                        for (int i = 0; i < nn; i++) {
                            const int st = ls + rnd(L), mi = (int)rnd(tps) - tps / 2;
                            int tk = st * tps + mi; if (tk < 0) tk = 0;
                            clip_insert_note(cl, tk, 1 + rnd(tps * 2), ln->midi_note, 60 + 10 * i);
                        }
                        clip_build_steps_from_notes(cl);
                        const int qq = (int)rnd(4);
                        ln->pfx_params.quantize = qq == 0 ? 0 : qq == 1 ? 100 : (int)rnd(99) + 1;
                        if (rnd(3) == 0) { const int st = ls + rnd(L), it = 1 + rnd(3); cl->step_iter[st] = (uint8_t)(it << 4 | (1 + rnd(it))); }
                        if (rnd(3) == 0) cl->step_ratchet[ls + rnd(L)] = (uint8_t)(2 + rnd(3));
                        if (rnd(2)) { ln->pfx_params.velocity_offset = (int)rnd(41) - 20; ln->pfx_params.gate_time = 30 + (int)rnd(200); }
                        if ((g_fx & 1) && rnd(2)) {
                            ln->pfx_params.repeat_times = 1 + (int)rnd(3); ln->pfx_params.delay_level = 50 + (int)rnd(70);
                            ln->pfx_params.delay_time_idx = (int)rnd(10); ln->pfx_params.delay_retrig = (int)rnd(2);
                        }
                        dn += snprintf(desc + dn, sizeof desc - dn, " | t2c%d l%d n%u tps%d L%d ls%d dir%d aud%d q%d v%d g%d d%d", c, l,
                                       ln->midi_note, tps, L, ls, dir, aud, ln->pfx_params.quantize, ln->pfx_params.velocity_offset,
                                       ln->pfx_params.gate_time, ln->pfx_params.repeat_times);
                    }
                    continue;
                }
                snprintf(k, sizeof k, "t%d_c%d_step_0_toggle", t, c);
                hx_set_param(h, k, "60 100");
                clip_t *cl = &I->tracks[t].clips[c];
                const int tps = TPS[rnd(4)];
                const int L = 1 + rnd(tps >= 96 ? 6 : 14), ls = rnd(3) ? 0 : rnd(6);
                const int dir = rnd(3) ? 0 : rnd(4), aud = rnd(2);
                cl->note_count = 0;
                cl->ticks_per_step = tps; cl->length = L; cl->loop_start = ls;
                cl->playback_dir = dir; cl->playback_audio_reverse = aud;
                cl->pp_dir_state = initial_pp_dir(dir);
                clip_pfx_params_t *p = &cl->pfx_params;
                const int qq = (int)rnd(4);
                p->quantize = qq == 0 ? 0 : qq == 1 ? 100 : (int)rnd(99) + 1;
                if (rnd(2)) {
                    p->octave_shift = (int)rnd(3) - 1; p->note_offset = (int)rnd(9) - 4;
                    p->velocity_offset = (int)rnd(61) - 30; p->gate_time = 20 + (int)rnd(200);
                    p->note_length_mode = rnd(3) ? 0 : (uint8_t)(1 + rnd(8));
                    if (rnd(2)) { p->harmonize_1 = (int)rnd(13) - 6; p->octaver = (int)rnd(3) - 1; }
                }
                if (g_fx & 1 && rnd(2)) {
                    p->repeat_times = 1 + (int)rnd(3); p->delay_level = 40 + (int)rnd(80);
                    p->delay_time_idx = (int)rnd(10); p->fb_note = (int)rnd(5) - 2; p->fb_velocity = (int)rnd(21) - 10;
                    p->delay_retrig = (int)rnd(2);
                }
                if (g_fx & 2 && rnd(2)) {
                    p->seq_arp_style = 1 + (int)rnd(7); p->seq_arp_rate = (int)rnd(6); p->seq_arp_gate = 20 + (int)rnd(120);
                }
                const int nn = 1 + rnd(5);
                for (int i = 0; i < nn; i++) {
                    const int st = ls + rnd(L), mi = (int)rnd(tps) - tps / 2;
                    int tk = st * tps + mi; if (tk < 0) tk = 0;
                    clip_insert_note(cl, tk, 1 + rnd(tps * 3), 36 + t * 20 + c * 8 + i, 100);
                }
                clip_build_steps_from_notes(cl);
                if (rnd(3) == 0) {
                    const int st = ls + rnd(L), len = 1 + rnd(4), idx = 1 + rnd(len);
                    cl->step_iter[st] = len << 4 | idx;
                }
                if (rnd(3) == 0) cl->step_ratchet[ls + rnd(L)] = (uint8_t)(2 + rnd(3));
                dn += snprintf(desc + dn, sizeof desc - dn, " | t%dc%d tps%d L%d ls%d dir%d aud%d q%d o%d n%d v%d g%d len%d h%d d%d a%d",
                               t, c, tps, L, ls, dir, aud, p->quantize, p->octave_shift, p->note_offset, p->velocity_offset,
                               p->gate_time, p->note_length_mode, p->harmonize_1, p->repeat_times, p->seq_arp_style);
                if (g_at && t == 1 && rnd(3) == 0) {        /* pad pressure (FUZZAT=1) */
                    for (int q = 0; q < 20; q++) hx_render(h, 1);
                    at_auto_t *aa = at_w(I, &I->tracks[t], c);
                    if (aa) {
                        aa->pitch[0] = AT_LANE_CHAN; aa->count[0] = 3;
                        aa->ticks[0][0] = rnd(tps); aa->vals[0][0] = 10 + rnd(100);
                        aa->ticks[0][1] = aa->ticks[0][0] + 1 + rnd(L * tps); aa->vals[0][1] = rnd(127);
                        aa->ticks[0][2] = aa->ticks[0][1] + 1 + rnd(L * tps); aa->vals[0][2] = rnd(127);
                    }
                }
                if (rnd(2)) {
                    const int cc = 20 + t, np = 2 + rnd(3);
                    for (int i = 0; i < np; i++) {
                        char v[64];
                        snprintf(v, sizeof v, "%d cc:%d %d %d", c, cc, i ? (int)rnd((uint32_t)(L * tps)) : 0, (int)rnd(16000));
                        snprintf(k, sizeof k, "t%d_pa_set", t);
                        hx_set_param(h, k, v);
                    }
                }
            }
        /* each cc target's resting value, as the UI records it when a lane
         * begins (sp_track_paramauto) — FUZZNOREST=1: half the time none */
        for (int cc = 21; cc <= 22; cc++) {
            char tg[16]; snprintf(tg, sizeof tg, "cc:%d", cc);
            const int id = pa_target_lookup(I, tg);
            if (id >= 0 && (!g_norest || rnd(2))) { I->pa_knob[id] = (uint16_t)rnd(16000); I->pa_knob_valid |= 1ull << id; }   /* (FUZZNOREST=1: half the time none) */
        }
        /* the regions */
        const int nr = 2 + rnd(3);
        int at = 4 * (int)rnd(3);
        for (int i = 0; i < nr; i++) {
            uint8_t m = (uint8_t)(1 + rnd(3));                    /* tracks 1, 2 or both */
            for (int t = 1; t <= 2; t++)
                if ((m >> (t - 1)) & 1u) {
                    char v[48];
                    snprintf(v, sizeof v, "%d %d %d", at, t, (int)rnd(2));
                    hx_set_param(h, "song_link", v);
                }
            hx_set_param(h, "song_link_done", "");
            const int len = 4 * (1 + (int)rnd(12));
            { char v[32]; snprintf(v, sizeof v, "%d %d", at, len); hx_set_param(h, "song_len", v); }
            if (rnd(3) == 0) { char v[16]; snprintf(v, sizeof v, "%d", at); hx_set_param(h, "song_unique", v); wait_jobs(h); }
            dn += snprintf(desc + dn, sizeof desc - dn, " | r%d@%d+%d m%d", i, at, len, m);
            at += len + (rnd(2) ? 0 : 4 * (int)rnd(4));
        }
        const int end = at;
        hx_set_param(h, "t7_c1_step_0_toggle", "40 1");
        { char v[32]; snprintf(v, sizeof v, "%d 7 1", end); hx_set_param(h, "song_link", v); hx_set_param(h, "song_link_done", ""); }
        const int nsr = I->song.sr_n - 1;
        if (nsr < 2) { hx_destroy(h); continue; }
        fplay(h, (uint32_t)end, g_a, &g_an);
        memcpy(g_live_end, g_sn_end, sizeof g_live_end);
        if (sn_stuck(NULL)) {               /* the live play left a note sounding */
            g_stuck++;
            printf("  seed %d: the live play left notes sounding\n", seed);
            sn_stuck("live");
        }
        int ons = 0;
        for (int i = 0; i < g_an; i++) ons += g_a[i].kind == 0 || g_a[i].kind == 3;
        g_total += ons;
        int i = (int)rnd((uint32_t)nsr), j = (int)rnd((uint32_t)nsr);
        if (i == j) j = (i + 1) % nsr;
        /* a linked clip carrying straight on across the span's edge (the same
         * Session slot end to start): counted, said */
        int edge = 0;
        {
            const int lo = i < j ? i : j, hi = i < j ? j : i;
            const uint32_t A = I->song.sr[lo].start, B = I->song.sr[hi].start + I->song.sr[hi].len;
            for (int t = 1; t <= 2; t++)
                for (int x = 0; x + 1 < I->song.rg_n[t]; x++) {
                    const song_rg_t *a = &I->song.rg[t][x], *b = &I->song.rg[t][x + 1];
                    if (SONG_RG_LINKED(a) && SONG_RG_LINKED(b) && a->lnk == b->lnk && a->start + a->len == b->start
                        && (b->start == A || b->start == B)) edge = 1;
                }
        }
        char v[32];
        snprintf(v, sizeof v, "%u %u", I->song.sr[i].start, I->song.sr[j].start);
        dn += snprintf(desc + dn, sizeof desc - dn, " | combine %s", v);
        const uint32_t seq = I->song.job_seq;
        hx_set_param(h, "song_combine", v);
        wait_jobs(h);
        const int err = I->song.job_err;
        int bad = I->song.job_seq != seq + 1;
        if (!bad && err == SONG_JOB_NOTES) { refused++; hx_destroy(h); continue; }   /* past a clip's notes: refused, said */
        bad |= err != SONG_JOB_OK || I->song.sr_n != nsr - abs(i - j) + 1;
        for (int t = 0; t < SONG_TRACKS; t++) bad |= I->song.hold[t] != 0;
        if (getenv("FUZZTRACE")) {
            song_play_from(h, 0);
            uint32_t last = 0;
            while (I->playing && song_now(h) < ST(34)) {
                hx_render(h, 1);
                const uint32_t n = song_now(h);
                const seq8_track_t *tr = &I->tracks[2];
                if (n >= ST(26) && n != last)
                    printf("   @%u: rc75 %d rc76 %d active %d playing %d ppc %d\n", n, tr->pfx.pitch_refcount[75], tr->pfx.pitch_refcount[76], tr->active_clip, tr->clip_playing, tr->play_pending_count);
                last = n;
            }
            hx_set_param(h, "transport", "stop");
            for (int q = 0; q < 64; q++) hx_render(h, 1);
            for (int t = 0; t < NUM_TRACKS; t++) { I->tracks[t].pfx.event_count = 0; memset(I->tracks[t].pfx.pitch_refcount, 0, 128); }
        }
        if (!bad) {
            fplay(h, (uint32_t)end, g_b, &g_bn);
            if (sn_stuck(NULL) + sn_held(g_live_end, NULL)) {   /* the combined song's play left a note sounding, or held one to its end the live play had ended */
                g_stuck_comb++;
                printf("  seed %d: the combined song's play left notes sounding\n", seed);
                sn_stuck("combined"); sn_held(g_live_end, "combined");
            }
            bad = cmp_live(0) != 0;
            for (int cc = 21; cc <= 22 && !bad; cc++) bad = cmp_cc((uint8_t)cc, ST(end), 0) != 0;
            if (!bad) bad = cmp_cc(255, ST(end), 0) != 0;   /* pad pressure */
            if (g_ev_lost) { bad = 1; printf("  seed %d: %ld events past the capture list\n", seed, g_ev_lost); g_ev_lost = 0; }
            /* FUZZRECOMB: the combined region combined again with the
             * region after it — its tail (the echoes it rings on past its
             * end) now inside the new span — and it still plays the same */
            if (!bad && g_recomb) {
                const int lo = i < j ? i : j;
                if (lo + 1 < I->song.sr_n - 1) {
                    char w[32];
                    snprintf(w, sizeof w, "%u %u", I->song.sr[lo].start, I->song.sr[lo + 1].start);
                    const uint32_t q = I->song.job_seq;
                    hx_set_param(h, "song_combine", w);
                    wait_jobs(h);
                    if (I->song.job_seq == q + 1 && I->song.job_err == SONG_JOB_OK) {
                        fplay(h, (uint32_t)end, g_b, &g_bn);
                        if (sn_stuck(NULL) + sn_held(g_live_end, NULL)) { g_stuck_comb++; printf("  seed %d: the song combined again left notes sounding\n", seed); sn_stuck("combined again"); sn_held(g_live_end, "combined again"); }
                        bad = cmp_live(0) != 0;
                        g_recombined++;
                    }
                }
            }
            /* saved and loaded, the combined song plays the same (how each
             * written-in note is struck is saved with it) */
            if (!bad && (seed & 3) == 0) {
                /* saved and loaded, the combined region's copies come back
                 * note for note, each struck as it was (pad[1], the note's
                 * fifth field) — so it plays as it did. (Its play is not
                 * compared after a load: the fuzz's hand-made Session clips
                 * do not all survive a project load to the bit, and the
                 * regions around it play them.) */
                static note_t keep[2][4096];
                int kn[2] = { 0, 0 }, kr[2] = { -1, -1 };
                for (int t = 1; t <= 2; t++)
                    for (int x = 0; x < I->song.rg_n[t]; x++)
                        if (!SONG_RG_LINKED(&I->song.rg[t][x]) && I->song.rg[t][x].start == I->song.sr[i < j ? i : j].start) kr[t - 1] = I->song.rg[t][x].row;
                for (int t = 1; t <= 2; t++) {
                    if (kr[t - 1] < 0) continue;
                    const seq8_track_t *tr = &I->tracks[t];
                    const int c = CLIP_HID0 + kr[t - 1];
                    if (tr->pad_mode == PAD_MODE_DRUM) {
                        const drum_clip_t *dc = tr->drum_clips[c];
                        for (int l = 0; dc && l < DRUM_LANES; l++)
                            for (int q = 0; dl_owned(dc, l) && q < dl_r(dc, l)->clip.note_count && kn[t - 1] < 4096; q++)
                                if (dl_r(dc, l)->clip.notes[q].active) keep[t - 1][kn[t - 1]++] = dl_r(dc, l)->clip.notes[q];
                    } else
                        for (int q = 0; q < tr->clips[c].note_count && kn[t - 1] < 4096; q++)
                            if (tr->clips[c].notes[q].active) keep[t - 1][kn[t - 1]++] = tr->clips[c].notes[q];
                }
                song_save_blob(I, song_blob);
                song_load_blob(I, song_blob);
                for (int t = 1; t <= 2 && !bad; t++) {
                    if (kr[t - 1] < 0) continue;
                    const seq8_track_t *tr = &I->tracks[t];
                    const int c = CLIP_HID0 + kr[t - 1];
                    int n = 0, diff = 0;
                    if (tr->pad_mode == PAD_MODE_DRUM) {
                        const drum_clip_t *dc = tr->drum_clips[c];
                        for (int l = 0; dc && l < DRUM_LANES; l++)
                            for (int q = 0; dl_owned(dc, l) && q < dl_r(dc, l)->clip.note_count; q++) {
                                const note_t *nn = &dl_r(dc, l)->clip.notes[q];
                                if (!nn->active) continue;
                                diff |= n >= kn[t - 1] || nn->tick != keep[t - 1][n].tick || nn->gate != keep[t - 1][n].gate
                                        || nn->pitch != keep[t - 1][n].pitch || nn->vel != keep[t - 1][n].vel || nn->pad[1] != keep[t - 1][n].pad[1];
                                n++;
                            }
                    } else
                        for (int q = 0; q < tr->clips[c].note_count; q++) {
                            const note_t *nn = &tr->clips[c].notes[q];
                            if (!nn->active) continue;
                            /* (and when an echo's went out: pad[0], a seventh field) */
                            diff |= n >= kn[t - 1] || nn->tick != keep[t - 1][n].tick || nn->gate != keep[t - 1][n].gate
                                    || nn->pitch != keep[t - 1][n].pitch || nn->vel != keep[t - 1][n].vel || nn->pad[1] != keep[t - 1][n].pad[1]
                                    || nn->pad[0] != keep[t - 1][n].pad[0];
                            n++;
                        }
                    if (diff || n != kn[t - 1]) { bad = 1; printf("  seed %d: track %d's copy not as it was after a load (%d notes, %d before)\n", seed, t, n, kn[t - 1]); }
                }
                g_loaded++;
            }
        }
        g_edge += edge && err == SONG_JOB_OK;
        if (bad && getenv("FUZZWIN")) {
            unsigned w0, w1; sscanf(getenv("FUZZWIN"), "%u,%u", &w0, &w1);
            printf("   before:"); for (int q = 0; q < g_an; q++) if (g_a[q].tick >= w0 && g_a[q].tick <= w1 && (g_a[q].kind == 0 || g_a[q].kind == 3)) printf(g_a[q].kind ? " -%u@%u" : " %u@%u", g_a[q].a, g_a[q].tick);
            printf("\n   after: "); for (int q = 0; q < g_bn; q++) if (g_b[q].tick >= w0 && g_b[q].tick <= w1 && (g_b[q].kind == 0 || g_b[q].kind == 3)) printf(g_b[q].kind ? " -%u@%u" : " %u@%u", g_b[q].a, g_b[q].tick);
            printf("\n");
        }
        if (bad && getenv("FUZZDBG")) {
            for (int t = 1; t <= 2; t++) {
                for (int c = 0; c < 2; c++) {
                    const clip_t *cl = &I->tracks[t].clips[c];
                    printf("   t%d c%d L%u ls%u tps%u dir%u:", t, c, cl->length, cl->loop_start, cl->ticks_per_step, cl->playback_dir);
                    for (int q = 0; q < cl->note_count; q++) printf(" %u/g%u/p%u%s", cl->notes[q].tick, cl->notes[q].gate, cl->notes[q].pitch, cl->notes[q].active ? "" : "x");
                    printf("  it:"); for (int q = 0; q < 32; q++) if (cl->step_iter[q]) printf(" %d=%02x", q, cl->step_iter[q]);
                    printf("  rt:"); for (int q = 0; q < 32; q++) if (cl->step_ratchet[q]) printf(" %d=%d", q, cl->step_ratchet[q]);
                    printf("\n");
                }
                for (int e = 0; e < PA_MAX_ENTRIES; e++) {
                    const pa_entry_t *pe = &I->pa_entries[e];
                    if (!pe->used || pe->track != t) continue;
                    printf("   t%d pa clip%d tgt%d n%d ll%u lo%u rest1 %u:", t, pe->clip, pe->target, pe->count, pe->loop_len, pe->loop_off, pe->rest1);
                    for (int q = 0; q < pe->count && q < 40; q++) printf(" %u=%u", pe->points[q].tick, pe->points[q].val);
                    printf("\n");
                }
                for (int x = 0; x < I->song.rg_n[t]; x++) {
                    const song_rg_t *r = &I->song.rg[t][x];
                    printf("   t%d rg %u+%u off%u row%d lnk%d loop%d cin%d cout%d cat%d\n", t, r->start, r->len, r->off, r->row, r->lnk, r->loop, r->cin, r->cout, r->cat);
                    if (!SONG_RG_LINKED(r)) {
                        const clip_t *cl = &I->tracks[t].clips[CLIP_HID0 + r->row];
                        printf("     copy L%u tps%u:", cl->length, cl->ticks_per_step);
                        unsigned dw0 = 0, dw1 = 0; const int dw = getenv("FUZZDBGW") && sscanf(getenv("FUZZDBGW"), "%u,%u", &dw0, &dw1) == 2;
                        for (int q = 0, k = 0; q < cl->note_count && k < 60; q++) {
                            if (dw && (cl->notes[q].tick < dw0 || cl->notes[q].tick > dw1)) continue;
                            k++;
                            printf(" %u/g%u/p%u/v%u/a%d/k%u/r%u", cl->notes[q].tick, cl->notes[q].gate, cl->notes[q].pitch, cl->notes[q].vel, cl->notes[q].active, cl->notes[q].pad[1], cl->notes[q].pad[0]);
                        }
                        printf("\n     steps:"); for (int q = 0; q < cl->length && q < 110; q++) printf("%d%s", cl->steps[q] ? cl->step_note_count[q] : 0, q % 8 == 7 ? " " : "");
                        printf(" pfx q%d gt%d lm%d\n", cl->pfx_params.quantize, cl->pfx_params.gate_time, cl->pfx_params.note_length_mode);
                        printf("     iter:"); for (int q = 0; q < 110; q++) if (cl->step_iter[q] || cl->step_random[q] || cl->step_ratchet[q]) printf(" %d=%02x/%d/%d", q, cl->step_iter[q], cl->step_random[q], cl->step_ratchet[q]);
                        printf("\n");
                    }
                }
            }
        }
        if (bad && g_failn < 512) g_fail[g_failn++] = seed;
        if (bad) {
            fails++;
            if (verbose) {
                printf("  seed %d: err %d sr_n %d%s —%s\n", seed, err, I->song.sr_n, edge ? " (a chain across an edge)" : "", desc);
                if (err == SONG_JOB_OK) { cmp_live(1); for (int cc = 21; cc <= 22; cc++) cmp_cc((uint8_t)cc, ST(end), 1); cmp_cc(255, ST(end), 1); }
            }
        }
        hx_destroy(h);
    }
    printf("  combine fuzz %d..%d (fx %d%s): %d live plays left a note sounding (%d combined songs' plays)\n", s0, s1, g_fx, g_drum ? ", a drum track" : "", g_stuck, g_stuck_comb);
    printf("  combine fuzz %d..%d (fx %d): %d failed, %d refused (too many notes), %ld with a linked chain across an edge, %ld note-ons and -offs compared, %ld echoes a tick off, %ld saved and loaded\n",
           s0, s1, g_fx, fails, refused, g_edge, g_total, g_jitter, g_loaded);
    return fails;
}

int main(int argc, char **argv) {
    const int s0 = argc > 1 ? atoi(argv[1]) : 1, s1 = argc > 2 ? atoi(argv[2]) : (FUZZ_FX ? 400 : 200);
    g_cc_unsent_ok = 1;
    g_fx = getenv("FUZZFX") ? atoi(getenv("FUZZFX")) : 0;
    g_at = getenv("FUZZAT") ? atoi(getenv("FUZZAT")) : FUZZ_AT;
    g_norest = getenv("FUZZNOREST") ? atoi(getenv("FUZZNOREST")) : FUZZ_NOREST;
    g_drum = getenv("FUZZDRUM") ? atoi(getenv("FUZZDRUM")) : FUZZ_DRUM;
    g_recomb = getenv("FUZZRECOMB") ? atoi(getenv("FUZZRECOMB")) : FUZZ_RECOMB;
#ifdef FUZZ_FX_KNOWN
    /* FX (test_song_combine_fuzz_fx*.c): the songs that still differ are
     * named, KNOWN-OPEN, and must be exactly these — one fixed or one more
     * both go red, so the list says what is open now. Every one of them
     * differs at a combined span's edge (what the region before it left
     * sounding, or what rings on past it), none inside it. */
    if (!getenv("FUZZFX")) g_fx = FUZZ_FX;
    const int fails = fuzz(s0, s1, 0);
    static const int known[] = { FUZZ_FX_KNOWN };
    const int nk = (int)(sizeof known / sizeof known[0]);
    int odd = 0;
    for (int i = 0; i < g_failn; i++) {
        int in = 0;
        for (int k = 0; k < nk; k++) in |= known[k] == g_fail[i];
        if (!in) { printf("  seed %d: differs, not a known open one\n", g_fail[i]); odd++; }
    }
    for (int k = 0; k < nk; k++) {
        int in = 0;
        for (int i = 0; i < g_failn; i++) in |= known[k] == g_fail[i];
        if (!in && known[k] >= s0 && known[k] <= s1) { printf("  seed %d: sounds the same now — take it off the known-open list\n", known[k]); odd++; }
    }
    printf("  KNOWN-OPEN (fx %d%s): %d of %d seeds differ at a span's edge, as listed (%ld combined again)\n", g_fx, g_recomb ? ", combined again" : "", fails, s1 - s0 + 1, g_recombined);
    HX_ASSERT(g_stuck == 0, "combine fuzz (effects): no live play leaves a note sounding");
    HX_ASSERT(g_stuck_comb == 0, "combine fuzz (effects): no combined song's play leaves a note sounding");
    HX_ASSERT(odd == 0, "combine fuzz (effects): the songs that differ are exactly the known-open ones");
    printf("PASS: song combine fuzz, effects %d (seeds %d..%d, %d known open)\n", g_fx, s0, s1, fails);
    return 0;
#else
    const int fails = fuzz(s0, s1, 1);
    HX_ASSERT(g_stuck == 0, "combine fuzz: no live play leaves a note sounding");
    HX_ASSERT(g_stuck_comb == 0, "combine fuzz: no combined song's play leaves a note sounding");
    HX_ASSERT(fails == 0, "combine fuzz: every song sounds the same combined");
    printf("PASS: song combine fuzz (seeds %d..%d%s%s%s)\n", s0, s1, g_at ? ", pad pressure" : "", g_norest ? ", no resting values" : "",
           g_drum ? ", a drum track" : "");
    return 0;
#endif
}
