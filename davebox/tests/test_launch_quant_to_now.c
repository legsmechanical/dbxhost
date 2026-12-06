/* tests/test_launch_quant_to_now.c — a clip queued under a longer Launch
 * setting, then Launch turned to Now while the transport runs: it launches at
 * the next step, through the one launch body, like any boundary launch (Now's
 * boundary is one step). So it is placed at the song position, the playing
 * clip's notes end, and the incoming clip's program change goes out.
 *
 * Before: turning Launch to Now switched every queued clip on the spot by a
 * copy of its own, which sent no program change and silenced nothing. Launch
 * is a set-and-forget setting (Josh, 2026-12-06), so the copy was deleted
 * rather than mended.
 *
 * Rig as test_scene_launch_matches_clip_launch: t1 clip A (16 steps) holds a
 * note through step 29; clip B is 12 steps with program 42. */
#include "harness.h"

int main(void) {
    hx_t *h = hx_create(NULL);
    HX_ASSERT(h, "create failed");
    HX_NO_LEAD(h);
    seq8_instance_t *I = (seq8_instance_t *)h->inst;
    seq8_track_t *tr = &I->tracks[1];
    hx_set_param(h, "t1_c0_step_13_toggle", "60 100");
    hx_set_param(h, "t1_c0_step_13_gate", "200");        /* still sounding at step 29 */
    hx_set_param(h, "t1_c1_step_0_toggle", "62 100");
    hx_set_param(h, "t1_c1_loop_set", "12");             /* clip B: 12 steps */
    hx_set_param(h, "t1_c1_program", "42");
    HX_ASSERT(tr->clips[1].length == 12 && tr->clips[0].length == 16, "rig: clip lengths");

    hx_set_param(h, "launch_quant", "5");                 /* 1 bar */
    hx_set_param(h, "transport", "play_focus:1:0");
    { int g = 0; while (!(I->global_tick == 29 && I->master_tick_in_step >= 2) && g++ < 4000) hx_render(h, 1); }
    HX_ASSERT(I->global_tick == 29 && tr->clip_playing && tr->active_clip == 0, "rig: clip A playing at song step 29");
    HX_ASSERT(tr->pfx.pitch_refcount[60] == 1, "rig: clip A's note is sounding");

    hx_set_param(h, "t1_launch_clip", "1");
    HX_ASSERT(tr->active_clip == 0 && tr->queued_clip == 1, "rig: at 1 bar, clip B waits for the bar");

    const int from = hx_stub_event_count();
    const int ch = tr->channel & 0x0F;
    hx_set_param(h, "launch_quant", "0");
    HX_ASSERT(I->launch_quant == 0, "Launch did not take Now");
    HX_ASSERT(tr->active_clip == 0 && tr->queued_clip == 1,
              "turning Launch to Now switched the queued clip on the spot (by a copy of the launch)");

    /* the next step: clip B comes in through the boundary launch */
    { int g = 0; while (tr->active_clip == 0 && I->global_tick < 31 && g++ < 800) hx_render(h, 1); }
    HX_ASSERT(I->global_tick == 30 && tr->active_clip == 1 && tr->queued_clip < 0 && tr->clip_playing,
              "clip B did not launch at the next step");
    {
        char m[96];
        snprintf(m, sizeof m, "clip B came in at step %u, not the song position (30 %% 12 = 6)", (unsigned)tr->current_step);
        HX_ASSERT(tr->current_step == 6, m);
    }
    hx_render(h, 400);
    HX_ASSERT(tr->pfx.pitch_refcount[60] == 0, "clip A's note did not end");
    int off = 0, prog = 0;
    for (int i = from; i < hx_stub_event_count(); i++) {
        const hx_midi_event *e = hx_stub_event(i);
        const int st = e->bytes[1] & 0xF0, c = e->bytes[1] & 0x0F;
        if (c != ch) continue;
        if (e->bytes[2] == 60 && (st == 0x80 || (st == 0x90 && e->bytes[3] == 0))) off++;
        if (st == 0xC0 && e->bytes[2] == 42) prog++;
    }
    HX_ASSERT(off >= 1, "clip A's held note got no note-off");
    HX_ASSERT(prog == 1, "clip B's program change did not go out once");

    /* CONTROL: a press made at Now still switches at once */
    hx_set_param(h, "t1_launch_clip", "0");
    HX_ASSERT(tr->active_clip == 0 && tr->queued_clip < 0, "control: a press at Now did not switch at once");

    hx_destroy(h);
    printf("PASS: launch_quant_to_now (queued clip launches at the next step, placed, silenced, program sent)\n");
    return 0;
}
