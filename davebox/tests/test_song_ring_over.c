/* tests/test_song_ring_over.c — a note held across a section boundary is one
 * note: it keeps sounding into the next section and its note-off lands where
 * its own gate says, whatever that section holds. Anything the user does to end
 * the song's flow (a jump, a stop, a hand launch or stop) ends it instead.
 *
 * Every note is made the way the device makes it: step toggle + step gate. The
 * sections that follow hold a note on their first step on purpose. A note-on
 * drains the track's queued events (delay retrigger), so a note-off that was
 * merely queued at the boundary came out THERE, and an empty next clip hides
 * that entirely. */
#include "song_test_util.h"

typedef struct { uint32_t tick; uint8_t note, on; } ro_ev_t;
static ro_ev_t ro_ev[4096];
static int ro_n, ro_seen;
/* The tracks under test play out of USB-A, so a stop's note-off sweep of the
 * chain slots is not counted as theirs. POST listens at the module instead. */
static hx_midi_kind ro_kind = HX_MIDI_EXTERNAL;

static void ro_reset(hx_t *h) { hx_clear_capture(h); ro_n = ro_seen = 0; }
static void ro_drain(uint32_t tick) {
    for (; ro_seen < hx_stub_event_count(); ro_seen++) {
        const hx_midi_event *e = hx_stub_event(ro_seen);
        uint8_t st = e->bytes[1] & 0xF0;
        if (e->kind != ro_kind || (st != 0x80 && st != 0x90) || ro_n >= 4096) continue;
        ro_ev[ro_n].tick = tick;
        ro_ev[ro_n].note = e->bytes[2] & 0x7F;
        ro_ev[ro_n].on   = (st == 0x90 && e->bytes[3] > 0);
        ro_n++;
    }
}
static void ro_run(hx_t *h, uint32_t tick) {
    seq8_instance_t *inst = (seq8_instance_t *)h->inst;
    int guard = 400000;
    while (inst->playing && song_now(h) < tick && guard-- > 0) {
        hx_render(h, 1);
        ro_drain(song_now(h) ? song_now(h) - 1 : 0);
    }
    HX_ASSERT(guard > 0, "the clock did not reach the tick");
}
static void ro_flush(hx_t *h) {
    uint32_t t = song_now(h);
    for (int i = 0; i < 64; i++) { hx_render(h, 1); ro_drain(t); }
}
/* The tick of the nth (0-based) on or off of a pitch, or -1. */
static int ro_at(uint8_t note, int on, int nth) {
    for (int i = 0; i < ro_n; i++)
        if (ro_ev[i].note == note && ro_ev[i].on == on && nth-- == 0) return (int)ro_ev[i].tick;
    return -1;
}
static int ro_count(uint8_t note, int on) {
    int c = 0;
    for (int i = 0; i < ro_n; i++) if (ro_ev[i].note == note && ro_ev[i].on == on) c++;
    return c;
}
/* Every note-on has a note-off after it, pitch by pitch, in order. */
static void ro_no_hang(const char *what) {
    int held[128] = {0};
    char m[160];
    for (int i = 0; i < ro_n; i++) {
        if (ro_ev[i].on) held[ro_ev[i].note]++;
        else if (held[ro_ev[i].note] > 0) held[ro_ev[i].note]--;
    }
    for (int p = 0; p < 128; p++) if (held[p]) {
        snprintf(m, sizeof m, "%s: pitch %d left hanging", what, p);
        HX_ASSERT(0, m);
    }
}
static void ro_tick(int got, int want, const char *what) {
    char m[160];
    snprintf(m, sizeof m, "%s: tick %d, want %d", what, got, want);
    HX_ASSERT(got == want, m);
}

static hx_t *ro_new(void) {
    hx_t *h = hx_create(NULL);
    HX_NO_LEAD(h);
    hx_set_param(h, "t1_route", "external");
    return h;
}
static void ro_note(hx_t *h, int t, int c, int step, int pitch, int gate) {
    char k[48], v[16];
    song_note(h, t, c, step, pitch);
    snprintf(k, sizeof k, "t%d_c%d_step_%d_gate", t, c, step);
    snprintf(v, sizeof v, "%d", gate);
    hx_set_param(h, k, v);
}
static void ro_stop(hx_t *h) { hx_set_param(h, "transport", "stop"); ro_flush(h); }

