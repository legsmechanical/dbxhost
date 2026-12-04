/* tests/test_song_take_region.c — a take stays inside the region it was taken
 * in. While the song plays, Record on a track sitting on a region's copy
 * records into that copy; when the playhead leaves the region (into the next
 * region, linked or another copy, or a gap), the take ends right there: not
 * one note lands in what plays next, and Record reads off (tN_recording 0,
 * rec_err SONG_JOB_TAKE_END). The take's Undo takes back exactly the take. A
 * loop that turns back onto the same region carries the take on. */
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
/* render until the song is at step p, at its first tick */
static void run_to_pos(hx_t *h, uint32_t p) {
    seq8_instance_t *I = (seq8_instance_t *)h->inst;
    int g = 0;
    while (!(I->song.run == SONG_RUNNING && song_pos(I) == p && I->master_tick_in_step == 0) && g++ < 200000) hx_render(h, 1);
    HX_ASSERT(g < 200000, "the song never reached the position");
}
/* a pad as the UI plays it while recording */
static void pad(hx_t *h, int pitch) {
    const uint8_t n = (uint8_t)(68 + pitch - 60);      /* (the pad the padmap gives this pitch) */
    const uint8_t on[3] = { 0x90, n, 100 }, off[3] = { 0x80, n, 0 };
    char v[16];
    hx_send_midi(h, on, 3, MOVE_MIDI_SOURCE_INTERNAL);
    snprintf(v, sizeof v, "%d 100", pitch);
    hx_set_param(h, "t1_record_note_on", v);
    hx_render(h, 4);
    hx_send_midi(h, off, 3, MOVE_MIDI_SOURCE_INTERNAL);
    snprintf(v, sizeof v, "%d", pitch);
    hx_set_param(h, "t1_record_note_off", v);
}
static int has_pitch(seq8_instance_t *I, int t, int c, int pitch) {
    const clip_t *cl = &I->tracks[t].clips[c];
    for (int k = 0; k < SEQ_STEPS; k++)
        for (int n = 0; n < cl->step_note_count[k]; n++) if (cl->step_notes[k][n] == pitch) return 1;
    return 0;
}
static int row_at(seq8_instance_t *I, int t, uint32_t start) {
    for (int i = 0; i < I->song.rg_n[t]; i++)
        if (I->song.rg[t][i].start == start && !SONG_RG_LINKED(&I->song.rg[t][i])) return I->song.rg[t][i].row;
    return -1;
}

