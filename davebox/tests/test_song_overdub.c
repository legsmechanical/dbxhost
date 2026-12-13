/* tests/test_song_overdub.c — Overdub in the region clip editor (Josh,
 * 2026-12-01: only inside a region; Combine first to record across).
 *
 *   - Record from stopped with the editor open: the count-in ends with the
 *     song playing the editor's region, looping it; the take lands in the
 *     region's own copy, where it was played, and nothing outside the region
 *     plays; the Session clip is untouched.
 *   - Punch in while the editor's region plays: a note lands in the copy.
 *   - The editor opened on a LINKED clip (Edit linked clip): a punch-in is
 *     allowed and records into the Session clip; without the editor a linked
 *     region still refuses (SONG_JOB_LINKED). */
#include "song_test_util.h"

#define ST(n) ((uint32_t)(n) * TICKS_PER_STEP)

static void link1(hx_t *h, int start, int t, int c) {
    char v[48];
    snprintf(v, sizeof v, "%d %d %d", start, t, c);
    hx_set_param(h, "song_link", v);
    hx_set_param(h, "song_link_done", "");
}
static void wait_jobs(hx_t *h) {
    HX_ASSERT(song_jobs_wait_n(h, 8000, 0) >= 0, "the jobs never finished");
}
static void edit(hx_t *h, int t, int id) {
    char v[32];
    snprintf(v, sizeof v, "%d %d", t, id);
    hx_set_param(h, "song_edit", v);
}
/* the song's step, as song_pos reads it */
static uint32_t spos(hx_t *h) { return song_rb_pos(h).pos; }
/* render until the song is at `p` (it may wrap: first time it reads p) */
static void run_to_pos(hx_t *h, uint32_t p) {
    seq8_instance_t *I = (seq8_instance_t *)h->inst;
    int g = 0;
    for (;;) {
        const song_rb_pos_t q = song_rb_pos(h);
        if ((q.run == 1 && q.pos == p && I->master_tick_in_step == 0) || g++ >= 200000) break;
        hx_render(h, 1);
    }
    HX_ASSERT(g < 200000, "the song never reached the position");
}
/* a pad as the UI plays it while recording: the press (sound, and the tick
 * it landed on), then the take's note (tN_record_note_on / _off) */
static void pad_on(hx_t *h)  { const uint8_t m[3] = { 0x90, 68, 100 }; hx_send_midi(h, m, 3, MOVE_MIDI_SOURCE_INTERNAL);
                               hx_set_param(h, "t1_record_note_on", "60 100"); }
static void pad_off(hx_t *h) { const uint8_t m[3] = { 0x80, 68, 0 };   hx_send_midi(h, m, 3, MOVE_MIDI_SOURCE_INTERNAL);
                               hx_set_param(h, "t1_record_note_off", "60"); }
/* is there a note on step k of track t's clip c */
static int has_step(hx_t *h, int t, int c, int k) {
    char key[48], buf[600];
    snprintf(key, sizeof key, "t%d_c%d_steps", t, c);
    if (hx_get_param(h, key, buf, sizeof buf) <= k) return 0;
    return buf[k] != '0';
}

