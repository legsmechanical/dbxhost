/* tests/test_native_mode.c — a session without Move (seq8_native_session).
 *
 * Without Move nothing answers ROUTE_MOVE and no clock arrives, so a track
 * left there plays into nothing and Clock Follow waits for a start that never
 * comes. Pinned through every door a route or the follow flag has: a fresh
 * instance, a new project (a state_load with no file, which runs its own reset
 * block), a loaded project, the live setters — and, each time, the drum lanes,
 * which carry their own copy of the route and are what a drum track plays
 * through. The other half is the control: with Move, all of it is unchanged. */
#include "harness.h"
#include <sys/stat.h>
#include <unistd.h>

static void routes(seq8_instance_t *inst, const char *want, const char *what) {
    for (int t = 0; t < NUM_TRACKS; t++) {
        int w = want[t] - '0';
        if (inst->tracks[t].pfx.route != w) {
            fprintf(stderr, "FAIL: %s: track %d route %d, want %d\n", what, t + 1, inst->tracks[t].pfx.route, w); exit(1);
        }
        for (int l = 0; l < DRUM_LANES; l++) if (inst->tracks[t].drum_lane_pfx[l].route != w) {
            fprintf(stderr, "FAIL: %s: track %d lane %d route %d, want %d\n", what, t + 1, l, inst->tracks[t].drum_lane_pfx[l].route, w); exit(1);
        }
    }
}

static char g_blob[262144];

/* What a project saved in Move mode holds: Move, Schwung, External and None
 * tracks, and Clock Follow on. */
static void move_project(const char *path) {
    hx_t *h = hx_create(NULL);
    HX_ASSERT(h, "create");
    seq8_instance_t *inst = (seq8_instance_t *)h->inst;
    HX_ASSERT(!inst->native_mode, "the test process looks native");
    routes(inst, "11110000", "with Move, a fresh instance");
    hx_set_param(h, "t1_route", "schwung");
    hx_set_param(h, "t2_route", "external");
    hx_set_param(h, "t5_route", "none");
    hx_set_param(h, "t6_route", "move");
    hx_set_param(h, "clock_follow_on", "1");
    HX_ASSERT(inst->clock_follow_on == 1, "with Move, Clock Follow goes on");
    routes(inst, "10210310", "with Move, as chosen");
    int n = hx_get_param(h, "state_full", g_blob, (int)sizeof g_blob);
    HX_ASSERT(n > 0 && (size_t)n < sizeof g_blob - 1, "state_full");
    FILE *f = fopen(path, "w");
    HX_ASSERT(f && fwrite(g_blob, 1, (size_t)n, f) == (size_t)n, "write");
    fclose(f);
    hx_destroy(h);
}

/* What the browser page is told (state's rui_nat). */
static int told_native(hx_t *h) {
    HX_ASSERT(hx_get_param(h, "state", g_blob, (int)sizeof g_blob) > 0, "state");
    HX_ASSERT(strstr(g_blob, "\"rui_nat\":\""), "no rui_nat");
    return strstr(g_blob, "\"rui_nat\":\"1\"") != NULL;
}

static void load(hx_t *h, const char *path) {
    seq8_instance_t *inst = (seq8_instance_t *)h->inst;
    snprintf(inst->state_path, sizeof inst->state_path, "%s", path);
    seq8_load_state(inst);
}

int main(void) {
    char path[128];
    snprintf(path, sizeof path, "/tmp/hx_native_mode_%d.json", (int)getpid());
    move_project(path);

    /* with Move: everything comes back as saved */
    hx_t *h = hx_create(NULL);
    load(h, path);
    seq8_instance_t *inst = (seq8_instance_t *)h->inst;
    routes(inst, "10210310", "with Move, loaded");
    HX_ASSERT(inst->clock_follow_on == 1, "with Move, Clock Follow survives a load");
    HX_ASSERT(!told_native(h), "with Move, the browser is told there is none");
    inst->state_path[0] = 0;
    hx_destroy(h);

    seq8_test_native = 1;
    h = hx_create(NULL);
    inst = (seq8_instance_t *)h->inst;
    HX_ASSERT(inst->native_mode == 1, "native_mode not set");
    HX_ASSERT(told_native(h), "the browser is not told");
    routes(inst, "00000000", "native, a fresh instance");

    load(h, path);
    routes(inst, "00200300", "native, a project with Move tracks");
    HX_ASSERT(inst->clock_follow_on == 0, "native: a saved Clock Follow came on");

    hx_set_param(h, "t2_route", "move");
    routes(inst, "00000300", "native, Move chosen anyway");
    hx_set_param(h, "t2_route", "external");
    routes(inst, "00200300", "native, External still works");
    hx_set_param(h, "clock_follow_on", "1");
    HX_ASSERT(inst->clock_follow_on == 0, "native: Clock Follow went on");

    /* the reset a project switch runs, onto a project with no file */
    inst->state_path[0] = 0;
    hx_set_param(h, "state_load", "00000000-0000-4000-8000-00000000dead");
    hx_render(h, 4);
    routes(inst, "00000000", "native, a new project");
    inst->state_path[0] = 0;
    hx_destroy(h);

    seq8_test_native = 0;
    h = hx_create(NULL);
    inst = (seq8_instance_t *)h->inst;
    hx_set_param(h, "t0_route", "external");
    hx_set_param(h, "state_load", "00000000-0000-4000-8000-00000000dead");
    hx_render(h, 4);
    routes(inst, "11110000", "with Move, a new project");
    inst->state_path[0] = 0;
    hx_destroy(h);

    remove(path);
    printf("PASS: a session without Move has no Move tracks and no Clock Follow\n");
    return 0;
}
