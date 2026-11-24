/* tests/test_song_lanes.c — song lanes: automation of a target no track owns,
 * played on the song's timeline, back to rest when the song stops, moving with
 * their sections, refused for a target a track owns, saved and loaded. */
#include "harness.h"

static uint16_t last_val = 0xFFFF;
static int pushes(seq8_instance_t *I, int target) {
    int n = 0;
    for (uint32_t k = I->pa_ring_tail; k != I->pa_ring_head; k++) {
        const pa_change_t *x = &I->pa_ring[k % PA_RING_SLOTS];
        if (x->target == target) { n++; last_val = x->val; }
    }
    I->pa_ring_tail = I->pa_ring_head;
    return n;
}

int main(void) {
    hx_t *h = hx_create(NULL);
    HX_ASSERT(h, "create failed");
    seq8_instance_t *I = (seq8_instance_t *)h->inst;
    HX_NO_LEAD(h);
    song_t *s = &I->song;
    const char *TG = "0:master_fx:fx1:cutoff";

    hx_set_param(h, "song_s0", "0");
    hx_set_param(h, "song_s1", "1");
    hx_render(h, 4);
    char v[96];
    snprintf(v, sizeof v, "%s 1 0 1000", TG);  hx_set_param(h, "song_pa_set", v);
    snprintf(v, sizeof v, "%s 1 16 3000", TG); hx_set_param(h, "song_pa_set", v);
    const int id = pa_target_lookup(I, TG);
    HX_ASSERT(id >= 0 && song_pa_holds(I, id), "the lane was not made");
    pa_targets_gc(I);       /* a clean-up of unused names must keep the song lane's */
    HX_ASSERT(pa_target_lookup(I, TG) == id, "the song lane's parameter name was freed");

    /* a track cannot take it, and the song cannot take a track's */
    hx_set_param(h, "t1_pa_set", "0 0:master_fx:fx1:cutoff 0 5000");
    HX_ASSERT(pa_owner_of(I, id) < 0 && I->pa_owner_conflict == NUM_TRACKS + 1, "a track took a song lane's target");
    hx_set_param(h, "t1_pa_set", "0 1:synth:p0 0 5000");
    hx_set_param(h, "song_pa_set", "1:synth:p0 0 0 100");
    HX_ASSERT(!song_pa_holds(I, pa_target_lookup(I, "1:synth:p0")), "the song took a track's target");

    /* plays in section 2 only, interpolated, and rests when the song stops */
    I->pa_knob[id] = 7777; I->pa_knob_valid |= 1ull << id;
    pushes(I, id);
    hx_set_param(h, "song_play", "0");
    hx_render(h, 40);
    HX_ASSERT(s->cur == 0 && pushes(I, id) == 0, "a lane played before its first point");
    while (s->cur == 0) hx_render(h, 1);
    hx_render(h, 2);
    HX_ASSERT(pushes(I, id) > 0 && last_val >= 1000 && last_val < 2000, "the lane did not start in section 2");
    /* halfway between the two points: halfway between their values */
    while (I->global_tick - s->sec_start < 5) hx_render(h, 1);
    pushes(I, id);
    HX_ASSERT(last_val == 2000, "the lane did not move smoothly between its points");
    /* song_tick plays a step before the master clock counts it */
    while (I->global_tick - s->sec_start < 9) hx_render(h, 1);
    pushes(I, id);
    HX_ASSERT(last_val == 3000, "the lane did not interpolate to the next point");
    hx_set_param(h, "transport", "stop");
    hx_render(h, 2);
    HX_ASSERT(pushes(I, id) >= 1 && last_val == 7777, "the target did not go back to rest");

    /* moving the section moves the lane */
    hx_set_param(h, "song_mv1", "0");
    HX_ASSERT(s->pa[0].count == 2 && s->pa[0].pts[0].sec == 0, "the lane did not move with its section");

    /* saved and loaded */
    {
        static char buf[1 << 16];
        FILE *fp = fmemopen(buf, sizeof buf, "w");
        song_serialize(I, fp); fclose(fp);
        HX_ASSERT(strstr(buf, "\"sgp\":\"0:master_fx:fx1:cutoff|0:0:1000;0:16:3000;\""), "the lane was not saved");
        static char doc[1 << 16];
        snprintf(doc, sizeof doc, "{%s}", buf + 1);
        song_pa_parse(I, doc);
        HX_ASSERT(s->pa[0].used && s->pa[0].count == 2 && s->pa[0].pts[1].val == 3000, "the lane did not load");
    }

    /* deleting its section deletes the lane */
    hx_set_param(h, "song_del0", "");
    HX_ASSERT(!song_pa_holds(I, id), "a lane outlived its section");
    hx_destroy(h);
    printf("PASS: song lanes\n");
    return 0;
}
