/* tests/test_song_loop_wraps.c — with the loop on, the song wraps on reaching
 * the end of loop_b from inside the range; outside it, it plays through. */
#include "song_test_util.h"

int main(void) {
    hx_t *h = hx_create(NULL);
    seq8_instance_t *inst = (seq8_instance_t *)h->inst;
    HX_NO_LEAD(h);
    for (int c = 0; c < 4; c++) song_note(h, 1, c, 0, 60 + c);
    song_fill(h, 4);
    hx_set_param(h, "song_loop", "1 2");
    HX_ASSERT(inst->song.loop_set && !inst->song.loop_on, "song_loop sets the range only");
    hx_set_param(h, "song_loop_on", "1");
    HX_ASSERT(inst->song.loop_on, "song_loop_on");
    HX_ASSERT(inst->state_dirty, "a loop change is a saved change");

    song_cap_reset(h);
    song_play_from(h, 0);
    song_run_to(h, 6 * SONG_BAR - 1);
    {
        const song_on_t w[] = {{0, 60}, {SONG_BAR, 61}, {2 * SONG_BAR, 62},
                               {3 * SONG_BAR, 61}, {4 * SONG_BAR, 62}, {5 * SONG_BAR, 61}};
        song_expect(w, 6, "wraps inside the range");
    }
    HX_ASSERT(inst->playing, "a looped song stopped");
    hx_set_param(h, "transport", "stop");
    song_flush(h);

    /* started past the loop: no wrap, the end stops it */
    song_cap_reset(h);
    song_play_from(h, 3);
    { int g = 4000; while (inst->playing && g-- > 0) { hx_render(h, 1); song_cap_drain(song_now(h)); } }
    HX_ASSERT(!inst->playing && song_on_n == 1 && song_ons[0].note == 63, "past the loop it plays to the end");
    song_flush(h);

    /* loop off keeps the range and plays through */
    hx_set_param(h, "song_loop_on", "0");
    HX_ASSERT(inst->song.loop_set && inst->song.loop_a == 1 && inst->song.loop_b == 2, "off kept the range");
    song_cap_reset(h);
    song_play_from(h, 2);
    song_run_to(h, 2 * SONG_BAR - 1);
    { const song_on_t w[] = {{0, 62}, {SONG_BAR, 63}}; song_expect(w, 2, "loop off plays through"); }
    hx_set_param(h, "transport", "stop");
    song_flush(h);

    /* a bad range is refused; clear removes it */
    hx_set_param(h, "song_loop", "3 1");
    HX_ASSERT(inst->song.loop_a == 1 && inst->song.loop_b == 2, "a reversed range was taken");
    hx_set_param(h, "song_loop", "1 4");
    HX_ASSERT(inst->song.loop_b == 2, "a range past the end was taken");
    hx_set_param(h, "song_loop_clear", "");
    HX_ASSERT(!inst->song.loop_set && !inst->song.loop_on, "clear");
    hx_set_param(h, "song_loop_on", "1");
    HX_ASSERT(!inst->song.loop_on, "loop on with no range");
    hx_destroy(h);
    printf("PASS: the song loop wraps\n");
    return 0;
}
