/* tests/test_long_automation.c — automation and aftertouch past tick 65,535.
 *
 * Automation points and aftertouch breakpoints used to keep 16-bit ticks:
 * 65,535 ticks is step 2,730 of a 1/16 clip (170 bars), where a long song
 * region keeps going. On a clip grown to 4,096 steps:
 *   - a point at step 3,000 (tick 72,000) is stored at that tick, not clamped
 *   - it plays there: the lane glides to it over 3,000 steps (half way at 1,500)
 *   - the automation file saves and loads it at that tick
 *   - an aftertouch breakpoint past 65,535 is stored and read back there
 *   - a recorded automation cell past 65,535 lands on its own tick
 *   - a held-step write, a lane's own Loop and an export reach past 65,535
 *   - a lane on a song row (a hidden clip) gets its start point like any other */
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

    /* ---- a held-step write on a lane whose window ends past 65,535 ---- */
    hx_set_param(h, "t1_pa_hold_write", "0 cc:11 10 10 24 9000 1 0");
    const pa_entry_t *eh = find(inst, 1, 0, "cc:11");
    HX_ASSERT(eh && eh->count >= 1, "a held step writes on a 4,096-step lane (it was refused)");
    hx_set_param(h, "t1_pa_hold_write", "0 cc:12 3000 3000 24 9000 1 0");
    const pa_entry_t *eh2 = find(inst, 1, 0, "cc:12");
    found = 0;
    for (int i = 0; eh2 && i < eh2->count; i++) if (eh2->points[i].tick == far && eh2->points[i].val == 9000) found = 1;
    HX_ASSERT(found, "...and at step 3,000 lands on tick 72,000");

    /* ---- a lane's own Loop past 65,535 ---- */
    hx_set_param(h, "t1_pa_set", "0 cc:4 0 5000");
    hx_set_param(h, "t1_pa_loop", "0 cc:4 90000 0 0");
    HX_ASSERT(find(inst, 1, 0, "cc:4")->loop_len == 90000, "a Loop of 90,000 ticks is kept, not clamped");
    hx_set_param(h, "t1_pa_loop", "0 cc:4 2400 70000 0");
    HX_ASSERT(find(inst, 1, 0, "cc:4")->loop_off == 70000 && find(inst, 1, 0, "cc:4")->loop_len == 2400,
              "a Loop starting at 70,000 is kept (it was lost)");

    /* ---- export: the lead and the trail past 65,535 ---- */
    {
        hx_set_param(h, "t1_pa_set", "0 cc:5 73000 5000");
        hx_set_param(h, "t1_pa_set", "0 cc:5 74000 9000");
        pa_entry_t *e5 = (pa_entry_t *)find(inst, 1, 0, "cc:5");
        cl->loop_start = 3000; cl->length = 500;          /* the window: ticks 72,000 .. 84,000 */
        while (e5->count && e5->points[0].tick < 73000) pa_remove_at(e5, 0, 1);
        e5->flags &= (uint8_t)~PA_FLAG_WRAP_RESET;
        static pa_point_t x[1100];
        int n = pa_export_points(&inst->tracks[1], e5, 0, x, 1100);
        HX_ASSERT(n >= 3 && x[0].tick == 72000 && x[n - 1].tick == 84000,
                  "export leads in at tick 72,000 and trails out at 84,000");
        for (int i = 1; i < n; i++) HX_ASSERT(x[i].tick >= x[i - 1].tick, "...in order");
        cl->loop_start = 0; cl->length = 4096;
    }

    /* ---- a song row's lane gets its start point ---- */
    {
        const int row = CLIP_HID0 + 2;
        hid_row_ensure(inst, 2);
        char kv[48];                     /* not g_buf: it holds the saved file */
        snprintf(kv, sizeof kv, "%d cc:30 48 5000", row);
        hx_set_param(h, "t2_pa_set", kv);
        const pa_entry_t *er = find(inst, 2, row, "cc:30");
        HX_ASSERT(er && er->count == 2 && er->points[0].tick == 0, "a song row's new lane starts at its window start");
    }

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
