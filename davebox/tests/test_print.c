/* tests/test_print.c — a clip placed in the song goes in printed: what a
 * timeline breaks (Iter conditions, a direction other than Forward, Audio
 * style) is written out, what does not (quantize, ratchet, random, play
 * effects) stays live.
 *
 * The reference is the same clip placed with its row left as it is
 * (song_put_live): each case plays that, then the real placement, and the two
 * must sound the same. Covered:
 *   - fuzz: random clips (directions, styles, resolutions, loop starts,
 *     micro-timing, quantize, Iter of mixed lengths), looping or not, under
 *     offsets — note-ons exact; and an automation lane at x1, following the
 *     clip or with its own window — every CC within one step within a tick
 *   - a Forward clip with no Iter is placed as it is (no print)
 *   - Iter 1:2 looping: a two-pass pattern, the region still loops, quantize
 *     kept live
 *   - a scene places printed
 *   - a pattern longer than 64 passes is cut there and says so
 *   - an edit to the row while it prints starts the print again; a deleted
 *     region ends it and lets its rows go
 *   - an Unroll asked while the region prints reads the print */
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

/* place the fuzz clip: live (the reference) or as a placement does */
static void place(hx_t *h, int live, int len, int off, int loop) {
    hx_set_param(h, "t7_c1_step_0_toggle", "40 1");
    if (live) song_put_live(h, 1, 0, 0, len, loop);
    else      song_put(h, 1, 0, 0, len, loop);
    if (off) {
        seq8_instance_t *inst = (seq8_instance_t *)h->inst;
        for (int k = 0; k < 4000 && (inst->song.ur.busy || inst->song.job_head != inst->song.job_tail); k++) hx_render(h, 1);
        if (live) inst->song.rg[1][0].off = (uint32_t)off;
    }
    song_put(h, 7, 1, len, 1, 1);
}

static int fuzz_print(int s0, int s1) {
    int fails = 0;
    for (int seed = s0; seed <= s1; seed++) {
        char desc[600]; int len, off, loop;
        /* the reference: the clip placed as it is, under its offset */
        hx_t *h = hx_create(NULL);
        HX_NO_LEAD(h);
        fuzz_clip(h, seed, desc, &len, &off, &loop);
        place(h, 1, len, off, loop);
        play(h, (uint32_t)len, g_a, &g_an);
        hx_destroy(h);
        /* the placement, printed. An offset is set before it lands: a
         * placement at an offset (a range copy) prints from there */
        h = hx_create(NULL);
        seq8_instance_t *inst = (seq8_instance_t *)h->inst;
        HX_NO_LEAD(h);
        fuzz_clip(h, seed, desc, &len, &off, &loop);
        hx_set_param(h, "t7_c1_step_0_toggle", "40 1");
        if (off) {
            /* a placement at an offset: song_put then song_rgoff would print at
             * 0 first; queue the copy with its offset as a range copy does */
            song_job_push(inst, 1, 0, 0, (uint32_t)len, (uint32_t)off, loop);
            for (int k = 0; k < 4000 && (inst->song.ur.busy || inst->song.job_head != inst->song.job_tail); k++) hx_render(h, 1);
        } else {
            song_put(h, 1, 0, 0, len, loop);
            for (int k = 0; k < 4000 && (inst->song.ur.busy || inst->song.job_head != inst->song.job_tail); k++) hx_render(h, 1);
        }
        const int err = inst->song.job_err;          /* (before the next placement sets it) */
        song_put(h, 7, 1, len, 1, 1);
        const song_rg_t *r = &inst->song.rg[1][0];
        const clip_t *pc = &inst->tracks[1].clips[CLIP_HID0 + r->row];
        /* printed: nothing left that a timeline breaks — unless nothing of it
         * plays (a play-once region whose offset is past its content) */
        const clip_t *sc = &inst->tracks[1].clips[0];
        const int silent = !loop && (uint32_t)off * TICKS_PER_STEP >= (uint32_t)sc->length * sc->ticks_per_step;
        const int shape = r->loop == loop && (silent || (pc->playback_dir == 0 && !song_needs_print(inst, 1, CLIP_HID0 + r->row)));
        play(h, (uint32_t)len, g_b, &g_bn);
        const int bad = (err != SONG_JOB_OK && err != SONG_JOB_LONG) || !shape ? -1 : cmp_notes(0);
        if (bad) {
            fails++;
            printf("FAIL seed %d: %s err %d shape %d\n", seed, desc, err, shape);
            if (bad > 0) cmp_notes(1);
        }
        hx_destroy(h);
    }
    return fails;
}

