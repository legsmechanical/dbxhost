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
 *   - the origin round-trips save / load, and a project with no song saves no
 *     origin at all. */
#include "song_test_util.h"
#include <sys/stat.h>
#include <unistd.h>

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
static void wait_jobs(hx_t *h) {
    seq8_instance_t *I = (seq8_instance_t *)h->inst;
    for (int k = 0; k < 8000 && (I->song.ur.busy || I->song.job_head != I->song.job_tail
                                 || au_slot(I, 4, I->tracks[4].active_clip)->state == 1); k++) {
        hx_render(h, 1);
        usleep(200);                                   /* (a copy's sample loads on its own thread) */
    }
    HX_ASSERT(!I->song.ur.busy && I->song.job_head == I->song.job_tail, "the jobs never finished");
}
static void key(hx_t *h, const char *k, const char *fmt, int a, int b, int c) {
    char v[64];
    snprintf(v, sizeof v, fmt, a, b, c);
    hx_set_param(h, k, v);
}
static const song_rg_t *rg_at(seq8_instance_t *I, uint32_t start) {
    for (int i = 0; i < I->song.rg_n[4]; i++) if (I->song.rg[4][i].start == start) return &I->song.rg[4][i];
    return NULL;
}

static char g_root[256];
static int g_mode;
static hx_t *rig(void) {
    char pth[400];
    au_warp_manual = 1;                                /* Warp by hand, one service a block: repeatable */
    hx_t *h = hx_create(NULL);
    HX_NO_LEAD(h);
    seq8_instance_t *I = (seq8_instance_t *)h->inst;
    snprintf(I->state_path, sizeof I->state_path, "%s/proj/dAVEBOx/seq8sa-state.json", g_root);
    hx_set_param(h, "t4_convert_to_audio", "");
    snprintf(pth, sizeof pth, "0|%s/src/ramp.wav", g_root);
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
/* play the song from 0 for `nb` blocks into out (mono: the left channel) */
static void take(hx_t *h, int16_t *out, int nb, int at, const char *k, const char *v, int *swapped) {
    seq8_instance_t *I = (seq8_instance_t *)h->inst;
    hx_stub_feed_reset();
    song_play_from(h, 0);
    if (swapped) *swapped = -1;
    for (int b = 0; b < nb; b++) {
        if (k && b == at) hx_set_param(h, k, v);
        blk(h);
        if (k && swapped && b >= at && *swapped < 0 && !I->song.uq.op) *swapped = b;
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
static void repeats(const int16_t *out, int a, int b, int lo, int hi, const char *what) {
    int same = 0;
    char m[200];
    for (int x = lo; x < hi; x++) {
        const int d = out[a + x] - out[b + x];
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

int main(void) {
    char pth[400];
    snprintf(g_root, sizeof g_root, "/tmp/hx_auorg_%d", (int)getpid());
    mkdir(g_root, 0775);
    snprintf(pth, sizeof pth, "%s/src", g_root); mkdir(pth, 0775);
    snprintf(pth, sizeof pth, "%s/proj", g_root); mkdir(pth, 0775);
    snprintf(pth, sizeof pth, "%s/proj/dAVEBOx", g_root); mkdir(pth, 0775);
    snprintf(pth, sizeof pth, "%s/src/ramp.wav", g_root); write_ramp(pth, 4.0);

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
            const song_rg_t *r = rg_at(I, 0);
            HX_ASSERT(r && !SONG_RG_LINKED(r), "setup: unique");
            const au_clip_t *a = au_slot(I, 4, CLIP_HID0 + r->row);
            const clip_t *cl = &I->tracks[4].clips[CLIP_HID0 + r->row];
            snprintf(m, sizeof m, "Make unique (%s): origin %u, its source %u, its loop %u ticks", MNAME[g_mode], a->org, a->olen, (unsigned)cl->length * cl->ticks_per_step);
            HX_ASSERT(a->olen == 32u * TICKS_PER_STEP && a->org == 0 && (uint32_t)cl->length * cl->ticks_per_step == 16u * TICKS_PER_STEP && r->off == 0, m);
            hx_set_param(h, "song_len", "0 48");      /* made longer: three times its span */
            take(h, F, 3 * SPAN / 128 + 8, -1, NULL, NULL, NULL);
            /* (the second pass against the third: Warp's first frames wait for the stretcher's lead) */
            if (g_mode != M_FREE) repeats(F, SPAN, 2 * SPAN, 600, SPAN - 600, "a lengthened unique region");
            else {
                /* Free runs on its own, not cut by the clip: it plays on through
                 * the repeat, the source's next bar (its origin is where it starts) */
                snprintf(m, sizeof m, "Free: it was restarted at its loop (%d at the repeat, %d a bar before)", F[2 * SPAN + 300], F[SPAN + 300]);
                HX_ASSERT(F[2 * SPAN + 300] != F[SPAN + 300], m);
            }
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
            hx_set_param(h, "song_split", "16");
            wait_jobs(h);
            const song_rg_t *r1 = rg_at(I, 0), *r2 = rg_at(I, 16);
            HX_ASSERT(r1 && r2 && !SONG_RG_LINKED(r1) && !SONG_RG_LINKED(r2) && r1->row != r2->row, "setup: two halves");
            const au_clip_t *a1 = au_slot(I, 4, CLIP_HID0 + r1->row), *a2 = au_slot(I, 4, CLIP_HID0 + r2->row);
            snprintf(m, sizeof m, "Split (%s): origins %u / %u", MNAME[g_mode], a1->org, a2->org);
            HX_ASSERT(a1->org == 0 && a2->org == 16u * TICKS_PER_STEP && a1->olen == a2->olen && a1->olen, m);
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
                for (int i = 0; i < I->song.rg_n[4] && nw < 8; i++) {
                    const int c = CLIP_HID0 + I->song.rg[4][i].row;
                    const au_clip_t *x = au_slot(I, 4, c);
                    was[nw].c = c; was[nw].org = x->org; was[nw].olen = x->olen; was[nw].ols = x->ols;
                    was[nw].len = I->tracks[4].clips[c].length; was[nw].tps = I->tracks[4].clips[c].ticks_per_step;
                    nw++;
                }
                song_save_blob(I, blob);
                HX_ASSERT(strstr(blob, " og=0 ol=768 ob=0") && strstr(blob, " og=384 ol=768 ob=0"), "the origins were not saved");
                hx_destroy(h);
                h = rig();
                I = (seq8_instance_t *)h->inst;
                song_load_blob(I, blob);
                for (int i = 0; i < nw; i++) {
                    const au_clip_t *y = au_slot(I, 4, was[i].c);
                    HX_ASSERT(y->org == was[i].org && y->olen == was[i].olen && y->ols == was[i].ols
                              && I->tracks[4].clips[was[i].c].length == was[i].len
                              && I->tracks[4].clips[was[i].c].ticks_per_step == was[i].tps,
                              "a copy's origin or span did not round-trip");
                }
                hx_destroy(h);
                /* no song: no origin saved (an older build reads the file as before) */
                h = rig();
                song_save_blob((seq8_instance_t *)h->inst, blob);
                HX_ASSERT(!strstr(blob, " og=") && !strstr(blob, " ol="), "a project with no song saved an origin");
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
            hx_set_param(h, "song_split", "16");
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
            const song_rg_t *r = rg_at(I, 0);
            HX_ASSERT(r && !SONG_RG_LINKED(r) && au_slot(I, 4, CLIP_HID0 + r->row)->olen == 768, "setup: a ping-pong copy");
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
                if (st == 0) hx_set_param(h, "song_split", "16");
                else if (st == 1) hx_set_param(h, "song_unique", "0");
                else hx_set_param(h, "song_split", "24");
                wait_jobs(h);
                if (st == 1) {
                    const song_rg_t *r1 = rg_at(I, 0), *r2 = rg_at(I, 16);
                    const clip_t *c1 = r1 ? &I->tracks[4].clips[CLIP_HID0 + r1->row] : NULL;
                    HX_ASSERT(r1 && !SONG_RG_LINKED(r1) && (uint32_t)c1->length * c1->ticks_per_step == 16u * TICKS_PER_STEP,
                              "setup: the first half its own span");
                    /* its loop's top (its counter back at 0) is where the second half carries on */
                    HX_ASSERT(r2 && song_au_continues(I, 4, CLIP_HID0 + r1->row, CLIP_HID0 + r2->row, 0, 0),
                              "the second half does not read as carrying on from the first");
                }
                if (st == 2) {
                    const song_rg_t *r3 = rg_at(I, 24);
                    HX_ASSERT(r3 && au_slot(I, 4, CLIP_HID0 + r3->row)->org == 24u * TICKS_PER_STEP, "a copy of a copy: not its source's origin");
                }
                take(h, G, NB, -1, NULL, NULL, NULL);
                for (int x = 0; x < NB * 128; x++)
                    if (F[x] != G[x]) {
                        snprintf(m, sizeof m, "%s, played through (%s): frame %d is %d, %d before", STEP[st], MNAME[g_mode], x, G[x], F[x]);
                        HX_ASSERT(0, m);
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
            HX_ASSERT(rg_at(I, 0) && rg_at(I, 16) && !SONG_RG_LINKED(rg_at(I, 16)), "setup: two unique regions");
            {   /* the second does not carry on from the first (each from the clip's top) */
                const int ca = CLIP_HID0 + rg_at(I, 0)->row, cb = CLIP_HID0 + rg_at(I, 16)->row;
                HX_ASSERT(!song_au_continues(I, 4, ca, cb, 0, 0), "two regions of the clip's top read as one carrying on");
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
            hx_set_param(h, "song_split", "16");                 /* [16,40): 16 to the clip's end, 8 from its top */
            wait_jobs(h);
            const song_rg_t *r = rg_at(I, 16);
            HX_ASSERT(r && !SONG_RG_LINKED(r) && au_slot(I, 4, CLIP_HID0 + r->row)->org == 384, "setup: a copy across its source's end");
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
        /* ---- Make unique and Split while the song plays: frame for frame ---- */
        for (int op = 0; op < 2; op++) {
            hx_t *h = rig();
            seq8_instance_t *I = (seq8_instance_t *)h->inst;
            int swapped;
            for (int run = 0; run < 2; run++) {
                hx_set_param(h, "song_clear", "");
                key(h, "song_link", "%d %d %d", 0, 4, 0); hx_set_param(h, "song_link_done", "");
                hx_set_param(h, "song_len", "0 64");
                const int at = op ? 300 : 700;
                take(h, run ? G : F, 3 * SPAN / 128, run ? at : -1, op ? "song_split" : "song_unique", op ? "40" : "0", run ? &swapped : NULL);
            }
            snprintf(m, sizeof m, "%s (%s): no swap", op ? "Split" : "Make unique", MNAME[g_mode]);
            HX_ASSERT(swapped > 0 && I->song.job_err == SONG_JOB_OK, m);
            for (int x = 0; x < 3 * SPAN / 128 * 128; x++)
                if (F[x] != G[x]) {
                    snprintf(m, sizeof m, "%s while playing (%s): frame %d is %d, was %d (block %d, swap at %d)",
                             op ? "Split" : "Make unique", MNAME[g_mode], x, G[x], F[x], x / 128, swapped);
                    HX_ASSERT(0, m);
                }
            hx_destroy(h);
        }
    }
    printf("PASS: an Audio track's unique copy is its span, in every play mode: repeats, split halves, swaps, save / load\n");
    return 0;
}
