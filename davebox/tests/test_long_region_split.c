/* tests/test_long_region_split.c — splitting and copying long song regions.
 *
 * A song job that copies a region whose clip has grown past 256 steps, or
 * that has a lane past 512 points, asks the feeder to grow the destination
 * first and waits a block at a time; the SPI thread never allocates.
 *   - a grown unique region split: the right half's clip is grown and holds
 *     everything (a note at step 900 too)
 *   - the same with a 600-point lane: the right half's lane holds all of it
 *   - a Session clip with a 600-point lane made unique: the region's lane
 *     holds all of it
 *   - a split the song's memory cannot afford is refused whole, nothing changed
 *   - a paste of a grown region gets a grown copy */
#include "song_test_util.h"

static int lane_count(seq8_instance_t *inst, int t, int c) {
    for (int i = 0; i < PA_MAX_ENTRIES; i++) {
        const pa_entry_t *e = &inst->pa_entries[i];
        if (e->used && e->track == t && e->clip == c) return e->count;
    }
    return -1;
}
/* n automation points on track t's clip c, a point every 6 ticks from tick at */
static void fill_lane_at(hx_t *h, int t, int c, int n, int at) {
    char k[24], kv[64];
    snprintf(k, sizeof k, "t%d_pa_set", t);
    for (int i = 0; i < n; i++) {
        snprintf(kv, sizeof kv, "%d cc:9 %d 100", c, at + i * 6);
        hx_set_param(h, k, kv);
        if (i % 32 == 31) hx_render(h, 1);
    }
    hx_render(h, 2);
}
static void fill_lane(hx_t *h, int t, int c, int n) { fill_lane_at(h, t, c, n, 0); }
/* a grown Session clip on track 2 (clip 0), `len` steps long */
static clip_t *grown_clip(hx_t *h, uint32_t cap, int len) {
    seq8_instance_t *inst = (seq8_instance_t *)h->inst;
    clip_t *sc = &inst->tracks[2].clips[0];
    HX_ASSERT(clip_grow(sc, cap), "control: a grown Session clip");
    char v[16]; snprintf(v, sizeof v, "%d", len);
    hx_set_param(h, "t2_c0_length", v);
    return sc;
}
/* track t's entry at start, its row's clip (NULL: none, or a link) */
static const clip_t *entry_clip(hx_t *h, int t, uint32_t start, song_rb_entry_t *e) {
    seq8_instance_t *inst = (seq8_instance_t *)h->inst;
    if (song_entry_at(h, t, start, e) < 0 || e->slot >= 0) return NULL;
    return &inst->tracks[t].clips[CLIP_HID0 + e->row];
}

