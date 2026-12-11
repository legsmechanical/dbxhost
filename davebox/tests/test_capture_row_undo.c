/* tests/test_capture_row_undo.c — Capture + a scene button is ONE Undo step.
 *
 * Capture copied the playing clips into the row track by track, one
 * clip_copy / drum_clip_copy each, and each copy opened its own Undo step:
 * Undo then put back only the last track captured, and a second Undo had
 * nothing to undo. row_capture "<row> <src 0..7>" makes the copies as one
 * edit under the row's step (undo_begin_row). Checked:
 *   - every planned track (melodic, drum, a region's copy) lands in the row;
 *     a track that names the row itself is left alone
 *   - ONE Undo restores every track's clip in the row, drum lanes included
 *   - after it there is no further clip step to undo (the row's was the only one)
 *   - a grown source: asked ahead as one (copy_need_6_...), refused without
 *     its room, nothing changed and no step taken */
#include "s8_common.h"

static int drum_hits(const seq8_instance_t *inst, int t, int c, int l) {
    const drum_clip_t *d = inst->tracks[t].drum_clips[c];
    return (d && dl_owned(d, l)) ? (int)d->lane_p[l]->clip.note_count : 0;
}

int main(void) {
    hx_t *h = hx_create(NULL);
    seq8_instance_t *inst = (seq8_instance_t *)h->inst;
    HX_NO_LEAD(h);
    s8_own_rows(h, 1);
    const int R = 1, HID = CLIP_HID0;
    char v[96];

    /* (track 0 is a drum track here, track 1 made one; 2.. melodic) */
    HX_ASSERT(inst->tracks[2].pad_mode != PAD_MODE_DRUM, "setup: track 2 melodic");
    /* track 2: clip 0 -> row 1, which held a note of its own */
    s8_note(h, 2, 0, 2, 60);
    s8_note(h, 2, R, 5, 50);
    /* track 1: clip 0 has a hit on lane 5 */
    hx_set_param(h, "t1_l5_note_add", "0 100 6");
    HX_ASSERT(inst->tracks[1].pad_mode == PAD_MODE_DRUM, "setup: track 1 a drum track");
    HX_ASSERT(drum_hits(inst, 1, 0, 5) == 1, "setup: the drum clip's hit");
    HX_ASSERT(drum_hits(inst, 1, R, 5) == 0, "setup: row 1's drum clip empty");
    /* track 3: a region's copy -> row 1 */
    s8_note(h, 3, HID, 3, 64);
    /* track 4: keeps its own row-1 clip */
    s8_note(h, 4, R, 7, 67);
    s8_note(h, 4, 0, 1, 40);

    snprintf(v, sizeof v, "%d %d 0 0 %d %d %d %d %d", R, R, HID, R, R, R, R);
    hx_set_param(h, "row_capture", v);
    HX_ASSERT(s8_has(inst, 2, R, 2, 60) && !s8_has(inst, 2, R, 5, 50), "track 2 captured into the row");
    HX_ASSERT(drum_hits(inst, 1, R, 5) == 1, "the drum track captured into the row");
    HX_ASSERT(s8_has(inst, 3, R, 3, 64), "the region's copy captured into the row");
    HX_ASSERT(s8_has(inst, 4, R, 7, 67) && !s8_has(inst, 4, R, 1, 40), "a track naming the row keeps its clip");

    hx_set_param(h, "undo_restore", "1");
    HX_ASSERT(s8_has(inst, 2, R, 5, 50) && !s8_has(inst, 2, R, 2, 60), "ONE Undo: track 2's row clip back");
    HX_ASSERT(drum_hits(inst, 1, R, 5) == 0, "ONE Undo: the drum track's row clip back");
    HX_ASSERT(!s8_has(inst, 3, R, 3, 64), "ONE Undo: track 3's row clip back");
    HX_ASSERT(s8_has(inst, 4, R, 7, 67), "...and the untouched track as it was");
    HX_ASSERT(!inst->undo_valid && !inst->drum_undo_valid, "nothing left to undo: the capture was one step");
    hx_set_param(h, "redo_restore", "1");
    HX_ASSERT(s8_has(inst, 2, R, 2, 60) && drum_hits(inst, 1, R, 5) == 1 && s8_has(inst, 3, R, 3, 64),
              "Redo puts the whole capture back");

    /* a grown source: the capture asked ahead as one, refused without its room */
    {
        clip_t *g = &inst->tracks[5].clips[0];
        HX_ASSERT(clip_grow(g, 1024), "setup: track 5's clip 0 grown");
        g->length = 1024;
        clip_insert_note(g, 900u * g->ticks_per_step, 12, 64, 100);
        clip_build_steps_from_notes(g);
        hx_get_param(h, "copy_need_6_0_2_2_2_0_2_2_0_2_2", v, sizeof v);
        HX_ASSERT(!strcmp(v, "1"), "a grown clip's capture is asked ahead");
        hx_get_param(h, "copy_need_6_0_2_2_2_0_2_2_2_2_2", v, sizeof v);
        HX_ASSERT(!strcmp(v, "0"), "...one the grown clip is not in is not (each track's source read)");
        s8_note(h, 2, 2, 4, 61);
        s8_note(h, 2, 0, 6, 62);
        inst->undo_valid = 0;
        hx_set_param(h, "row_capture", "2 2 2 0 2 2 0 2 2");
        HX_ASSERT(inst->tracks[5].clips[2].length != 1024 && s8_has(inst, 2, 2, 4, 61),
                  "without its room: refused, no track copied");
        HX_ASSERT(!inst->undo_valid, "...and no Undo step taken");
        hx_set_param(h, "copy_prep", "9 6 0 2 2 2 0 2 2 0 2 2");
        for (int i = 0; i < 400; i++) {
            hx_get_param(h, "copy_ready", v, sizeof v);
            if (!strcmp(v, "9 1")) break;
            hx_render(h, 1);
        }
        HX_ASSERT(!strcmp(v, "9 1"), "its room is made");
        /* another capture into the row meanwhile: the asked one's prep is not taken for it */
        s8_note(h, 6, 0, 2, 66);
        hx_set_param(h, "row_capture", "2 2 2 2 2 2 2 0 2");   /* the same row, other clips */
        HX_ASSERT(s8_has(inst, 6, 2, 2, 66), "setup: the other capture ran");
        HX_ASSERT(inst->cp.busy, "...and left the asked capture's prep in place");
        /* a single copy's own Undo slot (0) let go: not the capture's to need,
         * since its copies take no step of their own (internal: poked) */
        const uint32_t ub0 = inst->ub_cap[0][0], ub1 = inst->ub_cap[1][0];
        inst->ub_cap[0][0] = inst->ub_cap[1][0] = 0;
        hx_set_param(h, "row_capture", "2 2 2 0 2 2 0 2 2");
        inst->ub_cap[0][0] = ub0; inst->ub_cap[1][0] = ub1;
        HX_ASSERT(inst->tracks[5].clips[2].length == 1024 && s8_has(inst, 5, 2, 900, 64), "with its room: the grown clip copied whole");
        HX_ASSERT(s8_has(inst, 2, 2, 6, 62), "...and the other track with it");
        hx_set_param(h, "undo_restore", "1");
        HX_ASSERT(s8_has(inst, 2, 2, 4, 61) && !s8_has(inst, 5, 2, 900, 64), "ONE Undo puts the row back, the grown copy too");
    }

    /* a grown drum lane: the capture's room covers it; no copy refused for its own step's */
    {
        seq8_track_t *tr = &inst->tracks[1];
        HX_ASSERT(lane_grow_request(inst, 1, 0, 5, 1024), "setup: track 1's lane 5 asked to grow");
        hx_render(h, 6);
        drum_lane_t *dl = tr->drum_clips[0]->lane_p[5];
        HX_ASSERT(dl->clip.ext && dl->clip.cap == 1024, "setup: lane 5 grew");
        dl->clip.length = 1024;
        clip_insert_note(&dl->clip, 900u * dl->clip.ticks_per_step, 12, tr->drum_lane_note[5], 100);
        clip_build_steps_from_notes(&dl->clip);
        s8_note(h, 2, 0, 9, 69);
        hx_set_param(h, "copy_prep", "11 6 0 3 3 0 0 3 3 3 3 3");
        for (int i = 0; i < 400; i++) {
            hx_get_param(h, "copy_ready", v, sizeof v);
            if (!strcmp(v, "11 1")) break;
            hx_render(h, 1);
        }
        HX_ASSERT(!strcmp(v, "11 1"), "the grown lane's room is made");
        /* a drum clip copy's own Undo image let go: not the capture's to need (internal: poked) */
        uint32_t dub[2][DRUM_LANES];
        memcpy(dub, inst->dub_cap, sizeof dub);
        memset(inst->dub_cap, 0, sizeof inst->dub_cap);
        hx_set_param(h, "row_capture", "3 3 0 0 3 3 3 3 3");
        memcpy(inst->dub_cap, dub, sizeof dub);
        const drum_clip_t *d3 = tr->drum_clips[3];
        HX_ASSERT(d3 && dl_owned(d3, 5) && d3->lane_p[5]->clip.ext && d3->lane_p[5]->clip.note_count == 2,
                  "the grown drum lane captured whole");
        HX_ASSERT(s8_has(inst, 2, 3, 9, 69), "...with the melodic track");
        HX_ASSERT(!inst->undo_locked, "the capture leaves Undo open for the next edit");
        HX_ASSERT(!inst->cp.inside, "...and the next copy's own room checked");
        hx_set_param(h, "undo_restore", "1");
        HX_ASSERT(drum_hits(inst, 1, 3, 5) == 0 && !s8_has(inst, 2, 3, 9, 69), "ONE Undo puts both back");
    }

    hx_destroy(h);
    printf("PASS: capture row undo (row_capture copies every planned track as one Undo step; a grown one asked ahead as one)\n");
    return 0;
}
