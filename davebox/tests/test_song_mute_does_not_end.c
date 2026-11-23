/* tests/test_song_mute_does_not_end.c — mute and solo are not launches. */
#include "song_test_util.h"

int main(void) {
    hx_t *h = hx_create(NULL);
    seq8_instance_t *inst = (seq8_instance_t *)h->inst;
    HX_NO_LEAD(h);
    song_note(h, 1, 0, 0, 60); song_note(h, 1, 1, 0, 61);
    song_fill(h, 2);
    song_play_from(h, 0);
    song_run_to(h, 40);
    hx_set_param(h, "t1_mute", "1");
    hx_set_param(h, "t1_mute", "0");
    hx_set_param(h, "t2_solo", "1");
    hx_set_param(h, "t2_solo", "0");
    HX_ASSERT(inst->song.run == SONG_RUNNING, "mute or solo ended the song");
    song_run_to(h, SONG_BAR + 2);
    HX_ASSERT(inst->song.cur == 1 && inst->tracks[1].active_clip == 1, "the song did not carry on");
    hx_set_param(h, "transport", "stop");
    hx_destroy(h);
    printf("PASS: mute and solo do not end the song\n");
    return 0;
}
