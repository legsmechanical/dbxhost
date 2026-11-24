/* tests/test_note_sections.c — the note index by section.
 *
 * A long clip lists its notes per section so a tick checks only the notes
 * that could play there. Today every clip fits in one 256-step section, so
 * this test builds with 1-bar sections and SEQ_NB_VERIFY: each tick the index
 * is checked against a whole scan and a miss aborts the run. The cases are
 * the ones that move a note out of the section it starts in:
 *   - quantize pulling a note across a bar line onto the next bar's first step
 *   - audio reverse playing a note from its end, in a later section
 *   - audio reverse playing a note that starts past the loop window on the
 *     window's last tick
 *   - a note in the top half step of the clip, which rounds to step 0
 * Each must still play, and the index must really be in use (not the
 * whole-list fallback), with sections much shorter than the clip's list. */
#ifndef SEQ_NB_STEPS
#define SEQ_NB_STEPS 16
#endif
#ifndef SEQ_NB_VERIFY
#define SEQ_NB_VERIFY 1
#endif
#include "harness.h"

static int ons(int pitch) {
    int k = 0;
    for (int i = 0; i < hx_stub_event_count(); i++) {
        const hx_midi_event *e = hx_stub_event(i);
        if (e->kind != HX_MIDI_INJECT) continue;
        if ((e->bytes[1] & 0xF0) == 0x90 && e->bytes[3] > 0 && e->bytes[2] == pitch) k++;
    }
    return k;
}

/* blocks for n bars at 120 BPM */
static int bars(int n) { return (int)(n * 4 * 60.0 / 120.0 * 44100.0 / 128.0); }

static hx_t *begin(int len) {
    hx_t *h = hx_create(NULL);
    HX_ASSERT(h, "create failed");
    hx_set_param(h, "bpm", "120");
    hx_set_bpm(h, 120.0f);
    char v[16]; snprintf(v, sizeof v, "%d", len);
    hx_set_param(h, "t1_c0_length", v);        /* before the notes: a length change rebuilds them */
    return h;
}

static void play(hx_t *h, int nbars) {
    hx_clear_capture(h);
    hx_set_param(h, "t1_launch_clip", "0");
    hx_set_param(h, "transport", "play");
    hx_render(h, bars(nbars));
    hx_set_param(h, "transport", "stop");
    hx_render(h, 40);
}

int main(void) {
    HX_ASSERT(SEQ_NB_MAX == 16, "the test needs 1-bar sections");

    /* ---- quantize across a bar line, and a busy clip ---- */
    {
        hx_t *h = begin(64);
        seq8_instance_t *inst = (seq8_instance_t *)h->inst;
        clip_t *cl = &inst->tracks[1].clips[0];
        uint32_t tps = cl->ticks_per_step;
        /* 20 ticks into step 15: rounds to step 16, bar 2's first step */
        clip_insert_note(cl, 15 * tps + 20, 1, 60, 100);   /* short: its end stays in bar 1 */
        /* filler: one note every step of all 4 bars, pitches 70.. */
        for (int s = 0; s < 64; s++)
            clip_insert_note(cl, (uint32_t)s * tps, 6, (uint8_t)(70 + (s % 8)), 90);
        inst->note_epoch++;
        hx_set_param(h, "t1_quantize", "100");
        HX_ASSERT(inst->tracks[1].pfx.quantize == 100, "quantize did not reach the track");
        play(h, 4);
        HX_ASSERT(ons(60) == 1, "a note quantized onto the next bar's first step played once");
        HX_ASSERT(ons(70) == 8, "the filler played: 8 per pitch over 4 bars");
        note_index_t *x = &inst->tracks[1].nidx;
        HX_ASSERT(x->cl == cl && !x->whole, "the index was built and used, not the whole-list fallback");
        int most = 0;
        for (int b = 0; b < SEQ_NB_MAX; b++)
            if (x->start[b + 1] - x->start[b] > most) most = x->start[b + 1] - x->start[b];
        HX_ASSERT(most <= 20, "a section holds about a bar's notes, not the clip's 65");
        HX_ASSERT(cl->note_count == 65, "control: the list holds all 65 notes");
        hx_destroy(h);
    }

    /* ---- audio reverse: played from the end; and past the window ---- */
    {
        hx_t *h = begin(32);
        seq8_instance_t *inst = (seq8_instance_t *)h->inst;
        clip_t *cl = &inst->tracks[1].clips[0];
        uint32_t tps = cl->ticks_per_step;
        /* starts in bar 1, ends in bar 2: reversed, it plays from bar 2 */
        clip_insert_note(cl, 2 * tps, (uint16_t)(20 * tps), 62, 100);
        /* starts past the 2-bar window (bar 3): reversed, it plays on the
         * window's last tick, in bar 2 */
        clip_insert_note(cl, 40 * tps, (uint16_t)(2 * tps), 63, 100);
        hx_set_param(h, "t1_c0_dir", "1");     /* Backward */
        cl->playback_audio_reverse = 1;
        inst->note_epoch++;
        play(h, 4);
        HX_ASSERT(ons(62) >= 1, "reversed, a note plays from its end in the next section");
        HX_ASSERT(ons(63) >= 1, "reversed, a note past the window plays on its last tick");
        HX_ASSERT(inst->tracks[1].nidx.arev == 1 && !inst->tracks[1].nidx.whole,
                  "the index was built for audio reverse");
        hx_destroy(h);
    }

    /* ---- the top half step rounds to step 0 ---- */
    {
        hx_t *h = begin(256);
        seq8_instance_t *inst = (seq8_instance_t *)h->inst;
        clip_t *cl = &inst->tracks[1].clips[0];
        uint32_t tps = cl->ticks_per_step;
        clip_insert_note(cl, 255 * tps + tps / 2 + 2, 6, 61, 100);
        inst->note_epoch++;
        hx_set_param(h, "t1_quantize", "50");    /* step 0's grid is 0: half-way pulls it to mid-clip */
        play(h, 17);
        HX_ASSERT(ons(61) >= 1, "a note in the clip's top half step plays (at step 0)");
        hx_destroy(h);
    }

    printf("PASS: note sections (quantize across a bar line, audio reverse from the end and past "
           "the window, the top half step; sections hold a bar's notes)\n");
    return 0;
}
