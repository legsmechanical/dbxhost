/* tests/test_pa_pool_640.c — the pool holds 640 lanes, a hidden clip's lanes
 * play, and a release still reaches an entry past the old 160. */
#include "s8_common.h"

int main(void) {
    hx_t *h = hx_create(NULL);
    seq8_instance_t *inst = (seq8_instance_t *)h->inst;
    HX_NO_LEAD(h);
    HX_ASSERT(PA_MAX_ENTRIES == 640, "the pool");
    s8_own_rows(h, SONG_MAX_SECTIONS);

    /* 8 targets on each of 8 tracks x 10 clips, past row 16 */
    char k[48], v[96];
    int n = 0;
    for (int t = 0; t < NUM_TRACKS; t++)
        for (int c = CLIP_HID0; c < CLIP_HID0 + 10; c++)
            for (int g = 0; g < 8; g++) {
                snprintf(k, sizeof k, "t%d_pa_set", t);
                snprintf(v, sizeof v, "%d %d:synth:p%d 0 5000", c, t, g);
                hx_set_param(h, k, v);
                n++;
            }
    HX_ASSERT(n == 640, "fixture");
    HX_ASSERT(!inst->pa_store_full, "640 lanes did not fit");
    { int used = 0; for (int i = 0; i < PA_MAX_ENTRIES; i++) used += inst->pa_entries[i].used;
      HX_ASSERT(used == 640, "not all stored"); }

    /* the 641st is refused and said */
    hx_set_param(h, "t1_pa_set", "30 1:synth:p0 0 5000");
    HX_ASSERT(inst->pa_store_full, "the 641st lane was not refused");

    /* a retire on the LAST entry sets its release, and the service takes it */
    { int last = PA_MAX_ENTRIES - 1;
      pa_entry_t *e = &inst->pa_entries[last];
      HX_ASSERT(e->used, "fixture: last entry in use");
      snprintf(k, sizeof k, "t%d_pa_clear_key", e->track);
      snprintf(v, sizeof v, "%d %s", e->clip, inst->pa_targets[e->target]);
      hx_set_param(h, k, v);
      HX_ASSERT(__atomic_load_n(&e->release, __ATOMIC_ACQUIRE) == 1, "fixture: release is due");
      hx_render(h, 2);
      HX_ASSERT(__atomic_load_n(&e->release, __ATOMIC_ACQUIRE) == 0, "the service did not reach the entry");
      HX_ASSERT(inst->pa_release_due == 0, "the flag stayed up"); }

    hx_destroy(h);
    printf("PASS: the 640-lane pool\n");
    return 0;
}
