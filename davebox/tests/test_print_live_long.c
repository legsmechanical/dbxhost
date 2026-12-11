/* tests/test_print_live_long.c — a LIVE print (Shift on the bake's confirm)
 * past 256 steps.
 *
 * A live print plays the clip and records what its track puts out, which has
 * the POST module in it. It used to be a Live Merge's take, and a merge holds
 * 256 steps: a longer clip, or a 16-bar clip printed 2x or 4x, was refused.
 * It is a bake job now: the take is captured into room the feeder makes, and
 * written as a bake writes, the clip grown to hold it. Here the module is a
 * stand-in: every note the engine sends into the slot comes back with a
 * third (+4) on top. Checked:
 *   - a 600-step clip (grown) printed 1x: the whole take, root and third past
 *     step 256, 600 steps long, each note as long as it played, a note held
 *     over the end cut there; Undo puts the clip back, Redo prints again
 *   - the same clip printed 2x: 1,200 steps, past what the clip had grown to
 *   - a 16-bar clip with a note on every step printed: twice the notes a
 *     16-bar clip holds, every one kept (the clip grows to hold them); a
 *     module that makes more notes than any clip holds: refused, and says
 *     so (8), the clip as it was
 *   - a drum clip (lane 1 a 16-bar lane) printed 4x: 1,024 steps, each hit
 *     and each third on its own lane, on every pass; Undo puts it back
 *   - a drum lane hit three times a step for 16 bars: more hits than a
 *     16-bar lane holds, every one kept on its lane (the lanes grow)
 *   - a take longer than a clip can grow is refused, and says so (3)
 *   - Back in the middle of a long take: nothing written, the transport
 *     stopped, the take's room let go of (a later Live Merge is a merge)
 *   - a project loaded in the middle of one: the print ends with it */
#include "harness.h"

#define ST(n) ((uint32_t)(n) * TICKS_PER_STEP)

static seq8_instance_t *I(hx_t *h) { return (seq8_instance_t *)h->inst; }
static int geti(hx_t *h, const char *k) {
    char b[32];
    if (hx_get_param(h, k, b, sizeof b) <= 0) return -99;
    return atoi(b);
}
/* notes of `pitch` in the step starting at `tick` (the stand-in hands its
 * notes back after the block they were sent in, so they land a few ticks
 * in, as on the untouched merge path) */
static int notes_at(const clip_t *cl, uint32_t tick, uint8_t pitch) {
    int n = 0;
    for (int i = 0; i < cl->note_count; i++)
        if (cl->notes[i].active && cl->notes[i].tick >= tick && cl->notes[i].tick < tick + TICKS_PER_STEP
            && cl->notes[i].pitch == pitch) n++;
    return n;
}
/* the length of the first note of `pitch` in the step at `tick` (-1 none) */
static int gate_at(const clip_t *cl, uint32_t tick, uint8_t pitch) {
    for (int i = 0; i < cl->note_count; i++)
        if (cl->notes[i].active && cl->notes[i].tick >= tick && cl->notes[i].tick < tick + TICKS_PER_STEP
            && cl->notes[i].pitch == pitch) return cl->notes[i].gate;
    return -1;
}
static int active_notes(const clip_t *cl) {
    int n = 0;
    for (int i = 0; i < cl->note_count; i++) n += cl->notes[i].active;
    return n;
}
/* One block; every note the engine sends into slot `slot` comes back from the
 * "module" with a third on top (g_fan notes, g_up semitones apart). */
