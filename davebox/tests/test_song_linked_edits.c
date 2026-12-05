/* tests/test_song_linked_edits.c — song-wide edits around linked regions:
 * bars inserted or removed on every track move the song-wide regions with
 * their entries (a region across the edit becomes two, the second its own
 * region, its entries keeping their phase); and Record refuses on a track
 * playing a link (its take would write through into the Session clip), not
 * on one playing its own copy. */
#include "song_test_util.h"

static void link1(hx_t *h, int start, int t, int c) {
    char v[48];
    snprintf(v, sizeof v, "%d %d %d", start, t, c);
    hx_set_param(h, "song_link", v);
    hx_set_param(h, "song_link_done", "");
}
/* the song-wide regions, read back (the list lives until the next call) */
static song_rb_region_t sr_l[SONG_RB_MAX];
static int sr_read(hx_t *h) { return song_regions(h, sr_l); }
/* the region starting at step start (its index in song_sr, *w a copy), or -1 */
static int sr_at(hx_t *h, uint32_t start, song_rb_region_t *w) {
    const int n = sr_read(h);
    for (int k = 0; k < n && k < SONG_RB_MAX; k++) if (sr_l[k].start == start) { if (w) *w = sr_l[k]; return k; }
    return -1;
}
/* region k is [start, start+len) and holds exactly `tracks` */
static void expect_sr(hx_t *h, uint32_t start, uint32_t len, uint8_t tracks, const char *what) {
    char m[160];
    song_rb_region_t w;
    const int k = sr_at(h, start, &w);
    snprintf(m, sizeof m, "%s: region at %u: %s len %u tracks %02x (want len %u tracks %02x)", what, start,
             k >= 0 ? "found" : "MISSING", k >= 0 ? w.len : 0, k >= 0 ? w.tracks : 0, len, tracks);
    HX_ASSERT(k >= 0 && w.len == len && w.tracks == tracks, m);
}

