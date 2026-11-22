/* tests/test_song_edits_mark_dirty.c — every song edit schedules a save, and the
 * selection (runtime, not saved) does not. */
#include "song_test_util.h"
static seq8_instance_t *I;
static void expect(hx_t *h, const char *k, const char *v, int dirty) {
    uint32_t rev = I->song.rev;
    I->state_dirty = 0;
    hx_set_param(h, k, v);
    if (I->state_dirty != dirty) { fprintf(stderr, "FAIL: %s=%s dirty=%d, want %d\n", k, v, I->state_dirty, dirty); exit(1); }
    if (I->song.rev == rev) { fprintf(stderr, "FAIL: %s=%s did not bump the mirror's rev\n", k, v); exit(1); }
}
int main(void) {
    hx_t *h = hx_create(NULL);
    HX_ASSERT(h, "create failed");
    I = (seq8_instance_t *)h->inst;
    expect(h, "song_s0", "1", 1);          /* append */
    expect(h, "song_s1", "2", 1);
    expect(h, "song_s0", "3", 1);          /* reassign */
    expect(h, "song_c0_2", "5", 1);
    expect(h, "song_c0_2", "x", 1);
    expect(h, "song_b0", "4", 1);
    expect(h, "scene_bars_3", "8", 1);
    expect(h, "song_ins1", "0", 1);
    expect(h, "song_mv0", "3", 1);
    expect(h, "song_del2", "", 1);
    expect(h, "song_sel", I->song.sel == 0 ? "1" : "0", 0);
    expect(h, "song_clear", "", 1);
    hx_destroy(h);
    printf("PASS: song edits mark the state dirty; the selection does not\n");
    return 0;
}