static int g_fan = 2, g_up = 4;
static void block(hx_t *h, int slot) {
    hx_clear_capture(h);
    hx_render(h, 1);
    for (int i = 0, n = hx_stub_event_count(); i < n; i++) {
        const hx_midi_event *e = hx_stub_event(i);
        const uint8_t st = e->bytes[1], ty = st & 0xF0;
        if (e->kind != HX_MIDI_INTERNAL || e->slot != slot || (ty != 0x90 && ty != 0x80)) continue;
        for (int k = 0; k < g_fan && e->bytes[2] + k * g_up <= 127; k++) {
            const uint8_t a[3] = { st, (uint8_t)(e->bytes[2] + k * g_up), e->bytes[3] };
            move_plugin_slot_midi_v1(h->inst, slot, a, 3);
        }
    }
}
/* print_arm "T C N", run until it is done (3) or dropped (0) */
static int print_run(hx_t *h, int t, int c, int n) {
    char v[32];
    snprintf(v, sizeof v, "%d %d %d", t, c, n);
    hx_set_param(h, "print_arm", v);
    for (int b = 0; b < 200000; b++) {
        block(h, t);
        const int s = geti(h, "print_state");
        if (s == 3 || (s == 0 && b > 4)) break;
    }
    const int s = geti(h, "print_state");
    if (s == 3) hx_set_param(h, "print_done", "1");
    return s;
}
static void post_track(hx_t *h, int t) {
    char k[32];
    snprintf(k, sizeof k, "t%d_route", t);  hx_set_param(h, k, "schwung");
    snprintf(k, sizeof k, "t%d_fxpost", t); hx_set_param(h, k, "1");
    HX_ASSERT(post_takes(I(h), &I(h)->tracks[t]), "setup: the track's POST module takes its notes");
}

