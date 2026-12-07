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
 * whole-list fallback), with sections much shorter than the clip's list.
 *
 * And the index must follow a clip that changes while it plays, from paths
 * outside set_param: a print landing blocks later on the render thread, a
 * scene bake job landing the same way, and a slot's note-off changing a
 * recorded note's gate.
 *
 * The note counts are exact: built with -DSEQ_NB_STEPS=256 (a whole scan,
 * the index compiled out) the test checks the same numbers. */
#ifndef SEQ_NB_STEPS
#define SEQ_NB_STEPS 16
#endif
#ifndef SEQ_NB_VERIFY
#define SEQ_NB_VERIFY 1
#endif
#include "harness.h"

/* exact counts, the same with the index and with a whole scan */
#ifndef N61
#define N61 1
#define N62 2
#define N63 2
#define NSLOT 7
#endif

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
#define INDEXED (SEQ_NB_MAX > 1)
    HX_ASSERT(!INDEXED || SEQ_NB_MAX == 16, "the test needs 1-bar sections");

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
        hx_set_param(h, "t1_quantize", "100");
        HX_ASSERT(inst->tracks[1].pfx.quantize == 100, "quantize did not reach the track");
        play(h, 4);
        HX_ASSERT(ons(60) == 1, "a note quantized onto the next bar's first step played once");
        HX_ASSERT(ons(70) == 8, "the filler played: 8 per pitch over 4 bars");
#if INDEXED
        note_index_t *x = &inst->tracks[1].nidx;
        HX_ASSERT(x->cl == cl && !x->whole, "the index was built and used, not the whole-list fallback");
        int most = 0;
        for (int b = 0; b < SEQ_NB_MAX; b++)
            if (x->start[b + 1] - x->start[b] > most) most = x->start[b + 1] - x->start[b];
        HX_ASSERT(most <= 20, "a section holds about a bar's notes, not the clip's 65");
#endif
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
        play(h, 4);
        if (getenv("NB_DUMP")) printf("62=%d 63=%d\n", ons(62), ons(63));
        HX_ASSERT(ons(62) == N62, "reversed, a note plays from its end in the next section");
        HX_ASSERT(ons(63) == N63, "reversed, a note past the window plays on its last tick");
#if INDEXED
        HX_ASSERT(inst->tracks[1].nidx.arev == 1 && !inst->tracks[1].nidx.whole,
                  "the index was built for audio reverse");
