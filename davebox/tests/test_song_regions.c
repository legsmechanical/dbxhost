/* tests/test_song_regions.c — song mode v2's store: placing a Session clip
 * copies it (and the two never meet again), regions never overlap (a placement
 * trims, a range clear trims or splits), bars insert and remove with the
 * song's own data, edits mark the project dirty, and the store round-trips. */
#include "song_test_util.h"

static int rg_n(seq8_instance_t *I, int t) { return I->song.rg_n[t]; }
static int s8_has_note(seq8_instance_t *I, int t, int c, int pitch) {
    const clip_t *cl = &I->tracks[t].clips[c];
    for (int i = 0; i < cl->note_count; i++) if (cl->notes[i].active && cl->notes[i].pitch == pitch) return 1;
    return 0;
}
static const song_rg_t *rg(seq8_instance_t *I, int t, int i) { return &I->song.rg[t][i]; }

static void expect_rg(seq8_instance_t *I, int t, int i, uint32_t start, uint32_t len, uint32_t off,
                      int loop, const char *what) {
    char m[160];
    const song_rg_t *r = rg(I, t, i);
    snprintf(m, sizeof m, "%s: region %d is %u+%u off %u loop %d, want %u+%u off %u loop %d", what, i,
             r->start, r->len, r->off, r->loop, start, len, off, loop);
    HX_ASSERT(i < rg_n(I, t) && r->start == start && r->len == len && r->off == off && r->loop == loop, m);
}

