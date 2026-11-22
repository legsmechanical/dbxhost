/* tests/test_lazy_lanes_alloc.c — a drum lane is given memory on its first
 * WRITE, and only then.
 *
 *   1. a track made a drum track by a lane key that only reads (tN_lL_mute)
 *      has all 16 drum clips, and owns NO lane: every lane is the shared
 *      empty lane for its index, and reads as that lane's defaults;
 *   2. one t0_l3_note_add owns exactly lane 3 of the active clip — no other
 *      lane, no other clip — and the note is there;
 *   3. a second write to the same lane allocates nothing more;
 *   4. the per-clip memory, before and after, printed for the record (the
 *      old container embedded all 32 lanes).
 */
#include "harness.h"

static int owned_lanes(const seq8_track_t *tr) {
    int c, n = 0;
    for (c = 0; c < NUM_CLIPS; c++)
        if (tr->drum_clips[c]) n += __builtin_popcount(tr->drum_clips[c]->real_mask);
    return n;
}

int main(void) {
    hx_t *h = hx_create(NULL);
    HX_ASSERT(h, "create failed");
    seq8_instance_t *inst = (seq8_instance_t *)h->inst;
    seq8_track_t *tr = &inst->tracks[0];
    int c, l;

    /* ---- 1. drum track, nothing written ---- */
    hx_set_param(h, "t0_l0_mute", "0");          /* lane key: makes the track drum, writes no lane */
    HX_ASSERT(tr->pad_mode == PAD_MODE_DRUM, "a lane key makes the track drum");
    for (c = 0; c < NUM_CLIPS; c++) {
        HX_ASSERT(tr->drum_clips[c] != NULL, "every drum clip container exists");
        HX_ASSERT(tr->drum_clips[c]->real_mask == 0, "a fresh drum clip owns no lane");
        for (l = 0; l < DRUM_LANES; l++)
            HX_ASSERT(dl_r(tr->drum_clips[c], l) == &g_drum_empty[l],
                      "an unowned lane is the shared empty lane for its index");
    }
    HX_ASSERT(owned_lanes(tr) == 0, "a fresh drum track owns 0 lanes");
    HX_ASSERT(inst->lane_owned == 0, "the instance has handed out no lane");
    HX_ASSERT(dl_r(tr->drum_clips[0], 7)->midi_note == DRUM_BASE_NOTE + 7, "lane 7 reads its own pitch");
    HX_ASSERT(dl_r(tr->drum_clips[0], 7)->clip.length == SEQ_STEPS_DEFAULT, "and the default length");

    /* ---- 2. one note on lane 3 ---- */
    hx_set_param(h, "t0_l3_note_add", "0 100 24");
    drum_clip_t *dc = tr->drum_clips[tr->active_clip];
    HX_ASSERT(dc->real_mask == (1u << 3), "exactly lane 3 is owned");
    HX_ASSERT(owned_lanes(tr) == 1, "no other clip owns a lane");
    HX_ASSERT(dl_r(dc, 3) != &g_drum_empty[3], "lane 3 has its own memory");
    HX_ASSERT(dl_r(dc, 3)->clip.note_count == 1 && dl_r(dc, 3)->clip.notes[0].active,
              "lane 3 holds the note");
    HX_ASSERT(dl_r(dc, 3)->clip.notes[0].pitch == DRUM_BASE_NOTE + 3, "at lane 3's pitch");
    HX_ASSERT(inst->lane_owned == 1, "one lane handed out");
    HX_ASSERT(g_drum_empty[3].clip.note_count == 0, "the shared empty lane is untouched");

    /* ---- 3. a second write to the same lane ---- */
    hx_set_param(h, "t0_l3_note_add", "48 90 12");
    HX_ASSERT(dc->real_mask == (1u << 3) && inst->lane_owned == 1, "a second write allocates nothing");
    HX_ASSERT(dl_r(dc, 3)->clip.note_count == 2, "and lands in the same lane");
    {
        char buf[32];
        hx_get_param(h, "lane_rt_allocs", buf, sizeof buf);
        HX_ASSERT(!strcmp(buf, "0"), "lane_rt_allocs reads 0: the pool served both");
    }

    /* ---- 4. the memory, for the record ---- */
    printf("  sizeof(drum_lane_t)  = %zu B\n", sizeof(drum_lane_t));
    printf("  sizeof(lane_blk_t)   = %zu B (one owned lane, links included)\n", sizeof(lane_blk_t));
    printf("  sizeof(drum_clip_t)  = %zu B (was %zu B with 32 embedded lanes)\n",
           sizeof(drum_clip_t), sizeof(drum_lane_t) * DRUM_LANES);
    printf("  pool spares          = %d lanes = %zu B per instance\n",
           LANE_SPARE_TARGET, (size_t)LANE_SPARE_TARGET * sizeof(lane_blk_t));

    hx_destroy(h);
    printf("PASS: a drum lane is allocated on its first write, and only that lane\n");
    return 0;
}
