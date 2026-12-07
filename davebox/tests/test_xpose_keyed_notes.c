/* tests/test_xpose_keyed_notes.c — a key / scale change moves a written-in
 * copy's keyed notes the same way in its preview and its commit.
 *
 * A written-in copy's note (Flatten, Combine) is struck by the clip key that
 * struck it live (note_t pad[1] = FL_PAD_KEY | key). The commit rewrote its
 * pitch but left the key, and the preview moved neither — so what was
 * previewed was not what was committed, and the key that strikes the note no
 * longer matched it. Checked, C major to D major (every note up a degree):
 *   - an ordinary note: previewed and committed moved (control)
 *   - a keyed note (E struck by C): the preview sounds it moved (F#), and
 *     through a POST module (which takes the key) its key moved (D)
 *   - the commit moves it to the same pitch and its key with it (D) */
#include "harness.h"

static int g_last_on, g_post;
static void collect(hx_t *h) {
    for (int i = 0; i < hx_stub_event_count(); i++) {
        const hx_midi_event *e = hx_stub_event(i);
        if (g_post ? e->kind != HX_MIDI_INTERNAL : (e->kind != HX_MIDI_INJECT && e->kind != HX_MIDI_EXTERNAL)) continue;
        if ((e->bytes[1] & 0xF0) == 0x90 && e->bytes[3] > 0) g_last_on = e->bytes[2];
    }
    hx_clear_capture(h);
}
/* clip 0 of track 1: one note of `pitch` at step 0 (struck by `key`, 0 =
 * an ordinary note); the first note-on of one pass with the preview C -> D
 * (`post`: the track's POST module on — the note-on into it; `prev` 0: no
 * preview) */
static int previewed(int pitch, int key, int post, int prev) {
    hx_t *h = hx_create(NULL);
    seq8_instance_t *inst = (seq8_instance_t *)h->inst;
    HX_NO_LEAD(h);
    char v[32];
    snprintf(v, sizeof v, "%d 100", pitch);
    hx_set_param(h, "t1_c0_step_0_toggle", v);
    clip_t *cl = &inst->tracks[1].clips[0];
    HX_ASSERT(cl->note_count == 1 && cl->notes[0].pitch == pitch, "setup: the note");
    if (key) cl->notes[0].pad[1] = (uint8_t)(FL_PAD_KEY | key);
    g_post = post;
    if (post) {
        hx_set_param(h, "t1_fxpost", "1");
        HX_ASSERT(post_takes(inst, &inst->tracks[1]), "setup: the track's POST module takes its notes");
    }
    if (prev) hx_set_param(h, "t0_xpose_prev", "0 0 2 0");
    hx_clear_capture(h);
    g_last_on = -1;
    hx_set_param(h, "t1_launch_clip", "0");
    hx_set_param(h, "transport", "play");
    for (int i = 0; i < 40 && g_last_on < 0; i++) { hx_render(h, 1); collect(h); }
    hx_destroy(h);
    return g_last_on;
}

int main(void) {
    char m[160];
    int p;

    p = previewed(64, 0, 0, 1);
    snprintf(m, sizeof m, "control: an ordinary E previewed in D major (sounded %d, F# 66)", p);
    HX_ASSERT(p == 66, m);
    p = previewed(64, 60, 0, 1);
    snprintf(m, sizeof m, "a keyed E (struck by C) previewed in D major sounded %d, not F# 66 as the commit makes it", p);
    HX_ASSERT(p == 66, m);
    /* through a POST module a keyed note goes in as its key */
    p = previewed(64, 60, 1, 0);
    snprintf(m, sizeof m, "control: a keyed E (struck by C) goes into the POST module as its key (%d, C 60)", p);
    HX_ASSERT(p == 60, m);
    p = previewed(64, 60, 1, 1);
    snprintf(m, sizeof m, "a keyed E (struck by C) previewed in D major went into the POST module as %d, not D 62 as the commit makes its key", p);
    HX_ASSERT(p == 62, m);

    /* the commit */
    {
        hx_t *h = hx_create(NULL);
        seq8_instance_t *inst = (seq8_instance_t *)h->inst;
        hx_set_param(h, "t1_c0_step_0_toggle", "64 100");
        hx_set_param(h, "t1_c1_step_0_toggle", "64 100");
        clip_t *k = &inst->tracks[1].clips[0], *o = &inst->tracks[1].clips[1];
        k->notes[0].pad[1] = (uint8_t)(FL_PAD_KEY | 60);
        hx_set_param(h, "t0_xpose_apply", "0 0 2 0 1");
        HX_ASSERT(o->notes[0].pitch == 66 && !o->notes[0].pad[1], "control: an ordinary E committed to F#, no key");
        HX_ASSERT(k->notes[0].pitch == 66, "a keyed E did not commit to F#");
        snprintf(m, sizeof m, "a keyed E's key did not move with it (key %d, D 62)", k->notes[0].pad[1] & 0x7F);
        HX_ASSERT(k->notes[0].pad[1] == (uint8_t)(FL_PAD_KEY | 62), m);
        hx_destroy(h);
    }

    printf("PASS: xpose keyed notes (a keyed note previews where it commits, and its key moves with it)\n");
    return 0;
}
