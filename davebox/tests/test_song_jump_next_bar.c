/* tests/test_song_jump_next_bar.c — a jump lands on the next bar line, never
 * before it, and survives the sections moving under it. */
#include "song_test_util.h"

int main(void) {
    hx_t *h = hx_create(NULL);
    seq8_instance_t *inst = (seq8_instance_t *)h->inst;
    HX_NO_LEAD(h);
    for (int c = 0; c < 4; c++) song_note(h, 1, c, 0, 60 + c);
    song_fill(h, 4);
    hx_set_param(h, "song_b0", "4");       /* a long first section */
    song_cap_reset(h);
    song_play_from(h, 0);
    song_run_to(h, SONG_BAR + 100);
    hx_set_param(h, "song_jump", "2");
    HX_ASSERT(inst->song.sel == 2, "a jump selects its section");
    song_run_to(h, 2 * SONG_BAR - 1);
    HX_ASSERT(inst->song.cur == 0, "the jump landed before the bar line");
    song_run_to(h, 3 * SONG_BAR - 1);
    {
        const song_on_t w[] = {{0, 60}, {SONG_BAR, 60}, {2 * SONG_BAR, 62}};
        song_expect(w, 3, "jump at the next bar");
    }
    HX_ASSERT(inst->song.cur == 2, "not in the jumped-to section");
    /* it plays on from there */
    song_run_to(h, 4 * SONG_BAR - 1);
    HX_ASSERT(song_on_n == 4 && song_ons[3].note == 63 && song_ons[3].tick == 3 * SONG_BAR, "did not continue");

    /* a jump to a section past the end is refused */
    hx_set_param(h, "song_jump", "9");
    HX_ASSERT(inst->song.jump == 0, "a jump past the end was kept");

    /* a section inserted before the playing one: the index follows it */
    hx_set_param(h, "song_ins0", "1");
    HX_ASSERT(inst->song.cur == 4, "the playing index did not follow an insert");
    /* the playing section deleted: the one that took its place plays next bar */
    hx_set_param(h, "song_del4", "");
    HX_ASSERT(inst->song.jump == 5 || inst->song.cur < inst->song.count, "playing index out of range");
    song_run_to(h, song_now(h) + SONG_BAR);
    HX_ASSERT(!inst->playing, "deleting the last playing section should end the song at the bar");
    song_flush(h);
    HX_ASSERT(!song_hung(), "a note hung after the delete");

    /* a jump without a running song does nothing */
    hx_set_param(h, "song_jump", "1");
    HX_ASSERT(inst->song.jump == 0 && inst->song.sel != 9, "a jump armed a stopped song");
    hx_destroy(h);
    printf("PASS: a jump lands on the next bar\n");
    return 0;
}
