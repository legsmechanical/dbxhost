/* tests/test_song_region_bake_slicer.c — a unique region's copy baked on a
 * Slicer track, by ear: a sample whose frames are told from their values, cut
 * into chops; a clip of them, some steps with their own pitch, Dir, ratchet
 * or Iter, its quantize and NOTE FX gate set, made unique and baked. The
 * Slicer's output is frame for frame what it was — DELAY settings left on the
 * clip (an older project's) as quiet as they play: a Slicer plays no echo.
 * Then the baked copy is split, or merged with the region after it: still the
 * same. And a Session clip baked the same way writes in no echo either. Seeds
 * argv[1]..argv[2], default 1..60. */
#include "song_test_util.h"
#include <sys/stat.h>
#include <unistd.h>

static uint32_t rs;
static uint32_t rnd(uint32_t n) { rs = rs * 1664525u + 1013904223u; return n ? (rs >> 8) % n : 0; }

static void put_le16(FILE *f, int v) { fputc(v & 255, f); fputc((v >> 8) & 255, f); }
static void put_le32(FILE *f, uint32_t v) { put_le16(f, (int)(v & 0xFFFF)); put_le16(f, (int)(v >> 16)); }
/* mono 16-bit 44.1 kHz, two bars at 120 bpm: frame i holds i / 6 + 1 */
#define SLEN 176400u
static void write_ramp(const char *path) {
    FILE *f = fopen(path, "wb");
    uint32_t n = SLEN, i;
    fwrite("RIFF", 1, 4, f); put_le32(f, 36 + n * 2); fwrite("WAVEfmt ", 1, 8, f);
    put_le32(f, 16); put_le16(f, 1); put_le16(f, 1); put_le32(f, 44100); put_le32(f, 88200);
    put_le16(f, 2); put_le16(f, 16);
    fwrite("data", 1, 4, f); put_le32(f, n * 2);
    for (i = 0; i < n; i++) put_le16(f, (int)(i / 6 + 1));
    fclose(f);
}
static void wait_jobs(hx_t *h) {
    HX_ASSERT(song_jobs_wait_n(h, 40000, 100) >= 0, "the jobs never finished");
}
#define MAXB 4000
static int16_t F[MAXB * 128], G[MAXB * 128];
/* the song from 0 for nb blocks: the Slicer's slot, left channel */
static void take(hx_t *h, int16_t *out, int nb) {
    seq8_instance_t *I = (seq8_instance_t *)h->inst;
    const int slot = I->tracks[5].pfx.slot;
    hx_stub_feed_reset();
    song_play_from(h, 0);
    for (int b = 0; b < nb; b++) {
        hx_render(h, 1);
        const int16_t *x = hx_stub_feed(slot, NULL, NULL) > 0 ? hx_stub_feed_last(slot) : NULL;
        for (int f = 0; f < 128; f++) out[b * 128 + f] = x ? x[f * 2] : 0;
        hx_stub_feed_reset();
    }
    hx_set_param(h, "transport", "stop");
    /* a chop plays on to its end after the stop: let it, so the next take
     * starts from silence */
    for (int i = 0, quiet = 0; i < 8000 && quiet < 8; i++) {
        hx_render(h, 1);
        const int16_t *x = hx_stub_feed(slot, NULL, NULL) > 0 ? hx_stub_feed_last(slot) : NULL;
        int any = 0;
        for (int f = 0; x && f < 256; f++) any |= x[f] != 0;
        quiet = any ? 0 : quiet + 1;
        hx_stub_feed_reset();
    }
}


static char g_root[256];
static unsigned g_seq = 1;
static int bake(hx_t *h, int t, int c) {
    char v[64], want[32];
    snprintf(v, sizeof v, "%d %d 0 1 0 0 %u", t, c, ++g_seq); hx_set_param(h, "bake", v);
    snprintf(want, sizeof want, "%u ", g_seq);
    for (int k = 0; k < 4000; k++) {
        hx_get_param(h, "bake_ready", v, sizeof v);
        if (!strncmp(v, want, strlen(want)) && atoi(v + strlen(want))) return atoi(v + strlen(want));
        hx_render(h, 1);
    }
    return 0;
}
static long differs(const int16_t *a, const int16_t *b, long n) {
    for (long x = 0; x < n; x++) if (a[x] != b[x]) return x;
    return -1;
}

