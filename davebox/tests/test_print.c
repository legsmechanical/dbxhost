/* tests/test_print.c — what print on placement wrote out, now written by Make
 * unique (print on placement is gone; its write-out — Iter conditions, a
 * direction other than Forward, Audio style, automation lanes — is the unroll
 * engine Make unique runs for every looping copy). What a timeline breaks is
 * written out; what does not (quantize, ratchet, random, play effects) stays
 * live.
 *
 * The reference is the clip linked into the song (a link plays the Session
 * clip itself, live, looping): each case plays that, makes the region unique
 * (the copy written out over the region's whole span), plays it again, and
 * the two must sound the same. Covered:
 *   - fuzz: random clips (directions, styles, resolutions, loop starts,
 *     micro-timing, quantize, Iter of mixed lengths), under offsets (a longer
 *     link with its head cleared) — note-ons exact; and an automation lane at
 *     x1 and /4 to x4, following the clip or with its own window — every CC
 *     within one step within a tick
 *   - Iter 1:2: written out over the span, the copy still loops, quantize
 *     kept live, each note its own micro-timing
 *   - a row of clips linked: each track's copy written forward
 *   - a lane at /2 over a Backward clip; a x4 lane's point between two
 *     output ticks at a step's end
 *   - a written length of a whole 256 steps at quantize 50 */
#include "unroll_fuzz.h"

/* the clip of fuzz seed `seed`, into track 1's Session clip 0; returns a
 * description, and the region's length / offset / loop through the pointers */
static void fuzz_clip(hx_t *h, int seed, char *desc, int *len, int *off, int *loop) {
    static const int TPS[] = { 12, 24, 48, 96, 192, 384 };
    seq8_instance_t *inst = (seq8_instance_t *)h->inst;
    rs = (uint32_t)seed * 2654435761u;
    hx_set_param(h, "t1_c0_step_0_toggle", "60 100");
    clip_t *cl = &inst->tracks[1].clips[0];
    const int tps = TPS[rnd(6)];
    const int L = 1 + rnd(tps >= 96 ? 6 : 14), ls = rnd(3) * rnd(9);
    const int dir = rnd(4), aud = rnd(2);
    cl->note_count = 0;
    cl->ticks_per_step = tps; cl->length = L; cl->loop_start = ls;
    cl->playback_dir = dir; cl->playback_audio_reverse = aud;
    cl->pp_dir_state = initial_pp_dir(dir);
    int dn = snprintf(desc, 600, "tps %d L %d ls %d dir %d aud %d", tps, L, ls, dir, aud);
    const int nn = 1 + rnd(6);
    for (int i = 0; i < nn; i++) {
        const int st = ls + rnd(L);
        const int mi = (int)rnd(tps) - tps / 2;
        int tk = st * tps + mi; if (tk < 0) tk = 0;
        const int gate = 1 + rnd(tps * 3);
        clip_insert_note(cl, tk, gate, 40 + i, 100);
        dn += snprintf(desc + dn, 600 - dn, " n%d@%d(st%d%+d,g%d)", 40 + i, tk, st, mi, gate);
    }
    clip_build_steps_from_notes(cl);
    {
        const int qq = (int)rnd(4), q = qq == 0 ? 0 : qq == 1 ? 100 : (int)rnd(99) + 1;
        cl->pfx_params.quantize = q;
        dn += snprintf(desc + dn, 600 - dn, " q%d", q);
    }
    for (int i = 0; i < 3; i++) if (rnd(2)) {
        const int st = ls + rnd(L), ln = 1 + rnd(4), idx = 1 + rnd(ln);
        cl->step_iter[st] = (uint8_t)(ln << 4 | idx);
        dn += snprintf(desc + dn, 600 - dn, " it[%d]=%d:%d", st, idx, ln);
    }
    *len = 8 + rnd(120);
    const int content = (L * tps + 23) / 24;
    *off = rnd(3) ? rnd(content * 3 + 2) : 0;
    *loop = rnd(4) != 0;
    snprintf(desc + dn, 600 - dn, " len %d off %d loop %d", *len, *off, *loop);
}

