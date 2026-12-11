/* tests/test_song_combine_slicer_fuzz.c — Combine, random songs on a Slicer
 * track (fixed seeds): a sample whose frames are told from their values, cut
 * into 2..16 even chops; two clips of random lengths, each step holding a
 * random chop (or none), some with their own pitch or Dir, REMIX on or off
 * (a random type, variation and reverse) on each clip; placed as two to four
 * regions (lengths on the beat, gaps between some, some made unique), a
 * melodic region beside them. The song plays, two of its regions are
 * combined (either order), it plays again, and the Slicer's output must be
 * frame for frame what it was.
 *
 * With SLFZ_UQ defined (test_song_combine_slicer_fuzz_uq.c) every linked
 * region is made unique instead of the Combine: a copy plays as its linked
 * region did (a Slicer's REMIX written into the copy, as Combine writes it).
 * Seeds: argv[1]..argv[2], default 1..300. */
#include "song_test_util.h"
#include "fuzz_golden.h"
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
static song_rb_region_t g_sr[SONG_RB_MAX];     /* the song-wide regions, as last read */
static void key3(hx_t *h, const char *k, int a, int b, int c, int n) {
    char v[64];
    if (n == 1) snprintf(v, sizeof v, "%d", a);
    else if (n == 2) snprintf(v, sizeof v, "%d %d", a, b);
    else snprintf(v, sizeof v, "%d %d %d", a, b, c);
    hx_set_param(h, k, v);
}
static char g_root[256];
/* SLFZ_HARD=1 (SLFZ_HARD_ON: test_song_combine_slicer_fuzz_hard.c): the
 * chops laid on the steps at their own places (micro-timed notes), ratchets,
 * and clips at a coarser step too. A Slicer's sound is a STEP's setting, and
 * these put two notes that sounded differently on one written step: a
 * ratchet's later hit or a note early for the next step (read with that
 * step's sound), a written-in REMIX's per-note flip, semitones and ROLL
 * level. Such a note carries its own sound in the copy (clip_t.xs). Seeds
 * 1..300: Combine 52 differed before that, 0 since. Make unique keeps the
 * clip's own step where it can, so a remixed note that rounds to another
 * source step's ratchet or Random needs the copy written finer (ur_rmx_tps;
 * seed 19 differed before it, 0 since — test_song_combine_slicer_fuzz_uq_hard.c). */
static int g_ratch, g_laid, g_roll;
static long g_heard, g_loaded;
#define MAXB 9000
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
    fzg_add(out, (size_t)nb * 128 * sizeof *out);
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

