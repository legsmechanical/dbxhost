/* tests/test_song_edit.c — editing song-wide regions as the song screen does:
 * song_len resizes the region covering a step (every entry takes the new
 * length, a link loops to fill it; lengthening stops at the next region and
 * the song's end; shortening under the playhead lets the track go); a region
 * deleted with the gap left (song_clr over its span) or closed (song_rm: everything after moves left,
 * the loop with it); and an insert inside a region (song_ins) splitting it
 * into two linked halves with the gap between. */
#include "song_test_util.h"

static void link1(hx_t *h, int start, int t, int c) {
    char v[48];
    snprintf(v, sizeof v, "%d %d %d", start, t, c);
    hx_set_param(h, "song_link", v);
    hx_set_param(h, "song_link_done", "");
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
/* how many entries track t has */
static int rg_n(hx_t *h, int t) {
    static song_rb_entry_t l[SONG_RB_MAX];
    return song_entries(h, t, l);
}
static void expect_sr(hx_t *h, uint32_t start, uint32_t len, uint8_t tracks, const char *what) {
    char m[200];
    song_rb_region_t w;
    const int k = sr_at(h, start, &w);
    snprintf(m, sizeof m, "%s: region at %u: %s len %u tracks %02x (want len %u tracks %02x)", what, start,
             k >= 0 ? "found" : "MISSING", k >= 0 ? w.len : 0, k >= 0 ? w.tracks : 0, len, tracks);
    HX_ASSERT(k >= 0 && w.len == len && w.tracks == tracks, m);
}
/* track t's entry at start: a looping link to slot c, len long */
static void expect_link(hx_t *h, int t, uint32_t start, uint32_t len, int c, uint32_t off, const char *what) {
    char m[200];
    song_rb_entry_t e;
    song_rb_region_t w;
    const int i = song_entry_at(h, t, start, &e), k = sr_at(h, start, &w);
    const song_rb_entry_t *r = i >= 0 ? &e : NULL;
    snprintf(m, sizeof m, "%s: track %d at %u: %s len %u slot %d off %u loop %d id %d", what, t, start,
             r ? "found" : "MISSING", r ? r->len : 0, r ? r->slot : -2, r ? r->off : 0, r ? r->loop : -1, r ? r->id : -1);
    HX_ASSERT(r && r->len == len && r->slot >= 0 && r->slot == c && r->loop == 1 && r->off == off
              && k >= 0 && r->id == w.id, m);
}
static void len_key(hx_t *h, int start, int len) {
    char v[48];
    snprintf(v, sizeof v, "%d %d", start, len);
    hx_set_param(h, "song_len", v);
}

int main(void) {
    hx_t *h = hx_create(NULL);
    seq8_instance_t *I = (seq8_instance_t *)h->inst;
    HX_NO_LEAD(h);
    song_t *s = &I->song;                                   /* internal: only for the reads labeled below */

    song_note(h, 1, 0, 0, 60);
    song_note(h, 2, 0, 0, 62);
    song_note(h, 1, 1, 0, 64);

    /* A [0,16) tracks 1, 2 · B [32,48) track 1 */
    hx_set_param(h, "song_link_row", "0 0"); hx_set_param(h, "song_link_done", "");
    link1(h, 32, 1, 1);
    expect_sr(h, 0, 16, 0x06, "setup A");
    expect_sr(h, 32, 16, 0x02, "setup B");

    /* ---- lengthen: every entry takes it, still a looping link ---- */
    {
        const uint32_t rev = song_dg(h).rev;
        I->state_dirty = 0;
        len_key(h, 4, 24);                                  /* any step inside A names it */
        expect_sr(h, 0, 24, 0x06, "lengthened");
        expect_link(h, 1, 0, 24, 0, 0, "track 1 loops to fill");
        expect_link(h, 2, 0, 24, 0, 0, "track 2 loops to fill");
        HX_ASSERT(song_dg(h).rev != rev && I->state_dirty, "a resize is not an edit the UI or the save sees");
    }
    /* ---- lengthening stops at the next region ---- */
    len_key(h, 0, 64);
    expect_sr(h, 0, 32, 0x06, "clamped to the next region's start");
    expect_link(h, 1, 0, 32, 0, 0, "track 1 clamped");
    expect_sr(h, 32, 16, 0x02, "the next region untouched");
    /* ---- shorten, down to one step ---- */
    len_key(h, 0, 4);
    expect_sr(h, 0, 4, 0x06, "shortened to a beat");
    expect_link(h, 2, 0, 4, 0, 0, "track 2 shortened");
    len_key(h, 32, 1);
    expect_sr(h, 32, 1, 0x02, "one step");
    len_key(h, 32, 0);
    expect_sr(h, 32, 1, 0x02, "a zero length was taken");
    /* ---- a gap, or nothing changing, is a no-op ---- */
    {
        const uint32_t rev = song_dg(h).rev;
        len_key(h, 20, 8);
        len_key(h, 0, 4);
        HX_ASSERT(song_dg(h).rev == rev && sr_n(h) == 2, "a resize at a gap or to the same length changed the song");
    }
    /* ---- the last region stops at the song's end ---- */
    len_key(h, 32, (int)SONG_MAX_STEPS);
    expect_sr(h, 32, SONG_MAX_STEPS - 32, 0x02, "clamped to the song's end");
    len_key(h, 32, 16);
    /* back to a bar: lengthening runs only into empty steps (regions never
     * overlap), so nothing is in the new part to make way */
    len_key(h, 0, 16);
    expect_sr(h, 0, 16, 0x06, "lengthened back");
    expect_link(h, 2, 0, 16, 0, 0, "track 2 lengthened back");

    /* ---- shortening under the playhead lets the track go ---- */
    {
        song_play_from(h, 0);
        song_run_to(h, song_now(h) + 10 * TICKS_PER_STEP);
        HX_ASSERT(song_cur(s, 1) != SONG_RG_NONE, "control: track 1 plays A");   /* internal: which entry a track plays now, no read-back carries it */
        len_key(h, 0, 8);
        HX_ASSERT(song_cur(s, 1) == SONG_RG_NONE && song_cur(s, 2) == SONG_RG_NONE, "a region cut before the playhead kept playing");   /* internal: which entry a track plays now, no read-back carries it */
        hx_set_param(h, "song_play", "0");
        hx_set_param(h, "transport", "stop");
        song_flush(h);
        len_key(h, 0, 16);
    }

    /* ---- delete, leaving the gap: song_clr over its span ---- */
    hx_set_param(h, "song_loop", "32 48");
    hx_set_param(h, "song_clr", "-1 0 16");
    HX_ASSERT(sr_n(h) == 1 && sr_at(h, 0, NULL) < 0 && rg_n(h, 2) == 0, "the region did not go");
    expect_sr(h, 32, 16, 0x02, "the later region stayed where it was");
    { const song_dg_t d = song_dg(h); HX_ASSERT(d.loop_a == 32 && d.loop_b == 48, "the loop moved with no ripple"); }
    /* ---- delete, closing the gap: song_rm pulls the rest left, the loop too ---- */
    hx_set_param(h, "song_link_row", "0 0"); hx_set_param(h, "song_link_done", "");
    link1(h, 64, 1, 0);
    hx_set_param(h, "song_rm", "-1 0 16");
    HX_ASSERT(sr_n(h) == 2 && sr_at(h, 0, NULL) < 0, "the region did not go");
    expect_sr(h, 16, 16, 0x02, "pulled left by its length");
    expect_sr(h, 48, 16, 0x02, "the one after pulled left too");
    { const song_dg_t d = song_dg(h); HX_ASSERT(d.loop_a == 16 && d.loop_b == 32, "the loop did not move with the ripple"); }
    expect_link(h, 1, 16, 16, 1, 0, "its entry moved with it");

    /* ---- insert inside a region: split, both halves linked, the gap between ---- */
    hx_set_param(h, "song_ins", "-1 20 8");
    expect_sr(h, 16, 4, 0x02, "the first half");
    expect_sr(h, 28, 12, 0x02, "the second half, after the gap");
    expect_link(h, 1, 16, 4, 1, 0, "the first half links its clip");
    expect_link(h, 1, 28, 12, 1, 4, "the second half links its clip, its phase carried on");
    expect_sr(h, 56, 16, 0x02, "the region after moved by the insert");
    { const song_dg_t d = song_dg(h); HX_ASSERT(d.loop_a == 16 && d.loop_b == 40, "the loop end did not move with the insert"); }
    /* insert at a region's start: the region moves whole */
    hx_set_param(h, "song_ins", "-1 56 16");
    expect_sr(h, 72, 16, 0x02, "moved whole, not split");
    HX_ASSERT(sr_n(h) == 3, "an insert at a start split something");

    /* ---- every edit answers at once (job_seq), done, a no-op or refused ---- */
    {
        static const char *const ok[][2] = {
            { "song_len", "0 16" }, { "song_len", "0 16" }, { "song_len", "500 16" },
            { "song_ins", "-1 0 16" }, { "song_rm", "-1 0 16" }, { "song_clr", "-1 900 916" },
        };
        hx_set_param(h, "song_clear", "");
        link1(h, 0, 1, 0);
        for (int q = 0; q < 6; q++) {
            char m[96];
            s->job_err = 99;                                  /* internal: setup poke, so an answer that leaves the error alone shows */
            const uint32_t seq = song_dg(h).jseq;
            hx_set_param(h, ok[q][0], ok[q][1]);
            const song_dg_t d = song_dg(h);
            snprintf(m, sizeof m, "%s %s was not answered OK (err %d)", ok[q][0], ok[q][1], d.err);
            HX_ASSERT(d.jseq == seq + 1 && d.err == SONG_JOB_OK, m);
        }
        /* an insert past the song's end is refused, not dropped */
        link1(h, SONG_MAX_STEPS - 16, 1, 0);
        const song_dg_t d0 = song_dg(h);
        const uint32_t seq = d0.jseq, len = d0.len;
        hx_set_param(h, "song_ins", "-1 0 32");
        const song_dg_t d = song_dg(h);
        HX_ASSERT(d.jseq == seq + 1 && d.err == SONG_JOB_BARS && d.len == len,
                  "an insert past the song's end was not refused");
    }

    /* ---- an edit that leaves a gap under the playhead: the track goes quiet ---- */
    {
        static const char *const keys[][2] = {
            { "song_len", "0 8" }, { "song_clr", "-1 0 16" }, { "song_rm", "-1 0 16" }, { "song_ins", "-1 4 16" },
            { NULL, NULL } /* control: no edit, the notes play */
        };
        song_note(h, 3, 0, 12, 72);
        song_note(h, 3, 0, 14, 74);
        for (int q = 0; q < 5; q++) {
            char m[160];
            hx_set_param(h, "song_clear", "");
            link1(h, 0, 3, 0);                            /* A [0,16): notes at 12 and 14 */
            link1(h, 32, 1, 0);                           /* B [32,48) on another track */
            song_cap_reset(h);
            song_play_from(h, 0);
            song_run_to(h, song_now(h) + 10 * TICKS_PER_STEP);
            HX_ASSERT(song_on_n == 0 && I->tracks[3].clip_playing, "control: A playing, nothing yet");
            if (keys[q][0]) hx_set_param(h, keys[q][0], keys[q][1]);
            song_run_to(h, song_now(h) + 8 * TICKS_PER_STEP);   /* to step 18: past both notes */
            int hits = 0;
            for (int i = 0; i < song_on_n; i++) hits += song_ons[i].note == 72 || song_ons[i].note == 74;
            if (keys[q][0]) {
                snprintf(m, sizeof m, "%s %s: %d notes in the gap, clip_playing %d", keys[q][0], keys[q][1],
                         hits, I->tracks[3].clip_playing);
                HX_ASSERT(hits == 0 && !I->tracks[3].clip_playing, m);
                HX_ASSERT(!(s->replace & (1u << 3)), "the re-place mark outlived the placing: the track relaunches every step");   /* internal: the playback re-place mark, no read-back carries it */
            } else
                HX_ASSERT(hits == 2, "control: with no edit both notes play");
            hx_set_param(h, "transport", "stop");
            song_flush(h);
            HX_ASSERT(!song_hung(), "a note hung");
        }
    }

    /* ---- an insert never carries the loop past bar 999 -------------------
     * (the loader takes no loop past it back, so the loop would not survive a
     * reload): one that would is refused, the song and its loop as they were.
     * The regions are short, far before it: only the loop is in the way. */
    {
        hx_set_param(h, "song_clear", "");
        song_jobs_wait(h);
        HX_ASSERT(sv_link_len(h, 0, 1, 0, 16) == SONG_JOB_OK, "rig: a 16-step region");
        HX_ASSERT(sv_key(h, "song_loop", "15872 15936") == SONG_JOB_OK, "rig: the loop");
        const int n0 = sr_n(h);
        HX_ASSERT(sv_ins(h, 0, 64) == SONG_JOB_BARS, "an insert carrying the loop past bar 999 was not refused");
        { const song_dg_t d = song_dg(h); HX_ASSERT(d.loop_a == 15872 && d.loop_b == 15936 && sr_n(h) == n0, "a refused insert changed the song"); }
        HX_ASSERT(sv_ins(h, 0, 40) == SONG_JOB_OK, "control: an insert the loop has room for was refused");
        { const song_dg_t d = song_dg(h); HX_ASSERT(d.loop_a == 15912 && d.loop_b == 15976, "the loop did not move with the insert"); }
        expect_sr(h, 40, 16, 0x02, "rig: the 16-step region, moved");
        HX_ASSERT(sv_paste(h, 40, 0, 1, 0) == SONG_JOB_BARS, "a paste (extend) carrying the loop past bar 999 was not refused");
        { const song_dg_t d = song_dg(h); HX_ASSERT(d.loop_b == 15976 && sr_n(h) == n0, "a refused paste changed the song"); }
        HX_ASSERT(sv_paste(h, 40, 0, 0, 0) == SONG_JOB_OK, "control: a paste over (no ripple) was refused");
    }

    hx_destroy(h);
    printf("PASS: song edits: resize, delete with and without the gap, insert inside a region\n");
    return 0;
}
