/* tests/test_song_mute_auto_chase_on_jump.c — a start, jump, wrap or resume lands
 * with the state the recorded events leave at that point. */
#include "song_test_util.h"

int main(void) {
    hx_t *h = hx_create(NULL);
    seq8_instance_t *inst = (seq8_instance_t *)h->inst;
    HX_NO_LEAD(h);
    song_fill(h, 4);
    hx_set_param(h, "t6_mute", "1");           /* muted before the first event: the base */

    /* section 2: t1 muted; section 3: t1 back, t2 soloed */
    hx_set_param(h, "song_rec", "1");
    song_play_from(h, 0);
    song_run_to(h, SONG_BAR + 2 * TICKS_PER_STEP + 1);
    hx_set_param(h, "t1_mute", "1");
    song_run_to(h, 2 * SONG_BAR + 2 * TICKS_PER_STEP + 1);
    hx_set_param(h, "t1_mute", "0");
    hx_set_param(h, "t2_solo", "1");
    hx_set_param(h, "song_rec", "0");
    hx_set_param(h, "transport", "stop");
    song_flush(h);
    HX_ASSERT(inst->song.ms_base_mute == (1u << 6), "the base mute");

    /* a start from the top: the base */
    hx_set_param(h, "t3_mute", "1");           /* a stray hand mute: not in the song */
    song_play_from(h, 0);
    song_run_to(h, 4);
    HX_ASSERT(inst->mute[6] && !inst->mute[1] && !inst->mute[3] && !inst->solo[2], "start from the top");
    hx_set_param(h, "transport", "stop");
    song_flush(h);

    /* a start from section 3: section 2's mute applied, section 3's not yet */
    song_play_from(h, 2);
    song_run_to(h, 4);
    HX_ASSERT(inst->mute[1] && !inst->solo[2], "start mid-song");
    song_run_to(h, 2 * TICKS_PER_STEP + 2);
    HX_ASSERT(!inst->mute[1] && inst->solo[2], "the section's own events still play");

    /* a jump backwards undoes what came after it */
    hx_set_param(h, "song_jump", "0");
    song_run_to(h, SONG_BAR + 2);
    HX_ASSERT(inst->song.cur == 0 && !inst->mute[1] && !inst->solo[2], "jump back");
    /* a jump forward applies what it skipped */
    hx_set_param(h, "song_jump", "3");
    song_run_to(h, 2 * SONG_BAR + 2);
    HX_ASSERT(inst->song.cur == 3 && !inst->mute[1] && inst->solo[2], "jump forward");
    hx_set_param(h, "transport", "stop");
    song_flush(h);

    /* a loop wrap goes back to the state at the loop's start */
    hx_set_param(h, "song_loop", "1 2");
    hx_set_param(h, "song_loop_on", "1");
    song_play_from(h, 2);
    song_run_to(h, SONG_BAR - 2);
    HX_ASSERT(inst->solo[2], "control: soloed at the end of the loop");
    song_run_to(h, SONG_BAR + 2);
    HX_ASSERT(inst->song.cur == 1 && !inst->solo[2] && !inst->mute[1], "the wrap did not chase");
    hx_set_param(h, "song_loop_clear", "");
    hx_set_param(h, "transport", "stop");
    song_flush(h);

    /* while ended nothing plays; a resume chases */
    song_play_from(h, 0);
    song_run_to(h, 10);
    hx_set_param(h, "t5_launch_clip", "9");
    song_run_to(h, SONG_BAR + 4 * TICKS_PER_STEP);
    HX_ASSERT(inst->song.run == SONG_ENDED && !inst->mute[1], "an ended song played a mute");
    hx_set_param(h, "song_resume", "1");
    song_run_to(h, 2 * SONG_BAR + 1);
    HX_ASSERT(inst->song.run == SONG_RUNNING && inst->mute[1], "the resume did not chase");
    hx_set_param(h, "transport", "stop");
    song_flush(h);

    /* with nothing recorded, a start leaves the hand's mutes alone */
    hx_set_param(h, "song_ms_clear", "1");
    hx_set_param(h, "t4_mute", "1");
    song_play_from(h, 0);
    song_run_to(h, 4);
    HX_ASSERT(inst->mute[4], "a song with no events touched a mute");
    hx_set_param(h, "transport", "stop");
    hx_destroy(h);
    printf("PASS: a jump, start, wrap or resume chases the recorded state\n");
    return 0;
}
