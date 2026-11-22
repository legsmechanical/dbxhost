/* tests/song_test_util.h — shared by the test_song_*.c units: save a project to
 * a string the way the engine does, and load one into a fresh instance. */
#ifndef SONG_TEST_UTIL_H
#define SONG_TEST_UTIL_H
#include "harness.h"
#include <unistd.h>

#define SONG_BLOB_MAX (1u << 20)
static char song_blob[SONG_BLOB_MAX];

static int song_save_blob(seq8_instance_t *inst, char *out) {
    FILE *fp = fmemopen(out, SONG_BLOB_MAX, "w");
    HX_ASSERT(fp, "fmemopen");
    seq8_do_serialize(inst, fp);
    long n = ftell(fp);
    fclose(fp);
    HX_ASSERT(n > 0 && (size_t)n < SONG_BLOB_MAX, "the blob did not fit");
    out[n] = '\0';
    return (int)n;
}

static void song_load_blob(seq8_instance_t *inst, const char *blob) {
    char path[128];
    snprintf(path, sizeof path, "/tmp/hx_song_%d.json", (int)getpid());
    FILE *f = fopen(path, "w");
    HX_ASSERT(f && fputs(blob, f) >= 0, "scratch write");
    fclose(f);
    strncpy(inst->state_path, path, sizeof(inst->state_path) - 1);
    inst->state_path[sizeof(inst->state_path) - 1] = '\0';
    seq8_load_state(inst);
    remove(path);
}

static void song_setp(hx_t *h, const char *k, const char *v) { hx_set_param(h, k, v); }

/* n sections on scenes 0, 1, 2… */
static void song_fill(hx_t *h, int n) {
    char k[24], v[8];
    for (int i = 0; i < n; i++) {
        snprintf(k, sizeof k, "song_s%d", i);
        snprintf(v, sizeof v, "%d", i % 16);
        hx_set_param(h, k, v);
    }
}
#endif
