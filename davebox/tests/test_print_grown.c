/* tests/test_print_grown.c — an offline Print (a Post MIDI FX module baked in,
 * print_offline) of a clip past 256 steps.
 *
 * A print is a bake job: room first (the clip grown to the span, its Undo
 * room), the clip copied and collected on the feeder, the events LENT to the
 * host's job, its output taken and finished on the feeder, written by the
 * SPI thread once the clip is still what was collected. The harness's host
 * answers each note 12 higher. Checked:
 *   - a 1,024-step clip prints whole: its notes past bar 16 (step 300's
 *     own ratchet), the track's effect on them, still 1,024 steps; one Undo
 *     puts it back
 *   - a 16-bar clip printed 4x: 64 bars, every pass (before: cut at 16)
 *   - more than 8,192 events into the module (3,000 notes, twice), every
 *     note back
 *   - a drum clip with a lane grown to 512 steps: its hit past bar 16 back
 *   - an edit while the host renders: collected and printed again, the edit
 *     in the result
 *   - Back while the host still reads the events (its cancel ends the job a
 *     block later): the events kept until it let go, the clip as it was, and
 *     the next print runs
 *   - a Slicer clip with REMIX on: printed (not CLIP CHANGING), its REMIX
 *     not applied first
 *   - the song's memory refusing the room: print_err 6 (NOT ENOUGH MEMORY),
 *     the clip as it was */
#include "harness.h"

#define ST(n) ((uint32_t)(n) * TICKS_PER_STEP)

static int state(hx_t *h, const char *k) {
    char b[16];
    return hx_get_param(h, k, b, sizeof b) > 0 ? atoi(b) : -1;
}
/* print_offline, then wait while it runs: its print_state once done with */
static int print_wait(hx_t *h, const char *val) {
    hx_set_param(h, "print_offline", val);
    for (int k = 0; k < 400 && state(h, "print_state") == 2; k++) hx_render(h, 1);
    return state(h, "print_state");
}
static int active_notes(const clip_t *cl) {
    int n = 0;
    for (int i = 0; i < cl->note_count; i++) n += cl->notes[i].active;
    return n;
}
/* the velocity of the note of `pitch` at `tick`, -1 if none */
static int note_at(const clip_t *cl, uint32_t tick, int pitch) {
    for (int i = 0; i < cl->note_count; i++)
        if (cl->notes[i].active && cl->notes[i].tick == tick && cl->notes[i].pitch == pitch) return cl->notes[i].vel;
    return -1;
}