int main(int argc, char **argv) {
#ifdef SLFZ_SEEDS
    const int s0 = argc > 1 ? atoi(argv[1]) : 1;
    int s1 = argc > 2 ? atoi(argv[2]) : 1200;
#else
    const int s0 = argc > 1 ? atoi(argv[1]) : 1;
    int s1 = argc > 2 ? atoi(argv[2]) : 300;
#endif
    /* DBX_FUZZ_FAST=1 (the quick check of each refactor step): a tenth of the seeds */
    if (getenv("DBX_FUZZ_FAST") && argc <= 2) s1 = s0 + (s1 - s0) / 10;
    char pth[400];
    snprintf(g_root, sizeof g_root, "/tmp/hx_slcombfz_%d", (int)getpid());
    mkdir(g_root, 0775);
    snprintf(pth, sizeof pth, "%s/src", g_root); mkdir(pth, 0775);
    snprintf(pth, sizeof pth, "%s/proj", g_root); mkdir(pth, 0775);
    snprintf(pth, sizeof pth, "%s/proj/dAVEBOx", g_root); mkdir(pth, 0775);
    snprintf(pth, sizeof pth, "%s/src/ramp.wav", g_root); write_ramp(pth);
    int fails = 0, refused = 0, tried = 0, remixed = 0;
#ifndef SLFZ_HARD_ON
#define SLFZ_HARD_ON 0
#endif
    g_laid = SLFZ_HARD_ON || getenv("SLFZ_HARD") != NULL;
#ifndef SLFZ_ROLL_ON
#define SLFZ_ROLL_ON 0
#endif
    g_roll = SLFZ_ROLL_ON || getenv("SLFZ_ROLL") != NULL;
#ifdef SLFZ_RATCH
    g_ratch = 1;                                    /* (ratchets and coarse steps: Make unique writes them so) */
#else
    g_ratch = g_laid;
#endif
    for (int seed = s0; seed <= s1; seed++) {
#ifdef SLFZ_SEEDS
        {   /* only these seeds (unless given on the command line) */
            static const int only[] = { SLFZ_SEEDS };
            int in = argc > 1;
            for (size_t q = 0; q < sizeof only / sizeof only[0] && !in; q++) in = only[q] == seed;
            if (!in) continue;
        }
#endif
        fzg_seed(seed);
        rs = (uint32_t)seed * 2654435761u;
        for (int w = 0; w < 3; w++) (void)rnd(2);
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
        const int nch = 2 + (int)rnd(15);
        key3(h, "t5_au_set_even", AU_SLC, nch, 0, 2);
        HX_ASSERT(au_slot(I, 5, AU_SLC)->nslices == nch, "setup: the chops");
        char desc[700];
        int dn = snprintf(desc, sizeof desc, "%d chops", nch);
        for (int c = 0; c < 2; c++) {
            int len = 2 + (int)rnd(15);
            char k[64], v[32];
            int n = 0;
            /* (SLFZ_HARD: a quarter of the clips the chops laid on the steps
             * at their own places, Slicer's own layout) */
            const int laid = g_laid && rnd(4) == 0;
            if (laid) {
                snprintf(k, sizeof k, "%d", c);
                hx_set_param(h, "t5_au_chop", k);
                len = I->tracks[5].clips[c].length;
                n = I->tracks[5].clips[c].note_count;
            }
            for (int st = 0; st < len; st++) {
                if (laid || rnd(3) == 0) {
                    if (laid && rnd(4) == 0) {          /* (a laid step's own pitch) */
                        snprintf(k, sizeof k, "t5_c%d_step_%d_xsemi", c, st);
                        snprintf(v, sizeof v, "%d", (int)rnd(13) - 6);
                        hx_set_param(h, k, v);
                    }
                    continue;
                }
                snprintf(k, sizeof k, "t5_c%d_step_%d_toggle", c, st);
                snprintf(v, sizeof v, "%d 100", AU_NOTE_BASE + (int)rnd((uint32_t)nch));
                hx_set_param(h, k, v);
                n++;
                if (rnd(4) == 0) {                      /* the step's own pitch */
                    snprintf(k, sizeof k, "t5_c%d_step_%d_xsemi", c, st);
                    snprintf(v, sizeof v, "%d", (int)rnd(13) - 6);
                    hx_set_param(h, k, v);
                }
                if (rnd(6) == 0 && g_ratch) {                      /* a ratchet */
                    snprintf(k, sizeof k, "t5_c%d_step_%d_ratch", c, st);
                    snprintf(v, sizeof v, "%d", 2 + (int)rnd(3));
                    hx_set_param(h, k, v);
                }
                if (rnd(5) == 0) {                      /* the step's own Dir */
                    snprintf(k, sizeof k, "t5_c%d_step_%d_xrev", c, st);
                    snprintf(v, sizeof v, "%d", (int)rnd(2) ? AU_SDIR_REV : AU_SDIR_SLICE);
                    hx_set_param(h, k, v);
                }
            }
            snprintf(k, sizeof k, "t5_c%d_length", c);
            snprintf(v, sizeof v, "%d", len);
            hx_set_param(h, k, v);
            const int res = g_ratch && rnd(4) == 0 ? 2 + (int)rnd(4) : 1;   /* a coarser step: 1/8 .. 1 bar (a copy then writes finer steps) */
            if (res != 1) {
                snprintf(k, sizeof k, "t5_c%d_resolution", c);
                snprintf(v, sizeof v, "%d", res);
                hx_set_param(h, k, v);
            }
            clip_pfx_params_t *pp = &I->tracks[5].clips[c].pfx_params;
            const int rmx = rnd(2) == 0;
            if (rmx) {
                pp->rmx_on = 1; pp->rmx_type = (uint8_t)rnd(2); pp->rmx_var = (uint8_t)rnd(25); pp->rmx_rev = (uint8_t)rnd(100);
                /* (SLFZ_ROLL: a third of the remixes ROLL, their repeats at
                 * their own levels — off the random stream, so the songs are
                 * the same songs) */
                if (g_roll && (seed + c) % 3 == 0) { pp->rmx_roll = (uint8_t)(40 + (seed * 7 + c * 13) % 60); pp->rmx_rvel = 1; }
                remixed++;
            }
            dn += snprintf(desc + dn, sizeof desc - dn, " | c%d len %d x%d, %d notes%s%s", c, len, TPS_VALUES[res], n,
                           laid ? " (chops laid)" : "", rmx ? " REMIX" : "");
            if (rmx) dn += snprintf(desc + dn, sizeof desc - dn, " T%d V%d R%d%s", pp->rmx_type, pp->rmx_var, pp->rmx_rev, pp->rmx_roll ? " ROLL" : "");
        }
        song_note(h, 1, 0, 0, 60); song_note(h, 1, 0, 3, 64);
        song_note(h, 7, 2, 0, 40);
        const int nr = 2 + (int)rnd(3);
        int at = 4 * (int)rnd(2);
        for (int i = 0; i < nr; i++) {
            const int c = (int)rnd(2), len = 4 * (1 + (int)rnd(6)), mel = rnd(3) == 0;
            key3(h, "song_link", at, 5, c, 3);
            if (mel) key3(h, "song_link", at, 1, 0, 3);
            hx_set_param(h, "song_link_done", "");
            key3(h, "song_len", at, len, 0, 2);
            const int uq = rnd(3) == 0;
            if (uq) { key3(h, "song_unique", at, 0, 0, 1); wait_jobs(h); }
            dn += snprintf(desc + dn, sizeof desc - dn, " | r%d@%d+%d c%d%s%s", i, at, len, c, uq ? " u" : "", mel ? " +mel" : "");
            at += len + (rnd(2) ? 0 : 4 * (int)rnd(3));
        }
        const int end = at;
        key3(h, "song_link", end, 7, 2, 3); hx_set_param(h, "song_link_done", "");
        const int nsr = song_regions(h, g_sr) - 1;
        if (nsr < 2) { hx_destroy(h); continue; }
        const int nb = (int)((double)(end + 2) * 5512.5 / 128.0);
        HX_ASSERT(nb < MAXB, "a song too long for the capture");
        int i = (int)rnd((uint32_t)nsr), j = (int)rnd((uint32_t)nsr);
        if (i == j) j = (i + 1) % nsr;
        char v[32];
        snprintf(v, sizeof v, "%u %u", g_sr[i].start, g_sr[j].start);
        take(h, F, nb);
        long heard = 0;
        for (int x = 0; x < nb * 128; x++) heard += F[x] != 0;
        g_heard += heard;
        const uint32_t seq = song_dg(h).jseq;
#ifdef SLFZ_UQ
        int err = SONG_JOB_OK, nu = 0;
        for (int k = 0; k < song_regions(h, g_sr) && err == SONG_JOB_OK; k++) {
            if (g_sr[k].flags & SONG_SR_UNIQUE) continue;
            char u[16];
            snprintf(u, sizeof u, "%u", g_sr[k].start);
            const uint32_t q = song_dg(h).jseq;
            hx_set_param(h, "song_unique", u);
            wait_jobs(h);
            const song_dg_t d = song_dg(h);
            err = d.jseq == q + 1 ? d.err : -1;
            nu++;
        }
        dn += snprintf(desc + dn, sizeof desc - dn, " | made unique instead: %d", nu);
        const int answers = err == SONG_JOB_OK ? 1 : 0;
        (void)seq;
#else
        dn += snprintf(desc + dn, sizeof desc - dn, " | combine %s", v);
        hx_set_param(h, "song_combine", v);
        wait_jobs(h);
        const song_dg_t dg = song_dg(h);
        const int err = dg.err;
        const int answers = (int)(dg.jseq - seq);
#endif
        tried++;
        if (answers != 1 || err != SONG_JOB_OK) {
            if (err == SONG_JOB_UFULL || err == SONG_JOB_LANES) { refused++; hx_destroy(h); continue; }
            fails++; printf("  seed %d: answered %d (%d answers) — %s\n", seed, err, answers, desc); hx_destroy(h); continue;
        }
        take(h, G, nb);
        int d = -1;
        for (int x = 0; x < nb * 128 && d < 0; x++) if (F[x] != G[x]) d = x;
        if (d >= 0) {
            fails++;
            printf("  seed %d: frame %d (step %.2f) is %d, %d before — %s\n", seed, d, d / 5512.5, G[d], F[d], desc);
        }
        /* saved and loaded, every copy's notes keep their own sounds
         * (clip_t.xs, a note's sixth field) — not played after: the fuzz's
         * hand-made Session clips do not all survive a load */
        if ((seed & 3) == 0) {
            static note_t kn[64][256]; static uint8_t kx[64][CLIP_XS][5]; static int kc[64], kxn[64];
            for (int r = 0; r < SONG_ROWS; r++) {
                const clip_t *cl = &I->tracks[5].clips[CLIP_HID0 + r];
                kc[r] = cl->note_count < 256 ? cl->note_count : 256; kxn[r] = cl->xs_n;
                memcpy(kn[r], cl->notes, (size_t)kc[r] * sizeof(note_t)); memcpy(kx[r], cl->xs, sizeof kx[r]);
            }
            song_save_blob(I, song_blob);
            song_load_blob(I, song_blob);
            for (int r = 0; r < SONG_ROWS; r++) {
                if (!((song_hid_mask(&I->song) >> r) & 1u)) continue;   /* internal: the hidden rows the song keeps (song_hid_mask) have no read-back */
                const clip_t *cl = &I->tracks[5].clips[CLIP_HID0 + r];
                int bad = cl->xs_n != kxn[r] || memcmp(cl->xs, kx[r], (size_t)kxn[r] * 5);
                for (int q = 0, m = 0; q < kc[r] && !bad; q++) {
                    if (!kn[r][q].active) continue;
                    while (m < cl->note_count && !cl->notes[m].active) m++;
                    bad = m >= cl->note_count || cl->notes[m].tick != kn[r][q].tick || cl->notes[m].pad[0] != kn[r][q].pad[0];
                    m++;
                }
                if (bad) { fails++; printf("  seed %d: row %d's notes' own sounds not as they were after a load\n", seed, r); }
                g_loaded += kxn[r];
            }
        }
        hx_destroy(h);
    }
    printf("  slicer %s fuzz %d..%d: %d failed of %d, %d refused, %d clips remixed, %ld frames heard, %ld own sounds saved and loaded\n",
#ifdef SLFZ_UQ
           "make-unique",
#else
           "combine",
#endif
           s0, s1, fails, tried, refused, remixed, g_heard, g_loaded);
    HX_ASSERT(g_heard > 0, "control: the Slicer is heard");
    HX_ASSERT(fails == 0, "slicer fuzz: every song sounds the same after");
    printf("PASS: song %s slicer fuzz (seeds %d..%d)\n",
#ifdef SLFZ_UQ
           "make-unique",
#else
           "combine",
#endif
           s0, s1);
    return 0;
}