#endif
        hx_destroy(h);
    }

    /* ---- the top half step rounds to step 0 ---- */
    {
        hx_t *h = begin(256);
        seq8_instance_t *inst = (seq8_instance_t *)h->inst;
        clip_t *cl = &inst->tracks[1].clips[0];
        uint32_t tps = cl->ticks_per_step;
        clip_insert_note(cl, 255 * tps + tps / 2 + 2, 6, 61, 100);
        hx_set_param(h, "t1_quantize", "50");    /* step 0's grid is 0: half-way pulls it to mid-clip */
        play(h, 17);
        if (getenv("NB_DUMP")) printf("61=%d\n", ons(61));
        HX_ASSERT(ons(61) == N61, "a note in the clip's top half step plays (at step 0 pulled to mid-clip)");
        hx_destroy(h);
    }

    /* ---- a print lands blocks later, on the render thread, while it plays ---- */
    {
        hx_t *h = begin(32);
        seq8_instance_t *inst = (seq8_instance_t *)h->inst;
        seq8_track_t *tr = &inst->tracks[1];
        clip_t *cl = &tr->clips[0];
        uint32_t tps = cl->ticks_per_step;
        hx_set_param(h, "t1_route", "schwung");
        hx_set_param(h, "t1_fxpost", "1");
        clip_insert_note(cl, 20 * tps, 6, 67, 100);   /* index 0: bar 2 */
        clip_insert_note(cl,  2 * tps, 6, 60, 100);   /* index 1: bar 1 */
        hx_set_param(h, "t1_launch_clip", "0");
        hx_set_param(h, "transport", "play");
        hx_render(h, 200);
        hx_stub_mfo_hold(1);
        hx_set_param(h, "print_offline", "1 0 1 0");
        hx_render(h, 50);
        hx_stub_mfo_hold(0);
        hx_render(h, 1400);            /* the job lands; two bars with no set_param or MIDI in */
        HX_ASSERT(cl->note_count == 2 && cl->notes[0].tick == 2 * tps && cl->notes[1].tick == 20 * tps,
                  "control: the print rewrote the clip in a new order, same count");
        HX_ASSERT(tr->clip_playing, "control: still playing after the print");
        /* SEQ_NB_VERIFY aborts above if the index went stale */
        hx_destroy(h);
    }

    /* ---- a scene bake job lands blocks later, on the render thread, while it
     * plays: a grown clip baked 1x, its notes in a new order, the same count
     * and length (nothing else for the index to notice) ---- */
    {
        hx_t *h = begin(128);
        seq8_instance_t *inst = (seq8_instance_t *)h->inst;
        seq8_track_t *tr = &inst->tracks[1];
        clip_t *cl = &tr->clips[0];
        HX_ASSERT(clip_grow(cl, 512), "setup: grown");
        hx_set_param(h, "t1_c0_length", "512");
        uint32_t tps = cl->ticks_per_step;
        char v[32] = "";
        hx_set_param(h, "t1_route", "schwung");
        clip_insert_note(cl, 20 * tps, 6, 67, 100);   /* index 0: bar 2 */
        clip_insert_note(cl,  2 * tps, 6, 60, 100);   /* index 1: bar 1 */
        hx_set_param(h, "t1_launch_clip", "0");
        hx_set_param(h, "transport", "play");
        hx_render(h, 200);
        hx_set_param(h, "bake_scene", "0 1 0 0 77");           /* a grown clip in the row: a job */
        for (int k = 0; k < 400 && strcmp(v, "77 1"); k++) { hx_render(h, 1); hx_get_param(h, "bake_ready", v, sizeof v); }
        HX_ASSERT(!strcmp(v, "77 1") && cl->length == 512 && cl->note_count == 2
                  && cl->notes[0].tick == 2 * tps && cl->notes[1].tick == 20 * tps,
                  "control: the scene bake landed as a job, the notes in a new order, same count and length");
        hx_render(h, 1400);            /* two bars with no set_param or MIDI in */
        HX_ASSERT(tr->clip_playing, "control: still playing after the bake");
        /* SEQ_NB_VERIFY aborts above if the index went stale */
        hx_destroy(h);
    }

    /* ---- a slot's note-off sets a recorded note's gate, reversed playback ---- */
    {
        hx_t *h = begin(32);
        seq8_instance_t *inst = (seq8_instance_t *)h->inst;
        clip_t *cl = &inst->tracks[1].clips[0];
        hx_set_param(h, "t1_route", "schwung");
        hx_set_param(h, "t1_c0_dir", "2");     /* Pingpong */
        cl->playback_audio_reverse = 1;
        inst->active_track = 1;
        hx_set_param(h, "t1_launch_clip", "0");
        hx_set_param(h, "transport", "play");
        hx_render(h, 40);
        hx_set_param(h, "t1_recording", "1");
        hx_render(h, 60);
        const uint8_t on[3] = { 0x90, 60, 97 }, off[3] = { 0x80, 60, 0 };
        move_plugin_slot_midi_v1(h->inst, 1, on, 3);
        hx_render(h, 43 * 18);
        move_plugin_slot_midi_v1(h->inst, 1, off, 3);   /* the gate grows: its end moves to bar 2 */
        const note_t *n = &cl->notes[cl->note_count - 1];
        HX_ASSERT(n->pitch == 60 && (n->tick + n->gate) / (16 * cl->ticks_per_step) == 1
                  && n->tick / (16 * cl->ticks_per_step) == 0,
                  "control: recorded in bar 1, its end in bar 2");
        hx_clear_capture(h);
        hx_render(h, 43 * 64 * 4);     /* four pingpong cycles; nothing else reaches the engine */
        int k = 0;
        for (int i = 0; i < hx_stub_event_count(); i++) {
            const hx_midi_event *e = hx_stub_event(i);
            if (e->kind == HX_PARAM_SET) continue;
            if ((e->bytes[1] & 0xF0) == 0x90 && e->bytes[3] > 0 && e->bytes[2] == 60) k++;
        }
        if (getenv("NB_DUMP")) printf("slot=%d\n", k);
        HX_ASSERT(k == NSLOT, "the recorded note plays from its new end, as a whole scan plays it");
        hx_destroy(h);
    }

    printf("PASS: note sections (quantize across a bar line, audio reverse from the end and past "
           "the window, the top half step; sections hold a bar's notes)\n");
    return 0;
}
