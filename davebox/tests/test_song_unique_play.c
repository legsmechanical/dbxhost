/* tests/test_song_unique_play.c — what follows a clip repeats with it, a
 * non-forward clip is copied as it is, a track that does not fit refuses the
 * whole section, and a section made unique while playing keeps its place. */
#include "harness.h"

static void job(hx_t *h, seq8_instance_t *I) {
    for (int i = 0; i < 60 && (I->song.job_on || !i); i++) hx_render(h, 1);
    hx_render(h, 2);
}

int main(void) {
    hx_t *h = hx_create(NULL);
    HX_ASSERT(h, "create failed");
    seq8_instance_t *I = (seq8_instance_t *)h->inst;
    HX_NO_LEAD(h);
    song_t *s = &I->song;
    seq8_track_t *m = &I->tracks[1], *b = &I->tracks[2], *n = &I->tracks[3];

    hx_set_param(h, "t1_c2_length", "16");
    hx_set_param(h, "t1_c2_step_0_toggle", "60 100");
    { at_auto_t *a = at_w(I, m, 2);
      a->pitch[0] = 60; a->count[0] = 2;
      a->ticks[0][0] = 24; a->vals[0][0] = 50; a->ticks[0][1] = 48; a->vals[0][1] = 90; }
    hx_set_param(h, "t1_pa_set", "2 1:synth:p0 24 5000");
    hx_set_param(h, "t1_pa_set", "2 1:synth:p1 24 7000");
    { pa_entry_t *own = pa_get(I, 1, 2, pa_target_id(I, "1:synth:p1")); own->loop_len = 8; }
    hx_set_param(h, "t2_c2_length", "8");
    hx_set_param(h, "t2_c2_step_1_toggle", "62 100");
    hx_set_param(h, "t3_c2_length", "4");
    hx_set_param(h, "t3_c2_step_1_toggle", "63 100");
    n->clips[2].playback_dir = 1;
    hx_set_param(h, "song_s0", "2");
    hx_set_param(h, "song_b0", "2");
    hx_render(h, 4);

    /* One track too dense: the whole section refuses, nothing moved. */
    {
        clip_t *c = &b->clips[2];
        const uint16_t keep = c->note_count;
        for (int i = keep; i < 300; i++) { c->notes[i] = c->notes[0]; c->notes[i].tick = (uint32_t)i % 192; }
        c->note_count = 300;
        hx_set_param(h, "song_uniq0", "1");
        HX_ASSERT(!s->job_on && !s->sec[0].uniq && s->uq_err == SONG_UQ_NOTES, "a track over 512 notes did not refuse");
        HX_ASSERT(I->tracks[1].clips[CLIP_HID0].note_count == 0, "a refusal wrote to a row");
        c->note_count = keep;
    }

    hx_set_param(h, "song_play", "0");
    hx_render(h, 200);
    HX_ASSERT(s->run == SONG_RUNNING && m->clip_playing, "rig: the song plays");
    const uint32_t el0 = I->global_tick - s->sec_start;
    HX_ASSERT(el0 > 0 && el0 < 32, "rig: inside the section");

    hx_set_param(h, "song_uniq0", "1");
    job(h, I);
    hx_render(h, 12);
    HX_ASSERT(s->sec[0].uniq, "not unique");
    const int c = CLIP_HID0 + s->sec[0].uniq - 1;
    HX_ASSERT(m->active_clip == c && m->clip_playing, "the playing section did not move to its own clip");
    {
        const uint32_t el = I->global_tick - s->sec_start;
        HX_ASSERT(el >= el0 && m->current_step == el % m->clips[c].length,
                  "the swap lost the playhead");
    }

    { const at_auto_t *a = at_r(m, c);
      HX_ASSERT(a->count[0] == 4 && a->ticks[0][2] == 16 * 24 + 24 && a->vals[0][3] == 90, "aftertouch did not repeat");
      HX_ASSERT(at_r(m, 2)->count[0] == 2, "the source's aftertouch changed"); }
    { const pa_entry_t *e = NULL;
      e = pa_find(I, 1, c, pa_target_id(I, "1:synth:p0"));
      HX_ASSERT(e && e->count == 4 && e->points[2].tick == 16 * 24 && e->points[3].tick == 16 * 24 + 24,
                "automation did not repeat");  /* a lane starts with its own point at 0 */ }
    { const pa_entry_t *own = pa_find(I, 1, c, pa_target_id(I, "1:synth:p1"));
      HX_ASSERT(own && own->count == 2 && own->loop_len == 8, "a lane with its own cycle was repeated"); }
    HX_ASSERT(b->clips[c].length == 32 && b->clips[c].note_count == 4, "a 1/2-bar clip did not repeat 4 times");
    HX_ASSERT(n->clips[c].length == 4 && n->clips[c].note_count == n->clips[2].note_count
              && n->clips[c].playback_dir == 1, "a non-forward clip was unrolled");

    hx_set_param(h, "transport", "stop");
    hx_render(h, 4);

    /* A long section with empty tracks and a non-forward clip still fits. */
    hx_set_param(h, "t1_c9_length", "16");
    hx_set_param(h, "t1_c9_step_0_toggle", "60 100");
    m->clips[9].playback_dir = 1;
    hx_set_param(h, "song_s1", "9");
    hx_set_param(h, "song_b1", "20");
    hx_render(h, 4);
    hx_set_param(h, "song_uniq1", "1");
    HX_ASSERT(s->job_on, "empty tracks refused a 20-bar section");
    job(h, I);
    { const int u = CLIP_HID0 + s->sec[1].uniq - 1;
      HX_ASSERT(s->sec[1].uniq && m->clips[u].length == 16, "the non-forward clip was unrolled");
      HX_ASSERT(b->clips[u].length == SEQ_STEPS && b->clips[u].note_count == 0, "an empty clip should open at full length"); }

    hx_destroy(h);
    printf("PASS: unique sections while playing\n");
    return 0;
}
