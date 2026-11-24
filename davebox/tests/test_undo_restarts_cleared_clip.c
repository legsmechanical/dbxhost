/* tests/test_undo_restarts_cleared_clip.c — clearing a playing clip stops it,
 * so undoing the clear starts it again and Redo stops it again. An undo must
 * never start or stop a clip the edit itself did not stop. */
#include "harness.h"

static int live(const seq8_track_t *tr) { return tr->clip_playing || tr->will_relaunch; }

int main(void) {
    hx_t *h = hx_create(NULL);
    HX_ASSERT(h, "create failed");
    seq8_instance_t *I = (seq8_instance_t *)h->inst;
    HX_NO_LEAD(h);
    seq8_track_t *m = &I->tracks[1], *d = &I->tracks[0];
    HX_ASSERT(d->pad_mode == PAD_MODE_DRUM && m->pad_mode != PAD_MODE_DRUM, "rig: tracks");

    hx_set_param(h, "t1_c0_step_0_toggle", "60 100");
    hx_set_param(h, "t1_launch_clip", "0");
    hx_set_param(h, "transport", "play");
    hx_render(h, 400);
    HX_ASSERT(m->clip_playing, "rig: the clip plays");

    /* Row clear while running. */
    hx_set_param(h, "row_clear", "0");
    HX_ASSERT(!live(m), "rig: the clear stopped it");
    hx_set_param(h, "undo_restore", "1");
    hx_render(h, 1200);
    HX_ASSERT(m->clip_playing, "undo did not start the cleared clip again");
    hx_set_param(h, "redo_restore", "1");
    HX_ASSERT(!live(m) && m->queued_clip < 0, "redo did not stop it again");
    hx_set_param(h, "undo_restore", "1");
    hx_render(h, 1200);
    HX_ASSERT(m->clip_playing, "a second undo did not start it");

    /* Row clear while stopped: comes back on the next Play. */
    hx_set_param(h, "transport", "stop");
    hx_render(h, 20);
    HX_ASSERT(m->will_relaunch, "rig: stop leaves it armed");
    hx_set_param(h, "row_clear", "0");
    HX_ASSERT(!m->will_relaunch, "rig: the clear disarmed it");
    hx_set_param(h, "undo_restore", "1");
    HX_ASSERT(m->will_relaunch && !m->clip_playing, "undo while stopped did not re-arm it");

    /* A clip the user stopped after the edit stays stopped. */
    hx_set_param(h, "row_clear", "0");
    hx_set_param(h, "undo_restore", "1");
    m->will_relaunch = 0;
    hx_set_param(h, "t1_c0_step_3_toggle", "62 100");
    hx_set_param(h, "t1_c0_clear", "1");      /* not live: nothing to bring back */
    hx_set_param(h, "undo_restore", "1");
    HX_ASSERT(!live(m), "undo started a clip the edit had not stopped");

    /* An undone edit on a playing clip leaves it playing. */
    hx_set_param(h, "t1_launch_clip", "0");
    hx_set_param(h, "transport", "play");
    hx_render(h, 400);
    HX_ASSERT(m->clip_playing, "rig: playing again");
    hx_set_param(h, "t1_c0_clear", "1");
    hx_set_param(h, "undo_restore", "1");
    hx_render(h, 1200);
    HX_ASSERT(m->clip_playing, "undo of a clip clear did not start it");
    hx_set_param(h, "transport", "stop");
    hx_render(h, 20);

    /* Drum clip. */
    hx_set_param(h, "t0_l0_step_0_toggle", "100");
    hx_set_param(h, "t0_launch_clip", "0");
    hx_set_param(h, "transport", "play");
    hx_render(h, 400);
    HX_ASSERT(d->clip_playing, "rig: the drum clip plays");
    hx_set_param(h, "t0_c0_drum_reset", "1");
    HX_ASSERT(!live(d), "rig: the reset stopped it");
    hx_set_param(h, "undo_restore", "1");
    hx_render(h, 1200);
    HX_ASSERT(d->clip_playing, "undo of a drum reset did not start it");
    hx_set_param(h, "redo_restore", "1");
    HX_ASSERT(!live(d), "redo of a drum reset did not stop it");

    hx_destroy(h);
    printf("PASS: undo restarts a clip its edit stopped\n");
    return 0;
}
