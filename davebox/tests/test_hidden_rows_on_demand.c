/* tests/test_hidden_rows_on_demand.c — a hidden row takes no memory until a
 * song needs it. The feeder keeps two free rows locked for a claim, and a row
 * first used holds an empty clip's defaults. */
#include "harness.h"

static int popc(uint64_t v) { int n = 0; for (; v; v &= v - 1) n++; return n; }

int main(void) {
    hx_t *h = hx_create(NULL);
    HX_ASSERT(h, "create failed");
    seq8_instance_t *I = (seq8_instance_t *)h->inst;
    HX_NO_LEAD(h);

    hx_render(h, 4);
    HX_ASSERT(I->hid_locked == 0 && I->hid_inited == 0, "a project with no song prepared hidden rows");

    hx_set_param(h, "t1_c3_step_0_toggle", "60 100");
    hx_set_param(h, "transport", "stop");
    HX_ASSERT(I->hid_inited == 0, "a Session edit touched a hidden row");

    /* a region placed: a row is readied, claimed, and two spares kept behind it */
    hx_set_param(h, "song_put", "1 3 0 0 1");
    hx_render(h, 8);
    HX_ASSERT(I->song.rg_n[1] == 1, "the region was not placed");
    HX_ASSERT(popc(I->hid_locked & ~song_hid_mask(&I->song)) == HID_SPARE_ROWS, "a song keeps two rows ready");
    HX_ASSERT(popc(I->hid_inited) == 1, "getting a row ready must not write to it");

    hid_row_ensure(I, 5);
    HX_ASSERT((I->hid_inited >> 5) & 1, "the row is not marked used");
    HX_ASSERT((I->hid_locked >> 5) & 1, "a used row must be locked");
    for (int t = 0; t < NUM_TRACKS; t++) {
        const clip_t *c = &I->tracks[t].clips[CLIP_HID0 + 5];
        HX_ASSERT(c->ticks_per_step == TICKS_PER_STEP && c->length == I->tracks[t].clips[0].length,
                  "a first-used row does not hold an empty clip's defaults");
    }
    I->tracks[2].clips[CLIP_HID0 + 5].length = 7;
    hid_row_ensure(I, 5);
    HX_ASSERT(I->tracks[2].clips[CLIP_HID0 + 5].length == 7, "ensuring a used row reset it");

    hx_destroy(h);
    printf("PASS: hidden rows are on demand\n");
    return 0;
}
