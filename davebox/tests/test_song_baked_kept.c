/* tests/test_song_baked_kept.c — song_track_baked keeps its answer per track
 * (it is asked per note) until the region tables move (song_t.gen), the
 * track's clip changes or its kind does. This pins the first of the three:
 * a track sitting on a unique region's copy, the region's entry then written
 * BAKED by the store's own writer (gen moves) with the clip unchanged — the
 * next answer is the new one, not the kept one. (No gesture flips it under a
 * clip that stays, today; the cache must not depend on that.) Under the
 * tests song_track_baked also checks every kept answer against the scan, so
 * the check here and that one fail together. */
#include "song_test_util.h"

int main(void) {
    hx_t *h = hx_create(NULL);
    HX_ASSERT(h, "create failed");
    seq8_instance_t *I = (seq8_instance_t *)h->inst;
    song_t *s = &I->song;
    for (int st = 0; st < 16; st += 4) song_note(h, 1, 0, st, 60 + st);
    hx_set_param(h, "song_link", "0 1 0");
    hx_set_param(h, "song_link_done", "");
    hx_set_param(h, "song_unique", "0");
    song_jobs_wait(h);
    HX_ASSERT(s->rg_n[1] == 1 && !SONG_RG_LINKED(&s->rg[1][0]), "setup: track 1's region is not a unique copy");
    const int row = s->rg[1][0].row;
    I->tracks[1].active_clip = (uint8_t)(CLIP_HID0 + row);   /* (on its copy, as the song places it) */
    HX_ASSERT(!song_track_baked(I, 1), "a unique copy reads as baked");
    HX_ASSERT(!song_track_baked(I, 1), "asked again (the kept answer): baked");

    song_rg_t e = s->rg[1][0];
    e.e.bk = 1;
    const uint32_t g0 = s->gen;
    song_rg_set(s, 1, 0, &e);
    HX_ASSERT(s->gen != g0, "setup: the store's write did not move gen");
    HX_ASSERT(I->tracks[1].active_clip == CLIP_HID0 + row, "setup: the clip moved");
    HX_ASSERT(song_track_baked(I, 1), "the entry written baked, the clip unchanged: the kept answer (not baked) came back");

    e.e.bk = 0;
    song_rg_set(s, 1, 0, &e);
    HX_ASSERT(!song_track_baked(I, 1), "written back: still baked");

    printf("PASS: song_track_baked follows the region tables under a clip that stays\n");
    hx_destroy(h);
    return 0;
}
