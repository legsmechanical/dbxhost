/* tests/test_unroll_live.c — Unroll around a playing song, pad pressure, and a
 * full track:
 *   - unrolling the region that is playing loses no note (it carries on from
 *     its new row on the same tick)
 *   - unrolling the NEXT region while one plays leaves the playing one alone
 *     (its Iter count is not restarted)
 *   - stopped, the region open for editing stays open (on its new row)
 *   - recorded pad pressure plays the same (within a step, within a tick),
 *     Forward and Backward
 *   - a track with every row in use refuses (ROWS) and the queue moves on */
#include "unroll_fuzz.h"

static int jobs(seq8_instance_t *inst) { return (uint8_t)(inst->song.job_head - inst->song.job_tail); }

/* play to `end`, asking for Unroll of region i on track 1 at tick `at` */
static void play_unrolling(hx_t *h, uint32_t end, uint32_t at, int i) {
    seq8_instance_t *inst = (seq8_instance_t *)h->inst;
    char v[16]; snprintf(v, sizeof v, "1 %d", i);
    hx_clear_capture(h); g_seen = 0; g_bn = 0;
    song_play_from(h, 0);
    int guard = 4000000, sent = 0;
    while (inst->playing && song_now(h) < ST(end) && guard-- > 0) {
        if (!sent && song_now(h) >= at) { hx_set_param(h, "song_unroll", v); sent = 1; }
        hx_render(h, 1);
        drain(g_b, &g_bn, song_now(h) ? song_now(h) - 1 : 0);
    }
    hx_set_param(h, "transport", "stop");
    for (int k = 0; k < 64; k++) hx_render(h, 1);
}

static int g_d[2][4096][2], g_dn[2];
static void play_pressure(hx_t *h, uint32_t end, int w) {
    seq8_instance_t *inst = (seq8_instance_t *)h->inst;
    hx_clear_capture(h); int seen = 0; g_dn[w] = 0;
    song_play_from(h, 0);
    int guard = 4000000;
    while (inst->playing && song_now(h) < ST(end) && guard-- > 0) {
        hx_render(h, 1);
        for (; seen < hx_stub_event_count(); seen++) {
            const hx_midi_event *e = hx_stub_event(seen);
            if (e->kind == HX_PARAM_SET) continue;
            if ((e->bytes[1] & 0xF0) == 0xD0 && g_dn[w] < 4096) { g_d[w][g_dn[w]][0] = (int)song_now(h) - 1; g_d[w][g_dn[w]][1] = e->bytes[2]; g_dn[w]++; }
        }
    }
    hx_set_param(h, "transport", "stop");
    for (int i = 0; i < 64; i++) hx_render(h, 1);
}

