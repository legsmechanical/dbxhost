/* tests/test_lazy_lanes_snapshot.c — the remote-UI snapshot over lazy drum
 * lanes.
 *
 *   1. on a drum clip with no owned lane it reads the shared defaults: 32 lanes
 *      "pitch,0,0,0,16,0,24", the selected lane "16:24:0:0", no hits — and it
 *      gives no lane memory (a reader never materialises);
 *   2. POSITIVE: after a hit on lane 3 the same snapshot shows it;
 *   3. the snapshot runs on a host worker thread concurrently with set_param
 *      (remote_snapshot_rt_safe). A worker snapshots in a loop while this
 *      thread gives every lane of every clip its memory, one edit at a time:
 *      no crash, every snapshot closes its JSON. (Lane pointers are published
 *      by one atomic store after the lane is filled; lanes are never freed
 *      while the instance lives.)
 */
#include "harness.h"
#include <pthread.h>

static char snap[1 << 17];

static void defaults_row(char *out, size_t n) {
    size_t k = 0; int l;
    for (l = 0; l < DRUM_LANES; l++)
        k += (size_t)snprintf(out + k, n - k, "%s%d,0,0,0,16,0,24", l ? ";" : "", DRUM_BASE_NOTE + l);
}

static volatile int g_stop;
static volatile int g_bad, g_runs;
static seq8_instance_t *g_si;
static void *worker(void *arg) {
    static char b[1 << 17];
    (void)arg;
    while (!g_stop) {
        int n = seq8_remote_snapshot(g_si, b, (int)sizeof b);
        if (n <= 0 || n >= (int)sizeof b || b[n - 1] != '}') g_bad++;
        g_runs++;
    }
    return NULL;
}

int main(void) {
    hx_t *h = hx_create(NULL);
    HX_ASSERT(h, "create failed");
    seq8_instance_t *inst = (seq8_instance_t *)h->inst;
    seq8_track_t *tr = &inst->tracks[0];

    hx_set_param(h, "t0_l0_mute", "0");                 /* drum, nothing owned */
    inst->rui_sel_track = 0; inst->rui_sel_clip = 0; inst->rui_sel_lane = 3;

    /* ---- 1. all unowned ---- */
    int n = seq8_remote_snapshot(inst, snap, (int)sizeof snap);
    HX_ASSERT(n > 0 && snap[n - 1] == '}', "snapshot closes its JSON");
    {
        char want[2048], key[2100];
        defaults_row(want, sizeof want);
        snprintf(key, sizeof key, "\"rui_dlanes\":\"%s\"", want);
        if (!strstr(snap, key)) { fprintf(stderr, "FAIL: rui_dlanes not the defaults:\n%.600s\n", strstr(snap, "rui_dlanes")); return 1; }
    }
    HX_ASSERT(strstr(snap, "\"rui_lane\":\"16:24:0:0\""), "the selected lane reads its default geometry");
    HX_ASSERT(strstr(snap, "\"rui_dnotes\":\"\""), "no hits");
    HX_ASSERT(tr->drum_clips[0]->real_mask == 0 && inst->lane_owned == 0, "a snapshot gives no lane memory");

    /* ---- 2. positive ---- */
    hx_set_param(h, "t0_l3_note_add", "24 100 12");
    n = seq8_remote_snapshot(inst, snap, (int)sizeof snap);
    HX_ASSERT(n > 0 && strstr(snap, "\"rui_dnotes\":\"3|24:100:12\""), "the hit on lane 3 shows");
    HX_ASSERT(strstr(snap, ";39,1,0,0,16,0,24;"), "lane 3 reads has-hits");

    /* ---- 3. concurrent with materialisation ---- */
    {
        pthread_t th;
        int c, l;
        char k[48];
        g_si = inst; g_stop = 0;
        HX_ASSERT(pthread_create(&th, NULL, worker, NULL) == 0, "worker thread");
        for (c = 0; c < NUM_CLIPS; c++) {
            snprintf(k, sizeof k, "%d", c);
            hx_set_param(h, "t0_launch_clip", k);
            inst->rui_sel_clip = (int8_t)c;
            for (l = 0; l < DRUM_LANES; l++) {
                snprintf(k, sizeof k, "t0_l%d_note_add", l);
                hx_set_param(h, k, "0 100 12");
                if (l % 8 == 0) hx_render(h, 1);         /* the pool refills between bursts */
            }
        }
        while (g_runs < 50) usleep(1000);
        g_stop = 1;
        pthread_join(th, NULL);
        HX_ASSERT(g_bad == 0, "every concurrent snapshot closed its JSON");
        for (c = 0; c < NUM_CLIPS; c++)
            HX_ASSERT(tr->drum_clips[c]->real_mask == 0xFFFFFFFFu, "every lane of every clip owned");
        printf("  %d concurrent snapshots over %u lane materialisations\n", g_runs, (unsigned)inst->lane_owned);
    }

    hx_destroy(h);
    printf("PASS: the remote snapshot reads lazy lanes, unowned and while they are made\n");
    return 0;
}
