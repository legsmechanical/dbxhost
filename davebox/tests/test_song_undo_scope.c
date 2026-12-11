/* tests/test_song_undo_scope.c — what an undo step covers, and when it runs.
 *   A clip cut's link record belongs to its own step: a later cut on another
 *   track never moves the first track's links on that later step's Undo.
 *   A clip undo step naming a region's copy goes once the song lets go of
 *   that row: Undo never writes the old take over a new region on the row.
 *   Flatten Song (one Combine over the whole song) is one Undo step.
 *   While playing, song Undo / Redo of a step made by Combine or Make unique
 *   is refused (SONG_JOB_PLAYING); any other step's Undo runs.
 *   A malformed edit answers (no staged step left behind, Undo not BUSY).
 *   A refusal for room drops the undo step only if its own rows took it. */
#include "song_test_util.h"

static hx_t *H;
static seq8_instance_t *I;
static song_t *S;

static void wait_jobs(void) {
    for (int k = 0; k < 8000 && (S->ur.busy || S->job_head != S->job_tail || S->uq.op); k++) hx_render(H, 1);
    HX_ASSERT(!S->ur.busy && S->job_head == S->job_tail && !S->uq.op, "the jobs never finished");
    hx_render(H, 2);
}
static int edit(const char *k, const char *v) {
    const uint32_t q = S->job_seq;
    hx_set_param(H, k, v);
    wait_jobs();
    HX_ASSERT(S->job_seq != q, k);
    return S->job_err;
}
static void link1(int start, int t, int c) {
    char v[48];
    snprintf(v, sizeof v, "%d %d %d", start, t, c);
    hx_set_param(H, "song_link", v);
    hx_set_param(H, "song_link_done", "");
    wait_jobs();
}
static int row_of(int t, uint32_t start) {
    for (int i = 0; i < S->rg_n[t]; i++) if (song_st(S, t, i) == start) return S->rg[t][i].row;
    return -1;
}
static int src_of(int t, uint32_t start) {
    for (int i = 0; i < S->rg_n[t]; i++) if (song_st(S, t, i) == start) return S->rg[t][i].lnk - 1;
    return -1;
}
static int has_pitch(int t, int c, int pitch) {
    const clip_t *cl = &I->tracks[t].clips[c];
    for (int k = 0; k < SEQ_STEPS; k++)
        for (int n = 0; n < cl->step_note_count[k]; n++) if (cl->step_notes[k][n] == pitch) return 1;
    return 0;
}
static void run_to_pos(uint32_t p) {
    int g = 0;
    while (!(S->run == SONG_RUNNING && song_pos(I) == p && I->master_tick_in_step == 0) && g++ < 200000) hx_render(H, 1);
    HX_ASSERT(g < 200000, "the song never reached the position");
}
static void pad(int pitch) {
    const uint8_t n = (uint8_t)(68 + pitch - 60);
    const uint8_t on[3] = { 0x90, n, 100 }, off[3] = { 0x80, n, 0 };
    char v[16];
    hx_send_midi(H, on, 3, MOVE_MIDI_SOURCE_INTERNAL);
    snprintf(v, sizeof v, "%d 100", pitch);
    hx_set_param(H, "t1_record_note_on", v);
    hx_render(H, 4);
    hx_send_midi(H, off, 3, MOVE_MIDI_SOURCE_INTERNAL);
    snprintf(v, sizeof v, "%d", pitch);
    hx_set_param(H, "t1_record_note_off", v);
}

