/* tests/test_song_fit_empty.c — the region clip editor's switch to an EMPTY
 * clip (song_link "start t c 1", Josh 2026-12-02: "default length for newly
 * created clip should be region length when created via song clip edit"):
 * the clip a region gets takes the region's length — a linked region's
 * Session clip itself, a unique region's copy (and not the Session clip it
 * was copied from) — on a melodic and a drum track (every lane); clamped to
 * what a clip holds; a clip with content, and the plain 3-field link, keep
 * their own length. */
#include "song_test_util.h"

static void wait_jobs(hx_t *h) {
    seq8_instance_t *inst = (seq8_instance_t *)h->inst;
    for (int k = 0; k < 8000 && (inst->song.ur.busy || inst->song.job_head != inst->song.job_tail); k++) hx_render(h, 1);
    HX_ASSERT(!inst->song.ur.busy && inst->song.job_head == inst->song.job_tail, "the jobs never finished");
}
static int rg_at(seq8_instance_t *I, int t, uint32_t start) {
    for (int i = 0; i < I->song.rg_n[t]; i++) if (I->song.rg[t][i].start == start) return i;
    return -1;
}
/* the length of every lane of track t's drum clip c, or -1 if they differ */
static int lanes_len(seq8_instance_t *I, int t, int c) {
    const drum_clip_t *dc = I->tracks[t].drum_clips[c];
    if (!dc) return -2;
    const int n = dl_r(dc, 0)->clip.length;
    for (int l = 1; l < DRUM_LANES; l++) if (dl_r(dc, l)->clip.length != n) return -1;
    return n;
}

