/* tests/test_song_absent_writes_nothing.c — with no song, a save carries no
 * song key and stays v37. */
#include "song_test_util.h"
static char before[SONG_BLOB_MAX];

int main(void) {
    hx_t *h = hx_create(NULL);
    HX_ASSERT(h, "create failed");
    seq8_instance_t *inst = (seq8_instance_t *)h->inst;
    hx_set_param(h, "t1_c0_step_0_toggle", "60 100");
    int n0 = song_save_blob(inst, before);
    HX_ASSERT(!strncmp(before, "{\"v\":37,", 8), "no song stays v37");
    for (const char *const *k = (const char *const[]){"\"sg\"", "\"sgv\"", "\"scb\"", "\"sgl\"", "\"sgm\"", NULL}; *k; k++)
        HX_ASSERT(!strstr(before, *k), "a song key in a project without a song");

    /* a song that was built and cleared leaves the file exactly as it was */
    song_fill(h, 3);
    hx_set_param(h, "scene_bars_2", "4");
    song_save_blob(inst, song_blob);
    HX_ASSERT(strstr(song_blob, "\"sg\""), "control: the song was written");
    hx_set_param(h, "song_clear", "");
    int n1 = song_save_blob(inst, song_blob);
    HX_ASSERT(n0 == n1 && !memcmp(before, song_blob, (size_t)n0), "clear song left bytes behind");

    /* so does deleting every section */
    song_fill(h, 2);
    hx_set_param(h, "song_del1", "");
    hx_set_param(h, "song_del0", "");
    n1 = song_save_blob(inst, song_blob);
    HX_ASSERT(n0 == n1 && !memcmp(before, song_blob, (size_t)n0), "deleting every section left bytes behind");

    hx_destroy(h);
    printf("PASS: no song — no key, v37, byte-identical after a clear\n");
    return 0;
}
