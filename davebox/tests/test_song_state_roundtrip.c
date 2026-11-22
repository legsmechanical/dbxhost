/* tests/test_song_state_roundtrip.c — a song survives save → load → save byte
 * for byte, and every field is really back. */
#include "song_test_util.h"
static char blob2[SONG_BLOB_MAX];

int main(void) {
    hx_t *h = hx_create(NULL);
    HX_ASSERT(h, "create failed");
    seq8_instance_t *inst = (seq8_instance_t *)h->inst;

    song_fill(h, 18);
    hx_set_param(h, "song_c0_3", "9");
    hx_set_param(h, "song_c17_7", "15");
    hx_set_param(h, "song_b1", "12");
    hx_set_param(h, "scene_bars_3", "4");
    hx_set_param(h, "scene_bars_15", "16");
    inst->song.loop_set = 1; inst->song.loop_on = 1; inst->song.loop_a = 2; inst->song.loop_b = 5;
    int n1 = song_save_blob(inst, song_blob);
    HX_ASSERT(strstr(song_blob, "\"v\":38,"), "a song saves as v38");
    HX_ASSERT(strstr(song_blob, "\"sgv\":1"), "the song version key");
    HX_ASSERT(strstr(song_blob, "\"sgl\":\"1:2:5\""), "the loop key");
    hx_destroy(h);

    h = hx_create(NULL);
    inst = (seq8_instance_t *)h->inst;
    HX_ASSERT(inst->song.count == 0, "control: the fresh instance has no song");
    song_load_blob(inst, song_blob);
    HX_ASSERT(inst->state_version_mismatch == 0, "v38 loads");
    const song_t *s = &inst->song;
    HX_ASSERT(s->count == 18, "count");
    HX_ASSERT(s->sec[0].cell[3] == 9 && s->sec[0].cell[0] == SONG_CELL_FOLLOW, "section 1's pick");
    HX_ASSERT(s->sec[17].cell[7] == 15 && s->sec[17].scene == 1, "section 18");
    HX_ASSERT(s->sec[1].bars == 12, "section bars");
    HX_ASSERT(s->scene_bars[3] == 4 && s->scene_bars[15] == 16 && s->scene_bars[0] == 0, "scene bars");
    HX_ASSERT(s->loop_set && s->loop_on && s->loop_a == 2 && s->loop_b == 5, "loop");
    HX_ASSERT(s->sec[5].reps == 1, "reps");
    int n2 = song_save_blob(inst, blob2);
    HX_ASSERT(n1 == n2 && !memcmp(song_blob, blob2, (size_t)n1), "save -> load -> save differs");

    /* a project WITHOUT a song, loaded over one, leaves none behind */
    song_load_blob(inst, "{\"v\":37,\"bpm\":100}");
    HX_ASSERT(inst->song.count == 0 && !inst->song.loop_set && !inst->song.scene_bars[3], "the old song stayed");

    /* a damaged section ends the list there, without inventing data */
    song_load_blob(inst, "{\"v\":38,\"sgv\":1,\"sg\":\"1:0:0:x.x.x.x.x.x.x.x;99:0:0:x.x.x.x.x.x.x.x;2:0:0:x.x.x.x.x.x.x.x\"}");
    HX_ASSERT(inst->song.count == 1 && inst->song.sec[0].scene == 1, "a bad scene stops the parse");
    /* a loop past the end is dropped */
    song_load_blob(inst, "{\"v\":38,\"sgv\":1,\"sg\":\"1:0:0:x.x.x.x.x.x.x.x\",\"sgl\":\"1:0:5\"}");
    HX_ASSERT(inst->song.count == 1 && !inst->song.loop_set, "a loop past the end is dropped");

    hx_destroy(h);
    printf("PASS: song state round trip — byte-identical, every field back\n");
    return 0;
}
