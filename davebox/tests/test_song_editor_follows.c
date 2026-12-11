/* tests/test_song_editor_follows.c — the region clip editor stays on its
 * region's clip when an edit rewrites that region while it is open.
 *
 * The editor names its clip by track and region id (song_edit "t id"); the
 * track's active clip is that region's clip. An edit that lands while it is
 * open can move the region's copy:
 *   - Make unique: the linked Session clip becomes a copy in a hidden row;
 *   - Split of a unique region whose copy is written out: the first half
 *     (which keeps the id) is rewritten into a new row, the old row let go —
 *     which put the track on Session clip 0.
 * The track must follow onto the region's clip as it now is. When the region
 * is gone (cleared), the editor closes as song_edit "t 0" would: the track
 * goes back to the Session clip it was on.
 *
 * On the device this is reached when a Split or Make unique outlasts the
 * UI's wait for its answer (NO ANSWER), the editor is opened, and the edit
 * then lands. */
#include "song_test_util.h"

static void link1(hx_t *h, int start, int t, int c) {
    char v[48];
    snprintf(v, sizeof v, "%d %d %d", start, t, c);
    hx_set_param(h, "song_link", v);
    hx_set_param(h, "song_link_done", "");
}
static void wait_jobs(hx_t *h) {
    HX_ASSERT(song_jobs_wait_n(h, 8000, 0) >= 0, "the jobs never finished");
}
static void edit(hx_t *h, int t, int id) {
    char v[32];
    snprintf(v, sizeof v, "%d %d", t, id);
    hx_set_param(h, "song_edit", v);
}
static int row_of(hx_t *h, int t, int id) {
    song_rb_entry_t e[SONG_RB_MAX];
    const int n = song_entries(h, t, e);
    for (int i = 0; i < n; i++)
        if (e[i].id == id) return e[i].row;
    return -1;
}

int main(void) {
    hx_t *h = hx_create(NULL);
    seq8_instance_t *I = (seq8_instance_t *)h->inst;
    HX_NO_LEAD(h);

    /* track 1: clip 0 = 60 on 0, 62 on 8; clip 2 = 64 on 0 and 66 on 20.
     * R1 [0, 16) links clip 0; R2 [16, 48) links clip 2. */
    song_note(h, 1, 0, 0, 60); song_note(h, 1, 0, 8, 62);
    song_note(h, 1, 2, 0, 64); song_note(h, 1, 2, 20, 66);
    link1(h, 0, 1, 0);
    link1(h, 16, 1, 2);
    hx_set_param(h, "song_len", "16 32");
    song_rb_region_t sr[SONG_RB_MAX];
    HX_ASSERT(song_regions(h, sr) == 2 && !(sr[0].flags & 1) && !(sr[1].flags & 1), "setup: two linked regions");
    const int id1 = sr[0].id, id2 = sr[1].id;
    I->tracks[1].active_clip = 3;                       /* the Session clip the track was on */

    /* ---- Make unique while the editor is open on the linked region ---- */
    edit(h, 1, id2);
    HX_ASSERT(I->tracks[1].active_clip == 2, "setup: the editor on the linked Session clip");
    hx_set_param(h, "song_unique", "16");
    wait_jobs(h);
    HX_ASSERT(song_regions(h, sr) == 2 && (sr[1].flags & 1) && sr[1].id == id2, "setup: R2 made unique, its id kept");
    const int row2 = row_of(h, 1, id2);
    HX_ASSERT(row2 >= 0, "setup: R2 has a copy on track 1");
    HX_ASSERT(I->tracks[1].active_clip == CLIP_HID0 + row2,
              "Make unique under the open editor: the track stayed on the Session clip, not the region's copy");
    HX_ASSERT(I->song.ed_id == id2, "the editor was closed by Make unique");   /* internal: no read-back of the editor's region */

    /* ---- Split of the unique region while the editor is open on it ---- */
    hx_set_param(h, "song_split", "32");
    wait_jobs(h);
    HX_ASSERT(song_regions(h, sr) == 3 && sr[1].id == id2 && sr[1].start == 16 && sr[1].len == 16,
              "setup: R2 split, the first half keeps the id");
    const int row2b = row_of(h, 1, id2);
    HX_ASSERT(row2b >= 0 && row2b != row2, "setup: the first half's copy was rewritten into another row");
    HX_ASSERT(I->tracks[1].active_clip == CLIP_HID0 + row2b,
              "Split under the open editor: the track is not on the first half's rewritten copy");
    HX_ASSERT(I->song.ed_id == id2, "the editor was closed by Split");   /* internal: no read-back of the editor's region */

    /* ---- an edit elsewhere leaves it where it is ---- */
    hx_set_param(h, "song_color", "0 5");
    HX_ASSERT(I->tracks[1].active_clip == CLIP_HID0 + row2b, "an edit of another region moved the editor's track");

    /* ---- its region gone: the editor closes, the track back on its Session clip ---- */
    hx_set_param(h, "song_clr", "-1 16 32");
    wait_jobs(h);
    HX_ASSERT(song_region_at(h, 16, NULL) < 0 || (song_regions(h, sr) && sr[1].id != id2), "setup: the first half is gone");
    HX_ASSERT(!I->song.ed_id, "the editor stayed open on a region that is gone");   /* internal: no read-back of the editor's region */
    HX_ASSERT(I->tracks[1].active_clip == 3 && !I->song.ed_mask,                  /* internal: as test_song_region_edit */
              "its region gone: the track did not go back to the Session clip it was on");

    /* ---- with the song playing nothing is switched under it ---- */
    edit(h, 1, id1);
    HX_ASSERT(I->tracks[1].active_clip == 0, "setup: the editor on R1's linked clip");
    hx_set_param(h, "song_aud", "0 16");
    song_play_from(h, 0);
    song_run_to(h, song_now(h) + 4 * TICKS_PER_STEP);
    hx_set_param(h, "song_color", "0 7");
    HX_ASSERT(I->tracks[1].active_clip == 0, "an edit while playing switched the clip");
    hx_set_param(h, "transport", "stop");
    song_flush(h);
    edit(h, 1, 0);

    hx_destroy(h);
    printf("PASS: the region clip editor follows its region's copy\n");
    return 0;
}
