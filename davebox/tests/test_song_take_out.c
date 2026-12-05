/* tests/test_song_take_out.c — a track taken out of a region (Josh,
 * 2026-12-02: tapping a region's clip again takes that track out; in a unique
 * region its pad on the top row). The UI sends song_out "pos t", the engine
 * finding the region's span: the track leaves the region and is silent there, the
 * other tracks play on; a unique copy's row is freed; a region left with no
 * track goes (an empty one made by song_new stays); and while the song plays
 * the track stops at once, no note left hanging. */
#include "song_test_util.h"

static void wait_jobs(hx_t *h) {
    HX_ASSERT(song_jobs_wait_n(h, 8000, 0) >= 0, "the jobs never finished");
}
/* the song-wide regions as the UI reads them (song_sr) */
static song_rb_region_t g_sr[SONG_RB_MAX];
static int sr_n(hx_t *h) { return song_regions(h, g_sr); }
static int sr_at(hx_t *h, uint32_t start) {
    const int n = song_regions(h, g_sr);
    for (int k = 0; k < n; k++) if (g_sr[k].start == start) return k;
    return -1;
}
/* track t's entries (song_rg_<t>) */
static song_rb_entry_t g_rg[SONG_RB_MAX];
static int rg_n(hx_t *h, int t) { return song_entries(h, t, g_rg); }
static int ons_of(uint8_t note, uint32_t from) {
    int c = 0;
    for (int i = 0; i < song_on_n; i++) if (song_ons[i].note == note && song_ons[i].tick >= from) c++;
    return c;
}

