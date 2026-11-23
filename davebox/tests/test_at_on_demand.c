/* tests/test_at_on_demand.c — aftertouch storage exists only for a clip with
 * pressure. Every clip without any reads one shared read-only blank (a write
 * through it faults here), and live recording takes blocks the feeder already
 * made, so the audio path never allocates. */
#include "harness.h"

static void point(hx_t *h, seq8_track_t *tr, int t) {
    char k[32];
    tr->recording = 1;
    snprintf(k, sizeof k, "t%d_live_at", t);
    hx_set_param(h, k, "60 100 1");
}

int main(void) {
    hx_t *h = hx_create(NULL);
    HX_ASSERT(h, "create failed");
    seq8_instance_t *I = (seq8_instance_t *)h->inst;
    HX_NO_LEAD(h);
    seq8_track_t *m = &I->tracks[1];

    HX_ASSERT(I->at_owned == 0, "a new project holds no aftertouch blocks");
    for (int t = 0; t < NUM_TRACKS; t++)
        for (int c = 0; c < CLIP_SLOTS; c++)
            HX_ASSERT(at_r(&I->tracks[t], c)->pitch[0] == AT_LANE_FREE
                      && !at_auto_has_data(at_r(&I->tracks[t], c)), "an empty clip reads as free lanes");

    /* An empty clip copied takes nothing. */
    at_put(I, m, 5, at_r(m, 4));
    HX_ASSERT(I->at_owned == 0, "copying an empty clip made a block");
    at_clear(m, 5);
    HX_ASSERT(I->at_owned == 0, "clearing an empty clip made a block");

    /* Live pressure comes from the ring, without an inline allocation. */
    hx_set_param(h, "transport", "play");
    hx_render(h, 20);
    point(h, m, 1);
    HX_ASSERT(I->at_owned == 1, "the first live point did not take a block");
    HX_ASSERT(I->at_rt_allocs == 0, "the first live point allocated inline");
    HX_ASSERT(at_auto_has_data(at_r(m, m->active_clip)), "the point was not stored");

    /* With the ring dry the point is skipped; it never allocates. */
    {
        const uint32_t t0 = I->at_ring_tail;
        I->at_ring_tail = I->at_ring_head;
        seq8_track_t *o = &I->tracks[2];
        point(h, o, 2);
        HX_ASSERT(o->clip_at_auto[o->active_clip] == NULL, "a dry ring still gave a block");
        HX_ASSERT(I->at_rt_allocs == 0, "live pressure allocated on the audio path");
        I->at_ring_tail = t0;
    }

    /* A copy is its own data. */
    {
        at_auto_t *src = at_w(I, m, 6);
        src->pitch[0] = 64; src->count[0] = 1; src->ticks[0][0] = 12; src->vals[0][0] = 77;
        at_put(I, m, 7, src);
        HX_ASSERT(m->clip_at_auto[7] && m->clip_at_auto[7] != src, "the copy shares its source's block");
        src->vals[0][0] = 5;
        HX_ASSERT(at_r(m, 7)->vals[0][0] == 77, "editing the source changed the copy");
        /* Copying an empty clip over one with pressure clears it. */
        at_put(I, m, 7, at_r(m, 8));
        HX_ASSERT(!at_auto_has_data(at_r(m, 7)), "an empty copy left the old pressure");
    }

    hx_destroy(h);
    printf("PASS: aftertouch storage is on demand\n");
    return 0;
}
