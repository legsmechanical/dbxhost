/* tests/test_song_regions.c — the song's store, built as the Song screen
 * builds it: Make unique copies a Session clip (and the two never meet
 * again); a unique region pasted (or moved) into the middle of another takes
 * a row of its own and the split leaves it alone; a song-wide clear across a
 * region cuts or splits it, the second part keeping its phase (a link) or
 * taking a copy of its own (a unique region); bars inserted and removed move
 * the song's own data with them; edits mark the project dirty; and the store
 * round-trips (a load drops what overlaps). */
#include "song_test_util.h"

static int rg_n(hx_t *h, int t) {
    static song_rb_entry_t l[SONG_RB_MAX];
    return song_entries(h, t, l);
}
/* track t's entry i, read back */
static song_rb_entry_t rg(hx_t *h, int t, int i) {
    static song_rb_entry_t l[SONG_RB_MAX];
    const int n = song_entries(h, t, l);
    HX_ASSERT(i >= 0 && i < n, "no such entry");
    return l[i];
}
static int s8_has_note(seq8_instance_t *I, int t, int c, int pitch) {
    const clip_t *cl = &I->tracks[t].clips[c];
    for (int i = 0; i < cl->note_count; i++) if (cl->notes[i].active && cl->notes[i].pitch == pitch) return 1;
    return 0;
}
static void expect_rg(hx_t *h, int t, int i, uint32_t start, uint32_t len, uint32_t off, int loop, const char *what) {
    static song_rb_entry_t l[SONG_RB_MAX];
    char m[200];
    const int n = song_entries(h, t, l);
    if (i >= n) { snprintf(m, sizeof m, "%s: no region %d (%d)", what, i, n); HX_ASSERT(0, m); }
    const song_rb_entry_t *r = &l[i];
    snprintf(m, sizeof m, "%s: region %d is %u+%u off %u loop %d, want %u+%u off %u loop %d", what, i,
             r->start, r->len, r->off, r->loop, start, len, off, loop);
    HX_ASSERT(r->start == start && r->len == len && r->off == off && r->loop == loop, m);
}
static void clear(hx_t *h) { sv_key(h, "song_clear", ""); }
static void lnk(hx_t *h, int start, int t, int c, int len) {
    HX_ASSERT(sv_link_len(h, start, t, c, len) == 0, "setup: the link");
}
static void loop_ab(hx_t *h, unsigned a, unsigned b, const char *what) {
    char m[128];
    const song_dg_t d = song_dg(h);
    snprintf(m, sizeof m, "%s: loop %d %u..%u, want %u..%u", what, d.loop_set, d.loop_a, d.loop_b, a, b);
    HX_ASSERT(d.loop_set && d.loop_a == a && d.loop_b == b, m);
}

