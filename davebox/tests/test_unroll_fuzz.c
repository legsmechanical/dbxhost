/* tests/test_unroll_fuzz.c — Make unique's written-out copy, random clips
 * (fixed seeds): each is linked (the clip playing live, looping), played,
 * made unique (its copy written out by the unroll engine), played again, and
 * must sound the same. An offset: a longer link with its head cleared, so the
 * rest launches that far into the clip.
 *   notes: every direction and style, clip resolutions 1/32..1/1, loop start
 *          not 0, region offsets up to three passes, micro-timing early and
 *          late, Iter conditions of mixed cycle lengths — note-ons exact
 *   lanes: one automation lane at x1, following the clip or with its own
 *          window, Wrap Carry or Reset, offsets and loop starts — every CC
 *          within one step within one tick
 * (Lanes at other rates are checked by test_unroll's cases; their last few
 * ticks after a pingpong turn are a known small difference.) */
#include "unroll_fuzz.h"

/* track 1's clip 0 linked at `off` for `len` steps, launching `off` steps
 * into its content (the song plays on to off + len) */
static void region_off(hx_t *h, int off, int len) {
    region(h, 1, off + len);
    if (off) HX_ASSERT(sv_clr(h, 0, off) == 0, "control: the head cleared");
}
/* Make unique on the region at `off`: its error, else -1 when track 1 did
 * not get a written-out copy (forward, from its top, looping) */
static int uniq_at(hx_t *h, int off, int *row) {
    seq8_instance_t *inst = (seq8_instance_t *)h->inst;
    const int err = sv_unique(h, off);
    song_rb_entry_t e;
    *row = -1;
    if (err) return err;
    if (song_entry_at(h, 1, (uint32_t)off, &e) < 0 || e.slot >= 0 || !e.loop || e.off) return -1;
    *row = e.row;
    return inst->tracks[1].clips[CLIP_HID0 + e.row].playback_dir ? -1 : 0;
}

static int fuzz_notes(int s0, int s1) {
    const int micro = 1, fdir = -1, faud = -1, tpsmode = 1, offmode = 1, lsmode = 1;
    int fails = 0;
    static const int TPS[] = { 12, 24, 48, 96, 192, 384 };
    for (int seed = s0; seed <= s1; seed++) {
        rs = (uint32_t)seed * 2654435761u;
        hx_t *h = hx_create(NULL);
        seq8_instance_t *inst = (seq8_instance_t *)h->inst;
        HX_NO_LEAD(h);
        hx_set_param(h, "t1_c0_step_0_toggle", "60 100");
        clip_t *cl = &inst->tracks[1].clips[0];
        int tps = tpsmode ? TPS[rnd(6)] : 24;
        int L = 1 + rnd(tps >= 96 ? 6 : 14), ls = lsmode ? rnd(3) * rnd(9) : 0;
        int dir = fdir >= 0 ? fdir : rnd(4), aud = faud >= 0 ? faud : rnd(2);
        cl->note_count = 0;
        cl->ticks_per_step = tps; cl->length = L; cl->loop_start = ls;
        cl->playback_dir = dir; cl->playback_audio_reverse = aud;
        cl->pp_dir_state = initial_pp_dir(dir);
        int nn = 1 + rnd(6);
        char desc[512]; int dn = 0;
        for (int i = 0; i < nn; i++) {
            int st = ls + rnd(L);
            int mi = micro == 1 ? (int)rnd(tps) - tps / 2 : micro == 2 ? (int)rnd(tps / 2) : 0;
            int tk = st * tps + mi; if (tk < 0) tk = 0;
            int gate = 1 + rnd(tps * 3);
            clip_insert_note(cl, tk, gate, 40 + i, 100);
            dn += snprintf(desc + dn, sizeof desc - dn, " n%d@%d(st%d%+d,g%d)", 40 + i, tk, st, mi, gate);
        }
        clip_build_steps_from_notes(cl);
        {   /* quantize: off, full, or partway (kept live in the written clip) */
            const int qq = (int)rnd(4), q = qq == 0 ? 0 : qq == 1 ? 100 : (int)rnd(99) + 1;
            cl->pfx_params.quantize = q;
            dn += snprintf(desc + dn, sizeof desc - dn, " q%d", q);
        }
        for (int i = 0; i < 3; i++) if (rnd(2)) {
            int st = ls + rnd(L), len = 1 + rnd(4), idx = 1 + rnd(len);
            cl->step_iter[st] = len << 4 | idx;
            dn += snprintf(desc + dn, sizeof desc - dn, " it[%d]=%d:%d", st, idx, len);
        }
        int len = 8 + rnd(90);
        int content = (L * tps + 23) / 24;
        int off = offmode ? (rnd(3) ? rnd(content * 3 + 2) : 0) : 0;
        region_off(h, off, len);
        play(h, off + len, g_a, &g_an);
        int row;
        const int err = uniq_at(h, off, &row);
        play(h, off + len, g_b, &g_bn);
        int bad = err ? -1 : cmp_notes(0);
        if (bad) {
            fails++;
            printf("FAIL seed %d: tps %d L %d ls %d dir %d aud %d len %d off %d err %d:%s\n", seed, tps, L, ls, dir, aud, len, off, err, desc);
            if (bad > 0) cmp_notes(1);
        }
        hx_destroy(h);
    }
    return fails;
}

