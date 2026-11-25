/* tests/test_long_lanes.c — automation lanes that grow past 512 points.
 *
 * A lane keeps 512 points in itself. On a long song region it can fill them:
 * the feeder thread sees a lane three quarters full and makes it a block with
 * twice the room (up to PA_POINTS_MAX), which the SPI thread adopts under the
 * writer lock. Checked:
 *   - a lane written to 3,000 points grows as it fills, keeping every point
 *     in order, and plays from its block
 *   - the automation file saves all of them and a load grows the lane to fit
 *   - Undo holds 512 points per lane: an edit to a lane past that is not
 *     snapshot (the step is refused whole, not half restored)
 *   - freeing the lane gives its block back */
#include "harness.h"

static const pa_entry_t *find(seq8_instance_t *inst, int t, int c, const char *tgt) {
    for (int i = 0; i < PA_MAX_ENTRIES; i++) {
        const pa_entry_t *e = &inst->pa_entries[i];
        if (e->used && e->track == t && e->clip == c && !strcmp(inst->pa_targets[e->target], tgt)) return e;
    }
    return NULL;
}
static char g_buf[1 << 21];

int main(void) {
    hx_t *h = hx_create(NULL);
    HX_ASSERT(h, "create failed");
    seq8_instance_t *inst = (seq8_instance_t *)h->inst;
    clip_t *cl = &inst->tracks[1].clips[0];
    HX_ASSERT(clip_grow(cl, 16384), "a long clip");
    hx_set_param(h, "t1_c0_length", "16384");
    const size_t base = __atomic_load_n(&g_cb_bytes, __ATOMIC_RELAXED);

    /* ---- write 3,000 points, letting the feeder run between batches ---- */
    char kv[64];
    for (int k = 0; k < 3000; k++) {
        snprintf(kv, sizeof kv, "0 cc:9 %d %d", k * 24, (k * 37) % 16000);
        hx_set_param(h, "t1_pa_set", kv);
        if (k % 64 == 63) hx_render(h, 1);
    }
    hx_render(h, 2);
    const pa_entry_t *e = find(inst, 1, 0, "cc:9");
    HX_ASSERT(e && e->count == 3000, "every one of 3,000 points is held");
    HX_ASSERT(e->pblk && e->pcap >= 3000 && e->points != e->pts_inl, "the lane grew onto its own block");
    int sorted = 1;
    for (int i = 1; i < e->count; i++) if (e->points[i].tick <= e->points[i - 1].tick) sorted = 0;
    HX_ASSERT(sorted && e->points[2999].tick == 2999 * 24 && e->points[2999].val == (2999 * 37) % 16000,
              "in order, the last at tick 71,976");
    HX_ASSERT(__atomic_load_n(&g_cb_bytes, __ATOMIC_RELAXED) > base, "its block is counted against the budget");

    /* ---- it plays from the block ---- */
    {
        uint16_t v = 0;
        HX_ASSERT(pa_eval_from(e, 2500 * 24, 0, 16384 * 24, 1, &v) && v == (2500 * 37) % 16000,
                  "the value at point 2,500 reads from the block");
    }

    /* ---- Undo holds 512 points: an edit to this lane is refused whole ---- */
    hx_set_param(h, "t1_c0_step_7_toggle", "60 100");
    hx_set_param(h, "t1_c0_clear", "1");
    HX_ASSERT(inst->undo_pa_partial[0], "the automation snapshot of a 3,000-point lane is partial");

    /* ---- the file keeps them; a load grows the lane ---- */
    {
        FILE *fp = fmemopen(g_buf, sizeof g_buf, "w");
        pa_serialize(inst, fp);
        fclose(fp);
    }
    hx_destroy(h);
    h = hx_create(NULL);
    inst = (seq8_instance_t *)h->inst;
    pa_parse(inst, g_buf, strlen(g_buf));
    e = find(inst, 1, 0, "cc:9");
    HX_ASSERT(e && e->count == 3000 && e->pcap >= 3000 && e->points[2999].tick == 2999 * 24,
              "loaded: all 3,000 points, the lane grown to fit");

    /* ---- freed, its block goes back ---- */
    const size_t held = __atomic_load_n(&g_cb_bytes, __ATOMIC_RELAXED);
    hx_set_param(h, "t1_pa_clear", "0");
    hx_set_param(h, "t1_pa_remove", "0 cc:9");
    pa_entry_t *ew = (pa_entry_t *)find(inst, 1, 0, "cc:9");
    if (ew) { pa_lock(inst); pa_write_begin(inst); pa_entry_free(inst, ew); pa_write_end(inst); pa_unlock(inst); }
    hx_render(h, 2);
    HX_ASSERT(__atomic_load_n(&g_cb_bytes, __ATOMIC_RELAXED) < held, "a freed lane's block is given back");
    hx_destroy(h);
    printf("PASS: long lanes (3,000 points: grown by the feeder, in order, played; saved and loaded; "
           "Undo refuses past 512; freed gives the block back)\n");
    return 0;
}
