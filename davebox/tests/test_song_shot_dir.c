/* tests/test_song_shot_dir.c — an Audio clip's Shot and Dir in the song: what
 * is heard at each place of the song is what the clip plays there, however the
 * song got there and whatever the region is made of.
 *
 * THE RULE (want_at): a region launches its clip at its start, at its own
 * offset, unless the link before it carries the same clip straight on.
 *   - a Shot is heard once: from its top to its length, silent from there to
 *     the region's end. A region placed again plays it again; a split's second
 *     half goes on where the first stopped, so what was over stays over;
 *   - a Loop turns round on its passes (Dir), counted from the launch.
 * Starting (or looping, or jumping) inside a region is as if the song had
 * played to there. A copy (Make unique, Split, Combine) sounds as its linked
 * region did, and a Shot's made longer does not play it again.
 *
 * The sample is a ramp (frame i holds i / DIV), the clip 1 bar of it, so the
 * frame heard, and which way it runs, is read from the output: in the middle
 * of every 1/16 of the song, from a start at each of several places. */
#include "song_test_util.h"
#include <sys/stat.h>
#include <unistd.h>
#include <stdlib.h>

enum { M_PITCH, M_VINTAGE, M_WARP, M_FREE_TAPE, M_FREE_WARP, M_N };
static const char *const MNAME[M_N] = { "Pitch", "Vintage", "Warp", "Free Tape", "Free Warp" };
enum { K_LOOP, K_SHOT, K_PPF, K_PPB, K_SHOT_BWD, K_N };
static const char *const KNAME[K_N] = { "Loop", "Shot", "Loop PPf", "Loop PPb", "Shot Bwd" };
#define STEP_F 5512.5                        /* frames a 1/16 at 120 */
#define LAG 230                              /* the transport's first tick, frames after its first block */
#define CLIP_S 16                            /* the clip, steps */

static char g_root[256], g_what[400];
static int g_mode, g_kind, g_fail, g_checks, g_shown;
static int g_smp = 32;                       /* the sample Free plays (Start..End), steps: longer than the clip */

static void le(FILE *f, uint32_t v, int n) { while (n--) { fputc((int)(v & 255), f); v >>= 8; } }
#define DIV (g_smp / 4)                      /* the ramp: sample frames a step of it */
static void write_ramp(const char *path) {
    FILE *f = fopen(path, "wb");
    const uint32_t n = (uint32_t)(g_smp * STEP_F);
    HX_ASSERT(f, "the ramp could not be written");
    fwrite("RIFF", 1, 4, f); le(f, 36 + n * 2, 4); fwrite("WAVEfmt ", 1, 8, f); le(f, 16, 4); le(f, 1, 2); le(f, 1, 2);
    le(f, 44100, 4); le(f, 88200, 4); le(f, 2, 2); le(f, 16, 2); fwrite("data", 1, 4, f); le(f, n * 2, 4);
    for (uint32_t i = 0; i < n; i++) le(f, 100 + i / (uint32_t)DIV, 2);     /* (100: never 0 where it sounds) */
    fclose(f);
}
static void blk(hx_t *h) { au_warp_service((seq8_instance_t *)h->inst); hx_render(h, 1); }
static void wait_jobs(hx_t *h) {
    seq8_instance_t *I = (seq8_instance_t *)h->inst;
    for (int k = 0; k < 8000 && (song_jobs_busy(I) || au_slot(I, 4, I->tracks[4].active_clip)->state == 1); k++) { blk(h); usleep(200); }
    HX_ASSERT(!song_jobs_busy(I), "the jobs never finished");
}
static void ok(hx_t *h, const char *k, const char *v) {
    char m[200];
    hx_set_param(h, k, v);
    wait_jobs(h);
    snprintf(m, sizeof m, "%s \"%s\" refused: %d", k, v, song_dg(h).err);
    HX_ASSERT(song_dg(h).err == SONG_JOB_OK, m);
}
static int is_shot(void) { return g_kind == K_SHOT || g_kind == K_SHOT_BWD; }
static int is_free(void) { return g_mode == M_FREE_TAPE || g_mode == M_FREE_WARP; }
static hx_t *rig(void) {
    char p[500];
    au_warp_manual = 1;
    hx_t *h = hx_create(NULL);
    HX_NO_LEAD(h);
    seq8_instance_t *I = (seq8_instance_t *)h->inst;
    snprintf(I->state_path, sizeof I->state_path, "%s/proj/dAVEBOx/seq8sa-state.json", g_root);
    hx_set_param(h, "t4_convert_to_audio", "");
    snprintf(p, sizeof p, "0|%s/ramp%d.wav", g_root, g_smp);
    hx_set_param(h, "t4_au_pick", p);
    for (int i = 0; i < 4000 && au_slot(I, 4, 0)->state != 2; i++) { blk(h); usleep(500); }
    HX_ASSERT(au_slot(I, 4, 0)->state == 2, "setup: the ramp did not load");
    hx_set_param(h, "t4_au_set_orig", "0 0");
    hx_set_param(h, "t4_au_set_sync", g_mode == M_VINTAGE ? "0 1" : g_mode == M_WARP || g_mode == M_FREE_WARP ? "0 0" : "0 2");
    if (is_free()) hx_set_param(h, "t4_au_set_free", "0 1");
    hx_set_param(h, "t4_clip_length", "16"); hx_render(h, 4);
    hx_set_param(h, "t4_au_set_shot", is_shot() ? "0 1" : "0 0");
    hx_set_param(h, "t4_au_set_dir", g_kind == K_PPF ? "0 2" : g_kind == K_PPB ? "0 3" : g_kind == K_SHOT_BWD ? "0 1" : "0 0");
    hx_render(h, 4);
    HX_ASSERT(I->tracks[4].clips[0].length == CLIP_S && au_shot(I, 4, 0) == is_shot(), "setup did not take");
    song_note(h, 7, 2, 0, 40);                               /* (what closes the song, on another track) */
    return h;
}

