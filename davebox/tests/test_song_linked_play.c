/* tests/test_song_linked_play.c — linked regions play their Session clip, at
 * exact ticks: the right slot, looping to fill the region, its phase counted
 * from the region's start (not the bar); two adjacent regions linking the
 * same slot never relaunch it (no second program change), a different slot
 * does; an edit elsewhere does not relaunch it; an edit to the Session clip is
 * heard at once (it IS the clip); an emptied slot plays silence with nothing
 * stuck; and the song stopping or running out hands the track back to the
 * Session clip it was on, stopped. */
#include "song_test_util.h"

#define ST(n) ((uint32_t)(n) * TICKS_PER_STEP)

static void stop(hx_t *h) {
    hx_set_param(h, "transport", "stop");
    song_flush(h);
    HX_ASSERT(!song_hung(), "a note hung after stop");
}
static void link1(hx_t *h, int start, int t, int c) {
    char v[48];
    snprintf(v, sizeof v, "%d %d %d", start, t, c);
    hx_set_param(h, "song_link", v);
    hx_set_param(h, "song_link_done", "");
}
/* program changes on track t's channel since event `from` */
static int pcs_since(int from) {
    int n = 0;
    for (int e = from; e < hx_stub_event_count(); e++) {
        const hx_midi_event *ev = hx_stub_event(e);
        if (ev->kind != HX_PARAM_SET && (ev->bytes[1] & 0xF0) == 0xC0) n++;
    }
    return n;
}

