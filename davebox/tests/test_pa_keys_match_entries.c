/* tests/test_pa_keys_match_entries.c — the scan's packed copy of each entry
 * stays true through a fuzz of every store operation. */
#include "s8_common.h"

static void check(const seq8_instance_t *in, int step) {
    for (int i = 0; i < PA_MAX_ENTRIES; i++) {
        const pa_entry_t *e = &in->pa_entries[i];
        const pa_key_t *k = &in->pa_keys[i];
        if (k->used != e->used || (e->used && (k->track != e->track || k->clip != e->clip))) {
            printf("entry %d differs at op %d: key %d/%d/%d entry %d/%d/%d\n", i, step,
                   k->used, k->track, k->clip, e->used, e->track, e->clip);
            HX_ASSERT(0, "pa_keys drifted from pa_entries");
        }
    }
}

int main(void) {
    hx_t *h = hx_create(NULL);
    seq8_instance_t *inst = (seq8_instance_t *)h->inst;
    HX_NO_LEAD(h);
    s8_own_rows(h, 8);
    uint32_t r = 12345;
    char k[64], v[96];
    #define RND(n) ((r = r * 1664525u + 1013904223u), (int)((r >> 8) % (uint32_t)(n)))
    int writes = 0;
    for (int op = 0; op < 6000; op++) {
        const int t = RND(NUM_TRACKS), g = RND(5);
        int c = RND(24); if (c == NUM_CLIPS) c = 3;
        switch (RND(7)) {
        case 0: case 1: case 2:
            snprintf(k, sizeof k, "t%d_pa_set", t);
            snprintf(v, sizeof v, "%d %d:synth:p%d %d 5000", c, t, g, RND(96));
            hx_set_param(h, k, v); writes++;
            break;
        case 3:
            snprintf(k, sizeof k, "t%d_pa_clear_key", t);
            snprintf(v, sizeof v, "%d %d:synth:p%d", c, t, g);
            hx_set_param(h, k, v);
            hx_render(h, 1);
            break;
        case 4:
            snprintf(k, sizeof k, "t%d_pa_clear", t);
            snprintf(v, sizeof v, "%d", c);
            hx_set_param(h, k, v);
            break;
        case 5:
            snprintf(k, sizeof k, "t%d_pa_clear_points", t);
            snprintf(v, sizeof v, "%d %d:synth:p%d", c, t, g);
            hx_set_param(h, k, v);
            break;
        default:
            if (op % 500 == 0) pa_reset_all(inst);
            hx_render(h, 1);
            break;
        }
        check(inst, op);
    }
    HX_ASSERT(writes > 1000, "the fuzz did little");
    { int used = 0; for (int i = 0; i < PA_MAX_ENTRIES; i++) used += inst->pa_keys[i].used;
      printf("  %d entries in use at the end\n", used); }

    /* a reset empties the index with the store */
    song_save_blob(inst, song_blob);
    pa_reset_all(inst);
    check(inst, -2);
    for (int i = 0; i < PA_MAX_ENTRIES; i++) HX_ASSERT(!inst->pa_keys[i].used, "a reset left a key");
    song_load_blob(inst, song_blob);
    check(inst, -3);

    /* through a save and load */
    song_save_blob(inst, song_blob);
    { int a = 0, b = 0;
      for (int i = 0; i < PA_MAX_ENTRIES; i++) a += pa_entry_live(&inst->pa_entries[i]) ? 1 : 0;
      hx_destroy(h);
      hx_t *g = hx_create(NULL);
      seq8_instance_t *in2 = (seq8_instance_t *)g->inst;
      song_load_blob(in2, song_blob);
      check(in2, -1);
      for (int i = 0; i < PA_MAX_ENTRIES; i++) b += in2->pa_keys[i].used;
      printf("  %d saved, %d loaded\n", a, b);
      HX_ASSERT(a > 0 && b == a, "the load lost entries from the index");
      hx_destroy(g); }
    printf("PASS: pa_keys match pa_entries\n");
    return 0;
}
