/* tests/test_convert_with_hidden_rows.c — converting a track converts the rows
 * the song owns too, and is honest about undo. */
#include "s8_common.h"

int main(void) {
    hx_t *h = hx_create(NULL);
    seq8_instance_t *inst = (seq8_instance_t *)h->inst;
    HX_NO_LEAD(h);
    s8_own_rows(h, 2);
    const int C = CLIP_HID0 + 1;
    s8_note(h, 3, C, 4, 60);
    HX_ASSERT(s8_has(inst, 3, C, 4, 60), "setup");

    /* only the hidden row has notes: the track is not "empty" */
    HX_ASSERT(!track_is_empty(inst, &inst->tracks[3]), "a track with hidden notes read as empty");

    hx_set_param(h, "t3_convert_to_drum", "1");
    HX_ASSERT(inst->tracks[3].pad_mode == PAD_MODE_DRUM, "converted");
    HX_ASSERT(inst->tracks[3].drum_clips[C], "the owned row has a drum clip");
    { int found = 0;
      for (int l = 0; l < DRUM_LANES; l++) {
          const clip_t *lc = &dl_r(inst->tracks[3].drum_clips[C], l)->clip;
          for (int i = 0; i < lc->note_count; i++) if (lc->notes[i].active) found++;
      }
      HX_ASSERT(found == 1, "the hidden row's note did not convert"); }
    /* a row nobody owns got no drum clip */
    HX_ASSERT(!inst->tracks[3].drum_clips[CLIP_HID0 + 30], "a row nobody owns was allocated");

    /* and back */
    hx_set_param(h, "t3_convert_to_melodic", "1");
    HX_ASSERT(inst->tracks[3].pad_mode != PAD_MODE_DRUM, "back");
    { int n = 0; const clip_t *cl = &inst->tracks[3].clips[C];
      for (int i = 0; i < cl->note_count; i++) if (cl->notes[i].active) n++;
      HX_ASSERT(n == 1, "the hidden note did not come back"); }

    /* to Audio with Undo: the step covers only Session rows, so it is refused */
    s8_note(h, 6, C, 2, 61);
    hx_set_param(h, "t6_convert_to_audio", "u");
    HX_ASSERT(inst->tracks[6].pad_mode == PAD_MODE_AUDIO, "converted to Audio");
    HX_ASSERT(!inst->undo_valid && inst->flat_state != 1, "an Undo that would leave hidden rows converted");

    hx_destroy(h);
    /* control: without hidden rows the same conversion is undoable */
    { hx_t *k = hx_create(NULL);
      seq8_instance_t *in2 = (seq8_instance_t *)k->inst;
      s8_note(k, 6, 1, 2, 61);
      hx_set_param(k, "t6_convert_to_audio", "u");
      HX_ASSERT(in2->undo_valid && in2->flat_state == 1, "control: undoable with no hidden rows");
      hx_destroy(k); }

    printf("PASS: conversion covers the song's rows\n");
    return 0;
}
