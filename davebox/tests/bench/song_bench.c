/* tests/bench/song_bench.c — what Song mode costs the audio thread, as a
 * number (the refactor's "optimized" is measured against it). Reports, never
 * fails; not a suite unit (timing in a busy parallel pool is noise). Built -O2
 * by tests/bench/run.sh.
 *
 * A dense project — a drum track of 16 lanes, six melodic tracks of 16 notes
 * a bar in two clips each — played three ways for the same blocks:
 *   clips   the Session clips launched, no song
 *   linked  a song of linked regions over every track, 8 bars each
 *   unique  the same song, every region made unique
 * Each: ns per render block, mean / median / p99 / max over the run, best of
 * five runs (the least disturbed). */
#include "../song_test_util.h"
#include <time.h>

#define NB 6000
static double ns[NB];
static int cmpd(const void *a, const void *b) { double x = *(const double *)a, y = *(const double *)b; return x < y ? -1 : x > y; }
/* (macOS's CLOCK_MONOTONIC counts whole microseconds: too coarse for a block) */
#ifdef __APPLE__
static double now_ns(void) { return (double)clock_gettime_nsec_np(CLOCK_UPTIME_RAW); }
#else
static double now_ns(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec * 1e9 + t.tv_nsec; }
#endif
static void wait_jobs(hx_t *h) {
    seq8_instance_t *I = (seq8_instance_t *)h->inst;
    for (int k = 0; k < 40000 && (I->song.fl.busy || I->song.ur.busy || I->song.job_head != I->song.job_tail); k++) hx_render(h, 1);
}
static hx_t *project(void) {
    hx_t *h = hx_create(NULL);
    HX_NO_LEAD(h);
    char k[64], v[32];
    hx_set_param(h, "bpm", "120");
    for (int l = 0; l < 16; l++)
        for (int st = l % 4; st < 16; st += 4) {
            snprintf(k, sizeof k, "t0_l%d_step_%d_toggle", l, st);
            hx_set_param(h, k, "100");
        }
    for (int t = 1; t < 7; t++)
        for (int c = 0; c < 2; c++)
            for (int st = 0; st < 16; st++) {
                snprintf(k, sizeof k, "t%d_c%d_step_%d_toggle", t, c, st);
                snprintf(v, sizeof v, "%d 100", 48 + t * 3 + (st * 5 + c) % 12);
                hx_set_param(h, k, v);
            }
    wait_jobs(h);
    return h;
}
static void song(hx_t *h, int unique) {
    char v[64];
    for (int r = 0; r < 4; r++) {
        for (int t = 0; t < 7; t++) {
            snprintf(v, sizeof v, "%d %d %d", r * 128, t, t ? r & 1 : 0);
            hx_set_param(h, "song_link", v);
        }
        hx_set_param(h, "song_link_done", "");
        snprintf(v, sizeof v, "%d 128", r * 128); hx_set_param(h, "song_len", v);
        if (unique) { snprintf(v, sizeof v, "%d", r * 128); hx_set_param(h, "song_unique", v); }
        wait_jobs(h);
    }
}
static void measure(const char *name, int mode) {
    double best_mean = 1e18, best[4] = {0};
    for (int run = 0; run < 5; run++) {
        hx_t *h = project();
        if (mode) song(h, mode == 2);
        if (mode) hx_set_param(h, "song_play", "0");
        else for (int t = 0; t < 7; t++) { char v[24]; snprintf(v, sizeof v, "play_focus:%d:0", t); hx_set_param(h, "transport", v); }
        for (int b = 0; b < 200; b++) hx_render(h, 1);          /* (warm) */
        for (int b = 0; b < NB; b++) {
            const double t0 = now_ns();
            hx_render(h, 1);
            ns[b] = now_ns() - t0;
            if (!(b & 1023)) hx_clear_capture(h);
        }
        double sum = 0;
        for (int b = 0; b < NB; b++) sum += ns[b];
        qsort(ns, NB, sizeof ns[0], cmpd);
        if (sum / NB < best_mean) {
            best_mean = sum / NB;
            best[0] = best_mean; best[1] = ns[NB / 2]; best[2] = ns[NB * 99 / 100]; best[3] = ns[NB - 1];
        }
        hx_set_param(h, "transport", "stop");
        hx_destroy(h);
    }
    printf("  %-7s ns/block  mean %7.0f  median %7.0f  p99 %7.0f  max %8.0f\n", name, best[0], best[1], best[2], best[3]);
}
int main(void) {
    printf("song bench (%d blocks of %d frames, best of 5):\n", NB, MOVE_FRAMES_PER_BLOCK);
    measure("clips", 0);
    measure("linked", 1);
    measure("unique", 2);
    return 0;
}
