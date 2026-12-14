/* tests/test_song_combine_audio_fuzz.c — Combine, random songs on an Audio
 * track (fixed seeds): two clips (a ramp sample each, frames told from their
 * values), one play mode a seed (Loop (Pitch), Vintage, Warp, REMIX, Free),
 * placed as two to four regions (lengths on the beat, some offset, gaps
 * between some, some made unique), a melodic region beside them. The song
 * plays, two of its regions are combined (either order), it plays again,
 * and the Audio track's output must be frame for frame what it was.
 *
 * Every play mode. With AUFZ_UQ defined (test_song_combine_audio_fuzz_uq.c)
 * every linked region is made unique instead of the Combine, the same
 * comparison: a copy plays as its linked region did. Both once failed about
 * one seed in four in Loop (Pitch) and Free: a region the song launched
 * while the track's sample sounded let it go at the top of the block, not
 * on the launch tick's frame as a copy does — and a region of the same clip
 * launched again did not start its sample again at all.
 *
 * With AUFZ_SD (the _sd files) each clip is a Shot or a Loop at random, with
 * any Dir and a length of its own; a seed may also split a region first. */
#include "song_test_util.h"
#include "fuzz_golden.h"
#include <sys/stat.h>
#include <unistd.h>

enum { M_PITCH, M_VINTAGE, M_WARP, M_REMIX, M_FREE, M_N };
static const char *const MNAME[M_N] = { "Loop (Pitch)", "Vintage", "Warp", "REMIX", "Free" };
static uint32_t rs;
static uint32_t rnd(uint32_t n) { rs = rs * 1664525u + 1013904223u; return n ? (rs >> 8) % n : 0; }

static void put_le16(FILE *f, int v) { fputc(v & 255, f); fputc((v >> 8) & 255, f); }
static void put_le32(FILE *f, uint32_t v) { put_le16(f, (int)(v & 0xFFFF)); put_le16(f, (int)(v >> 16)); }
/* mono 16-bit 44.1 kHz; frame i holds i % 30000 (div 1) or i / 8 (div 8) */
static void write_ramp(const char *path, double secs, int div) {
    FILE *f = fopen(path, "wb");
    uint32_t n = (uint32_t)(44100 * secs), i;
    fwrite("RIFF", 1, 4, f); put_le32(f, 36 + n * 2); fwrite("WAVEfmt ", 1, 8, f);
    put_le32(f, 16); put_le16(f, 1); put_le16(f, 1); put_le32(f, 44100); put_le32(f, 88200);
    put_le16(f, 2); put_le16(f, 16);
    fwrite("data", 1, 4, f); put_le32(f, n * 2);
    for (i = 0; i < n; i++) put_le16(f, div == 1 ? (int)(i % 30000) : (int)(i / 8));
    fclose(f);
}
static song_rb_region_t g_sr[SONG_RB_MAX];     /* the song-wide regions, as last read */
static void blk(hx_t *h) { au_warp_service((seq8_instance_t *)h->inst); hx_render(h, 1); }
static void wait_jobs(hx_t *h) {
    seq8_instance_t *I = (seq8_instance_t *)h->inst;
    for (int k = 0; k < 8000 && (song_jobs_busy(I) || au_slot(I, 4, I->tracks[4].active_clip)->state == 1); k++) {
        blk(h);
        usleep(200);                                    /* (a copy's sample loads on its own thread) */
    }
    HX_ASSERT(!song_jobs_busy(I), "the jobs never finished");
}
static void key3(hx_t *h, const char *k, int a, int b, int c, int n) {
    char v[64];
    if (n == 1) snprintf(v, sizeof v, "%d", a);
    else if (n == 2) snprintf(v, sizeof v, "%d %d", a, b);
    else snprintf(v, sizeof v, "%d %d %d", a, b, c);
    hx_set_param(h, k, v);
}
static char g_root[256];
static long g_heard;
#define MAXB 9000
static int16_t F[MAXB * 128], G[MAXB * 128];
/* the song from 0 for nb blocks, the Audio track's output (left); at >= 0:
 * key k sent at that block, the swap waited for in wall time as it plays */
static void take(hx_t *h, int16_t *out, int nb, int at, const char *k, const char *v) {
    seq8_instance_t *I = (seq8_instance_t *)h->inst;
    hx_stub_feed_reset();
    song_play_from(h, 0);
    for (int b = 0; b < nb; b++) {
        if (k && b == at) hx_set_param(h, k, v);
        blk(h);
        if (k && b >= at && song_jobs_busy(I)) usleep(300);
        const int16_t *x = hx_stub_feed_last(4);
        for (int f = 0; f < 128; f++) out[b * 128 + f] = x ? x[f * 2] : 0;
    }
    hx_set_param(h, "transport", "stop");
    for (int i = 0; i < 64; i++) blk(h);
    if (!k) fzg_add(out, (size_t)nb * 128 * sizeof *out);   /* (a take with a swap in it waits in wall time: not pinned) */
}