int main(int argc, char **argv) {
    const int s0 = argc > 1 ? atoi(argv[1]) : 1, s1 = argc > 2 ? atoi(argv[2]) : 60;
    static int16_t A[MAXB * 128];
    char pth[400], v[64], k[64];
    snprintf(g_root, sizeof g_root, "/tmp/hx_slbake_%d", (int)getpid());
    mkdir(g_root, 0775);
    snprintf(pth, sizeof pth, "%s/src", g_root); mkdir(pth, 0775);
    snprintf(pth, sizeof pth, "%s/proj", g_root); mkdir(pth, 0775);
    snprintf(pth, sizeof pth, "%s/proj/dAVEBOx", g_root); mkdir(pth, 0775);
    snprintf(pth, sizeof pth, "%s/src/ramp.wav", g_root); write_ramp(pth);
    int fails = 0; long heard = 0;
    for (int seed = s0; seed <= s1; seed++) {
        rs = (uint32_t)seed * 2654435761u; (void)rnd(2); (void)rnd(2);
        hx_t *h = hx_create(NULL);
        HX_NO_LEAD(h);
        seq8_instance_t *I = (seq8_instance_t *)h->inst;
        hx_set_param(h, "bpm", "120");
        snprintf(I->state_path, sizeof I->state_path, "%s/proj/dAVEBOx/seq8sa-state.json", g_root);
        hx_set_param(h, "t5_convert_to_slicer", "");
        snprintf(pth, sizeof pth, "%d|%s/src/ramp.wav", AU_SLC, g_root);
        hx_set_param(h, "t5_au_pick", pth);
        for (int i = 0; i < 4000 && au_slot(I, 5, AU_SLC)->state == 1; i++) { hx_render(h, 1); usleep(500); }
        HX_ASSERT(au_slot(I, 5, AU_SLC)->state == 2, "setup: the sample did not load");
        const int nch = 16;
        snprintf(v, sizeof v, "%d %d", AU_SLC, nch);
        hx_set_param(h, "t5_au_set_even", v);
        /* a hit every few steps, the last one near the end; its echoes past it */
        const int R = 16, gap = 3 + (int)rnd(3), dt = 4 + (int)rnd(4), rep = 1 + (int)rnd(3), rt = (int)rnd(2), next = (int)rnd(2);
        for (int s = (int)rnd(2); s < R; s += gap) {
            snprintf(k, sizeof k, "t5_c0_step_%d_toggle", s); snprintf(v, sizeof v, "%d 100", AU_NOTE_BASE + (int)rnd((uint32_t)nch));
            hx_set_param(h, k, v);
            if (rnd(3) == 0) { snprintf(k, sizeof k, "t5_c0_step_%d_xsemi", s); snprintf(v, sizeof v, "%d", (int)rnd(13) - 6); hx_set_param(h, k, v); }
            if (rnd(3) == 0) { snprintf(k, sizeof k, "t5_c0_step_%d_xrev", s); hx_set_param(h, k, rnd(2) ? "2" : "1"); }
            if (rnd(4) == 0) { snprintf(k, sizeof k, "t5_c0_step_%d_ratch", s); hx_set_param(h, k, "3"); }
        }
        snprintf(k, sizeof k, "t5_c1_step_%d_toggle", 2 + (int)rnd(8)); snprintf(v, sizeof v, "%d 100", AU_NOTE_BASE + 3);
        hx_set_param(h, k, v);
        hx_set_param(h, "t5_c1_pfx_set", rnd(2) ? "delay_retrig 1" : "delay_retrig 0");
        HX_ASSERT(sv_link_len(h, 0, 5, 0, R) == 0 && sv_unique(h, 0) == 0, "the region, unique");
        if (next) HX_ASSERT(sv_link_len(h, R, 5, 1, 16) == 0, "one after it");
        song_note(h, 7, 2, 0, 40);
        HX_ASSERT(sv_link_len(h, R + 32, 7, 2, 1) == 0, "the end");
        song_rb_entry_t e;
        HX_ASSERT(song_entry_at(h, 5, 0, &e) >= 0 && e.slot < 0, "the copy");
        const int c = CLIP_HID0 + e.row;
        snprintf(k, sizeof k, "t5_c%d_pfx_set", c);
        snprintf(v, sizeof v, "delay_level 127"); hx_set_param(h, k, v);
        snprintf(v, sizeof v, "delay_repeats %d", rep); hx_set_param(h, k, v);
        snprintf(v, sizeof v, "delay_time %d", dt); hx_set_param(h, k, v);
        snprintf(v, sizeof v, "delay_retrig %d", rt); hx_set_param(h, k, v);
        char desc[200];
        snprintf(desc, sizeof desc, "gap %d dt %d rep %d rt %d next %d", gap, dt, rep, rt, next);
        const int nb = (int)((double)(R + 30) * 5512.5 / 128.0);
        take(h, A, nb);
        if (getenv("SLB_DUMP")) for (int i = 0; i < I->tracks[5].clips[c].note_count; i++) printf(" %d@%u+%u", I->tracks[5].clips[c].notes[i].pitch, I->tracks[5].clips[c].notes[i].tick, I->tracks[5].clips[c].notes[i].gate);
        HX_ASSERT(bake(h, 5, c) == 1, "baked");
        HX_ASSERT(I->tracks[5].clips[c].pfx_params.repeat_times == 0, "its effects reset");
        for (int x = 0; x < nb * 128; x++) heard += A[x] != 0;
        take(h, F, nb);
        if (seed == s0) {
            hx_set_param(h, "t5_c0_pfx_set", "delay_level 127"); hx_set_param(h, "t5_c0_pfx_set", "delay_repeats 3"); hx_set_param(h, "t5_c0_pfx_set", "delay_time 8");
            int n0 = 0, n1 = 0;
            const clip_t *x = &I->tracks[5].clips[0];
            for (int i = 0; i < x->note_count; i++) n0 += x->step_ratchet[note_step(x->notes[i].tick, x->cap, x->ticks_per_step)] >= 2 ? x->step_ratchet[note_step(x->notes[i].tick, x->cap, x->ticks_per_step)] : 1;
            HX_ASSERT(bake(h, 5, 0) == 1, "the Session clip baked");
            for (int i = 0; i < x->note_count; i++) n1 += x->notes[i].active != 0;
            HX_ASSERT(n1 == n0, "no echo written into a Session Slicer clip either");
        }
        long d = differs(A, F, (long)nb * 128);
        if (getenv("SLB_DUMP")) for (int w = 0; w < 2; w++) {
            const int16_t *X = w ? F : A;
            printf("%s", w ? "\nbaked:" : "\nlive:");
            for (long x = 1; x < (long)nb * 128; x++) if (abs(X[x] - X[x - 1]) > 300) { printf(" %.2f:%d>%d", (double)x / 5512.5, X[x - 1], X[x]); x += 200; }
            printf("\n");
        }
        if (d >= 0) { fails++; printf("  seed %d: baked, frame %ld (step %.2f): %d was %d: %s\n", seed, d, (double)d / 5512.5, F[d], A[d], desc); hx_destroy(h); continue; }
        const int how = next && (seed & 1);
        HX_ASSERT(how ? sv_combine(h, 0, R) == 0 : sv_split(h, 1 + (int)rnd(R - 1)) == 0, "merged, or split");
        hx_render(h, 200);
        take(h, G, nb);
        d = differs(F, G, (long)nb * 128);
        if (d >= 0) { fails++; printf("  seed %d: then %s, frame %ld (step %.2f): %d was %d: %s\n", seed, how ? "merged" : "split", d, (double)d / 5512.5, G[d], F[d], desc); }
        hx_destroy(h);
    }
    printf("  slicer region bake, seeds %d..%d: %d failed, %ld frames heard\n", s0, s1, fails, heard);
    HX_ASSERT(heard > 0, "control: the Slicer is heard");
    HX_ASSERT(fails == 0, "a baked Slicer region sounds as it did, and split or merged after");
    printf("PASS: song region bake slicer\n");
    return 0;
}