int main(void) {
    hx_t *h = hx_create(NULL);
    HX_ASSERT(h, "create failed");
    seq8_instance_t *inst = I(h);
    hx_set_param(h, "bpm", "250");

    /* ---- a 600-step clip, 1x then 2x ---- */
    {
        const int T = 1;
        clip_t *cl = &inst->tracks[T].clips[0];
        post_track(h, T);
        HX_ASSERT(clip_grow(cl, 1024), "setup: grown");
        hx_set_param(h, "t1_c0_length", "600");
        hx_set_param(h, "t1_c0_step_5_toggle", "60 100");
        hx_set_param(h, "t1_c0_step_590_toggle", "67 100");
        clip_insert_note(cl, ST(598), ST(6), 72, 100);         /* held 6 steps: past the end */
        clip_build_steps_from_notes(cl);
        hx_set_param(h, "t1_launch_clip", "0");
        hx_render(h, CB_GRACE_PASSES + 4);
        const int g5 = gate_at(cl, ST(5), 60);
        HX_ASSERT(cl->length == 600 && active_notes(cl) == 3 && g5 > 0, "setup: 600 steps, three notes");

        int s = print_run(h, T, 0, 1);
        char m[160];
        snprintf(m, sizeof m, "a 600-step clip's live print did not finish (state %d, print_err %d)", s, geti(h, "print_err"));
        HX_ASSERT(s == 3, m);
        HX_ASSERT(!inst->playing && inst->merge_state == MERGE_STATE_IDLE && !inst->lp_res, "stopped, the take let go of");
        HX_ASSERT(cl->length == 600 && cl->ticks_per_step == TICKS_PER_STEP, "the take is 600 steps");
        HX_ASSERT(notes_at(cl, ST(5), 60) == 1 && notes_at(cl, ST(5), 64) == 1, "step 5: root and third");
        HX_ASSERT(notes_at(cl, ST(590), 67) == 1 && notes_at(cl, ST(590), 71) == 1 && cl->steps[590],
                  "step 590 (past 256): root and third, on the step");
        HX_ASSERT(active_notes(cl) == 6, "nothing else in the take");
        snprintf(m, sizeof m, "each note as long as it played (%d and %d, the clip's %d)",
                 gate_at(cl, ST(5), 60), gate_at(cl, ST(5), 64), g5);
        HX_ASSERT(abs(gate_at(cl, ST(5), 60) - g5) <= 2 && abs(gate_at(cl, ST(5), 64) - g5) <= 2, m);
        snprintf(m, sizeof m, "a note held over the end is cut there (%d ticks, about 2 steps)", gate_at(cl, ST(598), 72));
        HX_ASSERT(gate_at(cl, ST(598), 72) > ST(1) && gate_at(cl, ST(598), 72) <= ST(2), m);
        hx_set_param(h, "undo_restore", "1");
        HX_ASSERT(cl->length == 600 && active_notes(cl) == 3 && notes_at(cl, ST(590), 71) == 0,
                  "Undo puts the clip back");
        hx_set_param(h, "redo_restore", "1");
        HX_ASSERT(active_notes(cl) == 6 && notes_at(cl, ST(590), 71) == 1, "Redo prints it again");
        hx_set_param(h, "undo_restore", "1");

        s = print_run(h, T, 0, 2);
        HX_ASSERT(s == 3, "the 2x print did not finish");
        HX_ASSERT(cl->length == 1200 && cl->cap >= 1200, "2x: 1,200 steps, grown past its 1,024 to hold them");
        HX_ASSERT(notes_at(cl, ST(605), 60) == 1 && notes_at(cl, ST(1190), 71) == 1 && active_notes(cl) == 12,
                  "2x: the second pass in the take");
        hx_set_param(h, "undo_restore", "1");
        HX_ASSERT(cl->length == 600 && active_notes(cl) == 3, "Undo puts the 600 steps back");
    }

    /* ---- a dense 16-bar clip: more notes than a 16-bar clip holds ---- */
    {
        const int T = 2;
        clip_t *cl = &inst->tracks[T].clips[0];
        post_track(h, T);
        hx_set_param(h, "t2_c0_length", "256");
        for (uint32_t st = 0; st < 256; st++) {
            clip_insert_note(cl, ST(st), 6, 48, 100);
            clip_insert_note(cl, ST(st), 6, 55, 100);
        }
        clip_build_steps_from_notes(cl);
        hx_set_param(h, "t2_launch_clip", "0");
        hx_render(h, 4);
        HX_ASSERT(!cl->ext && active_notes(cl) == 2 * 256 && 2 * 256 == MAX_NOTES_PER_CLIP, "setup: a full 16-bar clip");
        const int s = print_run(h, T, 0, 1);
        char m[160];
        snprintf(m, sizeof m, "the dense print did not finish (state %d, print_err %d)", s, geti(h, "print_err"));
        HX_ASSERT(s == 3, m);
        snprintf(m, sizeof m, "every note of the take kept (%d of %d)", active_notes(cl), 4 * 256);
        HX_ASSERT(active_notes(cl) == 4 * 256, m);
        HX_ASSERT(cl->length == 256 && cl->cap >= 512 && notes_at(cl, ST(255), 59) == 1, "16 bars long, grown to hold them");
        hx_set_param(h, "undo_restore", "1");
        HX_ASSERT(active_notes(cl) == 2 * 256 && notes_at(cl, ST(255), 59) == 0, "Undo puts it back");

        /* 80 notes for each one: 39,168, past the 32,768 a clip holds */
        g_fan = 80; g_up = 1;
        const int s2 = print_run(h, T, 0, 1);
        g_fan = 2; g_up = 4;
        snprintf(m, sizeof m, "more notes than a clip holds: refused, TOO MANY NOTES (state %d, print_err %d)",
                 s2, geti(h, "print_err"));
        HX_ASSERT(s2 == 0 && geti(h, "print_err") == 8, m);
        HX_ASSERT(active_notes(cl) == 2 * 256 && !inst->playing && !inst->lp_res && inst->merge_state == MERGE_STATE_IDLE,
                  "...the clip as it was, stopped, the take let go of");
    }

    /* ---- a drum clip printed 4x: 1,024 steps ---- */
    {
        const int T = 0;
        hx_set_param(h, "t0_l1_note_add", "0 100 6");          /* track 0 a drum track: lane 1 at step 0 */
        HX_ASSERT(inst->tracks[T].pad_mode == PAD_MODE_DRUM, "setup: a drum track");
        drum_clip_t *dc = inst->tracks[T].drum_clips[0];
        hx_set_param(h, "t0_l0_clip_length", "256");           /* the take: lane 0's length (x4) */
        hx_set_param(h, "t0_l1_clip_length", "256");
        hx_set_param(h, "t0_l1_note_add", "4800 100 6");       /* ...and lane 1 at step 200 */
        post_track(h, T);
        hx_set_param(h, "t0_launch_clip", "0");
        hx_render(h, 4);
        const uint8_t n1 = inst->tracks[T].drum_lane_note[1];
        int l3 = -1;                                           /* the lane the third plays on */
        for (int l = 0; l < DRUM_LANES; l++) if (inst->tracks[T].drum_lane_note[l] == n1 + 4) { l3 = l; break; }
        HX_ASSERT(l3 > 1 && active_notes(&dc->lane_p[1]->clip) == 2, "setup: lane 1's two hits, a lane for its third");

        const int s = print_run(h, T, 0, 4);
        char m[160];
        snprintf(m, sizeof m, "the drum clip's 4x print did not finish (state %d, print_err %d)", s, geti(h, "print_err"));
        HX_ASSERT(s == 3, m);
        const clip_t *a = &dl_r(dc, 1)->clip, *b = &dl_r(dc, l3)->clip;
        HX_ASSERT(a->length == 1024 && a->cap >= 1024 && b->length == 1024 && b->cap >= 1024,
                  "lane 1 and its third's lane: 1,024 steps, grown");
        HX_ASSERT(active_notes(a) == 8 && active_notes(b) == 8, "each hit and each third on every pass");
        HX_ASSERT(notes_at(a, ST(968), n1) == 1 && notes_at(b, ST(968), (uint8_t)(n1 + 4)) == 1,
                  "the 4th pass's step 200: the hit on lane 1, its third on its own lane");
        hx_set_param(h, "undo_restore", "1");
        a = &dl_r(dc, 1)->clip; b = &dl_r(dc, l3)->clip;
        HX_ASSERT(a->length == 256 && active_notes(a) == 2 && active_notes(b) == 0, "Undo puts the drum clip back");

        /* lane 2 hit three times a step for 16 bars (grown to hold them) */
        HX_ASSERT(lane_grow_request(inst, T, 0, 2, 512), "setup: lane 2 asked to grow");
        hx_render(h, CB_GRACE_PASSES + 4);
        clip_t *l2 = &dc->lane_p[2]->clip;
        HX_ASSERT(l2->ext && l2->cap == 512, "setup: lane 2 grew");
        hx_set_param(h, "t0_l2_clip_length", "256");
        const uint8_t n2 = inst->tracks[T].drum_lane_note[2];
        for (uint32_t st = 0; st < 256; st++)
            for (uint32_t k = 0; k < 3; k++) clip_insert_note(l2, ST(st) + 8 * k, 4, n2, 100);
        clip_build_steps_from_notes(l2);
        int l6 = -1;
        for (int l = 0; l < DRUM_LANES; l++) if (inst->tracks[T].drum_lane_note[l] == n2 + 4) { l6 = l; break; }
        HX_ASSERT(active_notes(l2) == 768 && l6 > 2, "setup: 768 hits on lane 2, a lane for their thirds");
        const int s2 = print_run(h, T, 0, 1);
        snprintf(m, sizeof m, "the dense drum print did not finish (state %d, print_err %d)", s2, geti(h, "print_err"));
        HX_ASSERT(s2 == 3, m);
        const clip_t *d2 = &dl_r(dc, 2)->clip, *d6 = &dl_r(dc, l6)->clip;
        snprintf(m, sizeof m, "every hit kept on its lane (%d and %d of 768)", active_notes(d2), active_notes(d6));
        HX_ASSERT(active_notes(d2) == 768 && active_notes(d6) == 768, m);
        HX_ASSERT(d2->length == 256 && d6->length == 256 && d6->cap >= 512, "16 bars long, the thirds' lane grown to hold them");
        hx_set_param(h, "undo_restore", "1");
        HX_ASSERT(active_notes(&dl_r(dc, 2)->clip) == 768 && active_notes(&dl_r(dc, l6)->clip) == 0, "Undo puts it back");
    }

    /* ---- a take longer than a clip can grow ---- */
    {
        const int T = 3;
        clip_t *cl = &inst->tracks[T].clips[0];
        post_track(h, T);
        HX_ASSERT(clip_grow(cl, 8192), "setup: grown");
        hx_set_param(h, "t3_c0_length", "8192");
        hx_set_param(h, "t3_c0_step_1_toggle", "60 100");
        hx_set_param(h, "t3_launch_clip", "0");
        hx_render(h, CB_GRACE_PASSES + 4);
        hx_set_param(h, "print_arm", "3 0 4");
        HX_ASSERT(geti(h, "print_state") == 0 && geti(h, "print_err") == 3, "8,192 steps 4x: refused, too long (3)");
        HX_ASSERT(cl->length == 8192 && active_notes(cl) == 1, "...the clip as it was");
    }

    /* ---- Back in the middle of a long take ---- */
    {
        const int T = 1;
        clip_t *cl = &inst->tracks[T].clips[0];
        hx_set_param(h, "t1_launch_clip", "0");
        hx_render(h, 4);
        hx_set_param(h, "print_arm", "1 0 2");
        int b;
        for (b = 0; b < 200000 && !(geti(h, "print_state") == 2 && inst->global_tick > 400); b++) block(h, T);
        HX_ASSERT(geti(h, "print_state") == 2 && inst->lp_res, "setup: well into the take, past step 256");
        hx_set_param(h, "print_cancel", "1");
        for (b = 0; b < 8; b++) block(h, T);
        HX_ASSERT(geti(h, "print_state") == 0 && !inst->playing && inst->merge_state == MERGE_STATE_IDLE && !inst->lp_res,
                  "Back: idle, stopped, the take let go of");
        HX_ASSERT(cl->length == 600 && active_notes(cl) == 3, "Back: the clip as it was");
        /* a Live Merge after it is a merge, not a print */
        hx_set_param(h, "merge_arm", "t1");
        for (b = 0; b < 4000 && inst->merge_state != MERGE_STATE_CAPTURING; b++) block(h, T);
        for (b = 0; b < 400; b++) block(h, T);
        HX_ASSERT(inst->merge_state == MERGE_STATE_CAPTURING && inst->merge_pending_count[T] > 0 && !inst->lp_res,
                  "a later Live Merge captures as a merge");
        hx_set_param(h, "merge_cancel", "1");
        hx_set_param(h, "transport", "stop");
        hx_render(h, 4);
    }

    /* ---- a project loaded in the middle of one (last: the tracks go) ---- */
    {
        const int T = 1;
        int b;
        hx_set_param(h, "print_arm", "1 0 2");
        for (b = 0; b < 200000 && !(geti(h, "print_state") == 2 && inst->global_tick > 400); b++) block(h, T);
        HX_ASSERT(geti(h, "print_state") == 2 && inst->lp_res, "setup: well into the take");
        hx_set_param(h, "state_load", "0c0c0c0c-0000-4000-8000-00000000c0de");
        for (b = 0; b < 8; b++) block(h, T);
        HX_ASSERT(geti(h, "print_state") == 0 && !inst->lp_res && inst->merge_state == MERGE_STATE_IDLE,
                  "the load ended the print, its take let go of");
    }

    hx_destroy(h);
    printf("PASS: a live print past 256 steps takes the whole take, grown to hold it, as one Undo step\n");
    return 0;
}
