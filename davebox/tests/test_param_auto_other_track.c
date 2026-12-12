/* tests/test_param_auto_other_track.c — Record arms one track; a hand on
 * ANOTHER track's parameter (a Session mixer strip, a global macro) records
 * too, in that track's clip, while that clip plays.
 *
 * Until 2026-12-12 only the armed track's own flag was read: the turn was
 * heard, the LANE notice showed, and nothing was kept. Driven through the real
 * render, so the recorder runs where it really runs. */
#include "harness.h"
#include <string.h>
#include <stdio.h>

static int ok_count = 0;
#define OK(msg) do { printf("  ok   — %s\n", msg); ok_count++; } while (0)

static pa_entry_t *lane_on(seq8_instance_t *in, int t) {
    for (int i = 0; i < PA_MAX_ENTRIES; i++)
        if (in->pa_entries[i].used && in->pa_entries[i].track == t) return &in->pa_entries[i];
    return NULL;
}
/* A turn on track t's volume, held for about a beat. */
static void turn(hx_t *h, int t) {
    char k[24], v[40];
    snprintf(k, sizeof(k), "t%d_pa_live", t);
    for (int i = 0; i < 8; i++) {
        snprintf(v, sizeof(v), "%d:slot:volume %d", t, 3000 + i * 500);
        hx_set_param(h, k, v);
        hx_render(h, 20);
    }
    snprintf(k, sizeof(k), "t%d_pa_live_end", t);
    snprintf(v, sizeof(v), "%d:slot:volume", t);
    hx_set_param(h, k, v);
}
static hx_t *rig(void) {
    hx_t *h = hx_create(NULL); HX_NO_LEAD(h);
    for (int t = 0; t < 3; t++) {
        char k[24];
        snprintf(k, sizeof(k), "t%d_pad_mode", t); hx_set_param(h, k, "0");
    }
    seq8_instance_t *in = (seq8_instance_t *)h->inst;
    hx_set_param(h, "transport", "play");
    in->tracks[0].clip_playing = 1;
    in->tracks[1].clip_playing = 1;
    in->tracks[2].clip_playing = 0;
    hx_render(h, 4);
    return h;
}

int main(void) {
    printf("a hand on another track's parameter:\n");
    {
        hx_t *h = rig();
        seq8_instance_t *in = (seq8_instance_t *)h->inst;
        turn(h, 1);
        HX_ASSERT(!lane_on(in, 1), "CONTROL: Record off, the turn writes no lane");
        OK("control: nothing is written with Record off");

        hx_set_param(h, "t0_recording", "1");
        HX_ASSERT(in->tracks[0].recording && !in->tracks[1].recording, "precondition: only track 1 is armed");
        turn(h, 1);
        HX_ASSERT(lane_on(in, 1) && lane_on(in, 1)->count > 1, "the turn recorded on track 2, whose clip plays");
        OK("Record on track 1, a turn on track 2's volume: track 2's clip has the lane");

        turn(h, 2);
        HX_ASSERT(!lane_on(in, 2), "track 3's clip is stopped: there is nowhere to write");
        OK("a track whose clip is stopped records nothing");
        /* Automated in another of its clips, the same turn is a plain one: it
         * moves where the parameter rests, as with Record off. */
        hx_set_param(h, "t2_pa_set", "1 2:slot:volume 24 5000");
        int id = pa_target_id(in, "2:slot:volume");
        hx_set_param(h, "t2_pa_live", "2:slot:volume 7777");
        HX_ASSERT(((in->pa_knob_valid >> id) & 1u) && in->pa_knob[id] == 7777, "the turn is the new resting value");
        hx_set_param(h, "t2_pa_live_end", "2:slot:volume");
        OK("...and moves the resting value");

        hx_set_param(h, "t0_recording", "0");
        int n = lane_on(in, 1)->count;
        hx_set_param(h, "t1_pa_live", "1:slot:volume 100");
        hx_render(h, 200);
        HX_ASSERT(lane_on(in, 1)->count == n, "Record off again: the next turn only overrides");
        OK("Record off: the next turn writes nothing");
        hx_destroy(h);
    }
    printf("%d ok\n", ok_count);
    return 0;
}