int main(void) {
    hx_t *h = hx_create(NULL);
    seq8_instance_t *I = (seq8_instance_t *)h->inst;
    song_t *s = &I->song;
    HX_NO_LEAD(h);

    /* track 1: clip 0 one bar of content, clip 1 empty; track 2 a drum track,
     * clip 0 with a hit, clip 1 empty; track 3 clip 0 content, clip 1 empty */
    song_note(h, 1, 0, 0, 60);
    song_note(h, 3, 0, 0, 64);
    hx_set_param(h, "t2_pad_mode", "1");
    hx_set_param(h, "t2_l0_note_add", "0 100 24");
    HX_ASSERT(I->tracks[1].clips[1].length == 16, "control: an empty clip's own length");

    /* a 3-bar linked region at 0 (tracks 1 and 2), a 3-bar one at 64 for Make unique */
    hx_set_param(h, "song_link", "0 1 0"); hx_set_param(h, "song_link", "0 2 0"); hx_set_param(h, "song_link_done", "");
    hx_set_param(h, "song_len", "0 48");
    HX_ASSERT(s->sr_n == 1 && s->sr[0].len == 48, "setup: the linked region");

    /* ---- the plain link of an empty clip: refused, nothing changed ---- */
    hx_set_param(h, "song_link", "0 1 1");
    HX_ASSERT(s->job_err == SONG_JOB_EMPTY && I->tracks[1].clips[1].length == 16, "the 3-field link took an empty clip");

    /* ---- linked: the Session clip itself takes the region's length ---- */
    hx_set_param(h, "song_link", "0 1 1 1");
    HX_ASSERT(s->job_err == SONG_JOB_OK && SONG_RG_SLOT(&s->rg[1][rg_at(I, 1, 0)]) == 1, "setup: linked to the empty clip");
    HX_ASSERT(I->tracks[1].clips[1].length == 48, "a linked empty clip did not take the region's length");
    hx_set_param(h, "t1_c1_length", "20");                 /* from there, any clip's length */
    HX_ASSERT(I->tracks[1].clips[1].length == 20, "its length could not be changed");

    /* ---- linked, a drum track: every lane ---- */
    hx_set_param(h, "song_link", "0 2 1 1");
    HX_ASSERT(s->job_err == SONG_JOB_OK, "setup: the drum track linked");
    HX_ASSERT(lanes_len(I, 2, 1) == 48, "a drum clip's lanes did not take the region's length");

    /* ---- a clip with content keeps its own length ---- */
    hx_set_param(h, "song_link", "0 1 0 1");
    HX_ASSERT(s->job_err == SONG_JOB_OK && I->tracks[1].clips[0].length == 16, "a clip with content was refit");

    /* ---- unique: the copy takes it; the Session clip stays as it was ---- */
    hx_set_param(h, "song_link", "64 3 0"); hx_set_param(h, "song_link_done", "");
    hx_set_param(h, "song_len", "64 48");
    hx_set_param(h, "song_unique", "64");
    wait_jobs(h);
    {
        int k = -1;
        for (int q = 0; q < s->sr_n; q++) if (s->sr[q].start == 64) k = q;
        HX_ASSERT(k >= 0 && (s->sr[k].flags & SONG_SR_UNIQUE) && s->sr[k].len == 48, "setup: a unique region");
    }
    hx_set_param(h, "song_link", "64 3 1 1");
    wait_jobs(h);
    {
        const int i = rg_at(I, 3, 64);
        HX_ASSERT(s->job_err == SONG_JOB_OK && i >= 0 && !SONG_RG_LINKED(&s->rg[3][i]), "setup: the copy in");
        const clip_t *cp = &I->tracks[3].clips[CLIP_HID0 + s->rg[3][i].row];
        char m[96];
        snprintf(m, sizeof m, "the copy's length %u (want 48)", cp->length);
        HX_ASSERT(cp->length == 48, m);
        HX_ASSERT(I->tracks[3].clips[1].length == 16, "the Session clip a copy was made from was refit");
    }
    /* ...and a clip that gains notes between the link and its copy (the copy
     * is a job, built later) keeps its own length: empty when asked, so the
     * plan copies it as it is; written into before the job runs */
    HX_ASSERT(!song_slot_has_content(I, 3, 2), "setup: track 3 clip 2 empty");
    hx_set_param(h, "song_link", "64 3 2 1");
    HX_ASSERT(s->job_head != s->job_tail, "setup: the copy is still to be built");
    song_note(h, 3, 2, 0, 65);
    HX_ASSERT(song_slot_has_content(I, 3, 2) && I->tracks[3].clips[2].length == 16, "setup: notes in, its own length");
    wait_jobs(h);
    {
        const int i = rg_at(I, 3, 64);
        HX_ASSERT(s->job_err == SONG_JOB_OK && i >= 0, "setup: the second copy in");
        const clip_t *cp = &I->tracks[3].clips[CLIP_HID0 + s->rg[3][i].row];
        char m[96];
        snprintf(m, sizeof m, "a copy with content was refit: length %u notes %u", cp->length, cp->note_count);
        HX_ASSERT(cp->note_count && cp->length == 16, m);
    }
    /* ...and a drum track's copy, every lane */
    hx_set_param(h, "song_link", "64 2 1 1");
    wait_jobs(h);
    {
        const int i = rg_at(I, 2, 64);
        HX_ASSERT(s->job_err == SONG_JOB_OK && i >= 0 && !SONG_RG_LINKED(&s->rg[2][i]), "setup: the drum copy in");
        HX_ASSERT(lanes_len(I, 2, CLIP_HID0 + s->rg[2][i].row) == 48, "a drum copy's lanes did not take the region's length");
    }

    /* ---- clamped to what a clip holds ---- */
    hx_set_param(h, "song_link", "200 1 0"); hx_set_param(h, "song_link_done", "");
    hx_set_param(h, "song_len", "200 400");
    {
        int k = -1;
        for (int q = 0; q < s->sr_n; q++) if (s->sr[q].start == 200) k = q;
        HX_ASSERT(k >= 0 && s->sr[k].len == 400, "setup: a 25-bar region");
    }
    hx_set_param(h, "song_link", "200 1 2 1");
    HX_ASSERT(s->job_err == SONG_JOB_OK, "setup: linked into the long region");
    {
        const clip_t *cl = &I->tracks[1].clips[2];
        char m[96];
        snprintf(m, sizeof m, "a long region's empty clip: length %u, cap %u", cl->length, cl->cap);
        HX_ASSERT(cl->length >= 1 && cl->length == cl->cap - cl->loop_start, m);
    }

    hx_destroy(h);
    printf("PASS: an empty clip the region editor switches to takes the region's length\n");
    return 0;
}
