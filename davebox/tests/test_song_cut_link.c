/* tests/test_song_cut_link.c — a Session cut takes the song's links with it.
 *
 * A clip cut to another slot of its OWN track (clip_cut, drum_clip_cut, and
 * every track of row_cut): each region that linked the clip now links where
 * it went, so the song plays what it played. Links already on the
 * destination stay. Undo puts back only the links the cut moved, Redo moves
 * them again; any later undo step lets the record go. A cut to another track
 * leaves the links (the UI asks first). */
#include "song_test_util.h"

static void link1(hx_t *h, int start, int t, int c) {
    char v[48];
    snprintf(v, sizeof v, "%d %d %d", start, t, c);
    hx_set_param(h, "song_link", v);
    hx_set_param(h, "song_link_done", "");
}
/* the Session slot track t's entry in the region starting at `start` links, -1 none */
static int lnk_at(seq8_instance_t *I, int t, uint32_t start) {
    for (int i = 0; i < I->song.rg_n[t]; i++)
        if (I->song.rg[t][i].start == start) return (int)I->song.rg[t][i].lnk - 1;
    return -1;
}
static int sr_lnk_at(seq8_instance_t *I, int t, uint32_t start) {
    for (int k = 0; k < I->song.sr_n; k++)
        if (I->song.sr[k].start == start) return (int)I->song.sr[k].lnk[t] - 1;
    return -1;
}

int main(void) {
    hx_t *h = hx_create(NULL);
    seq8_instance_t *I = (seq8_instance_t *)h->inst;
    HX_NO_LEAD(h);
    /* track 1: clip 0 = 60, clip 1 = 64, clip 2 = 67 (1 bar each).
     * R1 [0,16) and R3 [32,48) link clip 0; R2 [16,32) links clip 1. */
    song_note(h, 1, 0, 0, 60);
    song_note(h, 1, 1, 0, 64);
    song_note(h, 1, 2, 0, 67);
    link1(h, 0, 1, 0);
    link1(h, 16, 1, 1);
    link1(h, 32, 1, 0);
    HX_ASSERT(lnk_at(I, 1, 0) == 0 && lnk_at(I, 1, 16) == 1 && lnk_at(I, 1, 32) == 0, "setup");
    const uint32_t rev0 = I->song.rev;

    /* ---- a cut on its own track: the links follow ---- */
    hx_set_param(h, "clip_cut", "1 0 1 5");
    HX_ASSERT(lnk_at(I, 1, 0) == 5 && lnk_at(I, 1, 32) == 5 && lnk_at(I, 1, 16) == 1,
              "the links to clip 0 did not follow it to 5");
    HX_ASSERT(sr_lnk_at(I, 1, 0) == 5 && I->song.rev != rev0, "the region table / mirror did not hear of it");

    /* ...the song plays what it played */
    song_cap_reset(h);
    song_play_from(h, 0);
    {
        const uint32_t t0 = song_now(h);
        song_run_to(h, t0 + 48 * TICKS_PER_STEP - 1);
        const song_on_t w[] = {{t0, 60}, {t0 + 16 * TICKS_PER_STEP, 64}, {t0 + 32 * TICKS_PER_STEP, 60}};
        song_expect(w, 3, "after the cut the song plays the cut clip where it went");
    }
    hx_set_param(h, "transport", "stop");
    song_flush(h);

    /* ---- Undo: the clips and the links back; Redo: both again ---- */
    hx_set_param(h, "undo_restore", "1");
    HX_ASSERT(lnk_at(I, 1, 0) == 0 && lnk_at(I, 1, 32) == 0, "Undo left the links on 5");
    hx_set_param(h, "redo_restore", "1");
    HX_ASSERT(lnk_at(I, 1, 0) == 5 && lnk_at(I, 1, 32) == 5, "Redo did not move them again");
    hx_set_param(h, "undo_restore", "1");
    HX_ASSERT(lnk_at(I, 1, 0) == 0, "setup: undone");

    /* ---- onto a clip the song links: those links stay, Undo moves back only its own ---- */
    hx_set_param(h, "clip_cut", "1 0 1 1");
    HX_ASSERT(lnk_at(I, 1, 0) == 1 && lnk_at(I, 1, 32) == 1 && lnk_at(I, 1, 16) == 1, "onto R2's clip");
    hx_set_param(h, "undo_restore", "1");
    HX_ASSERT(lnk_at(I, 1, 0) == 0 && lnk_at(I, 1, 32) == 0 && lnk_at(I, 1, 16) == 1,
              "Undo moved R2's own link too");

    /* ---- a later undo step lets the record go ---- */
    hx_set_param(h, "clip_cut", "1 0 1 6");
    hx_set_param(h, "t1_c2_undo_checkpoint", "1");    /* a new step on another clip */
    hx_set_param(h, "undo_restore", "1");              /* undoes that one only */
    HX_ASSERT(lnk_at(I, 1, 0) == 6, "a later step's Undo moved the cut's links");

    /* ---- to another track: the links stay ---- */
    hx_set_param(h, "clip_cut", "1 6 2 0");
    HX_ASSERT(lnk_at(I, 1, 0) == 6, "a cut to another track moved the links");

    /* ---- row_cut: every track's links follow ---- */
    song_note(h, 3, 4, 0, 70);
    link1(h, 48, 3, 4);
    HX_ASSERT(lnk_at(I, 3, 48) == 4, "setup: track 3 links clip 4 at 48");
    hx_set_param(h, "row_cut", "4 9");
    HX_ASSERT(lnk_at(I, 3, 48) == 9, "row_cut: track 3's link did not follow");
    hx_set_param(h, "undo_restore", "1");
    HX_ASSERT(lnk_at(I, 3, 48) == 4, "row_cut's Undo");

    hx_destroy(h);
    printf("PASS: a Session cut takes the song's links with it\n");
    return 0;
}
