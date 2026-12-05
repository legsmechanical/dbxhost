/* tests/test_song_region_edit.c — the region clip editor's engine side.
 *
 *   song_edit "t id"  the editor is open on track t's clip in region id:
 *                     stopped, that clip is the track's active clip at once
 *                     (a linked region: its Session slot; a unique one: its
 *                     own hidden row), and it stays there when the song lets
 *                     go of the tracks (a stop), where without the editor the
 *                     track goes back to the Session clip it was on.
 *   song_aud "a b"    playback loops [a, b) in place of the song loop, which
 *                     is kept as it was; "-1" ends it and the song loop is
 *                     back. */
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
static void wait_jobs(hx_t *h) {
    HX_ASSERT(song_jobs_wait_n(h, 8000, 0) >= 0, "the jobs never finished");
}
static void edit(hx_t *h, int t, int id) {
    char v[32];
    snprintf(v, sizeof v, "%d %d", t, id);
    hx_set_param(h, "song_edit", v);
}
/* track t's row in region id (a copy), -1 none */
static int row_of(hx_t *h, int t, int id) {
    song_rb_entry_t e[SONG_RB_MAX];
    const int n = song_entries(h, t, e);
    for (int i = 0; i < n; i++)
        if (e[i].id == id) return e[i].row;
    return -1;
}

