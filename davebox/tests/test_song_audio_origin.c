/* tests/test_song_audio_origin.c — an Audio track's unique copy is its span,
 * as every other track type's: from where the span starts in the audio (its
 * ORIGIN), as long as the region. With a ramp sample (frame i holds i % 30000,
 * played as recorded) in each play mode — Loop (Sync Pitch at the sample's
 * own Tempo), Vintage, Warp (at its own tempo: the stretcher copies), REMIX
 * and Free:
 *   - a lengthened unique region repeats exactly its own frames;
 *   - each half of a Split repeats only itself;
 *   - Make unique and Split while the song plays are frame-identical, and the
 *     region's edge carries the voice on;
 *   - a copy of a lengthened copy (split, insert, overwrite) plays nothing
 *     from outside its span; under a song loop round it, neither;
 *   - its automation lanes play as in its linked region and repeat with it;
 *   - Free follows its linked region at any tempo and Speed;
 *   - off the sample's own tempo a split song is its linked region, frame for
 *     frame; ping-pong hand-overs and an edge during a Warp anchor's wait;
 *   - the origin round-trips save / load, and a project with no song saves no
 *     origin at all;
 *   - (Loop (Pitch), Free) a region launching the clip again starts on its
 *     tick's frame, the sample before it untouched until then. */
#include "song_test_util.h"
#include <sys/stat.h>
#include <unistd.h>
#include <stdlib.h>

enum { M_PITCH, M_VINTAGE, M_WARP, M_REMIX, M_FREE, M_N };
static const char *const MNAME[M_N] = { "Loop (Pitch)", "Vintage", "Warp", "REMIX", "Free" };

static void put_le16(FILE *f, int v) { fputc(v & 255, f); fputc((v >> 8) & 255, f); }
static void put_le32(FILE *f, uint32_t v) { put_le16(f, (int)(v & 0xFFFF)); put_le16(f, (int)(v >> 16)); }
/* mono 16-bit 44.1 kHz, `secs`: frame i holds i % 30000 */
static void write_ramp(const char *path, double secs) {
    FILE *f = fopen(path, "wb");
    uint32_t n = (uint32_t)(44100 * secs), i;
    fwrite("RIFF", 1, 4, f); put_le32(f, 36 + n * 2); fwrite("WAVEfmt ", 1, 8, f);
    put_le32(f, 16); put_le16(f, 1); put_le16(f, 1); put_le32(f, 44100); put_le32(f, 88200);
    put_le16(f, 2); put_le16(f, 16);
    fwrite("data", 1, 4, f); put_le32(f, n * 2);
    for (i = 0; i < n; i++) put_le16(f, (int)(i % 30000));
    fclose(f);
}
/* frame i holds i / 8: unique to 8 frames over the whole 4 s (a span's frames can be told) */
static void write_ramp8(const char *path, double secs) {
    FILE *f = fopen(path, "wb");
    uint32_t n = (uint32_t)(44100 * secs), i;
    fwrite("RIFF", 1, 4, f); put_le32(f, 36 + n * 2); fwrite("WAVEfmt ", 1, 8, f);
    put_le32(f, 16); put_le16(f, 1); put_le16(f, 1); put_le32(f, 44100); put_le32(f, 88200);
    put_le16(f, 2); put_le16(f, 16);
    fwrite("data", 1, 4, f); put_le32(f, n * 2);
    for (i = 0; i < n; i++) put_le16(f, (int)(i / 8));
    fclose(f);
}
static void wait_jobs(hx_t *h) {
    seq8_instance_t *I = (seq8_instance_t *)h->inst;
    for (int k = 0; k < 8000 && (song_jobs_busy(I) || au_slot(I, 4, I->tracks[4].active_clip)->state == 1); k++) {
        hx_render(h, 1);
        usleep(200);                                   /* (a copy's sample loads on its own thread) */
    }
    HX_ASSERT(!song_jobs_busy(I), "the jobs never finished");
}
/* Split here as it was before Josh's 2026-12-03 ruling (a linked region's
 * halves are now both links): the split, then its second half made a copy
 * if it came out linked — what these copies' tests are about. */
static void split_u(hx_t *h, const char *at) {
    song_rb_region_t sr[SONG_RB_MAX];
    hx_set_param(h, "song_split", at);
    wait_jobs(h);
    const uint32_t c = (uint32_t)atoi(at) - (uint32_t)atoi(at) % 4u;
    const int n = song_regions(h, sr);
    for (int k = 0; k < n; k++)
        if (sr[k].start == c && !(sr[k].flags & SONG_SR_UNIQUE)) { hx_set_param(h, "song_unique", at); wait_jobs(h); break; }
}
static void key(hx_t *h, const char *k, const char *fmt, int a, int b, int c) {
    char v[64];
    snprintf(v, sizeof v, fmt, a, b, c);
    hx_set_param(h, k, v);
}
/* track 4's entry at step start as the UI reads it (song_rg_4 + song_rgx_4),
 * NULL: none. Each call fills the next of a few buffers, so the two or three
 * a check holds at once stay apart. */
static const song_rb_entry_t *rg_at(hx_t *h, uint32_t start) {
    static song_rb_entry_t pool[8];
    static int next;
    song_rb_entry_t *e = &pool[next++ & 7];
    return song_entry_at(h, 4, start, e) >= 0 ? e : NULL;
}
#define RB_LINKED(e) ((e)->slot >= 0)                  /* a link (it plays a Session slot), not a copy */

static char g_root[256];
static int g_mode;
static const char *g_smp = "ramp.wav";                 /* (ramp8.wav: a frame told from its value) */
static hx_t *rig(void) {
    char pth[400];
    au_warp_manual = 1;                                /* Warp by hand, one service a block: repeatable */
    hx_t *h = hx_create(NULL);
    HX_NO_LEAD(h);
    seq8_instance_t *I = (seq8_instance_t *)h->inst;
    snprintf(I->state_path, sizeof I->state_path, "%s/proj/dAVEBOx/seq8sa-state.json", g_root);
    hx_set_param(h, "t4_convert_to_audio", "");
    snprintf(pth, sizeof pth, "0|%s/src/%s", g_root, g_smp);
    hx_set_param(h, "t4_au_pick", pth);
    for (int i = 0; i < 4000 && au_slot(I, 4, 0)->state != 2; i++) { hx_render(h, 1); usleep(500); }
    HX_ASSERT(au_slot(I, 4, 0)->state == 2, "setup: the ramp did not load");
    hx_set_param(h, "t4_au_set_orig", "0 0");          /* its Tempo the project's: as recorded */
    hx_set_param(h, "t4_au_set_sync", g_mode == M_VINTAGE ? "0 1" : g_mode == M_WARP ? "0 0" : "0 2");
    if (g_mode == M_FREE) hx_set_param(h, "t4_au_set_free", "0 1");
    if (g_mode == M_REMIX) {                           /* REMIX: a reversing pattern, so its bars matter */
        clip_pfx_params_t *pp = &I->tracks[4].clips[0].pfx_params;
        pp->rmx_on = 1; pp->rmx_type = 1; pp->rmx_var = 3; pp->rmx_rev = 60;
    }
    song_note(h, 7, 2, 0, 40);                         /* (a region after, on another track) */
    return h;
}
/* one block, the stretcher serviced before it as its thread would */
static void blk(hx_t *h) {
    au_warp_service((seq8_instance_t *)h->inst);
    hx_render(h, 1);
}
#define MAXB 6400
static int16_t F[MAXB * 128], G[MAXB * 128];
static int g_bpm_at = -1, g_bpm_back = -1;             /* take(): the tempo to 97 BPM at this block, back to 120 at that */
/* play the song from 0 for `nb` blocks into out (mono: the left channel) */
static void take(hx_t *h, int16_t *out, int nb, int at, const char *k, const char *v, int *swapped) {
    seq8_instance_t *I = (seq8_instance_t *)h->inst;
    hx_stub_feed_reset();
    song_play_from(h, 0);
    if (swapped) *swapped = -1;
    for (int b = 0; b < nb; b++) {
        if (k && b == at) hx_set_param(h, k, v);
        if (b == g_bpm_at) hx_set_param(h, "bpm", "97");
        if (b == g_bpm_back) hx_set_param(h, "bpm", "120");
        blk(h);
        if (k && swapped && b >= at && *swapped < 0 && !song_jobs_busy(I)) *swapped = b;
        if (k && b >= at && swapped && *swapped < 0) usleep(300);
        const int16_t *x = hx_stub_feed_last(4);
        for (int f = 0; f < 128; f++) out[b * 128 + f] = x ? x[f * 2] : 0;
    }
    hx_set_param(h, "transport", "stop");
    for (int i = 0; i < 64; i++) blk(h);
}
#define SPAN 88200                                     /* 16 steps at 120 BPM, frames */
/* out[a + x] == out[b + x] for x in [lo, hi) — the frames a region repeats */
static int g_tol, g_dev;                               /* Warp: frames its drift trim may move a pass by; the most seen */
static int g_nb;                                       /* a frame may be its neighbour's (a piece landing a frame either way) */
static void repeats(const int16_t *out, int a, int b, int lo, int hi, const char *what) {
    int same = 0;
    char m[200];
    for (int x = lo; x < hi; x++) {
        int d = out[a + x] - out[b + x];
        for (int k = -g_nb; k <= g_nb && d; k++) {
            const int e = out[a + x + k] - out[b + x];
            if ((e < 0 ? -e : e) < (d < 0 ? -d : d)) d = e;
        }
        if (d > g_dev) g_dev = d;
        if (-d > g_dev) g_dev = -d;
        if (d > g_tol || d < -g_tol) {
            snprintf(m, sizeof m, "%s (%s): frame %d of the repeat is %d, its first pass %d", what, MNAME[g_mode], x, out[b + x], out[a + x]);
            HX_ASSERT(0, m);
        }
        same += out[a + x] != 0;
    }
    snprintf(m, sizeof m, "%s (%s): silent", what, MNAME[g_mode]);
    HX_ASSERT(same > (hi - lo) / 2, m);
}

