/* tests/test_flatten_drum_fuzz.c — Flatten of drum tracks, random songs
 * (fixed seeds): two drum clips whose lanes play some of the same notes on
 * different lanes (each lane its own step size, length, loop start,
 * direction, Audio style, quantize, Iter, ratchet; the second clip's lanes
 * sometimes their own velocity, gate and quantize too — written in), placed
 * as 2-4 regions (looping or not, offsets, gaps), played, flattened, played
 * again: note-ons exact. The flattened clip has one lane per note. */
#include "unroll_fuzz.h"

static int flatten(hx_t *h, int t) {
    seq8_instance_t *inst = (seq8_instance_t *)h->inst;
    char v[16];
    snprintf(v, sizeof v, "%d", t);
    hx_set_param(h, "song_flatten", v);
    int k;
    for (k = 0; k < 40000 && (inst->song.fl.busy || inst->song.job_head != inst->song.job_tail); k++) hx_render(h, 1);
    return k;
}

/* note-ons compared exactly — but with echoes on, an echo playback timed in
 * samples may land a tick off its tick: such a pair (pitch and velocity the
 * same) is counted, not failed */
static long g_jit;
static int cmp_tol(int fx, int verbose) {
    static ev_t A[EV_MAX], B[EV_MAX]; int an = 0, bn = 0, bad = 0;
    for (int i = 0; i < g_an; i++) if (!g_a[i].kind) A[an++] = g_a[i];
    for (int i = 0; i < g_bn; i++) if (!g_b[i].kind) B[bn++] = g_b[i];
    qsort(A, an, sizeof *A, evcmp); qsort(B, bn, sizeof *B, evcmp);
    static char usedA[EV_MAX];
    memset(usedA, 0, sizeof usedA);
    int i = 0;
    for (int j = 0; j < bn; j++) {
        while (i < an && (usedA[i] || evcmp(&A[i], &B[j]) < 0)) i++;
        int k = -1;
        if (i < an && !usedA[i] && !evcmp(&A[i], &B[j])) k = i;
        if (k < 0 && fx)
            for (int q = 0; q < an; q++)
                if (!usedA[q] && A[q].a == B[j].a && A[q].b == B[j].b && A[q].tick + 1 >= B[j].tick && A[q].tick <= B[j].tick + 1) { k = q; g_jit++; break; }
        if (k < 0) { bad++; if (verbose && bad <= 6) printf("    only flattened: pitch %u @%u\n", B[j].a, B[j].tick); continue; }
        usedA[k] = 1;
    }
    for (int q = 0; q < an; q++) if (!usedA[q]) { bad++; if (verbose && bad <= 8) printf("    only looping: pitch %u @%u\n", A[q].a, A[q].tick); }
    return bad;
}

static int fuzz(int s0, int s1, int verbose, int fx) {
    static const int TPS[] = { 12, 24, 48, 96 };
    int fails = 0;
    long total = 0;
    for (int seed = s0; seed <= s1; seed++) {
        rs = (uint32_t)seed * 2654435761u;
        hx_t *h = hx_create(NULL);
        seq8_instance_t *inst = (seq8_instance_t *)h->inst;
        HX_NO_LEAD(h);
        hx_set_param(h, "bpm", "120");                    /* every lane's tempo, as a project load sets it */
        hx_set_param(h, "t2_l0_note_add", "0 100 6");     /* track 3 a drum track */
        char desc[1500]; int dn = 0;
        const int differ = rnd(2);
        int notes_in_c0[4] = { 0 }, n0 = 0;
        for (int c = 0; c < 2; c++) {
            drum_clip_t *dc = inst->tracks[2].drum_clips[c];
            HX_ASSERT(dc, "control: the drum clip");
            const int nl = 1 + rnd(3);
            for (int k = 0; k < nl; k++) {
                const int l = c ? 6 + 2 * k : 1 + 2 * k;
                drum_lane_t *ln = dl_w(inst, dc, l);
                HX_ASSERT(ln, "control: a lane");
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
                    if (fx && rnd(2)) {
                        ln->pfx_params.repeat_times = 1 + (int)rnd(3); ln->pfx_params.delay_level = 50 + (int)rnd(70);
                        ln->pfx_params.delay_time_idx = (int)rnd(10); ln->pfx_params.delay_retrig = (int)rnd(2);
                    }
                }
                dn += snprintf(desc + dn, sizeof desc - dn, " [c%d l%d n%u tps%d L%d ls%d dir%d aud%d q%d v%d g%d d%d]", c, l,
                               ln->midi_note, tps, L, ls, dir, aud, ln->pfx_params.quantize, ln->pfx_params.velocity_offset,
                               ln->pfx_params.gate_time, ln->pfx_params.repeat_times);
            }
        }
        const int nr = 2 + rnd(3);
        int at = (int)rnd(4), last_end = 0;
        for (int i = 0; i < nr; i++) {
            const int len = 1 + rnd(24), src = rnd(2), loop = rnd(3) != 0;
            song_put_live(h, 2, src, at, len, loop);
            const int ri = inst->song.rg_n[2] - 1;
            const int off = rnd(3) ? 0 : (int)rnd(12);
            if (off) { char v[32]; snprintf(v, sizeof v, "2 %d %d", ri, off); hx_set_param(h, "song_rgoff", v); }
            dn += snprintf(desc + dn, sizeof desc - dn, " | r%d@%d+%d c%d loop%d off%d", i, at, len, src, loop, off);
            last_end = at + len;
            at = last_end + (rnd(2) ? 0 : (int)rnd(8));
        }
        hx_set_param(h, "t7_c1_step_0_toggle", "40 1");
        song_put(h, 7, 1, last_end, 1, 1);
        play(h, (uint32_t)last_end, g_a, &g_an);
        for (int i = 0; i < g_an; i++) total += !g_a[i].kind;
        flatten(h, 2);
        const int err = inst->song.job_err;
        int bad = err != SONG_JOB_OK || inst->song.rg_n[2] != 1;
        if (!bad) {
            const drum_clip_t *dc = inst->tracks[2].drum_clips[CLIP_HID0 + inst->song.rg[2][0].row];
            if (!dc) bad = 3;
            play(h, (uint32_t)last_end, g_b, &g_bn);
            if (!bad && cmp_tol(fx, 0)) bad = 1;
        }
        if (bad) {
            fails++;
            if (verbose) {
                printf("  seed %d: bad %d err %d regions %d%s\n", seed, bad, err, inst->song.rg_n[2], desc);
                if (bad == 1) cmp_tol(fx, 1);
            }
        }
        hx_destroy(h);
    }
    printf("  flatten drum fuzz %d..%d (echoes %s): %d failed, %ld note-ons compared, %ld echoes a tick off\n", s0, s1, fx ? "on" : "off", fails, total, g_jit);
    return fails;
}

int main(int argc, char **argv) {
    const int s0 = argc > 1 ? atoi(argv[1]) : 1, s1 = argc > 2 ? atoi(argv[2]) : 120;
    const int fx = getenv("FLFX") ? 1 : 0;
    const int fails = fuzz(s0, s1, 1, fx);
    HX_ASSERT(fails == 0, "flatten drum fuzz: every song sounds the same flattened");
    printf("PASS: flatten drum fuzz (seeds %d..%d)\n", s0, s1);
    return 0;
}
