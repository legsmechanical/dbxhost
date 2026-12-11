/* tests/test_bake_grown.c — Bake of a clip grown past 256 steps.
 *
 * The SPI thread never allocates, and a long clip's bake needs more room than
 * its static buffers and more time than a block: it is a job. The clip grows
 * as far as the result reaches, its Undo step's room is made, the feeder
 * bakes it on the heap, and the SPI thread writes the result once the clip is
 * still what was baked. `bake_ready` answers "<seq> <state>" (1 done, 0
 * working, -1 refused). Checked:
 *   - a 1,024-step clip with more than 512 notes bakes whole: every note past
 *     bar 16 and past 512 notes, its effect (Velocity) written in, the clip
 *     still 1,024 steps; Undo puts it back, Redo again
 *   - a bake that unrolls past what the clip holds (2 loops of 600 steps)
 *     grows it: 1,200 steps, the second pass a copy of the first
 *   - a 16-bar clip baked 4x: 64 bars (grown), not cut to 16
 *   - an edit landing after the feeder baked and before the result is
 *     written: baked again, the edit in the result
 *   - a drum lane grown to 1,024 steps baked over 2 loops (it grows to
 *     2,048), and its whole drum clip: a 16-step lane hit across the 1,024
 *     steps grows to hold them, a lane left empty does not; Undo each
 *   - a 256-step clip's bake answers at once
 *   - the song's memory refusing the room: -1, the clip as it was */
#include "harness.h"

#define CAP 1024
#define ST(n) ((uint32_t)(n) * TICKS_PER_STEP)

static int active_notes(const clip_t *cl) {
    int n = 0;
    for (int i = 0; i < cl->note_count; i++) n += cl->notes[i].active;
    return n;
}
static int vel_at(const clip_t *cl, uint32_t tick) {
    for (int i = 0; i < cl->note_count; i++) if (cl->notes[i].active && cl->notes[i].tick == tick) return cl->notes[i].vel;
    return -1;
}

static unsigned g_seq = 10;
/* bake (M: 0 melodic, 1 drum lane L, 2 drum clip), then wait for its answer:
 * 1 done, -1 refused, 0 never answered */
static int bake_m(hx_t *h, int t, int c, int m, int loops, int lane) {
    char v[64], ok[32], no[32];
    snprintf(v, sizeof v, "%d %d %d %d %d 0 %u", t, c, m, loops, lane, ++g_seq);
    hx_set_param(h, "bake", v);
    snprintf(ok, sizeof ok, "%u 1", g_seq);
    snprintf(no, sizeof no, "%u -1", g_seq);
    for (int k = 0; k < 400; k++) {
        hx_get_param(h, "bake_ready", v, sizeof v);
        if (!strcmp(v, ok)) return 1;
        if (!strcmp(v, no)) return -1;
        hx_render(h, 1);
    }
    return 0;
}
static int bake(hx_t *h, int t, int c, int loops) { return bake_m(h, t, c, 0, loops, 0); }