/* take(), with Warp anchored afresh before block `ab` (as a drift snap does:
 * it waits AU_WARP_LEAD for its first frame) */
static void take_anchor(hx_t *h, int16_t *out, int nb, int ab) {
    seq8_instance_t *I = (seq8_instance_t *)h->inst;
    hx_stub_feed_reset();
    song_play_from(h, 0);
    for (int b = 0; b < nb; b++) {
        if (b == ab) {
            au_warp_trk_t *w = &I->au_trk[4].w;
            au_warper_t *X = (au_warper_t *)I->au_warper;
            const double L = X->trk[4]->cmd.L, fpt = X->trk[4]->cmd.fpt;
            au_warp_anchor(w, au_wrap(w->tick + AU_WARP_LEAD / fpt, L), w->clip, 1, L);
        }
        blk(h);
        const int16_t *x = hx_stub_feed_last(4);
        for (int f = 0; f < 128; f++) out[b * 128 + f] = x ? x[f * 2] : 0;
    }
    hx_set_param(h, "transport", "stop");
    for (int i = 0; i < 64; i++) blk(h);
}

/* G[x] as F[x], exactly (kept a function: its call sites name the frame span) */
static int same_at(const int16_t *F, const int16_t *G, int x, int n) {
    (void)n;
    return F[x] == G[x];
}