int main(void) {
    hx_t *h = hx_create(NULL);
    seq8_instance_t *I = (seq8_instance_t *)h->inst;
    HX_NO_LEAD(h);

    /* track 1 clip 0: 60 on 0, 62 on 8 (1 bar). clip 2: 64 on 0.
     * track 2 clip 0: 70 on 0, 2 bars. */
    song_note(h, 1, 0, 0, 60); song_note(h, 1, 0, 8, 62);
    song_note(h, 1, 2, 0, 64);
    song_note(h, 2, 0, 0, 70);
    hx_set_param(h, "t2_c0_length", "32");

    /* ---- a 2-bar region: track 1's 1-bar clip loops to fill it ---- */
    hx_set_param(h, "song_link", "0 1 0");
    hx_set_param(h, "song_link", "0 2 0");
    hx_set_param(h, "song_link_done", "");
    { song_rb_region_t l[SONG_RB_MAX];
      HX_ASSERT(song_regions(h, l) == 1 && l[0].len == 32, "setup: one 2-bar region"); }
    song_cap_reset(h);
    song_play_from(h, 0);
    song_run_to(h, 2 * SONG_BAR - 1);
    { const song_on_t w[] = {{0, 60}, {0, 70}, {ST(8), 62}, {ST(16), 60}, {ST(24), 62}};
      int ok = song_on_n == 5;
      /* the two at tick 0 in either order */
      for (int i = 2; i < 5 && ok; i++) ok = song_ons[i].tick == w[i].tick && song_ons[i].note == w[i].note;
      ok = ok && song_ons[0].tick == 0 && song_ons[1].tick == 0 && song_ons[0].note + song_ons[1].note == 130;
      HX_ASSERT(ok, "a linked clip loops to fill its region");
      HX_ASSERT(I->tracks[1].active_clip == 0, "the track plays the Session clip itself"); }
    stop(h);

    /* ---- the right slot; the phase counts from the region's start ---- */
    hx_set_param(h, "song_clear", "");
    link1(h, 4, 1, 0);                                 /* [4, 20): off the bar */
    link1(h, 20, 1, 2);                                /* [20, 36): slot 2 */
    song_cap_reset(h);
    song_play_from(h, 0);
    song_run_to(h, ST(36) - 1);
    { const song_on_t w[] = {{ST(4), 60}, {ST(12), 62}, {ST(20), 64}};
      song_expect(w, 3, "phase from the region's start, then slot 2"); }
    stop(h);
    /* starting inside the region: the clip is where the region puts it */
    song_cap_reset(h);
    song_play_from(h, 12);
    { const uint32_t t0 = song_now(h);
      song_run_to(h, t0 + ST(8) - 1);
      HX_ASSERT(song_on_n == 1 && song_ons[0].note == 62 && song_ons[0].tick == t0,
                "started 8 steps into a region: its step-8 note first"); }
    stop(h);

    /* ---- adjacent regions on the same slot: no relaunch; another slot relaunches ---- */
    hx_set_param(h, "song_clear", "");
    hx_set_param(h, "t1_c0_program", "5");
    hx_set_param(h, "t1_c2_program", "6");
    link1(h, 0, 1, 0);                                 /* [0, 16) */
    link1(h, 16, 1, 0);                                /* [16, 32): the same slot */
    link1(h, 32, 1, 2);                                /* [32, 48): another */
    { static song_rb_region_t l[SONG_RB_MAX]; static song_rb_entry_t e[SONG_RB_MAX];
      HX_ASSERT(song_regions(h, l) == 3 && song_entries(h, 1, e) == 3, "setup: three regions"); }
    song_cap_reset(h);
    {
        const int from = hx_stub_event_count();
        song_play_from(h, 0);
        song_run_to(h, ST(4));
        const int at_start = pcs_since(from);
        const uint32_t origin = I->tracks[1].song_origin;
        HX_ASSERT(at_start == 1, "the first region's launch sends its program once");
        song_run_to(h, ST(31));
        HX_ASSERT(pcs_since(from) == 1, "the same slot carrying on was relaunched (program resent)");
        HX_ASSERT(I->tracks[1].song_origin == origin, "the same slot carrying on was re-anchored");
        HX_ASSERT(song_cur(&I->song, 1) == 1, "the playing region is the second");   /* internal: no read-back of the entry a track plays */
        song_run_to(h, ST(40));
        HX_ASSERT(pcs_since(from) == 2, "another slot was not launched");
        const song_on_t w[] = {{0, 60}, {ST(8), 62}, {ST(16), 60}, {ST(24), 62}, {ST(32), 64}};
        song_expect(w, 5, "two regions on one slot play straight through");
    }
    stop(h);

    /* ---- ...and a groove plays the boundary's note early, as anywhere in a
     * clip carrying on (a region edge holds early notes back: not this one) ---- */
    {
        groove_t *g = &I->groove;
        const groove_t keep = *g;
        g->kind = GROOVE_TABLE; g->base = 24; g->n_slots = 2;
        g->off[0] = (int16_t)(-6 * GROOVE_FINE); g->off[1] = 0;   /* even steps 6 ticks early */
        g->amt = 100;
        song_cap_reset(h);
        song_play_from(h, 0);
        song_run_to(h, ST(28));
        int t62 = -1, t60b = -1;
        for (int i = 0; i < song_on_n; i++) {
            if (song_ons[i].note == 62 && t62 < 0) t62 = (int)song_ons[i].tick;
            if (song_ons[i].note == 60 && song_ons[i].tick > ST(12) && t60b < 0) t60b = (int)song_ons[i].tick;
        }
        char m[160];
        snprintf(m, sizeof m, "step 8 at %d, the boundary's step 16 at %d (ticks)", t62, t60b);
        HX_ASSERT(t62 >= 0 && t62 < (int)ST(8), "control: the groove plays step 8 early");
        HX_ASSERT(t60b >= 0 && t60b - (int)ST(16) == t62 - (int)ST(8), m);
        stop(h);
        *g = keep;
    }

    /* ---- an edit elsewhere does not relaunch; a Session edit is heard at once ---- */
    hx_set_param(h, "song_clear", "");
    link1(h, 0, 1, 0);
    HX_ASSERT(sv_len(h, 0, 64) == 0, "setup: the region made 4 bars");   /* the link loops to fill it */
    { song_rb_entry_t e;
      HX_ASSERT(song_entry_at(h, 1, 0, &e) >= 0 && e.len == 64 && e.slot == 0, "setup: a 4-bar link"); }
    song_note(h, 3, 0, 0, 80);
    song_cap_reset(h);
    {
        const int from = hx_stub_event_count();
        song_play_from(h, 0);
        song_run_to(h, ST(6));
        link1(h, 64, 3, 0);                            /* another track, a region ahead */
        song_note(h, 1, 0, 12, 65);                    /* the Session clip itself */
        song_run_to(h, ST(30));
        HX_ASSERT(pcs_since(from) == 1, "an edit elsewhere relaunched the linked track");
        int n65 = 0, first65 = -1;
        for (int i = 0; i < song_on_n; i++) if (song_ons[i].note == 65) { n65++; if (first65 < 0) first65 = (int)song_ons[i].tick; }
        HX_ASSERT(n65 == 2 && first65 == (int)ST(12), "a Session edit was not heard at once");
    }
    stop(h);
    song_note(h, 1, 0, 12, 65);                        /* (toggled back off) */

    /* ---- an emptied slot plays silence, nothing stuck ---- */
    hx_set_param(h, "song_clear", "");
    song_note(h, 1, 4, 0, 72);
    hx_set_param(h, "t1_c4_step_0_gate", "200");      /* a long note, sounding when the slot empties */
    link1(h, 0, 1, 4);
    HX_ASSERT(sv_len(h, 0, 64) == 0, "setup: the region made 4 bars");
    song_cap_reset(h);
    song_play_from(h, 0);
    song_run_to(h, ST(2));
    HX_ASSERT(song_held[72] == 1, "setup: the linked note sounds");
    hx_set_param(h, "t1_c4_clear", "");
    song_run_to(h, ST(4));
    /* what was sounding ends at its own gate (as clearing a Session clip
     * playing by hand does), never later */
    song_run_to(h, ST(10));
    HX_ASSERT(song_held[72] == 0, "emptying the slot left its note stuck");
    { const int n = song_on_n;
      song_run_to(h, ST(60));
      HX_ASSERT(song_on_n == n, "an emptied slot played");
      HX_ASSERT(I->playing && song_rb_pos(h).run == 1, "the song stopped on an emptied slot"); }
    stop(h);
    /* ...and a song started on it is silent too */
    song_cap_reset(h);
    song_play_from(h, 0);
    song_run_to(h, ST(32));
    HX_ASSERT(song_on_n == 0 && !song_hung(), "a song on an emptied slot played");
    stop(h);

    /* ---- the song stopping hands the track back, stopped ---- */
    hx_set_param(h, "song_clear", "");
    I->tracks[1].active_clip = 3;
    link1(h, 0, 1, 2);
    HX_ASSERT(sv_len(h, 0, 64) == 0, "setup: the region made 4 bars");
    song_play_from(h, 0);
    song_run_to(h, song_now(h) + ST(4));
    HX_ASSERT(I->tracks[1].active_clip == 2 && I->tracks[1].clip_playing, "setup: the track plays the linked slot");
    stop(h);
    HX_ASSERT(I->tracks[1].active_clip == 3 && !I->tracks[1].clip_playing && !I->tracks[1].will_relaunch,
              "after the song stopped the track was left on the linked slot");
    /* playing again while the song runs keeps the clip the track came from */
    song_play_from(h, 0);
    song_run_to(h, song_now(h) + ST(4));
    song_play_from(h, 0);
    song_run_to(h, song_now(h) + ST(4));
    stop(h);
    HX_ASSERT(I->tracks[1].active_clip == 3, "a second Play while on the link lost the track's own clip");
    /* the song running out by itself does the same */
    hx_set_param(h, "song_clear", "");
    I->tracks[1].active_clip = 3;
    link1(h, 0, 1, 2);
    song_play_from(h, 0);
    { int guard = 4000; while (I->playing && guard--) hx_render(h, 1); }
    song_flush(h);
    HX_ASSERT(!I->playing && I->tracks[1].active_clip == 3 && !I->tracks[1].clip_playing && !I->tracks[1].will_relaunch,
              "after the song's end the track was left on the linked slot");
    /* a hand launch takes the track off the song: it keeps its own clip after */
    hx_set_param(h, "song_clear", "");
    I->tracks[1].active_clip = 3;
    link1(h, 0, 1, 2);
    HX_ASSERT(sv_len(h, 0, 64) == 0, "setup: the region made 4 bars");
    song_play_from(h, 0);
    song_run_to(h, song_now(h) + ST(4));
    hx_set_param(h, "t1_launch_clip", "0");
    song_run_to(h, song_now(h) + SONG_BAR + ST(4));
    HX_ASSERT(song_rb_pos(h).off == (1 << 1) && I->tracks[1].active_clip == 0, "setup: the hand launch took track 1");
    stop(h);
    HX_ASSERT(I->tracks[1].active_clip == 0, "a hand-launched track was sent back to the clip before the song");

    /* ---- the same slot next door, but elsewhere in the clip (a region whose
     * first 8 steps were removed): relaunched at its own phase, as starting
     * there would play it ---- */
    hx_set_param(h, "song_clear", "");
    link1(h, 0, 1, 0);                                 /* [0,16) */
    link1(h, 16, 1, 0);                                /* [16,32) */
    HX_ASSERT(sv_split(h, 24) == 0 && sv_rm(h, 16, 8) == 0, "setup: [16,24) the clip from its step 8");
    { song_rb_entry_t e[SONG_RB_MAX];
      HX_ASSERT(song_entries(h, 1, e) == 2 && e[1].start == 16 && e[1].len == 8 && e[1].off == 8 && e[1].slot == 0,
                "setup: a piece 8 steps into the clip"); }
    song_cap_reset(h);
    {
        const int from = hx_stub_event_count();
        song_play_from(h, 0);
        song_run_to(h, ST(24) - 1);
        const song_on_t w[] = {{0, 60}, {ST(8), 62}, {ST(16), 62}};
        song_expect(w, 3, "a piece next door plays from its own phase");
        HX_ASSERT(pcs_since(from) == 2, "a phase jump was not relaunched");
    }
    stop(h);

    /* ---- a link next to a stretch where nothing launches (a gap): the track
     * stays the song's ---- */
    hx_set_param(h, "song_clear", "");
    I->tracks[1].active_clip = 3;
    link1(h, 16, 1, 2);                                /* [16,32); [0,16) empty */
    song_play_from(h, 16);
    song_run_to(h, song_now(h) + ST(4));
    HX_ASSERT(I->tracks[1].active_clip == 2, "setup: on the link");
    song_play_from(h, 8);                              /* the gap: nothing launches */
    song_run_to(h, song_now(h) + ST(3));
    stop(h);
    HX_ASSERT(I->tracks[1].active_clip == 3, "a track left on the linked slot after a stretch with nothing");
    /* ...and a loop wrapping from the link into it */
    I->tracks[1].active_clip = 3;
    hx_set_param(h, "song_loop", "8 32");
    hx_set_param(h, "song_loop_on", "1");
    song_play_from(h, 16);
    song_run_to(h, song_now(h) + ST(20));              /* past 32: back to 8 */
    HX_ASSERT(song_rb_pos(h).run == 1 && song_rb_pos(h).pos < 16, "setup: wrapped into the gap");
    stop(h);
    HX_ASSERT(I->tracks[1].active_clip == 3, "a loop wrap from a link left the track on its slot");
    hx_set_param(h, "song_loop_clear", "");

    /* ---- the song turned off without a stop (Loop + Play's restart_at, a
     * Clear) hands a linked track back too ---- */
    hx_set_param(h, "song_clear", "");
    I->tracks[1].active_clip = 3;
    link1(h, 0, 1, 2);
    HX_ASSERT(sv_len(h, 0, 64) == 0, "setup: the region made 4 bars");
    song_play_from(h, 0);
    song_run_to(h, song_now(h) + ST(4));
    hx_set_param(h, "transport", "restart_at:1:0:-1");
    song_run_to(h, song_now(h) + ST(4));
    HX_ASSERT(song_rb_pos(h).run == 0 && I->tracks[1].active_clip == 3 && !I->song.lnk_on,   /* internal: no read-back of the tracks on a link */
              "restart_at left the track on the linked slot");
    stop(h);
    /* Stop with no transport running (a song waiting for Move's start) and a
     * track still on a link: the state built directly, as no gesture here
     * reaches it with the clock stopped */
    I->tracks[1].active_clip = 2;
    I->song.prev_clip[1] = 3;
    I->song.lnk_on = 1u << 1;
    I->song.run = SONG_RUNNING;
    HX_ASSERT(!I->playing, "setup: stopped");
    hx_set_param(h, "transport", "stop");
    HX_ASSERT(song_rb_pos(h).run == 0 && I->tracks[1].active_clip == 3 && !I->song.lnk_on,   /* internal: no read-back of the tracks on a link */
              "Stop before the start left the track on the linked slot");
    I->tracks[1].active_clip = 3;
    song_play_from(h, 0);
    song_run_to(h, song_now(h) + ST(4));
    HX_ASSERT(I->tracks[1].active_clip == 2, "setup: on the link again");
    hx_set_param(h, "song_clear", "");
    HX_ASSERT(I->tracks[1].active_clip == 3 && !I->tracks[1].clip_playing, "a Clear left the track on the linked slot");
    stop(h);

    /* ---- a copy (hidden row) region still plays as before next to a link ---- */
    hx_set_param(h, "song_clear", "");
    link1(h, 0, 1, 0);                                 /* [0,16) linked */
    link1(h, 16, 2, 0);                                /* [16,48) track 2's 2-bar clip, */
    HX_ASSERT(sv_unique(h, 16) == 0, "setup: made unique");   /* its own copy */
    { song_rb_entry_t e;
      HX_ASSERT(song_entry_at(h, 2, 16, &e) >= 0 && e.slot < 0, "setup: a copy on track 2"); }
    song_cap_reset(h);
    song_play_from(h, 0);
    song_run_to(h, SONG_BAR - 1);
    HX_ASSERT(I->tracks[1].active_clip == 0, "the link plays its Session slot");
    song_run_to(h, 2 * SONG_BAR - 1);
    HX_ASSERT(I->tracks[2].active_clip >= CLIP_HID0, "the copy plays its own row");
    { int n60 = 0, n70 = 0;
      for (int i = 0; i < song_on_n; i++) { n60 += song_ons[i].note == 60; n70 += song_ons[i].note == 70; }
      HX_ASSERT(n60 == 1 && n70 == 1, "a link and a copy one after the other"); }
    stop(h);

    hx_destroy(h);
    printf("PASS: linked regions play their Session clips\n");
    return 0;
}