int main(void) {
    H = hx_create(NULL);
    I = (seq8_instance_t *)H->inst;
    S = &I->song;
    HX_NO_LEAD(H);
    I->active_track = 1;
    hx_set_param(H, "t1_padmap",
        "60 61 62 63 64 65 66 67 68 69 70 71 72 73 74 75 "
        "76 77 78 79 80 81 82 83 84 85 86 87 88 89 90 91");

    /* ---- a cut's link record is its own step's ---- */
    song_note(H, 1, 0, 0, 60);
    song_note(H, 2, 0, 0, 62);
    link1(0, 1, 0);
    link1(16, 2, 0);
    hx_set_param(H, "clip_cut", "2 0 2 3");
    HX_ASSERT(src_of(2, 16) == 3, "setup: track 2's link followed its cut");
    hx_set_param(H, "clip_cut", "1 0 1 5");
    HX_ASSERT(src_of(1, 0) == 5, "setup: track 1's link followed its cut");
    hx_set_param(H, "undo_restore", "1");
    HX_ASSERT(src_of(1, 0) == 0, "Undo: track 1's link back");
    HX_ASSERT(src_of(2, 16) == 3, "Undo of track 1's cut moved track 2's link");
    hx_set_param(H, "song_clear", "");
    song_flush(H);

    /* ---- a clip undo step naming a released row ---- */
    hx_set_param(H, "t1_c0_clear", "1");
    song_note(H, 1, 0, 0, 72);
    song_note(H, 1, 2, 0, 74);                         /* (the next region's source) */
    link1(0, 1, 0);
    HX_ASSERT(edit("song_unique", "0") == SONG_JOB_OK, "setup: unique");
    const int r1 = row_of(1, 0), c1 = CLIP_HID0 + r1;
    song_play_from(H, 0);
    run_to_pos(2);
    hx_set_param(H, "t1_recording", "1");
    HX_ASSERT(I->tracks[1].recording && I->tracks[1].active_clip == c1, "setup: recording the copy");
    run_to_pos(5);
    pad(80);
    hx_set_param(H, "t1_recording", "0");
    hx_set_param(H, "transport", "stop");
    song_flush(H);
    HX_ASSERT(has_pitch(1, c1, 80), "setup: the take in the copy");
    hx_set_param(H, "song_clear", "");
    song_flush(H);
    /* (no clip edit between: the take is still the clip undo step) */
    link1(0, 1, 2);
    HX_ASSERT(edit("song_unique", "0") == SONG_JOB_OK && row_of(1, 0) == r1, "setup: a new copy on the same row");
    HX_ASSERT(has_pitch(1, c1, 74) && !has_pitch(1, c1, 72) && !has_pitch(1, c1, 80), "setup: the new copy's content");
    hx_set_param(H, "undo_restore", "1");
    HX_ASSERT(has_pitch(1, c1, 74) && !has_pitch(1, c1, 72), "Undo wrote an old take's step over the row's new region");
    hx_set_param(H, "song_clear", "");
    song_flush(H);

    /* ---- Flatten Song (the whole song, first region to last, through one
     * Combine — gaps included): one Undo puts every region back, Redo flattens
     * it again ---- */
    link1(0, 1, 0);
    link1(16, 1, 0);
    link1(48, 1, 0);
    HX_ASSERT(S->sr_n == 3, "setup: three regions");
    HX_ASSERT(edit("song_combine", "0 48") == SONG_JOB_OK && S->sr_n == 1, "setup: flattened");
    HX_ASSERT(edit("song_undo", "") == SONG_JOB_OK && S->sr_n == 3, "Undo of Flatten Song did not put the song's regions back");
    HX_ASSERT(edit("song_redo", "") == SONG_JOB_OK && S->sr_n == 1, "Redo of Flatten Song did not flatten it again");
    hx_set_param(H, "song_clear", "");
    song_flush(H);

    /* ---- Undo / Redo while playing ---- */
    link1(0, 1, 0);
    link1(16, 1, 0);
    HX_ASSERT(edit("song_combine", "0 16") == SONG_JOB_OK && S->sr_n == 1, "setup: combined");
    song_play_from(H, 0);
    run_to_pos(3);
    HX_ASSERT(edit("song_undo", "") == SONG_JOB_PLAYING && S->sr_n == 1, "Undo of a Combine ran while playing");
    hx_set_param(H, "transport", "stop");
    song_flush(H);
    HX_ASSERT(edit("song_undo", "") == SONG_JOB_OK && S->sr_n == 2, "Undo of a Combine, stopped");
    song_play_from(H, 0);
    run_to_pos(3);
    HX_ASSERT(edit("song_redo", "") == SONG_JOB_PLAYING && S->sr_n == 2, "Redo of a Combine ran while playing");
    HX_ASSERT(edit("song_len", "16 32") == SONG_JOB_OK && S->sr_n == 2, "a length edit while playing was refused");
    HX_ASSERT(edit("song_undo", "") == SONG_JOB_OK, "Undo of a length edit while playing was refused");
    HX_ASSERT(edit("song_redo", "") == SONG_JOB_OK, "Redo of a length edit while playing was refused");
    hx_set_param(H, "transport", "stop");
    song_flush(H);
    HX_ASSERT(edit("song_unique", "16") == SONG_JOB_OK, "setup: Make unique");
    song_play_from(H, 0);
    run_to_pos(3);
    HX_ASSERT(edit("song_undo", "") == SONG_JOB_PLAYING, "Undo of Make unique ran while playing");
    hx_set_param(H, "transport", "stop");
    song_flush(H);

    /* ---- a malformed edit answers ---- */
    { const uint32_t q = S->job_seq;
      hx_set_param(H, "song_link", "15984 1 0");
      hx_render(H, 2);
      HX_ASSERT(S->job_seq != q && S->job_err == SONG_JOB_BARS && !S->ud_pend, "a link past the song's end was not answered"); }
    { const uint32_t q = S->job_seq;
      hx_set_param(H, "song_link", "0 99 0");
      hx_render(H, 2);
      HX_ASSERT(S->job_seq != q && S->job_err != SONG_JOB_OK && !S->ud_pend, "a link on no track was not answered"); }
    {   /* every malformed timeline edit answers, and leaves no staged step */
        static const char *const bad[][2] = {
            { "song_link_row", "15984 1" }, { "song_link_row", "0 99" }, { "song_link_row", "x" },
            { "song_link", "" }, { "song_len", "" }, { "song_len", "9999 16" }, { "song_out", "" },
            { "song_blank", "" }, { "song_new", "" }, { "song_rm", "-1" }, { "song_rm", "-1 9999" },
            { "song_clr", "-1" }, { "song_ins", "-1" }, { "song_split", "" }, { "song_split", "9999" },
            { "song_color", "" }, { "song_paste", "" }, { "song_unique", "9999" }, { "song_combine", "" },
            { "song_link", "-12 5 4" },
        };
        for (size_t k = 0; k < sizeof bad / sizeof bad[0]; k++) {
            const uint32_t q = S->job_seq;
            char m[96];
            hx_set_param(H, bad[k][0], bad[k][1]);
            hx_render(H, 2);
            snprintf(m, sizeof m, "%s \"%s\": answered %d, staged %d", bad[k][0], bad[k][1], S->job_seq != q, S->ud_pend);
            HX_ASSERT(S->job_seq != q && !S->ud_pend, m);
        }
    }
    HX_ASSERT(edit("song_undo", "") != SONG_JOB_BUSY, "Undo BUSY behind a malformed edit");
    hx_set_param(H, "song_clear", "");
    song_flush(H);

    /* ---- room: a step holding none of its own stays ---- */
    for (int k = 0; k < SONG_ROWS; k++) link1(k * 16, 1, 0);
    HX_ASSERT(S->rg_n[1] == SONG_ROWS && S->ud[SONG_UD_UNDO].ok, "setup: a full track, its last link undoable");
    { char v[32]; snprintf(v, sizeof v, "%d 1 0", SONG_ROWS * 16);
      const int e = edit("song_link", v);
      hx_set_param(H, "song_link_done", "");
      wait_jobs();
      HX_ASSERT(e == SONG_JOB_ROWS, "the link past a full track was not refused"); }
    HX_ASSERT(S->ud[SONG_UD_UNDO].ok, "the refusal dropped an undo step that held no row");
    HX_ASSERT(edit("song_undo", "") == SONG_JOB_OK && S->rg_n[1] == SONG_ROWS - 1, "Undo: the last link goes");

    hx_destroy(H);
    printf("PASS: what an undo step covers, and when it runs\n");
    return 0;
}
