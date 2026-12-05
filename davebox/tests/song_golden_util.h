/* tests/song_golden_util.h — what the song golden tests share: golden files
 * (compared exactly, UPDATE_GOLDENS=1 rewrites them, a mismatch leaves
 * <file>.got), the save normalized to the scratch root, the one "the song's
 * jobs are done" wait, and the scratch project the songs are built from. */
#ifndef SONG_GOLDEN_UTIL_H
#define SONG_GOLDEN_UTIL_H
#include "song_test_util.h"
#include <sys/stat.h>
#include <unistd.h>
#include <unistd.h>

static char g_root[256];
static int g_fail;

/* ---- golden files -------------------------------------------------------- */
static const char *platform(void) {
#if defined(__APPLE__) && defined(__aarch64__)
    return "darwin-arm64";
#elif defined(__APPLE__)
    return "darwin-x86_64";
#elif defined(__aarch64__)
    return "linux-arm64";
#else
    return "linux-x86_64";
#endif
}
static char g_file[SONG_BLOB_MAX];
static void golden(const char *name, const char *ext, const char *got) {
    char p[256];
    snprintf(p, sizeof p, "tests/goldens/song/%s.%s", name, ext);
    if (getenv("UPDATE_GOLDENS")) {
        mkdir("tests/goldens/song", 0775);
        FILE *f = fopen(p, "w");
        HX_ASSERT(f && fputs(got, f) >= 0, "cannot write a golden");
        fclose(f);
        fprintf(stderr, "  [updated %s]\n", p);
        return;
    }
    FILE *f = fopen(p, "r");
    if (!f) { fprintf(stderr, "FAIL: missing golden %s (UPDATE_GOLDENS=1 makes it)\n", p); g_fail++; return; }
    size_t n = fread(g_file, 1, sizeof g_file - 1, f);
    g_file[n] = 0;
    fclose(f);
    if (!strcmp(g_file, got)) return;
    int line = 1;
    size_t i = 0;
    while (g_file[i] && g_file[i] == got[i]) { if (got[i] == '\n') line++; i++; }
    fprintf(stderr, "FAIL: %s differs from its golden at line %d (what was made: %s.got)\n", p, line, p);
    char q[300];
    snprintf(q, sizeof q, "%s.got", p);
    FILE *g = fopen(q, "w");
    if (g) { fputs(got, g); fclose(g); }
    g_fail++;
}
/* the audio hash golden: its first line names the platform it was made on */
static void golden_audio(const char *name, const char *got) {
    char p[256], want[512];
    snprintf(p, sizeof p, "tests/goldens/song/%s.audio", name);
    if (!getenv("UPDATE_GOLDENS")) {
        FILE *f = fopen(p, "r");
        if (f) {
            const int ok = fgets(want, sizeof want, f) != NULL;
            fclose(f);
            want[strcspn(want, "\n")] = 0;
            if (ok && strcmp(want, platform())) {
                printf("  skip — %s: audio pinned on %s, this is %s\n", name, want, platform());
                return;
            }
        }
    }
    char buf[512];
    snprintf(buf, sizeof buf, "%s\n%s", platform(), got);
    golden(name, "audio", buf);
}

/* the save bytes, the scratch root shown as @ROOT@ (it holds the pid) */
static char g_blob[SONG_BLOB_MAX], g_norm[SONG_BLOB_MAX];
static const char *save_norm(hx_t *h) {
    song_save_blob((seq8_instance_t *)h->inst, g_blob);
    const size_t rl = strlen(g_root);
    size_t o = 0;
    for (const char *s = g_blob; *s && o < sizeof g_norm - 8;) {
        if (!strncmp(s, g_root, rl)) { memcpy(g_norm + o, "@ROOT@", 6); o += 6; s += rl; }
        else g_norm[o++] = *s++;
    }
    g_norm[o] = 0;
    return g_norm;
}

