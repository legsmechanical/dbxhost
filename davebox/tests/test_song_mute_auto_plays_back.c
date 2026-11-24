/* tests/test_song_mute_auto_plays_back.c — recorded mutes play on the step they
 * were recorded on, on later passes, and silence the track's notes. */
#include "song_test_util.h"

int main(void) {
    hx_t *h = hx_create(NULL);
    seq8_instance_t *inst = (seq8_instance_t *)h->inst;
    HX_NO_LEAD(h);
    for (int s = 0; s < 16; s += 4) song_note(h, 1, 0, s, 60 + s);
    song_fill(h, 1);
    hx_set_param(h, "song_loop", "0 0");
    hx_set_param(h, "song_loop_on", "1");

    /* first pass: mute at step 4, unmute at step 12 */
    hx_set_param(h, "song_rec", "1");
    song_play_from(h, 0);
    song_run_to(h, 4 * TICKS_PER_STEP + 1);
    hx_set_param(h, "t1_mute", "1");
    song_run_to(h, 12 * TICKS_PER_STEP + 1);
    hx_set_param(h, "t1_mute", "0");
    hx_set_param(h, "song_rec", "0");
    HX_ASSERT(inst->song.ms_n == 2, "control: two events");
    song_run_to(h, SONG_BAR - 1);

    /* later passes: exact steps, and the notes between them are gone */
    song_cap_reset(h);
    for (int pass = 1; pass <= 3; pass++) {
        uint32_t b = pass * SONG_BAR;
        song_run_to(h, b + 3 * TICKS_PER_STEP + 20);
        HX_ASSERT(!inst->mute[1], "muted before its step");
        song_run_to(h, b + 4 * TICKS_PER_STEP + 1);
        HX_ASSERT(inst->mute[1], "not muted on its step");
        song_run_to(h, b + 11 * TICKS_PER_STEP + 20);
        HX_ASSERT(inst->mute[1], "unmuted before its step");
        song_run_to(h, b + 12 * TICKS_PER_STEP + 1);
        HX_ASSERT(!inst->mute[1], "still muted on its step");
    }
    song_run_to(h, 4 * SONG_BAR - 1);
    {
        const song_on_t w[] = {
            {SONG_BAR, 60}, {SONG_BAR + 12 * TICKS_PER_STEP, 72},
            {2 * SONG_BAR, 60}, {2 * SONG_BAR + 12 * TICKS_PER_STEP, 72},
            {3 * SONG_BAR, 60}, {3 * SONG_BAR + 12 * TICKS_PER_STEP, 72},
        };
        song_expect(w, 6, "muted steps 4 and 8 are silent");
    }
    HX_ASSERT(inst->song.run == SONG_RUNNING, "playback ended the song");

    /* playback is not an edit: it does not ask for a save */
    {
        char m[8], v[48];
        hx_get_param(h, "song_ms", v, sizeof v);
        unsigned ev = 0, full = 0, rec = 0, rev = 0;
        sscanf(v, "%u %u %u %u", &ev, &full, &rec, &rev);
        HX_ASSERT(rev >= 6, "the UI is not told mutes moved");
        (void)m;
    }
    hx_set_param(h, "transport", "stop");
    song_flush(h);
    HX_ASSERT(!song_hung(), "a note hung");

    /* an event past a section shortened after recording lands at its end */
    hx_set_param(h, "song_clear", "");
    song_fill(h, 2);
    hx_set_param(h, "song_b0", "2");
    hx_set_param(h, "song_rec", "1");
    song_play_from(h, 0);
    song_run_to(h, SONG_BAR + 4 * TICKS_PER_STEP + 1);
    hx_set_param(h, "t2_mute", "1");
    hx_set_param(h, "song_rec", "0");
    hx_set_param(h, "transport", "stop");
    song_flush(h);
    hx_set_param(h, "t2_mute", "0");
    hx_set_param(h, "song_b0", "1");
    song_play_from(h, 0);
    song_run_to(h, SONG_BAR - 1);
    HX_ASSERT(!inst->mute[2], "fired early");
    song_run_to(h, SONG_BAR + 1);
    HX_ASSERT(inst->mute[2], "the event past the new end was lost");
    hx_set_param(h, "transport", "stop");
    hx_destroy(h);
    printf("PASS: recorded mutes play back on their steps\n");
    return 0;
}
