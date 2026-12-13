/* tests/test_song_empty_region.c — an EMPTY unique region (song_new "start
 * len", Josh 2026-12-02: "we probably need a way to create empty unique
 * regions"): made with no track, kept so through every other edit
 * (SONG_SR_KEEP) until deleted; clamped to the next region; refused on a
 * region (nothing changed) and when the song is full; a track takes a copy
 * into it as into any unique region; resized, split, inserted into, pasted,
 * combined, deleted (both ways) and saved/loaded as any region. */
#include "song_test_util.h"

static void wait_jobs(hx_t *h) {
    HX_ASSERT(song_jobs_wait_n(h, 8000, 0) >= 0, "the jobs never finished");
}
/* the region starting at step start (its index in song_sr, *w a copy), or -1 */
static int sr_at(hx_t *h, uint32_t start, song_rb_region_t *w) {
    static song_rb_region_t l[SONG_RB_MAX];
    const int n = song_regions(h, l);
    for (int k = 0; k < n && k < SONG_RB_MAX; k++) if (l[k].start == start) { if (w) *w = l[k]; return k; }
    return -1;
}
/* how many song-wide regions there are */
static int sr_n(hx_t *h) {
    static song_rb_region_t l[SONG_RB_MAX];
    return song_regions(h, l);
}
static void key(hx_t *h, const char *k, const char *fmt, int a, int b, int c, int d) {
    char v[64];
    snprintf(v, sizeof v, fmt, a, b, c, d);
    hx_set_param(h, k, v);
}
/* the region at `start`: `len` long, unique, kept, `tracks` */
static void expect_empty(hx_t *h, uint32_t start, uint32_t len, uint8_t tracks, const char *what) {
    char m[200];
    song_rb_region_t r;
    const int k = sr_at(h, start, &r);
    const song_rb_region_t *w = k >= 0 ? &r : NULL;
    snprintf(m, sizeof m, "%s: region at %u %s len %u flags %u tracks %02x (want len %u tracks %02x)", what, start,
             w ? "found" : "MISSING", w ? w->len : 0, w ? w->flags : 0, w ? w->tracks : 0, len, tracks);
    HX_ASSERT(w && w->len == len && (w->flags & SONG_SR_UNIQUE) && (w->flags & SONG_SR_KEEP) && w->tracks == tracks, m);
}

