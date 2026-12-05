/* tests/s8_common.h — give a song hidden rows the way a saved project does. */
#ifndef S8_COMMON_H
#define S8_COMMON_H
#include "song_test_util.h"

/* The song owns hidden rows 0..n-1 on every track: n unique song-wide
 * regions of 16 steps, every track's entry i on row i (clip CLIP_HID0 + i).
 * internal: fixture — poked in, every entry in its region as every edit
 * leaves it. */
static void s8_own_rows(hx_t *h, int n) {
    seq8_instance_t *inst = (seq8_instance_t *)h->inst;
    for (int i = 0; i < n; i++) {
        song_sr_t *w = &inst->song.sr[i];
        memset(w, 0, sizeof *w);
        w->start = (uint32_t)i * 16u; w->len = 16; w->id = (uint8_t)(i + 1); w->flags = SONG_SR_UNIQUE;
        w->tracks = (uint8_t)((1u << NUM_TRACKS) - 1u);
        inst->song.sr_n = (uint8_t)(i + 1);
    }
    for (int t = 0; t < NUM_TRACKS; t++)
        for (int i = 0; i < n; i++) {
            song_rg_t *r = &inst->song.rg[t][i];
            memset(r, 0, sizeof *r);
            r->row = (uint8_t)i; r->id = (uint8_t)(i + 1);   /* (its span: its region's) */
            inst->song.rg_n[t] = (uint8_t)(i + 1);
            hid_row_ensure(inst, i);
        }
    song_store_index(&inst->song);                 /* (the store's region index, as the store keeps it) */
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
