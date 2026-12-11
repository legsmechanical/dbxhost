/* tests/test_drum_cut_undo.c — Undo of a drum clip cut puts BOTH clips back.
 *
 * A drum cut empties the source and fills the destination. Its undo step used
 * to hold only the destination, so Undo brought the destination back and left
 * the source empty: the cut clip was lost (found on the Move, 2026-12-03).
 * Now one Undo restores the source (notes, program) and the destination's
 * old content, on its own track and across tracks; Redo cuts again. Other
 * drum clips in the two rows are left alone.
 *
 * And the stale row image: a melodic clip cut's undo step must not carry a
 * drum row image from an EARLIER step (row clear) and put that row back. */
#include "harness.h"

/* put one step on lane l of drum clip (t, c) */
static void put(seq8_instance_t *I, int t, int c, int l, int step, int vel) {
    drum_clip_t *dc = I->tracks[t].drum_clips[c];
    HX_ASSERT(dc, "setup: drum clip allocated");
    clip_t *cl = &(*hx_lane_w(dc, l)).clip;
    cl->steps[step] = 1; cl->step_note_count[step] = 1;
    cl->step_notes[step][0] = I->tracks[t].drum_lane_note[l]; cl->step_vel[step] = (uint8_t)vel;
    cl->active = 1; clip_migrate_to_notes(cl);
}
static int has(seq8_instance_t *I, int t, int c, int l, int step) {
    drum_clip_t *dc = I->tracks[t].drum_clips[c];
    return dc && dl_r(dc, l)->clip.steps[step] == 1;
}

int main(void) {
    hx_t *h = hx_create(NULL);
    HX_ASSERT(h, "create failed");
    seq8_instance_t *I = (seq8_instance_t *)h->inst;
    hx_set_param(h, "t1_pad_mode", "1");                     /* track 1: drum too */
    HX_ASSERT(I->tracks[0].pad_mode == PAD_MODE_DRUM && I->tracks[1].pad_mode == PAD_MODE_DRUM, "setup: drum tracks");
    for (int c = 0; c < 8; c++) {
        drum_clip_ensure(I, &I->tracks[0], c);
        drum_clip_ensure(I, &I->tracks[1], c);
    }

    /* ---- on its own track ---- */
    put(I, 0, 1, 3, 4, 110);                                 /* the source */
    hx_set_param(h, "t0_c1_program", "77");
    put(I, 0, 2, 5, 7, 90);                                  /* the destination's old content */
    put(I, 1, 1, 6, 2, 80);                                  /* another track's clip in the source row */
    hx_set_param(h, "drum_clip_cut", "0 1 0 2");
    HX_ASSERT(!has(I, 0, 1, 3, 4) && has(I, 0, 2, 3, 4), "setup: the cut moved it");
    HX_ASSERT(I->tracks[0].clips[1].program == -1, "setup: the program moved too");

    hx_set_param(h, "undo_restore", "1");
    HX_ASSERT(has(I, 0, 1, 3, 4), "⭐⭐ Undo of a drum cut left the SOURCE empty (the clip is lost)");
    HX_ASSERT(I->tracks[0].clips[1].program == 77, "⭐ Undo did not put the source's program back");
    HX_ASSERT(has(I, 0, 2, 5, 7) && !has(I, 0, 2, 3, 4), "Undo did not put the destination's old content back");
    HX_ASSERT(has(I, 1, 1, 6, 2), "another track's clip in the row was touched");

    hx_set_param(h, "redo_restore", "1");
    HX_ASSERT(!has(I, 0, 1, 3, 4) && has(I, 0, 2, 3, 4) && !has(I, 0, 2, 5, 7), "⭐ Redo did not cut again");
    hx_set_param(h, "undo_restore", "1");
    HX_ASSERT(has(I, 0, 1, 3, 4) && has(I, 0, 2, 5, 7), "a second Undo");

    /* ---- across tracks ---- */
    put(I, 1, 3, 9, 1, 100);                                 /* track 1's old content */
    hx_set_param(h, "drum_clip_cut", "0 1 1 3");
    HX_ASSERT(!has(I, 0, 1, 3, 4) && has(I, 1, 3, 3, 4), "setup: cut to track 1");
    hx_set_param(h, "undo_restore", "1");
    HX_ASSERT(has(I, 0, 1, 3, 4), "⭐⭐ Undo of a cut to another track left the source empty");
    HX_ASSERT(has(I, 1, 3, 9, 1) && !has(I, 1, 3, 3, 4), "...or the destination wrong");

    /* ---- the step holds ONLY the two clips: a change to another track's
     * clip in those rows that it does not own (written straight here) is
     * left alone by Undo and by Redo ---- */
    hx_set_param(h, "drum_clip_cut", "0 1 0 2");
    put(I, 1, 2, 11, 5, 70);                                 /* track 1, the destination row */
    hx_set_param(h, "undo_restore", "1");
    HX_ASSERT(has(I, 0, 1, 3, 4), "setup: undone");
    HX_ASSERT(has(I, 1, 2, 11, 5), "⭐ Undo of a drum cut rewrote another track's clip in the row");
    put(I, 1, 1, 12, 6, 70);                                 /* track 1, the source row */
    hx_set_param(h, "redo_restore", "1");
    HX_ASSERT(!has(I, 0, 1, 3, 4), "setup: redone");
    HX_ASSERT(has(I, 1, 1, 12, 6) && has(I, 1, 2, 11, 5), "⭐ Redo of a drum cut rewrote another track's clip in the row");
    hx_set_param(h, "undo_restore", "1");

    /* ---- the same row on another track ---- */
    hx_set_param(h, "drum_clip_cut", "0 1 1 1");
    hx_set_param(h, "undo_restore", "1");
    HX_ASSERT(has(I, 0, 1, 3, 4) && has(I, 1, 1, 6, 2) && !has(I, 1, 1, 3, 4), "⭐ a cut within one row: both back");
    hx_destroy(h);

    /* ---- a melodic cut's Undo must not replay an older drum row image ---- */
    h = hx_create(NULL);
    I = (seq8_instance_t *)h->inst;
    HX_ASSERT(I->tracks[4].pad_mode != PAD_MODE_DRUM, "setup: track 4 is melodic");
    drum_clip_ensure(I, &I->tracks[0], 6);
    put(I, 0, 6, 2, 3, 100);
    hx_set_param(h, "row_clear", "6");                       /* an undo step with a drum row image */
    HX_ASSERT(!has(I, 0, 6, 2, 3), "setup: row cleared");
    hx_set_param(h, "t4_c0_step_0_toggle", "60 100");
    hx_set_param(h, "clip_cut", "4 0 4 1");                  /* a new step: the row clear is gone */
    hx_set_param(h, "undo_restore", "1");
    HX_ASSERT(!has(I, 0, 6, 2, 3), "⭐ a melodic cut's Undo put back a drum row cleared in an EARLIER step");
    hx_destroy(h);

    printf("PASS: drum_cut_undo\n");
    return 0;
}