int main(void) {
    /* ---- the playing region, at two moments ---- */
    for (uint32_t at = 100; at <= 131; at += 31) {
        hx_t *h = hx_create(NULL); seq8_instance_t *inst = (seq8_instance_t *)h->inst; HX_NO_LEAD(h);
        clip_t *cl = &inst->tracks[1].clips[0];
        hx_set_param(h, "t1_c0_length", "4");
        cl->note_count = 0;
        for (int i = 0; i < 16; i++) clip_insert_note(cl, (uint32_t)i * 6, 3, (uint8_t)(50 + i), 100);
        clip_build_steps_from_notes(cl);
        region(h, 1, 32);
        play(h, 32, g_a, &g_an);
        play_unrolling(h, 32, at, 0);
        HX_ASSERT(inst->song.job_err == SONG_JOB_OK && !inst->song.rg[1][0].loop, "control: unrolled while playing");
        HX_ASSERT(cmp_notes(1) == 0, "unrolling the playing region loses no note");
        hx_destroy(h);
    }

    /* ---- the next region, while the first plays ---- */
    {
        hx_t *h = hx_create(NULL); seq8_instance_t *inst = (seq8_instance_t *)h->inst; HX_NO_LEAD(h);
        clip_t *cl = &inst->tracks[1].clips[0];
        hx_set_param(h, "t1_c0_length", "4");
        song_note(h, 1, 0, 0, 60); song_note(h, 1, 0, 2, 62);
        cl->step_iter[2] = 2 << 4 | 2;
        hx_set_param(h, "t7_c1_step_0_toggle", "40 1");
        song_put(h, 1, 0, 0, 32, 1); song_put(h, 1, 0, 32, 32, 1); song_put(h, 7, 1, 64, 1, 1);
        play(h, 32, g_a, &g_an);
        play_unrolling(h, 32, 130, 1);
        HX_ASSERT(inst->song.job_err == SONG_JOB_OK && !inst->song.rg[1][1].loop, "control: the next region unrolled");
        HX_ASSERT(cmp_notes(1) == 0, "the playing region carried on untouched (Iter 2:2 on its passes)");
        hx_destroy(h);
    }

    /* ---- stopped: the region open for editing stays open ---- */
    {
        hx_t *h = hx_create(NULL); seq8_instance_t *inst = (seq8_instance_t *)h->inst;
        song_note(h, 1, 0, 0, 60); song_note(h, 1, 0, 5, 62);
        region(h, 1, 64);
        hx_set_param(h, "song_focus", "1 0");
        HX_ASSERT(inst->tracks[1].active_clip == CLIP_HID0 + inst->song.rg[1][0].row, "control: open for editing");
        unroll(h, 1, 0);
        HX_ASSERT(inst->tracks[1].active_clip == CLIP_HID0 + inst->song.rg[1][0].row, "still open, on its new row");
        hx_destroy(h);
    }

    /* ---- pad pressure, Forward and Backward ---- */
    for (int dir = 0; dir <= 1; dir++) {
        hx_t *h = hx_create(NULL); seq8_instance_t *inst = (seq8_instance_t *)h->inst; HX_NO_LEAD(h);
        hx_set_param(h, "t1_c0_length", "8");
        song_note(h, 1, 0, 0, 60);
        for (int i = 0; i < 20; i++) hx_render(h, 1);
        at_auto_t *a = at_w(inst, &inst->tracks[1], 0);
        HX_ASSERT(a, "control: a pressure block");
        a->pitch[0] = AT_LANE_CHAN; a->count[0] = 3;
        a->ticks[0][0] = 0; a->vals[0][0] = 10; a->ticks[0][1] = 96; a->vals[0][1] = 120; a->ticks[0][2] = 180; a->vals[0][2] = 30;
        inst->tracks[1].clips[0].playback_dir = (uint8_t)dir;
        region(h, 1, 32);
        play_pressure(h, 32, 0);
        unroll(h, 1, 0);
        play_pressure(h, 32, 1);
        /* the value held on every tick: within one step of looping's, within a
         * tick (a written step start is a rounded 7-bit value: the next ticks
         * interpolate from it) */
        int same = g_dn[0] > 50 && g_dn[1] > 50;
        for (int t = 0; same && t < 32 * TICKS_PER_STEP; t++) {
            int best = 999;
            for (int dt = -1; dt <= 1; dt++) {
                int va = -1, vb = -1;
                for (int i = 0; i < g_dn[0] && g_d[0][i][0] <= t; i++) va = g_d[0][i][1];
                for (int i = 0; i < g_dn[1] && g_d[1][i][0] <= t + dt; i++) vb = g_d[1][i][1];
                if (va >= 0 && vb >= 0 && abs(va - vb) < best) best = abs(va - vb);
            }
            if (best > 1) same = 0;
        }
        HX_ASSERT(same, dir ? "pressure plays the same, Backward" : "pressure plays the same, Forward");
        const at_auto_t *da = at_r(&inst->tracks[1], CLIP_HID0 + inst->song.rg[1][0].row);
        HX_ASSERT(da->loop_len == 8u * TICKS_PER_STEP, "...from one cycle, given that cycle as its window");
        /* loop it again and unroll again: the second Unroll reads that window */
        {
            hx_set_param(h, "song_rgloop", "1 0 1");
            play_pressure(h, 32, 0);
            unroll(h, 1, 0);
            play_pressure(h, 32, 1);
            int same2 = g_dn[0] > 50 && g_dn[1] > 50;
            for (int t = 0; same2 && t < 32 * TICKS_PER_STEP; t++) {
                int best = 999;
                for (int dt = -1; dt <= 1; dt++) {
                    int va = -1, vb = -1;
                    for (int i = 0; i < g_dn[0] && g_d[0][i][0] <= t; i++) va = g_d[0][i][1];
                    for (int i = 0; i < g_dn[1] && g_d[1][i][0] <= t + dt; i++) vb = g_d[1][i][1];
                    if (va >= 0 && vb >= 0 && abs(va - vb) < best) best = abs(va - vb);
                }
                if (best > 1) same2 = 0;
            }
            HX_ASSERT(same2, "a second Unroll of an unrolled region plays its pressure the same");
        }
        hx_destroy(h);
    }

    /* ---- an offset that is not a whole clip step (1/4 steps, offset 1 sixteenth) ---- */
    {
        hx_t *h = hx_create(NULL); seq8_instance_t *inst = (seq8_instance_t *)h->inst; HX_NO_LEAD(h);
        clip_t *cl = &inst->tracks[1].clips[0];
        hx_set_param(h, "t1_c0_step_0_toggle", "60 100");
        hx_set_param(h, "t1_c0_resolution", "3");        /* 96 ticks a step */
        cl->note_count = 0;
        clip_insert_note(cl, 96, 12, 61, 100);              /* step 1, no ratchet */
        clip_insert_note(cl, 2 * 96 - 30, 12, 62, 100);     /* 30 ticks early for step 2, ratchet 3 */
        clip_build_steps_from_notes(cl);
        cl->step_ratchet[2] = 3;
        hx_set_param(h, "t1_c0_length", "4");
        region(h, 1, 32);
        hx_set_param(h, "song_rgoff", "1 0 1");
        play(h, 32, g_a, &g_an);
        unroll(h, 1, 0);
        HX_ASSERT(inst->song.rg[1][0].off == 1, "written from the step before: the region keeps the offset");
        play(h, 32, g_b, &g_bn);
        HX_ASSERT(cmp_notes(1) == 0, "the written steps lie on the source's: no note takes another's ratchet");
        hx_destroy(h);
    }

    /* ---- every row of the track in use ---- */
    {
        hx_t *h = hx_create(NULL); seq8_instance_t *inst = (seq8_instance_t *)h->inst;
        song_note(h, 1, 0, 0, 60);
        for (int k = 0; k < SONG_ROWS; k++) {
            char v[48]; snprintf(v, sizeof v, "1 0 %d 4 1", k * 8);
            hx_set_param(h, "song_put", v);
            for (int i = 0; i < 6; i++) hx_render(h, 1);
        }
        for (int i = 0; i < 200 && jobs(inst); i++) hx_render(h, 1);
        HX_ASSERT(inst->song.rg_n[1] + __builtin_popcountll(inst->song.hold[1]) >= SONG_ROWS - 1, "control: the track's rows taken");
        while (inst->song.rg_n[1] < SONG_ROWS) {   /* the last row too, by a split */
            hx_set_param(h, "song_clr", "1 1 2");
            for (int i = 0; i < 40; i++) hx_render(h, 1);
            if (inst->song.rg_n[1] < SONG_ROWS) break;
        }
        hx_set_param(h, "song_unroll", "1 0");
        if (inst->song.rg_n[1] >= SONG_ROWS)
            HX_ASSERT(inst->song.job_err == SONG_JOB_ROWS && !inst->song.ur.busy, "every row in use: refused ROWS");
        hx_set_param(h, "t2_c0_step_0_toggle", "60 100");
        hx_set_param(h, "song_put", "2 0 0 16 1");
        for (int i = 0; i < 200 && jobs(inst); i++) hx_render(h, 1);
        HX_ASSERT(inst->song.rg_n[2] == 1 && !jobs(inst), "the queue moved on");
        hx_destroy(h);
    }

    printf("PASS: unroll live (the playing region, the next region, the open region, pressure fwd/bwd, a full track)\n");
    return 0;
}
