/* tests/test_lazy_lanes_state_identical.c — the drum-lane save format must not
 * change when drum lanes become lazily allocated.
 *
 * A populated drum fixture (several clips, several lanes with notes, lanes
 * with non-default length / loop window / resolution / direction / pitch /
 * pfx / trig conditions, and empty lanes whose geometry or pitch differs) is
 * serialised and compared BYTE-FOR-BYTE with tests/fixtures/
 * lazy_lanes_state.json. That blob was captured from the build BEFORE the
 * lazy-lane refactor, so it is the control: the refactor may change where a
 * lane lives, never what is written.
 *
 * The blob is then loaded into a fresh instance and re-serialised, which must
 * give the same bytes again (the load side writes through the lazy path).
 *
 * Regenerate ONLY for an intended, approved format change:
 *   CAPTURE_LAZY_FIXTURE=1 ./<binary>   (writes the fixture from this build)
 */
#include "harness.h"
#include <unistd.h>

#define FIXTURE "tests/fixtures/lazy_lanes_state.json"

static void populate(hx_t *h) {
    hx_set_param(h, "bpm", "121");
    /* track 0: drum, clip 0 (active) */
    hx_set_param(h, "t0_l0_note_add", "0 100 24");
    hx_set_param(h, "t0_l0_note_add", "96 90 12");
    hx_set_param(h, "t0_l0_step_8_toggle", "77");
    hx_set_param(h, "t0_l0_step_8_iter", "33");          /* 2:1 */
    hx_set_param(h, "t0_l1_step_4_toggle", "64");
    hx_set_param(h, "t0_l1_step_12_toggle", "110");
    hx_set_param(h, "t0_l1_clip_length", "12");
    hx_set_param(h, "t0_l1_step_12_rand", "40");
    hx_set_param(h, "t0_l2_step_0_toggle", "99");
    hx_set_param(h, "t0_l2_loop_set", "131080");        /* ls 2, len 8 */
    hx_set_param(h, "t0_l2_playback_dir", "2");
    hx_set_param(h, "t0_l3_step_2_toggle", "88");
    hx_set_param(h, "t0_l3_lane_note", "50");
    hx_set_param(h, "t0_l3_pfx_set", "gate_time 150");
    hx_set_param(h, "t0_l3_pfx_set", "delay_level 60");
    hx_set_param(h, "t0_l3_step_2_ratch", "2");
    hx_set_param(h, "t0_l5_step_6_toggle", "101");
    hx_set_param(h, "t0_l5_clip_resolution", "2");
    hx_set_param(h, "t0_l5_playback_audio_reverse", "1");
    /* empty lanes that still differ from their defaults */
    hx_set_param(h, "t0_l9_clip_length", "7");
    hx_set_param(h, "t0_l10_lane_note", "70");
    hx_set_param(h, "t0_l11_pfx_set", "velocity_offset 12");
    hx_set_param(h, "t0_l31_step_15_toggle", "127");

    /* track 0: a second clip */
    hx_set_param(h, "t0_launch_clip", "3");
    hx_set_param(h, "t0_l0_step_1_toggle", "60");
    hx_set_param(h, "t0_l7_step_3_toggle", "70");
    hx_set_param(h, "t0_l7_clip_length", "32");
    hx_set_param(h, "t0_l7_step_20_toggle", "71");

    /* track 2: drum, where most lanes share a non-default base geometry */
    hx_set_param(h, "t2_l4_step_0_toggle", "100");
    hx_set_param(h, "t2_all_lanes_length", "24");
    hx_set_param(h, "t2_l6_step_9_toggle", "80");
    hx_set_param(h, "t2_l6_clip_length", "5");

    /* a melodic track for context */
    hx_set_param(h, "t1_c0_step_0_toggle", "60 100");
    hx_set_param(h, "bpm", "121");   /* re-dirty */
}

int main(void) {
    hx_t *h = hx_create(NULL);
    HX_ASSERT(h, "create failed");
    populate(h);

    static char buf1[1 << 20];
    int n1 = hx_get_param(h, "state_full", buf1, (int)sizeof(buf1));
    HX_ASSERT(n1 > 0, "state_full empty");
    HX_ASSERT((size_t)n1 < sizeof(buf1) - 1, "state_full at buffer cap");
    HX_ASSERT(strstr(buf1, "\"t0c0l1_len\"") && strstr(buf1, "\"t0c3l7_n\"")
              && strstr(buf1, "\"t0c0l9_g\"") && strstr(buf1, "\"t2c0_lg\""),
              "fixture did not populate the drum keys it means to pin");

    if (getenv("CAPTURE_LAZY_FIXTURE")) {
        FILE *f = fopen(FIXTURE, "wb");
        HX_ASSERT(f && fwrite(buf1, 1, (size_t)n1, f) == (size_t)n1, "fixture write failed");
        fclose(f);
        printf("captured %s (%d bytes)\n", FIXTURE, n1);
        hx_destroy(h);
        return 0;
    }

    static char want[1 << 20];
    FILE *f = fopen(FIXTURE, "rb");
    HX_ASSERT(f, "cannot open " FIXTURE " (run from davebox/)");
    size_t nw = fread(want, 1, sizeof(want), f);
    fclose(f);
    if ((size_t)n1 != nw || memcmp(buf1, want, nw) != 0) {
        FILE *o = fopen("/tmp/hx_lazy_state_got.json", "wb");
        if (o) { fwrite(buf1, 1, (size_t)n1, o); fclose(o); }
        fprintf(stderr, "FAIL: serialised drum state differs from the pre-refactor blob "
                        "(%d vs %zu bytes); got -> /tmp/hx_lazy_state_got.json\n", n1, nw);
        return 1;
    }

    /* load into a fresh instance (as state_load does) and re-serialise */
    char tmp[256];
    snprintf(tmp, sizeof(tmp), "/tmp/hx_lazy_state_%d.json", (int)getpid());
    FILE *wf = fopen(tmp, "wb");
    HX_ASSERT(wf && fwrite(buf1, 1, (size_t)n1, wf) == (size_t)n1, "tmp write failed");
    fclose(wf);
    hx_destroy(h);
    h = hx_create(NULL);
    HX_ASSERT(h, "second create failed");
    seq8_instance_t *inst = (seq8_instance_t *)h->inst;
    strncpy(inst->state_path, tmp, sizeof(inst->state_path) - 1);
    inst->state_path[sizeof(inst->state_path) - 1] = '\0';
    seq8_load_state(inst);
    remove(tmp);
    hx_set_param(h, "bpm", "121");
    static char buf2[1 << 20];
    int n2 = hx_get_param(h, "state_full", buf2, (int)sizeof(buf2));
    if (n2 != n1 || memcmp(buf1, buf2, (size_t)n1) != 0) {
        fprintf(stderr, "FAIL: load + re-serialise differs (%d vs %d bytes)\n", n1, n2);
        return 1;
    }
    hx_destroy(h);
    printf("PASS: drum state byte-identical to the pre-refactor blob (%d bytes)\n", n1);
    return 0;
}