int main(void) {
    hx_t *h = hx_create(NULL);
    seq8_instance_t *I = (seq8_instance_t *)h->inst;
    HX_NO_LEAD(h);
    for (int st = 0; st < 16; st += 4) { song_note(h, 1, 0, st, 60); song_note(h, 2, 0, st, 62); }
    /* a linked region at 0 and one made unique at 64, both tracks in each */
    hx_set_param(h, "song_link", "0 1 0"); hx_set_param(h, "song_link", "0 2 0");
    hx_set_param(h, "song_len", "0 64"); hx_set_param(h, "song_link_done", "");
    hx_set_param(h, "song_link", "64 1 0"); hx_set_param(h, "song_link", "64 2 0");
    hx_set_param(h, "song_len", "64 64"); hx_set_param(h, "song_link_done", "");
    wait_jobs(h);
    hx_set_param(h, "song_unique", "64");
    wait_jobs(h);
    HX_ASSERT(sr_n(h) == 2 && g_sr[0].tracks == 0x06 && g_sr[1].tracks == 0x06 && (g_sr[1].flags & SONG_SR_UNIQUE),
              "set up: a linked and a unique region, tracks 1 and 2 in each");
    const uint64_t rows = song_hid_mask(&I->song);   /* internal: the hidden rows in use, undo steps' included — no read-back */

    /* ---- taken out while the song plays: silent from there, the other plays on ---- */
    song_cap_reset(h);
    song_play_from(h, 0);
    song_run_to(h, 6 * TICKS_PER_STEP);
    hx_set_param(h, "song_out", "10 1");
    const uint32_t cut = song_now(h);
    song_run_to(h, 60 * TICKS_PER_STEP);
    {
        char m[160];
        snprintf(m, sizeof m, "linked, while playing: track 1 after %d (want 0), track 2 after %d (want > 0), held %d",
                 ons_of(60, cut), ons_of(62, cut), song_held[60]);
        HX_ASSERT(ons_of(60, cut) == 0 && ons_of(62, cut) > 0 && song_held[60] == 0, m);
        HX_ASSERT(sr_n(h) >= 1 && g_sr[0].tracks == 0x04 && rg_n(h, 1) == 1, "linked: track 1 left the region, its other region kept");
    }
    /* the unique region at 64: the same, and its copy's row is freed */
    song_run_to(h, 70 * TICKS_PER_STEP);
    hx_set_param(h, "song_out", "64 1");
    const uint32_t cut2 = song_now(h);
    song_run_to(h, 124 * TICKS_PER_STEP);
    {
        char m[160];
        snprintf(m, sizeof m, "unique, while playing: track 1 after %d (want 0), track 2 after %d (want > 0), held %d",
                 ons_of(60, cut2), ons_of(62, cut2), song_held[60]);
        HX_ASSERT(ons_of(60, cut2) == 0 && ons_of(62, cut2) > 0 && song_held[60] == 0, m);
        const int k = sr_at(h, 64);
        HX_ASSERT(k >= 0 && g_sr[k].tracks == 0x04 && rg_n(h, 1) == 0, "unique: track 1 left the region");
    }
    hx_set_param(h, "transport", "stop");
    song_flush(h);
    HX_ASSERT(song_hung() == 0, "no note left hanging");

    /* ---- the last track out: the region goes ---- */
    hx_set_param(h, "song_out", "0 2");
    wait_jobs(h);
    HX_ASSERT(sr_at(h, 0) < 0, "the linked region's last track out: the region is gone");
    hx_set_param(h, "song_out", "100 2");
    wait_jobs(h);
    HX_ASSERT(sr_n(h) == 0, "the unique region's last track out: the region is gone");
    hx_set_param(h, "song_undo_drop", "");           /* (an undo step keeps the rows it names) */
    HX_ASSERT((song_hid_mask(&I->song) & ~rows) == 0 && song_hid_mask(&I->song) == 0, "the copies' rows are freed");   /* internal: the hidden rows in use — no read-back */

    /* ---- an empty region (song_new) keeps its place when its last track goes ---- */
    hx_set_param(h, "song_new", "0 32");
    hx_set_param(h, "song_blank", "0 1");
    wait_jobs(h);
    HX_ASSERT(sr_n(h) == 1 && g_sr[0].tracks == 0x02, "set up: an empty region with a blank clip on track 1");
    hx_set_param(h, "song_out", "5 1");
    wait_jobs(h);
    HX_ASSERT(sr_n(h) == 1 && g_sr[0].tracks == 0 && g_sr[0].len == 32 && (g_sr[0].flags & SONG_SR_KEEP),
              "an empty region's last track out: the region stays, empty");
    hx_set_param(h, "song_undo_drop", "");           /* (an undo step keeps the rows it names) */
    HX_ASSERT(song_hid_mask(&I->song) == 0, "its copy's row is freed");   /* internal: the hidden rows in use — no read-back */

    /* ---- a track not in the region, a gap, a bad track: answered, nothing changes ---- */
    {
        const uint32_t sq = song_dg(h).jseq;
        hx_set_param(h, "song_out", "5 3");
        hx_set_param(h, "song_out", "200 1");
        hx_set_param(h, "song_out", "5 9");
        HX_ASSERT(song_dg(h).jseq == sq + 3 && sr_n(h) == 1 && g_sr[0].len == 32, "answered, nothing changed");
    }

    /* ---- a region still being made: a clip taken back out, it keeps growing and fits again ---- */
    hx_set_param(h, "song_clr", "-1 0 16384");
    wait_jobs(h);
    for (int st = 0; st < 64; st += 16) song_note(h, 3, 1, st, 64);   /* track 3 clip B: 4 bars */
    hx_set_param(h, "t3_c1_length", "64");
    hx_render(h, 4);
    hx_set_param(h, "song_link", "0 1 0");          /* 1 bar */
    hx_set_param(h, "song_link", "0 3 1");          /* 4 bars: the region grows to 64 */
    {
        char m[120];
        const int n = sr_n(h);
        snprintf(m, sizeof m, "set up: a 4-bar region (len %u tracks %02x)", n ? g_sr[0].len : 0, n ? g_sr[0].tracks : 0);
        HX_ASSERT(n == 1 && g_sr[0].len == 64 && g_sr[0].tracks == 0x0A, m);
    }
    hx_set_param(h, "song_out", "0 3");             /* the stale span a screen a link behind would send was 0..16 */
    {
        char m[160];
        const int n = sr_n(h), n3 = rg_n(h, 3), n1 = rg_n(h, 1);   /* (g_rg: track 1's, read last) */
        snprintf(m, sizeof m, "taken back out: region len %u tracks %02x, track 3 entries %d, track 1 %d (%u+%u)", g_sr[0].len, g_sr[0].tracks,
                 n3, n1, n1 ? g_rg[0].start : 0, n1 ? g_rg[0].len : 0);
        HX_ASSERT(n == 1 && g_sr[0].len == 16 && g_sr[0].tracks == 0x02 && n3 == 0
                  && n1 == 1 && g_rg[0].len == 16, m);
    }
    hx_set_param(h, "song_link", "0 2 0");          /* still the same gesture: it can grow again */
    hx_set_param(h, "song_link", "0 3 1");
    HX_ASSERT(sr_n(h) == 1 && g_sr[0].len == 64 && g_sr[0].tracks == 0x0E, "it grows again after a take-out");
    hx_set_param(h, "song_link_done", "");
    hx_set_param(h, "song_out", "0 3");             /* the gesture over: the length stays */
    HX_ASSERT(sr_n(h) == 1 && g_sr[0].len == 64 && g_sr[0].tracks == 0x06, "after the gesture the length stays");

    hx_destroy(h);
    printf("PASS: a track taken out of a region: silent there at once, the rest play on, rows freed, an empty region kept\n");
    return 0;
}
