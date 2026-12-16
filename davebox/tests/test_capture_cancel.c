/* test_capture_cancel.c — Back after a Capture press cancels it.
 *
 * A capture on a stopped transport writes the clip, sets the tempo (an empty
 * project), arms the clip, starts the transport and opens the chooser.
 * tN_capture_cancel takes all of it back: the clip as it was, the tempo, the
 * transport stopped, the track's clip state, nothing to Redo, nothing left
 * buffered. Only while the capture's undo step is still the current one.
 *
 * NOTE: track 0 defaults to DRUM in a fresh instance; melodic cases use 1.
 */
#include "harness.h"

static seq8_instance_t *I(hx_t *h) { return (seq8_instance_t *)h->inst; }

static void tap(hx_t *h, int track, int pitch) {
    seq8_instance_t *inst = I(h);
    live_note_on(inst, &inst->tracks[track], (uint8_t)pitch, 100);
    hx_render(h, 40);
    live_note_off(inst, &inst->tracks[track], (uint8_t)pitch);
    hx_render(h, 132);
}

static void four_notes(hx_t *h, int track) {
    hx_render(h, 4);
    tap(h, track, 60); tap(h, track, 62); tap(h, track, 64); tap(h, track, 65);
}

int main(void) {
    /* ---- 1. Tempo chooser (empty project): everything goes back ---- */
    {
        hx_t *h = hx_create(NULL);
        HX_ASSERT(h, "create failed");
        seq8_instance_t *inst = I(h);
        double bpm0 = inst->tracks[1].pfx.cached_bpm;
        uint32_t td0 = inst->tick_delta;
        four_notes(h, 1);
        hx_set_param(h, "t1_capture_commit", "0");
        HX_ASSERT(inst->cap_select_active == 1, "tempo chooser open");
        HX_ASSERT(inst->tracks[1].clips[0].note_count == 4, "take written");
        HX_ASSERT(inst->playing == 1, "transport started");
        /* audition another tempo first, so the cancel must undo more than one write */
        hx_set_param(h, "t1_capture_retempo", "0");
        HX_ASSERT(inst->tracks[1].pfx.cached_bpm != bpm0, "a different tempo is applied");

        hx_set_param(h, "t1_capture_cancel", "");
        HX_ASSERT(inst->cap_select_active == 0, "chooser closed");
        HX_ASSERT(inst->tracks[1].clips[0].note_count == 0, "clip empty again");
        HX_ASSERT(inst->playing == 0, "transport stopped");
        HX_ASSERT(inst->tracks[1].clip_playing == 0, "clip not playing");
        HX_ASSERT(inst->tracks[1].pfx.cached_bpm == bpm0, "tempo restored");
        HX_ASSERT(inst->tracks[7].pfx.cached_bpm == bpm0, "tempo restored on every track");
        HX_ASSERT(inst->tick_delta == td0, "clock tempo restored");
        HX_ASSERT(!inst->redo_valid, "nothing to Redo");
        HX_ASSERT(!inst->undo_valid, "nothing to Undo");
        HX_ASSERT(inst->cap_count == 0 && inst->cap_take_count == 0, "nothing buffered");
        hx_set_param(h, "redo_restore", "1");
        HX_ASSERT(inst->tracks[1].clips[0].note_count == 0, "a Redo brings nothing back");
        hx_destroy(h);
    }

    /* ---- 2. Length chooser (project has notes): the clip goes back, the
     *         tempo never moved, the clip that was active is active again ---- */
    {
        hx_t *h = hx_create(NULL);
        HX_ASSERT(h, "create failed");
        seq8_instance_t *inst = I(h);
        clip_insert_note(&inst->tracks[2].clips[3], 0, 24, 60, 100);   /* not an empty project */
        clip_insert_note(&inst->tracks[1].clips[0], 0, 24, 48, 100);   /* the focused clip has notes */
        inst->tracks[1].active_clip = 0;
        double bpm0 = inst->tracks[1].pfx.cached_bpm;
        four_notes(h, 1);
        hx_set_param(h, "t1_capture_commit", "2");                      /* the picked empty clip */
        HX_ASSERT(inst->cap_select_active == 1 && inst->cap_select_warp == 1, "length chooser open");
        HX_ASSERT(inst->tracks[1].active_clip == 2, "picked clip active");
        HX_ASSERT(inst->tracks[1].clips[2].note_count == 4, "take written");
        hx_set_param(h, "t1_capture_retempo", "1");

        hx_set_param(h, "t1_capture_cancel", "");
        HX_ASSERT(inst->tracks[1].clips[2].note_count == 0, "picked clip empty again");
        HX_ASSERT(inst->tracks[1].clips[2].length == 16, "picked clip length back");
        HX_ASSERT(inst->tracks[1].clips[0].note_count == 1, "the focused clip kept its note");
        HX_ASSERT(inst->tracks[1].active_clip == 0, "the clip that was active is active again");
        HX_ASSERT(inst->tracks[1].pfx.cached_bpm == bpm0, "tempo untouched");
        HX_ASSERT(inst->playing == 0, "transport stopped");
        HX_ASSERT(!inst->redo_valid, "nothing to Redo");
        hx_destroy(h);
    }

    /* ---- 3. Drum track: the lane is empty again, no drum Redo ---- */
    {
        hx_t *h = hx_create(NULL);
        HX_ASSERT(h, "create failed");
        seq8_instance_t *inst = I(h);
        HX_ASSERT(inst->tracks[0].pad_mode == PAD_MODE_DRUM, "track 0 drum");
        four_notes(h, 0);   /* pitches 60..65: four lanes */
        hx_set_param(h, "t0_capture_commit", "0");
        HX_ASSERT(inst->cap_select_active == 1, "chooser open");
        {
            int l, n = 0;
            for (l = 0; l < DRUM_LANES; l++) n += dl_r(inst->tracks[0].drum_clips[0], l)->clip.note_count;
            HX_ASSERT(n == 4, "4 hits written");
        }
        hx_set_param(h, "t0_capture_cancel", "");
        {
            int l, n = 0;
            for (l = 0; l < DRUM_LANES; l++) n += dl_r(inst->tracks[0].drum_clips[0], l)->clip.note_count;
            HX_ASSERT(n == 0, "every lane empty again");
        }
        HX_ASSERT(!inst->drum_redo_valid && !inst->redo_valid, "nothing to Redo");
        HX_ASSERT(inst->playing == 0, "transport stopped");
        hx_destroy(h);
    }

    /* ---- 4. Another edit since the capture: its step is the current one, so
     *         the cancel does not spend it ---- */
    {
        hx_t *h = hx_create(NULL);
        HX_ASSERT(h, "create failed");
        seq8_instance_t *inst = I(h);
        four_notes(h, 1);
        hx_set_param(h, "t1_capture_commit", "0");
        HX_ASSERT(inst->cap_select_active == 1, "chooser open");
        hx_set_param(h, "t3_c0_undo_checkpoint", "");   /* an edit, as the UI makes one */
        hx_set_param(h, "t3_c0_step_0_toggle", "1");
        HX_ASSERT(inst->tracks[3].clips[0].steps[0], "the other edit landed");
        hx_set_param(h, "t1_capture_cancel", "");
        HX_ASSERT(inst->cap_select_active == 0, "chooser closed");
        HX_ASSERT(inst->tracks[3].clips[0].steps[0], "the other edit is kept");
        HX_ASSERT(inst->undo_valid, "its Undo is still there");
        HX_ASSERT(inst->playing == 0, "transport stopped");
        hx_destroy(h);
    }

    /* ---- 5. No chooser: the cancel only drops what is buffered ---- */
    {
        hx_t *h = hx_create(NULL);
        HX_ASSERT(h, "create failed");
        seq8_instance_t *inst = I(h);
        four_notes(h, 1);
        HX_ASSERT(capture_pending_for_track(inst, 1) == 4, "4 buffered");
        hx_set_param(h, "t1_capture_cancel", "");
        HX_ASSERT(inst->cap_count == 0, "buffer empty");
        HX_ASSERT(inst->tracks[1].clips[0].note_count == 0, "nothing written");
        HX_ASSERT(inst->playing == 0, "transport still stopped");
        hx_destroy(h);
    }

    printf("test_capture_cancel: OK\n");
    return 0;
}
