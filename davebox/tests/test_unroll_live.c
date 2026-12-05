/* tests/test_unroll_live.c — the unroll engine around a playing song, pad
 * pressure, and an offset off the clip's step:
 *   - splitting the unique region that is playing (its copy written out
 *     again, swapped in while it plays) loses no note: it carries on from its
 *     new row on the same tick
 *   - splitting the NEXT region while one plays leaves the playing one alone
 *     (its Iter count is not restarted)
 *   - recorded pad pressure plays the same through Make unique (within a
 *     step, within a tick), Forward and Backward; and through a Split of the
 *     unique region, which writes the copy out again from its window
 *   - a link launching partway into a clip step: the copy is written at the
 *     offset itself on a finer step, and no note takes another's ratchet */
#include "unroll_fuzz.h"

/* Play to `end`, sending key k = v once the clock reaches tick `at`; returns
 * the tick the edit was answered on (applied), or ~0u if not while playing. */
static uint32_t play_editing(hx_t *h, uint32_t end, uint32_t at, const char *k, const char *v) {
    seq8_instance_t *inst = (seq8_instance_t *)h->inst;
    hx_clear_capture(h); g_seen = 0; g_bn = 0;
    song_play_from(h, 0);
    int guard = 4000000, sent = 0;
    unsigned seq = 0;
    uint32_t done = ~0u;
    while (inst->playing && song_now(h) < ST(end) && guard-- > 0) {
        if (!sent && song_now(h) >= at) { seq = song_dg(h).jseq; hx_set_param(h, k, v); sent = 1; }
        hx_render(h, 1);
        drain(g_b, &g_bn, song_now(h) ? song_now(h) - 1 : 0);
        if (sent && done == ~0u && song_dg(h).jseq != seq) done = song_now(h);
    }
    HX_ASSERT(sent, "control: the edit was sent while playing");
    hx_set_param(h, "transport", "stop");
    for (int k2 = 0; k2 < 64; k2++) hx_render(h, 1);
    song_jobs_wait(h);
    return done;
}
/* two unique regions where there was one (split at `cut`), each a copy */
static void split_done(hx_t *h, int t, uint32_t a, uint32_t cut, uint32_t b, const char *what) {
    song_rb_entry_t e1, e2;
    HX_ASSERT(song_dg(h).err == SONG_JOB_OK && song_entry_at(h, t, a, &e1) >= 0 && song_entry_at(h, t, cut, &e2) >= 0
              && e1.slot < 0 && e2.slot < 0 && e1.len == cut - a && e2.len == b - cut && e1.row != e2.row, what);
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
        HX_ASSERT(sv_unique(h, 0) == 0, "control: made unique");
        play(h, 32, g_a, &g_an);
        const uint32_t done = play_editing(h, 32, at, "song_split", "16");   /* the playing first half's copy written out again */
        HX_ASSERT(done < ST(16), "control: applied while its first half played");
        split_done(h, 1, 0, 16, 32, "control: split while playing");
        HX_ASSERT(cmp_notes(1) == 0, "rewriting the playing region's copy loses no note");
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
        HX_ASSERT(sv_link_len(h, 0, 1, 0, 32) == 0 && sv_link_len(h, 32, 1, 0, 32) == 0
                  && sv_link_len(h, 64, 7, 1, 1) == 0, "control: two regions of the clip, an end marker");
        HX_ASSERT(sv_unique(h, 32) == 0, "control: the second made unique");
        play(h, 32, g_a, &g_an);
        HX_ASSERT(play_editing(h, 32, 130, "song_split", "48") < ST(32), "control: applied while the first region played");
        split_done(h, 1, 32, 48, 64, "control: the next region split");
        HX_ASSERT(cmp_notes(1) == 0, "the playing region carried on untouched (Iter 2:2 on its passes)");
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
        HX_ASSERT(sv_unique(h, 0) == 0, "control: made unique");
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
        song_rb_entry_t ce;
        HX_ASSERT(song_entry_at(h, 1, 0, &ce) >= 0 && ce.slot < 0, "control: a copy");
        const at_auto_t *da = at_r(&inst->tracks[1], CLIP_HID0 + ce.row);
        HX_ASSERT(da->loop_len == 8u * TICKS_PER_STEP, "...from one cycle, given that cycle as its window");
        /* split it: each half's copy is written out again from the copy,
         * reading that window */
        {
            play_pressure(h, 32, 0);
            HX_ASSERT(sv_split(h, 16) == 0, "control: split");
            split_done(h, 1, 0, 16, 32, "control: two unique halves");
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
            HX_ASSERT(same2, "a copy written out again (Split) plays its pressure the same");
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
        region(h, 1, 33);
        HX_ASSERT(sv_clr(h, 0, 1) == 0, "control: the head cleared");   /* the rest launches one sixteenth in */
        song_rb_entry_t e;
        HX_ASSERT(song_entry_at(h, 1, 1, &e) >= 0 && e.slot == 0 && e.off == 1, "control: a link one sixteenth in");
        play(h, 33, g_a, &g_an);
        HX_ASSERT(sv_unique(h, 1) == 0, "control: made unique");
        HX_ASSERT(song_entry_at(h, 1, 1, &e) >= 0 && e.slot < 0 && e.off == 0
                  && inst->tracks[1].clips[CLIP_HID0 + e.row].ticks_per_step == TICKS_PER_STEP,
                  "written from the offset itself, on a step that divides it (1/16)");
        play(h, 33, g_b, &g_bn);
        HX_ASSERT(cmp_notes(1) == 0, "the written steps lie on the source's: no note takes another's ratchet");
        hx_destroy(h);
    }

    printf("PASS: unroll live (the playing region split, the next region split, pressure fwd/bwd through Make unique and Split, "
           "an offset off the clip's step)\n");
    return 0;
}
