/* tests/unroll_fuzz.h — play a song region, unroll it, play it again, and
 * compare (from Fable's review fuzzers, 2026-11-24): note-ons exactly, a CC
 * within one 7-bit step of what looping played within one tick. */
#ifndef UNROLL_FUZZ_H
#define UNROLL_FUZZ_H
#include "song_test_util.h"
#include "fuzz_golden.h"
#define ST(n) ((uint32_t)(n) * TICKS_PER_STEP)
typedef struct { uint32_t tick; uint8_t kind, a, b; uint32_t blk; uint8_t ch; } ev_t;   /* (ch: the MIDI channel, for pairing a note's on and off) */   /* blk: the audio block it went out in, from the play's start */
static uint32_t g_blk;
#define EV_MAX 65536
static ev_t g_a[EV_MAX], g_b[EV_MAX];
static int g_an, g_bn, g_seen;
static long g_ev_lost;                     /* events a full list dropped: a compare past them means nothing */
/* ...so a unit that dropped any fails, whatever it compared: checked at its
 * exit (a unit that counts them itself, as the Combine fuzz does, fails the
 * seed and clears the count) */
static void ev_lost_check(void) {
    if (!g_ev_lost) return;
    printf("FAIL: %ld events past the capture list (EV_MAX): what was compared is not what played\n", g_ev_lost);
    fflush(stdout);
    _exit(1);
}
__attribute__((constructor)) static void ev_lost_watch(void) { atexit(ev_lost_check); }
/* What a synth would hold: per channel and pitch, the tick the note sounding
 * there started on (an on while it sounds re-attacks it; one off ends it),
 * kept over every play() — its stop too — so a note a play leaves sounding
 * is seen (sn_stuck). */
static uint32_t g_sn_on[16][128];
static uint8_t g_sn[16][128], g_sn_end[16][128];   /* (g_sn_end: a bar past the play's end, before the stop) */
static uint32_t g_sn_tick;
#define SN_GRACE (16u * TICKS_PER_STEP)   /* a bar past the end (play) */
static void sn_track(const hx_midi_event *e) {
    const uint8_t st = e->bytes[1] & 0xF0, ch = e->bytes[1] & 0x0F, p = e->bytes[2] & 0x7F;
    if (st == 0x90 && e->bytes[3] > 0) { g_sn[ch][p] = 1; g_sn_on[ch][p] = g_sn_tick; }
    else if (st == 0x80 || st == 0x90) g_sn[ch][p] = 0;
}
static void drain(ev_t *out, int *n, uint32_t tick) {
    for (; g_seen < hx_stub_event_count(); g_seen++) {
        const hx_midi_event *e = hx_stub_event(g_seen);
        if (e->kind == HX_PARAM_SET) continue;
        g_sn_tick = tick; sn_track(e);
        const uint8_t st = e->bytes[1] & 0xF0;
        if (*n >= EV_MAX) { g_ev_lost++; continue; }
        const uint8_t ch = e->bytes[1] & 0x0F;
        if (st == 0x90 && e->bytes[3] > 0) out[(*n)++] = (ev_t){ tick, 0, e->bytes[2], e->bytes[3], g_blk, ch };
        else if (st == 0xB0) out[(*n)++] = (ev_t){ tick, 1, e->bytes[2], e->bytes[3], g_blk, ch };
        else if (st == 0xD0) out[(*n)++] = (ev_t){ tick, 2, e->bytes[2], 0, g_blk, ch };   /* channel pressure: kind 2, value in a */
        else if (st == 0x80 || st == 0x90) out[(*n)++] = (ev_t){ tick, 3, e->bytes[2], 0, g_blk, ch };   /* note-off: kind 3 */
    }
}
static void play(hx_t *h, uint32_t end, ev_t *out, int *n) {
    seq8_instance_t *inst = (seq8_instance_t *)h->inst;
    hx_clear_capture(h);
    g_seen = 0; *n = 0;
    memset(g_sn, 0, sizeof g_sn);
    song_play_from(h, 0);
    int guard = 4000000;
    g_blk = 0;
    while (inst->playing && song_now(h) < ST(end) && guard-- > 0) {
        hx_render(h, 1);
        g_blk++;
        drain(out, n, song_now(h) ? song_now(h) - 1 : 0);
        /* the stub's capture holds 8192 events: drained, it starts again (a
         * long song's lanes would fill it, and every event after went unseen) */
        if (hx_stub_event_count() > 4096) { hx_clear_capture(h); g_seen = 0; }
    }
    /* what it played, for the seed's golden (fuzz_golden.h): ticks, not blocks */
    for (int i = 0; i < *n; i++) {
        const ev_t *e = &out[i];
        const uint8_t w[8] = { (uint8_t)e->tick, (uint8_t)(e->tick >> 8), (uint8_t)(e->tick >> 16), (uint8_t)(e->tick >> 24),
                               e->kind, e->a, e->b, e->ch };
        fzg_add(w, sizeof w);
    }
    fzg_u32((uint32_t)*n);
    /* A bar more, tracked, not captured: what a note held to the end does
     * then (sn_held) — one ending on its own gate just past the end is not
     * held; one still on a bar later is */
    while (inst->playing && song_now(h) < ST(end) + SN_GRACE && guard-- > 0) {
        hx_render(h, 1);
        g_sn_tick = song_now(h);
        for (; g_seen < hx_stub_event_count(); g_seen++)
            if (hx_stub_event(g_seen)->kind != HX_PARAM_SET) sn_track(hx_stub_event(g_seen));
        if (hx_stub_event_count() > 4096) { hx_clear_capture(h); g_seen = 0; }
    }
    memcpy(g_sn_end, g_sn, sizeof g_sn);
    hx_set_param(h, "transport", "stop");
    for (int i = 0; i < 64; i++) {
        hx_render(h, 1);
        g_sn_tick = song_now(h);
        for (; g_seen < hx_stub_event_count(); g_seen++)   /* (the stop's own: tracked, not captured) */
            if (hx_stub_event(g_seen)->kind != HX_PARAM_SET) sn_track(hx_stub_event(g_seen));
    }
    /* echoes still queued after the stop would sound at the next play's start */
    for (int t = 0; t < NUM_TRACKS; t++) {
        inst->tracks[t].pfx.event_count = 0;
        for (int l = 0; l < DRUM_LANES; l++) inst->tracks[t].drum_lane_pfx[l].event_count = 0;
    }
}
/* A note the last play() left sounding: its stop has run — which ends every
 * note the engine knows is sounding (its queued note-offs go out at once) —
 * and the note is still on. A note legitimately held at the play's end (a
 * long gate, an echo ringing) is ended by the stop; one whose note-off was
 * lost is not, and a synth would hold it. Returns how many; prints them. */
