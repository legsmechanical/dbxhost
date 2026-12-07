/* tests/test_undo_long_lane_own.c — a step whose automation snapshot missed a
 * long lane brings its notes back alone unless THAT clip's automation changed.
 *
 * A lane past 512 points goes into an Undo step on a block the feeder makes;
 * with none ready the step holds the notes only, and Undo may bring them back
 * alone while the lane is still as it was. That used to be judged by the
 * whole automation store's write counter, so any write anywhere — another
 * track's lane, a lane growing in the background — refused the step whole.
 * Checked:
 *   - a step that missed the lane: another track's automation written since,
 *     a third track's lane grown since — Undo brings the notes back, the long
 *     lane untouched
 *   - the same, its own lane written since: refused whole (nothing changes)
 *   - the same, its own lane written and put back exactly: allowed
 *   - Redo, likewise judged by its own clip
 *   - the drum clip step (a drum track's), likewise
 *   - control: a step that held the lane whole is not affected */
#include "harness.h"

static const pa_entry_t *find(seq8_instance_t *inst, int t, int c, const char *tgt) {
    for (int i = 0; i < PA_MAX_ENTRIES; i++) {
        const pa_entry_t *e = &inst->pa_entries[i];
        if (e->used && e->track == t && e->clip == c && !strcmp(inst->pa_targets[e->target], tgt)) return e;
    }
    return NULL;
}
static int val_at(const pa_entry_t *e, uint32_t t) {
    int v = -1;
    for (int i = 0; e && i < e->count; i++) if (e->points[i].tick == t) v = e->points[i].val;
    return v;
}
/* track t, clip 0: a lane of n points on target tgt (each cc belongs to one
 * track), the feeder run between batches */
static void long_lane(hx_t *h, int t, int n, const char *tgt) {
    char k[32], kv[64];
    snprintf(k, sizeof k, "t%d_pa_set", t);
    for (int i = 0; i < n; i++) {
        snprintf(kv, sizeof kv, "0 %s %d %d", tgt, i * 24, (i * 37) % 16000);
        hx_set_param(h, k, kv);
        if (i % 64 == 63) hx_render(h, 1);
    }
    hx_render(h, 4);
}
/* the next Undo step's long lanes find no block (as when the feeder has not
 * made one yet) */
static void miss(seq8_instance_t *inst, int on) { __atomic_store_n(&inst->lub_drop, on, __ATOMIC_RELEASE); }