int main(void) {
    char pth[400];
    snprintf(g_root, sizeof g_root, "/tmp/hx_auorg_%d", (int)getpid());
    mkdir(g_root, 0775);
    snprintf(pth, sizeof pth, "%s/src", g_root); mkdir(pth, 0775);
    snprintf(pth, sizeof pth, "%s/proj", g_root); mkdir(pth, 0775);
    snprintf(pth, sizeof pth, "%s/proj/dAVEBOx", g_root); mkdir(pth, 0775);
    snprintf(pth, sizeof pth, "%s/src/ramp.wav", g_root); write_ramp(pth, 4.0);
    snprintf(pth, sizeof pth, "%s/src/ramp8.wav", g_root); write_ramp8(pth, 4.0);

    /* ---- a region the song launches while the track's sample sounds — the
     * same clip again, its first region stopping partway into it — starts
     * on its tick's frame: the sample before it plays on, untouched, up to
     * that frame (it used to be let go at the top of the block), and in
     * Loop (Pitch) the sample starts again from the top (it used to play on
     * where it was). Against the same song with the first region running on
     * instead: the two are the same up to the launch tick exactly. ---- */
    for (int md = 0; md < 2; md++) {
        char m[200];
        g_mode = md ? M_FREE : M_PITCH;
        hx_t *h = rig();
        const int NB = 22 * 5512 / 128;
        for (int run = 0; run < 2; run++) {
            hx_set_param(h, "song_clear", "");
            key(h, "song_link", "%d %d %d", 0, 4, 0); hx_set_param(h, "song_link_done", "");
            hx_set_param(h, "song_len", run ? "0 12" : "0 20");
            if (run) { key(h, "song_link", "%d %d %d", 12, 4, 0); hx_set_param(h, "song_link_done", ""); hx_set_param(h, "song_len", "12 8"); }
            take(h, run ? G : F, NB, -1, NULL, NULL, NULL);
        }
        int k = -1, d = -1;
        for (int x = 0; x < NB * 128 && k < 0; x++) if (F[x]) k = x - 1;      /* (the ramp's frame 0 is 0) */
        for (int x = 0; x < NB * 128 && d < 0; x++) if (F[x] != G[x]) d = x;
        const int want = k + 12 * 5512 + 6;                                    /* step 12's tick: 66150 frames on */
        snprintf(m, sizeof m, "%s: a region launched again starts on its tick's frame %d, the sample before it untouched until then (first change at %d)",
                 MNAME[g_mode], want, d);
        HX_ASSERT(k >= 0 && d >= want && d <= want + 2, m);
        if (g_mode == M_PITCH) {
            snprintf(m, sizeof m, "%s: a region launched again plays its sample from the top (%d, %d frames on)", MNAME[g_mode], G[want + 64], 64);
            HX_ASSERT(G[want + 64] <= 64, m);
        }
        hx_destroy(h);
    }

    /* ---- Free at another Speed, and another tempo: a copy plays what its
     * linked region would play over its span (its source's Free, from where
     * that would be at the span's start, at this tempo and Speed) — a split's
     * second half frame for frame as the linked region, carried on at the
     * edge; made longer it repeats exactly that, starting again on the tick
     * its own loop comes round on (not a tick early, no blip before) ---- */
    for (int sp = 0; sp < 3; sp++) {                              /* 150 %, 50 %, 100 % at 97 BPM: Tape */
        g_mode = M_FREE;
        hx_t *h = rig();
        char m[200];
        if (sp == 2) hx_set_param(h, "bpm", "97");
        else hx_set_param(h, "t4_au_set_speed", sp ? "0 500" : "0 1500");
        const double fs = sp == 2 ? 5512.5 * 120.0 / 97.0 : 5512.5;   /* frames a step */
        const int NB = (int)(40 * fs / 128);
        key(h, "song_link", "%d %d %d", 0, 4, 0); hx_set_param(h, "song_link_done", "");
        hx_set_param(h, "song_len", "0 40");
        take(h, F, NB, -1, NULL, NULL, NULL);
        split_u(h, "16");
        wait_jobs(h);
        take(h, G, NB, -1, NULL, NULL, NULL);
        for (int x = 0; x < NB * 128; x++)
            if (F[x] != G[x]) {
                snprintf(m, sizeof m, "Free (%s): a split's second half, frame %d is %d, %d linked (the edge at %.0f)",
                         sp == 2 ? "97 BPM" : sp ? "50%" : "150%", x, G[x], F[x], 16 * fs);
                HX_ASSERT(0, m);
            }
        hx_set_param(h, "song_len", "16 72");                     /* made longer: three times its 24 steps */
        const int NB2 = (int)(88 * fs / 128) + 4;
        take(h, G, NB2, -1, NULL, NULL, NULL);
        {
            const double a2 = 16 * fs + 24 * fs, a3 = 16 * fs + 48 * fs;   /* its second and third passes */
            const int spn = (int)(24 * fs);
            /* (audio sounds a tick after its tick, a Session clip's too: from
             * each pass's top the one before plays on that long, then fades
             * over 64 frames — the same in both, so frame for frame from the
             * top to the very end: a start a tick early, or a blip before
             * it, shows) */
            for (int x = 0; x < spn - 2; x++) {
                const int ia = (int)(a2 + 0.5) + x, ib = (int)(a3 + 0.5) + x;
                if (G[ia] != G[ib] && (G[ia] - G[ib] > 1 || G[ib] - G[ia] > 1)) {
                    snprintf(m, sizeof m, "Free (%s) made longer: frame %d of its third pass is %d, its second %d",
                             sp == 2 ? "97 BPM" : sp ? "50%" : "150%", x, G[ib], G[ia]);
                    HX_ASSERT(0, m);
                }
            }
            /* ...and its first pass (carried on from the linked half) the
             * same once its start again has sounded (before it: the tails of
             * what came before them, which differ) */
            /* (where a tick is not a whole frame — 97 BPM — each start lands
             * on its tick's frame, as a Session clip's launch does, and the
             * passes' tops here are rounded to frames too: two passes may sit
             * up to two frames apart — within those neighbours) */
            for (int x = (int)(fs / 24) + 72; x < spn - 2; x++) {
                const int ia = (int)(16 * fs + 0.5) + x, ib = (int)(a2 + 0.5) + x;
                int lo = G[ia], hi = G[ia];
                if (sp == 2) for (int d = -2; d <= 2; d++) { if (G[ia + d] < lo) lo = G[ia + d]; if (G[ia + d] > hi) hi = G[ia + d]; }
                if (G[ib] < lo - 1 || G[ib] > hi + 1) {
                    snprintf(m, sizeof m, "Free (%s) made longer: frame %d of its second pass is %d, its first %d",
                             sp == 2 ? "97 BPM" : sp ? "50%" : "150%", x, G[ib], G[ia]);
                    HX_ASSERT(0, m);
                }
            }
        }
        hx_destroy(h);
    }

    /* ---- a Free copy whose span runs past the audio's end: it plays what
     * the linked region played there — its source comes round to Start, and
     * so does it — and made longer repeats exactly that span ---- */
    {
        g_mode = M_FREE;
        hx_t *h = rig();
        const int NB = 40 * 5512 / 128;
        key(h, "song_link", "%d %d %d", 0, 4, 0); hx_set_param(h, "song_link_done", "");
        hx_set_param(h, "song_len", "0 40");                     /* the clip (and the sample) end at 32 */
        take(h, F, NB, -1, NULL, NULL, NULL);
        split_u(h, "16");                     /* [16,40): 16 steps to the end, 8 from Start */
        wait_jobs(h);
        const song_rb_entry_t *rb = rg_at(h, 16);
        HX_ASSERT(rb && !RB_LINKED(rb), "setup: a Free copy across the sample's end");
        take(h, G, NB, -1, NULL, NULL, NULL);
        for (int x = 0; x < NB * 128; x++)
            if (F[x] != G[x]) {
                char m[160];
                snprintf(m, sizeof m, "a Free copy across the sample's end: frame %d is %d, %d linked (the end at %d)", x, G[x], F[x], 2 * SPAN);
                HX_ASSERT(0, m);
            }
        hx_set_param(h, "song_len", "16 72");                    /* round three times */
        take(h, G, (16 * 5512 + 72 * 5512) / 128 + 4, -1, NULL, NULL, NULL);
        {
            const int sp24 = 24 * 5512 + 12;                     /* 24 steps, frames */
            for (int x = 300; x < sp24 - 300; x++)
                if (G[SPAN + sp24 + x] != G[SPAN + 2 * sp24 + x]) {
                    char m[160];
                    snprintf(m, sizeof m, "a Free copy across the sample's end made longer: frame %d of its third pass is %d, its second %d",
                             x, G[SPAN + 2 * sp24 + x], G[SPAN + sp24 + x]);
                    HX_ASSERT(0, m);
                }
        }
        hx_destroy(h);
    }

    for (g_mode = 0; g_mode < M_N; g_mode++) {
        char m[200];
        int ctl = 0;
        g_tol = 0;
        if (g_mode == M_WARP) {
            /* Warp's control: a Session clip's own loop, a bar, round three
             * times — how close the stretcher (trimming its drift as it goes)
             * repeats on its own: a copy must repeat no worse (measured: to
             * the frame, both), never play on into the source's next bar */
            hx_t *h = rig();
            seq8_instance_t *I = (seq8_instance_t *)h->inst;
            I->tracks[4].clips[0].length = 16;
            key(h, "song_link", "%d %d %d", 0, 4, 0); hx_set_param(h, "song_link_done", "");
            hx_set_param(h, "song_len", "0 48");
            take(h, F, 3 * SPAN / 128 + 8, -1, NULL, NULL, NULL);
            g_tol = 1 << 20; g_dev = 0;
            repeats(F, SPAN, 2 * SPAN, 600, SPAN - 600, "Warp's control: a Session clip's own loop");
            ctl = g_dev;
            printf("Warp: a Session clip's own loop repeats within %d frames\n", ctl);
            g_tol = ctl;
            hx_destroy(h);
        }
        (void)ctl;
        /* ---- a lengthened unique region repeats its own span ---- */
        {
            hx_t *h = rig();
            seq8_instance_t *I = (seq8_instance_t *)h->inst;
            key(h, "song_link", "%d %d %d", 0, 4, 0); hx_set_param(h, "song_link_done", "");
            hx_set_param(h, "song_len", "0 16");      /* the clip's first bar (it is two) */
            hx_set_param(h, "song_unique", "0");
            wait_jobs(h);
            const song_rb_entry_t *r = rg_at(h, 0);
            HX_ASSERT(r && !RB_LINKED(r), "setup: unique");
            const au_clip_t *a = au_slot(I, 4, CLIP_HID0 + r->row);
            const clip_t *cl = &I->tracks[4].clips[CLIP_HID0 + r->row];
            snprintf(m, sizeof m, "Make unique (%s): origin %u, its source %u, its loop %u ticks", MNAME[g_mode], a->osat[0], a->olen, (unsigned)cl->length * cl->ticks_per_step);
            HX_ASSERT(a->olen == 32u * TICKS_PER_STEP && a->osat[0] == 0 && (uint32_t)cl->length * cl->ticks_per_step == 16u * TICKS_PER_STEP && r->off == 0, m);
            hx_set_param(h, "song_len", "0 48");      /* made longer: three times its span */
            take(h, F, 3 * SPAN / 128 + 8, -1, NULL, NULL, NULL);
            /* (the second pass against the third: Warp's first frames wait for
             * the stretcher's lead; Free starts again from its span's start
             * each time its loop comes round, so it too plays only its own) */
            repeats(F, SPAN, 2 * SPAN, 600, SPAN - 600, "a lengthened unique region");
            hx_destroy(h);
        }
        /* ---- each half of a split repeats only itself ---- */
        {
            hx_t *h = rig();
            seq8_instance_t *I = (seq8_instance_t *)h->inst;
            key(h, "song_link", "%d %d %d", 0, 4, 0); hx_set_param(h, "song_link_done", "");
            hx_set_param(h, "song_len", "0 32");
            hx_set_param(h, "song_unique", "0");
            wait_jobs(h);
            split_u(h, "16");
            wait_jobs(h);
            const song_rb_entry_t *r1 = rg_at(h, 0), *r2 = rg_at(h, 16);
            HX_ASSERT(r1 && r2 && !RB_LINKED(r1) && !RB_LINKED(r2) && r1->row != r2->row, "setup: two halves");
            const au_clip_t *a1 = au_slot(I, 4, CLIP_HID0 + r1->row), *a2 = au_slot(I, 4, CLIP_HID0 + r2->row);
            snprintf(m, sizeof m, "Split (%s): origins %u / %u", MNAME[g_mode], a1->osat[0], a2->osat[0]);
            HX_ASSERT(a1->osat[0] == 0 && a2->osat[0] == 16u * TICKS_PER_STEP && a1->olen == a2->olen && a1->olen, m);
            hx_set_param(h, "song_len", "16 48");     /* the second half made longer */
            take(h, F, 4 * SPAN / 128 + 8, -1, NULL, NULL, NULL);
            if (g_mode != M_FREE) {
                repeats(F, 2 * SPAN, 3 * SPAN, 600, SPAN - 600, "a split's second half made longer");
                snprintf(m, sizeof m, "Split (%s): the second half repeats the first", MNAME[g_mode]);
                HX_ASSERT(F[2 * SPAN + 4000] != F[4000], m);
            }
            /* ---- save / load (one instance at a time: the harness's) ---- */
            if (g_mode == M_PITCH) {
                static char blob[SONG_BLOB_MAX];
                struct { int c; uint32_t org, olen, ols; uint16_t len, tps; } was[8];
                int nw = 0;
                song_rb_entry_t l[SONG_RB_MAX];
                const int ln = song_entries(h, 4, l);
                for (int i = 0; i < ln && nw < 8; i++) {
                    const int c = CLIP_HID0 + l[i].row;
                    const au_clip_t *x = au_slot(I, 4, c);
                    was[nw].c = c; was[nw].org = x->osat[0]; was[nw].olen = x->olen; was[nw].ols = x->ols;
                    was[nw].len = I->tracks[4].clips[c].length; was[nw].tps = I->tracks[4].clips[c].ticks_per_step;
                    nw++;
                }
                song_save_blob(I, blob);
                HX_ASSERT(strstr(blob, " ol=768 ob=0 fb=0 sa0=0 sl0=384") && strstr(blob, " ol=768 ob=0 fb=0 sa0=384 sl0=384"), "the origins were not saved");
                hx_destroy(h);
                h = rig();
                I = (seq8_instance_t *)h->inst;
                song_load_blob(I, blob);
                for (int i = 0; i < nw; i++) {
                    const au_clip_t *y = au_slot(I, 4, was[i].c);
                    HX_ASSERT(y->osat[0] == was[i].org && y->olen == was[i].olen && y->ols == was[i].ols
                              && I->tracks[4].clips[was[i].c].length == was[i].len
                              && I->tracks[4].clips[was[i].c].ticks_per_step == was[i].tps,
                              "a copy's origin or span did not round-trip");
                }
                hx_destroy(h);
                /* no song: no origin saved (an older build reads the file as before) */
                h = rig();
                song_save_blob((seq8_instance_t *)h->inst, blob);
                HX_ASSERT(!strstr(blob, " sa0=") && !strstr(blob, " ol="), "a project with no song saved an origin");
            }
            hx_destroy(h);
        }
        /* ---- a split's second half entered directly plays from its origin:
         * as it does when the song plays into it from the top (Warp: the
         * frame under its clock, the screen's playhead; Free: its first
         * frame) ---- */
        {
            hx_t *h = rig();
            seq8_instance_t *I = (seq8_instance_t *)h->inst;
            key(h, "song_link", "%d %d %d", 0, 4, 0); hx_set_param(h, "song_link_done", "");
            hx_set_param(h, "song_len", "0 32");
            hx_set_param(h, "song_unique", "0");
            wait_jobs(h);
            split_u(h, "16");
            wait_jobs(h);
            take(h, F, 2 * SPAN / 128 + 8, -1, NULL, NULL, NULL);          /* from the top, into it */
            hx_stub_feed_reset();
            song_play_from(h, 16);
            int first = -1, pos_ok = g_mode != M_WARP;
            for (int b = 0; b < SPAN / 128; b++) {
                blk(h);
                const int16_t *x = hx_stub_feed_last(4);
                for (int f = 0; f < 128; f++) {
                    G[b * 128 + f] = x ? x[f * 2] : 0;
                    if (first < 0 && x && x[f * 2]) first = x[f * 2];
                }
                if (!pos_ok && b > 400 && I->au_trk[4].w.on && I->au_trk[4].w.state == AU_WARP_PLAY) {
                    char v[64];
                    unsigned fr = 0;
                    int on = 0;
                    hx_get_param(h, "t4_au_pos", v, sizeof v);
                    sscanf(v, "%d %u", &on, &fr);
                    const double want = (16.0 * TICKS_PER_STEP + I->au_trk[4].w.tick) * 229.6875;
                    snprintf(m, sizeof m, "Warp: the playhead reads frame %u, its clock is at %.0f (from its origin)", fr, want);
                    HX_ASSERT(on && fr + 300.0 > want && fr < want + 300.0, m);
                    pos_ok = 1;
                }
            }
            hx_set_param(h, "transport", "stop");
            for (int i = 0; i < 64; i++) blk(h);
            HX_ASSERT(pos_ok, "Warp: never played (the playhead check)");
            if (g_mode == M_FREE) {
                /* Free starts where its span starts (frame 88200: 28200) */
                snprintf(m, sizeof m, "Free: a split's second half entered at its start begins at %d, not its origin", first);
                HX_ASSERT(first >= 28200 - 256 && first < 28200 + 600, m);
            } else if (g_mode != M_WARP) {
                for (int x = 2000; x < SPAN - 2000; x++)
                    if (G[x] != F[SPAN + x]) {
                        snprintf(m, sizeof m, "a split's second half entered at its start (%s): frame %d is %d, %d played into from the top",
                                 MNAME[g_mode], x, G[x], F[SPAN + x]);
                        HX_ASSERT(0, m);
                    }
            }
            hx_destroy(h);
        }
        /* ---- Dir ping-pong: a copy's passes are its source's, counted from
         * where its span starts there ---- */
        if (g_mode != M_FREE) {
            /* control: the Session clip's own ping-pong, round twice — where in
             * a block each turn falls moves a Vintage piece by a frame */
            const int keep = g_tol;
            {
                hx_t *h = rig();
                hx_set_param(h, "t4_au_set_dir", "0 2");
                key(h, "song_link", "%d %d %d", 0, 4, 0); hx_set_param(h, "song_link_done", "");
                hx_set_param(h, "song_len", "0 128");
                take(h, F, 8 * SPAN / 128 + 8, -1, NULL, NULL, NULL);
                g_tol = 1 << 20; g_dev = 0;
                repeats(F, 0, 4 * SPAN, g_mode == M_WARP ? SPAN : 600, 2 * SPAN - 600, "control: a ping-pong Session clip (there)");
                repeats(F, 0, 4 * SPAN, 2 * SPAN + 600, 4 * SPAN - 600, "control: a ping-pong Session clip (back)");
                g_tol = g_dev > keep ? g_dev : keep;
                hx_destroy(h);
            }
            hx_t *h = rig();
            seq8_instance_t *I = (seq8_instance_t *)h->inst;
            hx_set_param(h, "t4_au_set_dir", "0 2");          /* PPf: there, then back */
            key(h, "song_link", "%d %d %d", 0, 4, 0); hx_set_param(h, "song_link_done", "");
            hx_set_param(h, "song_len", "0 48");                 /* a pass and a half: there, half back */
            hx_set_param(h, "song_unique", "0");
            wait_jobs(h);
            const song_rb_entry_t *r = rg_at(h, 0);
            HX_ASSERT(r && !RB_LINKED(r) && au_slot(I, 4, CLIP_HID0 + r->row)->olen == 768, "setup: a ping-pong copy");
            hx_set_param(h, "song_len", "0 96");                 /* round twice */
            take(h, F, 6 * SPAN / 128 + 8, -1, NULL, NULL, NULL);
            /* (Warp's first pass waits for the stretcher's lead: from a bar in;
             * and a few frames past the turn back at the sample's end depend
             * on where in a block the turn falls — a Session clip's own
             * ping-pong round twice differs there just the same) */
            repeats(F, 0, 3 * SPAN, g_mode == M_WARP ? SPAN : 600, 2 * SPAN - 600, "a ping-pong copy made longer (there)");
            repeats(F, 0, 3 * SPAN, 2 * SPAN + 600, 3 * SPAN - 600, "a ping-pong copy made longer (back)");
            /* ...its last third the way back, on its repeat too */
            snprintf(m, sizeof m, "a ping-pong copy (%s): its way back plays forwards (%d then %d)", MNAME[g_mode],
                     F[3 * SPAN + 2 * SPAN + 1000], F[3 * SPAN + 2 * SPAN + 2000]);
            HX_ASSERT(g_mode == M_REMIX || F[3 * SPAN + 2 * SPAN + 2000] < F[3 * SPAN + 2 * SPAN + 1000], m);   /* (REMIX reverses its own pieces) */
            hx_destroy(h);
            g_tol = keep;
        }
        /* ---- a split's edge, played through: as the region it was (the
         * second half carries the voice on — Warp's stretcher, Vintage's
         * pieces, the Loop voice — from the first): a linked region; split
         * (its second half a copy); its first half made unique too (a copy
         * whose region ends where its own loop comes round, the next carrying
         * on); its second half split again (a copy of a copy) ---- */
        if (g_mode != M_FREE) {
            hx_t *h = rig();
            seq8_instance_t *I = (seq8_instance_t *)h->inst;
            const int NB = 2 * SPAN / 128 - 8;
            key(h, "song_link", "%d %d %d", 0, 4, 0); hx_set_param(h, "song_link_done", "");
            hx_set_param(h, "song_len", "0 32");
            take(h, F, NB, -1, NULL, NULL, NULL);
            static const char *const STEP[3] = { "a split", "its first half made unique", "its second half split again" };
            for (int st = 0; st < 3; st++) {
                if (st == 0) split_u(h, "16");
                else if (st == 1) hx_set_param(h, "song_unique", "0");
                else split_u(h, "24");
                wait_jobs(h);
                if (st == 1) {
                    const song_rb_entry_t *r1 = rg_at(h, 0), *r2 = rg_at(h, 16);
                    const clip_t *c1 = r1 ? &I->tracks[4].clips[CLIP_HID0 + r1->row] : NULL;
                    HX_ASSERT(r1 && !RB_LINKED(r1) && (uint32_t)c1->length * c1->ticks_per_step == 16u * TICKS_PER_STEP,
                              "setup: the first half its own span");
                    /* its loop's top (its counter back at 0) is where the second half carries on */
                    HX_ASSERT(r2 && song_au_continues(I, 4, CLIP_HID0 + r1->row, CLIP_HID0 + r2->row, 0, 0, 0),
                              "the second half does not read as carrying on from the first");
                }
                if (st == 2) {
                    const song_rb_entry_t *r3 = rg_at(h, 24);
                    HX_ASSERT(r3 && au_slot(I, 4, CLIP_HID0 + r3->row)->osat[0] == 24u * TICKS_PER_STEP, "a copy of a copy: not its source's origin");
                }
                take(h, G, NB, -1, NULL, NULL, NULL);
                for (int x = 0; x < NB * 128; x++) {
                    if (!same_at(F, G, x, NB * 128)) {
                        snprintf(m, sizeof m, "%s, played through (%s): frame %d is %d, %d before", STEP[st], MNAME[g_mode], x, G[x], F[x]);
                        HX_ASSERT(0, m);
                    }
                }
            }
            hx_destroy(h);
        }
        /* ---- two regions of the clip's top, one after the other: the second
         * starts again from the top, not on from where the first stopped ---- */
        if (g_mode != M_FREE) {
            hx_t *h = rig();
            seq8_instance_t *I = (seq8_instance_t *)h->inst;
            key(h, "song_link", "%d %d %d", 0, 4, 0); hx_set_param(h, "song_link_done", "");
            hx_set_param(h, "song_len", "0 16");
            key(h, "song_link", "%d %d %d", 16, 4, 0); hx_set_param(h, "song_link_done", "");
            hx_set_param(h, "song_len", "16 16");
            hx_set_param(h, "song_unique", "0");
            wait_jobs(h);
            hx_set_param(h, "song_unique", "16");
            wait_jobs(h);
            HX_ASSERT(rg_at(h, 0) && rg_at(h, 16) && !RB_LINKED(rg_at(h, 16)), "setup: two unique regions");
            {   /* the second does not carry on from the first (each from the clip's top) */
                const int ca = CLIP_HID0 + rg_at(h, 0)->row, cb = CLIP_HID0 + rg_at(h, 16)->row;
                HX_ASSERT(!song_au_continues(I, 4, ca, cb, 0, 0, 0), "two regions of the clip's top read as one carrying on");
            }
            take(h, F, 2 * SPAN / 128 + 8, -1, NULL, NULL, NULL);
            repeats(F, g_mode == M_WARP ? 0 : 0, SPAN, g_mode == M_WARP ? 8000 : 600, SPAN - 600, "the second region of the clip's top");
            hx_destroy(h);
        }
        /* ---- a copy whose span crosses its source's end: made longer, its
         * loop jumps forward back to its start ---- */
        if (g_mode == M_PITCH || g_mode == M_VINTAGE) {
            hx_t *h = rig();
            seq8_instance_t *I = (seq8_instance_t *)h->inst;
            key(h, "song_link", "%d %d %d", 0, 4, 0); hx_set_param(h, "song_link_done", "");
            hx_set_param(h, "song_len", "0 40");                 /* the clip is 32: round once, on 8 */
            split_u(h, "16");                 /* [16,40): 16 to the clip's end, 8 from its top */
            wait_jobs(h);
            const song_rb_entry_t *r = rg_at(h, 16);
            HX_ASSERT(r && !RB_LINKED(r) && au_slot(I, 4, CLIP_HID0 + r->row)->osat[0] == 384, "setup: a copy across its source's end");
            hx_set_param(h, "song_len", "16 48");                /* round twice */
            take(h, F, (16 * 5512 + 2 * 24 * 5512) / 128 + 8, -1, NULL, NULL, NULL);
            const int sp = 24 * 5512 + 12;                       /* 24 steps, frames (5512.5 a step) */
            /* (but the frames just past its source's end, where the voice
             * meets the sample's end: they depend on where in a block that
             * falls, the Session clip's own wrap's just the same) */
            repeats(F, SPAN, SPAN + sp, 600, SPAN - 600, "a copy across its source's end, made longer (to its end)");
            repeats(F, SPAN, SPAN + sp, SPAN + 600, sp - 600, "a copy across its source's end, made longer (from its top)");
            hx_destroy(h);
        }
        /* ---- its source's loop start: a copy reads from it too ---- */
        if (g_mode == M_PITCH) {
            for (int u = 0; u < 2; u++) {
                hx_t *h = rig();
                seq8_instance_t *I = (seq8_instance_t *)h->inst;
                I->tracks[4].clips[0].loop_start = 8;            /* the clip's loop: its second half */
                I->tracks[4].clips[0].length = 16;
                key(h, "song_link", "%d %d %d", 0, 4, 0); hx_set_param(h, "song_link_done", "");
                hx_set_param(h, "song_len", "0 16");
                if (u) { hx_set_param(h, "song_unique", "0"); wait_jobs(h); }
                take(h, u ? G : F, SPAN / 128 - 8, -1, NULL, NULL, NULL);
                hx_destroy(h);
            }
            for (int x = 0; x < (SPAN / 128 - 8) * 128; x++)
                if (F[x] != G[x]) {
                    snprintf(m, sizeof m, "a copy of a clip with a loop start: frame %d is %d, %d linked", x, G[x], F[x]);
                    HX_ASSERT(0, m);
                }
        }
        /* ---- Insert and Overwrite into a unique region: each part repeats
         * only itself, and the edit while the song plays is as made stopped ---- */
        if (g_mode != M_FREE) {
            for (int op = 0; op < 2; op++) {
                const char *what = op ? "Overwrite" : "Insert";
                for (int run = 0; run < 2; run++) {
                    hx_t *h = rig();
                    seq8_instance_t *I = (seq8_instance_t *)h->inst;
                    key(h, "song_link", "%d %d %d", 0, 4, 0); hx_set_param(h, "song_link_done", "");
                    hx_set_param(h, "song_len", "0 32");
                    hx_set_param(h, "song_unique", "0");
                    wait_jobs(h);
                    if (op) {                            /* the pasted region: the clip's top, 8 steps */
                        key(h, "song_link", "%d %d %d", 64, 4, 0); hx_set_param(h, "song_link_done", "");
                        hx_set_param(h, "song_len", "64 8");
                    }
                    const char *k = op ? "song_paste" : "song_ins", *v = op ? "64 8 0 0" : "-1 8 8";
                    int swapped = -1;
                    if (!run) {
                        hx_set_param(h, k, v);
                        wait_jobs(h);
                        /* the right part: an insert's [16,40) from the region's
                         * step 8 on; an overwrite's [16,32) from its step 16 */
                        const song_rb_entry_t *rr = rg_at(h, 16);
                        const uint32_t want = (op ? 16u : 8u) * TICKS_PER_STEP;
                        const int steps = op ? 16 : 24;
                        snprintf(m, sizeof m, "%s (%s): the right part's origin %u (want %u)", what, MNAME[g_mode],
                                 rr ? au_slot(I, 4, CLIP_HID0 + rr->row)->osat[0] : 0, want);
                        HX_ASSERT(rr && !RB_LINKED(rr) && au_slot(I, 4, CLIP_HID0 + rr->row)->osat[0] == want, m);
                        take(h, F, 3 * SPAN / 128, -1, NULL, NULL, NULL);
                        hx_set_param(h, "song_len", op ? "16 48" : "16 72");   /* the right part made longer: three times */
                        take(h, G, 6 * SPAN / 128, -1, NULL, NULL, NULL);
                        const int spn = steps * 5512 + steps / 2;
                        /* (held to what a Session clip of that length does round
                         * its own loop: a Vintage piece can land a frame either
                         * way with where in a block its tick falls) */
                        const int keep = g_tol;
                        {
                            hx_destroy(h);
                            h = rig();
                            I = (seq8_instance_t *)h->inst;
                            I->tracks[4].clips[0].length = (uint16_t)steps;
                            key(h, "song_link", "%d %d %d", 16, 4, 0); hx_set_param(h, "song_link_done", "");
                            hx_set_param(h, "song_len", op ? "16 48" : "16 72");
                            take(h, F, 6 * SPAN / 128, -1, NULL, NULL, NULL);
                            g_tol = 1 << 20; g_dev = 0;
                            repeats(F, SPAN + spn, SPAN + 2 * spn, 600, spn - 600, "control: a Session clip round its loop");
                            g_tol = g_dev > keep ? g_dev : keep;
                        }
                        repeats(G, SPAN + spn, SPAN + 2 * spn, 600, spn - 600, op ? "an overwrite's right part made longer" : "an insert's right part made longer");
                        g_tol = keep;
                        /* (F again: the reference for the edit while playing) */
                        hx_destroy(h);
                        h = rig();
                        I = (seq8_instance_t *)h->inst;
                        key(h, "song_link", "%d %d %d", 0, 4, 0); hx_set_param(h, "song_link_done", "");
                        hx_set_param(h, "song_len", "0 32");
                        hx_set_param(h, "song_unique", "0");
                        wait_jobs(h);
                        if (op) { key(h, "song_link", "%d %d %d", 64, 4, 0); hx_set_param(h, "song_link_done", ""); hx_set_param(h, "song_len", "64 8"); }
                        hx_set_param(h, k, v);
                        wait_jobs(h);
                        take(h, F, 3 * SPAN / 128, -1, NULL, NULL, NULL);
                    } else {
                        take(h, G, 3 * SPAN / 128, 300, k, v, &swapped);
                        snprintf(m, sizeof m, "%s while playing (%s): no swap", what, MNAME[g_mode]);
                        HX_ASSERT(swapped > 0 && song_dg(h).err == SONG_JOB_OK, m);
                        for (int x = 0; x < 3 * SPAN / 128 * 128; x++)
                            if (!same_at(F, G, x, 3 * SPAN / 128 * 128)) {
                                snprintf(m, sizeof m, "%s while playing (%s): frame %d is %d, %d made stopped (swap at block %d)",
                                         what, MNAME[g_mode], x, G[x], F[x], swapped);
                                HX_ASSERT(0, m);
                            }
                    }
                    hx_destroy(h);
                }
            }
        }
        /* ---- Split while the song plays: frame for frame (Make unique runs
         * only stopped, Josh 2026-11-30) ---- */
        for (int op = 1; op < 2; op++) {
            hx_t *h = rig();
            int swapped;
            for (int run = 0; run < 2; run++) {
                hx_set_param(h, "song_clear", "");
                key(h, "song_link", "%d %d %d", 0, 4, 0); hx_set_param(h, "song_link_done", "");
                hx_set_param(h, "song_len", "0 64");
                const int at = op ? 300 : 700;
                take(h, run ? G : F, 3 * SPAN / 128, run ? at : -1, op ? "song_split" : "song_unique", op ? "40" : "0", run ? &swapped : NULL);
            }
            snprintf(m, sizeof m, "%s (%s): no swap", op ? "Split" : "Make unique", MNAME[g_mode]);
            HX_ASSERT(swapped > 0 && song_dg(h).err == SONG_JOB_OK, m);
            for (int x = 0; x < 3 * SPAN / 128 * 128; x++)
                if (!same_at(F, G, x, 3 * SPAN / 128 * 128)) {
                    snprintf(m, sizeof m, "%s while playing (%s): frame %d is %d, was %d (block %d, swap at %d)",
                             op ? "Split" : "Make unique", MNAME[g_mode], x, G[x], F[x], x / 128, swapped);
                    HX_ASSERT(0, m);
                }
            hx_destroy(h);
        }
    }
    /* ---- a copy longer than its clip holds at any resolution (257 steps):
     * its clip grown (off the audio thread: the feeder), played and repeated
     * as its span, and the memory back when its region goes ---- */
    {
        static int16_t A[12000 * 128], B[34000 * 128];
        g_mode = M_PITCH;
        hx_t *h = rig();
        seq8_instance_t *I = (seq8_instance_t *)h->inst;
        const int NB = 257 * 5512 / 128 + 4;
        key(h, "song_link", "%d %d %d", 0, 4, 0); hx_set_param(h, "song_link_done", "");
        hx_set_param(h, "song_len", "0 257");
        take(h, A, NB, -1, NULL, NULL, NULL);                 /* linked */
        for (int k = 0; k < 64; k++) blk(h);
        const size_t base = g_cb_bytes;
        const uint32_t la0 = I->lane_rt_allocs;
        hx_set_param(h, "song_unique", "0");
        int asked = 0;
        for (int k = 0; k < 8000 && song_jobs_busy(I); k++) {
            for (int c = CLIP_HID0; c < CLIP_SLOTS; c++) if (I->cb_pending[4][c]) asked = 1;
            blk(h);
            usleep(100);
        }
        const song_rb_entry_t *r = rg_at(h, 0);
        HX_ASSERT(r && !RB_LINKED(r), "257 steps: not unique");
        const clip_t *cl = &I->tracks[4].clips[CLIP_HID0 + r->row];
        char m[160];
        snprintf(m, sizeof m, "257 steps: the copy's clip cap %u, length %u x %u", (unsigned)cl->cap, (unsigned)cl->length, (unsigned)cl->ticks_per_step);
        HX_ASSERT(asked && cl->cap > SEQ_STEPS && cl->ext && (uint32_t)cl->length * cl->ticks_per_step == 257u * TICKS_PER_STEP, m);
        HX_ASSERT(g_cb_bytes > base && I->lane_rt_allocs == la0, "257 steps: no block, or one allocated on the audio thread");
        take(h, B, NB, -1, NULL, NULL, NULL);                 /* its copy: as the linked region */
        for (int x = 0; x < NB * 128; x++)
            if (A[x] != B[x]) {
                snprintf(m, sizeof m, "257 steps: frame %d is %d, %d linked", x, B[x], A[x]);
                HX_ASSERT(0, m);
            }
        hx_set_param(h, "song_len", "0 771");                 /* made longer: three times */
        take(h, B, 3 * NB - 12, -1, NULL, NULL, NULL);
        {
            /* 257 steps are 1416712.5 frames: its third pass against its first
             * (a whole number of frames apart) */
            const int sp2 = 2 * 1416712 + 1;
            /* (but where its voice meets the sample's end and comes round —
             * every 32 steps — which hangs on where in a block that falls, as
             * the linked region's own does) */
            for (int x = 600; x < 1416712 - 600; x++) {
                if (x % 176400 < 600 || x % 176400 > 176400 - 600) continue;
                if (B[x] != B[sp2 + x]) {
                    snprintf(m, sizeof m, "257 steps made longer: frame %d of its third pass is %d, its first %d", x, B[sp2 + x], B[x]);
                    HX_ASSERT(0, m);
                }
            }
        }
        hx_set_param(h, "song_clear", "");                    /* the region goes */
        for (int k = 0; k < 200; k++) blk(h);
        snprintf(m, sizeof m, "257 steps: %zu bytes still held after its region went (was %zu)", g_cb_bytes, base);
        HX_ASSERT(g_cb_bytes == base, m);
        hx_destroy(h);
    }

    /* ---- REMIX's setting changed mid-bar on a copy whose span starts
     * mid-bar: it lands on its source's bar line, as on the linked region ---- */
    {
        static int16_t H[2 * SPAN + 256];
        g_mode = M_REMIX;
        for (int run = 0; run < 3; run++) {
            hx_t *h = rig();
            seq8_instance_t *I = (seq8_instance_t *)h->inst;
            key(h, "song_link", "%d %d %d", 0, 4, 0); hx_set_param(h, "song_link_done", "");
            hx_set_param(h, "song_len", "0 32");
            if (run == 1) { split_u(h, "8"); wait_jobs(h); }   /* [8,32): from the bar's middle */
            hx_stub_feed_reset();
            song_play_from(h, 0);
            const int at = (int)(12.3 * 5512.5 / 128);        /* step 12.3: inside the copy, mid-bar */
            for (int b = 0; b < 2 * SPAN / 128; b++) {
                if (b == at && run < 2) {                     /* (run 2: the control, no change) */
                    clip_pfx_params_t *pp = &I->tracks[4].clips[I->tracks[4].active_clip].pfx_params;
                    HX_ASSERT(run != 1 || I->tracks[4].active_clip >= CLIP_HID0, "REMIX: not on the copy");
                    pp->rmx_var = 7; pp->rmx_rev = 0; pp->rmx_shuf = 80;
                }
                blk(h);
                const int16_t *x = hx_stub_feed_last(4);
                for (int f = 0; f < 128; f++) (run == 2 ? H : run ? G : F)[b * 128 + f] = x ? x[f * 2] : 0;
            }
            hx_destroy(h);
        }
        for (int x = 0; x < 2 * SPAN / 128 * 128; x++)
            if (F[x] != G[x]) {
                char m[160];
                snprintf(m, sizeof m, "REMIX's change on a mid-bar copy: frame %d is %d, %d on the linked region (its source's bar line at %d)", x, G[x], F[x], SPAN);
                HX_ASSERT(0, m);
            }
        {   /* (the change is heard from the bar line on, not before) */
            int before = 0, after = 0;
            for (int x = 0; x < SPAN; x++) before += F[x] != H[x];
            for (int x = SPAN; x < 2 * SPAN; x++) after += F[x] != H[x];
            HX_ASSERT(!before && after > 1000, "REMIX: the control does not show the change landing at the bar line");
        }
    }

    /* ---- A copy of a copy made longer — split, an insert, an overwrite:
     * each part plays exactly what that stretch played, never audio from
     * outside the span (Make unique [0,16) of a 32-step clip, made 48 long:
     * three times frames 0..88200; with ramp8 a frame's value tells which it
     * is). REMIX's pieces carry their velocity, so its values are not frames:
     * there, frame for frame against before is the test. ---- */
    g_smp = "ramp8.wav";
    for (g_mode = 0; g_mode < M_N; g_mode++) {
        for (int op = 0; op < 4; op++) {                           /* split at 24, insert at 8, overwrite [8,16), split at 24 and 40 */
            static const char *const OPN[4] = { "a split", "an insert", "an overwrite", "a split of a split" };
            char m[200];
            hx_t *h = rig();
            key(h, "song_link", "%d %d %d", 0, 4, 0); hx_set_param(h, "song_link_done", "");
            hx_set_param(h, "song_len", "0 16");
            hx_set_param(h, "song_unique", "0");
            wait_jobs(h);
            hx_set_param(h, "song_len", "0 48");
            const int NB = 4 * SPAN / 128;
            take(h, F, NB, -1, NULL, NULL, NULL);
            if (op == 0) split_u(h, "24");
            else if (op == 3) {                                    /* (the second part's span crosses its runs) */
                split_u(h, "24"); wait_jobs(h);
                split_u(h, "40");
            } else if (op == 1) hx_set_param(h, "song_ins", "-1 8 8");
            else {
                key(h, "song_link", "%d %d %d", 64, 4, 0); hx_set_param(h, "song_link_done", "");
                hx_set_param(h, "song_len", "64 8");
                hx_set_param(h, "song_paste", "64 8 0 0");
            }
            wait_jobs(h);
            take(h, G, NB, -1, NULL, NULL, NULL);
            /* (its regions: copies, none linked to the clip — but the pasted one) */
            song_rb_entry_t l[SONG_RB_MAX];
            const int ln = song_entries(h, 4, l);
            for (int i = 0; i < ln; i++) {
                const song_rb_entry_t *r = &l[i];
                if (r->start >= 64 || (op == 2 && r->start == 8)) continue;
                snprintf(m, sizeof m, "%s of a longer copy (%s): the region at %u is linked", OPN[op], MNAME[g_mode], r->start);
                HX_ASSERT(!RB_LINKED(r), m);
            }
            /* frame for frame as before: a split all through; an insert
             * before it, and its right part 8 steps on (from a little after
             * its start: it is entered, not carried — Warp's stretcher
             * starts afresh); an overwrite outside [8,16) and a little past */
            const int tol = g_mode == M_WARP ? 2 : 0;
            const int st8 = 8 * 5512 + 4, st16 = 16 * 5512 + 8;
            const int settle = g_mode == M_WARP ? 12000 : 900;
            for (int x = 0; x < 48 * 5512; x++) {
                int a = x, b = x;
                if (op == 1) { if (x >= st8 - 300 && x < st8 + settle) continue; if (x >= st8) b = x + st16 - st8; }
                if (op == 2 && x >= st8 - 300 && x < st16 + settle) continue;
                if (b >= NB * 128) break;
                const int d = F[a] - G[b];
                if (d > tol || d < -tol) {
                    snprintf(m, sizeof m, "%s of a longer copy (%s): frame %d is %d, %d before (at %d)", OPN[op], MNAME[g_mode], b, G[b], F[a], a);
                    HX_ASSERT(0, m);
                }
            }
            if (g_mode != M_REMIX) {                                 /* ...and no frame from outside the span */
                const int end = (op == 1 ? 56 : 48) * 5512;
                for (int x = 0; x < end; x++)
                    if (G[x] && G[x] * 8 > 88200 + 16) {
                        snprintf(m, sizeof m, "%s of a longer copy (%s): frame %d plays sample frame %d, outside its span 0..88200", OPN[op], MNAME[g_mode], x, G[x] * 8);
                        HX_ASSERT(0, m);
                    }
            }
            hx_destroy(h);
        }
    }

    /* ---- Warp: a region's edge landing while an anchor waits for its
     * first frame (AU_WARP_LEAD) hands over as at any other time: the
     * frames made for it play — the split song as the linked one ---- */
    g_smp = "ramp.wav";
    g_mode = M_WARP;
    for (int k = 0; k < 4; k++) {
        const int ab = (int)((16 * 5512.5 - 100 - k * 150) / 128);   /* (the edge at block 689) */
        char m[200];
        for (int v = 0; v < 2; v++) {
            hx_t *h = rig();
            key(h, "song_link", "%d %d %d", 0, 4, 0); hx_set_param(h, "song_link_done", "");
            hx_set_param(h, "song_len", "0 32");
            if (v) { split_u(h, "16"); wait_jobs(h); }
            take_anchor(h, v ? G : F, 32 * 5512 / 128, ab);
            hx_destroy(h);
        }
        for (int x = 0; x < 32 * 5512 / 128 * 128; x++) {
            if (!same_at(F, G, x, 32 * 5512 / 128 * 128)) {
                snprintf(m, sizeof m, "Warp: an edge while an anchor waits (anchored at block %d): frame %d is %d, %d linked", ab, x, G[x], F[x]);
                HX_ASSERT(0, m);
            }
        }
    }

    /* ---- Ping-pong: a copy playing forward does not take over a voice
     * going backward at the same place in its pass (the same pass tick,
     * the other half of the cycle): after a linked region ending in its
     * backward pass, a copy of a forward stretch plays as it does after
     * nothing ---- */
    g_smp = "ramp8.wav";
    for (g_mode = 0; g_mode < M_N; g_mode++) {
        if (g_mode == M_FREE) continue;                             /* (Free runs on its own clock) */
        char m[200];
        uint32_t dg[2] = { 0, 0 };
        for (int v = 0; v < 2; v++) {
            hx_t *h = rig();
            hx_set_param(h, "t4_au_set_dir", "0 2");
            key(h, "song_link", "%d %d %d", 0, 4, 0); hx_set_param(h, "song_link_done", "");
            hx_set_param(h, "song_len", "0 16");
            hx_set_param(h, "song_unique", "0");
            wait_jobs(h);
            split_u(h, "8");                   /* [8,16): forward, its pass's tick 192 on */
            wait_jobs(h);
            if (v) {   /* a linked region 40 long from 16: back through its second pass to tick 192 at 56 */
                key(h, "song_link", "%d %d %d", 16, 4, 0); hx_set_param(h, "song_link_done", "");
                hx_set_param(h, "song_len", "16 40");
            }
            hx_set_param(h, "song_paste", "8 56 0 0");
            wait_jobs(h);
            take(h, v ? G : F, 64 * 5512 / 128, -1, NULL, NULL, NULL);
            dg[v] = ((seq8_instance_t *)h->inst)->au_trk[4].w.dgen;
            hx_destroy(h);
        }
        /* (Warp: a hand-over is a new domain — at 8 in both, none at 56) */
        snprintf(m, sizeof m, "ping-pong (Warp): a forward copy took over a backward pass's stretcher (%u hand-overs, %u after nothing)", dg[1], dg[0]);
        HX_ASSERT(g_mode != M_WARP || dg[1] == dg[0], m);
        const int from = 56 * 5512 + 28 + (g_mode == M_WARP ? 12000 : 900), to = 64 * 5512 - 300;
        for (int x = from; x < to; x++) {
            if (!same_at(F, G, x, to)) {
                snprintf(m, sizeof m, "ping-pong (%s): a forward copy after a backward pass, frame %d is %d, %d after nothing", MNAME[g_mode], x, G[x], F[x]);
                HX_ASSERT(0, m);
            }
        }
    }

    /* ---- Ping-pong: a split in the clip's backward pass carries its
     * voice on — Warp's stretcher too, its clock read in the right half of
     * the cycle — frame for frame as the linked region ---- */
    g_smp = "ramp.wav";
    for (g_mode = 0; g_mode < M_N; g_mode++) {
        if (g_mode == M_FREE) continue;
        char m[200];
        hx_t *h = rig();
        hx_set_param(h, "t4_au_set_dir", "0 2");
        key(h, "song_link", "%d %d %d", 0, 4, 0); hx_set_param(h, "song_link_done", "");
        hx_set_param(h, "song_len", "0 60");                        /* (the copy 20 steps: not a part of the cycle) */
        const int NB = 60 * 5512 / 128;
        const au_warp_trk_t *w = &((seq8_instance_t *)h->inst)->au_trk[4].w;
        take(h, F, NB, -1, NULL, NULL, NULL);
        const uint32_t g0 = w->gen;
        take(h, F, NB, -1, NULL, NULL, NULL);                        /* (again: what one play of it anchors) */
        const uint32_t g1 = w->gen;
        split_u(h, "40");                       /* (the clip's 32 steps: back from 32) */
        wait_jobs(h);
        take(h, G, NB, -1, NULL, NULL, NULL);
        /* (Warp: carried, not anchored again — at its own tempo a fresh
         * anchor's frames are the same, so the count is what tells) */
        snprintf(m, sizeof m, "ping-pong (Warp): split in the backward pass anchored again (%u anchors, %u linked)", w->gen - g1, g1 - g0);
        HX_ASSERT(g_mode != M_WARP || w->gen - g1 == g1 - g0, m);
        for (int x = 0; x < NB * 128; x++) {
            if (!same_at(F, G, x, NB * 128)) {
                snprintf(m, sizeof m, "ping-pong (%s): split in the backward pass, frame %d is %d, %d linked (the edge at %d)", MNAME[g_mode], x, G[x], F[x], 40 * 5512 + 20);
                HX_ASSERT(0, m);
            }
        }
        hx_destroy(h);
    }

    /* ---- Off the sample's own tempo (97 BPM: Warp's stretcher runs, and
     * reads ahead and behind where it is): a split song plays as its linked
     * region, frame for frame — before a copy's span, as it is entered, the
     * audio that led into it; past its end, where it does not come round,
     * its source playing on ---- */
    g_smp = "ramp8.wav";
    for (g_mode = 0; g_mode < M_N; g_mode++) {
        char m[200];
        const int NB = 3 * SPAN / 128;
        for (int v = 0; v < 2; v++) {
            hx_t *h = rig();
            key(h, "song_link", "%d %d %d", 0, 4, 0); hx_set_param(h, "song_link_done", "");
            hx_set_param(h, "song_len", "0 32");
            if (v) {
                hx_set_param(h, "song_unique", "0"); wait_jobs(h);
                split_u(h, "16"); wait_jobs(h);
            }
            hx_set_param(h, "bpm", "97");
            take(h, v ? G : F, NB, -1, NULL, NULL, NULL);
            hx_destroy(h);
        }
        for (int x = 0; x < NB * 128; x++)
            if (F[x] != G[x]) {
                snprintf(m, sizeof m, "at 97 BPM (%s): a split copy's frame %d is %d, %d linked", MNAME[g_mode], x, G[x], F[x]);
                HX_ASSERT(0, m);
            }
    }

    /* ---- A linked region entered part way into its clip (the right part
     * of an insert), made unique: the copy starts where that region did ---- */
    g_smp = "ramp8.wav";
    for (g_mode = 0; g_mode < M_N; g_mode++) {
        char m[200];
        const int NB = 3 * SPAN / 128;
        for (int v = 0; v < 2; v++) {
            hx_t *h = rig();
            key(h, "song_link", "%d %d %d", 0, 4, 0); hx_set_param(h, "song_link_done", "");
            hx_set_param(h, "song_len", "0 32");
            hx_set_param(h, "song_ins", "-1 8 8");
            wait_jobs(h);
            const song_rb_entry_t *r = rg_at(h, 16);
            snprintf(m, sizeof m, "setup (%s): the insert's right part (off %u)", MNAME[g_mode], r ? r->off : 0);
            HX_ASSERT(r && RB_LINKED(r) && r->off == 8, m);
            if (v) {
                hx_set_param(h, "song_unique", "16"); wait_jobs(h);
                r = rg_at(h, 16);
                HX_ASSERT(r && !RB_LINKED(r), "setup: not made unique");
            }
            take(h, v ? G : F, NB, -1, NULL, NULL, NULL);
            hx_destroy(h);
        }
        /* (as it is launched, the linked clip's voice starts at the block's
         * top from before its tick — a copy's on its tick's frame, never
         * from before its span: those frames, and Warp's anchor, are not
         * compared) */
        for (int x = 0; x < NB * 128; x++)
            if ((x < 16 * 5512 || x >= 16 * 5512 + (g_mode == M_WARP ? 12000 : 400)) && !same_at(F, G, x, NB * 128)) {
                snprintf(m, sizeof m, "a region entered part way, made unique (%s): frame %d is %d, %d linked", MNAME[g_mode], x, G[x], F[x]);
                HX_ASSERT(0, m);
            }
    }

    /* ---- Through tempo changes (Warp: its stretcher trims to them, Bungee
     * taking over from the bypass and handing back): a split song is its
     * linked region, frame for frame, in every mode ---- */
    g_smp = "ramp8.wav";
    for (g_mode = 0; g_mode < M_N; g_mode++) {
        char m[200];
        const int NB = 3 * SPAN / 128;
        for (int v = 0; v < 2; v++) {
            hx_t *h = rig();
            key(h, "song_link", "%d %d %d", 0, 4, 0); hx_set_param(h, "song_link_done", "");
            hx_set_param(h, "song_len", "0 48");
            if (v) { split_u(h, "16"); wait_jobs(h); split_u(h, "32"); wait_jobs(h); }
            /* (to 97 at step 7, back at step 20: Warp crosses the edge at 16 on
             * Bungee, the one at 32 bypassing again, its drift trimmed) */
            g_bpm_at = 300; g_bpm_back = 860;
            take(h, v ? G : F, NB, -1, NULL, NULL, NULL);
            g_bpm_at = g_bpm_back = -1;
            hx_destroy(h);
        }
        for (int x = 0; x < NB * 128; x++)
            if (F[x] != G[x]) {
                snprintf(m, sizeof m, "through a tempo change (%s): a split song's frame %d is %d, %d linked", MNAME[g_mode], x, G[x], F[x]);
                HX_ASSERT(0, m);
            }
    }

    /* ---- A copy under a song loop round exactly its region: it plays its
     * span and nothing past it — Warp's stretcher does not run on into
     * its source at the loop's end (that is not where a region carrying on
     * starts) ---- */
    g_smp = "ramp8.wav";
    for (g_mode = 0; g_mode < M_N; g_mode++) {
        if (g_mode == M_REMIX) continue;                            /* (its values are not frames) */
        char m[200];
        hx_t *h = rig();
        key(h, "song_link", "%d %d %d", 0, 4, 0); hx_set_param(h, "song_link_done", "");
        hx_set_param(h, "song_len", "0 16");
        hx_set_param(h, "song_unique", "0");
        wait_jobs(h);
        hx_set_param(h, "song_loop", "0 16"); hx_set_param(h, "song_loop_on", "1");
        take(h, G, 3 * SPAN / 128, -1, NULL, NULL, NULL);
        int n = 0;
        for (int x = 0; x < 3 * SPAN / 128 * 128; x++)
            if (G[x] && G[x] * 8 > 88200 + 16) {
                if (!n) snprintf(m, sizeof m, "a copy under a song loop (%s): frame %d plays sample frame %d, past its span's end 88200", MNAME[g_mode], x, G[x] * 8);
                n++;
            }
        HX_ASSERT(!n, m);
        hx_destroy(h);
    }

    /* ---- Split while Free plays at another Speed (Make unique runs only
     * stopped, Josh 2026-11-30): as made
     * stopped, from just after the swap (Tape: the voice goes on where it
     * already is the copy's, else starts there) — never audio from outside
     * its span ---- */
    /* (sp 2: 150 %, the tempo changed early on — the voice is then not where
     * the copy's Free would be, and the swap starts it there, as the copy's
     * edge does made stopped; ph: the edit a block later each time, so the
     * swap falls at every place between two ticks) */
    for (int sp = 0; sp < 3; sp++) for (int ph = 0; ph < (sp == 2 ? 1 : 3); ph++) {
        for (int op = 1; op < 2; op++) {
            char m[200];
            g_mode = M_FREE;
            hx_t *h = rig();
            hx_set_param(h, "t4_au_set_speed", sp == 1 ? "0 500" : "0 1500");
            int swapped = -1;
            const int NB = 4 * SPAN / 128, at = (op ? 1900 : 700) + ph;
            const char *k = op ? "song_split" : "song_unique", *v = op ? "40" : "0";
            for (int run = 0; run < 2; run++) {
                hx_set_param(h, "song_clear", "");
                key(h, "song_link", "%d %d %d", 0, 4, 0); hx_set_param(h, "song_link_done", "");
                hx_set_param(h, "song_len", "0 64");
                hx_set_param(h, "bpm", "120");
                g_bpm_at = sp == 2 ? 300 : -1;
                if (!run) { hx_set_param(h, k, v); wait_jobs(h); take(h, F, NB, -1, NULL, NULL, NULL); }
                else take(h, G, NB, at, k, v, &swapped);
                g_bpm_at = -1;
            }
            static const char *const SPN[3] = { "150%", "50%", "150% after a tempo change" };
            snprintf(m, sizeof m, "%s while Free plays at %s: no swap", op ? "Split" : "Make unique", SPN[sp]);
            HX_ASSERT(swapped > 0, m);
            for (int x = (swapped + 2) * 128 + 300; x < NB * 128; x++) {
                if (G[x] != F[x] && (G[x] - F[x] > 1 || F[x] - G[x] > 1)) {
                    snprintf(m, sizeof m, "%s while Free plays at %s: frame %d is %d, %d made stopped (swap at block %d)",
                             op ? "Split" : "Make unique", SPN[sp], x, G[x], F[x], swapped);
                    HX_ASSERT(0, m);
                }
            }
            hx_destroy(h);
        }
    }

    /* ---- Automation on a copy plays as in its linked region, and repeats
     * with its span: a Gain lane (0 dB, -20 dB each 8 steps) over a linked
     * [0,32); split at 12, the right part frame for frame as linked; made
     * longer (twice its 20 steps), its second pass as its first ---- */
    g_smp = "ramp.wav";
    for (g_mode = 0; g_mode < M_N; g_mode++) {
        char m[200], b[160];
        hx_t *h = rig();
        /* (the lane's 0..16383 over -40..+12 dB) */
        #define GN(db) ((int)((double)((db) + 40) * 16383.0 / 52.0 + 0.5))
        snprintf(b, sizeof b, "0 seq:4:au_gain %d", GN(0)); hx_set_param(h, "t4_pa_rest", b);
        for (int q = 0; q < 4; q++) {
            snprintf(b, sizeof b, "0 seq:4:au_gain %d %d 24 %d 1 0", q * 8, q * 8 + 7, GN(q & 1 ? -20 : 0));
            hx_set_param(h, "t4_pa_hold_write", b);
        }
        #undef GN
        key(h, "song_link", "%d %d %d", 0, 4, 0); hx_set_param(h, "song_link_done", "");
        hx_set_param(h, "song_len", "0 32");
        const int NB = 32 * 5512 / 128;
        take(h, F, NB, -1, NULL, NULL, NULL);
        HX_ASSERT(F[3 * 5512] > 3 * F[11 * 5512 + 2000] / 2 || g_mode == M_REMIX || g_mode == M_FREE, "control: the Gain lane is not heard");
        split_u(h, "12");
        wait_jobs(h);
        take(h, G, NB, -1, NULL, NULL, NULL);
        for (int x = 0; x < NB * 128; x++) {
            if (!same_at(F, G, x, NB * 128)) {
                snprintf(m, sizeof m, "a Gain lane, split (%s): frame %d is %d, %d linked (the edge at %d)", MNAME[g_mode], x, G[x], F[x], 12 * 5512);
                HX_ASSERT(0, m);
            }
        }
        hx_set_param(h, "song_len", "12 40");
        const int NB2 = 52 * 5512 / 128 + 4;
        take(h, G, NB2, -1, NULL, NULL, NULL);
        {
            /* (a lane's value lands on a block: in each pass, where its
             * changes fall in a block differs — a Session clip's too — and a
             * piece already sounding fades to it, so the frames round them
             * are not compared) */
            const int a1 = (int)(12 * 5512.5), a2 = (int)(32 * 5512.5), spn = (int)(20 * 5512.5);
            const int lo0 = g_mode == M_WARP ? 8000 : 600;
            /* (Vintage's and REMIX's pieces may land a frame either way with where in a block their tick falls) */
            g_tol = g_mode == M_WARP ? 2 : 0; g_dev = 0;
            g_nb = g_mode == M_VINTAGE || g_mode == M_REMIX;
            repeats(G, a1, a2, lo0, (int)(4 * 5512.5) - 1200, "a Gain lane on a copy made longer");
            repeats(G, a1, a2, (int)(4 * 5512.5) + 1200, (int)(12 * 5512.5) - 1200, "a Gain lane on a copy made longer");
            repeats(G, a1, a2, (int)(12 * 5512.5) + 1200, spn - 600, "a Gain lane on a copy made longer");
            g_tol = 0; g_nb = 0;
            /* (the lane is in it: its -20 dB stretches quieter) */
            snprintf(m, sizeof m, "a Gain lane on a copy made longer (%s): no lane heard in its second pass", MNAME[g_mode]);
            HX_ASSERT(g_mode == M_REMIX || g_mode == M_FREE || G[a2 + 2 * 5512] > 3 * G[a2 + 6 * 5512] / 2 || G[a2 + 2 * 5512] < 2 * G[a2 + 6 * 5512] / 3, m);
        }
        hx_destroy(h);
    }

    /* ---- Session clips' output pinned, frame for frame (hashed): Warp at
     * its own tempo, through a tempo change, ping-pong; Vintage at another
     * Speed and Pitch. Warp's moved from the build before song copies had
     * origins: its stretcher's tags are read exactly now (they were rounded
     * to a float), as a song copy's are, so a copy is its linked region
     * frame for frame. Checked against that build with only the rounding
     * put back: the drift read moved by < 0.02 frame, the bypass's read
     * position by < 0.003, so at its own tempo a frame moved by one level
     * at most (32 / 64 / 32 / 134 frames of these takes); through the
     * tempo change Bungee was fed that hair-different speed and its frames
     * moved more, its path (bypass, anchors) the same. Vintage's did not
     * move. Where Bungee really stretches (the tempo change, Warp at another
     * Speed and Pitch) its floats round differently on each platform: those
     * two are compared only where they were pinned. ---- */
    g_smp = "ramp8.wav";
    {
        static const struct { int mode; const char *name; unsigned long h; } PIN[] = {
            { M_WARP, "plain", 0xfed421c44dd5a66eUL }, { M_WARP, "16", 0x5465eb6663deea57UL },
            { M_WARP, "bpmchange", 0xfe6d2e4e680c97bcUL }, { M_WARP, "pp", 0x51d5df2a1433dab8UL },
            { M_WARP, "speed_pitch", 0xfbd3950ceea99d8bUL }, { M_VINTAGE, "speed_pitch", 0x06d772b6e5702db0UL },
        };
        for (unsigned k = 0; k < sizeof PIN / sizeof PIN[0]; k++) {
            char m[200];
#if !(defined(__APPLE__) && defined(__aarch64__))
            if (PIN[k].mode == M_WARP && (!strcmp(PIN[k].name, "bpmchange") || !strcmp(PIN[k].name, "speed_pitch"))) {
                printf("  skip — Warp, %s: audio pinned on darwin-arm64\n", PIN[k].name);
                continue;
            }
#endif
            g_mode = PIN[k].mode;
            hx_t *h = rig();
            seq8_instance_t *I = (seq8_instance_t *)h->inst;
            const int pp = !strcmp(PIN[k].name, "pp"), NB = (pp ? 2 : 1) * (3 * SPAN / 128);
            if (!strcmp(PIN[k].name, "16")) I->tracks[4].clips[0].length = 16;
            if (pp) hx_set_param(h, "t4_au_set_dir", "0 2");
            if (!strcmp(PIN[k].name, "speed_pitch")) { hx_set_param(h, "t4_au_set_speed", "0 1500"); hx_set_param(h, "t4_au_set_pitch", "0 5"); }
            hx_stub_feed_reset();
            hx_set_param(h, "t4_launch_clip", "0");
            hx_set_param(h, "transport", "play");
            for (int b = 0; b < NB; b++) {
                if (b == 500 && !strcmp(PIN[k].name, "bpmchange")) hx_set_param(h, "bpm", "90");
                blk(h);
                const int16_t *x = hx_stub_feed_last(4);
                for (int f = 0; f < 128; f++) F[b * 128 + f] = x ? x[f * 2] : 0;
            }
            hx_set_param(h, "transport", "stop");
            for (int i = 0; i < 64; i++) blk(h);
            unsigned long hsh = 1469598103934665603UL;
            for (int i = 0; i < NB * 128; i++) hsh = (hsh ^ (unsigned short)F[i]) * 1099511628211UL;
            snprintf(m, sizeof m, "a Session clip (%s, %s) does not play as pinned: hash %016lx, pinned %016lx", MNAME[g_mode], PIN[k].name, hsh, PIN[k].h);
            HX_ASSERT(hsh == PIN[k].h, m);
            hx_destroy(h);
        }
    }

    printf("PASS: an Audio track's unique copy is its span, in every play mode: repeats, split halves, swaps, save / load\n");
    return 0;
}