int main(void) {
    hx_t *h = hx_create(NULL);
    seq8_instance_t *I = (seq8_instance_t *)h->inst;
    HX_NO_LEAD(h);

    /* track 1: clip 0 = 60 on 0, 62 on 8 (1 bar); clip 2 = 64 on 0 (1 bar).
     * R1 [0, 16) links clip 0; R2 [16, 48) links clip 2, then made unique. */
    song_note(h, 1, 0, 0, 60); song_note(h, 1, 0, 8, 62);
    song_note(h, 1, 2, 0, 64);
    link1(h, 0, 1, 0);
    link1(h, 16, 1, 2);
    hx_set_param(h, "song_len", "16 32");
    hx_set_param(h, "song_unique", "16");
    wait_jobs(h);
    song_rb_region_t sr[SONG_RB_MAX];
    HX_ASSERT(song_regions(h, sr) == 2 && sr[1].start == 16 && sr[1].len == 32
              && (sr[1].flags & 1), "setup: R1 linked, R2 unique, 2 bars");
    const int id1 = sr[0].id, id2 = sr[1].id, row2 = row_of(h, 1, id2);
    HX_ASSERT(row2 >= 0, "setup: R2 has a copy on track 1");
    /* the song loop, which the editor must not touch: R1 */
    hx_set_param(h, "song_loop", "0 16");
    hx_set_param(h, "song_loop_on", "1");
    I->tracks[1].active_clip = 3;                      /* the Session clip the track was on */

    /* ---- stopped: the editor puts the track on the region's clip at once ---- */
    edit(h, 1, id2);
    HX_ASSERT(I->tracks[1].active_clip == CLIP_HID0 + row2, "a unique region: its own row");
    edit(h, 1, id1);
    HX_ASSERT(I->tracks[1].active_clip == 0, "a linked region: its Session slot");
    edit(h, 1, id2);

    /* ---- the region loops, the song loop does not apply ---- */
    hx_set_param(h, "song_aud", "16 48");
    song_cap_reset(h);
    song_play_from(h, 16);
    {
        const uint32_t t0 = song_now(h);
        song_run_to(h, t0 + ST(64) - 1);
        const song_on_t w[] = {{t0, 64}, {t0 + ST(16), 64}, {t0 + ST(32), 64}, {t0 + ST(48), 64}};
        song_expect(w, 4, "the editor's region loops (twice round), nothing of R1");
        const song_dg_t d = song_dg(h);
        HX_ASSERT(d.loop_set && d.loop_on && d.loop_a == 0 && d.loop_b == 16,
                  "the song loop was changed");
    }
    stop(h);
    HX_ASSERT(I->tracks[1].active_clip == CLIP_HID0 + row2,
              "after the stop the editor's track is still on the region's clip");

    /* ---- closed (stopped): the track goes back to the Session clip it was on ---- */
    edit(h, 1, 0);
    hx_set_param(h, "song_aud", "-1");
    HX_ASSERT(I->tracks[1].active_clip == 3 && !I->tracks[1].clip_playing && !I->song.ed_mask,   /* internal: no read-back says which tracks the editor moved */
              "closing the editor hands the track back to its Session clip");
    /* the song without the editor: its stop hands back as ever */
    song_cap_reset(h);
    song_play_from(h, 0);
    {
        const uint32_t t0 = song_now(h);
        song_run_to(h, t0 + ST(32) - 1);
        const song_on_t w[] = {{t0, 60}, {t0 + ST(8), 62}, {t0 + ST(16), 60}, {t0 + ST(24), 62}};
        song_expect(w, 4, "the editor closed: the song loop (R1) is back");
    }
    stop(h);
    HX_ASSERT(I->tracks[1].active_clip == 3, "without the editor the stop hands the track back");

    /* ---- closed while the song plays, as the UI closes it (stop first): back to 3 ---- */
    edit(h, 1, id2);
    HX_ASSERT(I->tracks[1].active_clip == CLIP_HID0 + row2, "setup: on the copy");
    hx_set_param(h, "song_aud", "16 48");
    song_play_from(h, 16);
    song_run_to(h, song_now(h) + ST(4));
    hx_set_param(h, "transport", "stop");
    edit(h, 1, 0);
    hx_set_param(h, "song_aud", "-1");
    song_flush(h);
    HX_ASSERT(I->tracks[1].active_clip == 3, "closed after a stop: not back on the Session clip it was on");
    /* ...and in the other order (closed while the song runs, then stopped) */
    edit(h, 1, id2);
    song_play_from(h, 16);
    song_run_to(h, song_now(h) + ST(4));
    edit(h, 1, 0);
    HX_ASSERT(song_rb_pos(h).run, "setup: the song runs");
    hx_set_param(h, "transport", "stop");
    song_flush(h);
    HX_ASSERT(I->tracks[1].active_clip == 3 && !I->song.ed_mask, "closed while running, then stopped: not back on 3");   /* internal: no read-back says which tracks the editor moved */
    /* ...as the UI closes it now (the editor left while playing keeps
     * playing): the loop ends, the song plays on from where it is, the
     * editor's track in the region's copy; a later stop hands it back */
    edit(h, 1, id2);
    hx_set_param(h, "song_aud", "16 48");
    song_play_from(h, 16);
    song_run_to(h, song_now(h) + ST(4));
    edit(h, 1, 0);
    hx_set_param(h, "song_aud", "-1");
    song_cap_reset(h);
    {
        const uint32_t t0 = song_now(h);
        song_run_to(h, t0 + ST(28) - 1);
        HX_ASSERT(I->playing && song_rb_pos(h).run == 1, "left the editor while playing: the song stopped");
        const song_on_t w[] = {{t0 + ST(12), 64}};
        song_expect(w, 1, "left while playing: the region's copy plays on, no relaunch, nothing past it");
    }
    stop(h);
    HX_ASSERT(I->tracks[1].active_clip == 3 && !I->song.ed_mask, "left while playing, then stopped: not back on 3");   /* internal: no read-back says which tracks the editor moved */

    /* ---- clips playing (the song off): the editor never switches a clip under them ---- */
    I->tracks[1].active_clip = 3;
    hx_set_param(h, "transport", "play");
    for (int i = 0; i < 64; i++) hx_render(h, 1);
    HX_ASSERT(I->playing && song_rb_pos(h).run == 0, "setup: clips playing, the song off");
    edit(h, 1, id2);
    HX_ASSERT(I->tracks[1].active_clip == 3, "song_edit switched the clip under a playing one");
    edit(h, 1, 0);
    stop(h);

    /* ---- the keys are runtime only, and bad values close ---- */
    edit(h, 1, id2);
    hx_set_param(h, "song_aud", "16 48");
    HX_ASSERT(I->song.ed_id == id2 && I->song.aud, "setup");   /* internal: no read-back of the editor's region or its loop */
    hx_set_param(h, "song_aud", "48 16");
    HX_ASSERT(!I->song.aud, "b <= a ends the loop");   /* internal: no read-back of the editor's loop */
    hx_set_param(h, "song_edit", "9 1");
    HX_ASSERT(!I->song.ed_id, "a bad track closes the editor");   /* internal: no read-back of the editor's region */
    edit(h, 1, id2);
    hx_set_param(h, "song_aud", "16 48");
    song_save_blob(I, song_blob);
    song_load_blob(I, song_blob);
    HX_ASSERT(!I->song.ed_id && !I->song.aud, "a load drops the editor's state");   /* internal: no read-back of the editor's region or its loop */

    hx_destroy(h);
    printf("PASS: the region clip editor: its clip, its loop\n");
    return 0;
}