int main(void) {
    /* ---- a grown unique region split ---- */
    {
        hx_t *h = hx_create(NULL);
        grown_clip(h, 1024, 1024);
        hx_set_param(h, "t2_c0_step_40_toggle", "60 100");
        hx_set_param(h, "t2_c0_step_900_toggle", "61 100");
        HX_ASSERT(sv_link(h, 0, 2, 0) == 0 && sv_unique(h, 0) == 0, "setup: the long clip linked, made unique");
        HX_ASSERT(sv_split(h, 16) == 0 && sv_split(h, 32) == 0, "split at 16 and 32");
        song_rb_entry_t l[SONG_RB_MAX], right;
        const clip_t *rcl = entry_clip(h, 2, 32, &right);
        /* each half is written out from its own start: steps 40 and 900 land at 8 and 868 */
        HX_ASSERT(song_entries(h, 2, l) == 3 && rcl && right.off == 0 && right.len == 992, "split in three: the right half [32,1024)");
        HX_ASSERT(rcl->ext && rcl->cap >= 992 && rcl->length == 992 && rcl->steps[8] && rcl->steps[868]
                  && rcl->step_notes[868][0] == 61, "the right half's clip grew and holds everything, step 900 too");
        HX_ASSERT(!song_dg(h).err, "no error");
        hx_destroy(h);
    }

    /* ---- a region with a 600-point lane split ---- */
    {
        hx_t *h = hx_create(NULL);
        seq8_instance_t *inst = (seq8_instance_t *)h->inst;
        hx_set_param(h, "t2_c0_length", "256");
        hx_set_param(h, "t2_c0_step_3_toggle", "60 100");
        fill_lane_at(h, 2, 0, 600, 32 * TICKS_PER_STEP);   /* all 600 past step 32: in the right half */
        HX_ASSERT(lane_count(inst, 2, 0) == 601, "control: a 600-point lane (and the value at tick 0)");
        HX_ASSERT(sv_link(h, 0, 2, 0) == 0 && sv_unique(h, 0) == 0, "setup: linked, made unique");
        HX_ASSERT(sv_split(h, 16) == 0 && sv_split(h, 32) == 0, "split at 16 and 32");
        song_rb_entry_t left, right;
        HX_ASSERT(entry_clip(h, 2, 32, &right) && entry_clip(h, 2, 0, &left), "the halves");
        /* each half is written out from its own span: the points go with their
         * steps, each half's lane also holding the value at its edges */
        { char m[128]; snprintf(m, sizeof m, "the right half's lane holds all 600 points (%d; left %d)",
                                lane_count(inst, 2, CLIP_HID0 + right.row), lane_count(inst, 2, CLIP_HID0 + left.row));
          HX_ASSERT(lane_count(inst, 2, CLIP_HID0 + right.row) == 602, m);
          HX_ASSERT(lane_count(inst, 2, CLIP_HID0 + left.row) <= 2, m); }
        hx_destroy(h);
    }

    /* ---- a Session clip with a 600-point lane made unique ---- */
    {
        hx_t *h = hx_create(NULL);
        seq8_instance_t *inst = (seq8_instance_t *)h->inst;
        hx_set_param(h, "t3_c0_length", "256");          /* the points inside the clip: a copy is written out over its span */
        hx_set_param(h, "t3_c0_step_0_toggle", "60 100");
        fill_lane(h, 3, 0, 600);
        HX_ASSERT(sv_link(h, 0, 3, 0) == 0 && sv_unique(h, 0) == 0, "linked, made unique");
        song_rb_entry_t e;
        HX_ASSERT(entry_clip(h, 3, 0, &e), "a copy of its own");
        { char m[96]; snprintf(m, sizeof m, "the region's lane holds all 600 points (%d)", lane_count(inst, 3, CLIP_HID0 + e.row));
          HX_ASSERT(lane_count(inst, 3, CLIP_HID0 + e.row) == 601, m); }   /* (and the value at its end) */
        hx_destroy(h);
    }

    /* ---- a split the song cannot afford: refused whole ---- */
    {
        hx_t *h = hx_create(NULL);
        grown_clip(h, 4096, 1024);
        hx_set_param(h, "t2_c0_step_40_toggle", "60 100");
        HX_ASSERT(sv_link(h, 0, 2, 0) == 0 && sv_unique(h, 0) == 0, "setup: the long clip linked, made unique");
        song_rb_entry_t e, l[SONG_RB_MAX];
        const clip_t *rc = entry_clip(h, 2, 0, &e);
        HX_ASSERT(rc && rc->steps[40], "setup: a long copy");
        const size_t saved = g_cb_budget;
        g_cb_budget = __atomic_load_n(&g_cb_bytes, __ATOMIC_RELAXED) + 4096;
        const int err = sv_split(h, 16);
        g_cb_budget = saved;
        song_rb_entry_t after;
        HX_ASSERT(song_entries(h, 2, l) == 1 && entry_clip(h, 2, 0, &after) && after.len == 1024 && after.row == e.row
                  && rc->steps[40] && err, "refused whole: the long region stays as it was, the song says why");
        hx_destroy(h);
    }

    /* ---- a paste of a grown region gets a grown copy ---- */
    {
        hx_t *h = hx_create(NULL);
        grown_clip(h, 1024, 512);
        hx_set_param(h, "t2_c0_step_500_toggle", "60 100");
        HX_ASSERT(sv_link(h, 0, 2, 0) == 0 && sv_unique(h, 0) == 0, "setup: the long clip linked, made unique");
        HX_ASSERT(sv_paste(h, 0, 1024, 0, 0) == 0, "pasted at step 1,024");
        song_rb_entry_t e;
        const clip_t *ccl = entry_clip(h, 2, 1024, &e);
        HX_ASSERT(ccl, "copied to step 1,024");
        HX_ASSERT(ccl->ext && ccl->steps[500], "the copy's clip grew and holds step 500");
        hx_destroy(h);
    }

    printf("PASS: long region split (a grown region split keeps step 900; a 600-point lane split whole; "
           "a long-lane Session clip made unique whole; an unaffordable split refused; a pasted copy grown)\n");
    return 0;
}
