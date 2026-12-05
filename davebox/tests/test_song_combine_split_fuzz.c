/* tests/test_song_combine_split_fuzz.c — Combine over SPLIT regions, random
 * songs (fixed seeds). What the Combine fuzz (test_song_combine_fuzz.c and
 * its variants) does not build: a link split (song_split) plays its right
 * half from an OFFSET into the clip; a right half left alone (its left half
 * cleared) or made unique after the split; and a cc lane with a Scale (kept
 * in the joined lane, or written into its values). Ported from the
 * whole-track Flatten fuzzers this replaced:
 *   melodic (seeds 1..150): two Session clips of track 1 (step size, length,
 *     loop start, direction, Audio style, quantize, notes off the grid, an
 *     Iter, a ratchet; half the time the second clip its own NOTE FX and
 *     step size — SETTING lanes in the copy), a cc lane (both clips: joined;
 *     one: gaps) with a Scale, pad pressure;
 *   drum (seeds 1..120): track 2 a drum track, its two clips' lanes each
 *     their own geometry, Iter, ratchet, quantize, the second clip some of
 *     the first's notes on other lanes, half the time its own velocity and
 *     gate;
 * placed as two to four song-wide regions (links, lengths on the clips'
 * grid, gaps between some), some split (some of those with the left half
 * cleared), some made unique. The song plays, a range of its regions is
 * combined, it plays again, and it must sound the same: note-ons exact (a
 * pitch already sounding struck again is counted, not failed — playback does
 * not strike it twice), cc lanes and pressure within a step.
 * The songs that still differ are named, by cause, KNOWN-OPEN (above main).
 * CSF_NOSPLIT=1 (a measure): the same songs, nothing split.
 * Echoes and arpeggios across a combined seam are the Combine fuzz's
 * (FUZZFX, FUZZBAKE variants); a play-once region the UI cannot build. */
#include "unroll_fuzz.h"

static long g_total, g_restrike, g_split, g_dropped, g_offset, g_unique;
static int g_stuck, g_refused, g_full_at;
static int g_fail[2][512], g_failn[2];   /* the seeds that differ, melodic and drum */
static song_rb_region_t g_sr[SONG_RB_MAX];
static song_rb_entry_t g_rg[SONG_RB_MAX];

/* Live, a pitch already sounding is not struck again (pfx_emit's count): a
 * note-on only in the combined play, of a pitch the live play had sounding
 * then, is counted, not failed. Returns the other differences. */
static int sounding(const ev_t *e, int n, uint8_t p, uint32_t t) {
    int c = 0;
    for (int i = 0; i < n && e[i].tick <= t; i++) {
        if (e[i].a != p) continue;
        if (e[i].kind == 0 && e[i].tick < t) c++;
        else if (e[i].kind == 3 && e[i].tick < t && c > 0) c--;
    }
    return c > 0;
}
static int cmp_live(int verbose) {
    static ev_t A[EV_MAX], B[EV_MAX]; int an = 0, bn = 0, bad = 0;
    for (int i = 0; i < g_an; i++) if (!g_a[i].kind) A[an++] = g_a[i];
    for (int i = 0; i < g_bn; i++) if (!g_b[i].kind) B[bn++] = g_b[i];
    qsort(A, an, sizeof *A, evcmp); qsort(B, bn, sizeof *B, evcmp);
    int i = 0, j = 0;
    while (i < an || j < bn) {
        const int c = i >= an ? 1 : j >= bn ? -1 : evcmp(&A[i], &B[j]);
        if (!c) { i++; j++; continue; }
        if (c > 0 && sounding(g_a, g_an, B[j].a, B[j].tick)) { g_restrike++; j++; continue; }
        bad++;
        if (verbose && bad <= 6) {
            if (c < 0) printf("    only before: pitch %u v%u @%u (step %u+%u)\n", A[i].a, A[i].b, A[i].tick, A[i].tick / 24, A[i].tick % 24);
            else       printf("    only combined: pitch %u v%u @%u (step %u+%u)\n", B[j].a, B[j].b, B[j].tick, B[j].tick / 24, B[j].tick % 24);
        }
        if (c < 0) i++; else j++;
    }
    return bad;
}

