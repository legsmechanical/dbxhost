/* tests/test_scene_bake_grown.c — Scene bake of a row holding a clip grown
 * past 256 steps, or baking past them.
 *
 * A scene bake bakes every track's clip on one row. Inline it holds 256
 * steps: a grown clip was skipped, an unrolled one (or the Conductor's LCM)
 * cut at 16 bars. Such a scene is a bake job, as a long clip's bake is: each
 * melodic clip grows as far as its bake reaches, the row's Undo room is made
 * (a slot per non-drum track, a row-image block per grown drum lane), the
 * feeder bakes copies on the heap, and the SPI thread writes them all in one
 * Undo step once the row still hashes what was baked. `bake_ready` answers
 * the 5th token's sequence number. Checked:
 *   - 2 loops of a row holding a 1,024-step clip, a 256-step clip and a drum
 *     clip with a grown lane: every track baked whole (2,048 / 512 / 2,048
 *     steps), each drum lane it hits grown; Undo puts the row back, Redo again
 *   - Apply Conductor: a 160-step responder under a 256-step Conductor bakes
 *     the full LCM (1,280 steps, 8 passes, each transposed), its responder
 *     flag cleared; Undo brings both back
 *   - a Slicer's REMIX: applied under the bake's step; the job ended before
 *     its result takes it back
 *   - an edit after the feeder baked: baked again, the edit in the result
 *   - the song's memory refusing the room: -1, nothing changed
 *   - a row of 256-step clips bakes inline and answers at once */
#include "harness.h"

#define CAP 1024
#define ST(n) ((uint32_t)(n) * TICKS_PER_STEP)

static int active_notes(const clip_t *cl) {
    int n = 0;
    for (int i = 0; i < cl->note_count; i++) n += cl->notes[i].active;
    return n;
}
static int pitch_at(const clip_t *cl, uint32_t tick) {
    for (int i = 0; i < cl->note_count; i++) if (cl->notes[i].active && cl->notes[i].tick == tick) return cl->notes[i].pitch;
    return -1;
}
static int vel_at(const clip_t *cl, uint32_t tick) {
    for (int i = 0; i < cl->note_count; i++) if (cl->notes[i].active && cl->notes[i].tick == tick) return cl->notes[i].vel;
    return -1;
}
static unsigned bakes_done(hx_t *h) {
    char v[32] = "";
    hx_get_param(h, "bake_au_kept", v, sizeof v);
    return (unsigned)strtoul(v, NULL, 10);
}

/* lane l of drum clip (t, c), owned, `len` steps, a hit at each step in `at` (-1 ends) */
static clip_t *lane_put(seq8_instance_t *I, int t, int c, int l, int len, const int *at) {
    drum_clip_ensure(I, &I->tracks[t], c);
    drum_clip_t *dc = I->tracks[t].drum_clips[c];
    clip_t *cl = &hx_lane_w(dc, l)->clip;
    cl->length = (uint16_t)len;
    for (; *at >= 0; at++) clip_insert_note(cl, ST(*at), 6, dl_r(dc, l)->midi_note, 100);
    clip_build_steps_from_notes(cl);
    cl->active = 1;
    return cl;
}
static const clip_t *lane_of(seq8_instance_t *I, int t, int c, int l) { return &dl_r(I->tracks[t].drum_clips[c], l)->clip; }

static unsigned g_seq = 100;
/* scene bake of row c, then wait for its answer: 1 done, -1 refused, -2 busy,
 * 0 never answered */
static int scene(hx_t *h, int c, int loops, int apply) {
    char v[64], ok[32], no[32], busy[32];
    snprintf(v, sizeof v, "%d %d 0 %d %u", c, loops, apply, ++g_seq);
    hx_set_param(h, "bake_scene", v);
    snprintf(ok, sizeof ok, "%u 1", g_seq);
    snprintf(no, sizeof no, "%u -1", g_seq);
    snprintf(busy, sizeof busy, "%u -2", g_seq);
    for (int k = 0; k < 400; k++) {
        hx_get_param(h, "bake_ready", v, sizeof v);
        if (!strcmp(v, ok)) return 1;
        if (!strcmp(v, no)) return -1;
        if (!strcmp(v, busy)) return -2;
        hx_render(h, 1);
    }
    return 0;
}

