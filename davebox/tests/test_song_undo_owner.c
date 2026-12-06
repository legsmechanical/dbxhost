/* tests/test_song_undo_owner.c — the engine records whose step the Undo
 * button's engine step is (song_digest's last field, SONG_UD_OWNER_*), so the
 * UI need not work it out from the order it happens to read things in.
 *   - A song edit becomes the undo step: the song's (and ud_seq moves).
 *   - A clip undo step opens after it: a clip's. The song's step goes with
 *     its rows (Undo of the song has nothing), and ud_seq does not move, so a
 *     UI that reads the digest late sees the step it missed AND that it is no
 *     longer the song's.
 *   - The next song edit: the song's again.
 *   - A clip step opening while a song edit is still being made (a Make
 *     unique's copies under way): the edit is not taken as the step when it
 *     answers — the clip step came after it — so ud_seq does not move and
 *     the owner stays the clip's. */
#include "song_test_util.h"

int main(void) {
    hx_t *H = hx_create(NULL);
    HX_ASSERT(H, "create failed");
    HX_NO_LEAD(H);
    for (int st = 0; st < 16; st += 4) song_note(H, 1, 0, st, 60 + st);

    const song_dg_t d0 = song_dg(H);
    HX_ASSERT(d0.owner == SONG_UD_OWNER_NONE, "a fresh song: no owner");

    /* ---- a song edit: the song's step ---- */
    HX_ASSERT(sv_link(H, 0, 1, 0) == SONG_JOB_OK, "the link");
    const song_dg_t d1 = song_dg(H);
    HX_ASSERT(d1.udseq == d0.udseq + 1, "the link did not become the undo step");
    HX_ASSERT(d1.owner == SONG_UD_OWNER_SONG, "the song's step: not the song's");

    /* ---- a clip step opens: a clip's; the song's step goes ---- */
    hx_set_param(H, "t1_c0_undo_checkpoint", "1");
    const song_dg_t d2 = song_dg(H);
    HX_ASSERT(d2.owner == SONG_UD_OWNER_CLIP, "a clip step opened: not a clip's");
    HX_ASSERT(d2.udseq == d1.udseq, "the clip step moved the song's Undo cue");
    HX_ASSERT(sv_undo(H) == SONG_JOB_NOUNDO, "the song's step outlived the clip step after it");
    HX_ASSERT(song_region_at(H, 0, NULL) >= 0, "the region went");

    /* ---- the next song edit: the song's again ---- */
    HX_ASSERT(sv_link(H, 32, 1, 0) == SONG_JOB_OK, "the second link");
    const song_dg_t d3 = song_dg(H);
    HX_ASSERT(d3.udseq == d2.udseq + 1 && d3.owner == SONG_UD_OWNER_SONG, "the second link: not the song's step");
    HX_ASSERT(sv_undo(H) == SONG_JOB_OK && song_region_at(H, 32, NULL) < 0, "Undo of the second link");
    HX_ASSERT(song_dg(H).owner == SONG_UD_OWNER_SONG, "the song's own Undo gave the button away");

    /* ---- a clip step opening while a song edit is being made ---- */
    hx_set_param(H, "song_unique", "0");
    const song_dg_t d4 = song_dg(H);
    HX_ASSERT(d4.jobs > 0, "setup: Make unique answered at once (no copies to build)");
    hx_set_param(H, "t1_c0_undo_checkpoint", "1");
    song_jobs_wait(H);
    const song_dg_t d5 = song_dg(H);
    HX_ASSERT(d5.err == SONG_JOB_OK && d5.jseq == d4.jseq + 1, "setup: Make unique did not answer OK");
    HX_ASSERT(d5.udseq == d4.udseq, "the edit made the step though a clip step opened after it");
    HX_ASSERT(d5.owner == SONG_UD_OWNER_CLIP, "the owner is not the clip's");
    HX_ASSERT(sv_undo(H) == SONG_JOB_NOUNDO, "the song holds a step after the clip step");

    hx_destroy(H);
    printf("PASS: test_song_undo_owner\n");
    return 0;
}