int main(void) {
    hx_t *h = hx_create(NULL);
    seq8_instance_t *I = (seq8_instance_t *)h->inst;
    HX_NO_LEAD(h);
    song_note(h, 1, 0, 0, 60);
    song_note(h, 2, 0, 0, 62);
    song_note(h, 4, 0, 0, 64);                             /* (a blank clip is never a copy of slot 0) */
    hx_set_param(h, "t6_convert_to_audio", "");            /* an Audio track */
    for (int k = 0; k < 50 && I->tracks[6].pad_mode != PAD_MODE_AUDIO; k++) hx_render(h, 1);

    /* ---- made: no track, kept through another edit ---- */
    {
        const uint32_t seq = song_dg(h).jseq;
        key(h, "song_new", "%d %d", 0, 32, 0, 0);
        const song_dg_t d = song_dg(h);
        HX_ASSERT(d.jseq != seq && d.err == SONG_JOB_OK, "song_new was not answered OK");
    }
    expect_empty(h, 0, 32, 0, "made");
    key(h, "song_link", "%d %d %d", 64, 1, 0, 0); hx_set_param(h, "song_link_done", "");   /* another edit */
    expect_empty(h, 0, 32, 0, "after another edit");
    HX_ASSERT(sr_n(h) == 2, "setup: two regions");

    /* ---- clamped to the next region; on a region, nothing ---- */
    key(h, "song_new", "%d %d", 48, 64, 0, 0);
    expect_empty(h, 48, 16, 0, "clamped to the next region");
    {
        const int n = sr_n(h);
        key(h, "song_new", "%d %d", 8, 16, 0, 0);
        HX_ASSERT(sr_n(h) == n && song_dg(h).err == SONG_JOB_OK, "song_new on a region changed something");
    }
    hx_set_param(h, "song_clr", "-1 48 64");                /* Delete, leave the gap */
    HX_ASSERT(sr_at(h, 48, NULL) < 0 && sr_n(h) == 2, "a deleted empty region stayed");

    /* ---- resized ---- */
    hx_set_param(h, "song_len", "0 48");
    expect_empty(h, 0, 48, 0, "resized");

    /* ---- saved and loaded ---- */
    {   /* (one instance at a time: this one replaced by a fresh one loading the save) */
        song_save_blob(I, song_blob);
        hx_destroy(h);
        h = hx_create(NULL);
        I = (seq8_instance_t *)h->inst;
        HX_NO_LEAD(h);
        song_load_blob(I, song_blob);
        expect_empty(h, 0, 48, 0, "saved and loaded");
        HX_ASSERT(sr_at(h, 64, NULL) >= 0 && sr_n(h) == 2, "saved and loaded: the other region");
    }

    /* ---- inserted into: two empty regions ---- */
    hx_set_param(h, "song_ins", "-1 16 16");
    wait_jobs(h);
    expect_empty(h, 0, 16, 0, "insert: the first part");
    expect_empty(h, 32, 32, 0, "insert: the second part");
    HX_ASSERT(sr_at(h, 80, NULL) >= 0, "insert: the later region moved");
    hx_set_param(h, "song_rm", "-1 16 16");                 /* the gap closed again */
    wait_jobs(h);
    HX_ASSERT(sr_at(h, 16, NULL) >= 0 || sr_at(h, 0, NULL) >= 0, "setup: regions after the gap closed");

    /* ---- a track takes a copy into it ---- */
    {
        const int k0 = sr_at(h, 0, NULL);
        HX_ASSERT(k0 >= 0, "setup: the empty region at 0");
        key(h, "song_link", "%d %d %d", 0, 2, 0, 0);
        wait_jobs(h);
        song_rb_region_t w;
        const int k = sr_at(h, 0, &w), err = song_dg(h).err;
        char m[120];
        snprintf(m, sizeof m, "a copy into the empty region: err %d tracks %02x", err, k >= 0 ? w.tracks : 0);
        HX_ASSERT(k >= 0 && err == SONG_JOB_OK && w.tracks == (1u << 2), m);
        HX_ASSERT(w.flags & SONG_SR_UNIQUE, "the region stopped being unique");
    }

    /* ---- a blank clip of its own (song_blank): as long as the region ---- */
    {
        hx_set_param(h, "t3_pad_mode", "1");               /* a drum track */
        key(h, "song_new", "%d %d", 200, 48, 0, 0);
        expect_empty(h, 200, 48, 0, "setup: an empty region at 200");
        key(h, "song_blank", "%d %d", 200, 4, 0, 0);
        wait_jobs(h);
        key(h, "song_blank", "%d %d", 210, 3, 0, 0);        /* any step inside it; the drum track */
        wait_jobs(h);
        song_rb_region_t w;
        const int k = sr_at(h, 200, &w), err = song_dg(h).err;
        char m[160];
        snprintf(m, sizeof m, "blank clips: err %d tracks %02x", err, k >= 0 ? w.tracks : 0);
        HX_ASSERT(k >= 0 && err == SONG_JOB_OK && w.tracks == ((1u << 4) | (1u << 3)), m);
        for (int t = 3; t <= 4; t++) {
            song_rb_entry_t e;
            const int i = song_entry_at(h, t, 200, &e);
            HX_ASSERT(i >= 0 && e.slot < 0, "a blank clip's entry");    /* (slot -1: a copy, not a link) */
            const int c = CLIP_HID0 + e.row;
            HX_ASSERT(!song_slot_has_content(I, t, c), "a blank clip has content");
            snprintf(m, sizeof m, "track %d's blank clip: length %u (want 48)", t, I->tracks[t].clips[c].length);
            HX_ASSERT(I->tracks[t].clips[c].length == 48, m);
            if (t == 3) {
                const drum_clip_t *dc = I->tracks[t].drum_clips[c];
                HX_ASSERT(dc && dl_r(dc, 0)->clip.length == 48 && dl_r(dc, DRUM_LANES - 1)->clip.length == 48, "a blank drum clip's lanes");
            }
        }
        /* a track already in it, or a linked region: nothing */
        {
            const uint32_t seq = song_dg(h).jseq;
            key(h, "song_blank", "%d %d", 200, 4, 0, 0);
            song_dg_t d = song_dg(h);
            HX_ASSERT(d.jseq != seq && d.err == SONG_JOB_OK && d.jobs == 0, "a blank for a track already in it did something");
            key(h, "song_blank", "%d %d", 80, 5, 0, 0);       /* (80: the linked region) */
            d = song_dg(h);
            HX_ASSERT(d.err == SONG_JOB_OK && d.jobs == 0, "a blank into a linked region did something");
        }
        /* an Audio track: an empty clip too, to record its input into */
        {
            char m[96];
            snprintf(m, sizeof m, "setup: track 7 an Audio track (pad mode %d)", I->tracks[6].pad_mode);
            HX_ASSERT(I->tracks[6].pad_mode == PAD_MODE_AUDIO, m);
        }
        key(h, "song_blank", "%d %d", 200, 6, 0, 0);
        wait_jobs(h);
        {
            char m[96];
            song_rb_region_t w;
            const int k = sr_at(h, 200, &w), err = song_dg(h).err;
            snprintf(m, sizeof m, "an Audio track's blank clip: err %d", err);
            HX_ASSERT(err == SONG_JOB_OK && k >= 0 && ((w.tracks >> 6) & 1u), m);
            song_rb_entry_t e;
            HX_ASSERT(song_entry_at(h, 6, 200, &e) >= 0 && e.slot < 0 && I->tracks[6].clips[CLIP_HID0 + e.row].length == 48
                      && !I->au_store[6][CLIP_HID0 + e.row].name[0], "an Audio track's blank clip: the region's length, no sample");
        }
    }

    /* ---- split, paste and combine of an empty one ---- */
    hx_set_param(h, "song_clr", "-1 0 1024");               /* clear the song */
    {
        char m[160];
        static song_rb_region_t l[SONG_RB_MAX];
        const int n = song_regions(h, l), err = song_dg(h).err;
        snprintf(m, sizeof m, "setup: the song cleared: %d left, first at %u len %u flags %u tracks %02x, err %d", n,
                 n ? l[0].start : 0, n ? l[0].len : 0, n ? l[0].flags : 0, n ? l[0].tracks : 0, err);
        HX_ASSERT(n == 0, m);
    }
    key(h, "song_new", "%d %d", 0, 32, 0, 0);
    hx_set_param(h, "song_split", "16");
    wait_jobs(h);
    expect_empty(h, 0, 16, 0, "split: the first part");
    expect_empty(h, 16, 16, 0, "split: the second part");
    hx_set_param(h, "song_paste", "0 64 0 0");              /* copy the first part to 64 */
    wait_jobs(h);
    expect_empty(h, 64, 16, 0, "pasted");
    key(h, "song_link", "%d %d %d", 128, 1, 0, 0); hx_set_param(h, "song_link_done", "");
    {
        char v[32];
        snprintf(v, sizeof v, "%d %d", 64, 128);
        hx_set_param(h, "song_combine", v);
        wait_jobs(h);
        song_rb_region_t w;
        const int k = sr_at(h, 64, &w), err = song_dg(h).err;
        char m[120];
        snprintf(m, sizeof m, "combine with an empty region: err %d k %d len %u tracks %02x", err, k,
                 k >= 0 ? w.len : 0, k >= 0 ? w.tracks : 0);
        HX_ASSERT(k >= 0 && err == SONG_JOB_OK && w.len == 80 && w.tracks == (1u << 1), m);
    }

    /* ---- deleted, closing the gap ---- */
    {
        const int k = sr_at(h, 16, NULL);
        HX_ASSERT(k >= 0, "setup: the empty second part");
        hx_set_param(h, "song_rm", "-1 16 16");
        wait_jobs(h);
        HX_ASSERT(sr_at(h, 0, NULL) >= 0 && sr_at(h, 48, NULL) >= 0 && sr_n(h) == 2, "close the gap: the empty region gone, the rest moved");
    }

    /* ---- an overwrite across a kept region WITH a track: cut as any
     * unique region is (its halves' copies), not as an empty shell ---- */
    {
        hx_set_param(h, "song_clr", "-1 0 1024");
        key(h, "song_new", "%d %d", 0, 64, 0, 0);
        key(h, "song_link", "%d %d %d", 0, 1, 0, 0);       /* track 2 takes a copy into it */
        wait_jobs(h);
        key(h, "song_link", "%d %d %d", 128, 2, 0, 0); hx_set_param(h, "song_link_done", "");
        hx_set_param(h, "song_paste", "128 16 0 0");        /* 16 steps over its middle */
        wait_jobs(h);
        song_rb_region_t w0, w1;
        const int k0 = sr_at(h, 0, &w0), k1 = sr_at(h, 32, &w1);
        char m[200];
        snprintf(m, sizeof m, "an overwrite across a kept region with a track: err %d, first %d (len %u tracks %02x), after %d (len %u tracks %02x)",
                 song_dg(h).err, k0, k0 >= 0 ? w0.len : 0, k0 >= 0 ? w0.tracks : 0,
                 k1, k1 >= 0 ? w1.len : 0, k1 >= 0 ? w1.tracks : 0);
        HX_ASSERT(k0 >= 0 && w0.len == 16 && w0.tracks == (1u << 1)
                  && k1 >= 0 && w1.len == 32 && w1.tracks == (1u << 1), m);
    }

    /* ---- full: no unique region left ---- */
    hx_set_param(h, "song_clr", "-1 0 1024");
    for (int i = 0; i < 70; i++) key(h, "song_new", "%d %d", i * 8, 8, 0, 0);
    {
        char m[96];
        const int n = sr_n(h), err = song_dg(h).err;
        snprintf(m, sizeof m, "full: %d regions, last err %d", n, err);
        HX_ASSERT(n == SONG_UQ_MAX && err == SONG_JOB_UFULL, m);
    }

    hx_destroy(h);
    printf("PASS: an empty unique region: made, kept, clamped, refused, a copy into it, edited, saved, deleted\n");
    return 0;
}