int main(void) {
    hx_t *h = hx_create(NULL);
    HX_ASSERT(h, "create failed");
    seq8_instance_t *I = (seq8_instance_t *)h->inst;

    /* ---- row 0, 2 loops: a grown clip, a 16-bar clip, a drum clip ---- */
    {
        clip_t *g = &I->tracks[1].clips[0], *o = &I->tracks[2].clips[0];
        HX_ASSERT(clip_grow(g, CAP), "setup: grown");
        hx_set_param(h, "t1_c0_length", "1024");
        for (uint32_t s = 0; s < 1000; s++) clip_insert_note(g, ST(s), 6, (uint8_t)(50 + s % 7), 100);
        clip_build_steps_from_notes(g);
        hx_set_param(h, "t1_c0_pfx_set", "noteFX_velocity -20");
        const int gn = active_notes(g);
        HX_ASSERT(gn > MAX_NOTES_PER_CLIP, "setup: past 512 notes");
        hx_set_param(h, "t2_c0_length", "256");
        hx_set_param(h, "t2_c0_step_3_toggle", "60 100");
        hx_set_param(h, "t2_c0_step_250_toggle", "64 100");
        HX_ASSERT(!o->ext, "setup: a 256-step clip");
        hx_set_param(h, "t0_l5_note_add", "72 100 12");       /* step 3: track 0 a drum track, lane 5 owned */
        hx_set_param(h, "t0_l9_note_add", "24 100 12");       /* step 1, lane 9: 16 steps */
        HX_ASSERT(I->tracks[0].pad_mode == PAD_MODE_DRUM && lane_grow_request(I, 0, 0, 5, CAP), "setup: lane 5 asked to grow");
        hx_render(h, CB_GRACE_PASSES + 4);
        drum_clip_t *dc = I->tracks[0].drum_clips[0];
        clip_t *l5 = &dc->lane_p[5]->clip;
        HX_ASSERT(l5->ext && l5->cap == CAP, "setup: lane 5 grew");
        l5->length = CAP;
        clip_insert_note(l5, ST(900), 12, dc->lane_p[5]->midi_note, 100);
        clip_build_steps_from_notes(l5);
        hx_render(h, CB_GRACE_PASSES + 4);

        const unsigned b0 = bakes_done(h);
        HX_ASSERT(scene(h, 0, 2, 0) == 1, "the scene bake is done");
        HX_ASSERT(bakes_done(h) == b0 + 1, "counted once (bake_au_kept)");
        HX_ASSERT(g->ext && g->length == 2 * CAP && active_notes(g) == 2 * gn, "the grown clip baked whole, both passes: 2,048 steps");
        HX_ASSERT(vel_at(g, ST(900)) == 80 && vel_at(g, ST(900 + CAP)) == 80 && g->pfx_params.velocity_offset == 0,
                  "its effect written in past bar 16 and past bar 64");
        HX_ASSERT(o->ext && o->length == 512 && active_notes(o) == 4 && o->steps[3 + 256] && o->steps[250 + 256],
                  "the 16-bar clip unrolled to 32 bars, not cut at 16");
        clip_t *l9 = &dc->lane_p[9]->clip;
        l5 = &dc->lane_p[5]->clip;
        HX_ASSERT(l5->ext && l5->length == 2 * CAP && active_notes(l5) == 4 && l5->steps[900 + CAP],
                  "the grown drum lane baked whole, both passes");
        HX_ASSERT(l9->ext && l9->length == 2 * CAP && active_notes(l9) == 2 * CAP / 16 && l9->steps[1 + 16 * 100],
                  "a 16-step lane grown to hold the row's 2,048 steps");
        HX_ASSERT(!dc->lane_p[20]->clip.ext, "a lane it leaves empty is not grown");

        hx_set_param(h, "undo_restore", "1");
        l5 = &dc->lane_p[5]->clip; l9 = &dc->lane_p[9]->clip;
        HX_ASSERT(g->length == CAP && active_notes(g) == gn && vel_at(g, ST(900)) == 100 && g->pfx_params.velocity_offset == -20,
                  "Undo puts the grown clip back, its effect too");
        HX_ASSERT(o->length == 256 && active_notes(o) == 2 && !o->steps[3 + 256], "...the 16-bar clip");
        HX_ASSERT(l5->length == CAP && active_notes(l5) == 2 && l9->length == 16 && active_notes(l9) == 1,
                  "...and every drum lane");
        hx_set_param(h, "redo_restore", "1");
        l5 = &dc->lane_p[5]->clip; l9 = &dc->lane_p[9]->clip;
        HX_ASSERT(g->length == 2 * CAP && o->length == 512 && l5->length == 2 * CAP && active_notes(l9) == 2 * CAP / 16,
                  "Redo bakes the row again");
        hx_set_param(h, "undo_restore", "1");
        HX_ASSERT(g->length == CAP && o->length == 256, "...and Undo once more");
    }

    /* ---- row 1, Apply Conductor: a 160-step responder under 256 steps ---- */
    {
        hx_set_param(h, "t6_convert_to_conduct", "1");
        hx_render(h, 4);
        HX_ASSERT(I->conductor_track == 6, "setup: a Conductor");
        hx_set_param(h, "scale_aware", "0");
        clip_t *cc = &I->tracks[6].clips[1], *r = &I->tracks[2].clips[1];
        const int R = eff_pad_key(I) + 60;
        hx_set_param(h, "t6_c1_length", "256");
        clip_insert_note(cc, ST(0), 6, (uint8_t)R, 100);           /* +0 for steps 0..127 */
        clip_insert_note(cc, ST(128), 6, (uint8_t)(R + 5), 100);   /* +5 for 128..255 */
        clip_build_steps_from_notes(cc);
        cc->cond_lock = 1;                                        /* held until the next */
        cc->cond_resp[2] = 1;
        hx_set_param(h, "t2_c1_length", "160");
        hx_set_param(h, "t2_c1_step_0_toggle", "60 100");
        HX_ASSERT(!r->ext && pitch_at(r, 0) == 60, "setup: a 160-step responder");
        hx_render(h, 4);

        HX_ASSERT(scene(h, 1, 1, 1) == 1, "the Apply Conductor bake is done");
        /* gcd(160, 256) = 32: 8 passes of 160 cover the Conductor's 256; pass
         * k starts at Conductor step 160k mod 256 (+5 from 128) */
        HX_ASSERT(r->ext && r->length == 1280 && active_notes(r) == 8, "baked over the full LCM: 1,280 steps, 8 passes");
        HX_ASSERT(pitch_at(r, ST(0)) == 60 && pitch_at(r, ST(160)) == 65 && pitch_at(r, ST(320)) == 60
               && pitch_at(r, ST(480)) == 65 && pitch_at(r, ST(640)) == 65 && pitch_at(r, ST(1120)) == 60,
                  "each pass transposed by the Conductor where it falls, past bar 16 too");
        HX_ASSERT(!cc->cond_resp[2], "its responder flag cleared (the shift is in the notes now)");
        hx_set_param(h, "undo_restore", "1");
        HX_ASSERT(r->length == 160 && active_notes(r) == 1 && pitch_at(r, 0) == 60 && cc->cond_resp[2],
                  "Undo puts the responder and its flag back");
    }

    /* ---- row 2: a Slicer's REMIX, applied under the bake's step ---- */
    {
        clip_t *s = &I->tracks[4].clips[2];
        I->tracks[4].pad_mode = PAD_MODE_SLICER;             /* (its sample plays no part in the notes) */
        HX_ASSERT(clip_grow(s, CAP), "setup: grown");
        hx_set_param(h, "t4_c2_length", "1024");
        for (uint32_t st = 0; st < CAP; st++) clip_insert_note(s, ST(st), 12, (uint8_t)(AU_NOTE_BASE + st % 16), 100);
        clip_build_steps_from_notes(s);
        hx_set_param(h, "t4_c2_pfx_set", "remix_type 0");
        hx_set_param(h, "t4_c2_pfx_set", "remix_var 24");   /* T1 REVERSE 9: some steps flipped */
        hx_set_param(h, "t4_c2_pfx_set", "remix_on 1");
        hx_render(h, CB_GRACE_PASSES + 4);

        HX_ASSERT(scene(h, 2, 1, 0) == 1 && !s->pfx_params.rmx_on, "the REMIX scene bake is done, REMIX off");
        int flips = 0;
        for (int k = 0; k < 16; k++) flips += s->step_xrev[k] != 0;
        HX_ASSERT(flips > 0 && s->steps[1000], "its flips written, past step 256 too");
        hx_set_param(h, "undo_restore", "1");
        int back = s->pfx_params.rmx_on && active_notes(s) == CAP;
        for (int k = 0; k < CAP; k++) if (s->step_xrev[k]) back = 0;
        HX_ASSERT(back, "one Undo puts the clip back before its REMIX");

        /* ended before its result: the REMIX taken back, and no Undo or Redo
         * left to apply it (its room is in: the Redo step holds it) */
        char v[32] = "";
        I->lane_pump_inline = 0;                           /* the feeder held off */
        hx_set_param(h, "bake_scene", "2 1 0 0 91");
        hx_render(h, 3);
        hx_get_param(h, "bake_ready", v, sizeof v);
        HX_ASSERT(!strcmp(v, "91 0") && !s->pfx_params.rmx_on, "setup: the REMIX applied, the bake computing");
        hx_set_param(h, "bake_cancel", "1");
        hx_get_param(h, "bake_ready", v, sizeof v);
        back = s->pfx_params.rmx_on && active_notes(s) == CAP;
        for (int k = 0; k < CAP; k++) if (s->step_xrev[k]) back = 0;
        HX_ASSERT(!strcmp(v, "91 -1") && back, "ended: the REMIX taken back, the clip as it was");
        hx_set_param(h, "redo_restore", "1");
        HX_ASSERT(s->pfx_params.rmx_on && active_notes(s) == CAP, "...and no Redo puts the REMIX on");

        /* its REMIX undone while the bake computes: applied again, under one
         * step — 2 loops, with a 16-bar drum lane on the row that grows to
         * 32 bars at the write, after the REMIX's step was taken */
        static const int hit10[] = { 10, -1 };
        lane_put(I, 0, 2, 6, 256, hit10);
        hx_set_param(h, "bake_scene", "2 2 0 0 96");
        for (int k = 0; k < 20 && s->pfx_params.rmx_on; k++) { hx_render(h, 1); lane_pool_refill(I); }
        HX_ASSERT(!s->pfx_params.rmx_on && I->bk_state == 2, "setup: the REMIX applied, the bake computing");
        hx_set_param(h, "undo_restore", "1");
        HX_ASSERT(s->pfx_params.rmx_on, "setup: ...and undone");
        lane_pool_refill(I);                                  /* a result for the REMIX undone: thrown away */
        hx_render(h, 2);                                      /* back to its room: the REMIX applied again */
        HX_ASSERT(!s->pfx_params.rmx_on && I->bk_state == 2, "setup: the REMIX applied again, under a new step");
        {   /* a hit that opens no Undo step of its own lands after that step: the
             * bake takes it, and so does the step Undo restores */
            clip_t *l6 = &hx_lane_w(I->tracks[0].drum_clips[2], 6)->clip;
            clip_insert_note(l6, ST(20), 6, dl_r(I->tracks[0].drum_clips[2], 6)->midi_note, 100);
            clip_build_steps_from_notes(l6);
            /* ...and a melodic clip's note and NOTE FX (no step of their own) */
            clip_t *m = &I->tracks[1].clips[2];
            clip_insert_note(m, ST(30), 6, 60, 100);
            clip_build_steps_from_notes(m);
            m->pfx_params.velocity_offset = -10;
        }
        I->lane_pump_inline = 1;
        for (int k = 0; k < 200 && strcmp(v, "96 1"); k++) { hx_render(h, 1); hx_get_param(h, "bake_ready", v, sizeof v); }
        flips = 0;
        for (int k = 0; k < 16; k++) flips += s->step_xrev[k] != 0;
        HX_ASSERT(!strcmp(v, "96 1") && !s->pfx_params.rmx_on && flips > 0 && s->length == 2 * CAP,
                  "baked with its REMIX applied again, both passes");
        HX_ASSERT(lane_of(I, 0, 2, 6)->length == 512 && lane_of(I, 0, 2, 6)->steps[10 + 256], "the drum lane grown and baked");
        hx_set_param(h, "undo_restore", "1");
        back = s->pfx_params.rmx_on && active_notes(s) == CAP && s->length == CAP;
        for (int k = 0; k < CAP; k++) if (s->step_xrev[k]) back = 0;
        HX_ASSERT(back, "one Undo puts the Slicer back before the REMIX");
        HX_ASSERT(lane_of(I, 0, 2, 6)->length == 256 && active_notes(lane_of(I, 0, 2, 6)) == 2 && lane_of(I, 0, 2, 6)->steps[20]
               && !lane_of(I, 0, 2, 6)->steps[10 + 256], "...and the drum lane back whole, as it was just before the bake");
        HX_ASSERT(I->tracks[1].clips[2].pfx_params.velocity_offset == -10 && I->tracks[1].clips[2].steps[30],
                  "...and the melodic clip as it was just before the bake, its NOTE FX too");
        I->tracks[4].pad_mode = PAD_MODE_MELODIC_SCALE;
    }

    /* ---- row 3: an edit after the feeder baked, before the write ---- */
    {
        clip_t *e = &I->tracks[1].clips[3];
        char v[32] = "";
        HX_ASSERT(clip_grow(e, CAP), "setup: grown");
        hx_set_param(h, "t1_c3_length", "1024");
        hx_set_param(h, "t1_c3_step_700_toggle", "60 100");
        hx_render(h, CB_GRACE_PASSES + 4);
        I->lane_pump_inline = 0;                           /* the feeder by hand */
        hx_set_param(h, "bake_scene", "3 1 0 0 92");
        hx_render(h, 2);                                    /* its room: in already */
        lane_pool_refill(I);                                /* the feeder bakes it */
        hx_set_param(h, "t1_c3_step_800_toggle", "62 100"); /* ...and an edit lands */
        hx_render(h, 2);
        hx_get_param(h, "bake_ready", v, sizeof v);
        HX_ASSERT(!strcmp(v, "92 0"), "the result is not written over the edit");
        I->lane_pump_inline = 1;
        for (int k = 0; k < 40 && strcmp(v, "92 1"); k++) { hx_render(h, 1); hx_get_param(h, "bake_ready", v, sizeof v); }
        HX_ASSERT(!strcmp(v, "92 1") && e->steps[700] && e->steps[800] && active_notes(e) == 2,
                  "baked again, the edit in the result");
        hx_set_param(h, "undo_restore", "1");
        hx_set_param(h, "t1_c3_step_800_toggle", "62 100");  /* (off again) */

        /* lengthened after the feeder baked: grown again for its new reach,
         * not cut at the room made for the old one */
        hx_set_param(h, "t1_c3_length", "600");
        hx_set_param(h, "t1_c3_step_5_toggle", "60 100");
        hx_set_param(h, "t1_c3_step_650_toggle", "62 100");   /* (outside 600, inside 700) */
        hx_render(h, 2);
        I->lane_pump_inline = 0;
        hx_set_param(h, "bake_scene", "3 2 0 0 93");
        for (int k = 0; k < 6 && e->cap < 1200; k++) { hx_render(h, 1); lane_pool_refill(I); hx_render(h, 1); }
        HX_ASSERT(e->cap >= 1200 && e->cap < 1400, "setup: grown for 2 passes of 600");
        lane_pool_refill(I);                                /* baked at 600 steps */
        hx_set_param(h, "t1_c3_length", "700");
        HX_ASSERT(e->length == 700, "setup: lengthened past the room made");
        I->lane_pump_inline = 1;
        for (int k = 0; k < 80 && strcmp(v, "93 1"); k++) { hx_render(h, 1); hx_get_param(h, "bake_ready", v, sizeof v); }
        HX_ASSERT(!strcmp(v, "93 1") && e->length == 1400 && e->steps[5] && e->steps[650] && e->steps[705] && e->steps[1350]
               && active_notes(e) == 4, "baked whole at its new length: both passes of 700");
        hx_set_param(h, "undo_restore", "1");
        HX_ASSERT(e->length == 700, "Undo puts it back");
    }

    /* ---- row 5: 256-step clips bake inline, at once ---- */
    {
        char v[32] = "";
        hx_set_param(h, "t3_c5_step_3_toggle", "60 100");
        hx_set_param(h, "t3_c5_pfx_set", "noteFX_velocity -20");
        hx_set_param(h, "bake_scene", "5 1 0 0 95");
        hx_get_param(h, "bake_ready", v, sizeof v);
        HX_ASSERT(!strcmp(v, "95 1") && vel_at(&I->tracks[3].clips[5], ST(3)) == 80,
                  "a row of 256-step clips bakes at once, and says so");
    }

    /* ---- row 6: only a drum clip needs it (2 passes of a 16-bar lane) ---- */
    {
        static const int hit200[] = { 200, -1 };
        lane_put(I, 0, 6, 3, 256, hit200);
        HX_ASSERT(scene(h, 6, 2, 0) == 1, "the drum row's bake is done");
        const clip_t *l3 = lane_of(I, 0, 6, 3);
        HX_ASSERT(l3->ext && l3->length == 512 && l3->steps[200] && l3->steps[456] && active_notes(l3) == 2,
                  "the lane baked over both passes: 32 bars, not cut at 16");
        hx_set_param(h, "undo_restore", "1");
        HX_ASSERT(lane_of(I, 0, 6, 3)->length == 256 && active_notes(lane_of(I, 0, 6, 3)) == 1, "Undo puts it back");
    }

    /* ---- row 7: the Undo room a job made stays while the feeder computes ---- */
    {
        clip_t *a = &I->tracks[1].clips[7], *b = &I->tracks[3].clips[7];
        static const int hit900[] = { 900, -1 };
        HX_ASSERT(clip_grow(a, CAP) && clip_grow(b, CAP), "setup: grown");
        hx_set_param(h, "t1_c7_length", "1024"); hx_set_param(h, "t3_c7_length", "1024");
        hx_set_param(h, "t1_c7_step_900_toggle", "60 100"); hx_set_param(h, "t3_c7_step_900_toggle", "62 100");
        clip_t *l4 = lane_put(I, 0, 7, 4, 16, hit900 + 1);
        HX_ASSERT(lane_grow_request(I, 0, 7, 4, CAP), "setup: a drum lane asked to grow");
        hx_render(h, CB_GRACE_PASSES + 4);
        l4 = &hx_lane_w(I->tracks[0].drum_clips[7], 4)->clip;
        l4->length = CAP; clip_insert_note(l4, ST(900), 6, dl_r(I->tracks[0].drum_clips[7], 4)->midi_note, 100);
        clip_build_steps_from_notes(l4);
        hx_set_param(h, "clip_copy", "5 9 5 10");              /* a fresh Undo step holding nothing grown */
        hx_render(h, CB_GRACE_PASSES + 4);
        I->lane_pump_inline = 0;
        hx_set_param(h, "bake_scene", "7 1 0 0 97");
        for (int k = 0; k < 20 && I->bk_state != 2; k++) { lane_pool_refill(I); hx_render(h, 1); }
        HX_ASSERT(I->bk_state == 2 && I->ub_cap[0][2] >= CAP && I->rub_cap[0][0] >= CAP,
                  "setup: computing, its room made (track 4's slot, the drum lane's row block)");
        hx_render(h, 6);                                        /* the feeder still computing */
        HX_ASSERT(!I->ub_drop && I->ub_want[2] >= CAP && I->rub_want_n >= 1,
                  "the room it asked for is not let go meanwhile");
        I->lane_pump_inline = 1;
        char v[32] = "";
        for (int k = 0; k < 80 && strcmp(v, "97 1"); k++) { hx_render(h, 1); hx_get_param(h, "bake_ready", v, sizeof v); }
        HX_ASSERT(!strcmp(v, "97 1") && a->steps[900] && b->steps[900], "then baked");
        hx_set_param(h, "undo_restore", "1");
        HX_ASSERT(a->steps[900] && b->steps[900] && lane_of(I, 0, 7, 4)->steps[900], "Undo puts the row back");
    }

    /* ---- row 4: the song's memory refusing it: -1, nothing changed ---- */
    {
        clip_t *x = &I->tracks[5].clips[4];
        HX_ASSERT(clip_grow(x, 512), "setup: grown");
        hx_set_param(h, "t5_c4_length", "512");
        hx_set_param(h, "t5_c4_step_500_toggle", "60 100");
        hx_render(h, CB_GRACE_PASSES + 4);
        const size_t saved = g_cb_budget;
        g_cb_budget = __atomic_load_n(&g_cb_bytes, __ATOMIC_RELAXED) + 1;
        HX_ASSERT(scene(h, 4, 4, 0) == -1, "refused: bake_ready says -1");
        g_cb_budget = saved;
        HX_ASSERT(x->length == 512 && active_notes(x) == 1 && x->steps[500], "a refused bake changed nothing");
    }

    hx_destroy(h);
    printf("PASS: scene bake grown (a row holding a 1,024-step clip, a 16-bar clip unrolled and a grown drum lane "
           "baked whole as a job, Apply Conductor's full LCM, a Slicer's REMIX under the step, an edit re-baked, "
           "Undo and Redo; refused without memory; a short row inline)\n");
    return 0;
}