static int E(const char *n, int d) { (void)n; return d; }
static int fuzz_lanes(int s0, int s1, int ownmode, int resetmode) {
    const int fdir = -1, faud = -1, tpsmode = 1, offmode = 1, lsmode = 1, ratemode = 0, verbose = 1, outside = 1;
    int fails = 0;
    static const int TPS[] = { 12, 24, 48, 96, 192, 384 };
    for (int seed = s0; seed <= s1; seed++) {
        rs = (uint32_t)seed * 2654435761u;
        hx_t *h = hx_create(NULL);
        seq8_instance_t *inst = (seq8_instance_t *)h->inst;
        HX_NO_LEAD(h);
        hx_set_param(h, "t1_c0_step_0_toggle", "60 100");
        clip_t *cl = &inst->tracks[1].clips[0];
        int tps = tpsmode ? TPS[rnd(6)] : 24;
        int L = E("LMIN", 2) + rnd(tps >= 96 ? 5 : 12), ls = lsmode ? rnd(3) * rnd(9) : 0;
        int dir = fdir >= 0 ? fdir : rnd(4), aud = faud >= 0 ? faud : rnd(2);
        cl->ticks_per_step = tps; cl->length = L; cl->loop_start = ls;
        cl->playback_dir = dir; cl->playback_audio_reverse = aud;
        cl->pp_dir_state = initial_pp_dir(dir);
        cl->note_count = 0; clip_insert_note(cl, ls * tps, 10, 60, 100); clip_build_steps_from_notes(cl);
        uint32_t ws = ls * tps, CT = L * tps;
        char desc[600]; int dn = 0;
        int rate = ratemode == 1 ? (rnd(2) ? 3 + rnd(5) : 0) : ratemode > 1 ? (rnd(4) ? ratemode : 0) : 0; rnd(1);
        int own = ownmode ? rnd(2) : 0;
        uint32_t ll = own ? 12 * (1 + rnd(CT / 6 + 4)) : 0, lo = own ? (rnd(2) ? 0 : 12 * rnd(8)) : 0;
        uint32_t pws = own ? lo : (rate ? 0 : ws), pwl = own ? ll : CT;
        int np = 1 + rnd(5);
        for (int i = 0; i < np; i++) {
            uint32_t tk = pws + rnd(pwl);
            if (outside && !rnd(4)) tk = rnd(pws + pwl + 100);
            int val = rnd(16384);
            char v[64]; snprintf(v, sizeof v, "0 cc:20 %u %d", tk, val);
            hx_set_param(h, "t1_pa_set", v);
            dn += snprintf(desc + dn, sizeof desc - dn, " p(%u,%d)", tk, val * 127 / 16383);
        }
        pa_entry_t *e = lane(inst, 1, 0, "cc:20");
        if (!e) { printf("seed %d: no lane\n", seed); hx_destroy(h); continue; }
        e->resolution = rate; e->loop_len = ll; e->loop_off = lo;
        if (resetmode && rnd(2)) { e->flags |= PA_FLAG_WRAP_RESET; dn += snprintf(desc + dn, sizeof desc - dn, " RESET"); }
        dn += snprintf(desc + dn, sizeof desc - dn, " n=%d", e->count);
        int len = 8 + rnd(90);
        int content = (L * tps + 23) / 24;
        int off = offmode ? (rnd(3) ? rnd(content * 3 + 2) : 0) : 0;
        region_off(h, off, len);
        play(h, off + len, g_a, &g_an);
        int row;
        const int err = uniq_at(h, off, &row);
        pa_entry_t *d = row >= 0 ? lane(inst, 1, CLIP_HID0 + row, "cc:20") : NULL;
        play(h, off + len, g_b, &g_bn);
        int bad = err ? -1 : cmp_cc(20, ST(off + len) - 1, 0);
        if (bad) {
            fails++;
            printf("%sFAIL seed %d: tps %d L %d ls %d dir %d aud %d len %d off %d rate %d own %u+%u err %d W %u cnt %d:%s\n", (d && d->loop_len == ST(len)) ? "WEQR " : "", seed, tps, L, ls, dir, aud, len, off, rate, lo, ll, err, d ? d->loop_len : 0, d ? d->count : -1, desc);
            if (bad > 0 && verbose) cmp_cc(20, ST(off + len) - 1, 1);
        }
        hx_destroy(h);
    }
    return fails;
}

int main(void) {
    int f = fuzz_notes(1, 120);
    HX_ASSERT(f == 0, "notes: every region made unique plays its linked notes exactly");
    f = fuzz_lanes(1, 60, 0, 1);
    HX_ASSERT(f == 0, "lanes following the clip: the same values");
    f = fuzz_lanes(61, 120, 1, 1);
    HX_ASSERT(f == 0, "lanes with their own window: the same values");
    printf("PASS: unroll fuzz (120 note clips, 120 lanes: linked and made unique sound the same)\n");
    return 0;
}
