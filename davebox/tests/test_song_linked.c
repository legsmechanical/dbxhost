/* tests/test_song_linked.c — the song-wide region table and its LINKED
 * regions: song_link / song_link_row write a link straight into each track's
 * store (no copy, no hidden row, no job); a new region lasts its longest clip
 * (a drum clip's longest lane) while its gesture lasts, then its length is
 * fixed; regions never overlap (clamped to the next); an empty slot adds
 * nothing; a full table or a full track refuses whole; readback, a v3 round
 * trip, a v2 file loading as no song; and a region whose last track goes,
 * goes. Read through the read-backs the UI reads. */
#include "song_test_util.h"

static void link1(hx_t *h, int start, int t, int c) {
    char v[48];
    snprintf(v, sizeof v, "%d %d %d", start, t, c);
    hx_set_param(h, "song_link", v);
}
static void link_row(hx_t *h, int start, int row) {
    char v[48];
    snprintf(v, sizeof v, "%d %d", start, row);
    hx_set_param(h, "song_link_row", v);
}
/* the song-wide regions, read back (the list lives until the next call) */
static song_rb_region_t sr_l[SONG_RB_MAX];
static int sr_n(hx_t *h) { return song_regions(h, sr_l); }
/* the region starting at `start` (its index in sr_l, refreshed), or -1 */
static int sr_at(hx_t *h, uint32_t start) {
    const int n = sr_n(h);
    for (int k = 0; k < n; k++) if (sr_l[k].start == start) return k;
    return -1;
}
/* how many entries track t has */
static int rg_n(hx_t *h, int t) {
    static song_rb_entry_t l[SONG_RB_MAX];
    return song_entries(h, t, l);
}
static int rg_at(hx_t *h, int t, uint32_t start) { return song_entry_at(h, t, start, NULL); }
/* track t's entry at `start` is a link to slot c, `len` long, in region id */
static void expect_link(hx_t *h, int t, uint32_t start, uint32_t len, int c, int id, const char *what) {
    char m[200];
    song_rb_entry_t e;
    const int i = song_entry_at(h, t, start, &e);
    snprintf(m, sizeof m, "%s: track %d at %u: %s len %u slot %d row %d loop %d off %u id %d (want len %u slot %d id %d)",
             what, t, start, i >= 0 ? "found" : "MISSING", i >= 0 ? e.len : 0, i >= 0 ? e.slot : -9, i >= 0 ? e.row : -1,
             i >= 0 ? e.loop : -1, i >= 0 ? e.off : 0, i >= 0 ? e.id : -1, len, c, id);
    HX_ASSERT(i >= 0 && e.len == len && e.slot == c && e.row == SONG_RG_NONE && e.loop == 1 && e.off == 0 && e.id == id, m);
}
static int jobs_idle(seq8_instance_t *I) { return !song_jobs_busy(I); }

