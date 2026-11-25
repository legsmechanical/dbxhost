/* tests/test_long_region_split.c — splitting and copying long song regions.
 *
 * A song job that copies a region whose clip has grown past 256 steps, or
 * that has a lane past 512 points, asks the feeder to grow the destination
 * first and waits a block at a time; the SPI thread never allocates.
 *   - placing a clip into the middle of a grown region splits it: the right
 *     half's clip is grown and holds everything (a note at step 900 too)
 *   - the same with a 600-point lane: the right half's lane holds all of it
 *   - a Session clip with a 600-point lane placed into the song: the region's
 *     lane holds all of it
 *   - a split the song's memory cannot afford is refused whole, nothing changed
 *   - a range copy of a grown region gets a grown copy */
#include "harness.h"

static int lane_count(seq8_instance_t *inst, int t, int c) {
    for (int i = 0; i < PA_MAX_ENTRIES; i++) {
        const pa_entry_t *e = &inst->pa_entries[i];
        if (e->used && e->track == t && e->clip == c) return e->count;
    }
    return -1;
}
static void fill_lane(hx_t *h, int t, int c, int n) {
    char k[24], kv[64];
    snprintf(k, sizeof k, "t%d_pa_set", t);
    for (int i = 0; i < n; i++) {
        snprintf(kv, sizeof kv, "%d cc:9 %d 100", c, i * 6);
        hx_set_param(h, k, kv);
        if (i % 32 == 31) hx_render(h, 1);
    }
    hx_render(h, 2);
}
static const song_rg_t *rg_at(seq8_instance_t *inst, int t, uint32_t start) {
    for (int i = 0; i < inst->song.rg_n[t]; i++) if (inst->song.rg[t][i].start == start) return &inst->song.rg[t][i];
    return NULL;
}