/* track 1's clip 0 linked at `off` for `len` steps, launching `off` steps
 * into its content (a longer link, its head cleared); the song plays on to
 * an end marker at off + len */
static void region_off(hx_t *h, int off, int len) {
    region(h, 1, off + len);
    if (off) HX_ASSERT(sv_clr(h, 0, off) == 0, "control: the head cleared");
}
/* Make unique on the region at `at`: track 1's written-out copy (forward, no
 * Iter left, from its top, looping, the region's length), else NULL */
static const clip_t *uniq_copy(hx_t *h, int at, int len, int *err) {
    seq8_instance_t *inst = (seq8_instance_t *)h->inst;
    song_rb_entry_t e;
    *err = sv_unique(h, at);
    if (*err || song_entry_at(h, 1, (uint32_t)at, &e) < 0 || e.slot >= 0 || !e.loop || e.off || e.len != (uint32_t)len) return NULL;
    const clip_t *pc = &inst->tracks[1].clips[CLIP_HID0 + e.row];
    if (pc->playback_dir) return NULL;
    for (int i = 0; i < pc->cap; i++) if (pc->step_iter[i]) return NULL;
    return pc;
}

static int fuzz_print(int s0, int s1, int *ran) {
    int fails = 0;
    for (int seed = s0; seed <= s1; seed++) {
        char desc[600]; int len, off, loop;
        hx_t *h = hx_create(NULL);
        HX_NO_LEAD(h);
        fuzz_clip(h, seed, desc, &len, &off, &loop);
        /* a seed drawn not looping: skipped, since every entry loops (the
         * draw stays, so the seeds do not move) */
        if (!loop) { hx_destroy(h); continue; }
        (*ran)++;
        region_off(h, off, len);
        play(h, (uint32_t)(off + len), g_a, &g_an);
        int err;
        const clip_t *pc = uniq_copy(h, off, len, &err);
        play(h, (uint32_t)(off + len), g_b, &g_bn);
        const int bad = !pc ? -1 : cmp_notes(0);
        if (bad) {
            fails++;
            printf("FAIL seed %d: %s err %d shape %d\n", seed, desc, err, pc != NULL);
            if (bad > 0) cmp_notes(1);
        }
        hx_destroy(h);
    }
    return fails;
}