/* ---- the rule ------------------------------------------------------------ */
/* a region as the test laid it out: its clip is at step `off` of its time at
 * its start, launched when that time was `e0` (a chain's first) */
typedef struct { int start, len, off, e0, reps; } lay_t;     /* reps: > 0, a copy's span (made longer, it repeats that) */
/* what is heard x steps into region r: 0 silence; else the frame of the
 * sample (*fr) and its way (+1 / -1) */
static int want_at(const lay_t *r, double x, double *fr) {
    double T = r->off + x;
    if (r->reps && x >= r->reps) {
        if (is_shot()) return 0;                             /* (once) */
        T = r->off + (x - r->reps * (int)(x / r->reps));
    }
    const double P = is_free() ? g_smp : CLIP_S;
    double t = is_free() && !is_shot() ? T - r->e0 : T;      /* (Free: its own time, from its launch) */
    if (is_shot() && t >= P) return 0;
    const int pass = (int)(t / P) - (is_free() || is_shot() ? 0 : (int)(r->e0 / P));
    const double in = t - P * (int)(t / P);
    const int back = g_kind == K_SHOT_BWD || (g_kind == K_PPF && (pass & 1)) || (g_kind == K_PPB && !(pass & 1));
    *fr = (back ? g_smp - in : in) * STEP_F;                  /* (backwards: from its End) */
    return back ? -1 : 1;
}

