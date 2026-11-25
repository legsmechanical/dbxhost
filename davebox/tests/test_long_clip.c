/* tests/test_long_clip.c — a clip grown past 256 steps.
 *
 * A song region can be longer than a Session clip: clip_grow gives a clip an
 * outside block of `cap` steps (and 512 notes per 256 steps). This grows one
 * to 4,096 steps (256 bars) and checks what the engine must do with it:
 *   - what it held before growing is still there, at the same steps
 *   - its loop can run the whole length, and a step past 256 edits by key
 *   - notes far past bar 16 play, once each, on time
 *   - it holds more than 512 notes, and they all play
 *   - the note index is in use (sections of 256 steps), not a whole scan
 *   - a transform of a window over 256 steps refuses (not yet); one of a
 *     short window past step 256 works
 *   - a copy into a 256-step clip refuses; into a grown one it is exact
 *   - Undo and Redo hold it whole (once the feeder has its Undo block ready)
 *   - giving the block back returns it to its own 256 steps */
#include "harness.h"

#define BPM 240
/* blocks per step at BPM: a 1/16 is 60/BPM/4 s */
static double blocks_per_step(void) { return 60.0 / BPM / 4.0 * 44100.0 / 128.0; }

typedef struct { int block; uint8_t pitch; } on_t;
static on_t g_on[4096];
static int g_n, g_base;
/* append this capture's note-ons, then empty it: a long run overflows it.
 * The capture counts blocks from its last clear: g_base is where that was. */
static void collect(hx_t *h, int rendered) {
    for (int i = 0; i < hx_stub_event_count() && g_n < 4096; i++) {
        const hx_midi_event *e = hx_stub_event(i);
        if (e->kind != HX_MIDI_INJECT) continue;
        if ((e->bytes[1] & 0xF0) == 0x90 && e->bytes[3] > 0) {
            g_on[g_n].block = g_base + e->block; g_on[g_n].pitch = e->bytes[2]; g_n++;
        }
    }
    hx_clear_capture(h);
    g_base += rendered;
}
static int count(int n, int lo, int hi) {
    int k = 0;
    for (int i = 0; i < n; i++) if (g_on[i].pitch >= lo && g_on[i].pitch <= hi) k++;
    return k;
}
static int first_block(int n, int pitch) {
    for (int i = 0; i < n; i++) if (g_on[i].pitch == pitch) return g_on[i].block;
    return -1;
}

static clip_t g_small, g_big;          /* static: a clip is ~16 KB */

