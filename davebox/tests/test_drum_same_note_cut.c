/* tests/test_drum_same_note_cut.c — two drum lanes on one MIDI note cut each
 * other in live play, as on main.
 *
 * A Combine change made a lane's hit, and a ratchet sub-hit, end only that
 * lane's own pending note of the pitch, so in live Session play two lanes on
 * one note overlapped: the second note-on went out while the first still
 * sounded, its note-off later. Checked, with lanes 5 and 6 on one note:
 *   - a hit cuts the other lane's note still sounding (its note-off first,
 *     through that lane's own effects, so it is sent), then strikes
 *   - a ratchet sub-hit cuts the other lane's note likewise
 *   - every note-on has its note-off, and the note never sounds twice
 *   - a written-in copy's note (Combine / Flatten), and its ratchet sub-hit,
 *     end only their own lane's: the copy already holds where each one ended */
#include "harness.h"

typedef struct { int block, on; } ev_t;
static ev_t g_ev[512];
static int g_n, g_base;
static void collect(hx_t *h, int rendered, uint8_t note) {
    for (int i = 0; i < hx_stub_event_count() && g_n < 512; i++) {
        const hx_midi_event *e = hx_stub_event(i);
        if (e->kind != HX_MIDI_INJECT || e->bytes[2] != note) continue;
        const uint8_t st = e->bytes[1] & 0xF0;
        if (st == 0x90 && e->bytes[3] > 0) { g_ev[g_n].block = g_base + e->block; g_ev[g_n].on = 1; g_n++; }
        else if (st == 0x80 || st == 0x90) { g_ev[g_n].block = g_base + e->block; g_ev[g_n].on = 0; g_n++; }
    }
    hx_clear_capture(h);
    g_base += rendered;
}
/* the most of the note sounding at once, and what is left sounding at the end */
static int most_sounding(int *left) {
    int s = 0, m = 0;
    for (int i = 0; i < g_n; i++) {
        s += g_ev[i].on ? 1 : -1;
        if (s > m) m = s;
    }
    *left = s;
    return m;
}
static int count_on(void) { int n = 0; for (int i = 0; i < g_n; i++) n += g_ev[i].on; return n; }
/* the note fell silent between its first note-on and its last (a cut) */
static int fell_silent(void) {
    int last = -1, s = 0, on = 0;
    for (int i = 0; i < g_n; i++) if (g_ev[i].on) last = i;
    for (int i = 0; i < last; i++) {
        s += g_ev[i].on ? 1 : -1;
        on |= g_ev[i].on;
        if (on && s == 0) return 1;
    }
    return 0;
}

/* track 2 a drum track, lanes 5 and 6 on one note: lane 5's note `n5`, lane
 * 6's `n6` ("tick vel gate"), lane `rl`'s first step ratchet `r`; `written`:
 * lane 6's note a written-in copy's; `fine`: both lanes' Gate at 10 % (a cut
 * waits for a hit's Gate, as on main: this makes that floor about a tick)
 * and lane 6 unquantized (its note on its own tick). One bar played. */