int main(void) {
    hx_t *h = hx_create(NULL);
    HX_ASSERT(h, "create failed");
    seq8_instance_t *inst = (seq8_instance_t *)h->inst;
    char v[64];
    clip_t *cl = &inst->tracks[1].clips[0];
    HX_ASSERT(clip_grow(cl, 16384), "setup: a long clip");
    hx_set_param(h, "t1_c0_length", "16384");
    long_lane(h, 1, 3000, "cc:9");
    const pa_entry_t *e = find(inst, 1, 0, "cc:9");
    HX_ASSERT(e && e->count == 3000 && e->pblk, "setup: a 3,000-point lane on its own block");
    HX_ASSERT(clip_grow(&inst->tracks[3].clips[0], 16384), "setup: track 3 long too");
    hx_set_param(h, "t3_c0_length", "16384");

    /* ---- another track written since, a third's lane grown since: allowed ---- */
    hx_set_param(h, "t1_c0_step_8_toggle", "60 100");
    miss(inst, 1);
    hx_set_param(h, "t1_c0_step_8_clear", "1");      /* undoable; touches no automation */
    miss(inst, 0);
    HX_ASSERT(!cl->steps[8] && inst->undo_valid && inst->undo_pa_partial[0] && inst->undo_pa_long, "setup: the step missed the long lane");
    hx_set_param(h, "t2_pa_set", "0 cc:10 24 5");          /* another track's automation */
    long_lane(h, 3, 600, "cc:11");                                 /* a lane growing in the background */
    HX_ASSERT(find(inst, 3, 0, "cc:11") && find(inst, 3, 0, "cc:11")->pblk, "setup: track 3's lane grew onto a block");
    hx_set_param(h, "undo_restore", "1");
    e = find(inst, 1, 0, "cc:9");
    HX_ASSERT(cl->steps[8], "Undo brings the notes back though other tracks' automation was written (it refused whole)");
    HX_ASSERT(e && e->count == 3000 && val_at(e, 24) == 37, "...and the long lane is untouched");

    /* ---- Redo, judged by its own clip: track 2 written again, allowed ---- */
    hx_set_param(h, "t2_pa_set", "0 cc:10 48 6");
    miss(inst, 0);
    hx_set_param(h, "redo_restore", "1");
    HX_ASSERT(!cl->steps[8], "Redo after another track's write: cleared again");

    /* ---- its own lane written since: refused whole ---- */
    hx_set_param(h, "t1_c0_step_9_toggle", "62 100");
    miss(inst, 1);
    hx_set_param(h, "t1_c0_step_9_clear", "1");      /* undoable; touches no automation */
    miss(inst, 0);
    HX_ASSERT(!cl->steps[9] && inst->undo_pa_long, "setup: a second step missed the lane");
    hx_set_param(h, "t1_pa_set", "0 cc:9 24 1");          /* this clip's own lane changes */
    hx_set_param(h, "undo_restore", "1");
    snprintf(v, sizeof v, "%s", inst->last_restore_info);
    HX_ASSERT(!cl->steps[9] && !strcmp(v, "none"), "its own lane written since: refused whole");
    HX_ASSERT(val_at(find(inst, 1, 0, "cc:9"), 24) == 1, "...the lane as written");

    /* ---- written and put back exactly: the lane is as it was, allowed ---- */
    hx_set_param(h, "t1_c0_step_10_toggle", "62 100");
    miss(inst, 1);
    hx_set_param(h, "t1_c0_step_10_clear", "1");      /* undoable; touches no automation */
    miss(inst, 0);
    hx_set_param(h, "t1_pa_set", "0 cc:9 24 2");
    hx_set_param(h, "t1_pa_set", "0 cc:9 24 1");          /* back to what it was */
    hx_set_param(h, "undo_restore", "1");
    HX_ASSERT(cl->steps[10], "its own lane changed and put back exactly: allowed");

    /* ---- the drum clip step: another track written since, allowed; its own,
     *      refused ---- */
    {
        hx_set_param(h, "t0_l5_note_add", "72 100 12");
        HX_ASSERT(inst->tracks[0].pad_mode == PAD_MODE_DRUM && inst->tracks[0].drum_clips[0], "setup: track 0 is a drum track");
        long_lane(h, 0, 3000, "cc:12");
        HX_ASSERT(find(inst, 0, 0, "cc:12") && find(inst, 0, 0, "cc:12")->count == 3000, "setup: the drum clip's long lane");
        miss(inst, 1);
        undo_begin_drum_clip(inst, 0, 0);
        miss(inst, 0);
        HX_ASSERT(inst->drum_undo_valid && inst->drum_undo_pa_partial && inst->dundo_pa_long, "setup: the drum step missed the lane");
        hx_set_param(h, "t2_pa_set", "0 cc:10 72 7");
        hx_set_param(h, "undo_restore", "1");
        snprintf(v, sizeof v, "%s", inst->last_restore_info);
        HX_ASSERT(!strcmp(v, "d 0 0"), "drum step: another track written since, allowed");

        miss(inst, 1);
        undo_begin_drum_clip(inst, 0, 0);
        miss(inst, 0);
        hx_set_param(h, "t0_pa_set", "0 cc:12 24 3");
        hx_set_param(h, "undo_restore", "1");
        snprintf(v, sizeof v, "%s", inst->last_restore_info);
        HX_ASSERT(!strcmp(v, "none"), "drum step: its own lane written since, refused whole");
    }

    /* ---- control: a step that held the lane whole ---- */
    hx_set_param(h, "t1_c0_step_11_toggle", "62 100");
    hx_set_param(h, "t1_c0_step_11_clear", "1");
    HX_ASSERT(!inst->undo_pa_partial[0] && !inst->undo_pa_long, "control: the lane in the step whole");
    hx_set_param(h, "t1_pa_set", "0 cc:9 24 4");
    hx_set_param(h, "undo_restore", "1");
    HX_ASSERT(cl->steps[11] && val_at(find(inst, 1, 0, "cc:9"), 24) == 1, "control: Undo puts notes and lane back");

    /* ---- a Redo step that missed the lane: another track written since,
     *      allowed; its own lane written since, refused ---- */
    hx_set_param(h, "t1_c0_step_12_toggle", "62 100");
    hx_set_param(h, "t1_c0_step_12_clear", "1");
    miss(inst, 1);
    hx_set_param(h, "undo_restore", "1");                 /* the Redo step taken now misses */
    miss(inst, 0);
    HX_ASSERT(cl->steps[12] && inst->redo_pa_long, "setup: the Redo step missed the lane");
    hx_set_param(h, "t2_pa_set", "0 cc:10 96 8");
    hx_set_param(h, "redo_restore", "1");
    HX_ASSERT(!cl->steps[12], "Redo that missed, another track written since: allowed");
    miss(inst, 1);
    hx_set_param(h, "undo_restore", "1");
    miss(inst, 0);
    HX_ASSERT(cl->steps[12] && inst->redo_pa_long, "setup: the Redo step missed again");
    hx_set_param(h, "t1_pa_set", "0 cc:9 24 5");
    hx_set_param(h, "redo_restore", "1");
    HX_ASSERT(cl->steps[12] && !strcmp(inst->last_restore_info, "none"), "Redo that missed, its own lane written since: refused whole");

    hx_destroy(h);
    printf("PASS: undo long lane own (a step that missed a long lane: other tracks' writes and growths allow its notes back; "
           "its own lane's change refuses it, put back exactly allows it; Redo and the drum step likewise; a whole step unaffected)\n");
    return 0;
}
