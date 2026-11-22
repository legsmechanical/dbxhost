/* tests/test_lazy_lanes_pool.c — the lazy drum lane pool.
 *
 * Lanes come from a per-instance pool, pre-faulted off the realtime thread:
 * a ring filled by a feeder thread (cloned from the sample loader), topped up
 * inline before each block where there is no feeder (offline instances and
 * this harness). A writer that finds no spare callocs inline and counts it in
 * lane_rt_allocs; the audio thread and live input never calloc (dl_w_pool).
 *
 *   A. create pre-fills LANE_SPARE_TARGET spares; that many single-lane edits
 *      cost no inline allocation and drain the ring; one block refills it;
 *      live record (drum_record_note_on) on 32 fresh lanes: still 0;
 *   B. POSITIVE CONTROL: with the ring drained by hand, a lane edit falls back
 *      — lane_rt_allocs counts 1 — while live record, which may not calloc,
 *      skips the hit instead and allocates nothing;
 *   C. the REAL feeder thread: drained by hand, it refills the ring by itself;
 *      destroy joins it.
 */
#include "harness.h"
#include <unistd.h>

static uint32_t ring_n(const seq8_instance_t *inst) {
    return __atomic_load_n(&inst->lane_ring_head, __ATOMIC_ACQUIRE) - inst->lane_ring_tail;
}

static unsigned rt_allocs(hx_t *h) {
    char b[32];
    hx_get_param(h, "lane_rt_allocs", b, sizeof b);
    return (unsigned)atoi(b);
}

/* take every spare out of the ring (they stay the instance's, freed at destroy) */
static void drain(seq8_instance_t *inst) {
    while (ring_n(inst)) (void)lane_take(inst);
    HX_ASSERT(inst->lane_free == NULL, "no free-stack spares either");
}

int main(void) {
    char k[64];
    int c, l;

    /* ---- A ---- */
    hx_t *h = hx_create(NULL);
    HX_ASSERT(h, "create failed");
    seq8_instance_t *inst = (seq8_instance_t *)h->inst;
    HX_ASSERT(inst->lane_pump_inline == 1 && !inst->lane_feeder_started, "harness: no feeder, inline pump");
    HX_ASSERT(ring_n(inst) == LANE_SPARE_TARGET, "create pre-fills the ring");

    for (c = 0; c < 3; c++) {                           /* 3 clips x 32 lanes = 96 edits, no render */
        snprintf(k, sizeof k, "%d", c);
        hx_set_param(h, "t0_launch_clip", k);
        for (l = 0; l < DRUM_LANES; l++) {
            snprintf(k, sizeof k, "t0_l%d_note_add", l);
            hx_set_param(h, k, "0 100 12");
        }
    }
    HX_ASSERT(LANE_SPARE_TARGET == 96, "the test sizes its burst to the target");
    HX_ASSERT(inst->lane_owned == 96, "96 lanes owned");
    HX_ASSERT(rt_allocs(h) == 0, "96 single-lane edits: no inline allocation");
    HX_ASSERT(ring_n(inst) == 0, "...and the ring is spent");
    hx_render(h, 1);
    HX_ASSERT(ring_n(inst) == LANE_SPARE_TARGET, "one block tops the ring up again");

    {   /* live record onto a fresh clip: every lane from the pool */
        seq8_track_t *tr = &inst->tracks[0];
        hx_set_param(h, "t0_launch_clip", "5");
        tr->recording = 1;
        size_t kk = 0; static char hits[512];
        for (l = 0; l < DRUM_LANES; l++)
            kk += (size_t)snprintf(hits + kk, sizeof hits - kk, "%s%d 100", l ? " " : "", DRUM_BASE_NOTE + l);
        hx_set_param(h, "t0_drum_record_note_on", hits);
        tr->recording = 0;
        HX_ASSERT(tr->drum_clips[5]->real_mask == 0xFFFFFFFFu, "live record gave all 32 lanes memory");
        HX_ASSERT(dl_r(tr->drum_clips[5], 17)->clip.note_count == 1, "and recorded the hit");
        HX_ASSERT(rt_allocs(h) == 0, "live record: no inline allocation");
    }

    /* ---- B: the fallback, counted ---- */
    drain(inst);
    hx_set_param(h, "t0_launch_clip", "7");
    hx_set_param(h, "t0_l9_note_add", "0 100 12");
    HX_ASSERT(dl_owned(inst->tracks[0].drum_clips[7], 9), "the edit still landed");
    HX_ASSERT(rt_allocs(h) == 1, "POSITIVE CONTROL: a drained pool falls back, and it is counted");
    {
        seq8_track_t *tr = &inst->tracks[0];
        tr->recording = 1;
        snprintf(k, sizeof k, "%d 100", DRUM_BASE_NOTE + 4);
        hx_set_param(h, "t0_drum_record_note_on", k);
        tr->recording = 0;
        HX_ASSERT(!dl_owned(tr->drum_clips[7], 4), "live record with no spare skips the hit");
        HX_ASSERT(rt_allocs(h) == 1, "...and never callocs");
    }
    hx_destroy(h);

    /* ---- C: the real feeder thread ---- */
    g_lane_test_feeder = 1;
    h = hx_create(NULL);
    HX_ASSERT(h, "create (feeder) failed");
    inst = (seq8_instance_t *)h->inst;
    HX_ASSERT(inst->lane_feeder_started && !inst->lane_pump_inline, "the feeder thread runs");
    drain(inst);
    {
        int waited = 0;
        while (ring_n(inst) < LANE_SPARE_TARGET && waited < 3000) { usleep(1000); waited++; }
        HX_ASSERT(ring_n(inst) == LANE_SPARE_TARGET, "the feeder refilled the drained ring by itself");
        printf("  feeder refilled %d spares in ~%d ms\n", LANE_SPARE_TARGET, waited);
    }
    /* Move locks all its memory, so a default 8 MB thread stack is 8 MB of RAM */
    HX_ASSERT(g_lane_feeder_stack_seen > 0 && g_lane_feeder_stack_seen <= 512u * 1024u,
              "the feeder thread runs on a small stack");
    hx_render(h, 1);                                     /* no inline pump with a feeder */
    HX_ASSERT(rt_allocs(h) == 0, "no inline allocation");
    hx_destroy(h);                                       /* joins the feeder, frees every lane */
    g_lane_test_feeder = 0;

    printf("PASS: lazy lane pool — pre-filled, refilled, fallback counted, feeder thread\n");
    return 0;
}