#define OUT_MAX (200 * 5513)
static int16_t out[OUT_MAX + 256 + LAG];
/* the song from step `from` for `steps`, the Audio track's output */
static int play(hx_t *h, int from, int steps) {
    char v[16];
    int done = 0;
    const int need = (int)(steps * STEP_F) + LAG;
    HX_ASSERT(need < OUT_MAX, "a song too long for the capture");
    snprintf(v, sizeof v, "%d", from);
    hx_set_param(h, "song_play", v);
    while (done < need) {
        hx_stub_feed_reset();                                /* (a block not fed reads as silence) */
        blk(h);
        const int16_t *x = hx_stub_feed_last(4);
        for (int f = 0; f < 128; f++) out[done + f] = x ? x[f * 2] : 0;
        done += 128;
    }
    return done;
}
static void stop(hx_t *h) {
    hx_set_param(h, "transport", "stop");
    for (int i = 0; i < 48; i++) blk(h);
}
static void bad(const char *fmt, int step, int from, double got, double want, const char *more) {
    char m[300];
    g_fail++;
    if (g_shown++ > 60) return;
    snprintf(m, sizeof m, fmt, step, from, got, want, more);
    printf("  %s, %s — %s: %s\n", MNAME[g_mode], KNAME[g_kind], g_what, m);
}
/* the middle of step `s` of the song, played from `from` at output step `o` */
static void check_step(const lay_t *l, int n, int s, int from, int o) {
    const lay_t *r = NULL;
    for (int i = 0; i < n; i++) if (s >= l[i].start && s < l[i].start + l[i].len) r = &l[i];
    const int a = (int)((o + 0.5) * STEP_F) + LAG, d = 1200;
    const int got = out[a] ? (out[a + d] < out[a - d] ? -1 : 1) : 0;
    double fr = 0;
    const int want = r ? want_at(r, s - r->start + 0.5, &fr) : 0;
    g_checks++;
    if (got != want) {
        bad("step %d (from %d) heard %.0f, want %.0f (1 forwards, -1 backwards, 0 silent)%s", s, from, got, want, "");
        return;
    }
    if (!want) {
        for (int f = a - d; f < a + d; f++) if (out[f]) { bad("step %d (from %d) not silent: %.0f, want %.0f%s", s, from, out[f], 0, ""); break; }
        return;
    }
    const double g = (out[a] - 100) * (double)DIV, tol = g_mode == M_FREE_WARP ? 700 : 140;     /* (the stretcher on its own clock is heard its lead late) */
    if (g - fr > tol || fr - g > tol) bad("step %d (from %d) plays frame %.0f, want %.0f%s", s, from, g, fr, "");
}
/* the whole song against its layout, from its start and from inside */
static void check_song(hx_t *h, const char *what, const lay_t *l, int n) {
    static const int from[] = { 0, 4, 10, 16, 20, 30, 36, 52 };
    int end = 0;
    for (int i = 0; i < n; i++) if (l[i].start + l[i].len > end) end = l[i].start + l[i].len;
    snprintf(g_what, sizeof g_what, "%s", what);
    for (int k = 0; k < (int)(sizeof from / sizeof from[0]); k++) {
        if (from[k] >= end) continue;
        play(h, from[k], end - from[k]);
        stop(h);
        for (int s = from[k]; s < end; s++) check_step(l, n, s, from[k], s - from[k]);
    }
}
/* one linked region of the clip over [at, at + len) */
static void link_rg(hx_t *h, int at, int len) {
    char v[32];
    snprintf(v, sizeof v, "%d 4 0", at); hx_set_param(h, "song_link", v); hx_set_param(h, "song_link_done", "");
    snprintf(v, sizeof v, "%d %d", at, len); hx_set_param(h, "song_len", v);
}
/* ...and something after them, so the song does not end on the last */
static void tail(hx_t *h, int at) {
    char v[32];
    snprintf(v, sizeof v, "%d 7 2", at); hx_set_param(h, "song_link", v); hx_set_param(h, "song_link_done", "");
}
/* the track's offsets are as the layout says (the layouts are the test's) */
static void same_lay(hx_t *h, const lay_t *l, int n) {
    for (int i = 0; i < n; i++) {
        song_rb_entry_t e;
        HX_ASSERT(song_entry_at(h, 4, (uint32_t)l[i].start, &e) >= 0 && (int)e.len == l[i].len, "a region is not where the layout says");
        if (e.slot >= 0) HX_ASSERT((int)e.off == l[i].off, "a link's offset is not the layout's");
    }
}