int main(void) {
    hx_t *h = hx_create(NULL);
    seq8_instance_t *I = (seq8_instance_t *)h->inst;
    HX_NO_LEAD(h);
    song_t *s = &I->song;   /* internal: the handle the labeled reads below use */

    /* track 1 clip 0: 1 bar; track 2 clip 0: 2 bars; track 4 clip 0: 4 bars;
     * track 3 clip 0 empty */
    song_note(h, 1, 0, 0, 60);
    song_note(h, 2, 0, 0, 62);
    hx_set_param(h, "t2_c0_length", "32");
    song_note(h, 4, 0, 0, 64);
    hx_set_param(h, "t4_c0_length", "64");
    HX_ASSERT(I->tracks[2].clips[0].length == 32 && I->tracks[4].clips[0].length == 64, "control: clip lengths set");

    /* ---- one clip makes a region: a link, written at once ---- */
    link1(h, 0, 1, 0);
    HX_ASSERT(sr_n(h) == 1 && sr_l[0].start == 0 && sr_l[0].len == 16, "a region the clip's length");
    const int id0 = sr_l[0].id;
    HX_ASSERT(id0 != 0, "a region has an id");
    expect_link(h, 1, 0, 16, 0, id0, "one clip");
    HX_ASSERT(jobs_idle(I), "a link queued a job");
    HX_ASSERT(song_hid_mask(s) == 0 && song_track_rows(s, 1) == 0, "a link counted as a hidden row");   /* internal: the hidden rows in use (song_hid_mask, song_track_rows) have no read-back */
    HX_ASSERT(sr_n(h) == 1 && sr_l[0].tracks == (1 << 1) && sr_l[0].slot[1] == 0, "the region's tracks and links");
    HX_ASSERT(song_dg(h).err == SONG_JOB_OK, "answered OK");

    /* ---- while new it grows to its longest clip ---- */
    link1(h, 0, 2, 0);
    HX_ASSERT(sr_n(h) == 1 && sr_l[0].len == 32, "the region grew to the longest clip");
    expect_link(h, 1, 0, 32, 0, id0, "an earlier track follows the growth");
    expect_link(h, 2, 0, 32, 0, id0, "the longer clip");

    /* ---- after the gesture its length is fixed ---- */
    hx_set_param(h, "song_link_done", "");
    link1(h, 5, 4, 0);                                 /* a step inside the region */
    HX_ASSERT(sr_n(h) == 1 && sr_l[0].len == 32, "a done region grew");
    expect_link(h, 4, 0, 32, 0, id0, "a later clip fills the region from its start");
    hx_set_param(h, "t1_c0_length", "48");             /* a clip edit moves nothing */
    { song_rb_entry_t e;
      HX_ASSERT(sr_n(h) == 1 && sr_l[0].len == 32 && song_entry_at(h, 1, 0, &e) >= 0 && e.len == 32,
                "a clip-length edit moved the region"); }
    hx_set_param(h, "t1_c0_length", "16");

    /* ---- an empty Session slot adds nothing ---- */
    {
        const uint32_t seq = song_dg(h).jseq;
        link1(h, 0, 3, 0);
        HX_ASSERT(rg_n(h, 3) == 0 && song_dg(h).err == SONG_JOB_EMPTY && song_dg(h).jseq != seq, "an empty slot was linked");
        link1(h, 100, 3, 0);
        HX_ASSERT(sr_n(h) == 1, "an empty slot made a region");
        /* the region clip editor's form: into a region that exists, an empty
         * clip is linked (its length kept); still never a new region */
        hx_set_param(h, "song_link", "100 3 0 1");
        HX_ASSERT(sr_n(h) == 1 && song_dg(h).err == SONG_JOB_EMPTY, "the editor's form made a region from an empty slot");
        hx_set_param(h, "song_link", "5 3 0 1");
        HX_ASSERT(song_dg(h).err == SONG_JOB_OK && sr_n(h) == 1 && sr_l[0].len == 32, "the editor's form did not link the empty slot");
        expect_link(h, 3, 0, 32, 0, id0, "an empty slot by the editor's form");
        hx_set_param(h, "song_link", "5 3 0 0");
        HX_ASSERT(song_dg(h).err == SONG_JOB_EMPTY, "a 0 in the editor's field took the empty slot");
        HX_ASSERT(sv_out(h, 0, 3) == 0, "track 3 out of the region");
        HX_ASSERT(rg_n(h, 3) == 0 && sr_n(h) == 1 && !((sr_l[0].tracks >> 3) & 1), "control: track 3 out of the region again");
    }

    /* ---- a replacement keeps the region ---- */
    song_note(h, 1, 2, 4, 61);
    link1(h, 8, 1, 2);
    expect_link(h, 1, 0, 32, 2, id0, "track 1 re-linked to slot 2");
    HX_ASSERT(rg_n(h, 1) == 1 && sr_n(h) == 1, "a replacement added an entry or a region");
    link1(h, 8, 1, 0);

    /* ---- never overlapping: clamped to the next region ---- */
    link1(h, 48, 1, 0);                                /* 48..64 */
    hx_set_param(h, "song_link_done", "");
    link1(h, 40, 2, 0);                                /* a 2-bar clip, but only 8 steps to 48 */
    hx_set_param(h, "song_link_done", "");
    HX_ASSERT(sr_n(h) == 3, "three regions");
    HX_ASSERT(sr_l[0].start == 0 && sr_l[1].start == 40 && sr_l[2].start == 48, "sorted by start");
    HX_ASSERT(sr_l[1].len == 8, "not clamped to the next region");
    expect_link(h, 2, 40, 8, 0, sr_l[1].id, "the clamped link");
    sr_n(h);
    HX_ASSERT(sr_l[0].id != sr_l[1].id && sr_l[1].id != sr_l[2].id && sr_l[0].id != sr_l[2].id, "ids unique");

    /* ---- a scene: every track with a clip in the row, length = the longest ---- */
    link_row(h, 64, 0);
    hx_set_param(h, "song_link_done", "");
    {
        const int k = sr_at(h, 64);
        HX_ASSERT(k >= 0 && sr_l[k].len == 64, "the scene's region lasts its longest clip");
        HX_ASSERT(sr_l[k].tracks == ((1 << 1) | (1 << 2) | (1 << 4)), "the scene's tracks (an empty slot adds nothing)");
        const int idk = sr_l[k].id;
        expect_link(h, 1, 64, 64, 0, idk, "scene track 1");
        expect_link(h, 4, 64, 64, 0, idk, "scene track 4");
        HX_ASSERT(rg_at(h, 3, 64) < 0, "the empty slot's track got an entry");
        HX_ASSERT(jobs_idle(I) && song_hid_mask(s) == 0, "a linked scene made copies");   /* internal: the hidden rows in use have no read-back */
    }
    { const uint32_t seq = song_dg(h).jseq; link_row(h, 400, 9);
      HX_ASSERT(song_dg(h).err == SONG_JOB_EMPTY && song_dg(h).jseq != seq && sr_at(h, 400) < 0, "an empty row made a region"); }

    /* ---- a drum clip's length is its longest lane ---- */
    hx_set_param(h, "t0_pad_mode", "1");
    hx_set_param(h, "t0_l0_note_add", "0 100 24");
    hx_set_param(h, "t0_l5_clip_length", "48");
    link1(h, 200, 0, 0);
    hx_set_param(h, "song_link_done", "");
    { const int k = sr_at(h, 200); HX_ASSERT(k >= 0 && sr_l[k].len == 48, "a drum region is not its longest lane"); }

    /* ---- readback ---- */
    {
        char out[4096];
        const int n = sr_n(h);
        const int id40 = sr_l[sr_at(h, 40)].id, id64 = sr_l[sr_at(h, 64)].id;
        char want[64];
        HX_ASSERT(song_get_param(I, "song_sr", out, sizeof out) > 0, "song_sr");
        snprintf(want, sizeof want, "%d|%d:0:32:0:22:-1.0.0.-1.0.-1.-1.-1:0;", n, id0);
        HX_ASSERT(!strncmp(out, want, strlen(want)), "song_sr's first region");
        snprintf(want, sizeof want, "%d:40:8:0:4:-1.-1.0.-1.-1.-1.-1.-1:0;", id40);
        HX_ASSERT(strstr(out, want), "song_sr's clamped region");
        HX_ASSERT(song_get_param(I, "song_rgx_2", out, sizeof out) > 0, "song_rgx");
        snprintf(want, sizeof want, "3|0:%d;0:%d;0:%d;", id0, id40, id64);
        HX_ASSERT(!strcmp(out, want), "song_rgx_2");
        HX_ASSERT(song_get_param(I, "song_rg_2", out, sizeof out) > 0 && !strncmp(out, "3|0:32:0:1:255;", 15),
                  "the per-track readback keeps its shape");
    }

    /* ---- round trip at v3 ---- */
    {
        static char keep[SONG_BLOB_MAX];
        static song_rb_region_t was_sr[SONG_RB_MAX];
        static song_rb_entry_t was_rg[SONG_TRACKS][SONG_RB_MAX];
        int was_n[SONG_TRACKS];
        const int was_srn = song_regions(h, was_sr);
        for (int t = 0; t < SONG_TRACKS; t++) was_n[t] = song_entries(h, t, was_rg[t]);
        song_save_blob(I, song_blob);
        HX_ASSERT(strstr(song_blob, "\"sgv\":3") && strstr(song_blob, "\"sgw\""), "the v3 song was not written");
        strcpy(keep, song_blob);
        /* (the harness holds one instance at a time: a fresh one, then the
         * song loaded back into it carries the test on) */
        hx_destroy(h);
        h = hx_create(NULL);
        I = (seq8_instance_t *)h->inst;
        s = &I->song;
        HX_NO_LEAD(h);
        song_load_blob(I, keep);
        {
            static song_rb_region_t b[SONG_RB_MAX];
            HX_ASSERT(song_regions(h, b) == was_srn, "the regions came back");
            for (int k = 0; k < was_srn; k++)
                HX_ASSERT(b[k].id == was_sr[k].id && b[k].start == was_sr[k].start && b[k].len == was_sr[k].len
                          && b[k].flags == was_sr[k].flags && b[k].tracks == was_sr[k].tracks && b[k].color == was_sr[k].color
                          && !memcmp(b[k].slot, was_sr[k].slot, sizeof b[k].slot), "a region round trip");
        }
        for (int t = 0; t < SONG_TRACKS; t++) {
            static song_rb_entry_t e[SONG_RB_MAX];
            HX_ASSERT(song_entries(h, t, e) == was_n[t], "a track's entries came back");
            for (int i = 0; i < was_n[t]; i++)
                HX_ASSERT(e[i].start == was_rg[t][i].start && e[i].len == was_rg[t][i].len && e[i].off == was_rg[t][i].off
                          && e[i].loop == was_rg[t][i].loop && e[i].row == was_rg[t][i].row
                          && e[i].slot == was_rg[t][i].slot && e[i].id == was_rg[t][i].id, "an entry round trip");
        }
        HX_ASSERT(song_hid_mask(s) == 0, "a loaded link counted a row");   /* internal: the hidden rows in use have no read-back */
        /* v2 (per-track regions only) never shipped: no song */
        song_load_blob(I, "{\"v\":38,\"sgv\":2,\"sgr\":\"1:0:16:0:1:3\"}");
        HX_ASSERT(sr_n(h) == 0 && rg_n(h, 1) == 0, "a v2 song loaded");
        /* ...the version alone decides: v3-shaped content under sgv 2 loads nothing */
        song_load_blob(I, "{\"v\":38,\"sgv\":2,\"sgr\":\"1:0:16:0:1:255:1:7\",\"sgw\":\"7:0:16:0\"}");
        HX_ASSERT(sr_n(h) == 0 && rg_n(h, 1) == 0, "a v2-tagged song loaded");
        /* control: the same content as v3 loads */
        song_load_blob(I, "{\"v\":38,\"sgv\":3,\"sgr\":\"1:0:16:0:1:255:1:7\",\"sgw\":\"7:0:16:0\"}");
        HX_ASSERT(sr_n(h) == 1 && sr_l[0].id == 7 && rg_n(h, 1) == 1, "control: the v3 song loads");
        /* an entry naming a region that is not there ("sgw" missing): the
         * region is made again from it, never left with no id */
        song_load_blob(I, "{\"v\":38,\"sgv\":3,\"sgr\":\"1:0:16:0:1:255:1:7\"}");
        {
            song_rb_entry_t e;
            HX_ASSERT(rg_n(h, 1) == 1 && song_entry_at(h, 1, 0, &e) == 0 && e.id == 7 && e.slot == 0
                      && sr_n(h) == 1 && sr_l[0].id == 7 && sr_l[0].len == 16
                      && !(sr_l[0].flags & 1) && sr_l[0].tracks == 0x02,
                      "an orphan link was not given its region back");
        }
        /* ...and where its region cannot be made again (it would cross one
         * there): the entry goes, never kept with no id */
        song_load_blob(I, "{\"v\":38,\"sgv\":3,\"sgr\":\"1:0:16:0:1:255:1:7;2:8:16:0:1:255:1:9\",\"sgw\":\"7:0:16:0\"}");
        {
            song_rb_entry_t e;
            HX_ASSERT(rg_n(h, 1) == 1 && song_entry_at(h, 1, 0, &e) == 0 && e.id == 7 && rg_n(h, 2) == 0 && sr_n(h) == 1,
                      "an entry whose region cannot be made again was kept");
        }
        song_load_blob(I, keep);                       /* the song again, for what follows */
        HX_ASSERT(sr_n(h) == was_srn, "control: reloaded");
    }

    /* ---- a region whose last track goes, goes ---- */
    {
        const int nsr = sr_n(h);
        HX_ASSERT(sr_at(h, 40) >= 0 && sr_l[sr_at(h, 40)].tracks == (1 << 2), "setup: [40,48) holds track 2 alone");
        HX_ASSERT(sv_out(h, 40, 2) == 0, "track 2 out of [40,48)");
        HX_ASSERT(sr_n(h) == nsr - 1 && sr_at(h, 40) < 0 && rg_at(h, 2, 40) < 0, "an empty region stayed");
        HX_ASSERT(song_hid_mask(s) == 0, "a link's edits touched a row");   /* internal: the hidden rows in use have no read-back */
    }

    /* ---- capacity: a full track, then a full table, refuse whole ---- */
    {
        hx_set_param(h, "song_clear", "");
        song_note(h, 3, 0, 0, 66);
        hx_set_param(h, "t2_c0_length", "16");          /* every region one bar */
        int made = 0;
        for (int k = 0; k < SONG_ROWS; k++) { link1(h, 16 * k, 1, 0); made += song_dg(h).err == SONG_JOB_OK; }
        HX_ASSERT(made == SONG_ROWS && rg_n(h, 1) == SONG_ROWS && sr_n(h) == SONG_ROWS, "control: a track's worth");
        { const uint32_t seq = song_dg(h).jseq; link1(h, 16 * SONG_ROWS, 1, 0);
          HX_ASSERT(song_dg(h).err == SONG_JOB_ROWS && song_dg(h).jseq != seq && sr_n(h) == SONG_ROWS && rg_n(h, 1) == SONG_ROWS,
                    "a full track was not refused whole"); }
        for (int k = SONG_ROWS; k < SONG_SR_MAX; k++) link1(h, 16 * k, 2, 0);
        HX_ASSERT(sr_n(h) == SONG_SR_MAX, "control: the table filled");
        link1(h, 16 * SONG_SR_MAX, 3, 0);
        HX_ASSERT(song_dg(h).err == SONG_JOB_REGIONS && sr_n(h) == SONG_SR_MAX && rg_n(h, 3) == 0, "a full table was not refused");
        /* ...a track added to a region already there still fits */
        link1(h, 0, 3, 0);
        HX_ASSERT(song_dg(h).err == SONG_JOB_OK && rg_n(h, 3) == 1, "a full table refused a track into an existing region");
    }

    /* ---- Play and the loop keys do not end a new region's growth ---- */
    {
        hx_set_param(h, "song_clear", "");
        hx_set_param(h, "t2_c0_length", "32");
        link1(h, 0, 1, 0);                             /* 1 bar */
        hx_set_param(h, "song_play", "0");             /* hold a step + Play, mid-gesture */
        hx_set_param(h, "song_loop", "0 16");
        hx_set_param(h, "song_loop_on", "1");
        link1(h, 0, 2, 0);                             /* 2 bars: still grows */
        HX_ASSERT(sr_n(h) == 1 && sr_l[0].len == 32, "Play or the loop ended the region's growth");
        hx_set_param(h, "song_link_done", "");
        link1(h, 0, 4, 0);                             /* control: done ends it */
        HX_ASSERT(sr_n(h) == 1 && sr_l[0].len == 32, "control: a done region grew");
        hx_set_param(h, "song_loop_clear", "");
    }

    /* ---- song_cs: each slot's content length, as a new region takes it ---- */
    {
        char out[4096];
        song_note(h, 6, 1, 0, 72);
        hx_set_param(h, "t6_c1_length", "16");
        I->tracks[6].clips[1].ticks_per_step = 2 * TICKS_PER_STEP;   /* 1/8 resolution: 2 bars */
        HX_ASSERT(song_get_param(I, "song_cs", out, sizeof out) > 0, "song_cs");
        int v[NUM_TRACKS * NUM_CLIPS], n = 0;
        for (const char *p = out; *p && n < NUM_TRACKS * NUM_CLIPS; ) { v[n++] = atoi(p); while (*p && *p != ' ') p++; while (*p == ' ') p++; }
        HX_ASSERT(n == NUM_TRACKS * NUM_CLIPS, "song_cs: one length per Session slot");
        HX_ASSERT(v[6 * NUM_CLIPS + 1] == 32, "song_cs ignores the clip's resolution");
        HX_ASSERT(v[0 * NUM_CLIPS + 0] == 48, "song_cs: a drum clip is not its longest lane");
        HX_ASSERT(v[4 * NUM_CLIPS + 0] == 64, "song_cs: a plain clip");
        link1(h, 2000, 6, 1);
        hx_set_param(h, "song_link_done", "");
        { const int k = sr_at(h, 2000); HX_ASSERT(k >= 0 && (int)sr_l[k].len == v[6 * NUM_CLIPS + 1], "song_cs and the region disagree"); }
        link1(h, 2100, 0, 0);
        hx_set_param(h, "song_link_done", "");
        { const int k = sr_at(h, 2100); HX_ASSERT(k >= 0 && (int)sr_l[k].len == v[0], "song_cs and the drum region disagree"); }
    }

    hx_destroy(h);
    printf("PASS: song-wide linked regions: create, grow, clamp, scene, refuse, readback, v3 round trip, a region's last track out\n");
    return 0;
}
