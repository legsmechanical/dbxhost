/* tests/test_song_empty_only.c — empty unique regions (song_new) where
 * nothing else holds the song up: a song of only empty regions is saved and
 * loaded; a trailing empty region counts toward the song's length (playback,
 * the insert cap); and a song-wide clear cuts kept regions whichever path it
 * takes, and never when it is refused. */
#include "song_test_util.h"

static void wait_jobs(hx_t *h) {
    HX_ASSERT(song_jobs_wait_n(h, 8000, 0) >= 0, "the jobs never finished");
}
/* the song-wide regions, as song_sr reads them (sr_n: how many) */
static song_rb_region_t sr[SONG_RB_MAX];
static int sr_n;
static int sr_read(hx_t *h) { return sr_n = song_regions(h, sr); }
/* the region starting at step start (its index in sr), -1 none; reads sr afresh */
static int sr_at(hx_t *h, uint32_t start) {
    sr_read(h);
    for (int k = 0; k < sr_n; k++) if (sr[k].start == start) return k;
    return -1;
}

int main(void) {
    hx_t *h = hx_create(NULL);
    seq8_instance_t *I = (seq8_instance_t *)h->inst;
    HX_NO_LEAD(h);
    song_note(h, 1, 0, 0, 60);

    /* ---- a refused song-wide clear cuts nothing (both regions inside it: the plain path) ---- */
    song_put(h, 1, 0, 0, 64, 1); wait_jobs(h);       /* a free copy entry [0,64) on track 1 */
    hx_set_param(h, "song_new", "16 16");
    hx_set_param(h, "song_new", "32 16");
    {
        const uint64_t lk = I->hid_locked;
        I->hid_locked &= 1ull;                       /* no spare row: the split is refused */
        hx_set_param(h, "song_clr", "-1 16 48");
        I->hid_locked = lk;
        wait_jobs(h);
        char m[200];
        const int err = song_dg(h).err;
        sr_read(h);
        snprintf(m, sizeof m, "a refused clear left the empty regions alone (err %d, sr_n %d)", err, sr_n);
        HX_ASSERT(err != 0 && sr_n == 2 && sr_at(h, 16) >= 0 && sr_at(h, 32) >= 0, m);
    }
    /* across both regions' edges (the unique-edit path): each keeps its outside part */
    hx_set_param(h, "song_clr", "-1 20 44");
    wait_jobs(h);
    {
        const int k0 = sr_at(h, 16), k1 = sr_at(h, 44);
        char m[200];
        snprintf(m, sizeof m, "a clear across two empty regions' edges: err %d sr_n %d, at 16 %d (len %u), at 44 %d (len %u)",
                 song_dg(h).err, sr_n, k0, k0 >= 0 ? sr[k0].len : 0, k1, k1 >= 0 ? sr[k1].len : 0);
        HX_ASSERT(sr_n == 2 && k0 >= 0 && sr[k0].len == 4 && k1 >= 0 && sr[k1].len == 4
                  && (sr[k0].flags & SONG_SR_KEEP) && (sr[k1].flags & SONG_SR_KEEP), m);
    }
    hx_set_param(h, "song_clr", "-1 0 16384");
    wait_jobs(h);
    HX_ASSERT(sr_read(h) == 0, "cleared");

    /* ---- a song of nothing but an empty region: saved and loaded ---- */
    hx_set_param(h, "song_new", "0 32");
    HX_ASSERT(sr_read(h) == 1 && sr[0].tracks == 0, "made: one empty region");
    HX_ASSERT(song_dg(h).len == 32, "an empty-only song is as long as its region");
    {
        song_save_blob(I, song_blob);
        HX_ASSERT(strstr(song_blob, "sgw") != NULL, "an empty-only song writes its regions");
        hx_destroy(h);
        h = hx_create(NULL);
        I = (seq8_instance_t *)h->inst;
        HX_NO_LEAD(h);
        song_load_blob(I, song_blob);
        HX_ASSERT(sr_read(h) == 1 && sr[0].start == 0 && sr[0].len == 32 && (sr[0].flags & SONG_SR_KEEP),
                  "an empty-only song comes back");
        HX_ASSERT(song_slot_has_content(I, 1, 0), "the clips came back with it");
    }

    /* ---- a trailing empty region: part of the song's length ---- */
    hx_set_param(h, "song_clr", "-1 0 1024");
    hx_set_param(h, "song_link", "1 0 0");
    hx_set_param(h, "song_new", "64 32");
    {
        char m[96];
        const unsigned len = song_dg(h).len;
        snprintf(m, sizeof m, "length with a trailing empty region: %u", len);
        HX_ASSERT(len == 96, m);
    }
    /* the insert cap counts it: an empty region near the end cannot be pushed past it */
    hx_set_param(h, "song_clr", "-1 0 16384");
    hx_set_param(h, "song_new", "15900 64");
    HX_ASSERT(sr_at(h, 15900) >= 0, "made near the end");
    hx_set_param(h, "song_ins", "-1 0 256");
    wait_jobs(h);
    sr_read(h);
    for (int k = 0; k < sr_n; k++) {
        char m[96];
        snprintf(m, sizeof m, "a region pushed past the end: %u+%u", (unsigned)sr[k].start, (unsigned)sr[k].len);
        HX_ASSERT(sr[k].start + sr[k].len <= SONG_MAX_STEPS, m);
    }
    HX_ASSERT(sr_at(h, 15900) >= 0, "a refused insert moved nothing");

    /* ---- a song-wide clear through a unique region's edit: kept regions cut too ---- */
    hx_set_param(h, "song_clr", "-1 0 16384");
    hx_set_param(h, "song_new", "0 16");
    hx_set_param(h, "song_new", "16 32");
    hx_set_param(h, "song_link", "16 1 0 0");        /* (track 1's clip copied into the region at 16) */
    wait_jobs(h);
    {
        const int k = sr_at(h, 16);
        char m[160];
        snprintf(m, sizeof m, "set up: track 1 in the region at 16 (k %d sr_n %d tracks %02x err %d)", k, sr_n, k >= 0 ? sr[k].tracks : 0, song_dg(h).err);
        HX_ASSERT(k >= 0 && sr[k].tracks == (1 << 1), m);
    }
    hx_set_param(h, "song_clr", "-1 0 32");          /* (head-cuts the region at 16: the unique-edit path) */
    wait_jobs(h);
    HX_ASSERT(sr_at(h, 0) < 0, "a song-wide clear through the unique edit: the empty region inside is gone");

    hx_destroy(h);
    printf("PASS: empty-only songs saved, counted in the length, cut by every song-wide clear\n");
    return 0;
}
