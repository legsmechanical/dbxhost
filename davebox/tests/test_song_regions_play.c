/* tests/test_song_regions_play.c — song playback, at exact ticks, on songs
 * built as the Song screen builds them: regions in order, a looping region
 * repeats, an offset (a region's second part, its phase carried) starts
 * partway in, gaps are silent, the end stops the transport unless something
 * keeps it running, the loop range wraps, a hand launch takes only its track
 * off the song and back-to-song returns it, recorded mutes fire at their
 * step, a note held across a region edge rings on, and the song stopping or
 * running out hands a track on its own copy back to its Session clip. */
#include "song_test_util.h"

#define ST(n) ((uint32_t)(n) * TICKS_PER_STEP)

static void stop(hx_t *h) {
    hx_set_param(h, "transport", "stop");
    song_flush(h);
    HX_ASSERT(!song_hung(), "a note hung after stop");
}
static int running(hx_t *h) { return song_rb_pos(h).run == 1; }
/* track t's clip c linked at `start`, the region `len` steps long (0: the clip's) */
static void lnk(hx_t *h, int start, int t, int c, int len) {
    HX_ASSERT(sv_link_len(h, start, t, c, len) == 0, "setup: the link");
}
/* a one-step region of track t's clip c at `start`: the song lasts to there */
static void hold_open(hx_t *h, int start, int t, int c) { lnk(h, start, t, c, 1); }
static void clear(hx_t *h) { sv_key(h, "song_clear", ""); }

