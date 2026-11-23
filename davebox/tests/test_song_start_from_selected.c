/* tests/test_song_start_from_selected.c — Play starts at the given section, on
 * its first tick; plain transport play never starts the song. */
#include "song_test_util.h"

int main(void) {
    hx_t *h = hx_create(NULL);
    seq8_instance_t *inst = (seq8_instance_t *)h->inst;
    HX_NO_LEAD(h);
    for (int c = 0; c < 3; c++) song_note(h, 1, c, 0, 60 + c);
    song_fill(h, 3);
    hx_set_param(h, "song_sel", "2");

    song_cap_reset(h);
    hx_set_param(h, "t1_launch_clip", "0");
    hx_set_param(h, "transport", "play");
    song_run_to(h, SONG_BAR / 2);
    HX_ASSERT(inst->song.run == SONG_OFF, "plain Play started the song");
    { const song_on_t w[] = {{0, 60}}; song_expect(w, 1, "plain Play plays the clip"); }
    hx_set_param(h, "transport", "stop");
    song_flush(h);

    song_cap_reset(h);
    song_play_from(h, 2);
    HX_ASSERT(inst->song.run == SONG_RUNNING && inst->song.cur == 2, "song_play did not run");
    song_run_to(h, SONG_BAR - 1);
    { const song_on_t w[] = {{0, 62}}; song_expect(w, 1, "starts at the selected section"); }
    hx_set_param(h, "transport", "stop");
    song_flush(h);
    HX_ASSERT(inst->song.run == SONG_OFF, "Stop did not end the run");

    /* while playing: back to the section's top, nothing left over */
    song_cap_reset(h);
    song_play_from(h, 0);
    song_run_to(h, SONG_BAR / 2 + 5);
    song_cap_reset(h);
    song_play_from(h, 1);
    song_run_to(h, SONG_BAR / 2);
    { const song_on_t w[] = {{0, 61}}; song_expect(w, 1, "restart from a section"); }

    hx_set_param(h, "transport", "stop");
    song_flush(h);

    /* a clip picked while stopped does not override the section */
    hx_set_param(h, "t1_launch_clip", "0");
    HX_ASSERT(inst->tracks[1].queued_clip == 0 || inst->tracks[1].active_clip == 0, "control: the pick");
    inst->launch_quant = 5;
    hx_set_param(h, "t1_launch_clip", "0");
    HX_ASSERT(inst->tracks[1].queued_clip == 0, "control: a launch is waiting");
    song_cap_reset(h);
    song_play_from(h, 1);
    song_run_to(h, SONG_BAR / 2);
    inst->launch_quant = 0;
    { const song_on_t w[] = {{0, 61}}; song_expect(w, 1, "a stale pick overrode the section"); }

    /* out of range: refused, nothing changes */
    hx_set_param(h, "transport", "stop");
    song_flush(h);
    song_play_from(h, 3);
    HX_ASSERT(!inst->playing && inst->song.run == SONG_OFF, "a section past the end started");
    hx_destroy(h);
    printf("PASS: song starts from the selected section\n");
    return 0;
}
