/* tests/test_song_silent_track.c — a track unassigned from a section plays
 * nothing there, leaves no note hanging, comes back in the next section, and
 * the silence survives copy, save and load. */
#include "song_test_util.h"
static char blob2[SONG_BLOB_MAX];

int main(void) {
    hx_t *h = hx_create(NULL);
    HX_ASSERT(h, "create failed");
    seq8_instance_t *inst = (seq8_instance_t *)h->inst;
    seq8_track_t *t1 = &inst->tracks[1];
    HX_NO_LEAD(h);

    song_note(h, 1, 0, 0, 60);
    song_note(h, 1, 0, 15, 61);
    t1->clips[0].notes[1].gate = 192;
    song_note(h, 1, 1, 0, 62);
    song_note(h, 2, 1, 0, 70);
    song_fill(h, 2);
    hx_set_param(h, "song_s2", "0");
    hx_set_param(h, "song_c1_1", "-");
    HX_ASSERT(inst->song.sec[1].cell[1] == SONG_CELL_SILENT, "the cell is silent");
    HX_ASSERT(inst->song.sec[1].cell[2] == SONG_CELL_FOLLOW, "another track is not");

    song_cap_reset(h);
    song_play_from(h, 0);
    song_run_to(h, SONG_BAR + 2);
    HX_ASSERT(!t1->clip_playing, "the silent track is stopped in its section");
    HX_ASSERT(inst->tracks[2].clip_playing, "the other track plays");
    song_run_to(h, 2 * SONG_BAR - 1);
    {
        const song_on_t w[] = {{0, 60}, {15 * TICKS_PER_STEP, 61}, {SONG_BAR, 70}};
        song_expect(w, 3, "track 1 is silent in section 2");
    }
    HX_ASSERT(!song_held[61], "the note from the section before hung");
    song_run_to(h, 2 * SONG_BAR + 2);
    HX_ASSERT(t1->clip_playing && t1->active_clip == 0, "the track is back in section 3");
    HX_ASSERT(song_on_n == 4 && song_ons[3].note == 60 && song_ons[3].tick == 2 * SONG_BAR, "section 3 plays it");
    hx_set_param(h, "transport", "stop");
    song_flush(h);
    HX_ASSERT(!song_hung(), "a note hung after stop");

    /* a queued hand launch does not fire through the silence */
    song_cap_reset(h);
    song_play_from(h, 0);
    song_run_to(h, SONG_BAR - 1);          /* so it is due ON the boundary */
    t1->queued_clip = 1;
    song_run_to(h, SONG_BAR + 2);
    HX_ASSERT(t1->queued_clip == -1 && !t1->clip_playing, "a queued launch survived the silent section");
    hx_set_param(h, "transport", "stop");
    song_flush(h);

    /* a copy keeps it; a scene assign clears it; a bad value changes nothing */
    hx_set_param(h, "song_ins3", "1");
    HX_ASSERT(inst->song.sec[3].cell[1] == SONG_CELL_SILENT, "a copy lost the silence");
    hx_set_param(h, "song_c3_1", "-1");
    HX_ASSERT(inst->song.sec[3].cell[1] == SONG_CELL_SILENT, "a bad value was stored");
    hx_set_param(h, "song_s3", "1");
    HX_ASSERT(inst->song.sec[3].cell[1] == SONG_CELL_FOLLOW, "a scene assign keeps the silence");
    hx_set_param(h, "song_c3_1", "-");

    int n1 = song_save_blob(inst, song_blob);
    HX_ASSERT(strstr(song_blob, "x.-.x.x.x.x.x.x"), "the silence is in the save");
    hx_destroy(h);
    h = hx_create(NULL);
    inst = (seq8_instance_t *)h->inst;
    song_load_blob(inst, song_blob);
    HX_ASSERT(inst->song.sec[1].cell[1] == SONG_CELL_SILENT && inst->song.sec[3].cell[1] == SONG_CELL_SILENT, "load");
    int n2 = song_save_blob(inst, blob2);
    HX_ASSERT(n1 == n2 && !memcmp(song_blob, blob2, (size_t)n1), "save -> load -> save differs");
    {
        char out[256];
        int r = song_get_param(inst, "song_page_0", out, sizeof out);
        HX_ASSERT(r > 0 && strstr(out, "1:0:0:x.-.x.x.x.x.x.x"), "the UI reads it");
    }
    /* a damaged cell ends the list there */
    song_load_blob(inst, "{\"v\":38,\"sgv\":1,\"sg\":\"1:0:0:x.-.x.x.x.x.x.x;2:0:0:x.-5.x.x.x.x.x.x\"}");
    HX_ASSERT(inst->song.count == 1, "a damaged silent cell stops the parse");
    hx_destroy(h);
    printf("PASS: song_silent_track\n");
    return 0;
}
