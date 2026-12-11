/* tests/test_copy_grown_drum.c — Session copy, cut and clear of a drum clip
 * holding a lane grown past 256 steps (a Melodic -> Drum conversion of a long
 * clip makes one), a clip at a time and a row at a time, with Undo and Redo.
 *
 * As for a melodic clip (test_copy_grown.c) the room is asked ahead
 * (copy_prep) and made by the feeder: the destination's lanes grown as far
 * as the source's, and blocks for the Undo and Redo images of every grown
 * lane the step holds. A cut or a clear keeps the source's grown lanes
 * (emptied), so its Undo puts them back whole. Checked:
 *   - without its room a drum clip copy and a row clear are refused, nothing changed
 *   - with it: drum clip copy and cut (onto its own track and another), row
 *     copy, row cut, row clear, and a lane copied or cut onto another lane
 *     carry the lane whole (its note at step 900), a 256-step lane beside it
 *     too; Undo puts every clip back, Redo again
 *   - the song's memory refusing it: copy_ready -1, the destination given back
 *   - an Undo whose grown lane was let go since is refused whole; a lane grown
 *     since the step is cleared past what its image held */
#include "harness.h"

#define CAP 1024
#define T 2

static drum_lane_t *lane(seq8_instance_t *inst, int c, int l) {
    drum_clip_t *dc = inst->tracks[T].drum_clips[c];
    return dc && dl_owned(dc, l) ? dc->lane_p[l] : NULL;
}
/* clip c holds the source: lane 5 grown with notes at steps 3 and 900, lane 9 a note at step 1 */
static int whole(seq8_instance_t *inst, int c) {
    const drum_lane_t *a = lane(inst, c, 5), *b = lane(inst, c, 9);
    return a && b && a->clip.ext && a->clip.cap >= CAP && a->clip.length == CAP
        && a->clip.steps[3] && a->clip.steps[900] && b->clip.steps[1];
}
static int empty(seq8_instance_t *inst, int c) {
    const drum_lane_t *a = lane(inst, c, 5), *b = lane(inst, c, 9);
    return (!a || (!a->clip.steps[3] && (a->clip.cap <= 900 || !a->clip.steps[900]))) && (!b || !b->clip.steps[1]);
}

static unsigned g_seq;
static int prep(hx_t *h, const char *req) {
    char v[64], want_ok[32], want_no[32];
    snprintf(v, sizeof v, "%u %s", ++g_seq, req);
    hx_set_param(h, "copy_prep", v);
    snprintf(want_ok, sizeof want_ok, "%u 1", g_seq);
    snprintf(want_no, sizeof want_no, "%u -1", g_seq);
    for (int k = 0; k < 400; k++) {
        hx_get_param(h, "copy_ready", v, sizeof v);
        if (!strcmp(v, want_ok)) return 1;
        if (!strcmp(v, want_no)) return -1;
        hx_render(h, 1);
    }
    return 0;
}
static int need(hx_t *h, const char *req) {
    char k[64], v[16] = "";
    snprintf(k, sizeof k, "copy_need_%s", req);
    hx_get_param(h, k, v, sizeof v);
    return atoi(v);
}