int main(void) {
    /* ---- a grown region split by a placement ---- */
    {
        hx_t *h = hx_create(NULL);
        seq8_instance_t *inst = (seq8_instance_t *)h->inst;
        hid_row_ensure(inst, 0);
        clip_t *rc = &inst->tracks[2].clips[CLIP_HID0];
        HX_ASSERT(clip_grow(rc, 1024), "control: a grown region clip");
        hx_set_param(h, "t2_c17_length", "1024");
        hx_set_param(h, "t2_c17_step_40_toggle", "60 100");
        hx_set_param(h, "t2_c17_step_900_toggle", "61 100");
        inst->song.rg[2][0] = (song_rg_t){ .start = 0, .len = 1024, .row = 0, .loop = 0 };
        inst->song.rg_n[2] = 1;
        hx_set_param(h, "t2_c0_step_0_toggle", "62 100");
        hx_set_param(h, "song_put", "2 0 16 16 1");    /* splits at 16 and 32 */
        for (int i = 0; i < 20; i++) hx_render(h, 1);
        const song_rg_t *right = rg_at(inst, 2, 32);
        HX_ASSERT(inst->song.rg_n[2] == 3 && right && right->off == 32, "split in three: left, the clip, the right half");
        const clip_t *rcl = &inst->tracks[2].clips[CLIP_HID0 + right->row];
        HX_ASSERT(rcl->ext && rcl->cap == 1024 && rcl->steps[40] && rcl->steps[900] && rcl->step_notes[900][0] == 61,
                  "the right half's clip grew and holds everything, step 900 too");
        HX_ASSERT(!inst->song.job_err, "no error");
        hx_destroy(h);
    }

    /* ---- a region with a 600-point lane split ---- */
    {
        hx_t *h = hx_create(NULL);
        seq8_instance_t *inst = (seq8_instance_t *)h->inst;
        hid_row_ensure(inst, 0);
        hx_set_param(h, "t2_c17_length", "64");
        hx_set_param(h, "t2_c17_step_3_toggle", "60 100");
        fill_lane(h, 2, CLIP_HID0, 600);
        HX_ASSERT(lane_count(inst, 2, CLIP_HID0) == 600, "control: a 600-point lane");
        inst->song.rg[2][0] = (song_rg_t){ .start = 0, .len = 64, .row = 0, .loop = 0 };
        inst->song.rg_n[2] = 1;
        hx_set_param(h, "t2_c0_step_0_toggle", "62 100");
        hx_set_param(h, "song_put", "2 0 16 16 1");
        for (int i = 0; i < 20; i++) hx_render(h, 1);
        const song_rg_t *right = rg_at(inst, 2, 32);
        HX_ASSERT(right && lane_count(inst, 2, CLIP_HID0 + right->row) == 600, "the right half's lane holds all 600 points");
        HX_ASSERT(lane_count(inst, 2, CLIP_HID0) == 600, "...and the left half keeps its own");
        hx_destroy(h);
    }

    /* ---- a Session clip with a 600-point lane placed into the song ---- */
    {
        hx_t *h = hx_create(NULL);
        seq8_instance_t *inst = (seq8_instance_t *)h->inst;
        hx_set_param(h, "t3_c0_step_0_toggle", "60 100");
        fill_lane(h, 3, 0, 600);
        hx_set_param(h, "song_put", "3 0 0 16 1");
        for (int i = 0; i < 20; i++) hx_render(h, 1);
        HX_ASSERT(inst->song.rg_n[3] == 1, "placed");
        HX_ASSERT(lane_count(inst, 3, CLIP_HID0 + inst->song.rg[3][0].row) == 600, "the region's lane holds all 600 points");
        hx_destroy(h);
    }

    /* ---- a split the song cannot afford: refused whole ---- */
    {
        hx_t *h = hx_create(NULL);
        seq8_instance_t *inst = (seq8_instance_t *)h->inst;
        hid_row_ensure(inst, 0);
        clip_t *rc = &inst->tracks[2].clips[CLIP_HID0];
        HX_ASSERT(clip_grow(rc, 4096), "control: grown");
        hx_set_param(h, "t2_c17_length", "1024");
        hx_set_param(h, "t2_c17_step_40_toggle", "60 100");
        inst->song.rg[2][0] = (song_rg_t){ .start = 0, .len = 1024, .row = 0, .loop = 0 };
        inst->song.rg_n[2] = 1;
        hx_set_param(h, "t2_c0_step_0_toggle", "62 100");
        const size_t saved = g_cb_budget;
        g_cb_budget = __atomic_load_n(&g_cb_bytes, __ATOMIC_RELAXED) + 4096;
        hx_set_param(h, "song_put", "2 0 16 16 1");
        for (int i = 0; i < 10; i++) hx_render(h, 1);
        g_cb_budget = saved;
        HX_ASSERT(inst->song.rg_n[2] == 1 && inst->song.rg[2][0].len == 1024 && rc->steps[40] && inst->song.job_err,
                  "refused whole: the long region stays as it was, the song says why");
        hx_destroy(h);
    }

    /* ---- a range copy of a grown region gets a grown copy ---- */
    {
        hx_t *h = hx_create(NULL);
        seq8_instance_t *inst = (seq8_instance_t *)h->inst;
        hid_row_ensure(inst, 0);
        clip_t *rc = &inst->tracks[2].clips[CLIP_HID0];
        HX_ASSERT(clip_grow(rc, 1024), "control: grown");
        hx_set_param(h, "t2_c17_length", "512");
        hx_set_param(h, "t2_c17_step_500_toggle", "60 100");
        inst->song.rg[2][0] = (song_rg_t){ .start = 0, .len = 512, .row = 0, .loop = 0 };
        inst->song.rg_n[2] = 1;
        hx_set_param(h, "song_copy", "2 0 512 1024 0");
        for (int i = 0; i < 20; i++) hx_render(h, 1);
        const song_rg_t *cp = rg_at(inst, 2, 1024);
        HX_ASSERT(cp, "copied to step 1,024");
        const clip_t *ccl = &inst->tracks[2].clips[CLIP_HID0 + cp->row];
        HX_ASSERT(ccl->ext && ccl->steps[500], "the copy's clip grew and holds step 500");
        hx_destroy(h);
    }

    printf("PASS: long region split (a grown region split keeps step 900; a 600-point lane split whole; "
           "a long-lane Session clip placed whole; an unaffordable split refused; a range copy grown)\n");
    return 0;
}