static void cases(void) {
    hx_t *h;
    /* a region longer than the clip; a copy of it; that copy made longer */
    {
        const lay_t a[1] = { { 0, 48, 0, 0, 0 } }, b[1] = { { 0, 80, 0, 0, 48 } };
        h = rig(); link_rg(h, 0, 48); tail(h, 80); same_lay(h, a, 1);
        check_song(h, "one link", a, 1);
        ok(h, "song_unique", "0");
        check_song(h, "one copy", a, 1);
        ok(h, "song_len", "0 80");
        check_song(h, "a copy made longer", b, 1);
        ok(h, "song_split", "64");                           /* (cut where it has come round) */
        {   /* its second half goes on where the first stops */
            const lay_t c[1] = { { 0, 80, 0, 0, 48 } };
            check_song(h, "a longer copy split", c, 1);
        }
        hx_destroy(h);
    }
    /* a region shorter than the clip, its copy made longer: a Shot it cut
     * short is not played again, a Loop repeats what it held */
    {
        const lay_t a[1] = { { 0, 8, 0, 0, 0 } }, b[1] = { { 0, 24, 0, 0, 8 } };
        h = rig(); link_rg(h, 0, 8); tail(h, 24);
        ok(h, "song_unique", "0");
        check_song(h, "a copy shorter than the clip", a, 1);
        ok(h, "song_len", "0 24");
        check_song(h, "a copy shorter than the clip, made longer", b, 1);
        hx_destroy(h);
    }
    /* a Free Shot of a sample much longer than its clip, cut by its region
     * and made longer: over from there, its time in the clip's loop or not */
    if (is_free() && is_shot()) {
        const lay_t b[1] = { { 0, 80, 0, 0, 48 } };
        g_smp = 64;
        h = rig(); link_rg(h, 0, 48); tail(h, 80);
        ok(h, "song_unique", "0"); ok(h, "song_len", "0 80");
        check_song(h, "a long sample's copy made longer", b, 1);
        ok(h, "song_split", "56");
        check_song(h, "a long sample's copy made longer, then split", b, 1);
        hx_destroy(h);
        g_smp = 32;
    }
    /* placed again and again, end to end: each plays a Shot, a Loop carries on */
    {
        lay_t a[3] = { { 0, 32, 0, 0, 0 }, { 32, 16, 0, 0, 0 }, { 48, 24, 0, 0, 0 } };
        if (!is_shot()) { a[1].off = 32; a[2].off = 48; }    /* (the same clip carrying straight on: one long one) */
        h = rig(); link_rg(h, 0, 32); link_rg(h, 32, 16); link_rg(h, 48, 24); tail(h, 72);
        check_song(h, "three links end to end", a, 3);
        ok(h, "song_combine", "0 48");
        check_song(h, "three links combined", a, 3);
        hx_destroy(h);
        h = rig(); link_rg(h, 0, 32); link_rg(h, 32, 16); link_rg(h, 48, 24); tail(h, 72);
        ok(h, "song_unique", "32");
        check_song(h, "three links, the middle made unique", a, 3);
        hx_destroy(h);
        h = rig(); link_rg(h, 0, 32); link_rg(h, 32, 16); link_rg(h, 48, 24); tail(h, 72);
        ok(h, "song_unique", "48"); ok(h, "song_unique", "32");
        ok(h, "song_unique", "0");
        check_song(h, "three links made unique", a, 3);
        hx_destroy(h);
        h = rig(); link_rg(h, 0, 32); tail(h, 72);
        ok(h, "song_unique", "0");
        ok(h, "song_paste", "0 32 0 0");
        {
            const lay_t p[2] = { { 0, 32, 0, 0, 0 }, { 32, 32, 0, 0, 0 } };
            check_song(h, "a copy pasted after itself", p, 2);
        }
        hx_destroy(h);
    }
    /* split on the bar, and inside the Shot: nothing is heard of it */
    for (int cut = 8; cut <= 32; cut += 12) {
        const lay_t a[2] = { { 0, cut, 0, 0, 0 }, { cut, 48 - cut, cut, 0, 0 } };
        char v[16], w[80];
        snprintf(v, sizeof v, "%d", cut);
        for (int how = 0; how < 6; how++) {
            static const char *const HN[6] = { "a link split", "a link split, then both unique", "a copy split",
                                               "a link split, then combined", "a link split, its second half unique",
                                               "a link split, its first half unique" };
            h = rig(); link_rg(h, 0, 48); tail(h, 48);
            if (how == 2) ok(h, "song_unique", "0");
            ok(h, "song_split", v);
            same_lay(h, a, 2);
            if (how == 1) { ok(h, "song_unique", v); ok(h, "song_unique", "0"); }
            if (how == 3) { char c[24]; snprintf(c, sizeof c, "0 %d", cut); ok(h, "song_combine", c); }
            if (how == 4) ok(h, "song_unique", v);
            if (how == 5) ok(h, "song_unique", "0");
            snprintf(w, sizeof w, "%s at %d", HN[how], cut);
            check_song(h, w, a, 2);
            hx_destroy(h);
        }
    }
    /* the song's loop turning back into the middle of the region */
    for (int uq = 0; uq < 2; uq++) {
        const lay_t a[1] = { { 0, 48, 0, 0, 0 } };
        h = rig(); link_rg(h, 0, 48); tail(h, 48);
        if (uq) ok(h, "song_unique", "0");
        hx_set_param(h, "song_loop", "20 40"); hx_set_param(h, "song_loop_on", "1");
        snprintf(g_what, sizeof g_what, "a loop round steps 20-40 of a %s", uq ? "copy" : "link");
        play(h, 0, 80);
        for (int o = 0; o < 80; o++) check_step(a, 1, o < 40 ? o : 20 + (o - 40) % 20, 0, o);
        stop(h);
        hx_destroy(h);
    }
}

