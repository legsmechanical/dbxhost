/* tests/test_song_linked.c — the song-wide region table and its LINKED
 * regions: song_link / song_link_row write a link straight into each track's
 * store (no copy, no hidden row, no job); a new region lasts its longest clip
 * (a drum clip's longest lane) while its gesture lasts, then its length is
 * fixed; regions never overlap (clamped to the next); an empty slot adds
 * nothing; a full table or a full track refuses whole; readback, a v3 round
 * trip, a v2 file loading as no song; and the per-track verbs either treat a
 * link as a link or refuse, with copies (hidden rows) working as before. */
#include "song_test_util.h"

static int jobs(seq8_instance_t *I) { return (uint8_t)(I->song.job_head - I->song.job_tail); }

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
static int sr_at(seq8_instance_t *I, uint32_t start) {
    for (int k = 0; k < I->song.sr_n; k++) if (I->song.sr[k].start == start) return k;
    return -1;
}
static int rg_at(seq8_instance_t *I, int t, uint32_t start) {
    for (int i = 0; i < I->song.rg_n[t]; i++) if (I->song.rg[t][i].start == start) return i;
    return -1;
}
/* track t's entry at `start` is a link to slot c, `len` long, in region id */
static void expect_link(seq8_instance_t *I, int t, uint32_t start, uint32_t len, int c, int id, const char *what) {
    char m[200];
    const int i = rg_at(I, t, start);
    const song_rg_t *r = i >= 0 ? &I->song.rg[t][i] : NULL;
    snprintf(m, sizeof m, "%s: track %d at %u: %s len %u lnk %d row %d loop %d id %d (want len %u slot %d id %d)",
             what, t, start, r ? "found" : "MISSING", r ? r->len : 0, r ? r->lnk : -1, r ? r->row : -1,
             r ? r->loop : -1, r ? r->id : -1, len, c, id);
    HX_ASSERT(r && r->len == len && SONG_RG_LINKED(r) && SONG_RG_SLOT(r) == c && r->row == SONG_RG_NONE
              && r->loop == 1 && r->off == 0 && r->id == id, m);
}

