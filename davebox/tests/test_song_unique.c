/* tests/test_song_unique.c — a unique section owns copies of its clips,
 * repeated to its length, and plays them. Relink gives the row back. */
#include "harness.h"

static void job(hx_t *h, seq8_instance_t *I) { for (int i = 0; i < 40 && (I->song.job_on || !i); i++) hx_render(h, 1); hx_render(h, 2); }
static int has(const clip_t *c, uint32_t tick, int pitch) {
    for (int i = 0; i < c->note_count; i++)
        if (c->notes[i].active && c->notes[i].tick == tick && c->notes[i].pitch == pitch) return 1;
    return 0;
}

int main(void) {
    hx_t *h = hx_create(NULL);
    HX_ASSERT(h, "create failed");
    seq8_instance_t *I = (seq8_instance_t *)h->inst;
    HX_NO_LEAD(h);
    song_t *s = &I->song;
    seq8_track_t *m = &I->tracks[1], *d = &I->tracks[0];
    char k[32];

    /* track 1: a 1-bar clip on row 2, Iter 1:2 on step 4 */
    hx_set_param(h, "t1_c2_length", "16");
    hx_set_param(h, "t1_c2_step_0_toggle", "60 100");
    hx_set_param(h, "t1_c2_step_4_toggle", "64 100");
    m->clips[2].step_iter[4] = (2 << 4) | 1;
    hx_set_param(h, "t0_launch_keep", "2");
    hx_render(h, 2);
    hx_set_param(h, "t0_l3_step_2_toggle", "100");
    hx_set_param(h, "song_s0", "2");
    hx_set_param(h, "song_s1", "2");
    hx_set_param(h, "song_b0", "3");
    hx_render(h, 4);

    /* the check refuses a section that cannot fit, and changes nothing */
    hx_set_param(h, "song_b1", "999");
    hx_set_param(h, "song_uniq1", "1");
    HX_ASSERT(!s->job_on && !s->sec[1].uniq && s->uq_err == SONG_UQ_LENGTH, "an over-long section was not refused");
    hx_set_param(h, "song_b1", "1");

    hx_set_param(h, "song_uniq0", "1");
    HX_ASSERT(s->job_on, "the job did not start");
    job(h, I);
    HX_ASSERT(s->sec[0].uniq && !s->job_on, "the section did not become unique");
    HX_ASSERT(s->sec[0].bars == 3, "bars were not frozen");
    {
        const int c = CLIP_HID0 + s->sec[0].uniq - 1;
        const clip_t *u = &m->clips[c];
        HX_ASSERT(u->length == 48 && u->loop_start == 0, "not unrolled to the section");
        for (int k2 = 0; k2 < 3; k2++) HX_ASSERT(has(u, (uint32_t)k2 * 16 * 24, 60), "a repeat is missing");
        HX_ASSERT(has(u, 4 * 24, 64) && !has(u, 20 * 24, 64) && has(u, 36 * 24, 64), "Iter was not baked per pass");
        HX_ASSERT(u->step_iter[4] == 0, "a baked condition stayed");
        HX_ASSERT(d->drum_clips[c] && dl_owned(d->drum_clips[c], 3), "the drum lane was not copied");
        { const clip_t *dl = &dl_r(d->drum_clips[c], 3)->clip;
          int hits = 0;
          for (int q = 0; q < dl->note_count; q++) hits += dl->notes[q].active;
          HX_ASSERT(dl->length == 48 && hits == 3, "the drum lane was not repeated to the section"); }
        /* an edit stays in the section */
        snprintf(k, sizeof k, "t1_c%d_step_8_toggle", c);
        hx_set_param(h, k, "67 100");
        HX_ASSERT(!has(&m->clips[2], 8 * 24, 67), "editing the unique clip changed the scene's");
        hx_set_param(h, "song_s0", "5");
        HX_ASSERT(s->sec[0].scene == 2, "a scene was assigned to a unique section");

        hx_set_param(h, "song_play", "0");
        hx_render(h, 30);
        HX_ASSERT(m->active_clip == c, "the song does not play the hidden clip");
        hx_set_param(h, "song_link0", "1");
        hx_render(h, 120);
        HX_ASSERT(m->active_clip == 2 && m->clip_playing, "relink did not go back to the scene's clip while playing");
        HX_ASSERT(!s->sec[0].uniq && !s->drop, "the row was not released");
        HX_ASSERT(m->clips[c].note_count == 0, "the released row kept notes");
        HX_ASSERT(!dl_owned(d->drum_clips[c], 3), "the released row kept its lane");
    }
    hx_set_param(h, "transport", "stop");
    hx_render(h, 4);

    /* deleting a unique section releases its row */
    hx_set_param(h, "song_uniq0", "1");
    job(h, I);
    {
        const uint64_t row = 1ull << (s->sec[0].uniq - 1);
        const int dc = CLIP_HID0 + s->sec[0].uniq - 1;
        HX_ASSERT(m->clips[dc].note_count > 0, "rig: the row holds notes");
        hx_set_param(h, "song_del0", "");
        hx_render(h, 2);
        HX_ASSERT(!s->drop && !(song_hid_mask(s) & row), "delete did not release the row");
        HX_ASSERT(m->clips[dc].note_count == 0, "delete left the row's notes");
    }
    hx_destroy(h);
    printf("PASS: unique sections\n");
    return 0;
}