int main(void) {
    hx_t *h = hx_create(NULL);
    seq8_instance_t *I = (seq8_instance_t *)h->inst;
    HX_NO_LEAD(h);

    song_note(h, 1, 0, 0, 60); song_note(h, 1, 0, 8, 62);
    song_note(h, 1, 2, 0, 64);
    song_note(h, 2, 0, 0, 70);

    /* ---- inserted / removed bars move the regions with their entries ---- */
    hx_set_param(h, "song_link_row", "0 0"); hx_set_param(h, "song_link_done", "");   /* [0,16) tracks 1, 2 */
    link1(h, 32, 1, 2);                                                               /* [32,48) track 1 */
    sr_read(h);
    const int idA = sr_l[0].id, idB = sr_l[1].id;
    hx_set_param(h, "song_ins", "-1 0 16");
    HX_ASSERT(sr_read(h) == 2, "an insert dissolved a region");
    expect_sr(h, 16, 16, 0x06, "moved by the insert");
    expect_sr(h, 48, 16, 0x02, "the later one moved too");
    sr_read(h);
    HX_ASSERT(sr_l[0].id == idA && sr_l[1].id == idB, "the ids changed");
    hx_set_param(h, "song_rm", "-1 0 16");
    expect_sr(h, 0, 16, 0x06, "back after the removal");
    expect_sr(h, 32, 16, 0x02, "the later one back");

    /* an insert inside a region: two regions, the second after the gap,
     * its entries carrying the phase on */
    hx_set_param(h, "song_ins", "-1 8 4");
    HX_ASSERT(sr_read(h) == 3, "an insert inside a region did not split it");
    expect_sr(h, 0, 8, 0x06, "the first half");
    expect_sr(h, 12, 8, 0x06, "the second half, after the gap");
    song_rb_region_t w0, w12;
    const int k0 = sr_at(h, 0, &w0), k12 = sr_at(h, 12, &w12);
    HX_ASSERT(k12 >= 0 && k0 >= 0 && w12.id != idA && w0.id == idA, "the second half is a region of its own");
    { song_rb_entry_t e;
      const int i = song_entry_at(h, 1, 12, &e);
      HX_ASSERT(i >= 0 && e.slot >= 0 && e.off == 8 && e.id == w12.id,
                "the second half's entry: a link 8 steps into its clip"); }
    expect_sr(h, 36, 16, 0x02, "the region after moved by the insert");
    /* removing bars across a whole region's middle: two regions meeting at the cut */
    hx_set_param(h, "song_rm", "-1 40 4");
    expect_sr(h, 36, 4, 0x02, "before the cut");
    expect_sr(h, 40, 8, 0x02, "after the cut");
    { song_rb_entry_t e;
      const int i = song_entry_at(h, 1, 40, &e);
      HX_ASSERT(i >= 0 && e.off == 8, "the part after the cut keeps its phase"); }
    /* removing a range holding a whole region drops it; one it cuts shrinks */
    { const int n = sr_read(h);
      hx_set_param(h, "song_rm", "-1 14 26");                /* [14,40): the tail of [12,20) and all of [36,40) */
      HX_ASSERT(sr_read(h) == n - 1, "a removed region stayed");
      expect_sr(h, 12, 2, 0x06, "a region the removal cut");
      expect_sr(h, 14, 8, 0x02, "the region after, moved back"); }
    /* a split when the table is full: refused whole */
    {
        hx_set_param(h, "song_clear", "");
        song_note(h, 3, 0, 0, 66); song_note(h, 4, 0, 0, 67);
        for (int k = 0; k < SONG_SR_MAX; k++) link1(h, 16 * k, 1 + (k & 3), 0);   /* 32 a track: room in each */
        HX_ASSERT(sr_read(h) == SONG_SR_MAX, "control: the table is full");
        const uint32_t seq = song_dg(h).jseq;
        hx_set_param(h, "song_ins", "-1 8 4");
        const song_dg_t d = song_dg(h);
        HX_ASSERT(d.err == SONG_JOB_REGIONS && d.jseq != seq, "a split with the table full was not refused");
        sr_read(h);
        HX_ASSERT(sr_l[0].start == 0 && sr_l[0].len == 16 && sr_l[1].start == 16, "a refused insert changed something");
        hx_set_param(h, "song_ins", "-1 16 4");               /* on a boundary: nothing to split */
        HX_ASSERT(sr_read(h) == SONG_SR_MAX && sr_l[1].start == 20, "an insert between regions was refused");
    }

    /* ---- Record refuses on a track playing a link, not on one playing a copy ---- */
    {
        hx_set_param(h, "song_clear", "");
        link1(h, 0, 1, 0);
        HX_ASSERT(sv_len(h, 0, 64) == 0, "setup: [0,64) track 1 linked");
        link1(h, 64, 2, 0);
        HX_ASSERT(sv_len(h, 64, 64) == 0 && sv_unique(h, 64) == 0, "setup: [64,128) track 2, its own copy");
        song_play_from(h, 0);
        song_run_to(h, song_now(h) + 4 * TICKS_PER_STEP);
        const uint32_t rs = song_rb_ms(h).rec_seq;
        hx_set_param(h, "t1_recording", "1");
        const song_rb_ms_t ms = song_rb_ms(h);
        HX_ASSERT(!I->tracks[1].recording && ms.rec_err == SONG_JOB_LINKED && ms.rec_seq != rs,
                  "Record armed on a linked track");
        {
            char out[64];
            HX_ASSERT(song_get_param(I, "song_ms", out, sizeof out) > 0, "song_ms");
            int ev, full, rec, rev, rseq, rerr;
            HX_ASSERT(sscanf(out, "%d %d %d %d %d %d", &ev, &full, &rec, &rev, &rseq, &rerr) == 6 && rerr == SONG_JOB_LINKED,
                      "the refusal is not in the readback");
        }
        song_play_from(h, 64);                                /* track 2 on its copy */
        song_run_to(h, song_now(h) + 4 * TICKS_PER_STEP);
        HX_ASSERT(I->tracks[2].active_clip >= CLIP_HID0, "setup: track 2 plays its copy");
        hx_set_param(h, "t2_recording", "1");
        HX_ASSERT(I->tracks[2].recording, "Record refused on a copy");
        hx_set_param(h, "t2_recording", "0");
        hx_set_param(h, "transport", "stop");
        song_flush(h);
        hx_set_param(h, "t1_recording", "1");                 /* off the song: as ever */
        HX_ASSERT(I->tracks[1].recording, "Record refused with no song running");
        hx_set_param(h, "t1_recording", "0");
    }

    hx_destroy(h);
    printf("PASS: song-wide edits around links: shift, split, Record refused\n");
    return 0;
}