int main(void) {
    hx_t *h = hx_create(NULL);
    seq8_instance_t *I = (seq8_instance_t *)h->inst;
    HX_NO_LEAD(h);
    song_t *s = &I->song;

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
    HX_ASSERT(s->sr_n == 1 && s->sr[0].start == 0 && s->sr[0].len == 16, "a region the clip's length");
    const int id0 = s->sr[0].id;
    HX_ASSERT(id0 != 0, "a region has an id");
    expect_link(I, 1, 0, 16, 0, id0, "one clip");
    HX_ASSERT(jobs(I) == 0, "a link queued a job");
    HX_ASSERT(song_hid_mask(s) == 0 && song_track_rows(s, 1) == 0, "a link counted as a hidden row");
    HX_ASSERT(s->sr[0].tracks == (1u << 1) && s->sr[0].lnk[1] == 1, "the region's tracks and links");
    HX_ASSERT(s->job_err == SONG_JOB_OK, "answered OK");

    /* ---- while new it grows to its longest clip ---- */
    link1(h, 0, 2, 0);
    HX_ASSERT(s->sr_n == 1 && s->sr[0].len == 32, "the region grew to the longest clip");
    expect_link(I, 1, 0, 32, 0, id0, "an earlier track follows the growth");
    expect_link(I, 2, 0, 32, 0, id0, "the longer clip");

    /* ---- after the gesture its length is fixed ---- */
    hx_set_param(h, "song_link_done", "");
    link1(h, 5, 4, 0);                                 /* a step inside the region */
    HX_ASSERT(s->sr_n == 1 && s->sr[0].len == 32, "a done region grew");
    expect_link(I, 4, 0, 32, 0, id0, "a later clip fills the region from its start");
    hx_set_param(h, "t1_c0_length", "48");             /* a clip edit moves nothing */
    HX_ASSERT(s->sr[0].len == 32 && I->song.rg[1][0].len == 32, "a clip-length edit moved the region");
    hx_set_param(h, "t1_c0_length", "16");

    /* ---- an empty Session slot adds nothing ---- */
    {
        const uint32_t seq = s->job_seq;
        link1(h, 0, 3, 0);
        HX_ASSERT(s->rg_n[3] == 0 && s->job_err == SONG_JOB_EMPTY && s->job_seq != seq, "an empty slot was linked");
        link1(h, 100, 3, 0);
        HX_ASSERT(s->sr_n == 1, "an empty slot made a region");
        /* the region clip editor's form: into a region that exists, an empty
         * clip is linked (its length kept); still never a new region */
        hx_set_param(h, "song_link", "100 3 0 1");
        HX_ASSERT(s->sr_n == 1 && s->job_err == SONG_JOB_EMPTY, "the editor's form made a region from an empty slot");
        hx_set_param(h, "song_link", "5 3 0 1");
        HX_ASSERT(s->job_err == SONG_JOB_OK && s->sr_n == 1 && s->sr[0].len == 32, "the editor's form did not link the empty slot");
        expect_link(I, 3, 0, 32, 0, id0, "an empty slot by the editor's form");
        hx_set_param(h, "song_link", "5 3 0 0");
        HX_ASSERT(s->job_err == SONG_JOB_EMPTY, "a 0 in the editor's field took the empty slot");
        song_clear_range_track(I, 3, 0, 32);
        s->sr[0].tracks &= (uint8_t)~(1u << 3); s->sr[0].lnk[3] = 0;
        HX_ASSERT(s->rg_n[3] == 0, "control: track 3 out of the region again");
    }

    /* ---- a replacement keeps the region ---- */
    song_note(h, 1, 2, 4, 61);
    link1(h, 8, 1, 2);
    expect_link(I, 1, 0, 32, 2, id0, "track 1 re-linked to slot 2");
    HX_ASSERT(s->rg_n[1] == 1 && s->sr_n == 1, "a replacement added an entry or a region");
    link1(h, 8, 1, 0);

    /* ---- never overlapping: clamped to the next region ---- */
    link1(h, 48, 1, 0);                                /* 48..64 */
    hx_set_param(h, "song_link_done", "");
    link1(h, 40, 2, 0);                                /* a 2-bar clip, but only 8 steps to 48 */
    hx_set_param(h, "song_link_done", "");
    HX_ASSERT(s->sr_n == 3, "three regions");
    HX_ASSERT(s->sr[0].start == 0 && s->sr[1].start == 40 && s->sr[2].start == 48, "sorted by start");
    HX_ASSERT(s->sr[1].len == 8, "not clamped to the next region");
    expect_link(I, 2, 40, 8, 0, s->sr[1].id, "the clamped link");
    HX_ASSERT(s->sr[0].id != s->sr[1].id && s->sr[1].id != s->sr[2].id && s->sr[0].id != s->sr[2].id, "ids unique");

    /* ---- a scene: every track with a clip in the row, length = the longest ---- */
    link_row(h, 64, 0);
    hx_set_param(h, "song_link_done", "");
    {
        const int k = sr_at(I, 64);
        HX_ASSERT(k >= 0 && s->sr[k].len == 64, "the scene's region lasts its longest clip");
        HX_ASSERT(s->sr[k].tracks == ((1u << 1) | (1u << 2) | (1u << 4)), "the scene's tracks (an empty slot adds nothing)");
        expect_link(I, 1, 64, 64, 0, s->sr[k].id, "scene track 1");
        expect_link(I, 4, 64, 64, 0, s->sr[k].id, "scene track 4");
        HX_ASSERT(rg_at(I, 3, 64) < 0, "the empty slot's track got an entry");
        HX_ASSERT(jobs(I) == 0 && song_hid_mask(s) == 0, "a linked scene made copies");
    }
    { const uint32_t seq = s->job_seq; link_row(h, 400, 9);
      HX_ASSERT(s->job_err == SONG_JOB_EMPTY && s->job_seq != seq && sr_at(I, 400) < 0, "an empty row made a region"); }

    /* ---- a drum clip's length is its longest lane ---- */
    hx_set_param(h, "t0_pad_mode", "1");
    hx_set_param(h, "t0_l0_note_add", "0 100 24");
    hx_set_param(h, "t0_l5_clip_length", "48");
    link1(h, 200, 0, 0);
    hx_set_param(h, "song_link_done", "");
    { const int k = sr_at(I, 200); HX_ASSERT(k >= 0 && s->sr[k].len == 48, "a drum region is not its longest lane"); }

    /* ---- readback ---- */
    {
        char out[4096];
        const int k = sr_at(I, 40);
        char want[64];
        HX_ASSERT(song_get_param(I, "song_sr", out, sizeof out) > 0, "song_sr");
        snprintf(want, sizeof want, "%d|%d:0:32:0:22:-1.0.0.-1.0.-1.-1.-1:0;", s->sr_n, id0);
        HX_ASSERT(!strncmp(out, want, strlen(want)), "song_sr's first region");
        snprintf(want, sizeof want, "%d:40:8:0:4:-1.-1.0.-1.-1.-1.-1.-1:0;", s->sr[k].id);
        HX_ASSERT(strstr(out, want), "song_sr's clamped region");
        HX_ASSERT(song_get_param(I, "song_rgx_2", out, sizeof out) > 0, "song_rgx");
        snprintf(want, sizeof want, "3|0:%d;0:%d;0:%d;", id0, s->sr[k].id, s->sr[sr_at(I, 64)].id);
        HX_ASSERT(!strcmp(out, want), "song_rgx_2");
        HX_ASSERT(song_get_param(I, "song_rg_2", out, sizeof out) > 0 && !strncmp(out, "3|0:32:0:1:255;", 15),
                  "the per-track readback keeps its shape");
    }

    /* ---- round trip at v3 ---- */
    {
        static char keep[SONG_BLOB_MAX];
        song_t was = *s;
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
        seq8_instance_t *I2 = I;
        song_load_blob(I2, keep);
        const song_t *b = &I2->song;
        HX_ASSERT(b->sr_n == was.sr_n, "the regions came back");
        for (int k = 0; k < was.sr_n; k++)
            HX_ASSERT(b->sr[k].id == was.sr[k].id && b->sr[k].start == was.sr[k].start && b->sr[k].len == was.sr[k].len
                      && b->sr[k].flags == was.sr[k].flags && b->sr[k].tracks == was.sr[k].tracks
                      && !memcmp(b->sr[k].lnk, was.sr[k].lnk, SONG_TRACKS), "a region round trip");
        for (int t = 0; t < SONG_TRACKS; t++) {
            HX_ASSERT(b->rg_n[t] == was.rg_n[t], "a track's entries came back");
            for (int i = 0; i < was.rg_n[t]; i++)
                HX_ASSERT(!memcmp(&b->rg[t][i], &was.rg[t][i], sizeof(song_rg_t)), "an entry round trip");
        }
        HX_ASSERT(song_hid_mask(b) == 0, "a loaded link counted a row");
        /* v2 (per-track regions only) never shipped: no song */
        song_load_blob(I2, "{\"v\":38,\"sgv\":2,\"sgr\":\"1:0:16:0:1:3\"}");
        HX_ASSERT(!song_has_regions(&I2->song) && I2->song.sr_n == 0, "a v2 song loaded");
        /* ...the version alone decides: v3-shaped content under sgv 2 loads nothing */
        song_load_blob(I2, "{\"v\":38,\"sgv\":2,\"sgr\":\"1:0:16:0:1:255:1:7\",\"sgw\":\"7:0:16:0\"}");
        HX_ASSERT(!song_has_regions(&I2->song) && I2->song.sr_n == 0, "a v2-tagged song loaded");
        /* control: the same entry as v3 loads */
        song_load_blob(I2, "{\"v\":38,\"sgv\":3,\"sgr\":\"1:0:16:0:1:3:0:0\"}");
        HX_ASSERT(I2->song.rg_n[1] == 1 && I2->song.rg[1][0].row == 3, "control: a v3 copy loads");
        /* an entry naming a region that is not there ("sgw" missing): the
         * region is made again from it, never left with no id */
        song_load_blob(I2, "{\"v\":38,\"sgv\":3,\"sgr\":\"1:0:16:0:1:255:1:7\"}");
        HX_ASSERT(I2->song.rg_n[1] == 1 && I2->song.rg[1][0].id == 7 && SONG_RG_SLOT(&I2->song.rg[1][0]) == 0
                  && I2->song.sr_n == 1 && I2->song.sr[0].id == 7 && I2->song.sr[0].len == 16
                  && !(I2->song.sr[0].flags & SONG_SR_UNIQUE) && I2->song.sr[0].tracks == 0x02,
                  "an orphan link was not given its region back");
        /* ...and where its region cannot be made again (it would cross one
         * there): the entry goes, never kept with no id */
        song_load_blob(I2, "{\"v\":38,\"sgv\":3,\"sgr\":\"1:0:16:0:1:255:1:7;2:8:16:0:1:255:1:9\",\"sgw\":\"7:0:16:0\"}");
        HX_ASSERT(I2->song.rg_n[1] == 1 && I2->song.rg[1][0].id == 7 && I2->song.rg_n[2] == 0 && I2->song.sr_n == 1,
                  "an entry whose region cannot be made again was kept");
        song_load_blob(I, keep);                       /* the song again, for what follows */
        HX_ASSERT(s->sr_n == was.sr_n, "control: reloaded");
    }

    /* ---- the per-track verbs on a link ---- */
    {
        char v[64];
        /* a range clear across a link splits it into two links: no row, no job */
        hx_set_param(h, "song_clr", "4 70 80");
        HX_ASSERT(jobs(I) == 0 && song_hid_mask(s) == 0, "splitting a link made a copy");
        const int i = rg_at(I, 4, 80);
        HX_ASSERT(i >= 0 && SONG_RG_LINKED(&s->rg[4][i]) && s->rg[4][i].off == 16 && s->rg[4][i].len == 48,
                  "the right half links on, its phase carried");
        HX_ASSERT(s->rg[4][i].id == 0 && s->rg[4][rg_at(I, 4, 64)].id == 0, "a split link left its region");
        HX_ASSERT(!((s->sr[sr_at(I, 64)].tracks >> 4) & 1u), "the region still counts track 4");
        /* Unroll, play-once and Flatten would copy or write it: refused */
        snprintf(v, sizeof v, "4 %d", i);
        { const uint32_t seq = s->job_seq; hx_set_param(h, "song_unroll", v);
          HX_ASSERT(s->job_err == SONG_JOB_LINKED && s->job_seq != seq && jobs(I) == 0, "Unroll of a link"); }
        snprintf(v, sizeof v, "4 %d 0", i);
        hx_set_param(h, "song_rgloop", v);
        HX_ASSERT(s->rg[4][i].loop == 1 && s->job_err == SONG_JOB_LINKED, "a link made play-once");
        hx_set_param(h, "song_flatten", "4");
        HX_ASSERT(s->job_err == SONG_JOB_LINKED && jobs(I) == 0, "Flatten of a linked track");
        /* a copy of a link is another link */
        const int n4 = s->rg_n[4];
        hx_set_param(h, "song_copy", "4 80 96 600 0");
        HX_ASSERT(jobs(I) == 0 && s->rg_n[4] == n4 + 1, "a copied link queued a job");
        { const int j = rg_at(I, 4, 600);
          HX_ASSERT(j >= 0 && SONG_RG_SLOT(&s->rg[4][j]) == 0 && s->rg[4][j].len == 16 && s->rg[4][j].off == 16
                    && s->rg[4][j].row == SONG_RG_NONE, "the copied link"); }
        /* a move and a delete need no row */
        snprintf(v, sizeof v, "4 %d 700", rg_at(I, 4, 600));
        hx_set_param(h, "song_rgmv", v);
        HX_ASSERT(rg_at(I, 4, 700) >= 0 && rg_at(I, 4, 600) < 0, "a link did not move");
        snprintf(v, sizeof v, "4 %d", rg_at(I, 4, 700));
        hx_set_param(h, "song_rgdel", v);
        HX_ASSERT(rg_at(I, 4, 700) < 0 && s->rg_n[4] == n4, "a link was not deleted");
        HX_ASSERT(song_hid_mask(s) == 0, "a link's edits touched a row");
        /* a region whose last entry goes, goes */
        const int nsr = s->sr_n;
        snprintf(v, sizeof v, "2 %d", rg_at(I, 2, 40));
        hx_set_param(h, "song_rgdel", v);
        HX_ASSERT(s->sr_n == nsr - 1 && sr_at(I, 40) < 0, "an empty region stayed");
    }

    /* ---- copies beside links: as before ---- */
    {
        song_put(h, 5, 0, 900, 0, 1);                  /* empty: refused */
        song_note(h, 5, 0, 0, 70);
        song_put(h, 5, 0, 900, 0, 1);
        HX_ASSERT(s->rg_n[5] == 1 && !SONG_RG_LINKED(&s->rg[5][0]) && s->rg[5][0].id == 0, "a copy");
        const int row = s->rg[5][0].row;
        HX_ASSERT(song_hid_mask(s) == (1ull << row), "the hidden rows are the copy's alone");
        HX_ASSERT(I->tracks[5].clips[CLIP_HID0 + row].note_count == 1, "the copy holds the notes");
        /* a link over the copy's step on its track replaces it and lets its row go */
        link1(h, 900, 5, 0);
        hx_set_param(h, "song_link_done", "");
        hx_set_param(h, "song_undo_drop", "");          /* (an undo step keeps the rows it names) */
        HX_ASSERT(s->rg_n[5] == 1 && SONG_RG_LINKED(&s->rg[5][0]) && song_hid_mask(s) == 0, "the copy's row was kept");
        HX_ASSERT(I->tracks[5].clips[CLIP_HID0 + row].note_count == 0, "the copy's row was not let go");
        /* a link and a copy on one track, the copy split by a range clear: its job */
        song_put(h, 5, 0, 1000, 32, 1);
        hx_set_param(h, "song_clr", "5 1008 1012");
        for (int k = 0; k < 64 && jobs(I); k++) hx_render(h, 1);
        HX_ASSERT(s->rg_n[5] == 3 && __builtin_popcountll(song_track_rows(s, 5)) == 2, "a copy's split");
    }

    /* ---- a link arriving while a Flatten waits: the Flatten refuses, the link stays ---- */
    {
        song_note(h, 6, 0, 0, 71);
        song_put(h, 6, 0, 1200, 16, 1);
        HX_ASSERT(s->rg_n[6] == 1 && !SONG_RG_LINKED(&s->rg[6][0]), "setup: a copy on track 6");
        hx_set_param(h, "song_flatten", "6");
        HX_ASSERT(jobs(I) == 1, "setup: the Flatten is queued");
        link1(h, 1300, 6, 0);                          /* before the Flatten has run a block */
        for (int k = 0; k < 4000 && (jobs(I) || s->fl.busy); k++) hx_render(h, 1);
        HX_ASSERT(s->job_err == SONG_JOB_LINKED, "a Flatten walked a link");
        const int i = rg_at(I, 6, 1300);
        HX_ASSERT(s->rg_n[6] == 2 && i >= 0 && SONG_RG_LINKED(&s->rg[6][i]), "the Flatten swallowed the link");
    }

    /* ---- capacity: a full track, then a full table, refuse whole ---- */
    {
        hx_set_param(h, "song_clear", "");
        song_note(h, 3, 0, 0, 66);
        hx_set_param(h, "t2_c0_length", "16");          /* every region one bar */
        int made = 0;
        for (int k = 0; k < SONG_ROWS; k++) { link1(h, 16 * k, 1, 0); made += s->job_err == SONG_JOB_OK; }
        HX_ASSERT(made == SONG_ROWS && s->rg_n[1] == SONG_ROWS && s->sr_n == SONG_ROWS, "control: a track's worth");
        { const uint32_t seq = s->job_seq; link1(h, 16 * SONG_ROWS, 1, 0);
          HX_ASSERT(s->job_err == SONG_JOB_ROWS && s->job_seq != seq && s->sr_n == SONG_ROWS && s->rg_n[1] == SONG_ROWS,
                    "a full track was not refused whole"); }
        for (int k = SONG_ROWS; k < SONG_SR_MAX; k++) link1(h, 16 * k, 2, 0);
        HX_ASSERT(s->sr_n == SONG_SR_MAX, "control: the table filled");
        link1(h, 16 * SONG_SR_MAX, 3, 0);
        HX_ASSERT(s->job_err == SONG_JOB_REGIONS && s->sr_n == SONG_SR_MAX && s->rg_n[3] == 0, "a full table was not refused");
        /* ...a track added to a region already there still fits */
        link1(h, 0, 3, 0);
        HX_ASSERT(s->job_err == SONG_JOB_OK && s->rg_n[3] == 1, "a full table refused a track into an existing region");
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
        HX_ASSERT(s->sr_n == 1 && s->sr[0].len == 32, "Play or the loop ended the region's growth");
        hx_set_param(h, "song_link_done", "");
        link1(h, 0, 4, 0);                             /* control: done ends it */
        HX_ASSERT(s->sr[0].len == 32, "control: a done region grew");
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
        { const int k = sr_at(I, 2000); HX_ASSERT(k >= 0 && (int)s->sr[k].len == v[6 * NUM_CLIPS + 1], "song_cs and the region disagree"); }
        link1(h, 2100, 0, 0);
        hx_set_param(h, "song_link_done", "");
        { const int k = sr_at(I, 2100); HX_ASSERT(k >= 0 && (int)s->sr[k].len == v[0], "song_cs and the drum region disagree"); }
    }

    hx_destroy(h);
    printf("PASS: song-wide linked regions: create, grow, clamp, scene, refuse, readback, v3 round trip, per-track verbs\n");
    return 0;
}
