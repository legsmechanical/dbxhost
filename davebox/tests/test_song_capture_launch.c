/* tests/test_song_capture_launch.c — Capture and the clip keys with a region's
 * copy (a hidden row, past the Session clips).
 *   Capture while the song plays a region's copy lands in that copy, never
 *   clamped onto Session clip 15. Capture into a Session clip a linked region
 *   is playing follows Record's rule (refused, SONG_JOB_LINKED). Capture into
 *   a copy the song is not playing is refused (SONG_JOB_COPY_IDLE), and each
 *   refusal moves rec_seq.
 *   tN_launch_keep and transport play_focus with a hidden index do nothing to
 *   the Session clips (plain Play for play_focus). */
#include "song_test_util.h"

static void link1(hx_t *h, int start, int t, int c) {
    char v[48];
    snprintf(v, sizeof v, "%d %d %d", start, t, c);
    hx_set_param(h, "song_link", v);
    hx_set_param(h, "song_link_done", "");
}
static void wait_jobs(hx_t *h) {
    seq8_instance_t *inst = (seq8_instance_t *)h->inst;
    for (int k = 0; k < 8000 && (inst->song.ur.busy || inst->song.uq.op || inst->song.job_head != inst->song.job_tail); k++) hx_render(h, 1);
    HX_ASSERT(!inst->song.ur.busy && !inst->song.uq.op && inst->song.job_head == inst->song.job_tail, "the jobs never finished");
}
static void run_to_pos(hx_t *h, uint32_t p) {
    seq8_instance_t *I = (seq8_instance_t *)h->inst;
    int g = 0;
    while (!(I->song.run == SONG_RUNNING && song_pos(I) == p && I->master_tick_in_step == 0) && g++ < 200000) hx_render(h, 1);
    HX_ASSERT(g < 200000, "the song never reached the position");
}
static int has_pitch(seq8_instance_t *I, int t, int c, int pitch) {
    const clip_t *cl = &I->tracks[t].clips[c];
    for (int k = 0; k < SEQ_STEPS; k++)
        for (int n = 0; n < cl->step_note_count[k]; n++) if (cl->step_notes[k][n] == pitch) return 1;
    return 0;
}
/* a few notes into the capture ring, as played live */
static void play_live(hx_t *h, int t, int pitch) {
    seq8_instance_t *I = (seq8_instance_t *)h->inst;
    for (int k = 0; k < 3; k++) {
        live_note_on(I, &I->tracks[t], (uint8_t)pitch, 100);
        hx_render(h, 8);
        live_note_off(I, &I->tracks[t], (uint8_t)pitch);
        hx_render(h, 30);
    }
}
static void commit(hx_t *h, int t, int c) {
    char k[32], v[16];
    snprintf(k, sizeof k, "t%d_capture_commit", t);
    snprintf(v, sizeof v, "%d", c);
    hx_set_param(h, k, v);
}

int main(void) {
    hx_t *h = hx_create(NULL);
    seq8_instance_t *I = (seq8_instance_t *)h->inst;
    song_t *s = &I->song;
    HX_NO_LEAD(h);
    song_note(h, 1, 0, 0, 72);
    link1(h, 0, 1, 0);
    link1(h, 16, 1, 0);
    hx_set_param(h, "song_unique", "0");
    wait_jobs(h);
    int r1 = -1;
    for (int i = 0; i < s->rg_n[1]; i++) if (s->rg[1][i].start == 0 && !SONG_RG_LINKED(&s->rg[1][i])) r1 = s->rg[1][i].row;
    HX_ASSERT(r1 >= 0, "setup: R1 unique");
    const int c1 = CLIP_HID0 + r1;

    /* ---- capture into the copy the song plays ---- */
    song_play_from(h, 0);
    run_to_pos(h, 1);
    HX_ASSERT(I->tracks[1].active_clip == c1, "setup: the song plays R1's copy");
    play_live(h, 1, 66);
    HX_ASSERT(capture_pending_for_track(I, 1) > 0, "setup: nothing captured");
    { const uint32_t rs = s->rec_seq;
      commit(h, 1, c1);
      HX_ASSERT(s->rec_seq == rs, "capture into the playing copy was refused"); }
    HX_ASSERT(has_pitch(I, 1, c1, 66), "capture did not land in the region's copy");
    HX_ASSERT(!has_pitch(I, 1, 15, 66) && !has_pitch(I, 1, 0, 66), "capture landed in a Session clip");

    /* ---- capture into the Session clip a linked region plays: refused ---- */
    run_to_pos(h, 17);
    HX_ASSERT(I->tracks[1].active_clip == 0, "setup: the song plays the linked clip");
    play_live(h, 1, 67);
    { const uint32_t rs = s->rec_seq;
      commit(h, 1, 0);
      HX_ASSERT(s->rec_seq == rs + 1 && s->rec_err == SONG_JOB_LINKED, "capture into a linked region's clip was not refused"); }
    HX_ASSERT(!has_pitch(I, 1, 0, 67), "capture wrote through the link");
    /* ---- capture into a copy the song is not on: refused ---- */
    play_live(h, 1, 68);
    { const uint32_t rs = s->rec_seq;
      commit(h, 1, c1);
      HX_ASSERT(s->rec_seq == rs + 1 && s->rec_err == SONG_JOB_COPY_IDLE, "capture into a copy not playing was not refused"); }
    HX_ASSERT(!has_pitch(I, 1, c1, 68) && !has_pitch(I, 1, 15, 68), "capture into a copy not playing wrote");
    hx_set_param(h, "transport", "stop");
    song_flush(h);

    /* ---- stopped: a copy is refused ---- */
    live_note_on(I, &I->tracks[1], 69, 100); hx_render(h, 8); live_note_off(I, &I->tracks[1], 69); hx_render(h, 8);
    { const uint32_t rs = s->rec_seq;
      commit(h, 1, c1);
      HX_ASSERT(s->rec_seq == rs + 1 && s->rec_err == SONG_JOB_COPY_IDLE && !I->playing, "a stopped capture into a copy was not refused"); }
    HX_ASSERT(!has_pitch(I, 1, c1, 69) && !has_pitch(I, 1, 15, 69), "a stopped capture into a copy wrote");

    /* ---- launch_keep / play_focus with a hidden index ---- */
    hx_set_param(h, "song_clear", "");
    song_flush(h);
    song_note(h, 2, 3, 0, 60);
    song_note(h, 2, 15, 0, 61);
    I->tracks[2].active_clip = 3;
    { char v[8]; snprintf(v, sizeof v, "%d", CLIP_HID0);
      hx_set_param(h, "t2_launch_keep", v); }
    hx_render(h, 2);
    HX_ASSERT(I->tracks[2].active_clip == 3 && I->tracks[2].queued_clip != 15, "launch_keep with a hidden index launched clip 15");
    { char v[32]; snprintf(v, sizeof v, "play_focus:2:%d", CLIP_HID0 + 3);
      hx_set_param(h, "transport", v); }
    hx_render(h, 2);
    HX_ASSERT(I->playing && I->tracks[2].active_clip == 3, "play_focus with a hidden index focused a Session clip");
    hx_set_param(h, "transport", "stop");
    song_flush(h);

    hx_destroy(h);
    printf("PASS: Capture and the clip keys with a region's copy\n");
    return 0;
}
