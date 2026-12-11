/* tests/test_scene_bake_undo_stopped.c — a scene bake's Undo step starts with
 * no stopped-clip marks of its own.
 *
 * An edit that empties a playing clip stops it and marks its slot in the
 * Undo step (undo_note_stopped), so its Undo starts the clip again. Every
 * Undo step opening clears those marks — the scene bake's did not, so the
 * marks of the step before it stayed set, and Undo of the bake re-armed
 * whatever clip now sat at that slot, though the bake had stopped nothing. */
#include "harness.h"

static int live(const seq8_track_t *tr) { return tr->clip_playing || tr->will_relaunch || tr->queued_clip >= 0; }

int main(void) {
    hx_t *h = hx_create(NULL);
    HX_ASSERT(h, "create failed");
    seq8_instance_t *I = (seq8_instance_t *)h->inst;
    HX_NO_LEAD(h);
    seq8_track_t *m = &I->tracks[1];
    HX_ASSERT(I->tracks[0].pad_mode == PAD_MODE_DRUM && m->pad_mode != PAD_MODE_DRUM,
              "rig: track 0 drum, track 1 melodic (the scene bake's first slot)");

    /* track 1's clip 0 plays; a clear empties it and so stops it (marked) */
    hx_set_param(h, "t1_c0_step_0_toggle", "60 100");
    hx_set_param(h, "t1_launch_clip", "0");
    hx_set_param(h, "transport", "play");
    hx_render(h, 400);
    HX_ASSERT(m->clip_playing, "rig: the clip plays");
    hx_set_param(h, "t1_c0_clear", "1");           /* the mark: this step's slot 0 = track 1, clip 0 */
    HX_ASSERT(!live(m), "rig: the clear stopped it");
    hx_set_param(h, "transport", "stop");
    hx_render(h, 20);
    HX_ASSERT(!live(m) && m->active_clip == 0, "rig: stopped, still on clip 0, not armed");

    hx_set_param(h, "bake_scene", "0 1 0");
    HX_ASSERT(I->undo_valid && I->undo_clip_count >= 1 && I->undo_clip_tracks[0] == 1 && I->undo_clip_indices[0] == 0,
              "rig: the bake's step holds track 1, clip 0 in its first slot");   /* internal: no read-back of the step's slots */
    hx_set_param(h, "undo_restore", "1");
    HX_ASSERT(!live(m), "Undo of a scene bake re-armed a clip the bake never stopped");

    /* the clear's own Undo still starts what it stopped (the mark works) */
    hx_set_param(h, "t1_c0_step_0_toggle", "60 100");
    hx_set_param(h, "t1_launch_clip", "0");
    hx_set_param(h, "transport", "play");
    hx_render(h, 400);
    HX_ASSERT(m->clip_playing, "rig: playing");
    hx_set_param(h, "t1_c0_clear", "1");
    hx_set_param(h, "undo_restore", "1");
    hx_render(h, 1200);
    HX_ASSERT(m->clip_playing, "Undo of the clear did not start the clip again");
    hx_set_param(h, "transport", "stop");
    hx_render(h, 20);

    hx_destroy(h);
    printf("PASS: a scene bake's Undo re-arms nothing it did not stop\n");
    return 0;
}
