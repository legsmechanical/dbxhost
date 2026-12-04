/* tests/test_song_empty_region.c — an EMPTY unique region (song_new "start
 * len", Josh 2026-12-02: "we probably need a way to create empty unique
 * regions"): made with no track, kept so through every other edit
 * (SONG_SR_KEEP) until deleted; clamped to the next region; refused on a
 * region (nothing changed) and when the song is full; a track takes a copy
 * into it as into any unique region; resized, split, inserted into, pasted,
 * combined, deleted (both ways) and saved/loaded as any region. */
#include "song_test_util.h"

static void wait_jobs(hx_t *h) {
    seq8_instance_t *inst = (seq8_instance_t *)h->inst;
    for (int k = 0; k < 8000 && (inst->song.ur.busy || inst->song.job_head != inst->song.job_tail); k++) hx_render(h, 1);
    HX_ASSERT(!inst->song.ur.busy && inst->song.job_head == inst->song.job_tail, "the jobs never finished");
}
static int sr_at(seq8_instance_t *I, uint32_t start) {
    for (int k = 0; k < I->song.sr_n; k++) if (I->song.sr[k].start == start) return k;
    return -1;
}
static void key(hx_t *h, const char *k, const char *fmt, int a, int b, int c, int d) {
    char v[64];
    snprintf(v, sizeof v, fmt, a, b, c, d);
    hx_set_param(h, k, v);
}
/* the region at `start`: `len` long, unique, kept, `tracks` */
static void expect_empty(seq8_instance_t *I, uint32_t start, uint32_t len, uint8_t tracks, const char *what) {
    char m[200];
    const int k = sr_at(I, start);
    const song_sr_t *w = k >= 0 ? &I->song.sr[k] : NULL;
    snprintf(m, sizeof m, "%s: region at %u %s len %u flags %u tracks %02x (want len %u tracks %02x)", what, start,
             w ? "found" : "MISSING", w ? w->len : 0, w ? w->flags : 0, w ? w->tracks : 0, len, tracks);
    HX_ASSERT(w && w->len == len && (w->flags & SONG_SR_UNIQUE) && (w->flags & SONG_SR_KEEP) && w->tracks == tracks, m);
}

