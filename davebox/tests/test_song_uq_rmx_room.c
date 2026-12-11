/* tests/test_song_uq_rmx_room.c — the room a Make unique asks for before it
 * queues a copy (ur_copy_cost) covers a remixed Slicer clip written finer
 * than its own step (ur_rmx_tps): the remix is not built for the check, so
 * the copy is counted at the finest step it may take (ur_tps_floor).
 *
 * A Slicer clip at 1 bar a step (384 ticks), a 256-step region of it:
 *   - REMIX off: the copy keeps the clip's step — 16 written steps, no block
 *   - REMIX on: counted at 12 ticks a step — 512 written steps, a block
 *   - a copy of a stage (built from a remixed clip, its remix written in and
 *     REMIX off): counted at its own step again
 *   - a region too long for a clip at the finest step: counted at the finest
 *     that fits, never refused for its size by the count alone */
#include "song_test_util.h"

int main(void) {
    hx_t *h = hx_create(NULL);
    seq8_instance_t *I = (seq8_instance_t *)h->inst;
    HX_NO_LEAD(h);
    hx_set_param(h, "t5_convert_to_slicer", "");
    hx_set_param(h, "t5_c0_step_0_toggle", "68 100");
    hx_set_param(h, "t5_c0_length", "4");
    hx_set_param(h, "t5_c0_resolution", "5");              /* 1 bar a step */
    hx_render(h, 2);
    clip_t *cl = &I->tracks[5].clips[0];
    HX_ASSERT(I->tracks[5].pad_mode == PAD_MODE_SLICER, "setup: track 6 is a Slicer");
    HX_ASSERT(cl->ticks_per_step == 384, "setup: the clip is at 1 bar a step");

    /* internal: the room a copy is counted at (ur_copy_cost) — no read-back */
    const size_t plain = ur_copy_cost(I, 5, 0, 0, 256, 0, 0, 0, 0);
    cl->pfx_params.rmx_on = 1;                              /* internal: fixture — REMIX on */
    const size_t rmx = ur_copy_cost(I, 5, 0, 0, 256, 0, 0, 0, 0);
    const size_t staged = ur_copy_cost(I, 5, 0, 0, 256, 1, 0, 0, 256);
    char m[160];
    snprintf(m, sizeof m, "REMIX off: %zu bytes (want none: 16 written steps)", plain);
    HX_ASSERT(plain == 0, m);
    snprintf(m, sizeof m, "REMIX on: %zu bytes (want a block: 512 written steps at 12 ticks)", rmx);
    HX_ASSERT(rmx > 0 && rmx == ur_blk_cost(768), m);
    snprintf(m, sizeof m, "a stage's copy: %zu bytes (want its own step's, none)", staged);
    HX_ASSERT(staged == 0, m);

    /* the finest that fits: 999 bars (15984 steps) at 12 ticks is past a
     * clip's most; at 24 it fits */
    const size_t lng = ur_copy_cost(I, 5, 0, 0, 15984, 0, 0, 0, 0);
    snprintf(m, sizeof m, "999 bars remixed: %zu bytes (want the 24-tick copy's: 15984 steps, a 16128-step block)", lng);
    HX_ASSERT(lng > 0 && lng == ur_blk_cost(16128), m);
    HX_ASSERT(ur_tps_floor(384, 15984u * TICKS_PER_STEP) == 24, "the floor of 999 bars is 24 ticks");
    HX_ASSERT(ur_tps_floor(384, 256u * TICKS_PER_STEP) == 12, "the floor of 16 bars is 12 ticks");

    hx_destroy(h);
    printf("PASS: the room a remixed Slicer copy asks for covers a finer step\n");
    return 0;
}