/* ---- driving ------------------------------------------------------------- */
/* one block, the stretcher serviced before it as its thread would */
static void blk(hx_t *h) {
    au_warp_service((seq8_instance_t *)h->inst);
    hx_render(h, 1);
}
static void wait_jobs(hx_t *h) {
    seq8_instance_t *I = (seq8_instance_t *)h->inst;
    int k;
    for (k = 0; k < 40000; k++) {
        int loading = 0;
        for (int t = 0; t < NUM_TRACKS; t++)
            if (I->tracks[t].pad_mode == PAD_MODE_AUDIO || I->tracks[t].pad_mode == PAD_MODE_SLICER)
                for (int c = 0; c <= AU_SLC; c++) loading |= au_slot(I, t, c)->state == 1;
        if (!I->song.fl.busy && !I->song.ur.busy && I->song.job_head == I->song.job_tail && !loading) break;
        blk(h);
        if (k > 200) usleep(100);                     /* (a copy's sample loads on its own thread) */
    }
    HX_ASSERT(k < 40000, "the song's jobs never finished");
    for (k = 0; k < 8; k++) blk(h);
}
static void key(hx_t *h, const char *k, const char *v) { hx_set_param(h, k, v); wait_jobs(h); }
static void keyf(hx_t *h, const char *k, const char *fmt, int a, int b, int c, int d) {
    char v[96];
    snprintf(v, sizeof v, fmt, a, b, c, d);
    key(h, k, v);
}
/* a region as the UI makes one: a step held, a pad, the step let go */
static void rlink(hx_t *h, int start, int t, int c) {
    keyf(h, "song_link", "%d %d %d", start, t, c, 0);
    key(h, "song_link_done", "");
}
static int hid_row(hx_t *h, int t, int start) {
    seq8_instance_t *I = (seq8_instance_t *)h->inst;
    for (int i = 0; i < I->song.rg_n[t]; i++)
        if (I->song.rg[t][i].start == (uint32_t)start) return CLIP_HID0 + I->song.rg[t][i].row;
    HX_ASSERT(0, "no copy at that step");
    return -1;
}

/* the scratch project: a ramp sample and a one-bar chop sample */
static void put_le16(FILE *f, int v) { fputc(v & 255, f); fputc((v >> 8) & 255, f); }
static void put_le32(FILE *f, uint32_t v) { put_le16(f, (int)(v & 0xFFFF)); put_le16(f, (int)(v >> 16)); }
static void write_wav(const char *path, uint32_t n, int kind) {
    FILE *f = fopen(path, "wb");
    fwrite("RIFF", 1, 4, f); put_le32(f, 36 + n * 2); fwrite("WAVEfmt ", 1, 8, f);
    put_le32(f, 16); put_le16(f, 1); put_le16(f, 1); put_le32(f, 44100); put_le32(f, 88200);
    put_le16(f, 2); put_le16(f, 16); fwrite("data", 1, 4, f); put_le32(f, n * 2);
    for (uint32_t i = 0; i < n; i++) {
        if (!kind) { put_le16(f, (int)(i % 30000)); continue; }
        double k = (double)i * 16.0 / n, pos = k - (int)k;
        int a = (int)((1500.0 * ((int)k + 1)) * (0.6 + 0.4 * pos));
        put_le16(f, (i / 40) % 2 ? a : -a);
    }
    fclose(f);
}

/* A project with something in a few Session slots: drum T1 (index 0) two
 * kits' worth of lanes, melodic T2 and T3 (1, 2) two clips each, T4 (3) one. */