static void run(const char *n5, const char *n6, int rl, int r, int written, int fine, uint8_t *note_out) {
    hx_t *h = hx_create(NULL);
    seq8_instance_t *inst = (seq8_instance_t *)h->inst;
    hx_set_bpm(h, 120.0f);
    hx_set_param(h, "t2_l5_note_add", n5);
    hx_set_param(h, "t2_l6_note_add", n6);
    seq8_track_t *tr = &inst->tracks[2];
    HX_ASSERT(tr->pad_mode == PAD_MODE_DRUM && tr->drum_clips[0], "setup: track 3 is a drum track");
    drum_lane_t *a = tr->drum_clips[0]->lane_p[5], *b = tr->drum_clips[0]->lane_p[6];
    tr->drum_lane_note[6] = tr->drum_lane_note[5];                              /* one MIDI note */
    clip_t *bc = &b->clip;
    for (int i = 0; i < bc->note_count; i++) bc->notes[i].pitch = tr->drum_lane_note[5];
    if (r > 1) {
        clip_t *rc = &tr->drum_clips[0]->lane_p[rl]->clip;
        rc->step_ratchet[note_step(rc->notes[0].tick, rc->cap, rc->ticks_per_step)] = (uint8_t)r;
    }
    if (written) bc->notes[0].pad[1] = (uint8_t)(FL_PAD_KEY | 6);   /* (lane 6's own note-on: its key) */
    if (fine) { a->pfx_params.gate_time = b->pfx_params.gate_time = 10; b->pfx_params.quantize = 0; }
    clip_build_steps_from_notes(bc);
    *note_out = tr->drum_lane_note[5];
    g_n = 0; g_base = 0;
    hx_clear_capture(h);
    hx_set_param(h, "t2_launch_clip", "0");
    hx_set_param(h, "transport", "play");
    for (int k = 0; k < 6; k++) { hx_render(h, 60); collect(h, 60, tr->drum_lane_note[5]); }
    hx_set_param(h, "transport", "stop");
    hx_render(h, 20);
    collect(h, 20, tr->drum_lane_note[5]);
    hx_destroy(h);
}

int main(void) {
    uint8_t note;
    int left, most;
    char m[200];

    /* ---- a hit cuts the other lane's sounding note ---- */
    run("0 100 96", "24 90 12", 5, 1, 0, 0, &note);          /* lane 5 at step 0 (4 steps long), lane 6 at step 1 */
    most = most_sounding(&left);
    snprintf(m, sizeof m, "a hit on the note: the other lane's note was not cut first (sounding at once: %d, ons %d)", most, count_on());
    HX_ASSERT(count_on() >= 2 && most == 1, m);
    HX_ASSERT(left == 0, "a hit on the note: a note left without its note-off");

    /* ---- a ratchet sub-hit cuts it likewise ---- */
    /* lane 5 at step 1 (tick 24) ratcheted, a sub-hit at tick 36; lane 6 at tick 30, long
     * (gates x10 for the 10 % Gate): its hit cuts lane 5's first, and lane 5's sub-hit must
     * cut lane 6's */
    run("24 100 120", "30 90 960", 5, 2, 0, 1, &note);
    most = most_sounding(&left);
    snprintf(m, sizeof m, "a ratchet sub-hit on the note: the other lane's note was not cut first (sounding at once: %d, ons %d)", most, count_on());
    HX_ASSERT(count_on() >= 3 && most == 1, m);
    HX_ASSERT(left == 0, "a ratchet sub-hit: a note left without its note-off");

    /* ---- a written-in copy's note ends only its own lane's ---- */
    run("0 100 96", "24 90 12", 5, 1, 1, 0, &note);
    most = most_sounding(&left);
    snprintf(m, sizeof m, "a written-in copy's note cut another lane's (sounding at once: %d)", most);
    HX_ASSERT(most == 2, m);
    HX_ASSERT(left == 0, "a written-in copy's note: a note left without its note-off");

    /* ---- a written-in copy's ratchet sub-hit ends only its own lane's ---- */
    /* lane 5 long from tick 0; lane 6 a written-in copy's note at step 1, ratcheted (its sub-hit at
     * tick 36, its first hit ended by then): the sub-hit must leave lane 5's note sounding */
    run("0 100 960", "24 90 12", 6, 2, 1, 1, &note);
    most = most_sounding(&left);
    snprintf(m, sizeof m, "a written-in copy's ratchet sub-hit cut another lane's note (ons %d)", count_on());
    HX_ASSERT(count_on() >= 3 && !fell_silent(), m);
    HX_ASSERT(left == 0, "a written-in copy's sub-hit: a note left without its note-off");

    printf("PASS: drum same note cut (two lanes on one note cut each other live, by a hit and by a ratchet "
           "sub-hit, every note ended; a written-in copy's note ends only its own lane's)\n");
    return 0;
}
