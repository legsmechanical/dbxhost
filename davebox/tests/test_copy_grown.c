/* tests/test_copy_grown.c — Session copy and cut of a clip grown past 256
 * steps (a Drum -> Melodic conversion makes one), a clip at a time and a row
 * at a time, with Undo and Redo.
 *
 * The SPI thread never allocates, so the room such an edit needs — the
 * destination grown as far as the source, an Undo and a Redo block for every
 * slot of the step that holds a grown clip — is asked ahead (copy_prep) and
 * made by the feeder; copy_ready says when it is in. Checked:
 *   - an edit of 256-step clips needs nothing asked (copy_need 0)
 *   - a cut onto a clip already grown still waits for its Undo slot's room
 *   - a grown clip's copy sent without its room is refused, nothing changed
 *   - with its room: copy, cut, row copy and row cut carry every note and step
 *     (and a row clear clears them all)
 *     past bar 16 and past 512 notes; Undo puts every clip back, Redo again
 *   - the song's memory refusing it: copy_ready -1, the destination given back */
#include "harness.h"

#define CAP 1024

static int notes_with(const clip_t *cl, uint8_t pitch, uint32_t tick) {
    int n = 0;
    for (int i = 0; i < cl->note_count; i++)
        if (cl->notes[i].active && cl->notes[i].pitch == pitch && cl->notes[i].tick == tick) n++;
    return n;
}
static int g_src_notes;
static uint32_t g_tps;
/* holds the grown source's content: note 60 at step 5, 64 at step 900, all the filler */
static int whole(const clip_t *cl) {
    return cl->note_count == g_src_notes && notes_with(cl, 60, 5 * g_tps) == 1
        && notes_with(cl, 64, 900 * g_tps) == 1 && cl->steps[900] && cl->length == CAP;
}
static int empty(const clip_t *cl) { return cl->note_count == 0 && !cl->steps[5] && !cl->steps[900]; }