static hx_t *project(void) {
    au_warp_manual = 1;
    hx_t *h = hx_create(NULL);
    HX_NO_LEAD(h);
    seq8_instance_t *I = (seq8_instance_t *)h->inst;
    snprintf(I->state_path, sizeof I->state_path, "%s/proj/dAVEBOx/seq8sa-state.json", g_root);
    hx_set_param(h, "bpm", "120");
    hx_set_param(h, "t0_l0_step_0_toggle", "110");
    hx_set_param(h, "t0_l0_step_8_toggle", "100");
    hx_set_param(h, "t0_l1_step_4_toggle", "90");
    hx_set_param(h, "t0_l2_step_6_toggle", "70");
    for (int st = 0; st < 16; st += 4) song_note(h, 1, 0, st, 60 + st);
    for (int st = 2; st < 16; st += 4) song_note(h, 1, 1, st, 48 + st);
    song_note(h, 2, 0, 0, 72); song_note(h, 2, 0, 10, 74);
    song_note(h, 2, 1, 3, 55); song_note(h, 2, 1, 7, 57); song_note(h, 2, 1, 11, 59);
    song_note(h, 3, 0, 5, 40);
    wait_jobs(h);
    return h;
}
static void audio_track(hx_t *h) {
    char p[400];
    seq8_instance_t *I = (seq8_instance_t *)h->inst;
    hx_set_param(h, "t4_convert_to_audio", "");
    snprintf(p, sizeof p, "0|%s/src/ramp.wav", g_root);
    hx_set_param(h, "t4_au_pick", p);
    snprintf(p, sizeof p, "1|%s/src/bar.wav", g_root);
    hx_set_param(h, "t4_au_pick", p);
    for (int i = 0; i < 4000 && (au_slot(I, 4, 0)->state != 2 || au_slot(I, 4, 1)->state != 2); i++) { hx_render(h, 1); usleep(500); }
    HX_ASSERT(au_slot(I, 4, 0)->state == 2 && au_slot(I, 4, 1)->state == 2, "setup: the samples did not load");
    hx_set_param(h, "t4_au_set_orig", "0 0");          /* their Tempo the project's */
    hx_set_param(h, "t4_au_set_orig", "1 0");
    hx_set_param(h, "t4_au_set_sync", "0 2");          /* Loop (Pitch) */
    hx_set_param(h, "t4_au_set_sync", "1 1");          /* Vintage */
    wait_jobs(h);
}
static void slicer_track(hx_t *h) {
    char p[400];
    seq8_instance_t *I = (seq8_instance_t *)h->inst;
    hx_set_param(h, "t5_convert_to_slicer", "");
    snprintf(p, sizeof p, "%d|%s/src/bar.wav", AU_SLC, g_root);
    hx_set_param(h, "t5_au_pick", p);
    for (int i = 0; i < 4000 && au_slot(I, 5, AU_SLC)->state == 1; i++) { hx_render(h, 1); usleep(1000); }
    HX_ASSERT(au_slot(I, 5, AU_SLC)->state == 2, "setup: the chop sample did not load");
    hx_set_param(h, "t5_au_set_bpm", "16 1200");
    hx_set_param(h, "t5_au_set_even", "16 16");
    hx_set_param(h, "t5_au_chop", "0");
    HX_ASSERT(I->tracks[5].clips[0].note_count >= 16, "setup: the chops were not laid on the steps");
    hx_set_param(h, "t5_remix_type", "0");
    hx_set_param(h, "t5_remix_var", "24");
    hx_set_param(h, "t5_remix_on", "1");
    wait_jobs(h);
}

/* the scratch root: a project folder with the two samples */
static void golden_root(const char *tag) {
    char p[400];
    snprintf(g_root, sizeof g_root, "/tmp/hx_%s_%d", tag, (int)getpid());
    mkdir(g_root, 0775);
    snprintf(p, sizeof p, "%s/src", g_root); mkdir(p, 0775);
    snprintf(p, sizeof p, "%s/proj", g_root); mkdir(p, 0775);
    snprintf(p, sizeof p, "%s/proj/dAVEBOx", g_root); mkdir(p, 0775);
    snprintf(p, sizeof p, "%s/src/ramp.wav", g_root); write_wav(p, 44100, 0);
    snprintf(p, sizeof p, "%s/src/bar.wav", g_root); write_wav(p, 88200, 1);
}
static void golden_root_rm(void) {
    char p[400];
    snprintf(p, sizeof p, "rm -rf '%s'", g_root);
    if (system(p)) {}
}
#endif
