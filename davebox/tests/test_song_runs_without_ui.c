/* tests/test_song_runs_without_ui.c — the run lives in the DSP: no UI poll is
 * needed, its state is never saved, a hand launch during a song is safe, and a
 * drum track restarts with its section too. */
#include "song_test_util.h"

int main(void) {
    hx_t *h = hx_create(NULL);
    seq8_instance_t *inst = (seq8_instance_t *)h->inst;
    static char a[SONG_BLOB_MAX];
    HX_NO_LEAD(h);
    song_note(h, 1, 0, 0, 60); song_note(h, 1, 1, 0, 61);
    song_fill(h, 2);
    hx_set_param(h, "song_loop", "0 1");
    hx_set_param(h, "song_loop_on", "1");

    /* runtime state is not in the file */
    int n0 = song_save_blob(inst, a);
    song_play_from(h, 1);
    hx_render(h, 40);
    HX_ASSERT(inst->song.run == SONG_RUNNING, "not running");
    {
        int n1 = song_save_blob(inst, song_blob);
        const char *x = strstr(a, "\"sgv\""), *y = strstr(song_blob, "\"sgv\"");
        HX_ASSERT(x && y, "control: the song is in both saves");
        HX_ASSERT(!strncmp(x, y, 60), "the running song changed its saved form");
        (void)n0; (void)n1;
    }
    {
        char pos[64];
        hx_get_param(h, "song_pos", pos, sizeof pos);
        HX_ASSERT(!strncmp(pos, "1 1 0 1 -1", 10), "song_pos while running");
    }
    hx_set_param(h, "transport", "stop");
    song_flush(h);
    {
        char pos[64];
        hx_get_param(h, "song_pos", pos, sizeof pos);
        HX_ASSERT(pos[0] == '0', "song_pos after stop");
    }

    /* a hand launch mid-section plays until the next boundary, then the song
     * takes the track back; nothing hangs */
    song_note(h, 1, 5, 2, 75);
    song_cap_reset(h);
    song_play_from(h, 0);
    song_run_to(h, 10);
    hx_set_param(h, "t1_launch_clip", "5");
    HX_ASSERT(inst->tracks[1].active_clip == 5 && inst->song.run == SONG_RUNNING, "hand launch");
    song_run_to(h, SONG_BAR - 1);
    HX_ASSERT(song_on_n == 2 && song_ons[1].note == 75, "the launched clip did not play");
    song_run_to(h, SONG_BAR + 1);
    HX_ASSERT(inst->tracks[1].active_clip == 1, "the song did not take the track back");
    /* a quantized hand launch waiting at the bar line wins that section */
    inst->launch_quant = 5;
    hx_set_param(h, "t1_launch_clip", "5");
    song_run_to(h, 2 * SONG_BAR + 1);
    HX_ASSERT(inst->tracks[1].active_clip == 5 && inst->tracks[1].queued_clip < 0, "a queued launch at a boundary");
    inst->launch_quant = 0;
    /* stop a track by hand: it comes back at the next boundary */
    hx_set_param(h, "t1_deactivate", "1");
    song_run_to(h, 3 * SONG_BAR + 1);
    HX_ASSERT(inst->tracks[1].clip_playing, "a section brings its tracks back");
    hx_set_param(h, "transport", "stop");
    song_flush(h);
    HX_ASSERT(!song_hung(), "a note hung after a hand launch");

    /* a drum track: lane playheads restart with the section */
    hx_set_param(h, "song_clear", "");
    HX_ASSERT(inst->tracks[0].pad_mode == PAD_MODE_DRUM, "t0 is a drum track");
    hx_lane_w(inst->tracks[0].drum_clips[0], 0)->clip.length = 32;
    hx_lane_w(inst->tracks[0].drum_clips[0], 0)->clip.loop_cycle = 7;
    hx_set_param(h, "song_s0", "0"); hx_set_param(h, "song_s1", "0");
    hx_set_param(h, "song_b0", "1"); hx_set_param(h, "song_b1", "1");
    song_cap_reset(h);
    song_play_from(h, 0);
    song_run_to(h, SONG_BAR - 1);
    HX_ASSERT(inst->tracks[0].drum_current_step[0] == 15, "control: the 2-bar lane in its first bar");
    song_run_to(h, SONG_BAR + 2);
    HX_ASSERT(inst->tracks[0].drum_current_step[0] == 0, "a drum lane did not restart at the boundary");
    HX_ASSERT(dl_r(inst->tracks[0].drum_clips[0], 0)->clip.loop_cycle == 0, "a drum lane's Iter did not restart");

    /* A song cleared while it runs leaves the transport to the hand */
    hx_set_param(h, "song_clear", "");
    HX_ASSERT(inst->song.run == SONG_OFF && inst->playing, "clear ends the run, not the transport");
    hx_set_param(h, "transport", "stop");
    song_flush(h);
    HX_ASSERT(!song_hung(), "a note hung after clearing the song");
    hx_destroy(h);
    printf("PASS: the song runs in the DSP\n");
    return 0;
}