/* the song-wide region track t gets at `at`: Session clip src linked, len
 * steps; split at `at + d` (d 0: not), its left half then cleared or not;
 * made unique (the whole region, or the right half after a split). 0 = built. */
static int place(hx_t *h, int t, int src, int at, int len, int d, int drop, int uq, char *desc, int *dn, size_t dsz) {
    int e = sv_link_len(h, at, t, src, len);
    int cut = 0;
    if (!e && d) {
        cut = at + d; cut -= cut % 4;                 /* (a split falls on the beat) */
        if (cut <= at || cut >= at + len) cut = 0;
        else {
            e = sv_split(h, cut);
            g_split++;
            if (!e && drop) { e = sv_clr(h, at, cut); g_dropped++; }
        }
    }
    if (!e && uq) { e = sv_unique(h, cut ? cut : at); g_unique++; }
    *dn += snprintf(desc + *dn, dsz - (size_t)*dn, " | @%d+%d c%d cut%d%s%s", at, len, src, cut, drop && cut ? " dropL" : "", uq ? " uq" : "");
    return e;
}

static int fuzz(int s0, int s1, int drum, int verbose) {
    static const int TPS[] = { 12, 24, 48, 96 };
    const int t = drum ? 2 : 1;
    int fails = 0;
    for (int seed = s0; seed <= s1; seed++) {
        rs = (uint32_t)seed * 2654435761u + (drum ? 7u : 0u);
        hx_t *h = hx_create(NULL);
        seq8_instance_t *inst = (seq8_instance_t *)h->inst;
        HX_NO_LEAD(h);
        hx_set_param(h, "bpm", "120");
        char desc[2048]; int dn = 0;
        int grid = 1;
        if (!drum) {
            const int tps0 = TPS[rnd(4)], differ = rnd(2);   /* differ: the second clip its own effects and step */
            const int qq = (int)rnd(4), q = qq == 0 ? 0 : qq == 1 ? 100 : (int)rnd(99) + 1;
            grid = tps0 > 24 ? tps0 / 24 : 1;
            dn += snprintf(desc + dn, sizeof desc - dn, "tps%d q%d%s", tps0, q, differ ? " differ" : "");
            for (int c = 0; c < 2; c++) {
                char k[48];
                snprintf(k, sizeof k, "t1_c%d_step_0_toggle", c);
                hx_set_param(h, k, "60 100");
                clip_t *cl = &inst->tracks[1].clips[c];
                const int tps = c && differ && rnd(2) ? TPS[rnd(4)] : tps0;
                const int L = 1 + rnd(tps >= 96 ? 6 : 14), ls = rnd(3) ? 0 : rnd(6);
                const int dir = rnd(3) ? 0 : rnd(4), aud = rnd(2);
                cl->note_count = 0;
                cl->ticks_per_step = tps; cl->length = L; cl->loop_start = ls;
                cl->playback_dir = dir; cl->playback_audio_reverse = aud;
                cl->pp_dir_state = initial_pp_dir(dir);
                cl->pfx_params.quantize = q;
                if (c && differ) {                    /* effects that play the same every time */
                    clip_pfx_params_t *p = &cl->pfx_params;
                    p->quantize = rnd(2) ? q : (int)rnd(101);
                    p->octave_shift = (int)rnd(3) - 1; p->note_offset = (int)rnd(9) - 4;
                    p->velocity_offset = (int)rnd(61) - 30; p->gate_time = 20 + (int)rnd(200);
                    p->note_length_mode = rnd(3) ? 0 : (uint8_t)(1 + rnd(8));
                    if (rnd(2)) { p->harmonize_1 = (int)rnd(13) - 6; p->octaver = (int)rnd(3) - 1; }
                    dn += snprintf(desc + dn, sizeof desc - dn, " | fx q%d o%d n%d v%d g%d len%d h%d", p->quantize, p->octave_shift,
                                   p->note_offset, p->velocity_offset, p->gate_time, p->note_length_mode, p->harmonize_1);
                }
                const int nn = 1 + rnd(5);
                for (int i = 0; i < nn; i++) {
                    const int st = ls + rnd(L), mi = (int)rnd(tps) - tps / 2;
                    int tk = st * tps + mi; if (tk < 0) tk = 0;
                    clip_insert_note(cl, tk, 1 + rnd(tps * 3), 40 + c * 10 + i, 100);
                }
                clip_build_steps_from_notes(cl);
                for (int i = 0; i < 2; i++) if (rnd(3) == 0) {
                    const int st = ls + rnd(L), len = 1 + rnd(4), idx = 1 + rnd(len);
                    cl->step_iter[st] = len << 4 | idx;
                }
                if (rnd(3) == 0) cl->step_ratchet[ls + rnd(L)] = (uint8_t)(2 + rnd(3));   /* a ratchet */
                dn += snprintf(desc + dn, sizeof desc - dn, " | c%d tps%d L%d ls%d dir%d aud%d n%d", c, tps, L, ls, dir, aud, nn);
                /* an automation lane: cc 20 on both clips (joined), or cc 21 on one (gaps) */
                if (rnd(2)) {
                    const int cc = rnd(2) ? 20 : 21 + c, np = 2 + rnd(3);
                    for (int i = 0; i < np; i++) {
                        char v[64];
                        snprintf(v, sizeof v, "%d cc:%d %d %d", c, cc, i ? (int)rnd((uint32_t)(L * tps)) : 0, (int)rnd(16000));
                        hx_set_param(h, "t1_pa_set", v);
                    }
                    char tg[16]; snprintf(tg, sizeof tg, "cc:%d", cc);
                    pa_entry_t *pe = lane(inst, 1, c, tg);
                    if (pe && rnd(2)) {                   /* a Scale: kept, or written into the values */
                        const int so = (int)rnd(150) - 75, ctr = rnd(2) ? (int)(1 + rnd(16000)) : 0;
                        if (!getenv("CSF_NOSCALE")) { pe->scale_off = (int8_t)so; if (ctr) pe->scale_ctr1 = (uint16_t)ctr; }   /* (ctr: bipolar, about a centre) */
                    }
                    dn += snprintf(desc + dn, sizeof desc - dn, " cc%d s%d", cc, pe ? pe->scale_off : 0);
                }
                if (rnd(3) == 0) {                        /* pad pressure */
                    for (int i = 0; i < 20; i++) hx_render(h, 1);
                    at_auto_t *a = at_w(inst, &inst->tracks[1], c);
                    if (a) {
                        a->pitch[0] = AT_LANE_CHAN; a->count[0] = 3;
                        a->ticks[0][0] = rnd(tps); a->vals[0][0] = 10 + rnd(100);
                        a->ticks[0][1] = a->ticks[0][0] + 1 + rnd(L * tps); a->vals[0][1] = rnd(127);
                        a->ticks[0][2] = a->ticks[0][1] + 1 + rnd(L * tps); a->vals[0][2] = rnd(127);
                        dn += snprintf(desc + dn, sizeof desc - dn, " at");
                    }
                }
            }
        } else {
            hx_set_param(h, "t2_l0_note_add", "0 100 6");     /* track 3 a drum track */
            const int differ = rnd(2);
            int notes_in_c0[4] = { 0 }, n0 = 0;
            for (int c = 0; c < 2; c++) {
                drum_clip_t *dc = inst->tracks[2].drum_clips[c];
                HX_ASSERT(dc, "setup: the drum clip");
                const int nl = 1 + rnd(3);
                for (int k = 0; k < nl; k++) {
                    const int l = c ? 6 + 2 * k : 1 + 2 * k;
                    drum_lane_t *ln = dl_w(inst, dc, l);
                    HX_ASSERT(ln, "setup: a lane");
                    /* the second clip plays some of the first's notes, on other lanes */
                    if (c && n0 && rnd(2)) ln->midi_note = (uint8_t)notes_in_c0[rnd((uint32_t)n0)];
                    if (!c && n0 < 4) notes_in_c0[n0++] = ln->midi_note;
                    clip_t *cl = &ln->clip;
                    const int tps = TPS[rnd(4)];
                    const int L = 1 + rnd(10), ls = rnd(3) ? 0 : rnd(5);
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
                    if (c && differ) {
                        ln->pfx_params.velocity_offset = (int)rnd(41) - 20;
                        ln->pfx_params.gate_time = 30 + (int)rnd(200);
                    }
                    dn += snprintf(desc + dn, sizeof desc - dn, " [c%d l%d n%u tps%d L%d ls%d dir%d aud%d q%d v%d g%d]", c, l,
                                   ln->midi_note, tps, L, ls, dir, aud, ln->pfx_params.quantize, ln->pfx_params.velocity_offset,
                                   ln->pfx_params.gate_time);
                }
            }
        }
        /* the regions: starts on the clips' grid, gaps between some; some
         * split, their left half sometimes cleared; some made unique */
        const int nr = 2 + rnd(3);
        int at = 4 * (int)rnd(3), last_end = 0, bad_setup = 0;
        for (int i = 0; i < nr && !bad_setup; i++) {
            const int len = (2 + rnd(23)) * grid, src = rnd(2);
            int d = rnd(2) ? 1 + (int)rnd((uint32_t)len) : 0, drop = rnd(3) == 0, uq = rnd(4) == 0;
            if (getenv("CSF_NOSPLIT")) d = 0;     /* (a measure: the same song unsplit) */
            bad_setup = place(h, t, src, at, len, d, drop, uq, desc, &dn, sizeof desc);
            last_end = at + len;
            at = last_end + (rnd(2) ? 0 : 4 * (int)rnd(3));
        }
        HX_ASSERT(!bad_setup, "setup: a region the UI builds");
        hx_set_param(h, "t7_c1_step_0_toggle", "40 1");
        HX_ASSERT(sv_link_len(h, last_end, 7, 1, 1) == SONG_JOB_OK, "setup: the song's end");
        {
            const int ne = song_entries(h, t, g_rg);
            for (int x = 0; x < ne; x++) g_offset += g_rg[x].off != 0;
        }
        const int nsr = song_regions(h, g_sr) - 1;
        if (nsr < 2) { hx_destroy(h); continue; }
        play(h, (uint32_t)last_end, g_a, &g_an);
        if (sn_stuck(NULL)) {               /* the live play left a note sounding */
            g_stuck++;
            if (verbose) { printf("  seed %d: the live play left notes sounding —%s\n", seed, desc); sn_stuck("live"); }
        }
        for (int i = 0; i < g_an; i++) g_total += !g_a[i].kind;
        /* the range: two of the regions (either order), or every one */
        int i = (int)rnd((uint32_t)nsr), j = (int)rnd((uint32_t)nsr);
        if (rnd(3) == 0) { i = 0; j = nsr - 1; }
        if (i == j) j = (i + 1) % nsr;
        dn += snprintf(desc + dn, sizeof desc - dn, " | combine %u %u", g_sr[i].start, g_sr[j].start);
        const int err = sv_combine(h, (int)g_sr[i].start, (int)g_sr[j].start);
        if (err == SONG_JOB_NOTES || err == SONG_JOB_LANES || err == SONG_JOB_FULL) {
            if (strstr(desc, " at")) g_full_at++; else g_refused++;
            hx_destroy(h); continue;
        }
        int bad = err != SONG_JOB_OK || song_regions(h, g_sr) != nsr - abs(i - j) + 1;
        if (!bad) {
            play(h, (uint32_t)last_end, g_b, &g_bn);
            bad = cmp_live(0) != 0;
            for (int cc = 20; cc <= 22 && !bad; cc++) bad = cmp_cc((uint8_t)cc, ST(last_end), 0) != 0;
            if (!bad) bad = cmp_cc(255, ST(last_end), 0) != 0;
        }
        if (bad) {
            fails++;
            if (g_failn[drum] < 512) g_fail[drum][g_failn[drum]++] = seed;
            if (verbose) {
                printf("  %s seed %d: err %d —%s\n", drum ? "drum" : "melodic", seed, err, desc);
                if (err == SONG_JOB_OK) {
                    cmp_live(1);
                    for (int cc = 20; cc <= 22; cc++) cmp_cc((uint8_t)cc, ST(last_end), 1);
                    cmp_cc(255, ST(last_end), 1);
                }
            }
        }
        hx_destroy(h);
    }
    printf("  combine split fuzz, %s %d..%d: %d failed, %d refused (past a clip's notes or lanes), %d refused (pressure past its points), "
           "%d live plays left a note sounding\n", drum ? "drum" : "melodic", s0, s1, fails, g_refused, g_full_at, g_stuck);
    return fails;
}