/* Session recorded over the song (Layer) while track 1, pressed off it, still
 * plays the copy it was on past that copy's end: its region from there is
 * unique, so the Audio track's link in it becomes a copy — of the clip on the
 * pass it is on there (24 steps into a clip of 8, carried on), not from its
 * top. Frame for frame what the song played before. */
static void case_recorded(void) {
    static int16_t was[OUT_MAX + 256 + LAG];
    song_rb_region_t rg;
    const int steps = 48;
    hx_t *h = rig();
    seq8_instance_t *I = (seq8_instance_t *)h->inst;
    hx_set_param(h, "t4_clip_length", "8"); hx_render(h, 4);
    song_note(h, 1, 0, 0, 60); song_note(h, 1, 1, 0, 64);
    link_rg(h, 0, 24);  hx_set_param(h, "song_link", "0 1 0");  hx_set_param(h, "song_link_done", "");
    link_rg(h, 24, 24); hx_set_param(h, "song_link", "24 1 0"); hx_set_param(h, "song_link_done", "");
    tail(h, steps);
    ok(h, "song_unique", "0");
    hx_set_param(h, "launch_quant", "5");                    /* 1 bar */
    const int n = play(h, 0, steps);
    stop(h);
    memcpy(was, out, (size_t)n * sizeof *out);
    hx_set_param(h, "song_play", "0");
    for (int g = 0; g < 20000 && I->global_tick < 2; g++) blk(h);
    hx_set_param(h, "song_sq", "0");
    for (int g = 0; g < 20000 && I->global_tick < 20; g++) blk(h);
    hx_set_param(h, "t1_launch_clip", "1");                  /* lands at 32 */
    for (int g = 0; g < 20000 && I->global_tick < 40; g++) blk(h);
    hx_set_param(h, "song_sq_end", "");
    stop(h);
    wait_jobs(h);
    HX_ASSERT(song_region_at(h, 24, &rg) >= 0 && rg.start == 24 && rg.len == 8 && (rg.flags & SONG_SR_UNIQUE),
              "recorded: rig: no unique region where track 1 played its old copy on");
    play(h, 0, steps);
    stop(h);
    snprintf(g_what, sizeof g_what, "Session recorded over it");
    for (int x = 0; x < n; x++) {
        g_checks += x % 5512 == 0;
        if (abs(out[x] - was[x]) <= (g_mode == M_WARP || g_mode == M_FREE_WARP)) continue;
        bad("step %d (from %d) plays %.0f, %.0f before%s", (int)(x / STEP_F), 0, out[x], was[x], "");
        break;
    }
    hx_destroy(h);
}

int main(void) {
    char p[400];
    snprintf(g_root, sizeof g_root, "/tmp/hx_songshot_%d", (int)getpid());
    mkdir(g_root, 0775);
    snprintf(p, sizeof p, "%s/proj", g_root); mkdir(p, 0775);
    snprintf(p, sizeof p, "%s/proj/dAVEBOx", g_root); mkdir(p, 0775);
    for (g_smp = 64; g_smp >= 32; g_smp -= 32) { snprintf(p, sizeof p, "%s/ramp%d.wav", g_root, g_smp); write_ramp(p); }
    g_smp = 32;
    const int m0 = getenv("SHOT_MODE") ? atoi(getenv("SHOT_MODE")) : -1, k0 = getenv("SHOT_KIND") ? atoi(getenv("SHOT_KIND")) : -1;
    for (g_mode = 0; g_mode < M_N; g_mode++)
        for (g_kind = 0; g_kind < K_N; g_kind++) {
            if ((m0 >= 0 && g_mode != m0) || (k0 >= 0 && g_kind != k0)) continue;
            const int f0 = g_fail, c0 = g_checks;
            g_shown = 0;
            cases();
            case_recorded();
            printf("  %s, %s: %d of %d places wrong\n", MNAME[g_mode], KNAME[g_kind], g_fail - f0, g_checks - c0);
        }
    HX_ASSERT(g_fail == 0, "a Shot or a Dir is not heard as the clip plays it there");
    printf("PASS: Shot and Dir in the song (%d places heard)\n", g_checks);
    return 0;
}
