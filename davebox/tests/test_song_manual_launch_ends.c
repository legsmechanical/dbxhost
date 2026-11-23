/* tests/test_song_manual_launch_ends.c — every launch or stop by hand ends the
 * song and leaves the transport playing. A launch the UI makes by itself does
 * not. A waiting resume or jump is cancelled by the next hand. */
#include "song_test_util.h"

typedef struct { const char *key, *val; } hand_t;

static void start(hx_t *h) {
    hx_set_param(h, "transport", "stop");
    song_flush(h);
    song_play_from(h, 0);
    song_run_to(h, song_now(h) + 40);
}

int main(void) {
    hx_t *h = hx_create(NULL);
    seq8_instance_t *inst = (seq8_instance_t *)h->inst;
    static const hand_t hands[] = {
        {"t1_launch_clip", "3"}, {"t1_stop_at_end", "1"}, {"t1_deactivate", "1"},
        {"launch_scene", "3"}, {"launch_scene_quant", "3"}, {"transport", "deactivate_all"},
    };
    char m[96], pos[64];
    HX_NO_LEAD(h);
    for (int c = 0; c < 4; c++) song_note(h, 1, c, 0, 60 + c);
    song_fill(h, 3);

    for (size_t i = 0; i < sizeof hands / sizeof hands[0]; i++) {
        start(h);
        HX_ASSERT(inst->song.run == SONG_RUNNING, "control: the song runs");
        hx_set_param(h, hands[i].key, hands[i].val);
        snprintf(m, sizeof m, "%s did not end the song", hands[i].key);
        HX_ASSERT(inst->song.run == SONG_ENDED, m);
        snprintf(m, sizeof m, "%s stopped the transport", hands[i].key);
        HX_ASSERT(inst->playing, m);
    }

    /* the UI starting a clip by itself leaves the song running */
    start(h);
    hx_set_param(h, "t1_launch_keep", "2");
    HX_ASSERT(inst->song.run == SONG_RUNNING, "a launch the UI made ended the song");
    HX_ASSERT(inst->tracks[1].active_clip == 2, "the kept launch did not launch");

    /* ended: the song no longer changes a track's clip at the boundary */
    start(h);
    hx_set_param(h, "t1_launch_clip", "3");
    song_run_to(h, SONG_BAR + 2);
    HX_ASSERT(inst->tracks[1].active_clip == 3, "an ended song took the track back");
    HX_ASSERT(inst->song.cur == 1, "the ended song's position did not move on");
    hx_get_param(h, "song_pos", pos, sizeof pos);
    HX_ASSERT(!strncmp(pos, "2 1 0", 5), "song_pos while ended");

    /* a resume waiting for the bar is cancelled by another hand */
    hx_set_param(h, "song_resume", "1");
    hx_get_param(h, "song_pos", pos, sizeof pos);
    HX_ASSERT(pos[0] == '3', "song_pos with a resume waiting");
    hx_set_param(h, "t1_launch_clip", "2");
    HX_ASSERT(!inst->song.resume, "a hand launch left the resume armed");
    song_run_to(h, 2 * SONG_BAR + 2);
    HX_ASSERT(inst->song.run == SONG_ENDED && inst->tracks[1].active_clip == 2, "the resume fired anyway");

    /* a tap on another section rejoins there, on the bar */
    start(h);
    hx_set_param(h, "t1_launch_clip", "3");
    hx_set_param(h, "song_jump", "2");
    HX_ASSERT(inst->song.run == SONG_ENDED, "the jump landed before the bar");
    song_run_to(h, SONG_BAR + 2);
    HX_ASSERT(inst->song.run == SONG_RUNNING && inst->song.cur == 2, "the jump did not rejoin");
    HX_ASSERT(inst->tracks[1].active_clip == 2, "the jump did not bring the section's clip");

    /* a hand launch queued for the bar gives way to a resume on that bar */
    start(h);
    inst->launch_quant = 5;
    hx_set_param(h, "t1_launch_clip", "3");
    hx_set_param(h, "song_resume", "0");
    song_run_to(h, SONG_BAR + 2);
    HX_ASSERT(inst->song.run == SONG_RUNNING && inst->tracks[1].active_clip == 1,
              "a queued hand launch beat the resume");
    HX_ASSERT(inst->tracks[1].queued_clip < 0, "the queued launch was left behind");
    inst->launch_quant = 0;

    /* Restart: an ended song's place means nothing at bar 1 */
    start(h);
    hx_set_param(h, "t1_launch_clip", "3");
    hx_set_param(h, "transport", "restart");
    HX_ASSERT(inst->song.run == SONG_OFF, "a restart kept the ended song");

    /* Stop: nothing to resume */
    start(h);
    hx_set_param(h, "t1_launch_clip", "3");
    hx_set_param(h, "transport", "stop");
    song_flush(h);
    HX_ASSERT(inst->song.run == SONG_OFF, "Stop kept the ended song");
    HX_ASSERT(!song_hung(), "a note hung");

    /* the last step before a rejoin plays nothing ahead of its tick */
    start(h);
    hx_set_param(h, "t1_launch_clip", "3");
    hx_set_param(h, "song_resume", "0");
    song_run_to(h, 15 * TICKS_PER_STEP + 1);
    HX_ASSERT(inst->song.edge, "the step before a resume is not marked");
    song_run_to(h, SONG_BAR + 1);
    HX_ASSERT(!inst->song.edge, "the mark outlived the bar line");

    /* a hand launch takes only its own track off the song's clock */
    start(h);
    song_run_to(h, SONG_BAR + 2);
    HX_ASSERT(SONG_ORIGIN_TICKS(inst, &inst->tracks[1]) == SONG_BAR, "control: the song's origin");
    hx_set_param(h, "t1_launch_clip", "3");
    HX_ASSERT(SONG_ORIGIN_TICKS(inst, &inst->tracks[1]) == 0, "the launched clip kept the song's origin");
    HX_ASSERT(SONG_ORIGIN_TICKS(inst, &inst->tracks[2]) == SONG_BAR, "another track lost its origin");
    hx_set_param(h, "transport", "stop");
    song_flush(h);

    /* a song still waiting for Move's start has no position to keep */
    inst->clock_follow_on = 1;
    song_play_from(h, 0);
    HX_ASSERT(inst->song.run == SONG_RUNNING && !inst->playing, "control: waiting for Move");
    hx_set_param(h, "launch_scene", "3");
    HX_ASSERT(inst->song.run == SONG_OFF, "a launch while waiting left an ended song");
    hx_set_param(h, "transport", "stop");
    inst->clock_follow_on = 0;
    hx_destroy(h);
    printf("PASS: every hand launch or stop ends the song\n");
    return 0;
}