int main(int argc, char **argv) {
    const int s0 = argc > 1 ? atoi(argv[1]) : 1;
    int s1 = argc > 2 ? atoi(argv[2]) : 300;
    /* DBX_FUZZ_FAST=1 (the quick check of each refactor step): a tenth of the seeds */
    if (getenv("DBX_FUZZ_FAST") && argc <= 2) s1 = s0 + (s1 - s0) / 10;
    char pth[400];
    snprintf(g_root, sizeof g_root, "/tmp/hx_aucombfz_%d", (int)getpid());
    mkdir(g_root, 0775);
    snprintf(pth, sizeof pth, "%s/src", g_root); mkdir(pth, 0775);
    snprintf(pth, sizeof pth, "%s/proj", g_root); mkdir(pth, 0775);
    snprintf(pth, sizeof pth, "%s/proj/dAVEBOx", g_root); mkdir(pth, 0775);
    snprintf(pth, sizeof pth, "%s/src/ramp.wav", g_root); write_ramp(pth, 6.0, 1);
    snprintf(pth, sizeof pth, "%s/src/ramp8.wav", g_root); write_ramp(pth, 6.0, 8);
    int fails = 0, refused = 0, tried = 0;
    au_warp_manual = 1;                                 /* Warp by hand, one service a block: repeatable */
    for (int seed = s0; seed <= s1; seed++) {
        fzg_seed(seed);
        rs = (uint32_t)seed * 2654435761u;
        const int mode = (int)rnd(M_N);
        hx_t *h = hx_create(NULL);
        HX_NO_LEAD(h);
        seq8_instance_t *I = (seq8_instance_t *)h->inst;
        snprintf(I->state_path, sizeof I->state_path, "%s/proj/dAVEBOx/seq8sa-state.json", g_root);
        hx_set_param(h, "t4_convert_to_audio", "");
        int sd[2][3] = { { 0 } };
        for (int c = 0; c < 2; c++) {
            snprintf(pth, sizeof pth, "%d|%s/src/%s", c, g_root, c ? "ramp8.wav" : "ramp.wav");
            hx_set_param(h, "t4_au_pick", pth);
            for (int i = 0; i < 4000 && au_slot(I, 4, c)->state != 2; i++) { blk(h); usleep(500); }
            HX_ASSERT(au_slot(I, 4, c)->state == 2, "setup: a ramp did not load");
            char v[16];
            snprintf(v, sizeof v, "%d 0", c); hx_set_param(h, "t4_au_set_orig", v);
            snprintf(v, sizeof v, "%d %d", c, mode == M_VINTAGE ? 1 : mode == M_WARP ? 0 : 2); hx_set_param(h, "t4_au_set_sync", v);
            if (mode == M_FREE) { snprintf(v, sizeof v, "%d 1", c); hx_set_param(h, "t4_au_set_free", v); }
            if (mode == M_REMIX) {
                clip_pfx_params_t *pp = &I->tracks[4].clips[c].pfx_params;
                pp->rmx_on = 1; pp->rmx_type = (uint8_t)rnd(2); pp->rmx_var = (uint8_t)rnd(20); pp->rmx_rev = (uint8_t)rnd(100);
            }
#ifdef AUFZ_SD
            {   /* each clip a Shot or a Loop, its Dir, its length: a Shot over inside its region, a ping-pong's
                 * passes counted on through links that carry it on (a Free one has no length of its own to cut) */
                sd[c][0] = (int)rnd(2); sd[c][1] = (int)rnd(4); sd[c][2] = 4 * (1 + (int)rnd(4));
                snprintf(v, sizeof v, "%d %d", c, sd[c][0]); hx_set_param(h, "t4_au_set_shot", v);
                snprintf(v, sizeof v, "%d %d", c, sd[c][1]); hx_set_param(h, "t4_au_set_dir", v);
                I->tracks[4].active_clip = (uint8_t)c;
                snprintf(v, sizeof v, "%d", sd[c][2]); hx_set_param(h, "t4_clip_length", v); hx_render(h, 4);
                HX_ASSERT(I->tracks[4].clips[c].length == sd[c][2], "setup: the length did not take");
            }
#endif
        }
#ifdef AUFZ_SD
        I->tracks[4].active_clip = 0;
#endif
        song_note(h, 1, 0, 0, 60); song_note(h, 1, 0, 3, 64);
        song_note(h, 7, 2, 0, 40);
        char desc[600]; int dn = snprintf(desc, sizeof desc, "%s", MNAME[mode]);
#ifdef AUFZ_SD
        for (int c = 0; c < 2; c++) dn += snprintf(desc + dn, sizeof desc - dn, " c%d %s dir%d L%d", c, sd[c][0] ? "Shot" : "Loop", sd[c][1], sd[c][2]);
#endif
        const int nr = 2 + (int)rnd(3);
        int at = 4 * (int)rnd(2);
        for (int i = 0; i < nr; i++) {
            const int c = (int)rnd(2), len = 4 * (1 + (int)rnd(6)), mel = rnd(3) == 0;
            key3(h, "song_link", at, 4, c, 3);
            if (mel) key3(h, "song_link", at, 1, 0, 3);
            hx_set_param(h, "song_link_done", "");
            key3(h, "song_len", at, len, 0, 2);
            const int uq = rnd(3) == 0;
            if (uq) { key3(h, "song_unique", at, 0, 0, 1); wait_jobs(h); }
            dn += snprintf(desc + dn, sizeof desc - dn, " | r%d@%d+%d c%d%s%s", i, at, len, c, uq ? " u" : "", mel ? " +mel" : "");
            at += len + (rnd(2) ? 0 : 4 * (int)rnd(3));
        }
        const int end = at;
#ifdef AUFZ_SD
        if (rnd(2)) {                                   /* a split: its halves carry on, on the pass they were on */
            char v[16];
            const int p = 4 * (int)rnd((uint32_t)(end / 4));
            snprintf(v, sizeof v, "%d", p); hx_set_param(h, "song_split", v); wait_jobs(h);
            dn += snprintf(desc + dn, sizeof desc - dn, " | split %d", p);
        }
#endif
        key3(h, "song_link", end, 7, 2, 3); hx_set_param(h, "song_link_done", "");
        const int nsr = song_regions(h, g_sr) - 1;
        if (nsr < 2) { hx_destroy(h); continue; }
        const int nb = (int)((double)(end + 2) * 5512.5 / 128.0);
        HX_ASSERT(nb < MAXB, "a song too long for the capture");
        int i = (int)rnd((uint32_t)nsr), j = (int)rnd((uint32_t)nsr);
        if (i == j) j = (i + 1) % nsr;
        char v[32];
        snprintf(v, sizeof v, "%u %u", g_sr[i].start, g_sr[j].start);
        dn += snprintf(desc + dn, sizeof desc - dn, " | combine %s", v);
        take(h, F, nb, -1, NULL, NULL);
        long heard = 0;
        for (int x = 0; x < nb * 128; x++) heard += F[x] != 0;
        #ifndef AUFZ_SD                                         /* (a Shot is mostly silence: the count at the end) */
        HX_ASSERT(heard > nb * 128 / 8, "control: the Audio track is heard");
#endif
        g_heard += heard;
        const uint32_t seq = song_dg(h).jseq;
#ifdef AUFZ_UQ
        /* every linked region made unique, one at a time, each answered OK */
        int uerr = SONG_JOB_OK, nu = 0;
        for (int k = 0; k < song_regions(h, g_sr) && uerr == SONG_JOB_OK; k++) {
            if (g_sr[k].flags & SONG_SR_UNIQUE) continue;
            char u[16];
            snprintf(u, sizeof u, "%u", g_sr[k].start);
            const uint32_t q = song_dg(h).jseq;
            hx_set_param(h, "song_unique", u);
            wait_jobs(h);
            const song_dg_t d = song_dg(h);
            uerr = d.jseq == q + 1 ? d.err : -1;
            nu++;
        }
        dn += snprintf(desc + dn, sizeof desc - dn, " (made unique instead: %d)", nu);
        const int err = uerr;
        const uint32_t answers = uerr == SONG_JOB_OK ? 1 : song_dg(h).jseq - seq;    /* (as one answer, below) */
#else
        hx_set_param(h, "song_combine", v);
        wait_jobs(h);
        const song_dg_t dg = song_dg(h);
        const int err = dg.err;
        const uint32_t answers = dg.jseq - seq;
#endif
        tried++;
        if (answers != 1 || err != SONG_JOB_OK) {
            if (err == SONG_JOB_PARTS || err == SONG_JOB_UFULL) { refused++; hx_destroy(h); continue; }
            fails++; printf("  seed %d: answered %d (%u answers) —%s\n", seed, err, answers, desc); hx_destroy(h); continue;
        }
        take(h, G, nb, -1, NULL, NULL);
        int d = -1;
        int tol = 0;
#ifdef AUFZ_SD
        tol = mode == M_WARP;                           /* (the stretcher's clock, counted from another tick, rounds) */
#endif
        for (int x = 0; x < nb * 128 && d < 0; x++) if (abs(F[x] - G[x]) > tol) d = x;
        if (d >= 0) { fails++; printf("  seed %d: frame %d (step %.2f) is %d, %d before —%s\n", seed, d, d / 5512.5, G[d], F[d], desc); }
        hx_destroy(h);
    }
    printf("  audio combine fuzz %d..%d: %d failed of %d, %d refused (parts / SONG FULL), %ld frames heard\n", s0, s1, fails, tried, refused, g_heard);
    HX_ASSERT(fails == 0, "audio combine fuzz: every song sounds the same combined");
#ifdef AUFZ_UQ
    printf("PASS: song audio fuzz, every linked region made unique (seeds %d..%d, every play mode)\n", s0, s1);
#else
    printf("PASS: song combine audio fuzz (seeds %d..%d, every play mode)\n", s0, s1);
#endif
    return 0;
}
