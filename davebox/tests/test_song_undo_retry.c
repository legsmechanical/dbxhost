/* tests/test_song_undo_retry.c — an edit refused for room while the undo step
 * keeps rows the song no longer uses: the step goes and the edit is tried once
 * more (song_set_param's retry).
 *   The song filled to SONG_UQ_MAX row indices: 62 unique regions and a 63rd,
 *   linked, after them. Make unique on the linked one is refused
 *   (SONG_JOB_UFULL) while the undo step keeps no row. A unique region
 *   cleared: its step keeps the region's row (so its Undo can bring the notes
 *   back), and the song is still at SONG_UQ_MAX indices. Make unique again:
 *   refused for room, the clear's step dropped (its row freed), and tried once
 *   more — it goes through.
 *   What the UI reads meanwhile (song_digest): the refusal is taken back, so
 *   job_seq does not move while the copies are built, and job_err reads OK —
 *   not the refusal, not the answer before it — until the copies' job answers
 *   (OK, job_seq one on). The clear can no longer be undone: Undo takes back
 *   the Make unique, and the Undo after it has nothing left. */
#include "song_test_util.h"

#define NREG (SONG_UQ_MAX + 1)      /* regions: SONG_UQ_MAX unique, one linked */
#define LAST (SONG_UQ_MAX * 16)     /* the linked region's start */

static hx_t *H;

static int is_unique(uint32_t pos) {
    song_rb_region_t w;
    HX_ASSERT(song_region_at(H, pos, &w) >= 0, "no region there");
    return (w.flags & SONG_SR_UNIQUE) != 0;
}

int main(void) {
    char m[160];
    H = hx_create(NULL);
    HX_ASSERT(H, "create failed");
    HX_NO_LEAD(H);
    for (int st = 0; st < 16; st += 4) song_note(H, 1, 0, st, 60 + st);

    /* ---- the song full: SONG_UQ_MAX unique regions, one linked after ---- */
    for (int i = 0; i < NREG; i++) {
        HX_ASSERT(sv_link(H, i * 16, 1, 0) == SONG_JOB_OK, "setup: a link");
        if (i < SONG_UQ_MAX) {
            snprintf(m, sizeof m, "setup: Make unique of region %d", i);
            HX_ASSERT(sv_unique(H, i * 16) == SONG_JOB_OK, m);
        }
    }
    {
        static song_rb_region_t l[SONG_RB_MAX];
        HX_ASSERT(song_regions(H, l) == NREG, "setup: the regions");
        for (int k = 0; k < NREG; k++)
            HX_ASSERT(((l[k].flags & SONG_SR_UNIQUE) != 0) == (k < SONG_UQ_MAX), "setup: which regions are unique");
    }
    /* the last step (a Make unique) keeps no row: refused, no retry, nothing changed */
    HX_ASSERT(sv_unique(H, LAST) == SONG_JOB_UFULL, "Make unique past SONG_UQ_MAX was not refused");
    HX_ASSERT(!is_unique(LAST), "a refused Make unique changed the region");

    /* ---- a unique region cleared: its step keeps the row ---- */
    HX_ASSERT(sv_clr(H, 0, 16) == SONG_JOB_OK, "the clear");
    HX_ASSERT(song_region_at(H, 0, NULL) < 0, "the cleared region is still there");
    /* a refusal answered just before (Redo with nothing kept): it leaves the
     * clear's step, and job_err showing something other than OK */
    HX_ASSERT(sv_redo(H) == SONG_JOB_NOUNDO, "Redo with nothing to redo");
    const song_dg_t d0 = song_dg(H);
    HX_ASSERT(d0.err == SONG_JOB_NOUNDO && d0.jobs == 0, "setup: the digest before Make unique");

    /* ---- Make unique: refused for room, the step dropped, tried again ---- */
    {
        char v[16];
        snprintf(v, sizeof v, "%d", LAST);
        hx_set_param(H, "song_unique", v);
    }
    const song_dg_t d1 = song_dg(H);           /* at once: the copies are queued */
    snprintf(m, sizeof m, "while the copies are built: jobs %d err %d jseq %u (before %u)", d1.jobs, d1.err, d1.jseq, d0.jseq);
    HX_ASSERT(d1.jobs > 0, m);                  /* no retry: refused, nothing queued */
    HX_ASSERT(d1.err == SONG_JOB_OK, m);        /* the refusal taken back: job_err cleared, not left UFULL */
    HX_ASSERT(d1.jseq == d0.jseq, m);           /* ...and job_seq as it was: no answer yet */
    HX_ASSERT(d1.udseq == d0.udseq, "the Undo cue moved before the edit answered");
    song_jobs_wait(H);
    const song_dg_t d2 = song_dg(H);
    snprintf(m, sizeof m, "the answer: err %d jseq %u (before %u)", d2.err, d2.jseq, d0.jseq);
    HX_ASSERT(d2.err == SONG_JOB_OK && d2.jseq == d0.jseq + 1, m);
    HX_ASSERT(d2.udseq == d0.udseq + 1, "Make unique did not become the undo step");
    HX_ASSERT(is_unique(LAST), "the retried Make unique did not make the region unique");
    {
        song_rb_entry_t e;
        HX_ASSERT(song_entry_at(H, 1, LAST, &e) >= 0 && e.slot < 0, "track 1 has no copy in the region");
    }
    HX_ASSERT(song_region_at(H, 0, NULL) < 0, "the cleared region came back");

    /* ---- the clear's step is gone: Undo takes back Make unique, then nothing ---- */
    HX_ASSERT(sv_undo(H) == SONG_JOB_OK, "Undo of the Make unique");
    HX_ASSERT(!is_unique(LAST), "Undo: the region is linked again");
    HX_ASSERT(song_region_at(H, 0, NULL) < 0, "Undo brought the cleared region back");
    HX_ASSERT(sv_undo(H) == SONG_JOB_NOUNDO, "a second Undo found a step: the clear's was kept");
    HX_ASSERT(song_region_at(H, 0, NULL) < 0, "the cleared region came back");
    HX_ASSERT(sv_redo(H) == SONG_JOB_OK && is_unique(LAST), "Redo: the Make unique back");

    hx_destroy(H);
    printf("PASS: an edit refused for room is retried once the undo step's rows go\n");
    return 0;
}
