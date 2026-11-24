/* tests/s8_common.h — give a song hidden rows the way a saved project does. */
#ifndef S8_COMMON_H
#define S8_COMMON_H
#include "song_test_util.h"

/* n sections, each owning hidden row i (clip CLIP_HID0 + i). */
/* The song owns hidden rows 0..n-1 on every track: one region each. */
static void s8_own_rows(hx_t *h, int n) {
    seq8_instance_t *inst = (seq8_instance_t *)h->inst;
    for (int t = 0; t < NUM_TRACKS; t++)
        for (int i = 0; i < n; i++) {
            song_rg_t *r = &inst->song.rg[t][i];
            memset(r, 0, sizeof *r);
            r->start = (uint32_t)i * 16u; r->len = 16; r->row = (uint8_t)i; r->loop = 1;
            inst->song.rg_n[t] = (uint8_t)(i + 1);
            hid_row_ensure(inst, i);
        }
}
static void s8_note(hx_t *h, int t, int c, int step, int pitch) {
    char k[48], v[16];
    snprintf(k, sizeof k, "t%d_c%d_step_%d_toggle", t, c, step);
    snprintf(v, sizeof v, "%d 100", pitch);
    hx_set_param(h, k, v);
}
static int s8_has(const seq8_instance_t *inst, int t, int c, int tick_step, int pitch) {
    const clip_t *cl = &inst->tracks[t].clips[c];
    const uint32_t tps = cl->ticks_per_step ? cl->ticks_per_step : TICKS_PER_STEP;
    for (int i = 0; i < cl->note_count; i++)
        if (cl->notes[i].active && cl->notes[i].pitch == pitch && cl->notes[i].tick == (uint32_t)tick_step * tps)
            return 1;
    return 0;
}
#endif
