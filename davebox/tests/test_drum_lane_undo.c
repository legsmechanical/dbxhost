/* tests/test_drum_lane_undo.c — Undo and Redo of an edit on a grown drum
 * lane put back every step it holds, past 256 too:
 *   - a step toggled at 900, and the drum clip cleared: Undo brings back the
 *     notes at 300 and 900 and the conditions past 256; Redo takes them away
 *   - a lane on its grid beside it comes back as it was
 *   - two grown lanes in one clip each come back whole
 *   - the lane let go of its storage since the edit (it no longer holds 900
 *     steps): the Undo is refused whole, nothing half restored */
#include "harness.h"

static int has_note_at(const clip_t *cl, uint32_t step) {
    for (int i = 0; i < cl->note_count; i++)
        if (cl->notes[i].active && note_step(cl->notes[i].tick, cl->cap, cl->ticks_per_step) == step) return 1;
    return 0;
}

int main(void) {
    hx_t *h = hx_create(NULL);
    seq8_instance_t *inst = (seq8_instance_t *)h->inst;
    hx_set_param(h, "t2_l5_note_add", "72 100 12");   /* track 3 a drum track; lane 5 owned (step 3) */
    hx_set_param(h, "t2_l6_note_add", "0 100 12");    /* lane 6 on its grid */
    hx_set_param(h, "t2_l7_note_add", "40 100 12");
    drum_clip_t *dc = inst->tracks[2].drum_clips[0];
    HX_ASSERT(lane_grow_request(inst, 2, 0, 5, 1024) && lane_grow_request(inst, 2, 0, 7, 512), "asked");
    hx_render(h, 6);                                   /* the lanes grow, and the Undo blocks are made */
    clip_t *cl = &dc->lane_p[5]->clip, *c7 = &dc->lane_p[7]->clip, *sm = &dc->lane_p[6]->clip;
    HX_ASSERT(cl->ext && cl->cap == 1024 && c7->ext && c7->cap == 512 && !sm->ext, "control: lanes 5 and 7 grown");
    const uint32_t tps = cl->ticks_per_step;
    hx_set_param(h, "t2_l5_clip_length", "1000");
    hx_set_param(h, "t2_l7_clip_length", "500");
    clip_insert_note(cl, 300u * tps, 12, inst->tracks[2].drum_lane_note[5], 100);
    clip_build_steps_from_notes(cl);
    cl->step_ratchet[300] = 3;
    cl->step_iter[300] = 2 << 4 | 1;
    clip_insert_note(c7, 450u * tps, 12, inst->tracks[2].drum_lane_note[7], 100);
    clip_build_steps_from_notes(c7);
    hx_render(h, 4);

    /* a toggle past 256 (the UI takes the snapshot first, as for a held step) */
    hx_set_param(h, "t2_drum_undo_checkpoint", "1");
    hx_set_param(h, "t2_l5_step_900_toggle", "100");
    HX_ASSERT(cl->steps[900] && has_note_at(cl, 900), "control: step 900 on");
    hx_set_param(h, "undo_restore", "1");
    HX_ASSERT(!cl->steps[900] && !has_note_at(cl, 900), "Undo: step 900 off again");
    HX_ASSERT(cl->steps[300] && has_note_at(cl, 300) && cl->step_ratchet[300] == 3 && cl->step_iter[300] == (2 << 4 | 1),
              "...the rest of the lane past 256 as it was");
    hx_set_param(h, "redo_restore", "1");
    HX_ASSERT(cl->steps[900] && has_note_at(cl, 900), "Redo: step 900 on again");

    /* the whole drum clip cleared */
    hx_set_param(h, "t2_c0_drum_clear", "1");
    HX_ASSERT(!cl->steps[300] && !cl->steps[900] && !c7->steps[450] && !sm->steps[0], "control: cleared");
    hx_set_param(h, "undo_restore", "1");
    HX_ASSERT(cl->steps[300] && cl->steps[900] && cl->steps[3] && has_note_at(cl, 900) && cl->length == 1000,
              "Undo of the clear: lane 5 whole (3, 300, 900; its length)");
    HX_ASSERT(cl->step_ratchet[300] == 3 && cl->step_iter[300] == (2 << 4 | 1), "...its conditions past 256");
    HX_ASSERT(c7->steps[450] && has_note_at(c7, 450) && c7->length == 500, "...lane 7 whole too");
    HX_ASSERT(sm->steps[0] && !sm->ext, "...and the lane on its grid as it was");
    hx_set_param(h, "redo_restore", "1");
    HX_ASSERT(!cl->steps[300] && !cl->steps[900] && !c7->steps[450], "Redo: cleared again");
    hx_set_param(h, "undo_restore", "1");
    HX_ASSERT(cl->steps[900] && c7->steps[450], "control: back");

    /* a lane on its grid when the image was taken, grown since: storage past
     * what the image held is cleared */
    hx_set_param(h, "t2_drum_undo_checkpoint", "1");
    HX_ASSERT(lane_grow_request(inst, 2, 0, 6, 512), "asked");
    hx_render(h, 4);
    HX_ASSERT(sm->ext && sm->cap == 512, "control: lane 6 grown since the image");
    sm->steps[400] = 1; sm->step_note_count[400] = 1; sm->step_notes[400][0] = inst->tracks[2].drum_lane_note[6]; sm->step_vel[400] = 90;
    hx_set_param(h, "undo_restore", "1");
    HX_ASSERT(!sm->steps[400] && !sm->step_note_count[400] && !has_note_at(sm, 400), "Undo: lane 6's step 400 cleared (the image held 256 steps)");

    /* no block ready for a grown lane when the image is taken: refused whole */
    {
        const uint32_t keep = inst->dub_cap[0][1];
        inst->dub_cap[0][1] = 0;                      /* (as if the feeder had not committed it yet) */
        hx_set_param(h, "t2_drum_undo_checkpoint", "1");
        inst->dub_cap[0][1] = keep;
        HX_ASSERT(inst->dsnap_bad[0], "control: the image is short of a block");
        hx_set_param(h, "t2_l5_step_901_toggle", "100");
        HX_ASSERT(cl->steps[901], "control: step 901 on");
        hx_set_param(h, "undo_restore", "1");
        HX_ASSERT(cl->steps[901] && !inst->drum_undo_valid, "refused whole: step 901 stays, nothing half restored");
    }

    /* Redo, after the lane let its storage go: refused whole (lane 7) */
    hx_set_param(h, "t2_drum_undo_checkpoint", "1");
    c7->step_ratchet[300] = 3;                       /* (a step setting past 256: a write past the grid would show) */
    hx_set_param(h, "t2_l7_step_460_toggle", "100");
    HX_ASSERT(c7->steps[460], "control: lane 7 step 460 on");
    hx_set_param(h, "undo_restore", "1");
    HX_ASSERT(!c7->steps[460] && inst->drum_redo_valid, "control: undone, Redo ready");
    lane_release(inst, dc->lane_p[7]);
    hx_render(h, 4);
    HX_ASSERT(!c7->ext, "control: lane 7 back on its grid");
    static clip_grid_t before;
    memcpy(&before, &c7->grid, sizeof before);
    const uint16_t ls7 = c7->loop_start, len7 = c7->length;
    hx_set_param(h, "redo_restore", "1");
    HX_ASSERT(!memcmp(&before, &c7->grid, sizeof before) && c7->loop_start == ls7 && c7->length == len7,
              "...nothing of it written (its grid exactly as it was)");
    HX_ASSERT(!inst->drum_redo_valid && !c7->ext && c7->loop_start + c7->length <= c7->cap,
              "Redo no longer fits: refused, lane 7 inside its grid");

    /* the lane let go of its storage since the edit: refused whole */
    hx_set_param(h, "t2_drum_undo_checkpoint", "1");
    hx_set_param(h, "t2_l5_step_900_toggle", "100");    /* off; Undo would put it back on */
    HX_ASSERT(!cl->steps[900], "control: step 900 off");
    lane_release(inst, dc->lane_p[5]);
    hx_render(h, 4);
    HX_ASSERT(!cl->ext && cl->cap == SEQ_STEPS, "control: lane 5 back on its grid");
    const int had3 = cl->steps[3];
    hx_set_param(h, "undo_restore", "1");
    HX_ASSERT(!inst->drum_undo_valid && cl->steps[3] == had3 && !cl->ext, "the Undo no longer fits: refused, the lane as it is");
    HX_ASSERT(sm->ext && sm->cap == 512, "...and the other lanes untouched (nothing half restored)");
    hx_destroy(h);
    printf("PASS: drum lane undo (a toggle at 900 and a clear: Undo / Redo past 256, two grown lanes and one on its grid; "
           "a lane that let go of its storage refuses whole)\n");
    return 0;
}
