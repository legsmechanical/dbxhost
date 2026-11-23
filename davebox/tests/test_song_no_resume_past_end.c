/* tests/test_song_no_resume_past_end.c — an ended song whose position ran off
 * the end has nowhere to resume, and the transport keeps playing. */
#include "song_test_util.h"

int main(void) {
    hx_t *h = hx_create(NULL);
    seq8_instance_t *inst = (seq8_instance_t *)h->inst;
    char pos[64];
    HX_NO_LEAD(h);
    for (int c = 0; c < 3; c++) song_note(h, 1, c, 0, 60 + c);
    song_fill(h, 2);
    song_play_from(h, 0);
    song_run_to(h, 40);
    hx_set_param(h, "t1_launch_clip", "2");

    /* a resume tapped in the last bar runs off the end with it */
    song_run_to(h, SONG_BAR + 10);
    hx_set_param(h, "song_resume", "1");
    HX_ASSERT(inst->song.resume, "control: the resume is waiting");
    song_run_to(h, 2 * SONG_BAR + 2);
    HX_ASSERT(inst->playing, "the end of an ended song stopped the transport");
    HX_ASSERT(inst->song.run == SONG_ENDED && inst->song.past, "the position did not run off the end");
    HX_ASSERT(!inst->song.resume, "the resume survived the end");
    HX_ASSERT(inst->tracks[1].active_clip == 2, "the hand's clip was replaced");
    hx_get_param(h, "song_pos", pos, sizeof pos);
    HX_ASSERT(pos[0] == '0', "song_pos past the end");

    /* tapping now only selects */
    hx_set_param(h, "song_resume", "0");
    hx_set_param(h, "song_jump", "1");
    HX_ASSERT(!inst->song.resume && !inst->song.jump, "past the end, a tap armed the song");
    HX_ASSERT(inst->song.sel == 1, "the tap did not select");
    song_run_to(h, 4 * SONG_BAR + 2);
    HX_ASSERT(inst->playing && inst->tracks[1].active_clip == 2, "something resumed past the end");

    /* Play from a section starts it clean */
    song_play_from(h, 0);
    song_run_to(h, 10);
    HX_ASSERT(inst->song.run == SONG_RUNNING && !inst->song.past, "a new play kept the old end");
    HX_ASSERT(inst->tracks[1].active_clip == 0, "a new play did not take the track");

    /* the playing position's section deleted while ended, nothing after it */
    hx_set_param(h, "t1_launch_clip", "2");
    song_run_to(h, SONG_BAR + 2);
    hx_set_param(h, "song_del1", "");
    HX_ASSERT(inst->song.past, "the deleted last section left a position");
    hx_set_param(h, "transport", "stop");
    song_flush(h);
    HX_ASSERT(!song_hung(), "a note hung");
    hx_destroy(h);
    printf("PASS: nothing resumes past the end\n");
    return 0;
}