int main(void) {
    hx_t *h = hx_create(NULL);
    HX_ASSERT(h, "create failed");
    seq8_instance_t *inst = (seq8_instance_t *)h->inst;
    seq8_track_t *tr = &inst->tracks[1];
    clip_t *cl = &tr->clips[0];
    hx_set_param(h, "bpm", "240");
    hx_set_bpm(h, (float)BPM);
    hx_set_param(h, "t1_c0_step_5_toggle", "60 100");
    const uint32_t tps = cl->ticks_per_step;
    HX_ASSERT(cl->cap == SEQ_STEPS && !cl->ext && clip_bound_ok(cl), "control: a fresh clip is 256 steps, on its grid");

    undo_begin_single(inst, 1, 0);       /* a 256-step snapshot: step 5 on */
    HX_ASSERT(inst->undo_valid && inst->undo_clips[0].steps[5], "control: the snapshot holds step 5");

    /* ---- grow ---- */
    HX_ASSERT(clip_grow(cl, 4096), "grew to 4,096 steps");
    HX_ASSERT(cl->ext && cl->cap == 4096 && cl->note_cap == 512 * 16 && clip_bound_ok(cl),
              "an outside block of 4,096 steps and 8,192 notes, the arrays on it");
    HX_ASSERT(cl->steps[5] && cl->step_notes[5][0] == 60 && cl->note_count == 1 && cl->notes[0].tick == 5 * tps,
              "what it held is still there");
    HX_ASSERT(!cl->steps[300] && cl->step_vel[3000] == SEQ_VEL && cl->step_gate[4095] == GATE_TICKS,
              "the new steps are empty steps");
    HX_ASSERT(!clip_grow(cl, 4100) && !clip_grow(cl, CLIP_CAP_MAX + SEQ_STEPS) && cl->cap == 4096,
              "a size that is not whole 256-step blocks, or past the most, is refused");

    /* ---- the loop and a step past 256, by key ---- */
    hx_set_param(h, "t1_c0_length", "4096");
    HX_ASSERT(cl->length == 4096, "its loop runs all 4,096 steps");
    hx_set_param(h, "t1_c0_step_3000_toggle", "64 100");
    HX_ASSERT(cl->steps[3000] && cl->step_notes[3000][0] == 64, "step 3,000 edits by its key");
    {
        int found = 0;
        for (int i = 0; i < cl->note_count; i++)
            if (cl->notes[i].active && cl->notes[i].pitch == 64 && cl->notes[i].tick == 3000 * tps) found = 1;
        HX_ASSERT(found, "...and its note is in the list at step 3,000");
    }
    char b[32];
    HX_ASSERT(hx_get_param(h, "t1_c0_step_3000", b, sizeof b) > 0, "step 3,000 reads back");

    /* ---- more than 512 notes ---- */
    for (int s = 8; s < 4000; s += 4)                   /* 998 notes, pitches 70..77 */
        if (s != 3000) clip_insert_note(cl, (uint32_t)s * tps, 6, (uint8_t)(70 + (s / 4) % 8), 90);
    clip_build_steps_from_notes(cl);
    const int filler = cl->note_count - 2;
    HX_ASSERT(cl->note_count > MAX_NOTES_PER_CLIP, "it holds more than 512 notes");

    /* ---- play 4,000 steps ---- */
    hx_clear_capture(h);
    hx_set_param(h, "t1_launch_clip", "0");
    hx_set_param(h, "transport", "play");
    for (int left = (int)(4000 * blocks_per_step()) + 20; left > 0; left -= 200) {
        int r = left < 200 ? left : 200;
        hx_render(h, r);
        collect(h, r);
    }
    hx_set_param(h, "transport", "stop");
    hx_render(h, 20);
    collect(h, 20);
    int n = g_n;
    if (getenv("LC_DUMP")) printf("ons=%d p60=%d p64=%d filler=%d/%d first60=%d first64=%d\n", n, count(n,60,60), count(n,64,64), count(n,70,77), filler, first_block(n,60), first_block(n,64));
    HX_ASSERT(count(n, 60, 60) == 1 && count(n, 64, 64) == 1, "steps 5 and 3,000 played once each");
    HX_ASSERT(count(n, 70, 77) == filler, "every filler note played: more than 512 of them");
    {
        int b5 = first_block(n, 60), b3000 = first_block(n, 64);
        double want = 2995 * blocks_per_step();
        HX_ASSERT(b5 >= 0 && b3000 >= 0 && b3000 - b5 > want - 3 && b3000 - b5 < want + 3,
                  "step 3,000 played 2,995 steps after step 5");
    }
    HX_ASSERT(tr->nidx.cl == cl && !tr->nidx.whole && tr->nidx.nsec == CLIP_IX_SECS(4096) && tr->nidx.start == cl->ix_start,
              "the index was used: a section per 256 steps (or per bar, in tests), in the clip's own block");

    /* ---- transforms ---- */
    clip_copy(&g_big, cl);                               /* g_big is on its grid: refused */
    HX_ASSERT(!g_big.ext, "control: a copy into a 256-step clip is refused, nothing changed");
    HX_ASSERT(clip_grow(&g_big, 4096), "a second grown clip");
    HX_ASSERT(clip_copy(&g_big, cl) && clip_same(&g_big, cl) && clip_bound_ok(&g_big) && g_big.notes != cl->notes,
              "a copy into a grown clip is exact and keeps its own storage");
    clip_rotate_window(cl, 1);
    HX_ASSERT(clip_same(&g_big, cl), "rotating a 4,096-step window refuses (past 256: not yet)");
    cl->loop_start = 3000; cl->length = 16;
    clip_rotate_window(cl, 1);
    HX_ASSERT(cl->steps[3001] && cl->step_notes[3001][0] == 64 && !cl->steps[3000],
              "a 16-step window at step 3,000 rotates");
    cl->loop_start = 0; cl->length = 4096;

    /* ---- copies and undo ---- */
    clip_init(&g_small);
    HX_ASSERT(!clip_copy(&g_small, cl), "a grown clip will not copy into a 256-step one");
    hx_set_param(h, "t1_c0_step_100_toggle", "50 100");
    hx_set_param(h, "t1_c0_step_5_toggle", "60 100");    /* step 5 off */
    HX_ASSERT(cl->steps[100] && !cl->steps[5], "control: the edits landed");
    hx_render(h, 1);                     /* the feeder readies the Undo blocks */
    hx_set_param(h, "t1_c0_clear", "1"); /* an Undo step: the grown clip is snapshot whole */
    HX_ASSERT(inst->undo_valid && inst->undo_clips[0].ext && inst->undo_clips[0].cap == 4096
              && !cl->steps[100] && !cl->steps[3001], "control: cleared, and Undo holds the grown clip");
    hx_set_param(h, "undo_restore", "1");
    HX_ASSERT(cl->ext && cl->cap == 4096 && cl->steps[100] && !cl->steps[5] && cl->steps[3001]
              && cl->step_notes[3001][0] == 64, "Undo brought the whole grown clip back, step 3,001 too");
    hx_set_param(h, "redo_restore", "1");
    HX_ASSERT(cl->ext && !cl->steps[100] && !cl->steps[3001], "...and Redo clears it again");
    hx_set_param(h, "undo_restore", "1");
    HX_ASSERT(cl->steps[100] && cl->steps[3001], "...and Undo once more");

    /* ---- give the block back ---- */
    clip_release_ext(cl);
    HX_ASSERT(!cl->ext && cl->cap == SEQ_STEPS && clip_bound_ok(cl) && cl->steps[100]
              && cl->note_count <= MAX_NOTES_PER_CLIP && cl->length <= SEQ_STEPS,
              "given back, it is its own 256 steps again");
    clip_release_ext(&g_big);

    hx_destroy(h);
    printf("PASS: long clip (grown to 4,096 steps: kept its content, edits past 256 by key, plays "
           "notes past bar 16 on time, holds and plays more than 512 notes, index in use; long "
           "transforms refuse, copies refuse or are exact, Undo and Redo restore it whole; given back)\n");
    return 0;
}
