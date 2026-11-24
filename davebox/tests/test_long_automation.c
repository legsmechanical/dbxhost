/* tests/test_long_automation.c — automation and aftertouch past tick 65,535.
 *
 * Automation points and aftertouch breakpoints used to keep 16-bit ticks:
 * 65,535 ticks is step 2,730 of a 1/16 clip (170 bars), where a long song
 * region keeps going. On a clip grown to 4,096 steps:
 *   - a point at step 3,000 (tick 72,000) is stored at that tick, not clamped
 *   - it plays there: the lane glides to it over 3,000 steps (half way at 1,500)
 *   - the automation file saves and loads it at that tick
 *   - an aftertouch breakpoint past 65,535 is stored and read back there
 *   - a recorded automation cell past 65,535 lands on its own tick */
#include "harness.h"

#define BPM 240
static double blocks_per_step(void) { return 60.0 / BPM / 4.0 * 44100.0 / 128.0; }

static int g_cc1 = -1, g_seen;
static void scan(int ch) {
    for (; g_seen < hx_stub_event_count(); g_seen++) {
        const hx_midi_event *e = hx_stub_event(g_seen);
        if ((e->bytes[1] & 0x0F) != ch) continue;
        if ((e->bytes[1] & 0xF0) == 0xB0 && e->bytes[2] == 1) g_cc1 = e->bytes[3];
    }
}
/* render n blocks, scanning as it goes; the capture is emptied as it fills */
static void run(hx_t *h, int n, int ch) {
    while (n > 0) {
        int k = n < 100 ? n : 100;
        hx_render(h, k); scan(ch);
        hx_clear_capture(h); g_seen = 0;
        n -= k;
    }
}
static const pa_entry_t *find(seq8_instance_t *inst, int t, int c, const char *tgt) {
    for (int i = 0; i < PA_MAX_ENTRIES; i++) {
        const pa_entry_t *e = &inst->pa_entries[i];
        if (e->used && e->track == t && e->clip == c && !strcmp(inst->pa_targets[e->target], tgt)) return e;
    }
    return NULL;
}
static char g_buf[1 << 20];

int main(void) {
    hx_t *h = hx_create(NULL);
    HX_ASSERT(h, "create failed");
    seq8_instance_t *inst = (seq8_instance_t *)h->inst;
    clip_t *cl = &inst->tracks[1].clips[0];
    const int ch = inst->tracks[1].channel & 0x0F;
    hx_set_param(h, "bpm", "240");
    hx_set_bpm(h, (float)BPM);
    hx_set_param(h, "t1_route", "external");
    HX_ASSERT(clip_grow(cl, 4096), "grew to 4,096 steps");
    hx_set_param(h, "t1_c0_length", "4096");
    const uint32_t tps = cl->ticks_per_step, far = 3000 * tps;
    HX_ASSERT(far > 65535, "control: step 3,000 is past a 16-bit tick");

    /* ---- stored at its tick ---- */
    hx_set_param(h, "t1_pa_set", "0 cc:1 0 1000");
    snprintf(g_buf, sizeof g_buf, "0 cc:1 %u 16000", (unsigned)far);
    hx_set_param(h, "t1_pa_set", g_buf);
    const pa_entry_t *e = find(inst, 1, 0, "cc:1");
    HX_ASSERT(e && e->count >= 2 && e->points[e->count - 1].tick == far && e->points[e->count - 1].val == 16000,
              "the point at step 3,000 is stored at tick 72,000");

    /* ---- it plays there ---- */
    hx_set_param(h, "t1_c0_step_0_toggle", "60 100");
    hx_set_param(h, "t1_launch_clip", "0");
    hx_set_param(h, "transport", "play");
    run(h, (int)(1500 * blocks_per_step()), ch);
    int mid = g_cc1;
    run(h, (int)(1510 * blocks_per_step()), ch);
    int after = g_cc1;
    hx_set_param(h, "transport", "stop");
    hx_render(h, 20);
    if (getenv("LA_DUMP")) printf("cc1 mid=%d after=%d\n", mid, after);
    /* the lane glides 1000 -> 16000 over 3,000 steps: half way is ~8500 (CC ~66).
     * A tick cut to 16 bits would put the top at step 269 and be there long since. */
    HX_ASSERT(mid >= 60 && mid <= 72 && after >= 123, "CC 1 is half way at step 1,500 and at the top from step 3,000");

    /* ---- the automation file keeps it (loaded below, in a fresh instance) ---- */
    {
        FILE *fp = fmemopen(g_buf, sizeof g_buf, "w");
        pa_serialize(inst, fp);
        fclose(fp);
    }
    const int saved_count = e->count;

    /* ---- aftertouch past 65,535 ---- */
    {
        static at_auto_t a;
        memset(&a, 0, sizeof a);
        a.count[0] = 0;
        at_auto_set_point(&a, 0, 1000, 10);
        at_auto_set_point(&a, 0, 80000, 110);
        int def = 0;
        HX_ASSERT(a.ticks[0][1] == 80000, "an aftertouch breakpoint past 65,535 keeps its tick");
        HX_ASSERT(at_auto_eval(&a, 0, 80000, &def) == 110 && def, "...and reads back there");
        int mid = at_auto_eval(&a, 0, 40500, &def);
        HX_ASSERT(def && mid > 50 && mid < 70, "between the two it glides (no wrap at 65,536)");
    }

    /* ---- a recorded cell past 65,535 ---- */
    pa_write_cell(inst, 1, 0, "cc:7", far + 30, tps, 9000);
    const pa_entry_t *e7 = find(inst, 1, 0, "cc:7");
    int found = 0;
    for (int i = 0; e7 && i < e7->count; i++) if (e7->points[i].tick == far + 24 && e7->points[i].val == 9000) found = 1;
    HX_ASSERT(found, "a recorded cell at step 3,001 lands on its own tick");

    hx_destroy(h);                       /* the harness holds one instance at a time */
    {
        hx_t *h2 = hx_create(NULL);
        seq8_instance_t *i2 = (seq8_instance_t *)h2->inst;
        pa_parse(i2, g_buf, strlen(g_buf));
        const pa_entry_t *e2 = find(i2, 1, 0, "cc:1");
        HX_ASSERT(e2 && e2->count == saved_count && e2->points[e2->count - 1].tick == far,
                  "saved and loaded, the point is still at tick 72,000");
        hx_destroy(h2);
    }
    printf("PASS: long automation (a point at tick 72,000 stored, played, saved and loaded there; "
           "aftertouch past 65,535; a recorded cell there)\n");
    return 0;
}
