/* tests/test_song_boundary_details.c — what else a section boundary must do:
 * end what the track holds, restart a drum lane's Iter, count automation from the
 * section, hold back early groove passes, and reset an Audio clip's run. */
#include "song_test_util.h"

int main(void) {
    hx_t *h = hx_create(NULL);
    seq8_instance_t *inst = (seq8_instance_t *)h->inst;
    seq8_track_t *t1 = &inst->tracks[1], *t0 = &inst->tracks[0];
    HX_NO_LEAD(h);

    /* A note gated past the boundary moves to the track's carry list ON it.
     * The next clip here is empty; test_song_ring_over.c has the sections that
     * play on their first step, which is what used to cut the note. */
    song_note(h, 1, 0, 15, 60);
    HX_ASSERT(t1->clips[0].note_count == 1, "control: the note exists");
    t1->clips[0].notes[0].gate = 192;
    song_fill(h, 2);
    song_cap_reset(h);
    song_play_from(h, 0);
    song_run_to(h, SONG_BAR - 2);
    HX_ASSERT(song_on_n == 1 && t1->play_pending_count == 1, "control: the note is sounding before the boundary");
    song_run_to(h, SONG_BAR + 1);
    HX_ASSERT(t1->play_pending_count == 0 && t1->carry_count == 1, "the note was not handed to the carry list");
    /* It finishes its own gate: 360 + 192 = tick 552. */
    song_run_to(h, 552 - 4);
    HX_ASSERT(song_hung() == 1, "control: the note still rings inside its gate");
    song_run_to(h, 552 + 4);
    HX_ASSERT(!song_hung(), "the note got no note-off at the end of its gate");
    hx_set_param(h, "transport", "stop");
    song_flush(h);
    hx_set_param(h, "song_clear", "");

    /* The same pitch again at the top of the next section: every note-on
     * still gets its note-off, through the stop. */
    song_note(h, 1, 4, 15, 64);
    t1->clips[4].notes[0].gate = 192;
    song_note(h, 1, 5, 0, 64);
    hx_set_param(h, "song_s0", "4"); hx_set_param(h, "song_s1", "5");
    song_cap_reset(h);
    song_play_from(h, 0);
    song_run_to(h, SONG_BAR + 2);
    HX_ASSERT(song_on_n == 2 && song_ons[1].note == 64 && song_ons[1].tick == SONG_BAR, "control: both notes played");
    { int g = 4000; while (inst->playing && g-- > 0) { hx_render(h, 1); song_cap_drain(song_now(h)); } }
    HX_ASSERT(!inst->playing, "control: the song ended");
    song_flush(h);
    HX_ASSERT(!song_hung(), "a same-pitch note across a boundary hung");
    hx_set_param(h, "song_clear", "");

    /* A drum lane's Iter restarts at the boundary. */
    {
        drum_lane_t *l = hx_lane_w(t0->drum_clips[2], 0);
        hx_set_param(h, "song_s0", "2"); hx_set_param(h, "song_s1", "2");
        hx_set_param(h, "song_b0", "3"); hx_set_param(h, "song_b1", "3");
        song_cap_reset(h);
        song_play_from(h, 0);
        song_run_to(h, 3 * SONG_BAR - 1);
        HX_ASSERT(l->clip.loop_cycle == 2, "control: the lane wrapped twice");
        song_run_to(h, 3 * SONG_BAR + 1);
        HX_ASSERT(l->clip.loop_cycle == 0, "a drum lane's Iter did not restart");
        hx_set_param(h, "transport", "stop");
        song_flush(h);
        hx_set_param(h, "song_clear", "");
    }

    /* Automation counts from the section: cycled lanes through the origin,
     * a drum clip's timeline through its window. The 24-step lane makes the
     * window longer than the first section, so the master clock would differ. */
    hx_lane_w(t0->drum_clips[3], 0)->clip.length = 24;
    hx_set_param(h, "song_s0", "3"); hx_set_param(h, "song_s1", "3");
    hx_set_param(h, "song_b0", "1"); hx_set_param(h, "song_b1", "1");
    song_cap_reset(h);
    song_play_from(h, 0);
    song_run_to(h, SONG_BAR + 10);
    HX_ASSERT(t1->pa_origin == SONG_BAR, "a lane's origin is not the section's start");
    {
        uint32_t tps, len, ct = pa_drum_clip_tick(inst, t0, 3, &tps, &len);
        HX_ASSERT(len == 24u * TICKS_PER_STEP, "control: the window is the long lane");
        HX_ASSERT(ct == song_now(h) - SONG_BAR, "drum automation is not counting from the section");
    }
    hx_set_param(h, "transport", "stop");
    song_flush(h);
    hx_set_param(h, "song_clear", "");

    /* No early groove pass in the last step before a change, and only there. */
    hx_set_param(h, "song_s0", "0"); hx_set_param(h, "song_s1", "1");
    hx_set_param(h, "song_b0", "2"); hx_set_param(h, "song_b1", "1");
    song_cap_reset(h);
    song_play_from(h, 0);
    song_run_to(h, 15 * TICKS_PER_STEP + 2);
    HX_ASSERT(!inst->song.edge, "the first bar of two is not before a change");
    song_run_to(h, 31 * TICKS_PER_STEP + 2);
    HX_ASSERT(inst->song.edge, "the last step before a change is not marked");
    inst->grt[1].early_n = 2;
    HX_ASSERT(groove_track_early_n(inst, t1) == 0, "an early pass may cross a section change");
    inst->song.edge = 0;
    HX_ASSERT(groove_track_early_n(inst, t1) == 2, "control: early passes play elsewhere");
    inst->song.edge = 1;
    inst->grt[1].early_n = 0;
    song_run_to(h, 2 * SONG_BAR + 2);
    HX_ASSERT(!inst->song.edge, "the mark outlived the change");
    hx_set_param(h, "transport", "stop");
    song_flush(h);

    /* An Audio clip's own engine is told it has just started. */
    {
        seq8_track_t *t2 = &inst->tracks[2];
        uint8_t pm = t2->pad_mode;
        t2->pad_mode = PAD_MODE_AUDIO;
        inst->au_trk[2].free_on = 1;
        inst->au_trk[2].last_tick = 123;
        track_launch_at(inst, 2, 0, 0);
        HX_ASSERT(inst->au_trk[2].free_on == 0, "a Free clip was not restarted");
        HX_ASSERT(inst->au_trk[2].last_tick == -1, "a Loop clip's pass was not restarted");
        t2->pad_mode = pm;
    }
    hx_destroy(h);
    printf("PASS: section boundary details\n");
    return 0;
}
