/* tests/test_undo_checkpoint_clips.c - undo_checkpoint_clips "<t> <c> ...":
 * several tracks' clips as ONE undo step, for a knob that writes automation
 * on more than one track. Checked:
 *   - two tracks' lanes cleared after one checkpoint: one Undo brings both
 *     back, one Redo clears both again
 *   - a track the step did not name keeps what was written to it since
 *   - the step names its clips to the UI (last_restore)
 *   - CONTROL: two tN_cC_undo_checkpoint in a row hold only the second clip
 *   - a repeated pair is taken once, an impossible or broken one is skipped */
#include "harness.h"

static int points(seq8_instance_t *inst, int t, int c, const char *tgt) {
    for (int i = 0; i < PA_MAX_ENTRIES; i++) {
        const pa_entry_t *e = &inst->pa_entries[i];
        if (e->used && e->track == t && e->clip == c && !strcmp(inst->pa_targets[e->target], tgt)) return e->count;
    }
    return 0;
}

int main(void) {
    hx_t *h = hx_create(NULL);
    HX_ASSERT(h, "create failed");
    seq8_instance_t *inst = (seq8_instance_t *)h->inst;
    hx_set_param(h, "t1_pa_set", "0 1:synth:cutoff 0 100");
    hx_set_param(h, "t1_pa_set", "0 1:synth:cutoff 96 200");
    hx_set_param(h, "t4_pa_set", "2 4:synth:cutoff 0 300");
    HX_ASSERT(points(inst, 1, 0, "1:synth:cutoff") == 2 && points(inst, 4, 2, "4:synth:cutoff") == 1, "setup: two lanes");

    /* CONTROL: one checkpoint each - the second replaces the first */
    hx_set_param(h, "t1_c0_undo_checkpoint", "1");
    hx_set_param(h, "t1_pa_clear_key", "0 1:synth:cutoff");
    hx_set_param(h, "t4_c2_undo_checkpoint", "1");
    hx_set_param(h, "t4_pa_clear_key", "2 4:synth:cutoff");
    hx_set_param(h, "undo_restore", "1");
    HX_ASSERT(points(inst, 4, 2, "4:synth:cutoff") == 1 && points(inst, 1, 0, "1:synth:cutoff") == 0,
              "control: single checkpoints should hold only the last clip");

    hx_set_param(h, "t1_pa_set", "0 1:synth:cutoff 0 100");
    hx_set_param(h, "t1_pa_set", "0 1:synth:cutoff 96 200");
    hx_set_param(h, "undo_checkpoint_clips", "1 0 4 2");
    HX_ASSERT(inst->undo_clip_count == 2, "the step does not hold two clips");
    hx_set_param(h, "t1_pa_clear_key", "0 1:synth:cutoff");
    hx_set_param(h, "t4_pa_clear_key", "2 4:synth:cutoff");
    hx_set_param(h, "t6_pa_set", "0 6:synth:cutoff 0 50");
    hx_set_param(h, "undo_restore", "1");
    HX_ASSERT(points(inst, 1, 0, "1:synth:cutoff") == 2, "Undo left track 2's lane cleared");
    HX_ASSERT(points(inst, 4, 2, "4:synth:cutoff") == 1, "Undo left track 5's lane cleared");
    HX_ASSERT(points(inst, 6, 0, "6:synth:cutoff") == 1, "Undo touched a track the step did not name");
    HX_ASSERT(!strcmp(inst->last_restore_info, "m 1 0 4 2"), "the UI is not told which clips came back");
    hx_set_param(h, "redo_restore", "1");
    HX_ASSERT(points(inst, 1, 0, "1:synth:cutoff") == 0 && points(inst, 4, 2, "4:synth:cutoff") == 0, "Redo did not clear both");

    hx_set_param(h, "undo_checkpoint_clips", "1 0 1 0 9 0 2 999 3 1");
    HX_ASSERT(inst->undo_clip_count == 2 && inst->undo_clip_tracks[1] == 3 && inst->undo_clip_indices[1] == 1,
              "repeats and impossible pairs are not skipped");
    hx_set_param(h, "undo_checkpoint_clips", "x");
    HX_ASSERT(inst->undo_clip_count == 2, "a broken value replaced the step");
    printf("PASS: undo_checkpoint_clips - several tracks' clips are ONE undo step\n");
    hx_destroy(h);
    return 0;
}
