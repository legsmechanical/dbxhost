/* tests/test_song_color.c — a song-wide region's step color (song_color):
 *   - a new region has color 0 (the default for its kind); song_color sets
 *     the region over a step, answers once, moves the revision; a gap or an
 *     index past the palette changes nothing (still answered).
 *   - song_sr reads it back as its last field.
 *   - carried by every edit that makes a region from another: Split (both
 *     halves, a linked region's unique half too), Insert across a region
 *     (both halves), a paste (Overwrite and Extend), a cut; Make unique keeps
 *     a chosen color, and a default one stays 0 (the screen draws a unique
 *     region's default as white).
 *   - saved and loaded with the song (sgw's fifth field); a song written
 *     without it loads with the default. */
#include "song_test_util.h"

static void wait_jobs(hx_t *h) {
    seq8_instance_t *inst = (seq8_instance_t *)h->inst;
    for (int k = 0; k < 8000 && (inst->song.ur.busy || inst->song.job_head != inst->song.job_tail || inst->song.uq.op); k++) {
        hx_render(h, 1);
        if (k > 200) usleep(200);
    }
    HX_ASSERT(!inst->song.ur.busy && inst->song.job_head == inst->song.job_tail, "the jobs never finished");
}
static void setk(hx_t *h, const char *k, const char *fmt, int a, int b, int c, int d) {
    char v[64];
    snprintf(v, sizeof v, fmt, a, b, c, d);
    hx_set_param(h, k, v);
}
static int sr_at(seq8_instance_t *I, uint32_t start) {
    for (int k = 0; k < I->song.sr_n; k++) if (I->song.sr[k].start == start) return k;
    return -1;
}
static int color_at(seq8_instance_t *I, uint32_t start) {
    const int k = sr_at(I, start);
    return k < 0 ? -1 : I->song.sr[k].color;
}
static void expect_color(seq8_instance_t *I, uint32_t start, int want, const char *what) {
    char m[160];
    snprintf(m, sizeof m, "%s: region at %u color %d (want %d)", what, start, color_at(I, start), want);
    HX_ASSERT(color_at(I, start) == want, m);
}
static int is_unique(seq8_instance_t *I, uint32_t start) {
    const int k = sr_at(I, start);
    return k >= 0 && (I->song.sr[k].flags & SONG_SR_UNIQUE);
}

