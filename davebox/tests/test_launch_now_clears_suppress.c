/* tests/test_launch_now_clears_suppress.c — a clip launched (Now, and at a
 * quantized boundary) plays a note a recording left held back for the wrap.
 * Recording into a clip marks each note it writes suppress_until_wrap, so
 * the pass that recorded it does not play it a second time; a clip switched
 * away before it wrapped keeps the mark, and without the launch clearing it
 * the note misses its first pass when the clip comes back. */
#include "harness.h"

static seq8_track_t *T(hx_t *h) { return &((seq8_instance_t *)h->inst)->tracks[1]; }

static int heard(int pitch) {
    for (int i = 0; i < hx_stub_event_count(); i++) {
        const hx_midi_event *e = hx_stub_event(i);
        if ((e->bytes[1] & 0xF0) == 0x90 && e->bytes[2] == pitch && e->bytes[3]) return 1;
    }
    return 0;
}

static void one(int quant) {
    hx_t *h = hx_create(NULL);
    seq8_instance_t *inst;
    char m[160];
    HX_ASSERT(h, "create failed");
    inst = h->inst;
    HX_NO_LEAD(h);
    hx_set_param(h, "t1_c0_step_12_toggle", "60 100");    /* clip A: one note, late in its bar */
    hx_set_param(h, "t1_c1_step_8_toggle", "72 100");     /* clip B */
    HX_ASSERT(T(h)->clips[0].note_count == 1, "setup: clip A has no note");
    T(h)->clips[0].notes[0].suppress_until_wrap = 1;      /* (as a recording leaves it) */
    hx_set_param(h, "transport", "play_focus:1:1");       /* clip B playing */
    hx_render(h, 200);
    HX_ASSERT(inst->playing && T(h)->active_clip == 1 && T(h)->clip_playing, "setup: clip B is not playing");
    if (quant) hx_set_param(h, "launch_quant", "1");      /* 1/16 */
    hx_clear_capture(h);
    hx_set_param(h, "t1_launch_clip", "0");
    if (quant) hx_render(h, 8);                           /* (its 1/16 boundary) */
    /* Now comes in at the song position, ~step 5 of the bar (200 blocks of
     * 128 at 120 BPM): step 12 is in the first pass, before the wrap that
     * would clear the mark anyway */
    HX_ASSERT(T(h)->current_step < 10, "setup: clip A came in too late in its bar");
    hx_render(h, 360);
    HX_ASSERT(T(h)->current_step >= 12 && T(h)->current_step < 16, "setup: not between step 12 and the wrap");
    snprintf(m, sizeof m, "%s: clip A is not playing", quant ? "1/16" : "Now");
    HX_ASSERT(T(h)->active_clip == 0 && T(h)->clip_playing, m);
    snprintf(m, sizeof m, "%s: clip A's held-back note did not play in its first pass", quant ? "1/16" : "Now");
    HX_ASSERT(heard(60), m);
    hx_destroy(h);
}

int main(void) {
    one(0);
    one(1);
    printf("PASS: a launched clip (Now, quantized) plays a note a recording held back for the wrap\n");
    return 0;
}
