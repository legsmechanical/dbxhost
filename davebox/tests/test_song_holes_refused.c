/* tests/test_song_holes_refused.c — a section cannot be created past the first
 * empty slot, by any verb. */
#include "song_test_util.h"
int main(void) {
    hx_t *h = hx_create(NULL);
    HX_ASSERT(h, "create failed");
    seq8_instance_t *I = (seq8_instance_t *)h->inst;
    hx_set_param(h, "song_s1", "2");
    HX_ASSERT(I->song.count == 0, "a first section at 2 is a hole");
    I->state_dirty = 0;
    hx_set_param(h, "song_s0", "2");
    HX_ASSERT(I->song.count == 1, "index 0 appends");
    I->state_dirty = 0;
    hx_set_param(h, "song_s5", "2");
    hx_set_param(h, "song_ins5", "0");
    hx_set_param(h, "song_mv0", "5");
    hx_set_param(h, "song_c5_0", "1");
    hx_set_param(h, "song_b5", "1");
    hx_set_param(h, "song_del5", "");
    HX_ASSERT(I->song.count == 1 && I->song.sec[0].scene == 2, "a hole changed the store");
    HX_ASSERT(!I->state_dirty, "a refused edit marked the state dirty");
    /* junk is refused too */
    hx_set_param(h, "song_s0x", "1");
    hx_set_param(h, "song_s0", "16");
    hx_set_param(h, "song_c0_8", "1");
    hx_set_param(h, "song_c0_1", "16");
    HX_ASSERT(I->song.sec[0].scene == 2 && I->song.sec[0].cell[1] == SONG_CELL_FOLLOW, "junk reached the store");
    hx_destroy(h);
    printf("PASS: holes refused\n");
    return 0;
}
