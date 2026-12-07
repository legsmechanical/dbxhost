/* tests/test_rec_close_carried.c — a note held while its track's clip changes
 * during a take closes in the clip it began in (ruled intended).
 *
 * The note-on is written into the clip playing when it struck; a Launch Now
 * (or a song section) then changes the clip while it is held. Its release
 * gives that note its gate, as long as it was really held, in the clip it
 * began in, and leaves the new clip's notes alone (main wrote the gate into
 * a matching note of the new clip). Checked, a note struck on clip 0's step
 * 1, clip 1 holding a note of the same pitch on the same step:
 *   - released after a Launch Now to clip 1: clip 0's note has the held
 *     length, clip 1's keeps its own gate
 *   - the take stopped while it is still held: the same */
#include "harness.h"

static note_t *find_note(clip_t *cl, uint8_t pitch, uint32_t tick) {
    for (int i = 0; i < cl->note_count; i++)
        if (cl->notes[i].active && cl->notes[i].pitch == pitch && cl->notes[i].tick == tick) return &cl->notes[i];
    return NULL;
}
static uint32_t now(hx_t *h) {
    seq8_instance_t *I = h->inst;
    return I->global_tick * (uint32_t)TICKS_PER_STEP + I->master_tick_in_step;
}

/* stop_held: end the take while the note is held instead of releasing it */
static void run(int stop_held) {
    char m[200];
    hx_t *h = hx_create(NULL);
    HX_NO_LEAD(h);
    seq8_instance_t *I = h->inst;
    seq8_track_t *tr = &I->tracks[1];
    hx_set_param(h, "t1_c0_step_8_toggle", "60 100");           /* (clip 0 not empty) */
    hx_set_param(h, "t1_c1_step_1_toggle", "64 100");
    clip_t *c0 = &tr->clips[0], *c1 = &tr->clips[1];
    note_t *n1 = find_note(c1, 64, 24);
    HX_ASSERT(n1, "setup: clip 1's note on step 1");
    const uint16_t g1 = n1->gate;
    hx_set_param(h, "launch_quant", "0");
    hx_set_param(h, "t1_launch_clip", "0");
    hx_set_param(h, "transport", "play");
    hx_set_param(h, "t1_recording", "1");
    HX_ASSERT(tr->recording, "setup: recording");
    for (int i = 0; i < 4000 && !(tr->current_clip_tick >= 24 && tr->current_clip_tick < 26); i++) hx_render(h, 1);
    HX_ASSERT(tr->active_clip == 0 && tr->current_clip_tick >= 24 && tr->current_clip_tick < 26, "setup: clip 0 at step 1");
    const uint32_t on_at = now(h);
    hx_set_param(h, "t1_record_note_on", "e64 100");
    note_t *n0 = NULL;
    for (int i = 0; i < c0->note_count && !n0; i++)
        if (c0->notes[i].active && c0->notes[i].pitch == 64) n0 = &c0->notes[i];
    HX_ASSERT(n0, "setup: the note-on written into clip 0");
    const uint32_t t0 = n0->tick;
    while (now(h) < on_at + 30) hx_render(h, 1);
    hx_set_param(h, "t1_launch_clip", "1");                      /* Launch Now: the clip changes while held */
    for (int i = 0; i < 4000 && tr->active_clip != 1; i++) hx_render(h, 1);
    HX_ASSERT(tr->active_clip == 1, "setup: clip 1 launched");
    while (now(h) < on_at + 60) hx_render(h, 1);
    const uint32_t held = now(h) - on_at;
    if (stop_held) hx_set_param(h, "t1_recording", "0");
    else hx_set_param(h, "t1_record_note_off", "e64");
    n0 = find_note(c0, 64, t0);
    snprintf(m, sizeof m, "%s: clip 0's note is not as long as it was held (gate %u, held %u)",
             stop_held ? "take stopped while held" : "released", n0 ? n0->gate : 0, held);
    HX_ASSERT(n0 && n0->gate + 1 >= held && n0->gate <= held + 1, m);
    n1 = find_note(c1, 64, 24);
    snprintf(m, sizeof m, "%s: clip 1's note of the pitch took the gate (%u, its own %u)",
             stop_held ? "take stopped while held" : "released", n1 ? n1->gate : 0, g1);
    HX_ASSERT(n1 && n1->gate == g1, m);
    hx_destroy(h);
}

int main(void) {
    run(0);
    run(1);
    printf("PASS: rec close carried (a note held across a clip change closes in the clip it began in)\n");
    return 0;
}
