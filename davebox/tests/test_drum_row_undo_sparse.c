/* tests/test_drum_row_undo_sparse.c — a drum row's undo image holds a block
 * only for lanes with their own data, and Undo / Redo of a row still bring
 * back exactly what was there, including lanes that were empty. */
#include "harness.h"

static int blocks(const drum_row_snap_t *r) {
    int n = 0;
    for (int t = 0; t < NUM_TRACKS; t++)
        for (int l = 0; l < DRUM_LANES; l++) n += r->lane[t][l] != NULL;
    return n;
}

int main(void) {
    hx_t *h = hx_create(NULL);
    HX_ASSERT(h, "create failed");
    seq8_instance_t *I = (seq8_instance_t *)h->inst;
    HX_NO_LEAD(h);
    drum_row_snap_t *u = &I->drum_row_undo_lanes[0], *r = &I->drum_row_redo_lanes[0];
    seq8_track_t *d = &I->tracks[0];
    HX_ASSERT(d->pad_mode == PAD_MODE_DRUM, "rig: track 0 is drum");

    /* No owned lanes: a snapshot of the row takes nothing. */
    drum_row_snap(I, 3, u);
    HX_ASSERT(blocks(u) == 0, "an empty row took undo blocks");

    drum_lane_t *a = dl_w(I, d->drum_clips[0], 4);
    HX_ASSERT(a, "rig: lane");
    a->clip.steps[3] = 1; a->clip.step_vel[3] = 111; a->clip.step_note_count[3] = 1;
    a->clip.step_notes[3][0] = d->drum_lane_note[4]; a->clip.length = 12; a->clip.active = 1;
    a->pfx_params.note_length_mode = 37;

    drum_row_snap(I, 0, u);
    HX_ASSERT(blocks(u) == 1, "one owned lane should take exactly one block");

    /* Change it and make an empty lane real, then restore. */
    a->clip.step_vel[3] = 5; a->clip.length = 16; a->pfx_params.note_length_mode = 90;
    drum_lane_t *b = dl_w(I, d->drum_clips[0], 9);
    b->clip.steps[1] = 1; b->clip.step_note_count[1] = 1; b->clip.step_notes[1][0] = d->drum_lane_note[9];

    drum_row_snap(I, 0, r);
    HX_ASSERT(blocks(r) == 2, "the redo image holds both lanes");
    drum_row_restore(I, 0, u);
    HX_ASSERT(a->clip.step_vel[3] == 111 && a->clip.length == 12 && a->pfx_params.note_length_mode == 37,
              "restore did not bring the lane back");
    HX_ASSERT(!b->clip.steps[1], "a lane empty in the image was not emptied");

    drum_row_restore(I, 0, r);
    HX_ASSERT(a->clip.step_vel[3] == 5 && a->clip.length == 16, "redo did not reapply the edit");
    HX_ASSERT(b->clip.steps[1], "redo lost the second lane");

    /* A new image recycles the old blocks. */
    {
        drum_row_snap(I, 0, u);          /* now holds both lanes */
        uint32_t allocs = I->snap_rt_allocs;
        for (int i = 0; i < 50; i++) drum_row_snap(I, 0, u);
        HX_ASSERT(I->snap_rt_allocs == allocs, "repeat snapshots did not recycle their blocks");
    }

    /* A failed image leaves that track alone on restore. */
    {
        uint8_t keep = u->failed;
        a->clip.step_vel[3] = 42;
        u->failed = 1;
        drum_row_restore(I, 0, u);
        HX_ASSERT(a->clip.step_vel[3] == 42, "a failed image overwrote the track");
        u->failed = keep;
    }

    hx_destroy(h);
    printf("PASS: drum row undo stores only owned lanes\n");
    return 0;
}