static int sn_stuck(const char *who) {
    int n = 0;
    for (int ch = 0; ch < 16; ch++)
        for (int p = 0; p < 128; p++)
            if (g_sn[ch][p]) {
                if (who) printf("    %s: stuck note ch%d %d from tick %u%s\n", who, ch + 1, p, g_sn_on[ch][p], g_sn_end[ch][p] ? "" : " (struck by the stop)");
                n++;
            }
    return n;
}
/* A note the last play() still held a bar past its end (the stop ended it)
 * that another play of the same song — `ref`, what it had sounding then —
 * had ended: held on too long, a stuck note until Stop. (A bar, so a note
 * ending on its own gate just past the end is not counted: a drum lane's hit
 * at the very end that kept its gate where live an echo cut it short.) */
static int sn_held(const uint8_t ref[16][128], const char *who) {
    int n = 0;
    for (int ch = 0; ch < 16; ch++)
        for (int p = 0; p < 128; p++)
            if (g_sn_end[ch][p] && !g_sn[ch][p] && !ref[ch][p]) {
                if (who) printf("    %s: held to the end, ch%d %d from tick %u\n", who, ch + 1, p, g_sn_on[ch][p]);
                n++;
            }
    return n;
}
static int unroll(hx_t *h, int t, int i) {
    seq8_instance_t *inst = (seq8_instance_t *)h->inst;
    char v[16];
    snprintf(v, sizeof v, "%d %d", t, i);
    hx_set_param(h, "song_unroll", v);
    int k;
    for (k = 0; k < 20000 && (inst->song.ur.busy || inst->song.job_head != inst->song.job_tail); k++) hx_render(h, 1);
    return k;
}
static int evcmp(const void *x, const void *y) {
    const ev_t *a = x, *b = y;
    if (a->tick != b->tick) return a->tick < b->tick ? -1 : 1;
    if (a->kind != b->kind) return a->kind - b->kind;
    if (a->a != b->a) return a->a - b->a;
    return a->b - b->b;
}
/* note-ons compared exactly; returns #mismatches, prints first few */
static int cmp_notes(int verbose) {
    static ev_t A[EV_MAX], B[EV_MAX]; int an = 0, bn = 0, bad = 0;
    for (int i = 0; i < g_an; i++) if (!g_a[i].kind) A[an++] = g_a[i];
    for (int i = 0; i < g_bn; i++) if (!g_b[i].kind) B[bn++] = g_b[i];
    qsort(A, an, sizeof *A, evcmp); qsort(B, bn, sizeof *B, evcmp);
    int i = 0, j = 0;
    while (i < an || j < bn) {
        int c = i >= an ? 1 : j >= bn ? -1 : evcmp(&A[i], &B[j]);
        if (c == 0) { i++; j++; continue; }
        bad++;
        if (verbose && bad <= 6) {
            if (c < 0) printf("    only looping: pitch %u @%u (step %u+%u)\n", A[i].a, A[i].tick, A[i].tick / 24, A[i].tick % 24);
            else       printf("    only unrolled: pitch %u @%u (step %u+%u)\n", B[j].a, B[j].tick, B[j].tick / 24, B[j].tick % 24);
        }
        if (c < 0) i++; else j++;
    }
    if (verbose && bad) printf("    (%d looping, %d unrolled, %d differ)\n", an, bn, bad);
    return bad;
}
static int g_cc_unsent_ok;
static int cc_at(const ev_t *e, int n, uint8_t cc, uint32_t tick) {
    int v = -1;
    for (int i = 0; i < n && e[i].tick <= tick; i++) if (e[i].kind == 1 && e[i].a == cc) v = e[i].b;
    return v;
}
/* CC compare like the test: within 1 value within +-1 tick. returns # bad ticks */
static int cmp_cc(uint8_t cc, uint32_t end, int verbose) {
    int bad = 0;
    /* build per-tick arrays */
    static int16_t va[70000], vb[70000];
    if (end >= 70000) end = 69999;
    int ia = 0, ib = 0, ca = -1, cb = -1;
    for (uint32_t t = 0; t <= end; t++) {
        /* cc 255: channel pressure (kind 2) */
        while (ia < g_an && g_a[ia].tick <= t) { if (cc == 255 ? g_a[ia].kind == 2 : (g_a[ia].kind == 1 && g_a[ia].a == cc)) ca = cc == 255 ? g_a[ia].a : g_a[ia].b; ia++; }
        while (ib < g_bn && g_b[ib].tick <= t) { if (cc == 255 ? g_b[ib].kind == 2 : (g_b[ib].kind == 1 && g_b[ib].a == cc)) cb = cc == 255 ? g_b[ib].a : g_b[ib].b; ib++; }
        va[t] = ca; vb[t] = cb;
    }
    int tol = cc == 255 ? 2 : 1;   /* pressure interpolates in 1/127 fractions: a line restarted at new end points rounds up to 2 apart */
    for (uint32_t t = 0; t <= end; t++) {
        if (va[t] < 0 && vb[t] < 0) continue;
        if (va[t] < 0 && g_cc_unsent_ok) continue;   /* (Flatten: nothing sent yet, the flattened lane sends its rest) */
        int lo = 999, hi = -999;
        int win = 1;
        for (int dt = -win; dt <= win; dt++) {
            int64_t u = (int64_t)t + dt; if (u < 0 || u > end) continue;
            if (va[u] >= 0) { if (va[u] < lo) lo = va[u]; if (va[u] > hi) hi = va[u]; }
        }
        if (va[t] < 0 || vb[t] < 0 || vb[t] < lo - tol || vb[t] > hi + tol) {
            bad++;
            if (verbose && bad <= 6) printf("    cc %u tick %u (step %u+%u): looping %d (%d..%d), unrolled %d\n", cc, t, t / 24, t % 24, va[t], lo, hi, vb[t]);
        }
    }
    if (verbose && bad) printf("    (%d bad ticks of %u)\n", bad, end + 1);
    return bad;
}
static uint32_t rs;
static uint32_t rnd(uint32_t n) { rs = rs * 1664525u + 1013904223u; return n ? (rs >> 8) % n : 0; }
static pa_entry_t *lane(seq8_instance_t *inst, int t, int c, const char *tgt) {
    for (int i = 0; i < PA_MAX_ENTRIES; i++) {
        pa_entry_t *e = &inst->pa_entries[i];
        if (e->used && e->track == t && e->clip == c && !strcmp(inst->pa_targets[e->target], tgt)) return e;
    }
    return NULL;
}
static void region(hx_t *h, int t, int len) {
    hx_set_param(h, "t7_c1_step_0_toggle", "40 1");
    song_put_live(h, t, 0, 0, len, 1);    /* the clip as it plays live */
    song_put(h, 7, 1, len, 1, 1);
}

#endif