int main(void) {
    hx_t *h = hx_create(NULL);
    HX_ASSERT(h, "create failed");
    seq8_instance_t *I = (seq8_instance_t *)h->inst;
    clip_t *cl = &I->tracks[1].clips[0];

    /* ---- 1,024 steps, more than 512 notes, a Velocity effect ---- */
    HX_ASSERT(clip_grow(cl, CAP), "setup: grown");
    hx_set_param(h, "t1_c0_length", "1024");
    for (uint32_t s = 0; s < 1000; s++) clip_insert_note(cl, ST(s), 6, (uint8_t)(50 + s % 7), 100);
    clip_build_steps_from_notes(cl);
    const int n0 = active_notes(cl);
    hx_set_param(h, "t1_c0_pfx_set", "noteFX_velocity -20");
    HX_ASSERT(n0 > MAX_NOTES_PER_CLIP && vel_at(cl, ST(900)) == 100, "setup: past 512 notes, a note at step 900");
    hx_render(h, CB_GRACE_PASSES + 4);

    HX_ASSERT(bake(h, 1, 0, 1) == 1, "the bake is done");
    HX_ASSERT(cl->ext && cl->length == CAP && active_notes(cl) == n0, "baked whole: 1,024 steps, every note");
    HX_ASSERT(vel_at(cl, ST(900)) == 80 && vel_at(cl, ST(3)) == 80 && cl->steps[900], "the effect written in past bar 16");
    HX_ASSERT(cl->pfx_params.velocity_offset == 0, "...and the effect itself gone (baked)");
    hx_set_param(h, "undo_restore", "1");
    HX_ASSERT(active_notes(cl) == n0 && vel_at(cl, ST(900)) == 100 && cl->pfx_params.velocity_offset == -20,
              "Undo puts the clip back as it was, its effect too");
    hx_set_param(h, "redo_restore", "1");
    HX_ASSERT(vel_at(cl, ST(900)) == 80 && active_notes(cl) == n0, "Redo bakes it again");
    hx_set_param(h, "undo_restore", "1");

    /* ---- 2 loops of 600 steps: the clip grows to hold 1,200 ---- */
    {
        clip_t *g = &I->tracks[2].clips[0];
        HX_ASSERT(clip_grow(g, CAP), "setup: grown");
        hx_set_param(h, "t2_c0_length", "600");
        hx_set_param(h, "t2_c0_step_5_toggle", "60 100");
        hx_set_param(h, "t2_c0_step_590_toggle", "64 100");
        hx_render(h, CB_GRACE_PASSES + 4);
        HX_ASSERT(bake(h, 2, 0, 2) == 1, "the 2-loop bake is done");
        HX_ASSERT(g->ext && g->cap >= 1200 && g->length == 1200, "grown to hold the 1,200 steps");
        HX_ASSERT(g->steps[5] && g->steps[590] && g->steps[605] && g->steps[1190] && active_notes(g) == 4,
                  "the second pass a copy of the first");
        hx_set_param(h, "undo_restore", "1");
        HX_ASSERT(g->length == 600 && active_notes(g) == 2 && !g->steps[605], "Undo puts it back");

        /* the browser editor pulled at the key, before the write: told again
         * when the write lands (its revision moves) */
        char v[32] = "";
        I->lane_pump_inline = 0;
        hx_set_param(h, "bake", "2 0 0 2 0 0 79");
        hx_render(h, 2);
        const uint32_t rv = I->rui_content_rev;
        I->lane_pump_inline = 1;
        for (int k = 0; k < 40 && strcmp(v, "79 1"); k++) { hx_render(h, 1); hx_get_param(h, "bake_ready", v, sizeof v); }
        HX_ASSERT(!strcmp(v, "79 1") && g->length == 1200 && I->rui_content_rev != rv, "the write moves the browser's revision");
        hx_set_param(h, "undo_restore", "1");

        /* lengthened after the feeder baked: grown again for the new reach
         * (1,400 steps), not cut at the room made for the old one */
        I->lane_pump_inline = 0;
        hx_set_param(h, "bake", "2 0 0 2 0 0 80");
        hx_render(h, 2);
        lane_pool_refill(I);                                /* baked at 600 steps */
        hx_set_param(h, "t2_c0_length", "700");
        HX_ASSERT(g->length == 700 && g->cap < 1400, "setup: lengthened past the room made");
        I->lane_pump_inline = 1;
        for (int k = 0; k < 80 && strcmp(v, "80 1"); k++) { hx_render(h, 1); hx_get_param(h, "bake_ready", v, sizeof v); }
        HX_ASSERT(!strcmp(v, "80 1") && g->length == 1400 && g->steps[705] && g->steps[700 + 590],
                  "baked whole at its new length: both passes of 700");
        hx_set_param(h, "undo_restore", "1");
        HX_ASSERT(g->length == 700, "Undo puts it back");
        hx_set_param(h, "t2_c0_length", "600");
    }

    /* ---- a 16-bar clip baked 4x: 64 bars, not cut to 16 ---- */
    {
        clip_t *o = &I->tracks[7].clips[0];
        hx_set_param(h, "t7_c0_length", "256");
        hx_set_param(h, "t7_c0_step_3_toggle", "60 100");
        hx_set_param(h, "t7_c0_step_250_toggle", "64 100");
        HX_ASSERT(!o->ext, "setup: a 256-step clip");
        HX_ASSERT(bake(h, 7, 0, 4) == 1, "the 4x bake is done");
        HX_ASSERT(o->ext && o->length == 1024 && active_notes(o) == 8 && o->steps[3 + 768] && o->steps[250 + 768],
                  "all four passes: 1,024 steps");
        hx_set_param(h, "undo_restore", "1");
        HX_ASSERT(o->length == 256 && active_notes(o) == 2 && o->steps[250], "Undo puts the 16 bars back");
    }

    /* ---- an edit after the feeder baked, before the write: baked again ---- */
    {
        clip_t *e = &I->tracks[3].clips[0];
        char v[32] = "";
        HX_ASSERT(clip_grow(e, CAP), "setup: grown");
        hx_set_param(h, "t3_c0_length", "1024");
        hx_set_param(h, "t3_c0_step_700_toggle", "60 100");
        hx_render(h, CB_GRACE_PASSES + 4);
        I->lane_pump_inline = 0;                           /* the feeder by hand */
        hx_set_param(h, "bake", "3 0 0 1 0 0 77");
        hx_render(h, 2);                                    /* its room: in already */
        lane_pool_refill(I);                                /* the feeder bakes it */
        hx_set_param(h, "t3_c0_step_800_toggle", "62 100"); /* ...and an edit lands */
        hx_render(h, 2);
        hx_get_param(h, "bake_ready", v, sizeof v);
        HX_ASSERT(!strcmp(v, "77 0"), "the result is not written over the edit");
        I->lane_pump_inline = 1;
        for (int k = 0; k < 40 && strcmp(v, "77 1"); k++) { hx_render(h, 1); hx_get_param(h, "bake_ready", v, sizeof v); }
        HX_ASSERT(!strcmp(v, "77 1") && e->steps[700] && e->steps[800] && active_notes(e) == 2,
                  "baked again, the edit in the result");
        hx_set_param(h, "undo_restore", "1");
        /* the key moved instead: what the effects read changed, the notes not */
        I->lane_pump_inline = 0;
        hx_set_param(h, "bake", "3 0 0 1 0 0 78");
        hx_render(h, 2);
        lane_pool_refill(I);                                /* baked in the old key */
        hx_set_param(h, "key", "5");
        hx_render(h, 2);
        hx_get_param(h, "bake_ready", v, sizeof v);
        HX_ASSERT(!strcmp(v, "78 0"), "a result baked in the old key is not written");
        I->lane_pump_inline = 1;
        for (int k = 0; k < 40 && strcmp(v, "78 1"); k++) { hx_render(h, 1); hx_get_param(h, "bake_ready", v, sizeof v); }
        HX_ASSERT(!strcmp(v, "78 1"), "baked again in the new key");
        hx_set_param(h, "key", "0");
    }

    /* ---- a Slicer's REMIX baked over 1,024 steps: its flips on every bar ---- */
    {
        clip_t *s = &I->tracks[6].clips[0];
        I->tracks[6].pad_mode = PAD_MODE_SLICER;             /* (its sample plays no part in the notes) */
        HX_ASSERT(clip_grow(s, CAP), "setup: grown");
        hx_set_param(h, "t6_c0_length", "1024");
        for (uint32_t st = 0; st < CAP; st++) clip_insert_note(s, ST(st), 12, (uint8_t)(AU_NOTE_BASE + st % 16), 100);
        clip_build_steps_from_notes(s);
        hx_set_param(h, "t6_c0_pfx_set", "remix_type 0");
        hx_set_param(h, "t6_c0_pfx_set", "remix_var 24");   /* T1 REVERSE 9: some steps flipped */
        hx_set_param(h, "t6_c0_pfx_set", "remix_on 1");
        hx_render(h, CB_GRACE_PASSES + 4);
        HX_ASSERT(bake(h, 6, 0, 1) == 1 && !s->pfx_params.rmx_on, "the REMIX bake is done, REMIX off");
        int flips = 0, same = 1;
        for (int k = 0; k < 16; k++) {
            flips += s->step_xrev[k] != 0;
            for (int b = 1; b < CAP / 16; b++) if (s->step_xrev[b * 16 + k] != s->step_xrev[k]) same = 0;
        }
        HX_ASSERT(flips > 0 && same && s->steps[1000], "every bar's flips written, past step 256 too");
        hx_set_param(h, "undo_restore", "1");
        int back = s->pfx_params.rmx_on && active_notes(s) == CAP;
        for (int k = 0; k < CAP; k++) if (s->step_xrev[k]) back = 0;
        HX_ASSERT(back, "Undo puts the clip back before its REMIX was applied");
        /* 2x: the clip grows past what slot 0's Undo block holds; the REMIX
         * (and its step) waits for that block before it is applied */
        HX_ASSERT(bake(h, 6, 0, 2) == 1 && s->length == 2 * CAP && !s->pfx_params.rmx_on, "the 2x REMIX bake is done");
        hx_set_param(h, "undo_restore", "1");
        back = s->pfx_params.rmx_on && active_notes(s) == CAP && s->length == CAP;
        for (int k = 0; k < CAP; k++) if (s->step_xrev[k]) back = 0;
        HX_ASSERT(back, "...and Undo puts it back whole too");

        /* ended before its result (8 s, or the memory refused): the REMIX
         * applied for it taken back, and no Undo or Redo left to apply it */
        char v[32] = "";
        I->lane_pump_inline = 0;                           /* the feeder held off */
        hx_set_param(h, "bake", "6 0 0 1 0 0 81");
        hx_render(h, 3);
        hx_get_param(h, "bake_ready", v, sizeof v);
        HX_ASSERT(!strcmp(v, "81 0") && !s->pfx_params.rmx_on, "setup: the REMIX applied, the bake computing");
        hx_set_param(h, "bake_cancel", "1");
        hx_get_param(h, "bake_ready", v, sizeof v);
        back = s->pfx_params.rmx_on && active_notes(s) == CAP && s->length == CAP;
        for (int k = 0; k < CAP; k++) if (s->step_xrev[k]) back = 0;
        HX_ASSERT(!strcmp(v, "81 -1") && back, "ended: the REMIX taken back, the clip as it was");
        hx_set_param(h, "redo_restore", "1");
        HX_ASSERT(s->pfx_params.rmx_on && active_notes(s) == CAP, "...and no Redo puts the REMIX on");

        /* its REMIX undone while the bake computes: applied again, one step */
        hx_set_param(h, "bake", "6 0 0 1 0 0 82");
        hx_render(h, 3);
        HX_ASSERT(!s->pfx_params.rmx_on, "setup: the REMIX applied");
        hx_set_param(h, "undo_restore", "1");
        HX_ASSERT(s->pfx_params.rmx_on, "setup: ...and undone");
        I->lane_pump_inline = 1;
        for (int k = 0; k < 200 && strcmp(v, "82 1"); k++) { hx_render(h, 1); hx_get_param(h, "bake_ready", v, sizeof v); }
        flips = 0;
        for (int k = 0; k < 16; k++) flips += s->step_xrev[k] != 0;
        HX_ASSERT(!strcmp(v, "82 1") && !s->pfx_params.rmx_on && flips > 0, "baked with its REMIX applied again");
        hx_set_param(h, "undo_restore", "1");
        back = s->pfx_params.rmx_on && active_notes(s) == CAP;
        for (int k = 0; k < CAP; k++) if (s->step_xrev[k]) back = 0;
        HX_ASSERT(back, "...and Undo puts it back before the REMIX");

        /* another edit's step opened meanwhile: that step is left alone (the
         * REMIX stays applied: its own step is gone) */
        hx_set_param(h, "t7_c1_step_2_toggle", "60 100");
        I->lane_pump_inline = 0;
        hx_set_param(h, "bake", "6 0 0 1 0 0 83");
        hx_render(h, 3);
        HX_ASSERT(!s->pfx_params.rmx_on, "setup: the REMIX applied");
        hx_set_param(h, "clip_copy", "7 1 7 2");
        HX_ASSERT(I->tracks[7].clips[2].steps[2], "setup: a copy, its own Undo step");
        hx_set_param(h, "bake_cancel", "1");
        HX_ASSERT(I->tracks[7].clips[2].steps[2] && !s->pfx_params.rmx_on, "ended: the copy's step not undone for it");
        hx_set_param(h, "undo_restore", "1");
        HX_ASSERT(!I->tracks[7].clips[2].steps[2], "...and Undo still the copy's");
        I->lane_pump_inline = 1;
    }

    /* ---- with a unique song region: the bake still waits for its Undo room ---- */
    {
        clip_t *u = &I->tracks[5].clips[2];
        HX_ASSERT(clip_grow(u, CAP), "setup: grown");
        hx_set_param(h, "t5_c2_length", "1024");
        hx_set_param(h, "t5_c2_step_7_toggle", "60 100");
        hx_set_param(h, "t5_c2_step_1000_toggle", "64 100");
        hx_render(h, CB_GRACE_PASSES + 4);
        I->song.prows[5] = 1;                               /* a hidden row the song keeps */
        HX_ASSERT(song_hid_mask(&I->song), "setup: the song holds a hidden row");
        {   /* the clip grown for the result, then no memory for its Undo step: refused */
            char v[32] = "";
            I->lane_pump_inline = 0;
            hx_set_param(h, "bake", "5 2 0 4 0 0 84");
            for (int k = 0; k < 6 && u->cap < 4 * CAP; k++) { hx_render(h, 1); lane_pool_refill(I); hx_render(h, 1); }
            HX_ASSERT(u->cap >= 4 * CAP && u->length == CAP, "setup: grown for the result, not written");
            const size_t saved = g_cb_budget;
            g_cb_budget = __atomic_load_n(&g_cb_bytes, __ATOMIC_RELAXED) + 1;
            I->lane_pump_inline = 1;
            for (int k = 0; k < 200 && strcmp(v, "84 -1") && strcmp(v, "84 1"); k++) { hx_render(h, 1); hx_get_param(h, "bake_ready", v, sizeof v); }
            g_cb_budget = saved;
            g_memo_ub.failed = 0;                           /* (the budget raised: as memory given back) */
            HX_ASSERT(!strcmp(v, "84 -1") && u->length == CAP && active_notes(u) == 2, "no room for its Undo: refused, nothing changed");
            hx_render(h, CB_GRACE_PASSES + 4);
        }
        HX_ASSERT(bake(h, 5, 2, 4) == 1 && u->length == 4 * CAP && active_notes(u) == 8, "the 4x bake is done: 4,096 steps");
        hx_set_param(h, "undo_restore", "1");
        HX_ASSERT(u->length == CAP && active_notes(u) == 2 && u->steps[1000], "Undo puts it back");
        I->song.prows[5] = 0;
    }

    /* ---- a drum lane grown to 1,024 steps: baked whole, 2 loops grow it ---- */
    {
        hx_set_param(h, "t0_l5_note_add", "72 100 12");       /* step 3: track 0 a drum track, lane 5 owned */
        hx_set_param(h, "t0_l9_note_add", "24 100 12");       /* step 1, lane 9: 16 steps */
        HX_ASSERT(I->tracks[0].pad_mode == PAD_MODE_DRUM && lane_grow_request(I, 0, 0, 5, CAP), "setup: lane 5 asked to grow");
        hx_render(h, CB_GRACE_PASSES + 4);
        drum_clip_t *dc = I->tracks[0].drum_clips[0];
        clip_t *l5 = &dc->lane_p[5]->clip;
        HX_ASSERT(l5->ext && l5->cap == CAP, "setup: lane 5 grew");
        l5->length = CAP;
        clip_insert_note(l5, ST(900), 12, I->tracks[0].drum_lane_note[5], 100);
        clip_build_steps_from_notes(l5);
        l5->step_ratchet[900] = 2;                            /* found by the step's own index, past 256 */
        hx_set_param(h, "t0_l5_pfx_set", "velocity_offset -20");
        hx_render(h, CB_GRACE_PASSES + 4);
        HX_ASSERT(bake_m(h, 0, 0, 1, 2, 5) == 1, "the 2-loop lane bake is done");
        l5 = &dc->lane_p[5]->clip;
        HX_ASSERT(l5->ext && l5->cap >= 2 * CAP && l5->length == 2 * CAP && active_notes(l5) == 6,
                  "grown to hold both passes: 2,048 steps, every hit twice (step 900's ratchet in both)");
        HX_ASSERT(vel_at(l5, ST(900)) == 80 && vel_at(l5, ST(900 + CAP)) == 80, "its effect written in, past step 1,024");
        hx_set_param(h, "undo_restore", "1");
        l5 = &dc->lane_p[5]->clip;
        HX_ASSERT(l5->length == CAP && active_notes(l5) == 2 && vel_at(l5, ST(900)) == 100, "Undo puts the lane back");

        /* the whole drum clip: lane 9 (16 steps) tiles the 1,024 and grows to hold it */
        HX_ASSERT(bake_m(h, 0, 0, 2, 1, 0) == 1, "the drum clip bake is done");
        clip_t *l9 = &dc->lane_p[9]->clip;
        l5 = &dc->lane_p[5]->clip;
        HX_ASSERT(l5->length == CAP && vel_at(l5, ST(900)) == 80 && active_notes(l5) == 3, "lane 5 baked whole, its ratchet too");
        HX_ASSERT(l9->ext && l9->length == CAP && l9->steps[1] && l9->steps[1 + 16 * 50] && active_notes(l9) == CAP / 16,
                  "lane 9 grown to 1,024 steps, its hit on every pass");
        HX_ASSERT(dc->lane_p[20]->clip.length <= SEQ_STEPS && !dc->lane_p[20]->clip.ext, "a lane it leaves empty is not grown");
        hx_set_param(h, "undo_restore", "1");
        l9 = &dc->lane_p[9]->clip; l5 = &dc->lane_p[5]->clip;
        HX_ASSERT(l9->length == 16 && active_notes(l9) == 1 && !l9->steps[17] && vel_at(l5, ST(900)) == 100,
                  "Undo puts every lane back");
        /* 2 loops: lane 12, its window filling its storage (512 of 512),
         * grows to 2,048 once baked — and the clip it was baked from still
         * hashes the same */
        HX_ASSERT(lane_grow_request(I, 0, 0, 12, 512), "setup: lane 12 asked to grow");
        hx_render(h, CB_GRACE_PASSES + 4);
        {
            clip_t *l12 = &dc->lane_p[12]->clip;
            HX_ASSERT(l12->ext && l12->cap == 512, "setup: lane 12 grew to 512");
            l12->length = 512;
            clip_insert_note(l12, ST(400), 12, I->tracks[0].drum_lane_note[12], 100);
            clip_build_steps_from_notes(l12);
            hx_render(h, 2);
        }
        HX_ASSERT(bake_m(h, 0, 0, 2, 2, 0) == 1 && I->bk_tries == 0 && dc->lane_p[12]->clip.steps[400 + 1536],
                  "the 2-loop drum clip bake is done, baked once (the lanes grown for it read as no edit)");
        l5 = &dc->lane_p[5]->clip;
        HX_ASSERT(l5->length == 2 * CAP && l5->steps[900 + CAP], "lane 5 baked over both passes");
        hx_set_param(h, "undo_restore", "1");
        l5 = &dc->lane_p[5]->clip;
        HX_ASSERT(l5->length == CAP && active_notes(l5) == 2, "Undo puts it back");
    }

    /* ---- a 256-step clip: at once ---- */
    hx_set_param(h, "t4_c0_step_3_toggle", "60 100");
    {
        char v[32] = "";
        hx_set_param(h, "bake", "4 0 0 1 0 0 88");
        hx_get_param(h, "bake_ready", v, sizeof v);
        HX_ASSERT(!strcmp(v, "88 1"), "a 256-step clip's bake answers at once");
    }

    /* ---- the song's memory refusing it: -1, nothing changed ---- */
    {
        clip_t *x = &I->tracks[5].clips[0];
        HX_ASSERT(clip_grow(x, 512), "setup: grown");
        hx_set_param(h, "t5_c0_length", "512");
        hx_set_param(h, "t5_c0_step_500_toggle", "60 100");
        hx_set_param(h, "t5_c0_pfx_set", "noteFX_velocity -20");
        hx_render(h, CB_GRACE_PASSES + 4);
        const size_t saved = g_cb_budget;
        g_cb_budget = __atomic_load_n(&g_cb_bytes, __ATOMIC_RELAXED) + 1;
        HX_ASSERT(bake(h, 5, 0, 4) == -1, "refused: bake_ready says -1");
        /* a drum clip whose 16-step lane would grow to 4,096 steps */
        drum_clip_t *dc = I->tracks[0].drum_clips[0];
        HX_ASSERT(bake_m(h, 0, 0, 2, 4, 0) == -1, "a drum clip's bake refused too");
        g_cb_budget = saved;
        HX_ASSERT(x->length == 512 && vel_at(x, ST(500)) == 100 && x->pfx_params.velocity_offset == -20,
                  "a refused bake changed nothing");
        HX_ASSERT(dc->lane_p[9]->clip.length == 16 && active_notes(&dc->lane_p[9]->clip) == 1
                  && vel_at(&dc->lane_p[5]->clip, ST(900)) == 100, "...nor the drum clip's");
    }

    hx_destroy(h);
    printf("PASS: bake grown (a 1,024-step clip past 512 notes baked whole, Undo and Redo; a 2-loop bake grows "
           "the clip; an edit meanwhile is baked in; refused by memory, nothing changed)\n");
    return 0;
}