int main(void) {
    hx_t *h = hx_create(NULL);
    seq8_instance_t *I = (seq8_instance_t *)h->inst;
    song_t *s = &I->song;
    HX_NO_LEAD(h);
    song_note(h, 1, 0, 0, 60);
    song_note(h, 1, 0, 4, 62);
    song_note(h, 2, 1, 2, 64);

    /* ---- a new region: the default; song_color sets it ---- */
    setk(h, "song_link", "%d %d %d", 0, 1, 0, 0); hx_set_param(h, "song_link_done", "");
    hx_set_param(h, "song_len", "0 64");
    setk(h, "song_link", "%d %d %d", 64, 2, 1, 0); hx_set_param(h, "song_link_done", "");
    hx_set_param(h, "song_len", "64 32");
    expect_color(I, 0, 0, "a new region");
    expect_color(I, 64, 0, "a second new region");
    {
        const uint32_t seq = s->job_seq, rev = s->rev;
        hx_set_param(h, "song_color", "20 17");          /* any step inside it */
        HX_ASSERT(s->job_seq == seq + 1 && s->job_err == SONG_JOB_OK, "song_color did not answer once");
        HX_ASSERT(s->rev != rev, "song_color did not move the revision");
        expect_color(I, 0, 17, "set");
        expect_color(I, 64, 0, "the other region");
    }
    {
        const uint32_t seq = s->job_seq, rev = s->rev;
        hx_set_param(h, "song_color", "500 9");          /* a gap */
        hx_set_param(h, "song_color", "0 128");          /* past the palette */
        hx_set_param(h, "song_color", "0 -1");
        HX_ASSERT(s->job_seq == seq + 3 && s->rev == rev, "a refused color moved the song or went unanswered");
        expect_color(I, 0, 17, "after refused colors");
    }
    hx_set_param(h, "song_color", "64 1");

    /* ---- the readback ---- */
    {
        char out[4096], want[96];
        HX_ASSERT(song_get_param(I, "song_sr", out, sizeof out) > 0, "song_sr");
        snprintf(want, sizeof want, "%d:0:64:0:2:-1.0.-1.-1.-1.-1.-1.-1:17;", s->sr[sr_at(I, 0)].id);
        HX_ASSERT(strstr(out, want), "song_sr's first region with its color");
        snprintf(want, sizeof want, "%d:64:32:0:4:-1.-1.1.-1.-1.-1.-1.-1:1;", s->sr[sr_at(I, 64)].id);
        HX_ASSERT(strstr(out, want), "song_sr's second region with its color");
    }

    /* ---- Split: both halves keep it (a linked region's halves both linked) ---- */
    hx_set_param(h, "song_split", "32");
    wait_jobs(h);
    expect_color(I, 0, 17, "split: first half");
    expect_color(I, 32, 17, "split: second half");
    HX_ASSERT(!is_unique(I, 0) && !is_unique(I, 32), "split: the halves' kinds");
    hx_set_param(h, "song_unique", "32");             /* (the second half unique, for what follows) */
    wait_jobs(h);
    expect_color(I, 32, 17, "made unique: the second half keeps its chosen color");

    /* ---- Insert across a region: both halves ---- */
    hx_set_param(h, "song_ins", "-1 16 16");
    wait_jobs(h);
    expect_color(I, 0, 17, "insert: first half");
    expect_color(I, 32, 17, "insert: second half");
    HX_ASSERT(sr_at(I, 0) >= 0 && s->sr[sr_at(I, 0)].len == 16, "insert: the first half's length");
    expect_color(I, 48, 17, "insert: the split's unique half, moved");
    expect_color(I, 80, 1, "insert: the region after, moved");

    /* ---- paste: Overwrite into a gap, Extend, and a cut ---- */
    hx_set_param(h, "song_paste", "80 200 0 0");
    wait_jobs(h);
    expect_color(I, 200, 1, "paste (overwrite)");
    expect_color(I, 80, 1, "paste: the source");
    hx_set_param(h, "song_paste", "0 0 1 0");           /* Extend at the source's own start */
    wait_jobs(h);
    expect_color(I, 0, 17, "paste (extend): the paste");
    expect_color(I, 16, 17, "paste (extend): the source, moved right");
    expect_color(I, 216, 1, "paste (extend): a region after, moved right");
    hx_set_param(h, "song_paste", "216 400 0 1");       /* a cut */
    wait_jobs(h);
    HX_ASSERT(sr_at(I, 216) < 0, "cut: the source stayed");
    expect_color(I, 400, 1, "cut: the moved region");
    /* a unique region pasted: its copies built, the color carried */
    {
        HX_ASSERT(is_unique(I, 64), "setup: a unique region at 64 (the split's half, moved twice)");
        hx_set_param(h, "song_paste", "64 600 0 0");
        wait_jobs(h);
        expect_color(I, 600, 17, "a unique paste");
        HX_ASSERT(is_unique(I, 600), "a unique paste is unique");
    }

    /* ---- Make unique: a chosen color kept, a default one stays default ---- */
    hx_set_param(h, "song_unique", "400");
    wait_jobs(h);
    HX_ASSERT(is_unique(I, 400), "made unique");
    expect_color(I, 400, 1, "make unique keeps a chosen color");
    setk(h, "song_link", "%d %d %d", 800, 1, 0, 0); hx_set_param(h, "song_link_done", "");
    expect_color(I, 800, 0, "setup: a default linked region");
    hx_set_param(h, "song_unique", "800");
    wait_jobs(h);
    HX_ASSERT(is_unique(I, 800), "made unique (default)");
    expect_color(I, 800, 0, "make unique of a default region");

    /* ---- save / load ---- */
    {
        static char blob[SONG_BLOB_MAX];
        int col[SONG_SR_MAX];
        uint32_t st[SONG_SR_MAX];
        const int n = s->sr_n;
        for (int k = 0; k < n; k++) { col[k] = s->sr[k].color; st[k] = s->sr[k].start; }
        song_save_blob(I, blob);
        HX_ASSERT(strstr(blob, ":17;") || strstr(blob, ":17\""), "the color was not written");
        hx_destroy(h);
        h = hx_create(NULL);
        I = (seq8_instance_t *)h->inst;
        s = &I->song;
        HX_NO_LEAD(h);
        song_load_blob(I, blob);
        HX_ASSERT(s->sr_n == n, "regions lost");
        for (int k = 0; k < n; k++) expect_color(I, st[k], col[k], "loaded");
        /* a song written without colors: the default */
        song_load_blob(I, "{\"v\":38,\"sgv\":3,\"sgr\":\"1:0:16:0:1:255:1:7\",\"sgw\":\"7:0:16:0\"}");
        HX_ASSERT(s->sr_n == 1, "a four-field region did not load");
        expect_color(I, 0, 0, "a four-field region");
        song_load_blob(I, "{\"v\":38,\"sgv\":3,\"sgr\":\"1:0:16:0:1:255:1:7\",\"sgw\":\"7:0:16:0:26\"}");
        expect_color(I, 0, 26, "a five-field region");
    }

    /* ---- the edits that cut a region in two: Remove across a linked one
     * (song_rm), Clear or Remove across a unique one (its parts written
     * first), an Overwrite paste into one: both parts keep the color.
     * (A song_clr across a LINKED region is a per-track clear: its entries
     * leave the region, so there is no song-wide region left to color.) ---- */
    hx_destroy(h);                                     /* a fresh instance: nothing loaded into it */
    h = hx_create(NULL);
    I = (seq8_instance_t *)h->inst;
    s = &I->song;
    HX_NO_LEAD(h);
    song_note(h, 1, 0, 0, 60);
    song_note(h, 1, 0, 4, 62);
    {
        const char *what[3] = { "remove across a linked region", "clear across a unique region", "remove across a unique region" };
        for (int c = 0; c < 3; c++) {
            hx_set_param(h, "song_clear", "");
            setk(h, "song_link", "%d %d %d", 0, 1, 0, 0); hx_set_param(h, "song_link_done", "");
            hx_set_param(h, "song_len", "0 64");
            if (c >= 1) { hx_set_param(h, "song_unique", "0"); wait_jobs(h); HX_ASSERT(is_unique(I, 0), "setup: unique"); }
            hx_set_param(h, "song_color", "0 21");
            expect_color(I, 0, 21, "setup: colored");
            if (c == 1) hx_set_param(h, "song_clr", "-1 16 32");
            else hx_set_param(h, "song_rm", "-1 16 16");
            wait_jobs(h);
            char m[96];
            snprintf(m, sizeof m, "%s: two parts", what[c]);
            HX_ASSERT(s->sr_n == 2 && s->sr[0].start == 0 && s->sr[0].len == 16, m);
            snprintf(m, sizeof m, "%s: the first part", what[c]);
            expect_color(I, 0, 21, m);
            snprintf(m, sizeof m, "%s: the second part", what[c]);
            expect_color(I, c == 1 ? 32 : 16, 21, m);
        }
        /* an Overwrite paste into the middle of a region: the part after it keeps its color */
        hx_set_param(h, "song_clear", "");
        setk(h, "song_link", "%d %d %d", 0, 1, 0, 0); hx_set_param(h, "song_link_done", "");
        hx_set_param(h, "song_len", "0 64");
        hx_set_param(h, "song_color", "0 21");
        setk(h, "song_link", "%d %d %d", 128, 1, 0, 0); hx_set_param(h, "song_link_done", "");
        hx_set_param(h, "song_len", "128 16");
        hx_set_param(h, "song_paste", "128 16 0 0");
        wait_jobs(h);
        expect_color(I, 0, 21, "overwrite into a region: the part before");
        expect_color(I, 16, 0, "overwrite into a region: the paste is its source's");
        expect_color(I, 32, 21, "overwrite into a region: the part after");
    }
    /* ---- Clear Song: the answer counter runs on (the UI tells an edit's
     * answer by it rising; one sent before the clear answers after it) ---- */
    {
        const uint32_t seq = s->job_seq;
        HX_ASSERT(seq > 0, "setup: answers counted");
        hx_set_param(h, "song_clear", "");
        HX_ASSERT(s->sr_n == 0 && s->job_seq == seq, "Clear Song reset the answer counter");
        hx_set_param(h, "song_color", "0 3");          /* (a gap now: still answered) */
        HX_ASSERT(s->job_seq == seq + 1, "an edit after the clear did not answer past it");
    }
    hx_destroy(h);
    printf("PASS test_song_color\n");
    return 0;
}