int main(void) {
    hx_t *h = hx_create(NULL);
    HX_ASSERT(h, "create failed");
    seq8_instance_t *I = (seq8_instance_t *)h->inst;
    hx_set_param(h, "t1_route", "schwung");
    hx_set_param(h, "t1_fxpost", "1");
    hx_stub_mfo_module(12, 0);

    /* ---- a 1,024-step clip: whole, its effect in, one Undo ---- */
    {
        clip_t *cl = &I->tracks[1].clips[0];
        HX_ASSERT(clip_grow(cl, 1024), "setup: grown");
        hx_set_param(h, "t1_c0_length", "1024");
        clip_insert_note(cl, ST(0), 6, 60, 100);
        clip_insert_note(cl, ST(300), 6, 62, 100);
        clip_insert_note(cl, ST(900), 6, 64, 100);
        clip_build_steps_from_notes(cl);
        cl->step_ratchet[300] = 2;                       /* step 300's own ratchet (not step 44's) */
        hx_set_param(h, "t1_c0_pfx_set", "noteFX_velocity -20");
        hx_render(h, CB_GRACE_PASSES + 4);
        HX_ASSERT(print_wait(h, "1 0 1 0") == 3, "a grown clip's print is done (it was refused, print_err 1)");
        {
            int n = 0; uint32_t len = 0;
            hx_stub_mfo_input(&n, NULL, NULL, &len, NULL);
            HX_ASSERT(len == ST(1024) && n == 8, "the module was given the whole 1,024 steps, every note, step 300 ratcheted");
        }
        HX_ASSERT(cl->length == 1024 && active_notes(cl) == 4, "printed whole: 1,024 steps, every note");
        HX_ASSERT(note_at(cl, ST(0), 72) == 80 && note_at(cl, ST(300), 74) == 80 && note_at(cl, ST(900), 76) == 80,
                  "the module's notes past bar 16, with the track's effect on them");
        HX_ASSERT(cl->steps[900] && cl->pfx_params.velocity_offset == 0, "its steps built past 256, the effect baked");
        hx_set_param(h, "print_done", "1");
        hx_set_param(h, "undo_restore", "1");
        HX_ASSERT(cl->length == 1024 && note_at(cl, ST(900), 64) == 100 && cl->pfx_params.velocity_offset == -20,
                  "one Undo puts the clip back");
    }

    /* ---- a 16-bar clip printed 4x: 64 bars ---- */
    {
        clip_t *cl = &I->tracks[1].clips[1];
        hx_set_param(h, "t1_c1_length", "256");
        hx_set_param(h, "t1_c1_step_0_toggle", "60 100");
        hx_set_param(h, "t1_c1_step_255_toggle", "61 100");
        hx_render(h, 2);
        HX_ASSERT(print_wait(h, "1 1 4 0") == 3, "the 4x print is done");
        {
            int n = 0; uint32_t len = 0;
            hx_stub_mfo_input(&n, NULL, NULL, &len, NULL);
            HX_ASSERT(len == ST(1024) && n == 16, "the module was given 4 passes (it was cut at 256 steps)");
        }
        HX_ASSERT(cl->ext && cl->length == 1024 && active_notes(cl) == 8, "64 bars, every pass (it was cut to 16)");
        for (int p = 0; p < 4; p++)
            HX_ASSERT(note_at(cl, ST(256 * p), 72) > 0 && note_at(cl, ST(256 * p + 255), 73) > 0, "a pass is missing");
        hx_set_param(h, "print_done", "1");
    }

    /* ---- past 8,192 events: 3,000 notes, twice ---- */
    {
        clip_t *cl = &I->tracks[1].clips[2];
        HX_ASSERT(clip_grow(cl, 2048), "setup: grown");
        hx_set_param(h, "t1_c2_length", "1500");
        for (uint32_t s = 0; s < 1500; s++) {
            clip_insert_note(cl, ST(s), 6, (uint8_t)(40 + s % 7), 100);
            clip_insert_note(cl, ST(s) + 12, 6, (uint8_t)(50 + s % 5), 100);
        }
        clip_build_steps_from_notes(cl);
        HX_ASSERT(active_notes(cl) == 3000, "setup: 3,000 notes");
        hx_render(h, CB_GRACE_PASSES + 4);
        HX_ASSERT(print_wait(h, "1 2 2 0") == 3, "a print of 12,000 events is done (it was refused, print_err 3)");
        {
            int n = 0;
            hx_stub_mfo_input(&n, NULL, NULL, NULL, NULL);
            HX_ASSERT(n == 12000, "every event went into the module");
        }
        HX_ASSERT(cl->length == 3000 && active_notes(cl) == 6000, "every note back: 6,000 over 3,000 steps");
        HX_ASSERT(note_at(cl, ST(2999) + 12, 50 + 1499 % 5 + 12) > 0, "the last note of the second pass is there");
        hx_set_param(h, "print_done", "1");
    }

    /* ---- a drum clip with a lane grown to 512 steps ---- */
    {
        hx_set_param(h, "t0_route", "schwung");
        hx_set_param(h, "t0_fxpost", "1");
        hx_set_param(h, "t0_l5_note_add", "72 100 12");       /* step 3, lane 5 */
        HX_ASSERT(I->tracks[0].pad_mode == PAD_MODE_DRUM && lane_grow_request(I, 0, 0, 5, 512), "setup: lane 5 asked to grow");
        hx_render(h, CB_GRACE_PASSES + 4);
        drum_clip_t *dc = I->tracks[0].drum_clips[0];
        clip_t *l5 = &dc->lane_p[5]->clip;
        const uint8_t n5 = I->tracks[0].drum_lane_note[5];
        HX_ASSERT(l5->ext && l5->cap == 512, "setup: lane 5 grew");
        l5->length = 512;
        clip_insert_note(l5, ST(400), 12, n5, 100);
        clip_build_steps_from_notes(l5);
        l5->step_ratchet[400] = 2;                             /* found by the step's own index, past 256 */
        hx_stub_mfo_module(0, 0);                              /* (each hit back on its own lane) */
        HX_ASSERT(print_wait(h, "0 0 1 0") == 3, "a drum clip with a grown lane prints (it was refused, print_err 1)");
        l5 = &dc->lane_p[5]->clip;
        HX_ASSERT(l5->length == 512 && note_at(l5, ST(3), n5) > 0 && note_at(l5, ST(400), n5) > 0,
                  "its hit past bar 16 is back on its lane, the lane still 512 steps");
        HX_ASSERT(note_at(l5, ST(400) + TICKS_PER_STEP / 2, n5) > 0 && active_notes(l5) == 3,
                  "step 400's ratchet went into the module (its step found past 256)");
        hx_set_param(h, "print_done", "1");
        hx_stub_mfo_module(12, 0);
    }

    /* ---- an edit while the host renders: printed again, the edit in ---- */
    {
        clip_t *cl = &I->tracks[1].clips[3];
        HX_ASSERT(clip_grow(cl, 512), "setup: grown");
        hx_set_param(h, "t1_c3_length", "512");
        hx_set_param(h, "t1_c3_step_10_toggle", "60 100");
        hx_render(h, CB_GRACE_PASSES + 4);
        const int b0 = hx_stub_mfo_begins();
        hx_stub_mfo_hold(1);
        hx_set_param(h, "print_offline", "1 3 1 0");
        hx_render(h, 8);
        HX_ASSERT(hx_stub_mfo_begins() == b0 + 1 && state(h, "print_state") == 2, "setup: the host has it");
        hx_set_param(h, "t1_c3_step_400_toggle", "65 100");   /* edited meanwhile */
        hx_stub_mfo_hold(0);
        for (int k = 0; k < 400 && state(h, "print_state") == 2; k++) hx_render(h, 1);
        HX_ASSERT(state(h, "print_state") == 3, "the print is done");
        HX_ASSERT(hx_stub_mfo_begins() == b0 + 2, "collected again once the clip changed, and printed again");
        HX_ASSERT(note_at(cl, ST(10), 72) > 0 && note_at(cl, ST(400), 77) > 0 && active_notes(cl) == 2,
                  "the edit is in the result");
        hx_set_param(h, "print_done", "1");
    }

    /* ---- Back while the host still reads the events ---- */
    {
        clip_t *cl = &I->tracks[1].clips[4];
        HX_ASSERT(clip_grow(cl, 512), "setup: grown");
        hx_set_param(h, "t1_c4_length", "512");
        hx_set_param(h, "t1_c4_step_10_toggle", "60 100");
        hx_set_param(h, "t1_c4_step_300_toggle", "62 100");
        hx_render(h, CB_GRACE_PASSES + 4);
        hx_stub_mfo_lag(1);
        hx_stub_mfo_hold(1);
        const int b0 = hx_stub_mfo_begins();
        hx_set_param(h, "print_offline", "1 4 1 0");
        hx_render(h, 8);
        HX_ASSERT(hx_stub_mfo_begins() == b0 + 1, "setup: the host has it");
        hx_set_param(h, "print_cancel", "1");
        HX_ASSERT(state(h, "print_state") == 0, "Back ended the print");
        hx_render(h, 6);
        HX_ASSERT(hx_stub_mfo_state() == MOVE_MIDI_FX_OFFLINE_IDLE, "the host's job ended");
        HX_ASSERT(hx_stub_mfo_lent_bad() == 0, "the events were let go while the host still read them");
        HX_ASSERT(cl->length == 512 && note_at(cl, ST(300), 62) == 100 && active_notes(cl) == 2, "the clip as it was");
        hx_stub_mfo_hold(0);
        hx_stub_mfo_lag(0);
        HX_ASSERT(print_wait(h, "1 4 1 0") == 3 && note_at(cl, ST(300), 74) > 0, "the next print runs");
        hx_set_param(h, "print_done", "1");
    }

    /* ---- a Slicer clip with REMIX on: printed, REMIX not applied first (a
     * bake applies it; a print never did) and not waited on ---- */
    {
        clip_t *s = &I->tracks[6].clips[0];
        hx_set_param(h, "t6_route", "schwung");
        hx_set_param(h, "t6_fxpost", "1");
        I->tracks[6].pad_mode = PAD_MODE_SLICER;
        HX_ASSERT(clip_grow(s, 512), "setup: grown");
        hx_set_param(h, "t6_c0_length", "512");
        for (uint32_t st = 0; st < 512; st++) clip_insert_note(s, ST(st), 12, (uint8_t)(AU_NOTE_BASE + st % 16), 100);
        clip_build_steps_from_notes(s);
        hx_set_param(h, "t6_c0_pfx_set", "remix_type 0");
        hx_set_param(h, "t6_c0_pfx_set", "remix_var 0");     /* NORMAL 1: steps 10..15 would play chops 0..5 */
        hx_set_param(h, "t6_c0_pfx_set", "remix_on 1");
        hx_render(h, CB_GRACE_PASSES + 4);
        HX_ASSERT(print_wait(h, "6 0 1 0") == 3, "a Slicer clip with REMIX on prints (not CLIP CHANGING)");
        int same = s->length == 512 && active_notes(s) == 512;
        for (uint32_t st = 0; st < 512; st++) if (note_at(s, ST(st), AU_NOTE_BASE + st % 16 + 12) < 0) same = 0;
        HX_ASSERT(same, "its REMIX not applied first (a print never did): every step's own chop, printed");
        hx_set_param(h, "print_done", "1");
    }

    /* ---- the song's memory refusing the room ---- */
    {
        clip_t *cl = &I->tracks[1].clips[5];
        hx_set_param(h, "t1_c5_length", "256");
        hx_set_param(h, "t1_c5_step_7_toggle", "60 100");
        hx_render(h, 2);
        const size_t saved = g_cb_budget;
        g_cb_budget = __atomic_load_n(&g_cb_bytes, __ATOMIC_RELAXED) + 1;
        HX_ASSERT(print_wait(h, "1 5 4 0") == 0 && state(h, "print_err") == 6, "refused by memory: print_err 6");
        g_cb_budget = saved;
        g_memo_ub.failed = 0;
        HX_ASSERT(cl->length == 256 && note_at(cl, ST(7), 60) == 100 && active_notes(cl) == 1, "a refused print changed nothing");
    }

    hx_destroy(h);
    printf("PASS: print grown (a 1,024-step clip whole, Undo; 16 bars x4 = 64 bars; 12,000 events; a grown drum lane; "
           "an edit meanwhile printed in; Back while the host reads; a Slicer with REMIX; refused by memory)\n");
    return 0;
}