int main(void) {
    hx_t *h = hx_create(NULL);
    seq8_instance_t *I = (seq8_instance_t *)h->inst;
    HX_NO_LEAD(h);

    I->active_track = 1;
    hx_set_param(h, "t1_padmap",
        "60 61 62 63 64 65 66 67 68 69 70 71 72 73 74 75 "
        "76 77 78 79 80 81 82 83 84 85 86 87 88 89 90 91");
    /* track 1 clip 0: 72 on step 0, 1 bar. R1 [0, 16) links it; R2 [16, 32)
     * links it too, then made unique. */
    song_note(h, 1, 0, 0, 72);
    link1(h, 0, 1, 0);
    link1(h, 16, 1, 0);
    hx_set_param(h, "song_unique", "16");
    wait_jobs(h);
    song_rb_region_t sr[SONG_RB_MAX];
    HX_ASSERT(song_regions(h, sr) == 2 && (sr[1].flags & 1) && sr[1].len == 16, "setup: R1 linked, R2 unique");
    const int id1 = sr[0].id, id2 = sr[1].id;
    int row2 = -1;
    {
        song_rb_entry_t e[SONG_RB_MAX];
        const int n = song_entries(h, 1, e);
        for (int i = 0; i < n; i++) if (e[i].id == id2) row2 = e[i].row;
    }
    HX_ASSERT(row2 >= 0, "setup: R2's copy");
    const int hc = CLIP_HID0 + row2;

    /* ---- record from stopped in the editor: the count-in starts the region ---- */
    edit(h, 1, id2);
    hx_set_param(h, "song_aud", "16 32");
    HX_ASSERT(I->tracks[1].active_clip == hc, "setup: the editor on R2's copy");
    hx_set_param(h, "record_count_in", "1");
    { int g = 0; while (I->count_in_ticks > 0 && g++ < 40000) hx_render(h, 1); }
    hx_render(h, 2);
    HX_ASSERT(I->playing && song_rb_pos(h).run == 1, "the count-in did not start the song");
    HX_ASSERT(spos(h) >= 16 && spos(h) < 32, "the song did not start at the editor's region");
    HX_ASSERT(I->tracks[1].recording && I->tracks[1].active_clip == hc, "not recording into the region's copy");
    /* a note on region step 5, then two full passes: it never leaves the region */
    run_to_pos(h, 21);
    pad_on(h); hx_render(h, 4); pad_off(h);
    {
        uint32_t lo = 999, hi = 0;
        for (int b = 0; b < 4000; b++) {
            hx_render(h, 1);
            const uint32_t p = spos(h);
            if (p < lo) lo = p;
            if (p > hi) hi = p;
        }
        /* (32 is read for an instant on the wrap step, before the loop takes it back: as the song loop) */
        HX_ASSERT(lo >= 16 && hi <= 32, "the take ran outside the region");
        HX_ASSERT(I->tracks[1].recording, "the loop's wrap ended the take");
    }
    hx_set_param(h, "t1_recording", "0");
    hx_set_param(h, "transport", "stop");
    song_flush(h);
    HX_ASSERT(has_step(h, 1, hc, 5), "the take is not in the copy at step 5");
    HX_ASSERT(!has_step(h, 1, 0, 5), "the take leaked into the Session clip");

    /* ---- punch in while the region plays ---- */
    song_play_from(h, 16);
    run_to_pos(h, 18);
    hx_set_param(h, "t1_recording", "1");
    HX_ASSERT(I->tracks[1].recording, "a punch-in in the editor's region was refused");
    run_to_pos(h, 25);
    pad_on(h); hx_render(h, 4); pad_off(h);
    hx_render(h, 20);
    hx_set_param(h, "t1_recording", "0");
    hx_set_param(h, "transport", "stop");
    song_flush(h);
    HX_ASSERT(has_step(h, 1, hc, 9), "the punch-in's note is not in the copy at step 9");

    /* ---- the editor on the LINKED region: a punch-in records the Session clip ---- */
    edit(h, 1, id1);
    hx_set_param(h, "song_aud", "0 16");
    song_play_from(h, 0);
    run_to_pos(h, 2);
    { const unsigned seq0 = song_rb_ms(h).rec_seq;
      hx_set_param(h, "t1_recording", "1");
      HX_ASSERT(I->tracks[1].recording && song_rb_ms(h).rec_seq == seq0, "Edit linked clip: a punch-in was refused"); }
    run_to_pos(h, 3);
    pad_on(h); hx_render(h, 4); pad_off(h);
    hx_render(h, 20);
    hx_set_param(h, "t1_recording", "0");
    hx_set_param(h, "transport", "stop");
    song_flush(h);
    HX_ASSERT(has_step(h, 1, 0, 3), "the linked take is not in the Session clip at step 3");

    /* ---- the editor closed: a linked region refuses as ever ---- */
    edit(h, 1, 0);
    hx_set_param(h, "song_aud", "-1");
    song_play_from(h, 0);
    run_to_pos(h, 2);
    { const unsigned seq0 = song_rb_ms(h).rec_seq;
      hx_set_param(h, "t1_recording", "1");
      const song_rb_ms_t ms = song_rb_ms(h);
      HX_ASSERT(!I->tracks[1].recording && ms.rec_seq == seq0 + 1 && ms.rec_err == SONG_JOB_LINKED,
                "without the editor a linked region must refuse"); }
    hx_set_param(h, "transport", "stop");
    song_flush(h);

    /* ---- the count-in with the editor open: only its own track, where it has a clip ---- */
    edit(h, 1, id2);
    hx_set_param(h, "song_aud", "16 32");
    hx_set_param(h, "record_count_in", "2");
    HX_ASSERT(I->count_in_ticks == 0, "a count-in for another track than the editor's started");
    hx_set_param(h, "record_count_in", "1");
    HX_ASSERT(I->count_in_ticks > 0, "setup: the editor's own track counts in");
    /* the editor closed during the count-in: the take is over before it starts */
    edit(h, 1, 0);
    HX_ASSERT(I->count_in_ticks == 0, "closing the editor left the count-in running");
    for (int b = 0; b < 2000; b++) hx_render(h, 1);
    HX_ASSERT(!I->playing && !I->tracks[1].recording, "a take started after the editor closed");
    hx_set_param(h, "song_aud", "-1");

    /* ---- the song starts only with both the editor and its loop ---- */
    edit(h, 1, id2);                                   /* (no song_aud) */
    hx_set_param(h, "record_count_in", "1");
    { int g = 0; while (I->count_in_ticks > 0 && g++ < 40000) hx_render(h, 1); }
    HX_ASSERT(I->playing && song_rb_pos(h).run == 0, "the editor without its loop started the song");
    hx_set_param(h, "t1_recording", "0");
    hx_set_param(h, "transport", "stop");
    song_flush(h);
    edit(h, 1, 0);
    hx_set_param(h, "song_aud", "16 32");             /* (the loop without the editor) */
    hx_set_param(h, "record_count_in", "1");
    { int g = 0; while (I->count_in_ticks > 0 && g++ < 40000) hx_render(h, 1); }
    HX_ASSERT(I->playing && song_rb_pos(h).run == 0, "the loop without the editor started the song");
    hx_set_param(h, "t1_recording", "0");
    hx_set_param(h, "transport", "stop");
    song_flush(h);
    hx_set_param(h, "song_aud", "-1");

    /* ---- the count-in end places the region at once, before the take arms ---- */
    edit(h, 1, id2);
    hx_set_param(h, "song_aud", "16 32");
    hx_set_param(h, "record_count_in", "1");
    { int g = 0; while (I->count_in_ticks > 0 && g++ < 40000) hx_render(h, 1); }
    HX_ASSERT(song_rb_pos(h).run == 1 && !I->song.enter && song_cur(&I->song, 1) != SONG_RG_NONE,   /* internal: no read-back says the entry is done and track 1 placed */
              "the region was not placed at the count-in's end");
    hx_set_param(h, "t1_recording", "0");
    hx_set_param(h, "transport", "stop");
    song_flush(h);

    /* ---- an Audio track: into the region's own copy (R2) only for an input
     *      take armed there (test_song_audio_take.c), so not without one ---- */
    {
        const uint8_t keep = I->tracks[1].pad_mode;
        I->tracks[1].pad_mode = PAD_MODE_AUDIO;        /* (the guard reads only the type) */
        edit(h, 1, id2);
        hx_set_param(h, "song_aud", "16 32");
        hx_set_param(h, "record_count_in", "1");
        HX_ASSERT(I->count_in_ticks == 0, "an Audio track counted in on a region's copy with no input take armed");
        edit(h, 1, id1);
        hx_set_param(h, "song_aud", "0 16");
        hx_set_param(h, "record_count_in", "1");
        HX_ASSERT(I->count_in_ticks > 0, "an Audio track on a linked clip (Edit linked clip) was refused");
        hx_set_param(h, "record_count_in_cancel", "1");
        I->tracks[1].pad_mode = keep;
        edit(h, 1, 0);
        hx_set_param(h, "song_aud", "-1");
    }

    /* ---- a track with no clip in the region: no count-in ---- */
    edit(h, 3, id2);                                   /* (track 3 has nothing in R2) */
    hx_set_param(h, "song_aud", "16 32");
    HX_ASSERT(I->song.ed_t == 3, "setup");   /* internal: no read-back of the editor's track */
    hx_set_param(h, "record_count_in", "3");
    HX_ASSERT(I->count_in_ticks == 0, "a track with no clip in the region counted in");
    edit(h, 3, 0);
    hx_set_param(h, "song_aud", "-1");

    hx_destroy(h);
    printf("PASS: overdub in the region clip editor\n");
    return 0;
}
