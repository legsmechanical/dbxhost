/* tests/test_song_undo.c — Undo in song mode: one step, as everywhere else.
 * Each song screen edit is one step (a region still being made, its tracks
 * tapped in, is one step with all its links); Undo puts the regions back as
 * they were, Redo puts the edit back. A deleted unique region comes back with
 * its notes: the rows a kept step names are not freed until the step goes.
 * A no-op leaves the step alone; a change no step covers (Clear Song, a put)
 * leaves nothing to undo (the step goes at once, its rows freed). The UI's cue (ud_seq, the digest's last field)
 * moves once per step made, never on Undo or Redo. */
#include "song_test_util.h"

static hx_t *H;
static seq8_instance_t *I;
static song_t *S;

static void wait_jobs(void) {
    for (int k = 0; k < 8000 && (S->ur.busy || S->job_head != S->job_tail || S->uq.op); k++) hx_render(H, 1);
    HX_ASSERT(!S->ur.busy && S->job_head == S->job_tail && !S->uq.op, "the jobs never finished");
    hx_render(H, 2);
}
/* set_param, then the answer: job_err of the edit */
static int edit(const char *k, const char *v) {
    const uint32_t q = S->job_seq;
    hx_set_param(H, k, v);
    wait_jobs();
    HX_ASSERT(S->job_seq != q, k);
    return S->job_err;
}
static int sr_at(uint32_t start) {
    for (int k = 0; k < S->sr_n; k++) if (S->sr[k].start == start) return k;
    return -1;
}
static void steps_of(int t, int c, char *out, int n) {
    char k[40];
    snprintf(k, sizeof k, "t%d_c%d_steps", t, c);
    hx_get_param(H, k, out, n);
}
static int row_of(int t, uint32_t start) {
    for (int i = 0; i < S->rg_n[t]; i++) if (S->rg[t][i].start == start) return S->rg[t][i].row;
    return -1;
}

