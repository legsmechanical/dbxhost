/* tests/test_song_regions_play.c — song mode v2 playback, at exact ticks:
 * regions in order, a looping region repeats, a play-once region falls silent,
 * an offset starts partway in, gaps are silent, the end stops the transport
 * unless something keeps it running, the loop range wraps, a hand launch takes
 * only its track off the song and back-to-song returns it, recorded mutes fire
 * at their step, and a note held across a region edge rings on. */
#include "song_test_util.h"

#define ST(n) ((uint32_t)(n) * TICKS_PER_STEP)

static void stop(hx_t *h) {
    hx_set_param(h, "transport", "stop");
    song_flush(h);
    HX_ASSERT(!song_hung(), "a note hung after stop");
}

int main(void) {
    hx_t *h = hx_create(NULL);
    seq8_instance_t *I = (seq8_instance_t *)h->inst;
    HX_NO_LEAD(h);
    /* clip 0: 60 on steps 0 and 8 (1 bar). clip 1: 62 on step 0. */
    song_note(h, 1, 0, 0, 60); song_note(h, 1, 0, 8, 60); song_note(h, 1, 1, 0, 62);

    /* ---- two regions in order ---- */
    song_put(h, 1, 0, 0, 16, 1);
    song_put(h, 1, 1, 16, 16, 1);
    song_cap_reset(h);
    song_play_from(h, 0);
    song_run_to(h, 2 * SONG_BAR - 1);
    { const song_on_t w[] = {{0, 60}, {ST(8), 60}, {SONG_BAR, 62}}; song_expect(w, 3, "two regions"); }
    stop(h);

    /* ---- looping vs play-once over two bars ---- */
    hx_set_param(h, "song_clear", "");
    song_put(h, 1, 0, 0, 32, 1);
    song_put(h, 2, 1, 32, 1, 1);                     /* keeps the song from ending at bar 2 */
    song_cap_reset(h);
    song_play_from(h, 0);
    song_run_to(h, 2 * SONG_BAR - 1);
    { const song_on_t w[] = {{0, 60}, {ST(8), 60}, {ST(16), 60}, {ST(24), 60}}; song_expect(w, 4, "loop on"); }
    stop(h);
    hx_set_param(h, "song_rgloop", "1 0 0");
    song_cap_reset(h);
    song_play_from(h, 0);
    song_run_to(h, 2 * SONG_BAR - 1);
    { const song_on_t w[] = {{0, 60}, {ST(8), 60}}; song_expect(w, 2, "loop off plays once"); }
    stop(h);

    /* ---- starting inside a play-once region past its content: silent ---- */
    song_cap_reset(h);
    song_play_from(h, 24);                           /* wraps onto the step-8 note if not caught */
    { const uint32_t t0 = song_now(h);
      song_run_to(h, t0 + ST(8));
      HX_ASSERT(song_on_n == 0, "a play-once region played past its content when started inside it"); }
    stop(h);

    /* ---- an offset starts partway into the content ---- */
    hx_set_param(h, "song_clear", "");
    song_note(h, 1, 6, 0, 66); song_note(h, 1, 6, 8, 67);
    song_note(h, 2, 1, 8, 90);       /* track 2's clip 1 only holds the song open: its note never sounds */
    song_put(h, 1, 6, 0, 16, 1);
    song_put(h, 2, 1, 32, 1, 1);
    hx_set_param(h, "song_rgoff", "1 0 8");
    song_cap_reset(h);
    song_play_from(h, 0);
    song_run_to(h, SONG_BAR - 1);
    { const song_on_t w[] = {{0, 67}, {ST(8), 66}}; song_expect(w, 2, "offset 8: the step-8 note first"); }
    stop(h);

    /* ---- a gap is silent; playing from a later step ---- */
    hx_set_param(h, "song_clear", "");
    song_put(h, 1, 1, 0, 16, 1);
    song_put(h, 1, 1, 32, 16, 1);
    song_cap_reset(h);
    song_play_from(h, 0);
    song_run_to(h, 3 * SONG_BAR - 1);
    { const song_on_t w[] = {{0, 62}, {2 * SONG_BAR, 62}}; song_expect(w, 2, "a gap"); }
    stop(h);
    song_cap_reset(h);
    song_play_from(h, 32);
    { const uint32_t t0 = song_now(h);
      song_run_to(h, t0 + SONG_BAR - 1);
      HX_ASSERT(song_on_n == 1 && song_ons[0].note == 62, "playing from step 32"); }
    stop(h);

    /* ---- the end stops the transport, unless recording keeps it running ---- */
    song_play_from(h, 0);
    song_run_to(h, 3 * SONG_BAR - TICKS_PER_STEP);
    HX_ASSERT(I->playing && I->song.run == SONG_RUNNING, "control: still playing before the end");
    { int guard = 4000; while (I->playing && guard--) hx_render(h, 1); }
    HX_ASSERT(!I->playing && I->song.run == SONG_OFF, "the end did not stop the transport");
    song_flush(h);
    I->tracks[5].record_armed = 1;
    song_play_from(h, 0);
    song_run_to(h, 4 * SONG_BAR);
    HX_ASSERT(I->playing && I->song.run == SONG_RUNNING, "record armed: the song should run past its end");
    I->tracks[5].record_armed = 0;
    stop(h);

    /* ---- the loop range wraps ---- */
    hx_set_param(h, "song_clear", "");
    song_put(h, 1, 0, 0, 32, 1);
    song_put(h, 1, 1, 32, 16, 1);
    hx_set_param(h, "song_loop", "0 16");
    hx_set_param(h, "song_loop_on", "1");
    song_cap_reset(h);
    song_play_from(h, 0);
    song_run_to(h, 3 * SONG_BAR - 1);
    { const song_on_t w[] = {{0, 60}, {ST(8), 60}, {ST(16), 60}, {ST(24), 60}, {ST(32), 60}, {ST(40), 60}};
      song_expect(w, 6, "the loop range"); }
    stop(h);
    hx_set_param(h, "song_loop_clear", "");

    /* ---- a hand launch takes only its track off; back-to-song returns it ---- */
    hx_set_param(h, "song_clear", "");
    song_note(h, 2, 3, 0, 70);                        /* track 2's Session clip */
    song_note(h, 2, 4, 4, 72);                        /* track 2's song clip source */
    song_put(h, 1, 1, 0, 64, 1);
    song_put(h, 2, 4, 0, 64, 1);
    song_cap_reset(h);
    song_play_from(h, 0);
    song_run_to(h, SONG_BAR - 1);
    hx_set_param(h, "t2_launch_clip", "3");
    song_run_to(h, 2 * SONG_BAR + ST(8));
    HX_ASSERT(I->song.off == (1u << 2), "the launch did not take track 2 off the song");
    HX_ASSERT(I->song.run == SONG_RUNNING, "a hand launch ended the song");
    { int n62 = 0, n70 = 0, n72 = 0;
      for (int i = 0; i < song_on_n; i++) {
          if (song_ons[i].note == 62) n62++;
          if (song_ons[i].note == 70 && song_ons[i].tick >= SONG_BAR) n70++;
          if (song_ons[i].note == 72 && song_ons[i].tick >= 2 * SONG_BAR) n72++;
      }
      HX_ASSERT(n62 == 3, "track 1 left the song too");
      HX_ASSERT(n70 >= 1 && n72 == 0, "track 2 did not switch to its Session clip"); }
    /* a track off the song keeps it running past its end (Live) */
    hx_set_param(h, "song_rglen", "1 0 16");
    hx_set_param(h, "song_rglen", "2 0 16");
    song_run_to(h, 4 * SONG_BAR + ST(4));
    HX_ASSERT(I->playing && I->song.run == SONG_RUNNING, "a track off the song should keep it running past its end");
    hx_set_param(h, "song_rglen", "1 0 64");
    hx_set_param(h, "song_rglen", "2 0 128");
    hx_set_param(h, "song_back", "");
    song_cap_reset(h);
    { const uint32_t t0 = song_now(h);
      song_run_to(h, t0 + SONG_BAR);
      HX_ASSERT(I->song.off == 0, "back-to-song left a track off");
      int n72 = 0, n70 = 0;
      for (int i = 0; i < song_on_n; i++) { n72 += song_ons[i].note == 72; n70 += song_ons[i].note == 70; }
      HX_ASSERT(n72 == 1 && n70 == 0, "track 2 is not back on its region"); }
    stop(h);

    /* ---- a recorded mute fires at its step ---- */
    hx_set_param(h, "song_clear", "");
    song_put(h, 1, 0, 0, 32, 1);
    I->song.ms_n = 1; I->song.ms[0].step = 16; I->song.ms[0].bits = 1 << 2 | 0 << 1 | 1;
    I->song.ms_base_mute = 0;
    song_cap_reset(h);
    song_play_from(h, 0);
    song_run_to(h, 2 * SONG_BAR - 1);
    { const song_on_t w[] = {{0, 60}, {ST(8), 60}}; song_expect(w, 2, "muted from step 16"); }
    HX_ASSERT(I->mute[1], "the mute did not fire");
    stop(h);
    I->mute[1] = 0;
    I->song.ms_n = 0;

    /* ---- a mute played with Record on lands on its step, and plays back ---- */
    hx_set_param(h, "song_rec", "1");
    song_cap_reset(h);
    song_play_from(h, 0);
    song_run_to(h, ST(16) + 3);
    hx_set_param(h, "t1_mute", "1");
    HX_ASSERT(I->song.ms_n == 1 && I->song.ms[0].step == 16, "the mute was not recorded at step 16");
    song_run_to(h, ST(20) + 3);
    hx_set_param(h, "t1_mute", "0");
    HX_ASSERT(I->song.ms_n == 2 && I->song.ms[1].step == 20, "the unmute was not recorded at step 20");
    stop(h);
    hx_set_param(h, "song_rec", "0");
    I->song.ms_n = 1;                                  /* keep only the mute-on */
    song_cap_reset(h);
    song_play_from(h, 0);
    song_run_to(h, 2 * SONG_BAR - 1);
    { const song_on_t w[] = {{0, 60}, {ST(8), 60}}; song_expect(w, 2, "the recorded mute plays back"); }
    stop(h);
    I->mute[1] = 0;
    I->song.ms_n = 0;

    /* ---- a note held across a region edge rings on ---- */
    hx_set_param(h, "song_clear", "");
    song_note(h, 1, 5, 15, 74);
    hx_set_param(h, "t1_c5_step_15_gate", "72");      /* 3 steps: 2 past the edge */
    song_put(h, 1, 5, 0, 16, 1);
    song_put(h, 1, 1, 16, 16, 1);
    song_cap_reset(h);
    song_play_from(h, 0);
    song_run_to(h, ST(16) + ST(1));
    HX_ASSERT(song_held[74] == 1, "a note held across the edge was cut");
    song_run_to(h, ST(19));
    HX_ASSERT(song_held[74] == 0, "the carried note never ended");
    stop(h);

    /* ---- review fixes (2026-11-24) ---- */
    /* a play-once region whose content is not whole master steps ends on its
     * own tick and never wraps into its first note */
    hx_set_param(h, "song_clear", "");
    {
        clip_t *cl = &I->tracks[3].clips[5];
        song_note(h, 3, 5, 0, 80);
        cl->ticks_per_step = 12; cl->length = 15;             /* 180 ticks: 7.5 master steps */
        song_put(h, 3, 5, 0, 32, 0);
        song_cap_reset(h);
        song_play_from(h, 0);
        song_run_to(h, ST(31));
        int n80 = 0; for (int i = 0; i < song_on_n; i++) n80 += song_ons[i].note == 80;
        HX_ASSERT(n80 == 1, "a play-once region with an odd length played its first note again");
        stop(h);
        cl->ticks_per_step = TICKS_PER_STEP; cl->length = 16;
    }
    /* playing from past the loop's end plays on; the loop wraps only when crossed */
    hx_set_param(h, "song_clear", "");
    song_put(h, 1, 0, 0, 128, 1);
    hx_set_param(h, "song_loop", "0 32");
    hx_set_param(h, "song_loop_on", "1");
    song_play_from(h, 96);
    {
        uint32_t last = 0; int back = 0;
        for (int k = 0; k < 6; k++) {
            song_run_to(h, song_now(h) + ST(1));
            const uint32_t p = song_pos(I);
            if (k && p < last) back = 1;
            last = p;
        }
        HX_ASSERT(!back && last >= 100, "started past the loop's end, the song jumped backwards");
    }
    stop(h);
    hx_set_param(h, "song_loop_clear", "");
    /* the song stopping hands the tracks back to their Session clips */
    hx_set_param(h, "song_clear", "");
    I->tracks[1].active_clip = 2;
    song_put(h, 1, 0, 0, 64, 1);
    song_play_from(h, 0);
    song_run_to(h, song_now(h) + ST(4));
    HX_ASSERT(I->tracks[1].active_clip >= CLIP_HID0, "setup: the track plays its region");
    stop(h);
    HX_ASSERT(I->tracks[1].active_clip == 2 && !I->tracks[1].will_relaunch,
              "after the song stopped the track was left on the song's copy");
    /* an edit on one track does not relaunch the others (a relaunch resends
     * the region's program change: count them) */
    hx_set_param(h, "song_clear", "");
    song_put(h, 1, 0, 0, 64, 1);
    song_put(h, 2, 1, 0, 64, 1);
    I->tracks[1].clips[CLIP_HID0 + I->song.rg[1][0].row].program = 7;
    song_play_from(h, 0);
    song_run_to(h, song_now(h) + ST(6));
    {
        const int from = hx_stub_event_count();
        hx_set_param(h, "song_ins", "2 48 16");               /* track 2 only, ahead of the playhead */
        song_run_to(h, song_now(h) + ST(4));
        int pcs = 0;
        for (int e = from; e < hx_stub_event_count(); e++) {
            const hx_midi_event *ev = hx_stub_event(e);
            if (ev->kind != HX_PARAM_SET && (ev->bytes[1] & 0xF0) == 0xC0) pcs++;
        }
        HX_ASSERT(pcs == 0, "an edit on track 2 relaunched track 1 (its program change was resent)");
    }
    stop(h);
    /* the song running out by itself hands the tracks back too */
    hx_set_param(h, "song_clear", "");
    I->tracks[1].active_clip = 3;
    song_put(h, 1, 0, 0, 16, 1);
    song_play_from(h, 0);
    { int guard = 4000; while (I->playing && guard--) hx_render(h, 1); }
    song_flush(h);
    HX_ASSERT(!I->playing && I->tracks[1].active_clip == 3 && !I->tracks[1].will_relaunch,
              "after the song's end the track was left on the song's copy");

    hx_destroy(h);
    printf("PASS: song regions play at exact ticks\n");
    return 0;
}
