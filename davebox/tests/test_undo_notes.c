/* tests/test_undo_notes.c — Undo and Redo give back a clip's notes as they
 * were: notes on one step keep each its own velocity, length and place, more
 * than 8 on a step all come back, and a written-in copy's notes their marks —
 * a melodic clip, a drum lane, a drum row and grown ones. They were rebuilt
 * from the step grid, which holds one velocity and one length a step. And a
 * new step ends the Redo of a drum step undone before it (Redo took that one
 * first, over the new one), and the row images of a row edit before it. An edit leaves the notes of the steps it did not
 * touch as they are too (a length edit, a step toggled: both levelled every
 * chord in the clip). */
#include "harness.h"

#define ST(n) ((uint32_t)(n) * TICKS_PER_STEP)

static uint64_t sum(const clip_t *cl) {
    uint64_t x = 1469598103934665603ull;
    uint32_t n = 0;
    for (int i = 0; i < cl->note_count; i++) {
        const note_t *a = &cl->notes[i];
        if (!a->active) continue;
        const uint32_t v[6] = { a->tick, a->gate, a->pitch, a->vel, a->pad[0], a->pad[1] };
        for (int k = 0; k < 6; k++) x = (x ^ v[k]) * 1099511628211ull;
        n++;
    }
    return x ^ n;
}
/* ten notes on step s0 (a ragged strum) and two far apart */
static void fill(clip_t *cl, uint32_t s0, int drum) {
    for (int i = 0; i < 10; i++) {
        const int ni = clip_insert_note(cl, ST(s0) + (uint32_t)i, (uint16_t)(5 + 7 * i), (uint8_t)(drum ? 36 : 40 + i), (uint8_t)(20 + 9 * i));
        HX_ASSERT(ni >= 0, "rig: a note");
        if (i == 3) cl->notes[ni].pad[1] = FL_PAD_OWN;
    }
    clip_insert_note(cl, ST(s0 + 5), 90, (uint8_t)(drum ? 36 : 60), 33);
    clip_build_steps_from_notes(cl);
}
static void turn(hx_t *h, const clip_t *cl, uint64_t was, const char *what) {
    char m[160];
    const uint64_t now = sum(cl);
    snprintf(m, sizeof m, "%s: the edit changed it", what);
    HX_ASSERT(now != was, m);
    hx_set_param(h, "undo_restore", "1");
    snprintf(m, sizeof m, "%s: Undo gives back every note as it was", what);
    HX_ASSERT(sum(cl) == was, m);
    hx_set_param(h, "redo_restore", "1");
    snprintf(m, sizeof m, "%s: Redo too", what);
    HX_ASSERT(sum(cl) == now, m);
    hx_set_param(h, "undo_restore", "1");
    snprintf(m, sizeof m, "%s: and Undo again", what);
    HX_ASSERT(sum(cl) == was, m);
}
int main(void) {
    hx_t *h = hx_create(NULL);
    seq8_instance_t *I = (seq8_instance_t *)h->inst;
    HX_NO_LEAD(h);
    hx_set_param(h, "t1_convert_to_melodic", "");
    hx_render(h, 4);
    clip_t *m = &I->tracks[1].clips[0];
    fill(m, 2, 0);
    uint64_t was = sum(m);
    undo_begin_single(I, 1, 0);
    clip_insert_note(m, ST(9), 12, 70, 99); clip_build_steps_from_notes(m);
    turn(h, m, was, "melodic");

    /* an edit rebuilds only the step it changed */
    was = sum(m);
    hx_set_param(h, "t1_c0_length", "24");
    HX_ASSERT(m->length == 24 && sum(m) == was, "a length edit leaves every note as it was");
    hx_set_param(h, "t1_c0_step_12_toggle", "70 100");
    HX_ASSERT(sum(m) != was, "rig: a note added");
    hx_set_param(h, "t1_c0_step_12_toggle", "70 100");
    HX_ASSERT(sum(m) == was, "a note put on another step and taken off: the chord's own velocities, lengths and marks kept");
    hx_set_param(h, "t1_c0_step_2_vel", "71");
    {
        int n = 0, own = 0;
        for (int i = 0; i < m->note_count; i++)
            if (m->notes[i].active && m->notes[i].tick < ST(3)) { n++; own += m->notes[i].pad[1] == FL_PAD_OWN && m->notes[i].pitch == 43; HX_ASSERT(m->notes[i].vel == 71, "the step's velocity set: all its notes"); }
        HX_ASSERT(n == 8 && own == 1, "...each still with its mark");
    }

    /* a drum lane: the drum clip's own step */
    drum_clip_t *dc = I->tracks[0].drum_clips[0];
    HX_ASSERT(dc && I->tracks[0].pad_mode == PAD_MODE_DRUM, "rig: a drum clip");
    clip_t *d = &dl_w(I, dc, 2)->clip;
    fill(d, 3, 1);
    was = sum(d);
    undo_begin_drum_clip(I, 0, 0);
    clip_insert_note(d, ST(9), 12, 36, 99); clip_build_steps_from_notes(d);
    turn(h, d, was, "drum lane");

    /* ...and as part of a row */
    HX_ASSERT(I->drum_redo_valid, "rig: the drum step's Redo is still there");
    undo_begin_row(I, 0);
    HX_ASSERT(!I->drum_redo_valid, "a new step ends the Redo of the one before, a drum clip's too");
    clip_insert_note(d, ST(11), 12, 36, 98); clip_build_steps_from_notes(d);
    turn(h, d, was, "drum row");

    /* a clip edit after the row's: Undo takes back the edit alone */
    undo_begin_row(I, 0);
    clip_insert_note(d, ST(11), 12, 36, 98); clip_build_steps_from_notes(d);
    const uint64_t rowed = sum(d);
    undo_begin_single(I, 1, 0);
    clip_insert_note(m, ST(9), 12, 70, 99); clip_build_steps_from_notes(m);
    hx_set_param(h, "undo_restore", "1");
    HX_ASSERT(sum(d) == rowed, "Undo of a clip edit leaves the row edit before it");

    /* grown: 1,024 steps, the notes past bar 16 too */
    clip_t *g = &I->tracks[1].clips[1];
    HX_ASSERT(clip_grow(g, 1024), "rig: a grown clip");
    g->length = 1024;
    fill(g, 2, 0); fill(g, 900, 0);
    fill(&dl_w(I, dc, 5)->clip, 3, 1);
    HX_ASSERT(lane_grow_request(I, 0, 0, 5, 1024), "rig: lane 5 asked to grow");
    for (int k = 0; k < 40 && dl_r(dc, 5)->clip.cap < 1024; k++) hx_render(h, 1);
    clip_t *gl = &dl_w(I, dc, 5)->clip;
    HX_ASSERT(gl->cap >= 1024, "rig: a grown lane");
    gl->length = 1024;
    fill(gl, 901, 1);
    hx_render(h, CB_GRACE_PASSES + 4);
    was = sum(g);
    undo_begin_single(I, 1, 1);
    clip_insert_note(g, ST(950), 12, 70, 99); clip_build_steps_from_notes(g);
    turn(h, g, was, "grown clip");
    was = sum(gl);
    undo_begin_drum_clip(I, 0, 0);
    clip_insert_note(gl, ST(950), 12, 36, 99); clip_build_steps_from_notes(gl);
    turn(h, gl, was, "grown lane");
    I->rub_want_n = 1; I->rub_want_cap = 1024;       /* (as a row edit asks for its image's room first) */
    hx_render(h, CB_GRACE_PASSES + 4);
    undo_begin_row(I, 0);
    clip_insert_note(gl, ST(960), 12, 36, 98); clip_build_steps_from_notes(gl);
    turn(h, gl, was, "grown lane, its row");
    hx_destroy(h);
    printf("PASS: undo notes (a length edit, a step edit; melodic, drum lane, drum row, grown ones; a step's own velocities and lengths, past 8 a step, marks)\n");
    return 0;
}