int main(void) {
    hx_t *h = hx_create(NULL);
    seq8_instance_t *I = (seq8_instance_t *)h->inst;
    song_t *s = &I->song;
    HX_NO_LEAD(h);
    song_note(h, 1, 0, 0, 60);
    song_note(h, 2, 0, 0, 62);
    song_note(h, 4, 0, 0, 64);                             /* (a blank clip is never a copy of slot 0) */
    hx_set_param(h, "t6_convert_to_audio", "");            /* an Audio track */
    for (int k = 0; k < 50 && I->tracks[6].pad_mode != PAD_MODE_AUDIO; k++) hx_render(h, 1);

    /* ---- made: no track, kept through another edit ---- */
    {
        const uint32_t seq = s->job_seq;
        key(h, "song_new", "%d %d", 0, 32, 0, 0);
        HX_ASSERT(s->job_seq != seq && s->job_err == SONG_JOB_OK, "song_new was not answered OK");
    }
    expect_empty(I, 0, 32, 0, "made");
    key(h, "song_link", "%d %d %d", 64, 1, 0, 0); hx_set_param(h, "song_link_done", "");   /* another edit */
    expect_empty(I, 0, 32, 0, "after another edit");
    HX_ASSERT(s->sr_n == 2, "setup: two regions");

    /* ---- clamped to the next region; on a region, nothing ---- */
    key(h, "song_new", "%d %d", 48, 64, 0, 0);
    expect_empty(I, 48, 16, 0, "clamped to the next region");
    {
        const int n = s->sr_n;
        key(h, "song_new", "%d %d", 8, 16, 0, 0);
        HX_ASSERT(s->sr_n == n && s->job_err == SONG_JOB_OK, "song_new on a region changed something");
    }
    hx_set_param(h, "song_clr", "-1 48 64");                /* Delete, leave the gap */
    HX_ASSERT(sr_at(I, 48) < 0 && s->sr_n == 2, "a deleted empty region stayed");

    /* ---- resized ---- */
    hx_set_param(h, "song_len", "0 48");
    expect_empty(I, 0, 48, 0, "resized");

    /* ---- saved and loaded ---- */
    {   /* (one instance at a time: this one replaced by a fresh one loading the save) */
        song_save_blob(I, song_blob);
        hx_destroy(h);
        h = hx_create(NULL);
        I = (seq8_instance_t *)h->inst;
        s = &I->song;
        HX_NO_LEAD(h);
        song_load_blob(I, song_blob);
        expect_empty(I, 0, 48, 0, "saved and loaded");
        HX_ASSERT(sr_at(I, 64) >= 0 && s->sr_n == 2, "saved and loaded: the other region");
    }

    /* ---- inserted into: two empty regions ---- */
    hx_set_param(h, "song_ins", "-1 16 16");
    wait_jobs(h);
    expect_empty(I, 0, 16, 0, "insert: the first part");
    expect_empty(I, 32, 32, 0, "insert: the second part");
    HX_ASSERT(sr_at(I, 80) >= 0, "insert: the later region moved");
    hx_set_param(h, "song_rm", "-1 16 16");                 /* the gap closed again */
    wait_jobs(h);
    HX_ASSERT(sr_at(I, 16) >= 0 || sr_at(I, 0) >= 0, "setup: regions after the gap closed");

    /* ---- a track takes a copy into it ---- */
    {
        const int k0 = sr_at(I, 0);
        HX_ASSERT(k0 >= 0, "setup: the empty region at 0");
        key(h, "song_link", "%d %d %d", 0, 2, 0, 0);
        wait_jobs(h);
        const int k = sr_at(I, 0);
        char m[120];
        snprintf(m, sizeof m, "a copy into the empty region: err %d tracks %02x", s->job_err, k >= 0 ? s->sr[k].tracks : 0);
        HX_ASSERT(k >= 0 && s->job_err == SONG_JOB_OK && s->sr[k].tracks == (1u << 2), m);
        HX_ASSERT(s->sr[k].flags & SONG_SR_UNIQUE, "the region stopped being unique");
    }

    /* ---- a blank clip of its own (song_blank): as long as the region ---- */
    {
        hx_set_param(h, "t3_pad_mode", "1");               /* a drum track */
        key(h, "song_new", "%d %d", 200, 48, 0, 0);
        expect_empty(I, 200, 48, 0, "setup: an empty region at 200");
        key(h, "song_blank", "%d %d", 200, 4, 0, 0);
        wait_jobs(h);
        key(h, "song_blank", "%d %d", 210, 3, 0, 0);        /* any step inside it; the drum track */
        wait_jobs(h);
        const int k = sr_at(I, 200);
        char m[160];
        snprintf(m, sizeof m, "blank clips: err %d tracks %02x", s->job_err, k >= 0 ? s->sr[k].tracks : 0);
        HX_ASSERT(k >= 0 && s->job_err == SONG_JOB_OK && s->sr[k].tracks == ((1u << 4) | (1u << 3)), m);
        for (int t = 3; t <= 4; t++) {
            int i = -1;
            for (int q = 0; q < s->rg_n[t]; q++) if (s->rg[t][q].start == 200) i = q;
            HX_ASSERT(i >= 0 && !SONG_RG_LINKED(&s->rg[t][i]), "a blank clip's entry");
            const int c = CLIP_HID0 + s->rg[t][i].row;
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
            const uint32_t seq = s->job_seq;
            key(h, "song_blank", "%d %d", 200, 4, 0, 0);
            HX_ASSERT(s->job_seq != seq && s->job_err == SONG_JOB_OK && (uint8_t)(s->job_head - s->job_tail) == 0, "a blank for a track already in it did something");
            key(h, "song_blank", "%d %d", 80, 5, 0, 0);       /* (80: the linked region) */
            HX_ASSERT(s->job_err == SONG_JOB_OK && (uint8_t)(s->job_head - s->job_tail) == 0, "a blank into a linked region did something");
        }
        /* an Audio track: refused */
        {
            char m[96];
            snprintf(m, sizeof m, "setup: track 7 an Audio track (pad mode %d)", I->tracks[6].pad_mode);
            HX_ASSERT(I->tracks[6].pad_mode == PAD_MODE_AUDIO, m);
        }
        key(h, "song_blank", "%d %d", 200, 6, 0, 0);
        {
            char m[96];
            snprintf(m, sizeof m, "an Audio track took a blank clip: err %d", s->job_err);
            HX_ASSERT(s->job_err == SONG_JOB_EMPTY && !((s->sr[sr_at(I, 200)].tracks >> 6) & 1u), m);
        }
    }

    /* ---- split, paste and combine of an empty one ---- */
    hx_set_param(h, "song_clr", "-1 0 1024");               /* clear the song */
    {
        char m[160];
        snprintf(m, sizeof m, "setup: the song cleared: %d left, first at %u len %u flags %u tracks %02x, err %d", s->sr_n,
                 s->sr_n ? s->sr[0].start : 0, s->sr_n ? s->sr[0].len : 0, s->sr_n ? s->sr[0].flags : 0, s->sr_n ? s->sr[0].tracks : 0, s->job_err);
        HX_ASSERT(s->sr_n == 0, m);
    }
    key(h, "song_new", "%d %d", 0, 32, 0, 0);
    hx_set_param(h, "song_split", "16");
    wait_jobs(h);
    expect_empty(I, 0, 16, 0, "split: the first part");
    expect_empty(I, 16, 16, 0, "split: the second part");
    hx_set_param(h, "song_paste", "0 64 0 0");              /* copy the first part to 64 */
    wait_jobs(h);
    expect_empty(I, 64, 16, 0, "pasted");
    key(h, "song_link", "%d %d %d", 128, 1, 0, 0); hx_set_param(h, "song_link_done", "");
    {
        char v[32];
        snprintf(v, sizeof v, "%d %d", 64, 128);
        hx_set_param(h, "song_combine", v);
        wait_jobs(h);
        const int k = sr_at(I, 64);
        char m[120];
        snprintf(m, sizeof m, "combine with an empty region: err %d k %d len %u tracks %02x", s->job_err, k,
                 k >= 0 ? s->sr[k].len : 0, k >= 0 ? s->sr[k].tracks : 0);
        HX_ASSERT(k >= 0 && s->job_err == SONG_JOB_OK && s->sr[k].len == 80 && s->sr[k].tracks == (1u << 1), m);
    }

    /* ---- deleted, closing the gap ---- */
    {
        const int k = sr_at(I, 16);
        HX_ASSERT(k >= 0, "setup: the empty second part");
        hx_set_param(h, "song_rm", "-1 16 16");
        wait_jobs(h);
        HX_ASSERT(sr_at(I, 0) >= 0 && sr_at(I, 48) >= 0 && s->sr_n == 2, "close the gap: the empty region gone, the rest moved");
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
        const int k0 = sr_at(I, 0), k1 = sr_at(I, 32);
        char m[200];
        snprintf(m, sizeof m, "an overwrite across a kept region with a track: err %d, first %d (len %u tracks %02x), after %d (len %u tracks %02x)",
                 s->job_err, k0, k0 >= 0 ? s->sr[k0].len : 0, k0 >= 0 ? s->sr[k0].tracks : 0,
                 k1, k1 >= 0 ? s->sr[k1].len : 0, k1 >= 0 ? s->sr[k1].tracks : 0);
        HX_ASSERT(k0 >= 0 && s->sr[k0].len == 16 && s->sr[k0].tracks == (1u << 1)
                  && k1 >= 0 && s->sr[k1].len == 32 && s->sr[k1].tracks == (1u << 1), m);
    }

    /* ---- full: no unique region left ---- */
    hx_set_param(h, "song_clr", "-1 0 1024");
    for (int i = 0; i < 70; i++) key(h, "song_new", "%d %d", i * 8, 8, 0, 0);
    {
        char m[96];
        snprintf(m, sizeof m, "full: %d regions, last err %d", s->sr_n, s->job_err);
        HX_ASSERT(s->sr_n == SONG_UQ_MAX && s->job_err == SONG_JOB_UFULL, m);
    }

    hx_destroy(h);
    printf("PASS: an empty unique region: made, kept, clamped, refused, a copy into it, edited, saved, deleted\n");
    return 0;
}