int main(void) {
    hx_t *h = hx_create(NULL);
    seq8_instance_t *I = (seq8_instance_t *)h->inst;
    HX_NO_LEAD(h);

    /* ---- nothing written without a song ---- */
    static char before[SONG_BLOB_MAX];
    song_save_blob(I, before);
    HX_ASSERT(!strstr(before, "\"sgr\""), "an empty song wrote a key");

    /* ---- Make unique copies the clip ---- */
    song_note(h, 1, 0, 0, 60);
    song_note(h, 1, 0, 8, 62);
    song_note(h, 2, 0, 0, 40);                             /* tracks 2 and 3 have a clip to link */
    song_note(h, 3, 0, 0, 41);
    I->state_dirty = 0;
    lnk(h, 32, 1, 0, 0);
    HX_ASSERT(rg_n(h, 1) == 1, "the region was not placed");
    expect_rg(h, 1, 0, 32, 16, 0, 1, "no length = the clip's length");
    HX_ASSERT(I->state_dirty, "a link did not mark the project dirty");
    I->state_dirty = 0;
    HX_ASSERT(sv_unique(h, 32) == 0 && rg(h, 1, 0).slot < 0, "made unique: a copy");
    expect_rg(h, 1, 0, 32, 16, 0, 1, "the copy where the link was");
    HX_ASSERT(I->state_dirty, "Make unique did not mark the project dirty");
    {
        const int c = CLIP_HID0 + rg(h, 1, 0).row;
        HX_ASSERT(I->tracks[1].clips[c].note_count == 2, "the notes were not copied");
        song_note(h, 1, 0, 4, 64);                        /* the Session clip changes... */
        HX_ASSERT(I->tracks[1].clips[c].note_count == 2, "a Session edit reached the song");
        song_note(h, 1, c, 2, 65);                        /* ...and the region's own clip */
        HX_ASSERT(I->tracks[1].clips[0].note_count == 3, "a song edit reached the Session clip");
    }

    /* ---- a unique region pasted into the middle of a longer one: the split
     * must not take the pasted region's row ---- */
    clear(h);
    song_note(h, 1, 1, 4, 66);                            /* clip 1 differs from clip 0 */
    lnk(h, 0, 1, 0, 64);
    HX_ASSERT(sv_unique(h, 0) == 0, "setup: [0,64) unique");
    lnk(h, 100, 1, 1, 16);
    HX_ASSERT(sv_unique(h, 100) == 0, "setup: [100,116) unique");
    HX_ASSERT(sv_paste(h, 100, 16, 0, 0) == 0, "the paste into the middle");
    HX_ASSERT(rg_n(h, 1) == 4, "the paste in the middle");
    {
        const int rl = rg(h, 1, 0).row, rm = rg(h, 1, 1).row, rr = rg(h, 1, 2).row;
        expect_rg(h, 1, 1, 16, 16, 0, 1, "the pasted region");
        HX_ASSERT(rl != rm && rm != rr && rl != rr && rm != rg(h, 1, 3).row, "two regions share a row");
        HX_ASSERT(s8_has_note(I, 1, CLIP_HID0 + rm, 66), "the pasted region lost its own content");
        HX_ASSERT(!s8_has_note(I, 1, CLIP_HID0 + rr, 66), "the split took the pasted clip's content");
    }
    /* moving a region (a cut paste) into the middle of another: same trap */
    {
        const int moved_row = rg(h, 1, 3).row;
        HX_ASSERT(rg(h, 1, 3).start == 100, "setup: the source at 100");
        HX_ASSERT(sv_paste(h, 100, 40, 0, 1) == 0, "the move into the middle of the right part");
        int found = -1;
        for (int i = 0; i < rg_n(h, 1); i++) if (rg(h, 1, i).start == 40) found = i;
        HX_ASSERT(found >= 0 && rg(h, 1, found).row == moved_row, "the moved region lost its row");
        for (int i = 0; i < rg_n(h, 1); i++)
            for (int j = i + 1; j < rg_n(h, 1); j++)
                HX_ASSERT(rg(h, 1, i).row != rg(h, 1, j).row, "a move left two regions on one row");
        HX_ASSERT(s8_has_note(I, 1, CLIP_HID0 + moved_row, 66), "the moved region lost its content");
    }

    /* ---- clear a range song-wide: a hole splits, then a tail and a head ---- */
    clear(h);
    HX_ASSERT(rg_n(h, 1) == 0, "clearing everything");
    lnk(h, 0, 1, 0, 64);                                  /* 0..64, a link */
    HX_ASSERT(sv_clr(h, 16, 24) == 0, "a hole in the middle");
    HX_ASSERT(rg_n(h, 1) == 2, "a split makes two regions");
    expect_rg(h, 1, 0, 0, 16, 0, 1, "left half");
    expect_rg(h, 1, 1, 24, 40, 24, 1, "right half starts 24 steps into the content");
    HX_ASSERT(rg(h, 1, 1).slot == 0 && rg(h, 1, 1).id != rg(h, 1, 0).id, "the right half: a link in a region of its own");
    HX_ASSERT(sv_clr(h, 8, 30) == 0, "tail of one, head of the other");
    expect_rg(h, 1, 0, 0, 8, 0, 1, "tail cut");
    expect_rg(h, 1, 1, 30, 34, 30, 1, "head cut moves the offset");
    /* ...a unique region: the right half a copy of its own */
    clear(h);
    lnk(h, 0, 1, 0, 64);
    HX_ASSERT(sv_unique(h, 0) == 0, "setup: unique");
    {
        const int row0 = rg(h, 1, 0).row;
        const int n0 = I->tracks[1].clips[CLIP_HID0 + row0].note_count;
        HX_ASSERT(sv_clr(h, 16, 24) == 0, "a hole in a unique region");
        HX_ASSERT(rg_n(h, 1) == 2, "a split makes two regions");
        expect_rg(h, 1, 0, 0, 16, 0, 1, "unique: left half");
        expect_rg(h, 1, 1, 24, 40, 0, 1, "unique: the right half, its own copy from its start");
        HX_ASSERT(rg(h, 1, 1).row != rg(h, 1, 0).row, "the right half shares the left's row");
        HX_ASSERT(n0 > 0 && I->tracks[1].clips[CLIP_HID0 + rg(h, 1, 1).row].note_count > 0, "the right half has no content");
    }

    /* ---- insert / remove bars song-wide: the song's own data moves with them ---- */
    clear(h);
    lnk(h, 0, 2, 0, 16);
    lnk(h, 32, 2, 0, 16);
    lnk(h, 32, 3, 0, 0);                                  /* [32,48): tracks 2 and 3 */
    hx_set_param(h, "song_rec", "1");                     /* a mute on track 2 recorded at step 40 */
    song_play_from(h, 32);
    song_run_to(h, song_now(h) + 8 * TICKS_PER_STEP + 3);
    hx_set_param(h, "t2_mute", "1");
    hx_set_param(h, "transport", "stop");
    song_flush(h);
    hx_set_param(h, "song_rec", "0");
    hx_set_param(h, "t2_mute", "0");
    HX_ASSERT(song_rb_ms(h).n == 1 && I->song.ms[0].step == 40, "setup: the mute recorded at step 40");   /* internal: no read-back of a recorded event's step */
    hx_set_param(h, "song_loop", "32 48");
    HX_ASSERT(sv_ins(h, 8, 16) == 0, "an insert inside a region");   /* it splits, the rest moves on */
    HX_ASSERT(rg_n(h, 2) == 3, "an insert inside a region splits it");
    expect_rg(h, 2, 0, 0, 8, 0, 1, "before the insert");
    expect_rg(h, 2, 1, 24, 8, 8, 1, "the rest of it, moved");
    HX_ASSERT(rg(h, 3, 0).start == 48, "every track moved");
    HX_ASSERT(song_rb_ms(h).n == 1 && I->song.ms[0].step == 56, "a recorded mute did not move with the bars");   /* internal: no read-back of a recorded event's step */
    loop_ab(h, 48, 64, "the loop range did not move");
    HX_ASSERT(sv_rm(h, 48, 16) == 0, "a remove");         /* removes track 3's region, events inside go */
    HX_ASSERT(rg_n(h, 3) == 0, "a removed range kept its region");
    HX_ASSERT(song_rb_ms(h).n == 0, "an event inside a removed range survived");
    hx_set_param(h, "song_loop_clear", "");

    /* ---- review fixes (2026-11-24) ---- */
    /* insert inside a region, with a region inside the inserted span */
    clear(h);
    lnk(h, 0, 1, 0, 32);
    lnk(h, 32, 1, 0, 16);
    HX_ASSERT(sv_ins(h, 16, 64) == 0, "the insert");
    HX_ASSERT(rg_n(h, 1) == 3, "insert inside a region");
    expect_rg(h, 1, 0, 0, 16, 0, 1, "insert: the left half");
    expect_rg(h, 1, 1, 80, 16, 16, 1, "insert: the right half moved once");
    expect_rg(h, 1, 2, 96, 16, 0, 1, "insert: the next region moved once");
    /* removing bars moves the loop range with them, clamped into the gap */
    hx_set_param(h, "song_loop", "40 100");
    HX_ASSERT(sv_rm(h, 32, 32) == 0, "the remove");
    loop_ab(h, 32, 68, "remove: loop 40..100 -> 32..68");
    hx_set_param(h, "song_loop", "20 100");
    HX_ASSERT(sv_rm(h, 16, 32) == 0, "the remove");
    loop_ab(h, 16, 68, "remove: loop 20..100 -> 16..68");
    hx_set_param(h, "song_loop_clear", "");

    /* ---- round trip: a unique region, a link with an offset, the loop range ---- */
    clear(h);
    song_note(h, 4, 2, 0, 50);
    song_note(h, 6, 2, 0, 52);
    HX_ASSERT(sv_link_row(h, 64, 2) == 0 && sv_len(h, 64, 32) == 0, "setup: [64,96) tracks 4 and 6");
    HX_ASSERT(sv_split(h, 72) == 0, "setup: split at 72");             /* [72,96) links 8 steps in */
    HX_ASSERT(sv_unique(h, 64) == 0, "setup: [64,72) unique");
    hx_set_param(h, "song_loop", "64 80");
    {
        static song_rb_entry_t was[SONG_TRACKS][SONG_RB_MAX];
        static song_rb_region_t was_sr[SONG_RB_MAX];
        int was_n[SONG_TRACKS];
        for (int t = 0; t < SONG_TRACKS; t++) was_n[t] = song_entries(h, t, was[t]);
        const int was_srn = song_regions(h, was_sr);
        HX_ASSERT(was_n[6] == 2 && was[6][0].slot < 0 && was[6][1].slot == 2 && was[6][1].off == 8, "setup: a copy, then a link 8 steps in");
        const int row6 = was[6][0].row;
        const int nc6 = I->tracks[6].clips[CLIP_HID0 + row6].note_count;
        HX_ASSERT(nc6 > 0, "setup: the copy holds notes");
        song_save_blob(I, song_blob);
        HX_ASSERT(strstr(song_blob, "\"sgv\":3") && strstr(song_blob, "\"sgr\""), "the song was not written");
        static char keep[SONG_BLOB_MAX];
        strcpy(keep, song_blob);
        hx_destroy(h);
        h = hx_create(NULL);
        I = (seq8_instance_t *)h->inst;
        HX_NO_LEAD(h);
        song_load_blob(I, keep);
        for (int t = 0; t < SONG_TRACKS; t++) {
            static song_rb_entry_t e[SONG_RB_MAX];
            HX_ASSERT(song_entries(h, t, e) == was_n[t], "regions came back");
            for (int i = 0; i < was_n[t]; i++)
                HX_ASSERT(e[i].start == was[t][i].start && e[i].len == was[t][i].len && e[i].off == was[t][i].off
                          && e[i].loop == was[t][i].loop && e[i].row == was[t][i].row && e[i].slot == was[t][i].slot
                          && e[i].id == was[t][i].id, "an entry round trip");
        }
        {
            static song_rb_region_t b[SONG_RB_MAX];
            HX_ASSERT(song_regions(h, b) == was_srn, "the song-wide regions came back");
            for (int k = 0; k < was_srn; k++)
                HX_ASSERT(b[k].id == was_sr[k].id && b[k].start == was_sr[k].start && b[k].len == was_sr[k].len
                          && b[k].flags == was_sr[k].flags && b[k].tracks == was_sr[k].tracks, "a region round trip");
        }
        HX_ASSERT(I->tracks[6].clips[CLIP_HID0 + row6].note_count == nc6, "the region's clip came back");
        loop_ab(h, 64, 80, "the loop range came back");
    }

    /* ---- a load drops overlap and a doubled row ---- */
    song_load_blob(I, "{\"v\":38,\"sgv\":3,\"sgr\":\"0:0:32:0:1:1:0:1;0:40:8:0:1:2:0:3\",\"sgw\":\"1:0:32:1;3:40:8:1\"}");
    HX_ASSERT(rg_n(h, 0) == 2, "control: two regions load");
    song_load_blob(I, "{\"v\":38,\"sgv\":3,\"sgr\":\"0:0:32:0:1:1:0:1;0:16:16:0:1:2:0:2;0:40:8:0:1:1:0:3\","
                      "\"sgw\":\"1:0:32:1;2:16:16:1;3:40:8:1\"}");
    HX_ASSERT(rg_n(h, 0) == 1, "an overlapping or doubled region loaded");
    { song_rb_region_t l[SONG_RB_MAX]; HX_ASSERT(song_regions(h, l) == 1, "a region with no entry left loaded"); }

    /* ---- the file is v38 only while there is song data ---- */
    {
        song_load_blob(I, "{\"v\":37}");
        song_save_blob(I, song_blob);
        HX_ASSERT(!strncmp(song_blob, "{\"v\":37,", 8), "no song: v37");
        lnk(h, 0, 1, 0, 16);
        song_save_blob(I, song_blob);
        HX_ASSERT(!strncmp(song_blob, "{\"v\":38,", 8), "a region: v38");
        clear(h);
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
        song_note(h, 1, 0, 0, 60);
        song_save_blob(I, again);                           /* (the clip is part of the project) */
        lnk(h, 0, 1, 0, 16);
        clear(h);
        const int nb = song_save_blob(I, song_blob);
        HX_ASSERT(!memcmp(again, song_blob, (size_t)nb) && strlen(again) == (size_t)nb, "clear song left bytes behind");
        (void)na;
    }

    hx_destroy(h);
    printf("PASS: song regions: store, song-wide edits, round trip\n");
    return 0;
}
