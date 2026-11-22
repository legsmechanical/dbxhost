/* tests/test_lazy_lane_iter_parity.c — a lane given memory mid-song counts its
 * Iter cycles exactly as if it had always had its own.
 *
 * Before lazy lanes every lane counted its own loop wraps (loop_cycle), empty
 * or not, so an Iter-conditioned note added to an empty lane after N bars
 * fired on the cycle N bars implied. An unowned lane now shares the clip's
 * empty_loop_cycle, and dl_w seeds the new lane from it.
 *
 * Control: lane 6 is given memory BEFORE playback (an identity pfx write) with
 * the same default geometry as lane 5, which stays unowned. Play 3 bars; then
 * the same Iter note (len 2, idx 1: even cycles) goes on step 1 of both lanes.
 *   - lane 5's new memory carries loop_cycle 3, the same as lane 6's;
 *   - over the next 4 wraps both lanes fire the same number of times (2).
 * Then the transport-start reset: both counts, owned and shared, go to 0.
 */
#include "harness.h"

static int note_ons(int pitch) {
    int i, n = 0;
    for (i = 0; i < hx_stub_event_count(); i++) {
        const hx_midi_event *e = hx_stub_event(i);
        if (e->kind == HX_PARAM_SET) continue;
        if ((e->bytes[1] & 0xF0) == 0x90 && e->bytes[2] == (uint8_t)pitch && e->bytes[3] > 0) n++;
    }
    return n;
}

int main(void) {
    hx_t *h = hx_create(NULL);
    HX_ASSERT(h, "create failed");
    HX_NO_LEAD(h);
    seq8_instance_t *inst = (seq8_instance_t *)h->inst;
    seq8_track_t *tr = &inst->tracks[0];
    int guard;

    hx_set_param(h, "t0_l6_pfx_set", "gate_time 100");   /* identity value: lane 6 gets memory */
    drum_clip_t *dc = tr->drum_clips[tr->active_clip];
    HX_ASSERT(dc && dc->real_mask == (1u << 6), "only lane 6 owned before playback");

    hx_set_param(h, "transport", "play_focus:0:0");
    for (guard = 0; guard < 20000 && dl_r(dc, 6)->clip.loop_cycle < 3; guard++) hx_render(h, 1);
    HX_ASSERT(dl_r(dc, 6)->clip.loop_cycle == 3, "the owned control lane wrapped 3 times");
    HX_ASSERT(dc->empty_loop_cycle == 3, "the unowned lanes' shared count wrapped 3 times too");
    HX_ASSERT(!dl_owned(dc, 5), "lane 5 still unowned");

    hx_set_param(h, "t0_l5_step_1_toggle", "100");
    hx_set_param(h, "t0_l5_step_1_iter", "33");          /* len 2, idx 1 */
    hx_set_param(h, "t0_l6_step_1_toggle", "100");
    hx_set_param(h, "t0_l6_step_1_iter", "33");
    HX_ASSERT(dl_owned(dc, 5), "the edit gave lane 5 memory");
    HX_ASSERT(dl_r(dc, 5)->clip.loop_cycle == 3,
              "lane 5's new memory carries the 3 cycles its lane already played");

    hx_clear_capture(h);
    for (guard = 0; guard < 40000 && dl_r(dc, 6)->clip.loop_cycle < 7; guard++) hx_render(h, 1);
    HX_ASSERT(dl_r(dc, 6)->clip.loop_cycle == 7, "4 more wraps");
    HX_ASSERT(dl_r(dc, 5)->clip.loop_cycle == 7, "lane 5 counted them in step");
    {
        int n5 = note_ons(DRUM_BASE_NOTE + 5), n6 = note_ons(DRUM_BASE_NOTE + 6);
        if (n5 != n6 || n6 != 2) {
            fprintf(stderr, "FAIL: Iter hits: lane 5 %d, lane 6 %d (want 2 and 2)\n", n5, n6);
            return 1;
        }
    }

    /* transport start resets every Iter count, the shared one included */
    hx_set_param(h, "transport", "stop");
    dc->empty_loop_cycle = 9;
    hx_set_param(h, "transport", "play_focus:0:0");
    HX_ASSERT(dc->empty_loop_cycle == 0, "the transport start resets the shared count");
    HX_ASSERT(dl_r(dc, 5)->clip.loop_cycle == 0 && dl_r(dc, 6)->clip.loop_cycle == 0,
              "and every owned lane's");
    hx_set_param(h, "transport", "stop");

    hx_destroy(h);
    printf("PASS: a lane materialised mid-song keeps its lane's Iter count\n");
    return 0;
}
