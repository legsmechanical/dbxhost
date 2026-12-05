/* tests/test_song_lanes.c — song lanes: automation of a target no track owns,
 * played on the song's timeline, back to rest when the song stops, moving with
 * their sections, refused for a target a track owns, saved and loaded. */
#include "song_test_util.h"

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
/* song_pa ("n|target,count;…", the song lanes the UI lists): the lanes, and
 * target's point count (-1: not listed) */
static int lane_points(hx_t *h, const char *target, int *lanes) {
    char b[1024];
    b[0] = 0;
    hx_get_param(h, "song_pa", b, sizeof b);
    *lanes = atoi(b);
    const size_t n = strlen(target);
    for (const char *p = strchr(b, '|'); p && p[1]; p = strchr(p, ';')) {
        p++;
        if (!strncmp(p, target, n) && p[n] == ',') return atoi(p + n + 1);
    }
    return -1;
}

int main(void) {
    hx_t *h = hx_create(NULL);
    HX_ASSERT(h, "create failed");
    seq8_instance_t *I = (seq8_instance_t *)h->inst;
    HX_NO_LEAD(h);
    const char *TG = "0:master_fx:fx1:cutoff";

    /* a region keeps the song running; points at steps 16 and 24 (lane units
     * are half steps: ticks 32 and 48) */
    song_note(h, 1, 0, 0, 60);                 /* an empty clip places nothing */
    HX_ASSERT(sv_link_len(h, 0, 1, 0, 48) == 0, "setup: the clip linked");
    char v[96];
    snprintf(v, sizeof v, "%s 32 1000", TG); hx_set_param(h, "song_pa_set", v);
    snprintf(v, sizeof v, "%s 48 3000", TG); hx_set_param(h, "song_pa_set", v);
    const int id = pa_target_lookup(I, TG);
    HX_ASSERT(id >= 0 && song_pa_holds(I, id), "the lane was not made");
    pa_targets_gc(I);       /* a clean-up of unused names must keep the song lane's */
    HX_ASSERT(pa_target_lookup(I, TG) == id, "the song lane's parameter name was freed");

    /* a track cannot take it, and the song cannot take a track's */
    hx_set_param(h, "t1_pa_set", "0 0:master_fx:fx1:cutoff 0 5000");
    HX_ASSERT(pa_owner_of(I, id) < 0 && I->pa_owner_conflict == NUM_TRACKS + 1, "a track took a song lane's target");
    hx_set_param(h, "t1_pa_set", "0 1:synth:p0 0 5000");
    hx_set_param(h, "song_pa_set", "1:synth:p0 0 100");
    HX_ASSERT(!song_pa_holds(I, pa_target_lookup(I, "1:synth:p0")), "the song took a track's target");

    /* plays from its first point, interpolated, and rests when the song stops */
    I->pa_knob[id] = 7777; I->pa_knob_valid |= 1ull << id;
    pushes(I, id);
    hx_set_param(h, "song_play", "0");
    hx_render(h, 40);
    HX_ASSERT(song_pos(I) < 16 && pushes(I, id) == 0, "a lane played before its first point");
    while (song_pos(I) < 16) hx_render(h, 1);
    hx_render(h, 2);
    HX_ASSERT(pushes(I, id) > 0 && last_val >= 1000 && last_val < 2000, "the lane did not start at its point");
    /* halfway between the two points: halfway between their values */
    while (song_pos(I) < 21) hx_render(h, 1);
    pushes(I, id);
    HX_ASSERT(last_val == 2000, "the lane did not move smoothly between its points");
    /* song_tick plays a step before the master clock counts it */
    while (song_pos(I) < 25) hx_render(h, 1);
    pushes(I, id);
    HX_ASSERT(last_val == 3000, "the lane did not interpolate to the next point");
    hx_set_param(h, "transport", "stop");
    hx_render(h, 2);
    HX_ASSERT(pushes(I, id) >= 1 && last_val == 7777, "the target did not go back to rest");

    /* bars inserted before it move the lane */
    hx_set_param(h, "song_ins", "-1 0 16");
    int lanes = 0;
    HX_ASSERT(lane_points(h, TG, &lanes) == 2 && lanes == 1 && I->song.pa[0].pts[0].tick == 64, "the lane did not move with the bars");   /* internal: a song lane's points (pts) have no read-back */

    /* saved and loaded */
    {
        static char buf[1 << 16];
        FILE *fp = fmemopen(buf, sizeof buf, "w");
        song_serialize(I, fp); fclose(fp);
        HX_ASSERT(strstr(buf, "\"sga\":\"0:master_fx:fx1:cutoff|64:1000;80:3000;\""), "the lane was not saved (as \"sga\")");
        static char doc[1 << 16];
        snprintf(doc, sizeof doc, "{%s}", buf + 1);
        song_pa_parse(I, doc);
        HX_ASSERT(lane_points(h, TG, &lanes) == 2 && lanes == 1 && I->song.pa[0].pts[1].val == 3000, "the lane did not load");   /* internal: a song lane's points (pts) have no read-back */
    }

    /* removing its bars deletes the lane */
    hx_set_param(h, "song_rm", "-1 32 16");
    HX_ASSERT(!song_pa_holds(I, id), "a lane outlived its bars");
    hx_destroy(h);
    printf("PASS: song lanes\n");
    return 0;
}
