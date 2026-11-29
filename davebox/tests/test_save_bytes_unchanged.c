/* tests/test_save_bytes_unchanged.c — a project with no song, and one with a
 * song of linked regions, save byte for byte as they did before Audio copies
 * had an origin (and before unique regions): an older build reads them as
 * it did. The goldens in tests/fixtures/ were saved by f1c7f7d2e from this
 * same project; a deliberate format change regenerates them on purpose. */
#include "song_test_util.h"
#include <sys/stat.h>
#include <unistd.h>
static void put_le16(FILE *f, int v) { fputc(v & 255, f); fputc((v >> 8) & 255, f); }
static void put_le32(FILE *f, uint32_t v) { put_le16(f, (int)(v & 0xFFFF)); put_le16(f, (int)(v >> 16)); }
static void write_ramp(const char *path) {
    FILE *f = fopen(path, "wb"); uint32_t n = 44100, i;
    fwrite("RIFF", 1, 4, f); put_le32(f, 36 + n * 2); fwrite("WAVEfmt ", 1, 8, f);
    put_le32(f, 16); put_le16(f, 1); put_le16(f, 1); put_le32(f, 44100); put_le32(f, 88200);
    put_le16(f, 2); put_le16(f, 16); fwrite("data", 1, 4, f); put_le32(f, n * 2);
    for (i = 0; i < n; i++) put_le16(f, (int)(i % 30000));
    fclose(f);
}
static char g_want[SONG_BLOB_MAX];
static void golden(const char *name) {
    char p[512];
    snprintf(p, sizeof p, "tests/fixtures/%s", name);
    FILE *f = fopen(p, "r");
    HX_ASSERT(f, "a golden is missing");
    size_t n = fread(g_want, 1, sizeof g_want - 1, f);
    g_want[n] = 0;
    fclose(f);
}
int main(void) {
    char root[256], pth[400];
    snprintf(root, sizeof root, "/tmp/hx_bytes_root_%d", (int)getpid());
    for (int song = 0; song < 2; song++) {
        mkdir(root, 0775);
        snprintf(pth, sizeof pth, "%s/src", root); mkdir(pth, 0775);
        snprintf(pth, sizeof pth, "%s/proj", root); mkdir(pth, 0775);
        snprintf(pth, sizeof pth, "%s/proj/dAVEBOx", root); mkdir(pth, 0775);
        snprintf(pth, sizeof pth, "%s/src/ramp.wav", root); write_ramp(pth);
        hx_t *h = hx_create(NULL);
        HX_NO_LEAD(h);
        seq8_instance_t *I = (seq8_instance_t *)h->inst;
        snprintf(I->state_path, sizeof I->state_path, "%s/proj/dAVEBOx/seq8sa-state.json", root);
        hx_set_param(h, "t0_l0_note_add", "0 100 6");
        hx_set_param(h, "t0_l2_note_add", "48 90 6");
        for (int st = 0; st < 16; st += 3) song_note(h, 1, 0, st, 48 + st);
        song_note(h, 2, 1, 4, 60);
        hx_set_param(h, "t4_convert_to_audio", "");
        snprintf(pth, sizeof pth, "0|%s/src/ramp.wav", root);
        hx_set_param(h, "t4_au_pick", pth);
        for (int i = 0; i < 4000 && au_slot(I, 4, 0)->state != 2; i++) { hx_render(h, 1); usleep(500); }
        HX_ASSERT(au_slot(I, 4, 0)->state == 2, "setup: the sample did not load");
        hx_set_param(h, "t4_au_set_sync", "0 1");
        hx_set_param(h, "t4_au_set_rot", "0 48");
        hx_set_param(h, "t4_au_set_pitch", "0 3");
        if (song) {
            hx_set_param(h, "song_link", "0 1 0"); hx_set_param(h, "song_link_done", "");
            hx_set_param(h, "song_len", "0 32");
            hx_set_param(h, "song_link", "32 4 0"); hx_set_param(h, "song_link_done", "");
            hx_set_param(h, "song_link", "64 2 1"); hx_set_param(h, "song_link_done", "");
        }
        for (int k = 0; k < 50; k++) hx_render(h, 1);
        static char blob[SONG_BLOB_MAX];
        song_save_blob(I, blob);
        golden(song ? "save_audio_song_f1c7f7d2e.json" : "save_audio_nosong_f1c7f7d2e.json");
        if (strcmp(blob, g_want)) {
            size_t k = 0;
            char m[300];
            while (blob[k] && blob[k] == g_want[k]) k++;
            snprintf(m, sizeof m, "%s: saved differently from before, at byte %zu: ...%.60s... (was ...%.60s...)",
                     song ? "a song of linked regions" : "no song", k, blob + (k > 20 ? k - 20 : 0), g_want + (k > 20 ? k - 20 : 0));
            HX_ASSERT(0, m);
        }
        hx_destroy(h);
    }
    printf("PASS: a project with no song, and with a song of linked regions, saves byte for byte as before\n");
    return 0;
}