/* KNOWN-OPEN: the songs that still differ, each named by its cause, and
 * exactly these — one fixed or one more both go red, so the lists say what
 * is open now (found by this fuzz, 2026-12-04; seq8_flatten.c / the unroll
 * engine, not this test):
 *   Iter — a split's right half, its clip carrying straight on from the
 *     left half (no launch live), walked counting its Iter passes from the
 *     split instead of from the chain's launch: fl_region_setup takes the
 *     chain's launch pass (song_chain_pos's e0) only when the chain's
 *     elapsed position differs from the entry's own offset, and a split's
 *     offset IS that position (melodic 4 7 27 47 57 74 129, drum 107);
 *   Scale — a SETTING lane (a NOTE FX value the regions differ in) written
 *     through the Scale of the cc lane joined before it: fl_scale_pick never
 *     clears sco / sctr, so a target no region automates keeps the last
 *     one's Scale (melodic 114: the second clip's velocity +8 plays +11);
 *   ratchet past a seam — a ratchet on a note just before a region the copy
 *     launches no longer: live the launch cuts its hits, the copy's live
 *     ratchet rings on (melodic 100);
 *   offset into a drum ratchet — a link launched at an offset (its left
 *     half cleared) on a drum lane with a ratchet and quantize: the written
 *     copy strikes a hit live does not; Make unique of that region alone
 *     writes the same hit (drum 14). */
