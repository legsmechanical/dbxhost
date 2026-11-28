/* tests/test_song_edit.c — editing song-wide regions as the song screen does:
 * song_len resizes the region covering a step (every entry takes the new
 * length, a link loops to fill it; lengthening stops at the next region and
 * the song's end and clears what a track held in the new part; shortening
 * under the playhead lets the track go); a region deleted with the gap left
 * (song_clr over its span) or closed (song_rm: everything after moves left,
 * the loop with it); and an insert inside a region (song_ins) splitting it
 * into two linked halves with the gap between. */
#include "song_test_util.h"

static void link1(hx_t *h, int start, int t, int c) {
    char v[48];
    snprintf(v, sizeof v, "%d %d %d", start, t, c);
    hx_set_param(h, "song_link", v);
    hx_set_param(h, "song_link_done", "");
}
static int sr_at(seq8_instance_t *I, uint32_t start) {
    for (int k = 0; k < I->song.sr_n; k++) if (I->song.sr[k].start == start) return k;
    return -1;
}
static int rg_at(seq8_instance_t *I, int t, uint32_t start) {
    for (int i = 0; i < I->song.rg_n[t]; i++) if (I->song.rg[t][i].start == start) return i;
    return -1;
}
static void expect_sr(seq8_instance_t *I, uint32_t start, uint32_t len, uint8_t tracks, const char *what) {
    char m[200];
    const int k = sr_at(I, start);
    snprintf(m, sizeof m, "%s: region at %u: %s len %u tracks %02x (want len %u tracks %02x)", what, start,
             k >= 0 ? "found" : "MISSING", k >= 0 ? I->song.sr[k].len : 0, k >= 0 ? I->song.sr[k].tracks : 0, len, tracks);
    HX_ASSERT(k >= 0 && I->song.sr[k].len == len && I->song.sr[k].tracks == tracks, m);
}
/* track t's entry at start: a looping link to slot c, len long */
static void expect_link(seq8_instance_t *I, int t, uint32_t start, uint32_t len, int c, uint32_t off, const char *what) {
    char m[200];
    const int i = rg_at(I, t, start);
    const song_rg_t *r = i >= 0 ? &I->song.rg[t][i] : NULL;
    snprintf(m, sizeof m, "%s: track %d at %u: %s len %u lnk %d off %u loop %d id %d", what, t, start,
             r ? "found" : "MISSING", r ? r->len : 0, r ? r->lnk : -1, r ? r->off : 0, r ? r->loop : -1, r ? r->id : -1);
    HX_ASSERT(r && r->len == len && SONG_RG_LINKED(r) && SONG_RG_SLOT(r) == c && r->loop == 1 && r->off == off
              && r->id == I->song.sr[sr_at(I, start)].id, m);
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
    song_t *s = &I->song;

    song_note(h, 1, 0, 0, 60);
    song_note(h, 2, 0, 0, 62);
    song_note(h, 1, 1, 0, 64);

    /* A [0,16) tracks 1, 2 · B [32,48) track 1 */
    hx_set_param(h, "song_link_row", "0 0"); hx_set_param(h, "song_link_done", "");
    link1(h, 32, 1, 1);
    expect_sr(I, 0, 16, 0x06, "setup A");
    expect_sr(I, 32, 16, 0x02, "setup B");

    /* ---- lengthen: every entry takes it, still a looping link ---- */
    {
        const uint32_t rev = s->rev;
        I->state_dirty = 0;
        len_key(h, 4, 24);                                  /* any step inside A names it */
        expect_sr(I, 0, 24, 0x06, "lengthened");
        expect_link(I, 1, 0, 24, 0, 0, "track 1 loops to fill");
        expect_link(I, 2, 0, 24, 0, 0, "track 2 loops to fill");
        HX_ASSERT(s->rev != rev && I->state_dirty, "a resize is not an edit the UI or the save sees");
    }
    /* ---- lengthening stops at the next region ---- */
    len_key(h, 0, 64);
    expect_sr(I, 0, 32, 0x06, "clamped to the next region's start");
    expect_link(I, 1, 0, 32, 0, 0, "track 1 clamped");
    expect_sr(I, 32, 16, 0x02, "the next region untouched");
    /* ---- shorten, down to one step ---- */
    len_key(h, 0, 4);
    expect_sr(I, 0, 4, 0x06, "shortened to a beat");
    expect_link(I, 2, 0, 4, 0, 0, "track 2 shortened");
    len_key(h, 32, 1);
    expect_sr(I, 32, 1, 0x02, "one step");
    len_key(h, 32, 0);
    expect_sr(I, 32, 1, 0x02, "a zero length was taken");
    /* ---- a gap, or nothing changing, is a no-op ---- */
    {
        const uint32_t rev = s->rev;
        len_key(h, 20, 8);
        len_key(h, 0, 4);
        HX_ASSERT(s->rev == rev && s->sr_n == 2, "a resize at a gap or to the same length changed the song");
    }
    /* ---- the last region stops at the song's end ---- */
    len_key(h, 32, (int)SONG_MAX_STEPS);
    expect_sr(I, 32, SONG_MAX_STEPS - 32, 0x02, "clamped to the song's end");
    len_key(h, 32, 16);
    /* ---- what a track holds in the new part makes way ---- */
    {
        song_put(h, 2, 0, 8, 4, 1);                         /* a copy of track 2's own, in [8,12) */
        for (int k = 0; k < 400 && s->job_head != s->job_tail; k++) hx_render(h, 1);
        HX_ASSERT(rg_at(I, 2, 8) >= 0 && s->rg[2][rg_at(I, 2, 8)].id == 0, "setup: a free copy after A on track 2");
        len_key(h, 0, 16);
        expect_sr(I, 0, 16, 0x06, "lengthened over the copy");
        HX_ASSERT(s->rg_n[2] == 1 && rg_at(I, 2, 8) < 0, "the copy in the new part stayed: overlap");
        expect_link(I, 2, 0, 16, 0, 0, "track 2 over the copy");
    }

    /* ---- shortening under the playhead lets the track go ---- */
    {
        song_play_from(h, 0);
        song_run_to(h, song_now(h) + 10 * TICKS_PER_STEP);
        HX_ASSERT(s->cur[1] != SONG_RG_NONE, "control: track 1 plays A");
        len_key(h, 0, 8);
        HX_ASSERT(s->cur[1] == SONG_RG_NONE && s->cur[2] == SONG_RG_NONE, "a region cut before the playhead kept playing");
        hx_set_param(h, "song_play", "0");
        hx_set_param(h, "transport", "stop");
        song_flush(h);
        len_key(h, 0, 16);
    }

    /* ---- delete, leaving the gap: song_clr over its span ---- */
    hx_set_param(h, "song_loop", "32 48");
    hx_set_param(h, "song_clr", "-1 0 16");
    HX_ASSERT(s->sr_n == 1 && sr_at(I, 0) < 0 && s->rg_n[2] == 0, "the region did not go");
    expect_sr(I, 32, 16, 0x02, "the later region stayed where it was");
    HX_ASSERT(s->loop_a == 32 && s->loop_b == 48, "the loop moved with no ripple");
    /* ---- delete, closing the gap: song_rm pulls the rest left, the loop too ---- */
    hx_set_param(h, "song_link_row", "0 0"); hx_set_param(h, "song_link_done", "");
    link1(h, 64, 1, 0);
    hx_set_param(h, "song_rm", "-1 0 16");
    HX_ASSERT(s->sr_n == 2 && sr_at(I, 0) < 0, "the region did not go");
    expect_sr(I, 16, 16, 0x02, "pulled left by its length");
    expect_sr(I, 48, 16, 0x02, "the one after pulled left too");
    HX_ASSERT(s->loop_a == 16 && s->loop_b == 32, "the loop did not move with the ripple");
    expect_link(I, 1, 16, 16, 1, 0, "its entry moved with it");

    /* ---- insert inside a region: split, both halves linked, the gap between ---- */
    hx_set_param(h, "song_ins", "-1 20 8");
    expect_sr(I, 16, 4, 0x02, "the first half");
    expect_sr(I, 28, 12, 0x02, "the second half, after the gap");
    expect_link(I, 1, 16, 4, 1, 0, "the first half links its clip");
    expect_link(I, 1, 28, 12, 1, 4, "the second half links its clip, its phase carried on");
    expect_sr(I, 56, 16, 0x02, "the region after moved by the insert");
    HX_ASSERT(s->loop_a == 16 && s->loop_b == 40, "the loop end did not move with the insert");
    /* insert at a region's start: the region moves whole */
    hx_set_param(h, "song_ins", "-1 56 16");
    expect_sr(I, 72, 16, 0x02, "moved whole, not split");
    HX_ASSERT(s->sr_n == 3, "an insert at a start split something");

    hx_destroy(h);
    printf("PASS: song edits: resize, delete with and without the gap, insert inside a region\n");
    return 0;
}