int main(void) {
    hx_t *h = hx_create(NULL);
    seq8_instance_t *I = (seq8_instance_t *)h->inst;
    HX_NO_LEAD(h);

    /* ---- nothing written without a song ---- */
    static char before[SONG_BLOB_MAX];
    const int n0 = song_save_blob(I, before);
    HX_ASSERT(!strstr(before, "\"sgr\""), "an empty song wrote a key");

    /* ---- a placement copies the clip ---- */
    song_note(h, 1, 0, 0, 60);
    song_note(h, 1, 0, 8, 62);
    song_note(h, 2, 0, 0, 40);                             /* tracks 2 and 3 have a clip to place */
    song_note(h, 3, 0, 0, 41);
    song_put(h, 1, 0, 32, 0, 1);
    HX_ASSERT(rg_n(I, 1) == 1, "the region was not placed");
    expect_rg(I, 1, 0, 32, 16, 0, 1, "len 0 = the clip's length");
    {
        const int c = CLIP_HID0 + rg(I, 1, 0)->row;
        HX_ASSERT(I->tracks[1].clips[c].note_count == 2, "the notes were not copied");
        song_note(h, 1, 0, 4, 64);                        /* the Session clip changes... */
        HX_ASSERT(I->tracks[1].clips[c].note_count == 2, "a Session edit reached the song");
        song_note(h, 1, c, 2, 65);                        /* ...and the region's own clip */
        HX_ASSERT(I->tracks[1].clips[0].note_count == 3, "a song edit reached the Session clip");
    }
    HX_ASSERT(I->state_dirty, "a placement did not mark the project dirty");

    /* ---- placing over a region trims what was there ---- */
    song_put(h, 1, 0, 40, 16, 0);                         /* 40..56 over 32..48 */
    HX_ASSERT(rg_n(I, 1) == 2, "the placement over a region");
    expect_rg(I, 1, 0, 32, 8, 0, 1, "the old region keeps its head");
    expect_rg(I, 1, 1, 40, 16, 0, 0, "the new region");

    /* ---- placing in the middle of a longer region: the split must not take
     * the new region's row (it is not in the store yet) ---- */
    hx_set_param(h, "song_clr", "1 0 1000");
    song_note(h, 1, 1, 4, 66);                            /* clip 1 differs from clip 0 */
    song_put(h, 1, 0, 0, 64, 1);
    song_put(h, 1, 1, 16, 16, 1);
    HX_ASSERT(rg_n(I, 1) == 3, "the placement in the middle");
    {
        const int rl = rg(I, 1, 0)->row, rm = rg(I, 1, 1)->row, rr = rg(I, 1, 2)->row;
        HX_ASSERT(rl != rm && rm != rr && rl != rr, "two regions share a row");
        HX_ASSERT(s8_has_note(I, 1, CLIP_HID0 + rm, 66), "the placed region lost its own content");
        HX_ASSERT(!s8_has_note(I, 1, CLIP_HID0 + rr, 66), "the split took the placed clip's content");
    }
    /* moving a region into the middle of another: same trap */
    song_put(h, 1, 1, 100, 8, 1);
    {
        const int moved_row = rg(I, 1, 3)->row;
        hx_set_param(h, "song_rgmv", "1 3 40");           /* into the middle of the right half */
        int found = -1;
        for (int i = 0; i < rg_n(I, 1); i++) if (rg(I, 1, i)->start == 40) found = i;
        HX_ASSERT(found >= 0 && rg(I, 1, found)->row == moved_row, "the moved region lost its row");
        for (int i = 0; i < rg_n(I, 1); i++)
            for (int j = i + 1; j < rg_n(I, 1); j++)
                HX_ASSERT(rg(I, 1, i)->row != rg(I, 1, j)->row, "a move left two regions on one row");
        HX_ASSERT(s8_has_note(I, 1, CLIP_HID0 + moved_row, 66), "the moved region lost its content");
    }

    /* ---- clear a range: tail, head, inside, and a split across ---- */
    hx_set_param(h, "song_clr", "1 0 1000");
    HX_ASSERT(rg_n(I, 1) == 0, "clearing everything");
    song_put(h, 1, 0, 0, 64, 1);                          /* 0..64, looping */
    {
        const int row0 = rg(I, 1, 0)->row;
        hx_set_param(h, "song_clr", "1 16 24");               /* a hole in the middle: split */
        hx_render(h, 4);                                      /* the right half's copy is a job */
        HX_ASSERT(rg_n(I, 1) == 2, "a split makes two regions");
        expect_rg(I, 1, 0, 0, 16, 0, 1, "left half");
        expect_rg(I, 1, 1, 24, 40, 24, 1, "right half starts 24 steps into the content");
        HX_ASSERT(rg(I, 1, 1)->row != row0, "the right half shares the left's row");
        HX_ASSERT(I->tracks[1].clips[CLIP_HID0 + rg(I, 1, 1)->row].note_count
                  == I->tracks[1].clips[CLIP_HID0 + row0].note_count, "the right half has no content");
    }
    hx_set_param(h, "song_clr", "1 8 30");                /* tail of one, head of the other */
    expect_rg(I, 1, 0, 0, 8, 0, 1, "tail cut");
    expect_rg(I, 1, 1, 30, 34, 30, 1, "head cut moves the offset");

    /* ---- move, length, loop, offset ---- */
    hx_set_param(h, "song_rgmv", "1 0 100");
    HX_ASSERT(rg_n(I, 1) == 2 && rg(I, 1, 1)->start == 100, "move keeps the store sorted");
    hx_set_param(h, "song_rglen", "1 0 74");              /* 30+74 runs into 100..108: it makes way */
    expect_rg(I, 1, 0, 30, 74, 30, 1, "longer");
    expect_rg(I, 1, 1, 104, 4, 4, 1, "the one it ran into lost its head");
    hx_set_param(h, "song_rgloop", "1 0 0");
    HX_ASSERT(!rg(I, 1, 0)->loop, "loop off");
    hx_set_param(h, "song_rgoff", "1 0 3");
    HX_ASSERT(rg(I, 1, 0)->off == 3, "offset");
    hx_set_param(h, "song_rgdel", "1 1");
    HX_ASSERT(rg_n(I, 1) == 1, "delete");

    /* ---- insert / remove bars: one track, or the whole song with its data ---- */
    hx_set_param(h, "song_clear", "");
    song_put(h, 2, 0, 0, 16, 1);
    song_put(h, 2, 0, 32, 16, 1);
    song_put(h, 3, 0, 32, 16, 1);
    I->song.ms_n = 1; I->song.ms[0].step = 40; I->song.ms[0].bits = 2 << 2 | 1;
    hx_set_param(h, "song_loop", "32 48");
    hx_set_param(h, "song_ins", "2 16 16");               /* one track only */
    HX_ASSERT(rg(I, 2, 1)->start == 48 && rg(I, 3, 0)->start == 32, "a one-track insert moved another track");
    HX_ASSERT(I->song.ms[0].step == 40 && I->song.loop_a == 32, "a one-track insert moved the song's data");
    hx_set_param(h, "song_ins", "-1 8 16");               /* inside a region: it splits, the rest moves on */
    HX_ASSERT(rg_n(I, 2) == 3, "an insert inside a region splits it");
    expect_rg(I, 2, 0, 0, 8, 0, 1, "before the insert");
    expect_rg(I, 2, 1, 24, 8, 8, 1, "the rest of it, moved");
    HX_ASSERT(rg(I, 3, 0)->start == 48, "every track moved");
    HX_ASSERT(I->song.ms[0].step == 56, "a recorded mute did not move with the bars");
    HX_ASSERT(I->song.loop_a == 48 && I->song.loop_b == 64, "the loop range did not move");
    hx_set_param(h, "song_rm", "-1 48 16");               /* removes track 3's region, events inside go */
    HX_ASSERT(rg_n(I, 3) == 0, "a removed range kept its region");
    HX_ASSERT(I->song.ms_n == 0, "an event inside a removed range survived");

    /* ---- copy a range: overwrite, insert, refused overlap ---- */
    hx_set_param(h, "song_clear", "");
    song_put(h, 2, 0, 0, 32, 1);                         /* 0..32 */
    song_put(h, 3, 0, 8, 8, 0);                          /* 8..16 */
    hx_set_param(h, "song_copy", "-1 4 20 64 0");        /* bars 4..20 of both tracks -> 64 */
    hx_render(h, 40);
    HX_ASSERT(rg_n(I, 2) == 2 && rg_n(I, 3) == 2, "the copies were not made");
    expect_rg(I, 2, 1, 64, 16, 4, 1, "track 2's copy starts 4 steps into the content");
    expect_rg(I, 3, 1, 68, 8, 0, 0, "track 3's copy keeps its place in the range");
    HX_ASSERT(I->tracks[2].clips[CLIP_HID0 + rg(I, 2, 1)->row].note_count
              == I->tracks[2].clips[CLIP_HID0 + rg(I, 2, 0)->row].note_count, "the copy has no content");
    hx_set_param(h, "song_copy", "3 8 16 0 1");          /* insert at 0: everything on track 3 moves */
    hx_render(h, 40);
    HX_ASSERT(rg_n(I, 3) == 3, "the inserted copy");
    expect_rg(I, 3, 0, 0, 8, 0, 0, "the inserted copy is first");
    expect_rg(I, 3, 1, 16, 8, 0, 0, "the original moved right");
    expect_rg(I, 2, 0, 0, 32, 0, 1, "an insert on track 3 moved track 2");
    {
        const uint32_t seq = I->song.job_seq;
        hx_set_param(h, "song_copy", "2 0 32 16 0");     /* overlapping overwrite */
        HX_ASSERT(I->song.job_seq != seq && I->song.job_err == SONG_JOB_ROWS && rg_n(I, 2) == 2,
                  "an overlapping overwrite was not refused");
    }

    /* ---- review fixes (2026-11-24) ---- */
    /* insert inside a region, with a region inside the inserted span */
    hx_set_param(h, "song_clear", "");
    song_put(h, 1, 0, 0, 32, 1);
    song_put(h, 1, 0, 32, 16, 1);
    hx_set_param(h, "song_ins", "1 16 64");
    HX_ASSERT(rg_n(I, 1) == 3, "insert inside a region");
    expect_rg(I, 1, 0, 0, 16, 0, 1, "insert: the left half");
    expect_rg(I, 1, 1, 80, 16, 16, 1, "insert: the right half moved once");
    expect_rg(I, 1, 2, 96, 16, 0, 1, "insert: the next region moved once");
    /* removing bars moves the loop range with them, clamped into the gap */
    hx_set_param(h, "song_loop", "40 100");
    hx_set_param(h, "song_rm", "-1 32 32");
    HX_ASSERT(I->song.loop_set && I->song.loop_a == 32 && I->song.loop_b == 68, "remove: loop 40..100 -> 32..68");
    hx_set_param(h, "song_loop", "20 100");
    hx_set_param(h, "song_rm", "-1 16 32");
    HX_ASSERT(I->song.loop_set && I->song.loop_a == 16 && I->song.loop_b == 68, "remove: loop 20..100 -> 16..68");
    hx_set_param(h, "song_loop_clear", "");
    /* an empty Session clip places nothing */
    {
        const int n = rg_n(I, 1); const uint32_t seq = I->song.job_seq;
        hx_set_param(h, "song_put", "1 9 0 16 1");          /* clip 9 is empty */
        hx_render(h, 24);
        HX_ASSERT(rg_n(I, 1) == n && I->song.job_err == SONG_JOB_EMPTY && I->song.job_seq != seq, "an empty clip was placed");
    }
    /* at the row cap, a remove that would split is refused whole */
    hx_set_param(h, "song_clear", "");
    for (int i = 0; i < SONG_ROWS; i++) {
        song_rg_t *r = &I->song.rg[2][i];
        memset(r, 0, sizeof *r);
        r->start = (uint32_t)i * 16u; r->len = 16; r->row = (uint8_t)i; r->loop = 1;
        hid_row_ensure(I, i);
    }
    I->song.rg_n[2] = SONG_ROWS;
    I->song.rg[2][1].len = 15;                               /* leave room so [16,31) ... */
    I->song.rg[2][0].len = 16;
    {
        const uint32_t seq = I->song.job_seq;
        hx_set_param(h, "song_rm", "2 20 4");                /* inside region 1: a split, no room */
        HX_ASSERT(I->song.job_seq != seq && I->song.job_err == SONG_JOB_ROWS, "a remove with no room was not refused");
        for (int i = 0; i + 1 < rg_n(I, 2); i++)
            HX_ASSERT(song_rg_end(&I->song.rg[2][i]) <= I->song.rg[2][i + 1].start, "a refused remove left an overlap");
        HX_ASSERT(I->song.rg[2][2].start == 32, "a refused remove still moved regions");
    }
    I->song.rg_n[2] = 0;
    /* a copy that does not fit the queue is refused whole */
    hx_set_param(h, "song_clear", "");
    for (int t = 0; t < 8; t++) {
        for (int i = 0; i < 17; i++) {
            song_rg_t *r = &I->song.rg[t][i];
            memset(r, 0, sizeof *r);
            r->start = (uint32_t)i * 16u; r->len = 16; r->row = (uint8_t)i; r->loop = 1;
        }
        I->song.rg_n[t] = 17;
    }
    {
        const uint32_t seq = I->song.job_seq;
        hx_set_param(h, "song_copy", "-1 0 272 400 0");      /* 136 pieces */
        HX_ASSERT(I->song.job_seq != seq && I->song.job_err == SONG_JOB_QUEUE, "an oversized copy was not refused");
        HX_ASSERT((uint8_t)(I->song.job_head - I->song.job_tail) == 0, "a refused copy queued part of itself");
    }
    for (int t = 0; t < 8; t++) I->song.rg_n[t] = 0;

    /* ---- a split's copy is a job: rows let go before it runs ---- */
    hx_set_param(h, "song_clear", "");
    song_put(h, 1, 1, 0, 64, 1);                          /* clip 1 holds note 66 */
    hx_set_param(h, "song_clr", "1 16 24");               /* split: the right half's copy is queued */
    HX_ASSERT(rg_n(I, 1) == 2, "split");
    {
        const int right = rg(I, 1, 1)->row;
        hx_set_param(h, "song_rgdel", "1 0");             /* the LEFT half goes before the copy ran */
        hx_render(h, 4);
        HX_ASSERT(s8_has_note(I, 1, CLIP_HID0 + right, 66), "the right half lost its content when the left went first");
    }
    hx_set_param(h, "song_clear", "");
    song_put(h, 1, 1, 0, 64, 1);
    hx_set_param(h, "song_clr", "1 16 24");
    {
        const int right = rg(I, 1, 1)->row;
        hx_set_param(h, "song_rgdel", "1 1");             /* the RIGHT half goes before its copy ran */
        song_put(h, 1, 0, 100, 16, 1);                    /* a new region may take that row */
        hx_render(h, 8);
        for (int i = 0; i < rg_n(I, 1); i++)
            if (rg(I, 1, i)->start == 100)
                HX_ASSERT(!s8_has_note(I, 1, CLIP_HID0 + rg(I, 1, i)->row, 66) || rg(I, 1, i)->row != right,
                          "a dropped copy wrote into a row a new region took");
    }

    /* ---- a scene: every track with something in that row ---- */
    hx_set_param(h, "song_clear", "");
    song_note(h, 4, 2, 0, 50);
    song_note(h, 6, 2, 0, 52);
    hx_set_param(h, "song_scene", "2 64 32");
    hx_render(h, 40);
    HX_ASSERT(rg_n(I, 4) == 1 && rg_n(I, 6) == 1 && rg_n(I, 1) == 0 && rg_n(I, 5) == 0,
              "a scene placed only the tracks with content");
    expect_rg(I, 6, 0, 64, 32, 0, 1, "a scene region loops for the given length");

    /* ---- a scene's bars set its regions' length ---- */
    hx_set_param(h, "scene_bars_2", "3");
    hx_set_param(h, "song_scene", "2 200 0");
    hx_render(h, 40);
    HX_ASSERT(rg_n(I, 4) == 2 && rg(I, 4, 1)->len == 48 && rg(I, 6, 1)->len == 48, "scene bars did not set the length");
    hx_set_param(h, "song_rgdel", "4 1");
    hx_set_param(h, "song_rgdel", "6 1");

    /* ---- round trip ---- */
    hx_set_param(h, "song_rgoff", "6 0 5");
    hx_set_param(h, "song_rgloop", "4 0 0");
    hx_set_param(h, "song_loop", "64 80");
    song_save_blob(I, song_blob);
    HX_ASSERT(strstr(song_blob, "\"sgv\":3") && strstr(song_blob, "\"sgr\""), "the song was not written");
    {
        static char keep[SONG_BLOB_MAX];
        const int row6 = rg(I, 6, 0)->row;
        strcpy(keep, song_blob);
        hx_destroy(h);
        h = hx_create(NULL);
        I = (seq8_instance_t *)h->inst;
        HX_NO_LEAD(h);
        song_load_blob(I, keep);
        HX_ASSERT(rg_n(I, 4) == 1 && rg_n(I, 6) == 1, "regions came back");
        expect_rg(I, 4, 0, 64, 32, 0, 0, "track 4 round trip");
        expect_rg(I, 6, 0, 64, 32, 5, 1, "track 6 round trip");
        HX_ASSERT(rg(I, 6, 0)->row == row6, "the row came back");
        HX_ASSERT(I->tracks[6].clips[CLIP_HID0 + row6].note_count == 1, "the region's clip came back");
        HX_ASSERT(I->song.loop_set && I->song.loop_a == 64 && I->song.loop_b == 80, "the loop range came back");
        HX_ASSERT(I->song.scene_bars[2] == 3, "a scene's bars came back");
    }

    /* ---- a load drops overlap and a doubled row ---- */
    song_load_blob(I, "{\"v\":38,\"sgv\":3,\"sgr\":\"0:0:32:0:1:1:0:0;0:16:16:0:1:2:0:0;0:40:8:0:1:1:0:0\"}");
    HX_ASSERT(rg_n(I, 0) == 1, "an overlapping or doubled region loaded");

    /* ---- the file is v38 only while there is song data ---- */
    {
        song_load_blob(I, "{\"v\":37}");
        song_save_blob(I, song_blob);
        HX_ASSERT(!strncmp(song_blob, "{\"v\":37,", 8), "no song: v37");
        song_put(h, 1, 0, 0, 16, 1);
        song_save_blob(I, song_blob);
        HX_ASSERT(!strncmp(song_blob, "{\"v\":38,", 8), "a region: v38");
        hx_set_param(h, "song_clear", "");
        hx_set_param(h, "scene_bars_5", "2");
        song_save_blob(I, song_blob);
        HX_ASSERT(!strncmp(song_blob, "{\"v\":38,", 8), "a scene length alone: v38");
        hx_set_param(h, "scene_bars_5", "0");
        song_save_blob(I, song_blob);
        HX_ASSERT(!strncmp(song_blob, "{\"v\":37,", 8), "back to v37");
    }

    /* ---- clear: back to byte-identical ---- */
    hx_destroy(h);
    h = hx_create(NULL);
    I = (seq8_instance_t *)h->inst;
    HX_NO_LEAD(h);
    {
        static char again[SONG_BLOB_MAX];
        const int na = song_save_blob(I, again);
        song_put(h, 1, 0, 0, 16, 1);
        hx_set_param(h, "song_clear", "");
        const int nb = song_save_blob(I, song_blob);
        HX_ASSERT(na == nb && !memcmp(again, song_blob, (size_t)na), "clear song left bytes behind");
        (void)n0;
    }

    hx_destroy(h);
    printf("PASS: song regions: store, verbs, round trip\n");
    return 0;
}