/* an automation lane over a clip written out */
static int fuzz_print_lanes(int s0, int s1, int rates, int *ran) {
    int fails = 0;
    static const int TPS[] = { 12, 24, 48, 96, 192, 384 };
    for (int seed = s0; seed <= s1; seed++) {
        char desc[400];
        int len = 0, loop = 1, own = 0;
        {
            hx_t *h = hx_create(NULL);
            seq8_instance_t *inst = (seq8_instance_t *)h->inst;
            HX_NO_LEAD(h);
            rs = (uint32_t)seed * 2654435761u;
            hx_set_param(h, "t1_c0_step_0_toggle", "60 100");
            clip_t *cl = &inst->tracks[1].clips[0];
            const int tps = TPS[rnd(6)];
            const int L = 2 + rnd(tps >= 96 ? 5 : 12), ls = rnd(3) * rnd(9);
            const int dir = 1 + rnd(3), aud = rnd(2);       /* never Forward (what a print wrote out) */
            cl->ticks_per_step = tps; cl->length = L; cl->loop_start = ls;
            cl->playback_dir = dir; cl->playback_audio_reverse = aud;
            cl->pp_dir_state = initial_pp_dir(dir);
            cl->note_count = 0; clip_insert_note(cl, ls * tps, 10, 60, 100); clip_build_steps_from_notes(cl);
            if (rnd(2)) cl->step_iter[ls] = 2 << 4 | 1;
            const uint32_t ws = ls * tps, CT = L * tps;
            own = rnd(2);
            const uint32_t ll = own ? 12 * (1 + rnd(CT / 6 + 4)) : 0, lo = own ? (rnd(2) ? 0 : 12 * rnd(8)) : 0;
            const uint32_t pws = own ? lo : ws, pwl = own ? ll : CT;
            int dn = snprintf(desc, sizeof desc, "tps %d L %d ls %d dir %d aud %d own %u+%u", tps, L, ls, dir, aud, lo, ll);
            const int np = 1 + rnd(5);
            for (int i = 0; i < np; i++) {
                const uint32_t tk = pws + rnd(pwl);
                const int val = rnd(16384);
                char v[64]; snprintf(v, sizeof v, "0 cc:20 %u %d", tk, val);
                hx_set_param(h, "t1_pa_set", v);
                dn += snprintf(desc + dn, sizeof desc - dn, " p(%u,%d)", tk, val * 127 / 16383);
            }
            pa_entry_t *e = lane(inst, 1, 0, "cc:20");
            if (!e) { hx_destroy(h); continue; }
            e->loop_len = ll; e->loop_off = lo;
            if (rnd(2)) { e->flags |= PA_FLAG_WRAP_RESET; dn += snprintf(desc + dn, sizeof desc - dn, " RESET"); }
            if (rates) {        /* /4 .. x4 */
                const int rr = (int)rnd(5) - 2;
                e->resolution = rr ? (uint16_t)(PA_RATE_UNITY + rr) : 0;
                dn += snprintf(desc + dn, sizeof desc - dn, " res%+d", rr);
            }
            len = 8 + rnd(120);
            loop = rnd(4) != 0;
            snprintf(desc + dn, sizeof desc - dn, " len %d loop %d", len, loop);
            if (!loop) { hx_destroy(h); continue; }    /* (not looping: every entry loops) */
            (*ran)++;
            region(h, 1, len);
            play(h, (uint32_t)len, g_a, &g_an);
            int err;
            const clip_t *pc = uniq_copy(h, 0, len, &err);
            play(h, (uint32_t)len, g_b, &g_bn);
            const int bad = !pc ? -1 : cmp_cc(20, ST(len) - 1, 0);
            if (bad) {
                fails++;
                printf("FAIL lanes seed %d: %s err %d shape %d\n", seed, desc, err, pc != NULL);
                if (bad > 0) cmp_cc(20, ST(len) - 1, 1);
            }
            hx_destroy(h);
        }
    }
    return fails;
}

