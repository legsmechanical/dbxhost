/* tests/test_song_v38_only_with_song.c — each kind of song data alone is
 * enough for v38, and removing it goes back to v37. The loader takes 36, 37
 * and 38; a v39 is refused and the song in memory does not survive it. */
#include "song_test_util.h"

static void expect_v(seq8_instance_t *inst, int v, const char *what) {
    char want[16];
    song_save_blob(inst, song_blob);
    snprintf(want, sizeof want, "{\"v\":%d,", v);
    if (strncmp(song_blob, want, strlen(want))) {
        fprintf(stderr, "FAIL: %s: file starts %.10s, want %s\n", what, song_blob, want);
        exit(1);
    }
}

int main(void) {
    hx_t *h = hx_create(NULL);
    HX_ASSERT(h, "create failed");
    seq8_instance_t *inst = (seq8_instance_t *)h->inst;

    expect_v(inst, 37, "empty");
    song_fill(h, 1);
    expect_v(inst, 38, "one section");
    hx_set_param(h, "song_del0", "");
    expect_v(inst, 37, "section deleted");
    hx_set_param(h, "scene_bars_5", "2");
    expect_v(inst, 38, "a scene length alone");
    hx_set_param(h, "scene_bars_5", "0");
    expect_v(inst, 37, "scene length back to auto");

    for (int v = 36; v <= 38; v++) {
        char f[64];
        snprintf(f, sizeof f, "{\"v\":%d,\"bpm\":101}", v);
        inst->state_version_mismatch = 0;
        song_load_blob(inst, f);
        HX_ASSERT(inst->state_version_mismatch == 0, "36 / 37 / 38 load");
    }
    song_fill(h, 2);
    inst->state_version_mismatch = 0;
    song_load_blob(inst, "{\"v\":39,\"bpm\":101}");
    HX_ASSERT(inst->state_version_mismatch == 2, "v39 is too new");
    HX_ASSERT(inst->song.count == 0, "a refused load does not keep the old song");

    hx_destroy(h);
    printf("PASS: v38 only with a song; 36-38 load, 39 refused\n");
    return 0;
}
