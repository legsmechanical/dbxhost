/* tests/test_song_end_stops_transport.c — the end of the last section stops the
 * transport on that bar line, with nothing sounding. */
#include "song_test_util.h"

int main(void) {
    hx_t *h = hx_create(NULL);
    seq8_instance_t *inst = (seq8_instance_t *)h->inst;
    HX_NO_LEAD(h);
    song_note(h, 1, 0, 0, 60); song_note(h, 1, 1, 15, 61);
    hx_set_param(h, "t1_c1_step_15_gate", "96");
    song_fill(h, 2);
    song_cap_reset(h);
    song_play_from(h, 0);
    song_run_to(h, 2 * SONG_BAR - 1);
    HX_ASSERT(inst->playing, "stopped before the end");
    { int g = 2000; while (inst->playing && g-- > 0) { hx_render(h, 1); song_cap_drain(song_now(h)); } }
    HX_ASSERT(!inst->playing, "the transport did not stop at the end");
    HX_ASSERT(inst->global_tick == 32, "the transport stopped on the wrong bar");
    HX_ASSERT(inst->song.run == SONG_OFF, "the run did not end");
    HX_ASSERT(song_on_n == 2, "a note played at or past the end");
    song_flush(h);
    HX_ASSERT(!song_hung(), "a note hung at the end of the song");

    /* Play again starts over from the selection */
    song_cap_reset(h);
    song_play_from(h, 0);
    song_run_to(h, SONG_BAR / 2);
    { const song_on_t w[] = {{0, 60}}; song_expect(w, 1, "a second pass"); }
    hx_destroy(h);
    printf("PASS: the song's end stops the transport\n");
    return 0;
}