/* an automation lane at x1 over a printed clip */
static int fuzz_print_lanes(int s0, int s1, int rates) {
    int fails = 0;
    static const int TPS[] = { 12, 24, 48, 96, 192, 384 };
    for (int seed = s0; seed <= s1; seed++) {
        char desc[400];
        int len = 0, off = 0, loop = 1, own = 0;
        for (int pass = 0; pass < 2; pass++) {
            hx_t *h = hx_create(NULL);
            seq8_instance_t *inst = (seq8_instance_t *)h->inst;
            HX_NO_LEAD(h);
            rs = (uint32_t)seed * 2654435761u;
            hx_set_param(h, "t1_c0_step_0_toggle", "60 100");
            clip_t *cl = &inst->tracks[1].clips[0];
            const int tps = TPS[rnd(6)];
            const int L = 2 + rnd(tps >= 96 ? 5 : 12), ls = rnd(3) * rnd(9);
            const int dir = 1 + rnd(3), aud = rnd(2);       /* never Forward: it is printed */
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
            if (!e) { hx_destroy(h); break; }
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
            place(h, pass == 0, len, 0, loop);
            if (pass == 0) { play(h, (uint32_t)len, g_a, &g_an); hx_destroy(h); continue; }
            const int err = inst->song.job_err;
            const clip_t *pc = &inst->tracks[1].clips[CLIP_HID0 + inst->song.rg[1][0].row];
            play(h, (uint32_t)len, g_b, &g_bn);
            const int bad = (err != SONG_JOB_OK || pc->playback_dir) ? -1 : cmp_cc(20, ST(len) - 1, 0);
            if (bad) {
                fails++;
                printf("FAIL lanes seed %d: %s err %d dir %d\n", seed, desc, err, pc->playback_dir);
                if (bad > 0) cmp_cc(20, ST(len) - 1, 1);
            }
            hx_destroy(h);
        }
    }
    return fails;
}

static void wait_jobs(hx_t *h) {
    seq8_instance_t *inst = (seq8_instance_t *)h->inst;
    for (int k = 0; k < 4000 && (inst->song.ur.busy || inst->song.job_head != inst->song.job_tail); k++) hx_render(h, 1);
}