int main(void) {
    /* ---- Iter 1:2: written out over the span, quantize live ---- */
    {
        hx_t *h = hx_create(NULL);
        seq8_instance_t *inst = (seq8_instance_t *)h->inst;
        clip_t *cl = &inst->tracks[1].clips[0];
        hx_set_param(h, "t1_c0_step_0_toggle", "60 100");
        hx_set_param(h, "t1_c0_step_4_toggle", "62 100");
        cl->length = 8;
        cl->step_iter[4] = 2 << 4 | 1;
        cl->pfx_params.quantize = 100;
        /* full quantize fires a note on its step whatever its micro-timing:
         * the written note still keeps its own (5 late on step 2; 4 early on
         * step 0, stored at the storage's end) */
        clip_insert_note(cl, 2 * 24 + 5, 12, 64, 100);
        clip_insert_note(cl, cl->cap * 24 - 4, 12, 65, 100);
        clip_build_steps_from_notes(cl);
        HX_ASSERT(sv_link_len(h, 0, 1, 0, 64) == 0, "control: linked");
        int err;
        const clip_t *pc = uniq_copy(h, 0, 64, &err);
        HX_ASSERT(pc, "written out: a copy that loops, its region's length, forward, Iter gone");
        HX_ASSERT(pc->length == 64, "eight passes of 8: the whole span");
        HX_ASSERT(pc->steps[0] && pc->steps[4] && pc->steps[8] && !pc->steps[12] && pc->steps[20] && !pc->steps[28]
                  && pc->steps[52] && !pc->steps[60], "step 4 plays on the odd passes only (1:2)");
        HX_ASSERT(pc->pfx_params.quantize == 100, "quantize stays live");
        {
            int late = 0, early = 0;
            for (int i = 0; i < pc->note_count; i++) {
                const note_t *n = &pc->notes[i];
                if (n->pitch == 64 && n->tick % (8 * 24) == 2 * 24 + 5) late++;
                if (n->pitch == 65 && (n->tick == (uint32_t)pc->cap * 24 - 4 || n->tick % (8 * 24) == 8 * 24 - 4)) early++;
            }
            HX_ASSERT(late == 8 && early == 8, "...and each written note keeps its own micro-timing (5 late, 4 early), every pass");
        }
        hx_destroy(h);
    }

    /* ---- a row of clips linked, made unique: each track's copy written forward ---- */
    {
        hx_t *h = hx_create(NULL);
        seq8_instance_t *inst = (seq8_instance_t *)h->inst;
        hx_set_param(h, "t1_c2_step_0_toggle", "60 100");
        hx_set_param(h, "t1_c2_step_5_toggle", "64 100");
        hx_set_param(h, "t3_c2_step_0_toggle", "50 100");
        inst->tracks[1].clips[2].playback_dir = 1;          /* backward */
        HX_ASSERT(sv_link_row(h, 0, 2) == 0 && sv_len(h, 0, 32) == 0, "control: row 2 linked, 32 steps");
        HX_ASSERT(sv_unique(h, 0) == 0, "control: made unique");
        song_rb_entry_t e1, e3;
        HX_ASSERT(song_entry_at(h, 1, 0, &e1) >= 0 && song_entry_at(h, 3, 0, &e3) >= 0 && e1.slot < 0 && e3.slot < 0
                  && e1.row == e3.row, "a copy on each track, one row index");
        const clip_t *pc = &inst->tracks[1].clips[CLIP_HID0 + e1.row];
        HX_ASSERT(pc->playback_dir == 0 && pc->length == 32, "...written forward over the span");
        HX_ASSERT(pc->steps[pc->length - 1] && pc->steps[pc->length - 6] && !pc->steps[0], "...the backward clip's steps in reverse order");
        hx_destroy(h);
    }

    /* ---- a lane at /2 over a Backward clip ---- */
    {
        hx_t *h = hx_create(NULL);
        seq8_instance_t *inst = (seq8_instance_t *)h->inst;
        HX_NO_LEAD(h);
        clip_t *cl = &inst->tracks[1].clips[0];
        hx_set_param(h, "t1_c0_step_0_toggle", "60 100");
        cl->length = 6;
        cl->playback_dir = 1;
        hx_set_param(h, "t1_pa_set", "0 cc:21 0 1000");
        hx_set_param(h, "t1_pa_set", "0 cc:21 70 15000");
        hx_set_param(h, "t1_pa_set", "0 cc:21 143 4000");
        pa_entry_t *e = lane(inst, 1, 0, "cc:21");
        HX_ASSERT(e, "control: the lane");
        e->resolution = (uint16_t)(PA_RATE_UNITY - 1);      /* half speed: two passes of the clip per lane pass */
        region(h, 1, 60);
        play(h, 60, g_a, &g_an);
        int err;
        const clip_t *pc = uniq_copy(h, 0, 60, &err);
        HX_ASSERT(pc && pc->length == 60, "written out forward over the span");
        play(h, 60, g_b, &g_bn);
        HX_ASSERT(cmp_cc(21, ST(60) - 1, 1) == 0, "...and the lane plays the same values");
        hx_destroy(h);
    }

    /* ---- a x4 lane whose point falls between two output ticks, the later
     * one on a step's end: the value read there is written (Fable's seed) ---- */
    {
        hx_t *h = hx_create(NULL);
        seq8_instance_t *inst = (seq8_instance_t *)h->inst;
        HX_NO_LEAD(h);
        clip_t *cl = &inst->tracks[1].clips[0];
        hx_set_param(h, "t1_c0_step_0_toggle", "60 100");
        cl->ticks_per_step = 12; cl->length = 12; cl->playback_dir = 1; cl->playback_audio_reverse = 1;
        cl->pp_dir_state = initial_pp_dir(1);
        cl->note_count = 0; clip_insert_note(cl, 0, 10, 60, 100); clip_build_steps_from_notes(cl);
        hx_set_param(h, "t1_pa_set", "0 cc:22 141 2000");
        hx_set_param(h, "t1_pa_set", "0 cc:22 143 14000");
        pa_entry_t *e = lane(inst, 1, 0, "cc:22");
        HX_ASSERT(e, "control: the lane");
        e->loop_off = 0; e->loop_len = 300; e->resolution = (uint16_t)(PA_RATE_UNITY + 2);
        region(h, 1, 90);
        play(h, 90, g_a, &g_an);
        int err;
        HX_ASSERT(uniq_copy(h, 0, 90, &err), "control: written out");
        play(h, 90, g_b, &g_bn);
        HX_ASSERT(cmp_cc(22, ST(90) - 1, 1) == 0, "a x4 lane's point at a step's end: the same values");
        hx_destroy(h);
    }

    /* ---- a written length that is a whole 256 steps, quantize 50: a note
     * early for the step after the last fires where it played (stored on a
     * step of its own, not wrapped to step 0) ---- */
    {
        hx_t *h = hx_create(NULL);
        seq8_instance_t *inst = (seq8_instance_t *)h->inst;
        HX_NO_LEAD(h);
        hx_set_param(h, "t1_c0_step_0_toggle", "60 100");
        clip_t *cl = &inst->tracks[1].clips[0];
        cl->note_count = 0; cl->length = 16; cl->playback_dir = 1; cl->pp_dir_state = initial_pp_dir(1);
        clip_insert_note(cl, 24 - 10, 12, 61, 100);      /* 10 early for step 1 */
        clip_insert_note(cl, 5 * 24, 12, 62, 100);
        clip_build_steps_from_notes(cl);
        cl->pfx_params.quantize = 50;
        region(h, 1, 256);
        play(h, 256, g_a, &g_an);
        int err;
        const clip_t *pc = uniq_copy(h, 0, 256, &err);
        HX_ASSERT(pc && pc->length == 256, "control: written out to 256 steps");
        play(h, 256, g_b, &g_bn);
        HX_ASSERT(cmp_notes(1) == 0, "a whole 256 steps, quantize 50: written out as it played");
        hx_destroy(h);
    }

    int n1 = 0, n2 = 0, n3 = 0;
    int f = fuzz_print(1, 160, &n1);
    HX_ASSERT(f == 0, "fuzz: every clip written out plays its linked notes exactly");
    f = fuzz_print_lanes(1, 80, 0, &n2);
    HX_ASSERT(f == 0, "fuzz: an automation lane over a written-out clip plays the same values");
    f = fuzz_print_lanes(241, 300, 1, &n3);      /* (243: a x4 point between two output ticks at a step's end) */
    HX_ASSERT(f == 0, "fuzz: ...at /4 to x4 too");
    HX_ASSERT(n1 > 100 && n2 > 40 && n3 > 30, "control: the looping seeds ran");
    printf("PASS: print's write-out via Make unique (Iter 1:2 over the span, a linked row, a /2 lane, a x4 lane's point, "
           "256 steps at quantize 50; fuzz: %d clips, %d lanes, %d lanes at other rates)\n", n1, n2, n3);
    return 0;
}
