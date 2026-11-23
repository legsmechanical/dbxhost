/* tests/test_song_end_clock_follow.c — under clock follow the end asks Move to
 * stop, and the tracks are silent while Move's stop travels back. */
#include "song_test_util.h"

int main(void) {
    hx_t *h = hx_create(NULL);
    seq8_instance_t *inst = (seq8_instance_t *)h->inst;
    HX_NO_LEAD(h);
    song_note(h, 1, 0, 15, 60);
    hx_set_param(h, "t1_c0_step_15_gate", "96");
    song_fill(h, 1);
    song_cap_reset(h);
    song_play_from(h, 0);
    song_run_to(h, SONG_BAR - 1);
    HX_ASSERT(song_on_n == 1, "control: the note played");

    /* Move is running: the stop goes to Move, db does not stop itself */
    inst->clock_follow_on = 1;
    inst->ext_transport_running = 1;
    inst->ext_clock_seen = 0;
    inst->follow_solo = 1;
    inst->solo_tick_delta = inst->tick_delta ? inst->tick_delta : 1;
    { int g = 4000; while (inst->song.run != SONG_OFF && g-- > 0) { hx_render(h, 1); song_cap_drain(song_now(h)); } }
    HX_ASSERT(inst->song.run == SONG_OFF, "the song did not end under follow");
    HX_ASSERT(inst->move_play_inject_phase != 0, "no stop was requested from Move");
    HX_ASSERT(inst->playing, "db stopped itself instead of waiting for Move");
    HX_ASSERT(!inst->tracks[1].clip_playing, "the track kept playing past the end");
    HX_ASSERT(inst->tracks[1].will_relaunch, "the next Play would not bring the track back");
    HX_ASSERT(inst->tracks[1].play_pending_count == 0, "a note outlived the song");
    { int n = song_on_n; hx_render(h, 400); song_cap_drain(song_now(h)); HX_ASSERT(song_on_n == n, "a note played after the end"); }
    ext_transport_stop(inst);
    song_flush(h);
    HX_ASSERT(!song_hung(), "a note hung under clock follow");

    /* Move not running: db stops itself */
    inst->ext_transport_running = 0;
    inst->follow_solo = 0;
    inst->clock_follow_on = 0;
    song_cap_reset(h);
    song_play_from(h, 0);
    song_run_to(h, SONG_BAR / 2);
    inst->clock_follow_on = 1;
    inst->follow_solo = 1;
    { int g = 4000; while (inst->playing && g-- > 0) hx_render(h, 1); }
    HX_ASSERT(!inst->playing && inst->song.run == SONG_OFF, "a local follow stop did not stop");
    hx_destroy(h);
    printf("PASS: the song's end under clock follow\n");
    return 0;
}