static const int KNOWN_M[] = { 4, 7, 27, 47, 57, 74, 100, 114, 129 };
static const int KNOWN_D[] = { 14, 107 };
static int known_check(int drum, int s0, int s1) {
    const int *k = drum ? KNOWN_D : KNOWN_M;
    const int nk = drum ? (int)(sizeof KNOWN_D / sizeof *KNOWN_D) : (int)(sizeof KNOWN_M / sizeof *KNOWN_M);
    int odd = 0;
    for (int i = 0; i < g_failn[drum]; i++) {
        int in = 0;
        for (int q = 0; q < nk; q++) in |= k[q] == g_fail[drum][i];
        if (!in) { printf("  %s seed %d: differs, not a known open one\n", drum ? "drum" : "melodic", g_fail[drum][i]); odd++; }
    }
    for (int q = 0; q < nk; q++) {
        int in = 0;
        for (int i = 0; i < g_failn[drum]; i++) in |= k[q] == g_fail[drum][i];
        if (!in && k[q] >= s0 && k[q] <= s1) { printf("  %s seed %d: sounds the same now — take it off the known-open list\n", drum ? "drum" : "melodic", k[q]); odd++; }
    }
    return odd;
}

int main(int argc, char **argv) {
    const int s0 = argc > 1 ? atoi(argv[1]) : 1;
    const int s1m = argc > 2 ? atoi(argv[2]) : 150, s1d = argc > 2 ? atoi(argv[2]) : 120;
    g_cc_unsent_ok = 1;
    const int fm = fuzz(s0, s1m, 0, 1);
    const int fd = fuzz(s0, s1d, 1, 1);
    printf("  combine split fuzz: %ld splits (%ld left halves cleared), %ld entries playing from an offset, %ld made unique, "
           "%ld note-ons compared, %ld re-strikes of a sounding pitch\n", g_split, g_dropped, g_offset, g_unique, g_total, g_restrike);
    const int odd = known_check(0, s0, s1m) + known_check(1, s0, s1d);
    printf("  KNOWN-OPEN: %d melodic and %d drum songs differ, as listed\n", fm, fd);
    if (argc <= 2) HX_ASSERT(g_offset > 50, "combine split fuzz: songs with offsets were built");
    HX_ASSERT(g_stuck == 0, "combine split fuzz: no live play leaves a note sounding");
    HX_ASSERT(odd == 0, "combine split fuzz: the songs that differ combined are exactly the known-open ones");
    printf("PASS: combine split fuzz (melodic seeds %d..%d, drum %d..%d: offsets, cleared halves, unique halves, lane Scales; %d known open)\n",
           s0, s1m, s0, s1d, fm + fd);
    return 0;
}