int main(void) {
    hx_t *h = hx_create(NULL);
    HX_ASSERT(h, "create failed");
    seq8_instance_t *I = (seq8_instance_t *)h->inst;

    /* ---- drum track 2, clip 0: lane 5 grown to 1,024 steps, lane 9 on its grid ---- */
    hx_set_param(h, "t2_l5_note_add", "72 100 12");    /* step 3: makes track 2 a drum track, owns lane 5 */
    hx_set_param(h, "t2_l9_note_add", "24 100 12");   /* step 1 */
    HX_ASSERT(lane(I, 0, 5) && lane(I, 0, 9), "setup: lanes 5 and 9 owned");
    HX_ASSERT(lane_grow_request(I, T, 0, 5, CAP), "setup: lane 5 asked to grow");
    hx_render(h, 6);
    drum_lane_t *src = lane(I, 0, 5);
    HX_ASSERT(src->clip.ext && src->clip.cap == CAP, "setup: lane 5 grew");
    src->clip.length = CAP;
    clip_insert_note(&src->clip, 900u * src->clip.ticks_per_step, 12, I->tracks[T].drum_lane_note[5], 100);
    clip_build_steps_from_notes(&src->clip);
    HX_ASSERT(whole(I, 0), "setup: notes at steps 3 and 900 (lane 5), step 1 (lane 9)");
    hx_render(h, 6);                                     /* the drum image's Undo blocks made ahead */

    /* ---- without its room: refused, nothing changed ---- */
    HX_ASSERT(need(h, "3_0_2_0_2_4") == 1 && need(h, "4_0_0") == 1, "a grown lane's copy and clear are asked ahead");
    hx_set_param(h, "drum_clip_copy", "2 0 2 4");
    HX_ASSERT(empty(I, 4), "a drum clip copy without its room is refused");
    hx_set_param(h, "row_clear", "0");
    HX_ASSERT(whole(I, 0), "a row clear without its room is refused");

    /* ---- drum clip copy ---- */
    HX_ASSERT(prep(h, "3 0 2 0 2 4") == 1, "the copy's room is made");
    HX_ASSERT(lane(I, 4, 5) && lane(I, 4, 5)->clip.cap >= CAP && empty(I, 4), "the destination lane grown, still empty");
    hx_set_param(h, "drum_clip_copy", "2 0 2 4");
    HX_ASSERT(whole(I, 4) && whole(I, 0), "copied whole: step 900 and the 256-step lane; the source as it was");
    hx_set_param(h, "undo_restore", "1");
    HX_ASSERT(empty(I, 4) && whole(I, 0), "Undo empties the destination again");
    hx_set_param(h, "redo_restore", "1");
    HX_ASSERT(whole(I, 4), "Redo copies it again");

    /* ---- drum clip cut ---- */
    HX_ASSERT(prep(h, "3 1 2 0 2 6") == 1, "the cut's room is made");
    hx_set_param(h, "drum_clip_cut", "2 0 2 6");
    HX_ASSERT(whole(I, 6) && empty(I, 0), "cut whole: the destination holds it, the source is empty");
    HX_ASSERT(lane(I, 0, 5)->clip.ext, "...the source's lane kept its block (emptied) for the Undo");
    hx_set_param(h, "undo_restore", "1");
    HX_ASSERT(whole(I, 0) && empty(I, 6), "Undo puts the grown lane back where it was, whole");
    hx_set_param(h, "redo_restore", "1");
    HX_ASSERT(whole(I, 6) && empty(I, 0), "Redo cuts it again");
    hx_set_param(h, "undo_restore", "1");
    HX_ASSERT(whole(I, 0) && empty(I, 6), "...and Undo once more");

    /* ---- row copy, row cut ---- */
    HX_ASSERT(prep(h, "2 0 0 7") == 1, "the row copy's room is made");
    hx_set_param(h, "row_copy", "0 7");
    HX_ASSERT(whole(I, 7) && whole(I, 0), "a row copy carries the grown lane whole");
    hx_set_param(h, "undo_restore", "1");
    HX_ASSERT(empty(I, 7) && whole(I, 0), "Undo empties the row again");
    hx_set_param(h, "redo_restore", "1");
    HX_ASSERT(whole(I, 7), "Redo copies the row again");
    HX_ASSERT(prep(h, "2 1 0 9") == 1, "the row cut's room is made");
    hx_set_param(h, "row_cut", "0 9");
    HX_ASSERT(whole(I, 9) && empty(I, 0), "a row cut moves the grown lane whole");
    hx_set_param(h, "undo_restore", "1");
    HX_ASSERT(whole(I, 0) && empty(I, 9), "Undo puts the row back");
    hx_set_param(h, "redo_restore", "1");
    HX_ASSERT(whole(I, 9) && empty(I, 0), "Redo cuts the row again");
    hx_set_param(h, "undo_restore", "1");
    HX_ASSERT(whole(I, 0) && empty(I, 9), "...and Undo once more");

    /* ---- row clear ---- */
    HX_ASSERT(prep(h, "4 0 0") == 1, "the clear's room is made");
    hx_set_param(h, "row_clear", "0");
    HX_ASSERT(empty(I, 0) && lane(I, 0, 5)->clip.ext, "cleared (the grown lane kept its block, emptied)");
    hx_set_param(h, "undo_restore", "1");
    HX_ASSERT(whole(I, 0), "Undo puts the row back whole");
    hx_set_param(h, "redo_restore", "1");
    HX_ASSERT(empty(I, 0), "Redo clears it again");
    hx_set_param(h, "undo_restore", "1");
    HX_ASSERT(whole(I, 0), "...and Undo once more");

    /* ---- a cut onto another drum track, the same row (one image of both tracks) ---- */
    {
        hx_set_param(h, "t3_l5_note_add", "0 100 12");   /* track 3 a drum track: lane 5, a note at step 0 */
        drum_clip_t *d3 = I->tracks[3].drum_clips[0];
        HX_ASSERT(d3 && dl_owned(d3, 5) && d3->lane_p[5]->clip.steps[0], "control: track 3's lane 5");
        HX_ASSERT(prep(h, "3 1 2 0 3 0") == 1, "the cut's room is made");
        hx_set_param(h, "drum_clip_cut", "2 0 3 0");
        const clip_t *x = &d3->lane_p[5]->clip;
        HX_ASSERT(x->ext && x->steps[3] && x->steps[900] && !x->steps[0] && empty(I, 0),
                  "cut onto track 3: its lane holds step 900, track 2's clip is empty");
        hx_set_param(h, "undo_restore", "1");
        HX_ASSERT(whole(I, 0) && x->steps[0] && !x->steps[3] && !x->steps[900], "Undo: both tracks as they were");
        hx_set_param(h, "redo_restore", "1");
        HX_ASSERT(x->steps[900] && empty(I, 0), "Redo cuts it again");
        hx_set_param(h, "undo_restore", "1");
        HX_ASSERT(whole(I, 0), "...and Undo once more");
    }

    /* ---- a lane on its grid in the image, grown since: Undo clears past what
     *      the image held (never steps the step did not hold) ---- */
    {
        HX_ASSERT(prep(h, "4 0 0") == 1, "control: a row clear's room");
        hx_set_param(h, "row_clear", "0");
        HX_ASSERT(lane_grow_request(I, T, 0, 9, 512), "control: lane 9 asked to grow after the step");
        hx_render(h, 6);
        drum_lane_t *l9 = lane(I, 0, 9);
        HX_ASSERT(l9->clip.ext && l9->clip.cap == 512, "control: lane 9 grew");
        clip_insert_note(&l9->clip, 300u * l9->clip.ticks_per_step, 12, I->tracks[T].drum_lane_note[9], 100);
        clip_build_steps_from_notes(&l9->clip);
        HX_ASSERT(l9->clip.steps[300], "control: a note at step 300 since");
        hx_set_param(h, "undo_restore", "1");
        HX_ASSERT(whole(I, 0) && !l9->clip.steps[300], "Undo: lane 9 as the image held it, nothing past it");
    }

    /* ---- a lane onto another lane of the clip: copy, then cut ---- */
    {
        HX_ASSERT(I->tracks[T].active_clip == 0, "control: clip 0 is the active clip");
        hx_set_param(h, "t2_l5_copy_to", "7");
        HX_ASSERT(!lane(I, 0, 7) || !lane(I, 0, 7)->clip.steps[3], "a grown lane's copy without its room is refused");
        HX_ASSERT(prep(h, "5 0 2 0 5 7") == 1, "the lane copy's room is made");
        hx_set_param(h, "t2_l5_copy_to", "7");
        drum_lane_t *l7 = lane(I, 0, 7);
        HX_ASSERT(l7 && l7->clip.ext && l7->clip.steps[3] && l7->clip.steps[900] && I->tracks[T].drum_lane_note[7] != I->tracks[T].drum_lane_note[5]
                  && whole(I, 0), "lane 5 copied onto lane 7 whole, lane 7 keeping its pitch");
        hx_set_param(h, "undo_restore", "1");
        HX_ASSERT(!l7->clip.steps[3] && !l7->clip.steps[900] && whole(I, 0), "Undo empties lane 7 again");
        hx_set_param(h, "redo_restore", "1");
        HX_ASSERT(l7->clip.steps[900], "Redo copies it again");
        HX_ASSERT(prep(h, "5 1 2 0 5 8") == 1, "the lane cut's room is made");
        hx_set_param(h, "t2_l5_cut_to", "8");
        drum_lane_t *l8 = lane(I, 0, 8);
        HX_ASSERT(l8 && l8->clip.steps[3] && l8->clip.steps[900] && !src->clip.steps[3] && !src->clip.steps[900]
                  && src->clip.ext, "lane 5 cut onto lane 8 whole; lane 5 empty, its block kept");
        hx_set_param(h, "undo_restore", "1");
        HX_ASSERT(whole(I, 0) && !l8->clip.steps[900], "Undo puts lane 5 back whole");
        hx_set_param(h, "redo_restore", "1");
        HX_ASSERT(l8->clip.steps[900] && !src->clip.steps[900], "Redo cuts it again");
        hx_set_param(h, "undo_restore", "1");
        HX_ASSERT(whole(I, 0), "...and Undo once more");
    }

    /* ---- the song's memory refusing it: said, the destination given back ---- */
    {
        const size_t saved = g_cb_budget;
        g_cb_budget = __atomic_load_n(&g_cb_bytes, __ATOMIC_RELAXED) + 1;
        HX_ASSERT(prep(h, "3 0 2 0 2 11") == -1, "refused: copy_ready says -1");
        hx_set_param(h, "copy_cancel", "1");
        g_cb_budget = saved;
        hx_render(h, CB_GRACE_PASSES + 4);
        HX_ASSERT(!lane(I, 11, 5) || !lane(I, 11, 5)->clip.ext, "a refused copy kept no memory");
        hx_set_param(h, "drum_clip_copy", "2 0 2 11");
        HX_ASSERT(empty(I, 11), "...and the edit itself is refused");
    }
    /* ---- made, then not sent: given back ---- */
    HX_ASSERT(prep(h, "3 0 2 0 2 12") == 1 && lane(I, 12, 5)->clip.ext, "control: the room made, the lane grown");
    hx_set_param(h, "copy_cancel", "1");
    hx_render(h, CB_GRACE_PASSES + 4);
    HX_ASSERT(!lane(I, 12, 5) || !lane(I, 12, 5)->clip.ext, "cancelled: the destination lane back on its grid");

    /* ---- a cut whose source lane was let go since: its Undo is refused whole ---- */
    {
        HX_ASSERT(prep(h, "3 1 2 0 2 6") == 1, "control: the cut's room");
        hx_set_param(h, "drum_clip_cut", "2 0 2 6");
        HX_ASSERT(whole(I, 6) && lane(I, 0, 5)->clip.ext, "control: cut, the source lane keeping its block");
        lane_release(I, lane(I, 0, 5));                  /* let go since (a reset path) */
        HX_ASSERT(!lane(I, 0, 5)->clip.ext, "control: the source lane back on its grid");
        hx_set_param(h, "undo_restore", "1");
        HX_ASSERT(!strcmp(I->last_restore_info, "none") && whole(I, 6) && empty(I, 0),
                  "Undo refused whole: never the first 256 steps back without the rest");
    }

    hx_destroy(h);
    printf("PASS: copy grown drum (a drum lane grown to 1,024 steps: drum clip copy and cut, row copy, "
           "row cut, row clear, lane copy and cut whole once their room is made, Undo and Redo each; refused without it)\n");
    return 0;
}