#define ON_12   (12u * TICKS_PER_STEP)   /* 288 */
#define OFF_300 ((int)(ON_12 + 300u))    /* 588 */

int main(void) {
    hx_t *h;
    seq8_instance_t *inst;

    /* Into a next clip that plays on its first step: the device's case. */
    h = ro_new(); inst = (seq8_instance_t *)h->inst;
    ro_note(h, 1, 0, 12, 60, 300);
    ro_note(h, 1, 1, 0, 67, 48);
    song_fill(h, 2);
    ro_reset(h);
    song_play_from(h, 0);
    ro_run(h, OFF_300 - 2);
    ro_tick(ro_at(60, 1, 0), (int)ON_12, "control: the long note starts on step 12");
    ro_tick(ro_at(67, 1, 0), (int)SONG_BAR, "control: the next section's note played");
    HX_ASSERT(ro_count(60, 0) == 0, "the long note was cut before its gate ended");
    ro_run(h, OFF_300 + 4);
    ro_tick(ro_at(60, 0, 0), OFF_300, "into a next clip: the note-off");
    HX_ASSERT(inst->tracks[1].carry_count == 0, "the carry list kept a finished note");
    ro_stop(h);
    ro_no_hang("into a next clip");
    hx_destroy(h);

    /* Into a silent cell: the track plays nothing, the note still finishes. */
    h = ro_new();
    ro_note(h, 1, 0, 12, 60, 300);
    song_fill(h, 2);
    hx_set_param(h, "song_c1_1", "-");
    ro_reset(h);
    song_play_from(h, 0);
    ro_run(h, OFF_300 + 4);
    ro_tick(ro_at(60, 0, 0), OFF_300, "into a silent cell: the note-off");
    ro_stop(h);
    ro_no_hang("into a silent cell");
    hx_destroy(h);

    /* Across a loop wrap, which is a boundary the song crosses by itself. */
    h = ro_new();
    ro_note(h, 1, 0, 12, 60, 300);
    song_fill(h, 1);
    hx_set_param(h, "song_loop", "0 0");
    hx_set_param(h, "song_loop_on", "1");
    ro_reset(h);
    song_play_from(h, 0);
    ro_run(h, 2 * SONG_BAR + ON_12 + 4);
    ro_tick(ro_at(60, 0, 0), OFF_300, "across a loop wrap: the note-off");
    ro_tick(ro_at(60, 1, 1), (int)(SONG_BAR + ON_12), "control: the loop played it again");
    ro_stop(h);
    ro_no_hang("across a loop wrap");
    hx_destroy(h);

    /* Across two boundaries. */
    h = ro_new();
    ro_note(h, 1, 0, 12, 60, 500);
    ro_note(h, 1, 1, 0, 67, 48);
    ro_note(h, 1, 2, 0, 69, 48);
    song_fill(h, 3);
    ro_reset(h);
    song_play_from(h, 0);
    ro_run(h, ON_12 + 504);
    ro_tick(ro_at(60, 0, 0), (int)ON_12 + 500, "across two boundaries: the note-off");
    ro_stop(h);
    ro_no_hang("across two boundaries");
    hx_destroy(h);

    /* The same pitch on the next section's first step, delay retrigger on and
     * off: the old note ends as the new one starts, and the new one keeps its
     * own full gate. */
    for (int retrig = 1; retrig >= 0; retrig--) {
        h = ro_new(); inst = (seq8_instance_t *)h->inst;
        ro_note(h, 1, 0, 12, 60, 300);
        ro_note(h, 1, 1, 0, 60, 48);
        inst->tracks[1].clips[0].pfx_params.delay_retrig = retrig;
        inst->tracks[1].clips[1].pfx_params.delay_retrig = retrig;
        song_fill(h, 2);
        ro_reset(h);
        song_play_from(h, 0);
        ro_run(h, SONG_BAR + 100);
        HX_ASSERT(ro_count(60, 1) == 2, "same pitch: the new note was not struck");
        ro_tick(ro_at(60, 1, 1), (int)SONG_BAR, "same pitch: the new note-on");
        ro_tick(ro_at(60, 0, 0), (int)SONG_BAR, "same pitch: the old note's off");
        ro_tick(ro_at(60, 0, 1), (int)SONG_BAR + 48, "same pitch: the new note keeps its gate");
        {   /* the off goes out before the on */
            int first_off = -1, second_on = -1, seen_on = 0;
            for (int i = 0; i < ro_n; i++) {
                if (ro_ev[i].note != 60) continue;
                if (!ro_ev[i].on && first_off < 0) first_off = i;
                if (ro_ev[i].on && ++seen_on == 2) second_on = i;
            }
            HX_ASSERT(first_off >= 0 && first_off < second_on, "same pitch: the off came after the new on");
        }
        ro_run(h, OFF_300 + 8);
        HX_ASSERT(ro_count(60, 0) == 2, "same pitch: the old note's off fired a second time");
        ro_stop(h);
        ro_no_hang("same pitch");
        hx_destroy(h);
    }

    /* The new note outlasts the old one's gate. The old note's end must not
     * touch it: closed through the new note's record, its off would be queued
     * and the next note-on on the track (step 9) would drain it early. */
    h = ro_new();
    ro_note(h, 1, 0, 12, 60, 300);
    ro_note(h, 1, 1, 0, 60, 350);
    ro_note(h, 1, 1, 9, 67, 24);
    song_fill(h, 2);
    hx_set_param(h, "song_b1", "2");
    ro_reset(h);
    song_play_from(h, 0);
    ro_run(h, SONG_BAR + 360);
    ro_tick(ro_at(67, 1, 0), (int)SONG_BAR + 216, "control: the later note played");
    ro_tick(ro_at(60, 0, 0), (int)SONG_BAR, "same pitch, longer: the old note's off");
    ro_tick(ro_at(60, 0, 1), (int)SONG_BAR + 350, "same pitch, longer: the new note keeps its gate");
    ro_stop(h);
    ro_no_hang("same pitch, longer");
    hx_destroy(h);

    /* A jump is not a boundary the song crossed by itself: it silences, both
     * a note still inside its section and one already carried. */
    h = ro_new(); inst = (seq8_instance_t *)h->inst;
    ro_note(h, 1, 0, 12, 60, 1000);
    song_fill(h, 3);
    ro_reset(h);
    song_play_from(h, 0);
    ro_run(h, SONG_BAR - 10);
    hx_set_param(h, "song_jump", "2");
    ro_run(h, SONG_BAR + 4);
    ro_tick(ro_at(60, 0, 0), (int)SONG_BAR, "a jump: the sounding note");
    HX_ASSERT(inst->tracks[1].carry_count == 0, "a jump carried a note");
    ro_stop(h);
    ro_no_hang("a jump");
    hx_destroy(h);

    h = ro_new(); inst = (seq8_instance_t *)h->inst;
    ro_note(h, 1, 0, 12, 60, 1000);
    song_fill(h, 3);
    ro_reset(h);
    song_play_from(h, 0);
    ro_run(h, SONG_BAR + 10);
    HX_ASSERT(inst->tracks[1].carry_count == 1 && ro_count(60, 0) == 0, "control: the note is carried");
    hx_set_param(h, "song_jump", "0");
    ro_run(h, 2 * SONG_BAR + 4);
    ro_tick(ro_at(60, 0, 0), (int)(2 * SONG_BAR), "a jump: the carried note");
    ro_stop(h);
    ro_no_hang("a jump, carried");
    hx_destroy(h);

    /* A transport stop silences a carried note there and then. */
    h = ro_new(); inst = (seq8_instance_t *)h->inst;
    ro_note(h, 1, 0, 12, 60, 1000);
    song_fill(h, 3);
    ro_reset(h);
    song_play_from(h, 0);
    ro_run(h, SONG_BAR + 10);
    HX_ASSERT(ro_count(60, 0) == 0, "control: still sounding before the stop");
    ro_stop(h);
    HX_ASSERT(ro_count(60, 0) == 1 && ro_at(60, 0, 0) <= (int)SONG_BAR + 11, "a stop left the carried note sounding");
    HX_ASSERT(inst->tracks[1].carry_count == 0, "a stop left the carry list full");
    ro_no_hang("a stop");
    hx_destroy(h);

    /* The song's own end is a transport stop. */
    h = ro_new(); inst = (seq8_instance_t *)h->inst;
    ro_note(h, 1, 0, 12, 60, 1000);
    song_fill(h, 1);
    ro_reset(h);
    song_play_from(h, 0);
    ro_run(h, SONG_BAR + 8);
    HX_ASSERT(!inst->playing, "control: the song ended");
    ro_flush(h);
    HX_ASSERT(ro_count(60, 0) == 1 && ro_at(60, 0, 0) <= (int)SONG_BAR + 1, "the song's end left the note sounding");
    ro_no_hang("the song's end");
    hx_destroy(h);

    /* A hand launch on the track silences its carried note. */
    h = ro_new(); inst = (seq8_instance_t *)h->inst;
    ro_note(h, 1, 0, 12, 60, 1000);
    song_fill(h, 2);
    hx_set_param(h, "song_b1", "4");
    ro_reset(h);
    song_play_from(h, 0);
    ro_run(h, SONG_BAR + 10);
    HX_ASSERT(inst->tracks[1].carry_count == 1, "control: the note is carried");
    hx_set_param(h, "t1_launch_clip", "3");
    ro_run(h, 3 * SONG_BAR);
    HX_ASSERT(ro_count(60, 0) == 1 && ro_at(60, 0, 0) <= (int)(2 * SONG_BAR), "a hand launch left the carried note sounding");
    HX_ASSERT(inst->tracks[1].carry_count == 0, "a hand launch left it on the list");
    ro_stop(h);
    ro_no_hang("a hand launch");
    hx_destroy(h);

    /* A QUANTIZED hand launch: it lands in the render path, on its bar line. */
    h = ro_new(); inst = (seq8_instance_t *)h->inst;
    ro_note(h, 1, 0, 12, 60, 1000);
    song_fill(h, 2);
    hx_set_param(h, "song_b1", "4");
    hx_set_param(h, "launch_quant", "5");
    ro_reset(h);
    song_play_from(h, 0);
    ro_run(h, SONG_BAR + 10);
    HX_ASSERT(inst->tracks[1].carry_count == 1, "control: the note is carried");
    hx_set_param(h, "t1_launch_clip", "3");
    ro_run(h, 2 * SONG_BAR - 2);
    HX_ASSERT(ro_count(60, 0) == 0, "control: a quantized launch waits for its bar");
    ro_run(h, 2 * SONG_BAR + 4);
    ro_tick(ro_at(60, 0, 0), (int)(2 * SONG_BAR), "a quantized hand launch: the carried note");
    ro_stop(h);
    ro_no_hang("a quantized hand launch");
    hx_destroy(h);

    /* ...and so does a hand stop, at the bar line it lands on. */
    h = ro_new(); inst = (seq8_instance_t *)h->inst;
    ro_note(h, 1, 0, 12, 60, 1000);
    song_fill(h, 2);
    hx_set_param(h, "song_b1", "4");
    ro_reset(h);
    song_play_from(h, 0);
    ro_run(h, SONG_BAR + 10);
    hx_set_param(h, "t1_stop_at_end", "1");
    ro_run(h, 2 * SONG_BAR + 4);
    ro_tick(ro_at(60, 0, 0), (int)(2 * SONG_BAR), "a hand stop: the carried note");
    ro_stop(h);
    ro_no_hang("a hand stop");
    hx_destroy(h);

    /* A drum lane: its note carries, a new hit on the lane ends it cleanly. */
    h = ro_new(); inst = (seq8_instance_t *)h->inst;
    {
        seq8_track_t *t0 = &inst->tracks[0];
        uint8_t pitch;
        hx_set_param(h, "t0_route", "external");
        HX_ASSERT(t0->pad_mode == PAD_MODE_DRUM, "control: track 1 is a drum track");
        hx_set_param(h, "t0_l0_step_12_toggle", "100");
        hx_set_param(h, "t0_l0_step_12_gate", "300");
        pitch = dl_r(t0->drum_clips[0], 0)->midi_note;
        song_fill(h, 3);
        ro_reset(h);
        song_play_from(h, 0);
        ro_run(h, SONG_BAR + 2);
        HX_ASSERT(t0->carry_count == 1 && ro_count(pitch, 0) == 0, "a drum note was not carried");
        ro_run(h, OFF_300 + 4);
        ro_tick(ro_at(pitch, 0, 0), OFF_300, "a drum lane: the note-off");
        ro_stop(h);
        ro_no_hang("a drum lane");
    }
    hx_destroy(h);

    h = ro_new(); inst = (seq8_instance_t *)h->inst;
    {
        seq8_track_t *t0 = &inst->tracks[0];
        uint8_t pitch;
        hx_set_param(h, "t0_route", "external");
        hx_set_param(h, "t0_l0_step_12_toggle", "100");
        hx_set_param(h, "t0_l0_step_12_gate", "300");
        pitch = dl_r(t0->drum_clips[0], 0)->midi_note;
        t0->active_clip = 1;
        hx_set_param(h, "t0_l0_step_0_toggle", "100");
        hx_set_param(h, "t0_l0_step_0_gate", "350");
        t0->active_clip = 0;
        song_fill(h, 2);
        ro_reset(h);
        song_play_from(h, 0);
        hx_set_param(h, "song_b1", "2");
        ro_run(h, SONG_BAR + 354);
        HX_ASSERT(ro_count(pitch, 1) == 2, "a drum lane's next hit was not struck");
        ro_tick(ro_at(pitch, 0, 0), (int)SONG_BAR, "a drum lane's new hit ends the carried one");
        ro_tick(ro_at(pitch, 0, 1), (int)SONG_BAR + 350, "a drum lane's new hit keeps its gate");
        ro_stop(h);
        ro_no_hang("a drum lane, same lane");
    }
    hx_destroy(h);

    /* Harmony: every copy carries and ends together. */
    h = ro_new();
    ro_note(h, 1, 0, 12, 60, 300);
    ro_note(h, 1, 1, 0, 72, 48);
    hx_set_param(h, "t1_harm_interval1", "7");
    song_fill(h, 2);
    ro_reset(h);
    song_play_from(h, 0);
    ro_run(h, OFF_300 + 4);
    HX_ASSERT(ro_at(67, 1, 0) == (int)ON_12, "control: the harmony sounded");
    ro_tick(ro_at(60, 0, 0), OFF_300, "harmony: the root's note-off");
    ro_tick(ro_at(67, 0, 0), OFF_300, "harmony: the copy's note-off");
    ro_stop(h);
    ro_no_hang("harmony");
    hx_destroy(h);

    /* MIDI delay: the note and its echoes all close. */
    h = ro_new();
    ro_note(h, 1, 0, 12, 60, 300);
    ro_note(h, 1, 1, 0, 72, 48);
    hx_set_param(h, "t1_delay_level", "100");
    hx_set_param(h, "t1_delay_repeats", "2");
    song_fill(h, 2);
    ro_reset(h);
    song_play_from(h, 0);
    ro_run(h, 3 * SONG_BAR);
    HX_ASSERT(ro_count(60, 0) >= 1 && ro_at(60, 0, 0) >= OFF_300, "delay: the note was cut before its gate");
    ro_stop(h);
    ro_no_hang("delay");
    hx_destroy(h);

    /* A clip with SEQ ARP on: the arp owns its held notes and restarts with the
     * section, so they end at the boundary rather than arpeggiating on. */
    h = ro_new(); inst = (seq8_instance_t *)h->inst;
    ro_note(h, 1, 0, 12, 60, 300);
    hx_set_param(h, "t1_seq_arp_style", "1");
    song_fill(h, 2);
    ro_reset(h);
    song_play_from(h, 0);
    ro_run(h, SONG_BAR - 1);
    HX_ASSERT(ro_count(60, 1) >= 1, "control: the arp played");
    ro_run(h, SONG_BAR + 2);
    {
        int ons = ro_count(60, 1);
        HX_ASSERT(inst->tracks[1].carry_count == 0, "an arp's note was carried");
        ro_run(h, OFF_300 + 4);
        HX_ASSERT(ro_count(60, 1) == ons, "the arp kept playing a note from the last section");
    }
    ro_stop(h);
    ro_no_hang("seq arp");
    hx_destroy(h);

    /* A plain note carried INTO a clip with SEQ ARP on: its off still reaches
     * the instrument, on time, past the arp. */
    h = ro_new(); inst = (seq8_instance_t *)h->inst;
    ro_note(h, 1, 0, 12, 60, 300);
    inst->tracks[1].clips[1].pfx_params.seq_arp_style = 1;
    song_fill(h, 2);
    ro_reset(h);
    song_play_from(h, 0);
    ro_run(h, OFF_300 + 4);
    ro_tick(ro_at(60, 0, 0), OFF_300, "into an arp clip: the note-off");
    ro_stop(h);
    ro_no_hang("into an arp clip");
    hx_destroy(h);

    /* Ratchets on the last step: every sub-hit closes. */
    h = ro_new();
    ro_note(h, 1, 0, 15, 60, 12);
    hx_set_param(h, "t1_c0_step_15_ratch", "2");
    ro_note(h, 1, 1, 0, 67, 48);
    song_fill(h, 2);
    ro_reset(h);
    song_play_from(h, 0);
    ro_run(h, SONG_BAR + 60);
    HX_ASSERT(ro_count(60, 1) == 2 && ro_count(60, 0) == 2, "ratchet: a sub-hit lost its pair");
    ro_stop(h);
    ro_no_hang("ratchet");
    hx_destroy(h);

    /* POST: the note is in the module, and its off reaches the module on time. */
    h = hx_create(NULL); inst = (seq8_instance_t *)h->inst;
    HX_NO_LEAD(h);
    hx_set_param(h, "t1_route", "schwung");
    hx_set_param(h, "t1_fxpost", "1");
    ro_kind = HX_MIDI_INTERNAL;
    ro_note(h, 1, 0, 12, 60, 300);
    ro_note(h, 1, 1, 0, 67, 48);
    song_fill(h, 2);
    ro_reset(h);
    song_play_from(h, 0);
    ro_run(h, OFF_300 + 4);
    ro_tick(ro_at(60, 0, 0), OFF_300, "POST: the note-off into the module");
    ro_stop(h);
    ro_no_hang("POST");
    ro_kind = HX_MIDI_EXTERNAL;
    hx_destroy(h);

    /* A Slicer's chop is held by the same record. */
    h = ro_new(); inst = (seq8_instance_t *)h->inst;
    {
        seq8_track_t *t1 = &inst->tracks[1];
        uint8_t p = AU_NOTE_BASE;
        t1->pad_mode = PAD_MODE_SLICER;
        ro_note(h, 1, 0, 12, p, 300);
        song_fill(h, 2);
        ro_reset(h);
        song_play_from(h, 0);
        ro_run(h, OFF_300 - 4);
        HX_ASSERT(t1->carry_count == 1 && t1->pfx.active_notes[p].active, "a Slicer note was not carried");
        ro_run(h, OFF_300 + 4);
        HX_ASSERT(t1->carry_count == 0 && !t1->pfx.active_notes[p].active, "a Slicer note did not end on time");
        ro_stop(h);
    }
    hx_destroy(h);

    /* A Move instrument: its note-off has to come from render, also when a
     * stop (a set_param) is what ends the carried note. */
    h = hx_create(NULL); inst = (seq8_instance_t *)h->inst;
    HX_NO_LEAD(h);
    hx_set_param(h, "t1_route", "move");
    ro_kind = HX_MIDI_INJECT;
    ro_note(h, 1, 0, 12, 60, 300);
    ro_note(h, 1, 1, 0, 67, 48);
    song_fill(h, 2);
    ro_reset(h);
    song_play_from(h, 0);
    ro_run(h, OFF_300 + 4);
    ro_tick(ro_at(60, 0, 0), OFF_300, "a Move track: the note-off");
    ro_stop(h);
    ro_no_hang("a Move track");
    hx_destroy(h);

    h = hx_create(NULL); inst = (seq8_instance_t *)h->inst;
    HX_NO_LEAD(h);
    hx_set_param(h, "t1_route", "move");
    ro_note(h, 1, 0, 12, 60, 1000);
    song_fill(h, 3);
    ro_reset(h);
    song_play_from(h, 0);
    ro_run(h, SONG_BAR + 10);
    HX_ASSERT(inst->tracks[1].carry_count == 1 && ro_count(60, 0) == 0, "control: carried on a Move track");
    hx_set_param(h, "transport", "stop");
    ro_drain(song_now(h));
    HX_ASSERT(ro_count(60, 0) == 0, "a Move note-off went out from set_param, where it frees no voice");
    ro_flush(h);
    HX_ASSERT(ro_count(60, 0) == 1, "a stop left a Move voice holding the carried note");
    ro_kind = HX_MIDI_EXTERNAL;
    hx_destroy(h);

    /* The baseline: with no song the same note runs its whole gate. */
    h = ro_new(); inst = (seq8_instance_t *)h->inst;
    ro_note(h, 1, 0, 12, 60, 300);
    hx_set_param(h, "t1_launch_clip", "0");
    ro_reset(h);
    hx_set_param(h, "transport", "play");
    ro_run(h, OFF_300 + 4);
    ro_tick(ro_at(60, 0, 0), OFF_300, "no song: the note-off");
    HX_ASSERT(inst->tracks[1].carry_count == 0, "a project with no song used the carry list");
    ro_stop(h);
    hx_destroy(h);

    /* A full list: a note that cannot be carried ends at the boundary, and
     * nothing hangs. */
    h = ro_new(); inst = (seq8_instance_t *)h->inst;
    {
        seq8_track_t *t1 = &inst->tracks[1];
        ro_note(h, 1, 0, 12, 60, 300);
        ro_note(h, 1, 1, 0, 67, 48);
        song_fill(h, 2);
        ro_reset(h);
        song_play_from(h, 0);
        ro_run(h, SONG_BAR - 4);
        for (int i = 0; i < SONG_CARRY_MAX; i++) {
            t1->carry[i].pitch = (uint8_t)(90 + i % 30);
            t1->carry[i].lane_idx = 0xFF;
            t1->carry[i].ticks_remaining = 5000;
        }
        t1->carry_count = SONG_CARRY_MAX;
        ro_run(h, SONG_BAR + 4);
        ro_tick(ro_at(60, 0, 0), (int)SONG_BAR, "a full list: the note that did not fit");
        HX_ASSERT(t1->carry_count == SONG_CARRY_MAX, "a full list overflowed");
        ro_stop(h);
        HX_ASSERT(t1->carry_count == 0, "a stop did not empty a full list");
        ro_no_hang("a full list");
    }
    hx_destroy(h);

    /* A panic empties the list: a note it swept must not fire an off later. */
    h = ro_new(); inst = (seq8_instance_t *)h->inst;
    ro_note(h, 1, 0, 12, 60, 1000);
    song_fill(h, 3);
    ro_reset(h);
    song_play_from(h, 0);
    ro_run(h, SONG_BAR + 10);
    HX_ASSERT(inst->tracks[1].carry_count == 1, "control: the note is carried");
    send_panic(inst);
    HX_ASSERT(inst->tracks[1].carry_count == 0, "a panic left the carry list");
    ro_stop(h);
    hx_destroy(h);

    printf("PASS: a note rings over a section boundary\n");
    return 0;
}