int main(void) {
    hx_t *h = hx_create(NULL);
    seq8_instance_t *I = (seq8_instance_t *)h->inst;
    HX_NO_LEAD(h);
    /* clip 0: 60 on steps 0 and 8 (1 bar). clip 1: 62 on step 0. */
    song_note(h, 1, 0, 0, 60); song_note(h, 1, 0, 8, 60); song_note(h, 1, 1, 0, 62);
    song_note(h, 2, 1, 8, 90);       /* track 2's clip 1 only holds the song open (a 1-step region): its note never sounds */

    /* ---- two regions in order ---- */
    lnk(h, 0, 1, 0, 0);
    lnk(h, 16, 1, 1, 0);
    song_cap_reset(h);
    song_play_from(h, 0);
    song_run_to(h, 2 * SONG_BAR - 1);
    { const song_on_t w[] = {{0, 60}, {ST(8), 60}, {SONG_BAR, 62}}; song_expect(w, 3, "two regions"); }
    stop(h);

    /* ---- a looping region over two bars ---- */
    clear(h);
    lnk(h, 0, 1, 0, 32);
    hold_open(h, 32, 2, 1);                          /* keeps the song from ending at bar 2 */
    song_cap_reset(h);
    song_play_from(h, 0);
    song_run_to(h, 2 * SONG_BAR - 1);
    { const song_on_t w[] = {{0, 60}, {ST(8), 60}, {ST(16), 60}, {ST(24), 60}}; song_expect(w, 4, "loop on"); }
    stop(h);

    /* ---- an offset starts partway into the content: a region whose first 8
     * steps were removed (song-wide), its phase carried ---- */
    clear(h);
    song_note(h, 1, 6, 0, 66); song_note(h, 1, 6, 8, 67);
    lnk(h, 0, 1, 6, 24);
    HX_ASSERT(sv_rm(h, 0, 8) == 0, "setup: the region's head removed");
    { song_rb_entry_t e;
      HX_ASSERT(song_entry_at(h, 1, 0, &e) >= 0 && e.len == 16 && e.off == 8, "setup: [0,16) 8 steps into its clip"); }
    hold_open(h, 32, 2, 1);
    song_cap_reset(h);
    song_play_from(h, 0);
    song_run_to(h, SONG_BAR - 1);
    { const song_on_t w[] = {{0, 67}, {ST(8), 66}}; song_expect(w, 2, "offset 8: the step-8 note first"); }
    stop(h);

    /* ---- a gap is silent; playing from a later step ---- */
    clear(h);
    lnk(h, 0, 1, 1, 0);
    lnk(h, 32, 1, 1, 0);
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
    HX_ASSERT(I->playing && running(h), "control: still playing before the end");
    { int guard = 4000; while (I->playing && guard--) hx_render(h, 1); }
    HX_ASSERT(!I->playing && !running(h), "the end did not stop the transport");
    song_flush(h);
    I->tracks[5].record_armed = 1;
    song_play_from(h, 0);
    song_run_to(h, 4 * SONG_BAR);
    HX_ASSERT(I->playing && running(h), "record armed: the song should run past its end");
    I->tracks[5].record_armed = 0;
    stop(h);

    /* ---- the loop range wraps ---- */
    clear(h);
    lnk(h, 0, 1, 0, 32);
    lnk(h, 32, 1, 1, 0);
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
    clear(h);
    song_note(h, 2, 3, 0, 70);                        /* track 2's Session clip */
    song_note(h, 2, 4, 4, 72);                        /* track 2's song clip */
    lnk(h, 0, 1, 1, 64);                              /* one region [0,64): track 1 clip 1, track 2 clip 4 */
    lnk(h, 0, 2, 4, 0);
    song_cap_reset(h);
    song_play_from(h, 0);
    song_run_to(h, SONG_BAR - 1);
    hx_set_param(h, "t2_launch_clip", "3");
    song_run_to(h, 2 * SONG_BAR + ST(8));
    HX_ASSERT(song_rb_pos(h).off == (1 << 2), "the launch did not take track 2 off the song");
    HX_ASSERT(running(h), "a hand launch ended the song");
    { int n62 = 0, n70 = 0, n72 = 0;
      for (int i = 0; i < song_on_n; i++) {
          if (song_ons[i].note == 62) n62++;
          if (song_ons[i].note == 70 && song_ons[i].tick >= SONG_BAR) n70++;
          if (song_ons[i].note == 72 && song_ons[i].tick >= 2 * SONG_BAR) n72++;
      }
      HX_ASSERT(n62 == 3, "track 1 left the song too");
      HX_ASSERT(n70 >= 1 && n72 == 0, "track 2 did not switch to its Session clip"); }
    /* a track off the song keeps it running past its end (Live) */
    { song_rb_region_t w;
      HX_ASSERT(sv_len(h, 0, 16) == 0 && song_region_at(h, 0, &w) == 0 && w.len == 16, "the region shortened while playing"); }
    song_run_to(h, 4 * SONG_BAR + ST(4));
    HX_ASSERT(I->playing && running(h), "a track off the song should keep it running past its end");
    { song_rb_region_t w;
      HX_ASSERT(sv_len(h, 0, 128) == 0 && song_region_at(h, 0, &w) == 0 && w.len == 128, "the region lengthened while playing"); }
    hx_set_param(h, "song_back", "");
    song_cap_reset(h);
    { const uint32_t t0 = song_now(h);
      song_run_to(h, t0 + SONG_BAR);
      HX_ASSERT(song_rb_pos(h).off == 0, "back-to-song left a track off");
      int n72 = 0, n70 = 0;
      for (int i = 0; i < song_on_n; i++) { n72 += song_ons[i].note == 72; n70 += song_ons[i].note == 70; }
      HX_ASSERT(n72 == 1 && n70 == 0, "track 2 is not back on its region"); }
    stop(h);

    /* ---- a mute played with Record on lands on its step, and plays back ---- */
    clear(h);
    lnk(h, 0, 1, 0, 32);
    hx_set_param(h, "song_rec", "1");
    song_cap_reset(h);
    song_play_from(h, 0);
    song_run_to(h, ST(16) + 3);
    hx_set_param(h, "t1_mute", "1");
    HX_ASSERT(song_rb_ms(h).n == 1 && I->song.ms[0].step == 16, "the mute was not recorded at step 16");   /* internal: no read-back of a recorded event's step */
    stop(h);
    hx_set_param(h, "song_rec", "0");
    I->mute[1] = 0;
    song_cap_reset(h);
    song_play_from(h, 0);
    song_run_to(h, 2 * SONG_BAR - 1);
    { const song_on_t w[] = {{0, 60}, {ST(8), 60}}; song_expect(w, 2, "the recorded mute fires at step 16"); }
    HX_ASSERT(I->mute[1], "the mute did not fire");
    stop(h);
    I->mute[1] = 0;
    /* ...an unmute after it lands on its own step */
    hx_set_param(h, "song_ms_clear", "");
    HX_ASSERT(song_rb_ms(h).n == 0, "setup: no recorded events");
    hx_set_param(h, "song_rec", "1");
    song_play_from(h, 0);
    song_run_to(h, ST(16) + 3);
    hx_set_param(h, "t1_mute", "1");
    HX_ASSERT(song_rb_ms(h).n == 1 && I->song.ms[0].step == 16, "the mute was not recorded at step 16");   /* internal: no read-back of a recorded event's step */
    song_run_to(h, ST(20) + 3);
    hx_set_param(h, "t1_mute", "0");
    HX_ASSERT(song_rb_ms(h).n == 2 && I->song.ms[1].step == 20, "the unmute was not recorded at step 20");   /* internal: no read-back of a recorded event's step */
    stop(h);
    hx_set_param(h, "song_rec", "0");
    hx_set_param(h, "song_ms_clear", "");
    I->mute[1] = 0;
    /* ...a track recording (not the song) records none */
    song_cap_reset(h);
    song_play_from(h, 0);
    hx_set_param(h, "t1_recording", "1");
    song_run_to(h, ST(16) + 3);
    hx_set_param(h, "t1_mute", "1");
    HX_ASSERT(song_rb_ms(h).n == 0, "a mute pressed while a track recorded went into the song");
    hx_set_param(h, "t1_recording", "0");
    hx_set_param(h, "t1_mute", "0");
    I->mute[1] = 0;

    /* ---- a note held across a region edge rings on ---- */
    clear(h);
    song_note(h, 1, 5, 15, 74);
    hx_set_param(h, "t1_c5_step_15_gate", "72");      /* 3 steps: 2 past the edge */
    lnk(h, 0, 1, 5, 0);
    lnk(h, 16, 1, 1, 0);
    song_cap_reset(h);
    song_play_from(h, 0);
    song_run_to(h, ST(16) + ST(1));
    HX_ASSERT(song_held[74] == 1, "a note held across the edge was cut");
    song_run_to(h, ST(19));
    HX_ASSERT(song_held[74] == 0, "the carried note never ended");
    stop(h);

    /* ---- review fixes (2026-11-24) ---- */
    /* playing from past the loop's end plays on; the loop wraps only when crossed */
    clear(h);
    lnk(h, 0, 1, 0, 128);
    hx_set_param(h, "song_loop", "0 32");
    hx_set_param(h, "song_loop_on", "1");
    song_play_from(h, 96);
    {
        uint32_t last = 0; int back = 0;
        for (int k = 0; k < 6; k++) {
            song_run_to(h, song_now(h) + ST(1));
            const uint32_t p = song_rb_pos(h).pos;
            if (k && p < last) back = 1;
            last = p;
        }
        HX_ASSERT(!back && last >= 100, "started past the loop's end, the song jumped backwards");
    }
    stop(h);
    hx_set_param(h, "song_loop_clear", "");
    /* the song stopping hands a track on its own copy back to its Session clip */
    clear(h);
    I->tracks[1].active_clip = 2;
    lnk(h, 0, 1, 0, 64);
    HX_ASSERT(sv_unique(h, 0) == 0, "setup: made unique");
    song_play_from(h, 0);
    song_run_to(h, song_now(h) + ST(4));
    HX_ASSERT(I->tracks[1].active_clip >= CLIP_HID0, "setup: the track plays its region's copy");
    stop(h);
    HX_ASSERT(I->tracks[1].active_clip == 2 && !I->tracks[1].will_relaunch,
              "after the song stopped the track was left on the song's copy");
    /* an edit on one track does not relaunch the others (a relaunch resends
     * the region's program change: count them) */
    clear(h);
    lnk(h, 0, 1, 0, 64);
    lnk(h, 0, 2, 1, 0);
    HX_ASSERT(sv_unique(h, 0) == 0, "setup: made unique");
    {
        song_rb_entry_t e;
        HX_ASSERT(song_entry_at(h, 1, 0, &e) >= 0 && e.slot < 0, "setup: track 1's copy");
        I->tracks[1].clips[CLIP_HID0 + e.row].program = 7;
    }
    song_play_from(h, 0);
    song_run_to(h, song_now(h) + ST(6));
    {
        const int from = hx_stub_event_count();
        song_rb_region_t w;
        HX_ASSERT(sv_out(h, 0, 2) == 0 && song_region_at(h, 0, &w) == 0 && w.tracks == (1 << 1),
                  "track 2 taken out of the region while playing");   /* track 2 only */
        song_run_to(h, song_now(h) + ST(4));
        int pcs = 0;
        for (int e = from; e < hx_stub_event_count(); e++) {
            const hx_midi_event *ev = hx_stub_event(e);
            if (ev->kind != HX_PARAM_SET && (ev->bytes[1] & 0xF0) == 0xC0) pcs++;
        }
        HX_ASSERT(pcs == 0, "an edit on track 2 relaunched track 1 (its program change was resent)");
    }
    stop(h);
    /* the song running out by itself hands a copy's track back too */
    clear(h);
    I->tracks[1].active_clip = 3;
    lnk(h, 0, 1, 0, 0);
    HX_ASSERT(sv_unique(h, 0) == 0, "setup: made unique");
    song_play_from(h, 0);
    { int guard = 4000; while (I->playing && guard--) hx_render(h, 1); }
    song_flush(h);
    HX_ASSERT(!I->playing && I->tracks[1].active_clip == 3 && !I->tracks[1].will_relaunch,
              "after the song's end the track was left on the song's copy");

    hx_destroy(h);
    printf("PASS: song regions play at exact ticks\n");
    return 0;
}