int main(void) {
    hx_t *h = hx_create(NULL);
    seq8_instance_t *I = (seq8_instance_t *)h->inst;
    song_t *s = &I->song;
    HX_NO_LEAD(h);
    I->active_track = 1;
    hx_set_param(h, "t1_padmap",
        "60 61 62 63 64 65 66 67 68 69 70 71 72 73 74 75 "
        "76 77 78 79 80 81 82 83 84 85 86 87 88 89 90 91");
    song_note(h, 1, 0, 0, 72);

    /* ---- R1 [0,16) unique, R2 [16,32) linked to clip 0 (finding's case) ---- */
    link1(h, 0, 1, 0);
    link1(h, 16, 1, 0);
    hx_set_param(h, "song_unique", "0");
    wait_jobs(h);
    const int r1 = row_at(I, 1, 0);
    HX_ASSERT(r1 >= 0 && s->sr_n == 2, "setup: R1 unique, R2 linked");
    const int c1 = CLIP_HID0 + r1;

    song_play_from(h, 0);
    run_to_pos(h, 2);
    { const uint32_t rs = s->rec_seq;
      hx_set_param(h, "t1_recording", "1");
      HX_ASSERT(I->tracks[1].recording && I->tracks[1].active_clip == c1 && s->rec_seq == rs, "setup: recording R1's copy"); }
    run_to_pos(h, 5);
    pad(h, 80);                                        /* in R1: its copy takes it */
    { const uint32_t rs = s->rec_seq;
      run_to_pos(h, 21);
      char m[160];
      snprintf(m, sizeof m, "into the linked region: recording %d, active %d, rec_seq +%u err %d",
               I->tracks[1].recording, I->tracks[1].active_clip, s->rec_seq - rs, s->rec_err);
      HX_ASSERT(!I->tracks[1].recording && s->rec_seq == rs + 1 && s->rec_err == SONG_JOB_TAKE_END, m); }
    pad(h, 81);                                        /* in R2: nowhere (Record is off) */
    { char b[8]; hx_get_param(h, "t1_recording", b, sizeof b); HX_ASSERT(b[0] == '0', "tN_recording reads the take on"); }
    hx_set_param(h, "t1_recording", "0");             /* (the UI's own Record-off, after) */
    hx_set_param(h, "transport", "stop");
    song_flush(h);
    HX_ASSERT(has_pitch(I, 1, c1, 80), "the take is not in R1's copy");
    HX_ASSERT(!has_pitch(I, 1, 0, 81) && !has_pitch(I, 1, 0, 80), "the take wrote through the link into the Session clip");
    /* Undo: exactly the take */
    hx_set_param(h, "undo_restore", "1");
    HX_ASSERT(!has_pitch(I, 1, c1, 80) && has_pitch(I, 1, c1, 72) && has_pitch(I, 1, 0, 72) && !has_pitch(I, 1, 0, 81),
              "Undo did not take back exactly the take");

    /* ---- a copy into the next copy: R2 made unique too ---- */
    hx_set_param(h, "song_unique", "16");
    wait_jobs(h);
    const int r2 = row_at(I, 1, 16);
    HX_ASSERT(r2 >= 0 && r2 != r1, "setup: R2 unique");
    song_play_from(h, 0);
    run_to_pos(h, 2);
    hx_set_param(h, "t1_recording", "1");
    run_to_pos(h, 18);
    HX_ASSERT(!I->tracks[1].recording && s->rec_err == SONG_JOB_TAKE_END, "copy to copy: the take ran on");
    pad(h, 83);
    hx_set_param(h, "transport", "stop");
    song_flush(h);
    HX_ASSERT(!has_pitch(I, 1, CLIP_HID0 + r2, 83), "copy to copy: the take wrote into the next region's copy");

    /* ---- a loop onto the same region carries the take on; one into another ends it ---- */
    hx_set_param(h, "song_loop", "0 16");
    hx_set_param(h, "song_loop_on", "1");
    song_play_from(h, 0);
    run_to_pos(h, 2);
    hx_set_param(h, "t1_recording", "1");
    run_to_pos(h, 15);
    run_to_pos(h, 3);                                  /* wrapped back into R1 */
    HX_ASSERT(I->tracks[1].recording, "a loop back onto the take's own region ended it");
    hx_set_param(h, "t1_recording", "0");
    hx_set_param(h, "transport", "stop");
    song_flush(h);
    hx_set_param(h, "song_loop", "16 32");             /* play from R1, the loop turns back into R2 */
    hx_set_param(h, "song_loop_on", "0");
    song_play_from(h, 0);
    run_to_pos(h, 2);
    hx_set_param(h, "t1_recording", "1");
    hx_set_param(h, "song_jump", "16");               /* a jump (Launch quantize: on the grid) */
    hx_render(h, 2);
    HX_ASSERT(!I->tracks[1].recording && s->rec_err == SONG_JOB_TAKE_END && song_pos(I) >= 16 && song_pos(I) < 32, "a jump into another region did not end the take");
    hx_set_param(h, "transport", "stop");
    song_flush(h);

    /* ---- a gap after the region ends it too ---- */
    hx_set_param(h, "song_loop_clear", "");
    hx_set_param(h, "song_clr", "-1 16 32");
    song_note(h, 2, 0, 0, 60);
    link1(h, 32, 2, 0);                                /* (the song runs on to 48) */
    song_play_from(h, 0);
    run_to_pos(h, 2);
    hx_set_param(h, "t1_recording", "1");
    run_to_pos(h, 17);
    HX_ASSERT(!I->tracks[1].recording && s->rec_err == SONG_JOB_TAKE_END, "into a gap: the take ran on");
    hx_set_param(h, "transport", "stop");
    song_flush(h);

    hx_destroy(h);
    printf("PASS: a take stays inside the region it was taken in\n");
    return 0;
}