static unsigned g_seq;
/* ask ahead, then wait for the answer: 1 ready, -1 refused, 0 never answered */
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
    clip_t *src = &I->tracks[1].clips[0];
    g_tps = src->ticks_per_step;

    /* ---- a 1,024-step clip holding more than 512 notes ---- */
    HX_ASSERT(clip_grow(src, CAP), "a grown clip");
    hx_set_param(h, "t1_c0_length", "1024");
    hx_set_param(h, "t1_c0_step_5_toggle", "60 100");
    hx_set_param(h, "t1_c0_step_900_toggle", "64 100");
    for (int s = 8; s < 1000; s += 1)
        if (s != 900) clip_insert_note(src, (uint32_t)s * g_tps, 6, (uint8_t)(70 + s % 8), 90);
    clip_build_steps_from_notes(src);
    g_src_notes = src->note_count;
    HX_ASSERT(g_src_notes > MAX_NOTES_PER_CLIP && whole(src), "setup: 1,024 steps, more than 512 notes");
    hx_render(h, 4);

    /* ---- 256-step clips need nothing asked ---- */
    hx_set_param(h, "t4_c1_step_3_toggle", "50 100");
    HX_ASSERT(need(h, "1_0_4_1_5_2") == 0 && need(h, "2_0_9_10") == 0, "a 256-step copy needs nothing made first");
    hx_set_param(h, "clip_copy", "4 1 5 2");
    HX_ASSERT(I->tracks[5].clips[2].steps[3], "control: a 256-step copy goes straight through");
    HX_ASSERT(need(h, "1_0_1_0_2_3") == 1 && need(h, "2_1_0_7") == 1, "a grown clip's copy is asked ahead");

    /* ---- a cut onto a clip already grown waits for its Undo room ---- */
    {
        clip_t *g = &I->tracks[2].clips[6];
        HX_ASSERT(clip_grow(g, CAP), "setup: a grown, empty destination");
        hx_render(h, CB_GRACE_PASSES + 4);
        I->lane_pump_inline = 0;                             /* the feeder held off, as a slow one */
        char v[32];
        hx_set_param(h, "copy_prep", "900 1 1 1 0 2 6");
        hx_render(h, 4);
        hx_get_param(h, "copy_ready", v, sizeof v);
        HX_ASSERT(!strcmp(v, "900 0"), "the destination grown already, the Undo slot for it not: waiting");
        I->lane_pump_inline = 1;
        for (int k = 0; k < 40 && strcmp(v, "900 1"); k++) { hx_render(h, 1); hx_get_param(h, "copy_ready", v, sizeof v); }
        HX_ASSERT(!strcmp(v, "900 1"), "ready once the feeder made it");
        hx_set_param(h, "clip_cut", "1 0 2 6");
        HX_ASSERT(whole(g) && empty(src), "cut whole onto the grown clip");
        hx_set_param(h, "undo_restore", "1");
        HX_ASSERT(whole(src) && !g->note_count, "Undo puts both back");
    }

    /* ---- without its room: refused, nothing changed ---- */
    clip_t *d = &I->tracks[2].clips[3];
    hx_set_param(h, "clip_copy", "1 0 2 3");
    HX_ASSERT(!d->ext && empty(d), "a grown clip's copy without its room is refused, nothing changed");

    /* ---- clip copy ---- */
    HX_ASSERT(prep(h, "1 0 1 0 2 3") == 1, "the copy's room is made");
    HX_ASSERT(d->ext && d->cap >= CAP && empty(d), "the destination grown, still empty");
    hx_set_param(h, "clip_copy", "1 0 2 3");
    HX_ASSERT(whole(d) && whole(src), "copied whole: past bar 16 and past 512 notes; the source as it was");
    hx_set_param(h, "undo_restore", "1");
    HX_ASSERT(empty(d) && whole(src), "Undo empties the destination again");
    hx_set_param(h, "redo_restore", "1");
    HX_ASSERT(whole(d), "Redo copies it again");

    /* ---- clip cut, onto another track ---- */
    clip_t *c35 = &I->tracks[3].clips[5];
    HX_ASSERT(prep(h, "1 1 1 0 3 5") == 1, "the cut's room is made");
    hx_set_param(h, "clip_cut", "1 0 3 5");
    HX_ASSERT(whole(c35) && empty(src), "cut whole: the destination holds it, the source is empty");
    hx_set_param(h, "undo_restore", "1");
    HX_ASSERT(whole(src) && empty(c35), "Undo puts the grown clip back where it was, whole");
    hx_set_param(h, "redo_restore", "1");
    HX_ASSERT(whole(c35) && empty(src), "Redo cuts it again");
    hx_set_param(h, "undo_restore", "1");
    HX_ASSERT(whole(src), "...and Undo once more");

    /* ---- row copy, then row cut ---- */
    clip_t *r7 = &I->tracks[1].clips[7], *r9 = &I->tracks[1].clips[9];
    HX_ASSERT(prep(h, "2 0 0 7") == 1, "the row copy's room is made");
    hx_set_param(h, "row_copy", "0 7");
    HX_ASSERT(whole(r7) && whole(src), "a row copy carries the grown clip whole");
    hx_set_param(h, "undo_restore", "1");
    HX_ASSERT(empty(r7), "Undo empties the row again");
    hx_set_param(h, "redo_restore", "1");
    HX_ASSERT(whole(r7), "Redo copies the row again");
    HX_ASSERT(prep(h, "2 1 0 9") == 1, "the row cut's room is made");
    hx_set_param(h, "row_cut", "0 9");
    HX_ASSERT(whole(r9) && empty(src), "a row cut moves the grown clip whole");
    hx_set_param(h, "undo_restore", "1");
    HX_ASSERT(whole(src) && empty(r9), "Undo puts the row back");
    hx_set_param(h, "redo_restore", "1");
    HX_ASSERT(whole(r9) && empty(src), "Redo cuts the row again");
    hx_set_param(h, "undo_restore", "1");
    HX_ASSERT(whole(src), "...and Undo once more");

    /* ---- row clear ---- */
    HX_ASSERT(prep(h, "4 0 0") == 1, "the clear's room is made");
    hx_set_param(h, "row_clear", "0");
    HX_ASSERT(empty(src) && src->ext, "cleared whole, past bar 16 (its block kept)");
    hx_set_param(h, "undo_restore", "1");
    HX_ASSERT(whole(src), "Undo puts it back whole");
    hx_set_param(h, "redo_restore", "1");
    HX_ASSERT(empty(src), "Redo clears it again");
    hx_set_param(h, "undo_restore", "1");
    HX_ASSERT(whole(src), "...and Undo once more");

    /* ---- the song's memory refusing it: said, the destination given back ---- */
    {
        clip_t *x = &I->tracks[6].clips[11];
        const size_t saved = g_cb_budget;
        g_cb_budget = __atomic_load_n(&g_cb_bytes, __ATOMIC_RELAXED) + 1;
        HX_ASSERT(prep(h, "1 0 1 0 6 11") == -1, "refused: copy_ready says -1");
        hx_set_param(h, "copy_cancel", "1");
        g_cb_budget = saved;
        hx_render(h, CB_GRACE_PASSES + 4);
        HX_ASSERT(!x->ext && empty(x), "a refused copy changed nothing and kept no memory");
        hx_set_param(h, "clip_copy", "1 0 6 11");
        HX_ASSERT(empty(x), "...and the edit itself is refused");
    }

    /* ---- made, then not sent (Back, or another edit asked): given back ---- */
    {
        clip_t *x = &I->tracks[6].clips[12];
        HX_ASSERT(prep(h, "1 0 1 0 6 12") == 1 && x->ext, "control: the room made, the destination grown");
        hx_set_param(h, "copy_cancel", "1");
        hx_render(h, CB_GRACE_PASSES + 4);
        HX_ASSERT(!x->ext && empty(x), "cancelled: the destination back on its 256 steps, empty");
        HX_ASSERT(prep(h, "1 0 1 0 6 13") == 1 && I->tracks[6].clips[13].ext, "control: another made");
        HX_ASSERT(prep(h, "1 0 1 0 6 14") == 1, "...and a different copy asked instead");
        hx_render(h, CB_GRACE_PASSES + 4);
        HX_ASSERT(!I->tracks[6].clips[13].ext, "the first one's destination given back");
        hx_set_param(h, "copy_cancel", "1");
    }

    hx_destroy(h);
    printf("PASS: copy grown (a 1,024-step clip with more than 512 notes: copy, cut, row copy, row cut "
           "whole once their room is made, Undo and Redo each; refused without it, nothing changed)\n");
    return 0;
}
