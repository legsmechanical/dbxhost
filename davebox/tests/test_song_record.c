/* tests/test_song_record.c — recording while the song plays: a take in a linked
 * section goes into that section's own copy (the scene's clip is untouched), a
 * take that runs on into the next section copies it too, a note held across the
 * boundary is one note in the section it began in, and a section that cannot be
 * copied refuses the take. */
#include "harness.h"

static uint32_t sec_step(seq8_instance_t *I) { return I->global_tick - I->song.sec_start; }
static void run_to(hx_t *h, seq8_instance_t *I, int sec, uint32_t step) {
    for (int i = 0; i < 4000; i++) {
        if (I->song.cur == sec && sec_step(I) == step) return;
        hx_render(h, 1);
    }
}
static int find(const clip_t *c, int pitch) {
    for (int i = 0; i < c->note_count; i++) if (c->notes[i].active && c->notes[i].pitch == pitch) return i;
    return -1;
}

int main(void) {
    hx_t *h = hx_create(NULL);
    HX_ASSERT(h, "create failed");
    seq8_instance_t *I = (seq8_instance_t *)h->inst;
    HX_NO_LEAD(h);
    song_t *s = &I->song;
    seq8_track_t *m = &I->tracks[1];

    hx_set_param(h, "t1_c2_length", "16");
    hx_set_param(h, "t1_c2_step_0_toggle", "60 100");
    hx_set_param(h, "t1_c3_length", "16");
    hx_set_param(h, "t1_c3_step_8_toggle", "62 100");
    clip_t scene2; memcpy(&scene2, &m->clips[2], sizeof scene2);
    clip_t scene3; memcpy(&scene3, &m->clips[3], sizeof scene3);
    hx_set_param(h, "song_s0", "2");
    hx_set_param(h, "song_s1", "3");
    hx_set_param(h, "song_s2", "2");
    hx_render(h, 4);
    hx_set_param(h, "song_play", "0");
    run_to(h, I, 0, 2);
    HX_ASSERT(s->cur == 0 && m->active_clip == 2, "rig: section 1 plays row 2");

    /* Arm in a linked section: this track moves to the copy at once. */
    hx_set_param(h, "t1_recording", "1");
    HX_ASSERT(m->recording, "the take did not start");
    HX_ASSERT(m->active_clip >= CLIP_HID0, "the take did not move onto a copy");
    const int c0 = m->active_clip;
    for (int i = 0; i < 40 && s->job_on; i++) hx_render(h, 1);
    HX_ASSERT(s->sec[0].uniq && CLIP_HID0 + s->sec[0].uniq - 1 == c0, "section 1 did not become unique");

    run_to(h, I, 0, 4);
    hx_set_param(h, "t1_record_note_on", "64 100");
    run_to(h, I, 0, 6);
    hx_set_param(h, "t1_record_note_off", "64");
    HX_ASSERT(find(&m->clips[c0], 64) >= 0, "the note did not reach the copy");
    HX_ASSERT(!memcmp(&m->clips[2].notes, &scene2.notes, sizeof scene2.notes), "the scene's clip changed");

    /* A note held over the boundary: one note, in section 1, as long as it was held. */
    run_to(h, I, 0, 14);
    hx_set_param(h, "t1_record_note_on", "65 100");
    run_to(h, I, 1, 3);
    HX_ASSERT(s->sec[1].uniq, "the next section was not copied for the take");
    const int c1 = m->active_clip;
    HX_ASSERT(c1 >= CLIP_HID0 && c1 != c0, "the take did not follow into the next copy");
    hx_set_param(h, "t1_record_note_off", "65");
    {
        const int ni = find(&m->clips[c0], 65);
        HX_ASSERT(ni >= 0, "the held note was not kept in section 1");
        const uint32_t g = m->clips[c0].notes[ni].gate;
        HX_ASSERT(g >= 4 * 24 && g <= 6 * 24, "the held note's gate is not what was held");
        HX_ASSERT(find(&m->clips[c1], 65) < 0, "the held note was split into section 2");
    }
    HX_ASSERT(!memcmp(&m->clips[3].notes, &scene3.notes, sizeof scene3.notes), "section 2's scene clip changed");
    hx_set_param(h, "t1_recording", "0");
    hx_set_param(h, "transport", "stop");
    hx_render(h, 4);

    /* A section that cannot be copied refuses the take, and says so. */
    hx_set_param(h, "song_b2", "999");
    hx_set_param(h, "song_play", "2");
    hx_render(h, 30);
    HX_ASSERT(s->cur == 2 && !s->sec[2].uniq, "rig");
    {
        const uint32_t seq = s->rec_seq;
        hx_set_param(h, "t1_recording", "1");
        HX_ASSERT(!m->recording && m->active_clip == 2, "an uncopiable section took the take");
        HX_ASSERT(s->rec_seq != seq && s->rec_err == SONG_UQ_LENGTH, "the refusal was not reported");
    }
    hx_destroy(h);
    printf("PASS: recording across song sections\n");
    return 0;
}
