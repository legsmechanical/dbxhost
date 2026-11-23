/* tests/test_song_plays_sections.c — note-ons at exact ticks across section
 * boundaries; every boundary restarts its clips, the same clip included; Iter
 * restarts with the clip; an empty cell is silent and nothing hangs. */
#include "song_test_util.h"

int main(void) {
    hx_t *h = hx_create(NULL);
    seq8_instance_t *inst = (seq8_instance_t *)h->inst;
    HX_NO_LEAD(h);
    /* scene 0: 60 on steps 0 and 8. scene 1: 62 on step 0. */
    song_note(h, 1, 0, 0, 60); song_note(h, 1, 0, 8, 60); song_note(h, 1, 1, 0, 62);
    song_fill(h, 2);
    song_cap_reset(h);
    song_play_from(h, 0);
    song_run_to(h, 2 * SONG_BAR - 1);
    {
        const song_on_t w[] = {{0, 60}, {8 * TICKS_PER_STEP, 60}, {SONG_BAR, 62}};
        song_expect(w, 3, "two sections");
    }
    hx_set_param(h, "transport", "stop");
    song_flush(h);
    HX_ASSERT(!song_hung(), "a note hung after stop");

    /* The SAME 2-bar clip in two back-to-back 1-bar sections: its first bar,
     * twice. A clip that kept running would play step 20 in the second. */
    hx_set_param(h, "song_clear", "");
    inst->tracks[1].clips[2].length = 32;
    song_note(h, 1, 2, 0, 70); song_note(h, 1, 2, 20, 71);
    hx_set_param(h, "song_s0", "2"); hx_set_param(h, "song_s1", "2");
    hx_set_param(h, "song_b0", "1"); hx_set_param(h, "song_b1", "1");
    song_cap_reset(h);
    song_play_from(h, 0);
    song_run_to(h, 2 * SONG_BAR - 1);
    {
        const song_on_t w[] = {{0, 70}, {SONG_BAR, 70}};
        song_expect(w, 2, "the same clip restarts");
    }
    hx_set_param(h, "transport", "stop");
    song_flush(h);

    /* Iter: a 1-bar clip in a 3-bar section counts 2 wraps, then the next
     * section of the same clip starts counting again. */
    hx_set_param(h, "song_clear", "");
    hx_set_param(h, "song_s0", "0"); hx_set_param(h, "song_s1", "0");
    hx_set_param(h, "song_b0", "3"); hx_set_param(h, "song_b1", "3");
    song_cap_reset(h);
    song_play_from(h, 0);
    song_run_to(h, 3 * SONG_BAR - 1);
    HX_ASSERT(inst->tracks[1].clips[0].loop_cycle == 2, "control: the clip wrapped twice");
    song_run_to(h, 3 * SONG_BAR + 1);
    HX_ASSERT(inst->tracks[1].clips[0].loop_cycle == 0, "Iter did not restart at the boundary");
    hx_set_param(h, "transport", "stop");
    song_flush(h);

    /* An empty cell: a long note in section 1 is cut, section 2 is silent. */
    hx_set_param(h, "song_clear", "");
    inst->tracks[1].clips[3].notes[0].active = 0;
    song_note(h, 1, 3, 15, 72);
    hx_set_param(h, "t1_c3_step_15_gate", "96");
    hx_set_param(h, "song_s0", "3"); hx_set_param(h, "song_s1", "9");
    song_cap_reset(h);
    song_play_from(h, 0);
    song_run_to(h, SONG_BAR + 2);
    HX_ASSERT(song_on_n == 1 && song_ons[0].note == 72, "control: the note in section 1");
    song_run_to(h, 2 * SONG_BAR - 1);
    HX_ASSERT(song_on_n == 1, "an empty clip played something");
    HX_ASSERT(inst->tracks[1].active_clip == 9, "the track is not on its section's clip");
    HX_ASSERT(inst->tracks[1].play_pending_count == 0, "a note outlived its section");
    hx_set_param(h, "transport", "stop");
    song_flush(h);
    HX_ASSERT(!song_hung(), "a note hung across an empty section");

    /* A per-track pick plays instead of the scene. */
    hx_set_param(h, "song_clear", "");
    hx_set_param(h, "song_s0", "0");
    hx_set_param(h, "song_c0_1", "1");
    song_cap_reset(h);
    song_play_from(h, 0);
    song_run_to(h, SONG_BAR / 2);
    {
        const song_on_t w[] = {{0, 62}};
        song_expect(w, 1, "a track's own cell");
    }
    hx_destroy(h);
    printf("PASS: song plays its sections, restarting clips at every boundary\n");
    return 0;
}
