/* tests/test_drum_lane_play.c — a drum lane grown past 256 steps plays every
 * note on time, through its own note index:
 *   - a lane of 1,024 steps with notes at steps 3, 300 and 900, and 600 more
 *     notes than a 256-step lane holds, plays each once, spaced exactly
 *   - the lane's index was used (a section per 256 steps, in the lane's own
 *     block), and a second grown lane on the same track keeps its own
 *   - run in the check build (DBX_EXTRA_CFLAGS="-DSEQ_NB_STEPS=16
 *     -DSEQ_NB_VERIFY") every tick's section is checked against a whole scan */
#include "harness.h"

#define BPM 120.0
static double blocks_per_step(void) { return 60.0 / BPM / 4.0 * 44100.0 / 128.0; }
typedef struct { int block; uint8_t pitch; } on_t;
static on_t g_on[8192];
static int g_n, g_base;
static void collect(hx_t *h, int rendered) {
    for (int i = 0; i < hx_stub_event_count() && g_n < 8192; i++) {
        const hx_midi_event *e = hx_stub_event(i);
        if (e->kind != HX_MIDI_INJECT) continue;
        if ((e->bytes[1] & 0xF0) == 0x90 && e->bytes[3] > 0) { g_on[g_n].block = g_base + e->block; g_on[g_n].pitch = e->bytes[2]; g_n++; }
    }
    hx_clear_capture(h);
    g_base += rendered;
}

int main(void) {
    hx_t *h = hx_create(NULL);
    seq8_instance_t *inst = (seq8_instance_t *)h->inst;
    hx_set_bpm(h, (float)BPM);
    hx_set_param(h, "t2_l5_note_add", "72 100 6");     /* track 3 a drum track; lane 5 owned (step 3) */
    hx_set_param(h, "t2_l6_note_add", "0 100 6");
    seq8_track_t *tr = &inst->tracks[2];
    drum_clip_t *dc = tr->drum_clips[0];
    drum_lane_t *a = dc->lane_p[5], *b = dc->lane_p[6];
    HX_ASSERT(lane_grow_request(inst, 2, 0, 5, 1024) && lane_grow_request(inst, 2, 0, 6, 1024), "asked");
    hx_render(h, 3);
    HX_ASSERT(a->clip.ext && a->clip.cap == 1024 && b->clip.ext, "both lanes grew");
    clip_t *cl = &a->clip;
    const uint32_t tps = cl->ticks_per_step;
    cl->length = 1024;
    b->clip.length = 1024;
    clip_insert_note(cl, 300u * tps, 6, tr->drum_lane_note[5], 100);
    clip_insert_note(cl, 900u * tps, 6, tr->drum_lane_note[5], 100);
    for (int s = 10; s < 1000; s += 1) if (s % 300 && s != 3)   /* filler on the other lane: ~990 notes, past a 256-step lane's 512 */
        clip_insert_note(&b->clip, (uint32_t)s * tps, 3, tr->drum_lane_note[6], 90);
    clip_build_steps_from_notes(cl);
    clip_build_steps_from_notes(&b->clip);
    const int filler = b->clip.note_count - 1;
    HX_ASSERT(b->clip.note_count > MAX_NOTES_PER_CLIP, "control: more notes on lane 6 than a 256-step lane holds");

    hx_clear_capture(h);
    hx_set_param(h, "t2_launch_clip", "0");
    hx_set_param(h, "transport", "play");
    for (int left = (int)(1000 * blocks_per_step()) + 20; left > 0; left -= 200) {
        int r = left < 200 ? left : 200;
        hx_render(h, r);
        collect(h, r);
    }
    hx_set_param(h, "transport", "stop");
    hx_render(h, 20);
    collect(h, 20);
    int ba[3], na = 0, nb = 0;
    for (int i = 0; i < g_n; i++) {
        if (g_on[i].pitch == tr->drum_lane_note[5] && na < 3) ba[na++] = g_on[i].block;
        else if (g_on[i].pitch == tr->drum_lane_note[5]) na++;
        if (g_on[i].pitch == tr->drum_lane_note[6]) nb++;
    }
    char m[160]; snprintf(m, sizeof m, "lane 5 played its 3 notes once each (played %d)", na);
    HX_ASSERT(na == 3, m);
    snprintf(m, sizeof m, "lane 6 played every note (%d of %d)", nb, filler + 1);
    HX_ASSERT(nb == filler + 1, m);
    const double bps = blocks_per_step();
    HX_ASSERT(ba[1] - ba[0] > 297 * bps - 3 && ba[1] - ba[0] < 297 * bps + 3, "step 300 played 297 steps after step 3");
    HX_ASSERT(ba[2] - ba[1] > 600 * bps - 3 && ba[2] - ba[1] < 600 * bps + 3, "step 900 played 600 steps after step 300");
    HX_ASSERT(a->nidx.cl == cl && !a->nidx.whole && a->nidx.nsec == CLIP_IX_SECS(1024) && a->nidx.start == cl->ix_start,
              "lane 5's own index was used, in its own block");
    HX_ASSERT(b->nidx.cl == &b->clip && !b->nidx.whole && b->nidx.start == b->clip.ix_start, "lane 6 kept its own");
    hx_destroy(h);
    printf("PASS: drum lane play (a 1,024-step lane: steps 3 / 300 / 900 on time, hundreds of notes on another, "
           "each through its own index)\n");
    return 0;
}