int main(void) {
    H = hx_create(NULL);
    I = (seq8_instance_t *)H->inst;
    S = &I->song;
    HX_NO_LEAD(H);
    for (int st = 0; st < 16; st += 4) { song_note(H, 1, 0, st, 60); song_note(H, 2, 0, st, 62); }
    song_note(H, 1, 1, 2, 64);

    /* ---- nothing yet ---- */
    HX_ASSERT(edit("song_undo", "") == SONG_JOB_NOUNDO, "a new song: nothing to undo");
    HX_ASSERT(edit("song_redo", "") == SONG_JOB_NOUNDO, "...or redo");

    /* ---- a region made with two tracks is one step ---- */
    uint32_t cue = S->ud_seq;
    hx_set_param(H, "song_link", "0 1 0");
    hx_set_param(H, "song_link", "0 2 0");
    hx_set_param(H, "song_link_done", "");
    wait_jobs();
    HX_ASSERT(S->sr_n == 1 && S->sr[0].tracks == 0x06, "set up: one region, tracks 1 and 2");
    HX_ASSERT(S->ud_seq == cue + 1, "the region's two links made one step");
    HX_ASSERT(edit("song_undo", "") == SONG_JOB_OK && S->sr_n == 0 && S->rg_n[1] == 0 && S->rg_n[2] == 0,
              "Undo: the region is gone, both tracks");
    HX_ASSERT(edit("song_undo", "") == SONG_JOB_NOUNDO, "one step only");
    HX_ASSERT(edit("song_redo", "") == SONG_JOB_OK && S->sr_n == 1 && S->sr[0].tracks == 0x06,
              "Redo: the region is back with both tracks");
    HX_ASSERT(S->ud_seq == cue + 1, "Undo and Redo do not move the UI's cue");
    HX_ASSERT(edit("song_undo", "") == SONG_JOB_OK && S->sr_n == 0, "Undo after Redo");
    HX_ASSERT(edit("song_redo", "") == SONG_JOB_OK && S->sr_n == 1, "...and Redo again");

    /* ---- a resize, then Undo: the length it had ---- */
    const uint32_t len0 = S->sr[0].len;
    HX_ASSERT(edit("song_len", "0 64") == SONG_JOB_OK && S->sr[0].len == 64, "resized to 4 bars");
    HX_ASSERT(edit("song_undo", "") == SONG_JOB_OK && S->sr[0].len == len0, "Undo: its length before");
    HX_ASSERT(edit("song_redo", "") == SONG_JOB_OK && S->sr[0].len == 64, "Redo: 4 bars again");

    /* ---- Make unique, Undo: linked again; Redo: unique on the same rows ---- */
    HX_ASSERT(edit("song_unique", "0") == SONG_JOB_OK && (S->sr[0].flags & SONG_SR_UNIQUE), "made unique");
    const int r1 = row_of(1, 0), r2 = row_of(2, 0);
    HX_ASSERT(r1 >= 0 && r1 < SONG_ROWS && r2 >= 0 && r2 < SONG_ROWS, "each track has a copy");
    HX_ASSERT(edit("song_undo", "") == SONG_JOB_OK && !(S->sr[0].flags & SONG_SR_UNIQUE)
              && SONG_RG_LINKED(&S->rg[1][0]) && SONG_RG_LINKED(&S->rg[2][0]), "Undo: linked again");
    HX_ASSERT((song_hid_mask(S) >> r1) & 1u, "the copies' rows are kept for Redo");
    HX_ASSERT(edit("song_redo", "") == SONG_JOB_OK && (S->sr[0].flags & SONG_SR_UNIQUE)
              && row_of(1, 0) == r1 && row_of(2, 0) == r2, "Redo: unique on the same rows");

    /* ---- the copy edited, the region deleted, Undo: back with its notes ---- */
    {
        char k[48];
        snprintf(k, sizeof k, "t1_c%d_step_7_toggle", CLIP_HID0 + r1);
        hx_set_param(H, k, "67 100");
    }
    char before[512], after[512];
    steps_of(1, CLIP_HID0 + r1, before, sizeof before);
    HX_ASSERT(strchr(before, '1') != NULL, "the copy has notes");
    cue = S->ud_seq;
    HX_ASSERT(edit("song_rm", "-1 0 64") == SONG_JOB_OK && S->sr_n == 0, "deleted, the gap closed");
    HX_ASSERT(S->ud_seq == cue + 1, "the delete is the step");
    HX_ASSERT((song_hid_mask(S) >> r1) & 1u, "its rows are kept while the step can bring them back");
    HX_ASSERT(edit("song_undo", "") == SONG_JOB_OK && S->sr_n == 1 && (S->sr[0].flags & SONG_SR_UNIQUE)
              && row_of(1, 0) == r1, "Undo: the unique region is back on its row");
    steps_of(1, CLIP_HID0 + r1, after, sizeof after);
    HX_ASSERT(!strcmp(before, after), "...with its notes, the edit in the copy too");

    /* ---- it plays after Undo ---- */
    song_cap_reset(H);
    song_play_from(H, 0);
    song_run_to(H, 16 * TICKS_PER_STEP);
    hx_set_param(H, "transport", "stop");
    song_flush(H);
    {
        int n67 = 0, n62 = 0;
        for (int i = 0; i < song_on_n; i++) { n67 += song_ons[i].note == 67; n62 += song_ons[i].note == 62; }
        HX_ASSERT(n67 >= 1 && n62 >= 1, "the region plays again, the copy's own note too");
        HX_ASSERT(song_hung() == 0, "no note left hanging");
    }

    /* ---- a no-op does not replace the step ---- */
    {
        char v[16];
        snprintf(v, sizeof v, "0 %d", S->sr[0].color);
        cue = S->ud_seq;
        HX_ASSERT(edit("song_color", v) == SONG_JOB_OK && S->ud_seq == cue, "the same color: no step");
        HX_ASSERT(edit("song_redo", "") == SONG_JOB_OK && S->sr_n == 0, "the delete's Redo is still there");
    }

    /* ---- a new step lets the old one's rows go ---- */
    HX_ASSERT((song_hid_mask(S) >> r1) & 1u, "deleted again: the rows kept for Undo");
    HX_ASSERT(edit("song_link", "0 1 1") == SONG_JOB_OK && S->sr_n == 1, "a new region");
    hx_set_param(H, "song_link_done", "");
    wait_jobs();
    HX_ASSERT(!((song_hid_mask(S) >> r1) & 1u) && !((song_hid_mask(S) >> r2) & 1u),
              "the step that could bring the unique region back is gone: its rows are free");
    HX_ASSERT(edit("song_undo", "") == SONG_JOB_OK && S->sr_n == 0, "Undo: the new region goes");

    /* ---- a change no step covers: nothing to undo ---- */
    HX_ASSERT(edit("song_redo", "") == SONG_JOB_OK && S->sr_n == 1, "Redo");
    song_put(H, 1, 0, 64, 16, 1);
    wait_jobs();
    HX_ASSERT(edit("song_undo", "") == SONG_JOB_NOUNDO && S->rg_n[1] == 2, "a put since: the step went with it, nothing undone");
    HX_ASSERT(edit("song_len", "0 32") == SONG_JOB_OK, "a resize");
    hx_set_param(H, "song_clear", "");
    wait_jobs();
    HX_ASSERT(edit("song_undo", "") == SONG_JOB_NOUNDO && S->sr_n == 0, "Clear Song: nothing to undo");
    for (int t = 0; t < SONG_TRACKS; t++) HX_ASSERT(S->ukeep[t] == 0, "Clear Song keeps no rows");

    /* ---- Split here (a linked region: two linked halves; a unique one: a copy) and Combine: each one step ---- */
    hx_set_param(H, "song_link", "0 1 0");
    hx_set_param(H, "song_link", "0 2 0");
    hx_set_param(H, "song_link_done", "");
    wait_jobs();
    HX_ASSERT(edit("song_len", "0 32") == SONG_JOB_OK && S->sr_n == 1, "a 2-bar linked region");
    HX_ASSERT(edit("song_split", "16") == SONG_JOB_OK && S->sr_n == 2 && !(S->sr[1].flags & SONG_SR_UNIQUE), "split: two linked regions");
    HX_ASSERT(edit("song_undo", "") == SONG_JOB_OK && S->sr_n == 1 && S->sr[0].len == 32 && !(S->sr[0].flags & SONG_SR_UNIQUE),
              "Undo: one linked region again");
    HX_ASSERT(edit("song_redo", "") == SONG_JOB_OK && S->sr_n == 2, "Redo: split again");
    HX_ASSERT(edit("song_combine", "0 16") == SONG_JOB_OK && S->sr_n == 1 && (S->sr[0].flags & SONG_SR_UNIQUE), "combined");
    const int rc = row_of(1, 0);
    HX_ASSERT(edit("song_undo", "") == SONG_JOB_OK && S->sr_n == 2, "Undo: the two regions back");
    HX_ASSERT((song_hid_mask(S) >> rc) & 1u, "the combined copy's row kept for Redo");
    HX_ASSERT(edit("song_redo", "") == SONG_JOB_OK && S->sr_n == 1 && row_of(1, 0) == rc, "Redo: combined on its row");
    song_cap_reset(H);
    song_play_from(H, 0);
    song_run_to(H, 32 * TICKS_PER_STEP);
    hx_set_param(H, "transport", "stop");
    song_flush(H);
    {
        int n60 = 0;
        for (int i = 0; i < song_on_n; i++) n60 += song_ons[i].note == 60;
        HX_ASSERT(n60 >= 6 && song_hung() == 0, "the combined region plays after Redo");
    }
    HX_ASSERT(edit("song_split", "16") == SONG_JOB_OK && S->sr_n == 2 && (S->sr[1].flags & SONG_SR_UNIQUE),
              "a unique region split: its second half a copy");
    HX_ASSERT(edit("song_undo", "") == SONG_JOB_OK && S->sr_n == 1 && S->sr[0].len == 32 && (S->sr[0].flags & SONG_SR_UNIQUE),
              "Undo: the one unique region again");

    /* ---- the edge cases: each pins one rule of the engine's ---- */
    hx_set_param(H, "song_clear", "");
    wait_jobs();
    hx_set_param(H, "song_link", "0 1 0");
    hx_set_param(H, "song_link", "0 2 0");
    hx_set_param(H, "song_link_done", "");
    wait_jobs();
    HX_ASSERT(edit("song_unique", "0") == SONG_JOB_OK && (S->sr[0].flags & SONG_SR_UNIQUE), "edge set up: a unique region");
    {
        const int ru = row_of(1, 0);
        HX_ASSERT(edit("song_rm", "-1 0 16") == SONG_JOB_OK && S->sr_n == 0, "deleted");
        /* a kept row is not handed out as free */
        HX_ASSERT(song_free_row(I, 1, 0) != ru, "a row an undo step keeps is not a free row");
        HX_ASSERT(edit("song_undo", "") == SONG_JOB_OK && S->sr_n == 1, "Undo");
        /* a change no step covers, with no job behind it, drops the step at once */
        hx_set_param(H, "song_rgdel", "1 0");
        HX_ASSERT(!S->ud[SONG_UD_UNDO].ok && !S->ud[SONG_UD_REDO].ok, "song_rgdel: the steps went at once");
        HX_ASSERT(!((song_hid_mask(S) >> ru) & 1u) || row_of(2, 0) == ru, "...and the rows only they kept");
    }
    /* a new step clears Redo */
    hx_set_param(H, "song_clear", "");
    wait_jobs();
    HX_ASSERT(edit("song_link", "0 1 0") == SONG_JOB_OK, "a region");
    hx_set_param(H, "song_link_done", ""); wait_jobs();
    HX_ASSERT(edit("song_undo", "") == SONG_JOB_OK && S->sr_n == 0, "Undo");
    HX_ASSERT(edit("song_link", "32 2 0") == SONG_JOB_OK, "another region");
    hx_set_param(H, "song_link_done", ""); wait_jobs();
    HX_ASSERT(edit("song_redo", "") == SONG_JOB_NOUNDO, "a new step: the old Redo is gone");
    /* after Undo and Redo, a link onto the region is a new step, not part of its making */
    hx_set_param(H, "song_clear", "");
    wait_jobs();
    HX_ASSERT(edit("song_link", "0 1 0") == SONG_JOB_OK, "a region, track 1");
    HX_ASSERT(edit("song_undo", "") == SONG_JOB_OK && edit("song_redo", "") == SONG_JOB_OK && S->sr_n == 1, "Undo, Redo");
    HX_ASSERT(edit("song_link", "0 2 0") == SONG_JOB_OK && S->sr[0].tracks == 0x06, "track 2 tapped in");
    hx_set_param(H, "song_link_done", ""); wait_jobs();
    HX_ASSERT(edit("song_undo", "") == SONG_JOB_OK && S->sr_n == 1 && S->sr[0].tracks == 0x02,
              "Undo takes back track 2 only");
    /* busy: no step is taken, and Undo waits */
    S->hold[3] |= 1ull << 40;                       /* (a row held: as a copy under way) */
    HX_ASSERT(edit("song_redo", "") == SONG_JOB_BUSY && S->sr[0].tracks == 0x02, "Redo while the engine builds: TRY AGAIN");
    HX_ASSERT(edit("song_len", "0 32") == SONG_JOB_OK && S->sr[0].len == 32, "an edit while busy");
    S->hold[3] &= ~(1ull << 40);
    HX_ASSERT(edit("song_undo", "") == SONG_JOB_NOUNDO && edit("song_redo", "") == SONG_JOB_NOUNDO,
              "...is not undoable, and no older step survives it");
    /* Clear Song: the cue counts on; a load drops the step and its rows */
    {
        const uint32_t c0 = S->ud_seq;
        HX_ASSERT(c0 > 0, "the cue has moved by now");
        hx_set_param(H, "song_clear", "");
        wait_jobs();
        HX_ASSERT(S->ud_seq == c0, "Clear Song keeps the cue's count");
        hx_set_param(H, "song_link", "0 1 0");
        hx_set_param(H, "song_link", "0 2 0");
        hx_set_param(H, "song_link_done", "");
        wait_jobs();
        song_save_blob(I, song_blob);
        HX_ASSERT(edit("song_unique", "0") == SONG_JOB_OK, "unique");
        const int ru = row_of(1, 0);
        HX_ASSERT(edit("song_rm", "-1 0 16") == SONG_JOB_OK && ((song_hid_mask(S) >> ru) & 1u), "deleted, its row kept");
        song_load_blob(I, song_blob);
        wait_jobs();
        HX_ASSERT(!S->ud[SONG_UD_UNDO].ok && !S->ud[SONG_UD_REDO].ok, "a load: no step");
        for (int t = 0; t < SONG_TRACKS; t++) HX_ASSERT(S->ukeep[t] == 0, "a load keeps no rows");
    }

    /* ---- the digest carries the cue ---- */
    {
        char d[128];
        hx_get_param(H, "song_digest", d, sizeof d);
        unsigned v[10];
        HX_ASSERT(sscanf(d, "%u %u %u %u %u %u %u %u %u %u|", &v[0], &v[1], &v[2], &v[3], &v[4], &v[5], &v[6],
                         &v[7], &v[8], &v[9]) == 10 && v[9] == S->ud_seq, "song_digest's tenth field is ud_seq");
    }

    hx_destroy(H);
    printf("PASS: song_undo\n");
    return 0;
}