int main(void) {
    /* ---- a Forward clip with no Iter: placed as it is ---- */
    {
        hx_t *h = hx_create(NULL);
        seq8_instance_t *inst = (seq8_instance_t *)h->inst;
        hx_set_param(h, "t1_c0_step_0_toggle", "60 100");
        hx_set_param(h, "t1_c0_step_3_toggle", "62 100");
        inst->tracks[1].clips[0].step_iter[3] = 0x11;      /* 1:1 plays every pass: nothing to print */
        hx_set_param(h, "song_put", "1 0 0 32 1");
        int printed = 0;
        for (int k = 0; k < 40; k++) { hx_render(h, 1); printed |= inst->song.ur.busy; }
        const int row = inst->song.rg[1][0].row;
        HX_ASSERT(inst->song.rg_n[1] == 1 && inst->tracks[1].clips[CLIP_HID0 + row].length == inst->tracks[1].clips[0].length
                  && inst->song.job_head == inst->song.job_tail, "forward, no Iter: placed");
        HX_ASSERT(!printed, "...as it is: never printed");
        hx_destroy(h);
    }

    /* ---- Iter 1:2, looping: a two-pass pattern, quantize live ---- */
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
        song_put(h, 1, 0, 0, 64, 1);
        wait_jobs(h);
        const song_rg_t *r = &inst->song.rg[1][0];
        const clip_t *pc = &inst->tracks[1].clips[CLIP_HID0 + r->row];
        HX_ASSERT(inst->song.job_err == SONG_JOB_OK && r->loop && r->len == 64 && r->off == 0, "printed: still a looping region");
        HX_ASSERT(pc->length == 16 && pc->playback_dir == 0 && pc->step_iter[4] == 0 && pc->step_iter[12] == 0,
                  "two passes of 8, Iter gone");
        HX_ASSERT(pc->steps[0] && pc->steps[4] && pc->steps[8] && !pc->steps[12], "step 4 plays on the first pass only");
        HX_ASSERT(pc->pfx_params.quantize == 100, "quantize stays live");
        {
            int late = 0, early = 0;
            for (int i = 0; i < pc->note_count; i++) {
                const note_t *n = &pc->notes[i];
                if (n->pitch == 64 && (n->tick == 2 * 24 + 5 || n->tick == 10 * 24 + 5)) late++;
                if (n->pitch == 65 && (n->tick == (uint32_t)pc->cap * 24 - 4 || n->tick == 8 * 24 - 4)) early++;
            }
            HX_ASSERT(late == 2 && early == 2, "...and each written note keeps its own micro-timing (5 late, 4 early)");
        }
        hx_destroy(h);
    }

    /* ---- a scene places printed ---- */
    {
        hx_t *h = hx_create(NULL);
        seq8_instance_t *inst = (seq8_instance_t *)h->inst;
        hx_set_param(h, "t1_c2_step_0_toggle", "60 100");
        hx_set_param(h, "t1_c2_step_5_toggle", "64 100");
        hx_set_param(h, "t3_c2_step_0_toggle", "50 100");
        inst->tracks[1].clips[2].playback_dir = 1;          /* backward */
        hx_set_param(h, "song_scene", "2 0 32");
        hx_render(h, 24);
        wait_jobs(h);
        const clip_t *pc = &inst->tracks[1].clips[CLIP_HID0 + inst->song.rg[1][0].row];
        HX_ASSERT(inst->song.rg_n[1] == 1 && inst->song.rg_n[3] == 1 && pc->playback_dir == 0, "a scene: printed forward");
        HX_ASSERT(pc->steps[pc->length - 1] && pc->steps[pc->length - 6] && !pc->steps[0], "...the backward clip's steps in reverse order");
        hx_destroy(h);
    }

    /* ---- longer than 64 passes: cut, and said ---- */
    {
        hx_t *h = hx_create(NULL);
        seq8_instance_t *inst = (seq8_instance_t *)h->inst;
        clip_t *cl = &inst->tracks[1].clips[0];
        hx_set_param(h, "t1_c0_step_0_toggle", "60 100");
        hx_set_param(h, "t1_c0_step_1_toggle", "61 100");
        hx_set_param(h, "t1_c0_step_2_toggle", "62 100");
        cl->length = 4;
        cl->step_iter[0] = 7 << 4 | 1; cl->step_iter[1] = 9 << 4 | 1; cl->step_iter[2] = 11 << 4 | 1;   /* 693 passes */
        song_put(h, 1, 0, 0, 64, 1);
        wait_jobs(h);
        const clip_t *pc = &inst->tracks[1].clips[CLIP_HID0 + inst->song.rg[1][0].row];
        HX_ASSERT(inst->song.job_err == SONG_JOB_LONG && pc->length == 64 * 4 && pc->playback_dir == 0,
                  "693 passes: printed to 64, and said");
        hx_destroy(h);
    }

    /* ---- an edit to the row while it prints: printed again from the edit ---- */
    {
        hx_t *h = hx_create(NULL);
        seq8_instance_t *inst = (seq8_instance_t *)h->inst;
        clip_t *cl = &inst->tracks[1].clips[0];
        hx_set_param(h, "t1_c0_step_0_toggle", "60 100");
        cl->length = 8;
        cl->playback_dir = 1;
        hx_set_param(h, "song_put", "1 0 0 32 1");
        int k;
        for (k = 0; k < 200 && !inst->song.ur.busy; k++) hx_render(h, 1);
        HX_ASSERT(inst->song.ur.busy, "control: printing");
        clip_t *rc = &inst->tracks[1].clips[CLIP_HID0 + inst->song.ur.src_row];
        clip_insert_note(rc, 3 * rc->ticks_per_step, 12, 67, 100);   /* the row edited mid-print */
        clip_build_steps_from_notes(rc);
        wait_jobs(h);
        const clip_t *pc = &inst->tracks[1].clips[CLIP_HID0 + inst->song.rg[1][0].row];
        int has = 0;
        for (int i = 0; i < pc->note_count; i++) has += pc->notes[i].pitch == 67;
        HX_ASSERT(pc->playback_dir == 0 && has == 1 && inst->song.job_err == SONG_JOB_OK, "the edit is in the print");
        HX_ASSERT(!inst->song.hold[1], "...and no row is left held");
        hx_destroy(h);
    }

    /* ---- the region deleted while it prints ---- */
    {
        hx_t *h = hx_create(NULL);
        seq8_instance_t *inst = (seq8_instance_t *)h->inst;
        clip_t *cl = &inst->tracks[1].clips[0];
        hx_set_param(h, "t1_c0_step_0_toggle", "60 100");
        cl->playback_dir = 2;
        hx_set_param(h, "song_put", "1 0 0 32 1");
        for (int k = 0; k < 200 && !inst->song.ur.busy; k++) hx_render(h, 1);
        HX_ASSERT(inst->song.ur.busy, "control: printing");
        hx_set_param(h, "song_rgdel", "1 0");
        wait_jobs(h);
        HX_ASSERT(inst->song.rg_n[1] == 0 && !inst->song.hold[1] && !inst->song.ur.busy, "deleted: the print ends, no row held");
        HX_ASSERT(inst->song.job_err == SONG_JOB_OK, "...quietly: nothing went wrong");
        HX_ASSERT(!(song_hid_mask(&inst->song) & ~0ull) , "...and no song row in use");
        hx_destroy(h);
    }

    /* ---- an Unroll asked while the region prints reads the print ---- */
    {
        hx_t *h = hx_create(NULL);
        seq8_instance_t *inst = (seq8_instance_t *)h->inst;
        HX_NO_LEAD(h);
        clip_t *cl = &inst->tracks[1].clips[0];
        hx_set_param(h, "t1_c0_step_0_toggle", "60 100");
        hx_set_param(h, "t1_c0_step_2_toggle", "62 100");
        cl->length = 4;
        cl->step_iter[2] = 2 << 4 | 2;
        hx_set_param(h, "t7_c1_step_0_toggle", "40 1");
        song_put_live(h, 1, 0, 0, 32, 1);
        song_put(h, 7, 1, 32, 1, 1);
        play(h, 32, g_a, &g_an);
        hx_set_param(h, "song_rgdel", "1 0");
        hx_render(h, 4);
        hx_set_param(h, "song_put", "1 0 0 32 1");
        for (int k = 0; k < 200 && !inst->song.ur.busy; k++) hx_render(h, 1);
        HX_ASSERT(inst->song.ur.busy && inst->song.ur.mode == 1, "control: printing");
        hx_set_param(h, "song_unroll", "1 0");
        wait_jobs(h);
        HX_ASSERT(inst->song.job_err == SONG_JOB_OK && !inst->song.rg[1][0].loop, "the Unroll ran, on the print");
        play(h, 32, g_b, &g_bn);
        HX_ASSERT(cmp_notes(1) == 0, "...and sounds as the clip did");
        hx_destroy(h);
    }

    /* ---- a lane at /2 over a printed Backward clip: the pattern covers its period ---- */
    for (int pass = 0; pass < 2; pass++) {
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
        place(h, pass == 0, 60, 0, 1);
        if (pass == 0) { play(h, 60, g_a, &g_an); hx_destroy(h); continue; }
        const clip_t *pc = &inst->tracks[1].clips[CLIP_HID0 + inst->song.rg[1][0].row];
        HX_ASSERT(pc->playback_dir == 0 && pc->length == 12, "printed over the lane's period: two passes of 6");
        play(h, 60, g_b, &g_bn);
        HX_ASSERT(cmp_cc(21, ST(60) - 1, 1) == 0, "...and the lane plays the same values");
        hx_destroy(h);
    }

    /* ---- a x4 lane whose point falls between two output ticks, the later
     * one on a step's end: the value read there is written (Fable's seed) ---- */
    for (int pass = 0; pass < 2; pass++) {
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
        place(h, pass == 0, 90, 0, 1);
        if (pass == 0) { play(h, 90, g_a, &g_an); hx_destroy(h); continue; }
        play(h, 90, g_b, &g_bn);
        HX_ASSERT(cmp_cc(22, ST(90) - 1, 1) == 0, "a x4 lane's point at a step's end: the same values");
        hx_destroy(h);
    }

    /* ---- a written length that is a whole 256 steps, quantize 50: a note
     * early for the step after the last fires where it played (stored on a
     * step of its own, not wrapped to step 0) — print and Unroll ---- */
    for (int pass = 0; pass < 2; pass++) {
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
        place(h, pass == 0, 256, 0, 1);
        if (pass == 0) { play(h, 256, g_a, &g_an); hx_destroy(h); continue; }
        play(h, 256, g_b, &g_bn);
        HX_ASSERT(cmp_notes(1) == 0, "a whole 256 steps, quantize 50: printed as it played");
        hx_set_param(h, "song_unroll", "1 0");
        wait_jobs(h);
        HX_ASSERT(inst->song.job_err == SONG_JOB_OK && inst->tracks[1].clips[CLIP_HID0 + inst->song.rg[1][0].row].length == 256,
                  "control: unrolled to 256 steps");
        play(h, 256, g_b, &g_bn);
        HX_ASSERT(cmp_notes(1) == 0, "...and unrolled as it played");
        hx_destroy(h);
    }

    /* ---- a region deleted while it prints, and its row let go: a region
     * split in the same moment that takes a row keeps its content ---- */
    {
        hx_t *h = hx_create(NULL);
        seq8_instance_t *inst = (seq8_instance_t *)h->inst;
        hx_set_param(h, "t1_c1_step_0_toggle", "70 100");
        hx_set_param(h, "t1_c1_step_3_toggle", "71 100");
        song_put(h, 1, 1, 100, 64, 1);
        wait_jobs(h);
        hx_set_param(h, "t1_c0_step_0_toggle", "60 100");
        inst->tracks[1].clips[0].playback_dir = 1;
        hx_set_param(h, "song_put", "1 0 0 32 1");
        for (int k = 0; k < 200 && !inst->song.ur.busy; k++) hx_render(h, 1);
        HX_ASSERT(inst->song.ur.busy, "control: printing");
        hx_set_param(h, "song_rgdel", "1 0");
        hx_set_param(h, "song_clr", "1 120 130");
        wait_jobs(h);
        HX_ASSERT(inst->song.rg_n[1] == 2, "control: the other region, split");
        for (int i = 0; i < 2; i++) {
            const song_rg_t *r = &inst->song.rg[1][i];
            HX_ASSERT(inst->tracks[1].clips[CLIP_HID0 + r->row].note_count == 2, "...each half keeps its notes");
        }
        HX_ASSERT(inst->song.rg[1][1].off == 30 && !inst->song.hold[1] && !inst->song.ur.busy, "...its offset; no row held");
        hx_destroy(h);
    }

    /* ---- the printing region split: both halves printed ---- */
    {
        hx_t *h = hx_create(NULL);
        seq8_instance_t *inst = (seq8_instance_t *)h->inst;
        hx_set_param(h, "t1_c0_step_0_toggle", "60 100");
        inst->tracks[1].clips[0].playback_dir = 1;
        hx_set_param(h, "song_put", "1 0 0 64 1");
        for (int k = 0; k < 200 && !inst->song.ur.busy; k++) hx_render(h, 1);
        HX_ASSERT(inst->song.ur.busy, "control: printing");
        hx_set_param(h, "song_clr", "1 20 30");
        wait_jobs(h);
        HX_ASSERT(inst->song.rg_n[1] == 2, "control: split in two");
        for (int i = 0; i < 2; i++)
            HX_ASSERT(inst->tracks[1].clips[CLIP_HID0 + inst->song.rg[1][i].row].playback_dir == 0, "each half printed forward");
        hx_destroy(h);
    }

    int f = fuzz_print(1, 160);
    HX_ASSERT(f == 0, "fuzz: every printed placement plays its clip's notes exactly");
    f = fuzz_print_lanes(1, 80, 0);
    HX_ASSERT(f == 0, "fuzz: an automation lane over a printed clip plays the same values");
    f = fuzz_print_lanes(241, 300, 1);      /* (243: a x4 point between two output ticks at a step's end) */
    HX_ASSERT(f == 0, "fuzz: ...at /4 to x4 too");
    printf("PASS: print on assignment (no print when nothing breaks, Iter 1:2 pattern, scene, cut at 64, "
           "edit mid-print, deleted mid-print, Unroll behind a print, a /2 lane's period, 256 steps at quantize 50, row reuse, a split mid-print; fuzz: 160 clips, 80 lanes, 60 lanes at other rates)\n");
    return 0;
}
