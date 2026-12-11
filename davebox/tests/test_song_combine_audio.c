/* tests/test_song_combine_audio.c — Combine on an Audio track: the combined
 * region's clip is a COMPOSITE (au_clip_t npart) — the regions it was made of
 * stay what plays, each a part (a unique region's row as it was, a linked
 * one's copy of its span), silence between them. With ramp samples (two
 * clips, two samples) in each play mode — Loop (Pitch), Vintage, Warp,
 * REMIX, Free:
 *   - combined, the song is frame for frame what it was (a unique region, a
 *     gap, a linked region of another sample);
 *   - made longer it repeats its span (its parts and its silence);
 *   - split, each half plays as before, and made longer repeats only itself;
 *   - it saves and loads (its parts' rows with it);
 *   - pasted, the paste names the same parts and plays them; combined again,
 *     the parts carry into the new one; the track converted, they go;
 *   - deleted, its parts' rows are let go;
 *   - near the cap, the rows its linked parts' copies take count: refused
 *     (SONG FULL) where they would pass it; and its unique parts' rows are
 *     not freed (they stay as its parts), only a composite's own row. */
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
static void key(hx_t *h, const char *k, const char *fmt, int a, int b, int c) {
    char v[64];
    snprintf(v, sizeof v, fmt, a, b, c);
    hx_set_param(h, k, v);
}
/* track 4's entry at step start as the UI reads it (song_rg_4), into *e; NULL: none */
static const song_rb_entry_t *rg_at(hx_t *h, uint32_t start, song_rb_entry_t *e) {
    return song_entry_at(h, 4, start, e) >= 0 ? e : NULL;
}
/* the song-wide regions (song_sr), and how many of them are unique */
static song_rb_region_t g_sr[SONG_RB_MAX];
static int sr_n(hx_t *h) { return song_regions(h, g_sr); }
static int sr_unique(hx_t *h) {
    int n = 0;
    const int k_n = song_regions(h, g_sr);
    for (int k = 0; k < k_n; k++) n += (g_sr[k].flags & SONG_SR_UNIQUE) != 0;
    return n;
}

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

static int diff_at(const int16_t *A, const int16_t *B, int from, int to) {
    for (int x = from; x < to; x++) if (A[x] != B[x]) return x;
    return -1;
}
static int combine(hx_t *h, int a, int b) {
    key(h, "song_combine", "%d %d", a, b, 0);
    wait_jobs(h);
    return song_dg(h).err;
}
/* the song: slot 0 (ramp.wav) linked at 0 for 16 steps, made unique; a gap;
 * slot 1 (ramp8.wav) linked at 24 for 16; another track's region at 48 */
static hx_t *song(void) {
    char pth[400];
    hx_t *h = rig();
    seq8_instance_t *I = (seq8_instance_t *)h->inst;
    snprintf(pth, sizeof pth, "1|%s/src/ramp8.wav", g_root);
    hx_set_param(h, "t4_au_pick", pth);
    for (int i = 0; i < 4000 && au_slot(I, 4, 1)->state != 2; i++) { hx_render(h, 1); usleep(500); }
    HX_ASSERT(au_slot(I, 4, 1)->state == 2, "setup: the second sample did not load");
    hx_set_param(h, "t4_au_set_orig", "1 0");
    hx_set_param(h, "t4_au_set_sync", g_mode == M_VINTAGE ? "1 1" : g_mode == M_WARP ? "1 0" : "1 2");
    if (g_mode == M_FREE) hx_set_param(h, "t4_au_set_free", "1 1");
    song_note(h, 1, 0, 0, 60); song_note(h, 1, 0, 3, 64);     /* (a melodic track in both: baked beside it) */
    key(h, "song_link", "%d %d %d", 0, 4, 0); key(h, "song_link", "%d %d %d", 0, 1, 0); hx_set_param(h, "song_link_done", "");
    hx_set_param(h, "song_len", "0 16");
    hx_set_param(h, "song_unique", "0");
    wait_jobs(h);
    key(h, "song_link", "%d %d %d", 24, 4, 1); key(h, "song_link", "%d %d %d", 24, 1, 0); hx_set_param(h, "song_link_done", "");
    hx_set_param(h, "song_len", "24 16");
    key(h, "song_link", "%d %d %d", 48, 7, 2); hx_set_param(h, "song_link_done", "");
    HX_ASSERT(sr_n(h) == 3 && (g_sr[0].flags & SONG_SR_UNIQUE) && !(g_sr[1].flags & SONG_SR_UNIQUE),
              "setup: a unique region, a gap, a linked one");
    return h;
}
#define STEP_F 5512.5

int main(void) {
    char pth[400], m[240];
    snprintf(g_root, sizeof g_root, "/tmp/hx_aucomb_%d", (int)getpid());
    mkdir(g_root, 0775);
    snprintf(pth, sizeof pth, "%s/src", g_root); mkdir(pth, 0775);
    snprintf(pth, sizeof pth, "%s/proj", g_root); mkdir(pth, 0775);
    snprintf(pth, sizeof pth, "%s/proj/dAVEBOx", g_root); mkdir(pth, 0775);
    snprintf(pth, sizeof pth, "%s/src/ramp.wav", g_root); write_ramp(pth, 4.0);
    snprintf(pth, sizeof pth, "%s/src/ramp8.wav", g_root); write_ramp8(pth, 4.0);
    const int NB = (int)(48 * STEP_F / 128);

    for (g_mode = 0; g_mode < M_N; g_mode++) {
        /* ---- combined, stopped: frame for frame ---- */
        {
            hx_t *h = song();
            seq8_instance_t *I = (seq8_instance_t *)h->inst;
            take(h, F, NB, -1, NULL, NULL, NULL);
            const uint64_t before = song_track_rows(&I->song, 4);   /* internal: the track's rows in use (song_track_rows) — no read-back */
            HX_ASSERT(combine(h, 0, 24) == SONG_JOB_OK, "combined");
            song_rb_entry_t rb;
            const song_rb_entry_t *r = rg_at(h, 0, &rb);
            HX_ASSERT(sr_n(h) == 2 && r && r->len == 40 && g_sr[0].flags == SONG_SR_UNIQUE
                      && g_sr[0].tracks == 0x12, "one region, unique, 0..40, both tracks");
            const au_clip_t *cl = au_slot(I, 4, CLIP_HID0 + r->row);
            snprintf(m, sizeof m, "%s: a composite of two parts (%d), span 40 (%u)", MNAME[g_mode], cl->npart, cl->pspan);
            HX_ASSERT(cl->npart == 2 && cl->pspan == 40 && !cl->name[0], m);
            HX_ASSERT(cl->pst[0] == 0 && cl->pln[0] == 16 && cl->pst[1] == 24 && cl->pln[1] == 16, "the parts where the regions were");
            HX_ASSERT((before >> cl->prow[0]) & 1u, "the unique region's row is its part, as it was");
            HX_ASSERT(I->song.prows[4] == ((1ull << cl->prow[0]) | (1ull << cl->prow[1])), "the parts' rows are the song's");   /* internal: the rows composites name as parts (song.prows) — no read-back */
            HX_ASSERT(!I->song.hold[4] && !song_jobs_busy(I), "rows held");   /* internal: the rows an edit holds (song.hold) — no read-back */
            /* opened in the region clip editor (stopped), it shows what plays: its first part's clip */
            {
                char fv[16];
                snprintf(fv, sizeof fv, "4 %d", r->id);
                hx_set_param(h, "song_edit", fv);
                HX_ASSERT(I->tracks[4].active_clip == CLIP_HID0 + cl->prow[0], "Track View opens the composite empty, not its part");
                hx_set_param(h, "song_edit", "4 0");      /* (closed again) */
            }
            take(h, G, NB, -1, NULL, NULL, NULL);
            int d = diff_at(F, G, 0, NB * 128);
            snprintf(m, sizeof m, "%s combined: frame %d is %d, %d before", MNAME[g_mode], d, d >= 0 ? G[d] : 0, d >= 0 ? F[d] : 0);
            HX_ASSERT(d < 0, m);

            /* ---- combined again, with the region after it: the composite's
             * parts go into the new one as they were ---- */
            if (g_mode == M_PITCH) {
                song_save_blob(I, song_blob);         /* (back to this after) */
                const int p0 = cl->prow[0], p1 = cl->prow[1];
                HX_ASSERT(combine(h, 0, 48) == SONG_JOB_OK && sr_n(h) == 1, "combined with the region after");
                song_rb_entry_t rb2;
                const song_rb_entry_t *r2 = rg_at(h, 0, &rb2);
                const au_clip_t *c2 = au_slot(I, 4, CLIP_HID0 + r2->row);
                HX_ASSERT(c2->npart == 2 && c2->pst[1] == 24 && c2->prow[0] == p0 && c2->prow[1] == p1,
                          "nested: the same parts, where they were");
                take(h, G, NB, -1, NULL, NULL, NULL);
                d = diff_at(F, G, 0, NB * 128);
                snprintf(m, sizeof m, "%s combined again: frame %d is %d, %d before", MNAME[g_mode], d, d >= 0 ? G[d] : 0, d >= 0 ? F[d] : 0);
                HX_ASSERT(d < 0, m);
                {
                    FILE *f = fopen(I->state_path, "w");
                    HX_ASSERT(f && fputs(song_blob, f) >= 0, "scratch write");
                    fclose(f);
                    seq8_load_state(I);
                    for (int i = 0; i < 4000; i++) {
                        int loading = 0;
                        for (int c = 0; c < CLIP_SLOTS; c++) loading |= au_slot(I, 4, c)->state == 1;
                        if (!loading) break;
                        hx_render(h, 1); usleep(500);
                    }
                    r = rg_at(h, 0, &rb);
                    cl = au_slot(I, 4, CLIP_HID0 + r->row);
                }
            }

            /* ---- made longer: its span again, parts and silence ---- */
            hx_set_param(h, "song_len", "0 48");
            const int NB2 = (int)(56 * STEP_F / 128);
            take(h, G, NB2, -1, NULL, NULL, NULL);
            const int sp = (int)(40 * STEP_F + 0.5);
            int bad = 0;
            for (int x = 4000; x < (int)(8 * STEP_F) - 2; x++) {   /* its second pass: steps 40..48 = its first 8 (past Warp's lead-in) */
                const int e = G[sp + x] - G[x];
                if ((g_mode == M_WARP ? 2 : 1) < (e < 0 ? -e : e)) { bad = x; break; }
            }
            snprintf(m, sizeof m, "%s made longer: frame %d of its second pass is %d, its first %d", MNAME[g_mode], bad, G[sp + bad], G[bad]);
            HX_ASSERT(!bad, m);
            hx_set_param(h, "song_len", "0 40");

            /* ---- save and load ---- */
            song_save_blob(I, song_blob);
            r = rg_at(h, 0, &rb);                       /* (as it is now: made longer and back) */
            const int row = r->row;
            const uint64_t pr = I->song.prows[4];       /* internal: the rows composites name as parts (song.prows) — no read-back */
            hx_destroy(h);
            h = rig();
            I = (seq8_instance_t *)h->inst;
            {   /* loaded from the project's own place: its samples are beside it */
                FILE *f = fopen(I->state_path, "w");
                HX_ASSERT(f && fputs(song_blob, f) >= 0, "scratch write");
                fclose(f);
                seq8_load_state(I);
            }
            for (int i = 0; i < 4000; i++) {         /* (every sample loaded: the loader's own thread) */
                int loading = 0;
                for (int c = 0; c < CLIP_SLOTS; c++) loading |= au_slot(I, 4, c)->state == 1;
                if (!loading) break;
                hx_render(h, 1); usleep(500);
            }
            HX_ASSERT(I->song.prows[4] == pr && au_slot(I, 4, CLIP_HID0 + row)->npart == 2, "loaded: the composite and its parts' rows");   /* internal: the rows composites name as parts (song.prows) — no read-back */
            r = rg_at(h, 0, &rb);
            cl = au_slot(I, 4, CLIP_HID0 + r->row);
            HX_ASSERT(r && r->row == row, "loaded: its row");
            take(h, G, NB, -1, NULL, NULL, NULL);
            d = diff_at(F, G, 0, NB * 128);
            snprintf(m, sizeof m, "%s loaded: frame %d is %d, %d before", MNAME[g_mode], d, d >= 0 ? G[d] : 0, d >= 0 ? F[d] : 0);
            HX_ASSERT(d < 0, m);

            /* ---- pasted: a composite of its own naming the same parts, and
             * it plays them there ---- */
            if (g_mode == M_PITCH) {
                hx_set_param(h, "song_paste", "0 56 0 0");
                wait_jobs(h);
                song_rb_entry_t rb2;
                const song_rb_entry_t *pr2 = rg_at(h, 56, &rb2);
                r = rg_at(h, 0, &rb);
                HX_ASSERT(song_dg(h).err == SONG_JOB_OK && pr2 && pr2->row != r->row, "pasted, a row of its own");
                const au_clip_t *pc = au_slot(I, 4, CLIP_HID0 + pr2->row);
                HX_ASSERT(pc->npart == 2 && pc->prow[0] == cl->prow[0] && pc->prow[1] == cl->prow[1], "the paste names the same parts");
                const int NB4 = (int)(100 * STEP_F / 128);
                take(h, G, NB4, -1, NULL, NULL, NULL);
                const int s56 = (int)(56 * STEP_F + 0.5);
                int bad = -1;
                for (int x = 1000; x < (int)(40 * STEP_F) - 2 && bad < 0; x++) {
                    const int e = G[s56 + x] - F[x];
                    const int in_gap = x >= (int)(16 * STEP_F) && x < (int)(24 * STEP_F) + 1000;   /* (the gap: the slot is fed nothing) */
                    if ((e < 0 ? -e : e) > 1 && !in_gap) bad = x;
                }
                snprintf(m, sizeof m, "%s pasted: frame %d is %d, %d at the original", MNAME[g_mode], bad, bad >= 0 ? G[s56 + bad] : 0, bad >= 0 ? F[bad] : 0);
                HX_ASSERT(bad < 0, m);
                hx_set_param(h, "song_clr", "-1 56 96");
                for (int i = 0; i < 8; i++) hx_render(h, 1);
                r = rg_at(h, 0, &rb);
                HX_ASSERT(au_slot(I, 4, CLIP_HID0 + r->row)->npart == 2 && I->song.prows[4], "deleting the paste kept the original's parts");   /* internal: the rows composites name as parts (song.prows) — no read-back */
            }

            /* ---- split in the gap and in a part: each piece plays as before ---- */
            hx_set_param(h, "song_split", "20");
            wait_jobs(h);
            hx_set_param(h, "song_split", "8");
            wait_jobs(h);
            HX_ASSERT(sr_n(h) == 4, "split twice");
            take(h, G, NB, -1, NULL, NULL, NULL);
            d = diff_at(F, G, 0, NB * 128);
            snprintf(m, sizeof m, "%s split: frame %d is %d, %d before", MNAME[g_mode], d, d >= 0 ? G[d] : 0, d >= 0 ? F[d] : 0);
            HX_ASSERT(d < 0, m);
            /* each piece holds only its own part and silence */
            {
                song_rb_entry_t rb8;
                const song_rb_entry_t *p8 = rg_at(h, 8, &rb8);
                const au_clip_t *pc = au_slot(I, 4, CLIP_HID0 + p8->row);
                HX_ASSERT(pc->npart == 1 && pc->pspan == 12 && pc->pln[0] == 8 && pc->poff[0] == 8, "the piece [8, 20)");
            }
            /* the piece [20, 40) made longer repeats only itself: 4 steps of
             * silence, then its part's first 4 steps, at 44 */
            hx_set_param(h, "song_len", "20 28");
            { song_rb_entry_t e; HX_ASSERT(rg_at(h, 20, &e) && rg_at(h, 20, &e)->len == 28, "setup: lengthened"); }
            {
                const int NB3 = (int)(52 * STEP_F / 128);
                take(h, G, NB3, -1, NULL, NULL, NULL);
                int bad = -1;
                const int s40 = (int)(40 * STEP_F), s44 = (int)(44 * STEP_F), s24 = (int)(24 * STEP_F);
                (void)s40;   /* (between parts the slot is fed nothing: the harness keeps its last block) */
                for (int x = 1000; x < (int)(4 * STEP_F) - 2 && bad < 0; x++) {   /* (after what played before each fades: up to ~900 frames, Warp's lead-in) */
                    const int e = G[s44 + x] - F[s24 + x];
                    if ((e < 0 ? -e : e) > (g_mode == M_WARP ? 2 : 1)) bad = x;
                }
                snprintf(m, sizeof m, "%s: the piece made longer repeats its part (frame %d)", MNAME[g_mode], bad);
                HX_ASSERT(bad < 0, m);
            }

            /* ---- the track made melodic: its copies empty as its clips do,
             * the composite with them, and its parts' rows go ---- */
            if (g_mode == M_FREE) {
                hx_set_param(h, "t4_convert_to_melodic", "1");
                conv_wait(h, 4);
                for (int i = 0; i < 16; i++) hx_render(h, 1);
                HX_ASSERT(I->tracks[4].pad_mode != PAD_MODE_AUDIO, "setup: converted");
                HX_ASSERT(!I->song.prows[4], "the parts' rows outlived the track's conversion");   /* internal: the rows composites name as parts (song.prows) — no read-back */
                song_rb_entry_t l[SONG_RB_MAX];
                const int ln = song_entries(h, 4, l);
                for (int i = 0; i < ln; i++)
                    HX_ASSERT(!au_slot(I, 4, CLIP_HID0 + l[i].row)->npart, "a composite outlived its track's conversion");
            }

            /* ---- deleted: its parts' rows go ---- */
            hx_set_param(h, "song_clear", "");
            for (int i = 0; i < 8; i++) hx_render(h, 1);
            HX_ASSERT(!I->song.prows[4], "the parts' rows outlived the song");   /* internal: the rows composites name as parts (song.prows) — no read-back */
            hx_destroy(h);
        }
        /* ---- the combined region deleted: its parts' rows go (no composite names them) ---- */
        {
            hx_t *h = song();
            HX_ASSERT(combine(h, 0, 24) == SONG_JOB_OK, "combined");
            /* the combined region deleted: its parts' rows go (no composite names them) */
            {
                seq8_instance_t *I = (seq8_instance_t *)h->inst;
                song_rb_entry_t e;
                const int pr0 = au_slot(I, 4, CLIP_HID0 + rg_at(h, 0, &e)->row)->prow[0];
                hx_set_param(h, "song_clr", "-1 0 40");
                for (int i = 0; i < 8; i++) hx_render(h, 1);
                /* Undo brings the composite back with its parts: the step kept their rows */
                HX_ASSERT(au_slot(I, 4, CLIP_HID0 + pr0)->name[0], "deleted: an undo step keeps its parts' rows");
                hx_set_param(h, "song_undo", "");
                for (int i = 0; i < 8; i++) hx_render(h, 1);
                HX_ASSERT(rg_at(h, 0, &e) && ((I->song.prows[4] >> pr0) & 1u) && au_slot(I, 4, CLIP_HID0 + pr0)->name[0],   /* internal: the rows composites name as parts (song.prows) — no read-back */
                          "Undo: the composite back, its parts with it");
                hx_set_param(h, "song_redo", "");
                for (int i = 0; i < 8; i++) hx_render(h, 1);
                hx_set_param(h, "song_undo", "");                /* and back again: Redo kept them too */
                for (int i = 0; i < 8; i++) hx_render(h, 1);
                HX_ASSERT(rg_at(h, 0, &e) && ((I->song.prows[4] >> pr0) & 1u) && au_slot(I, 4, CLIP_HID0 + pr0)->name[0],   /* internal: the rows composites name as parts (song.prows) — no read-back */
                          "Redo, Undo again: the composite back, its parts with it");
                hx_set_param(h, "song_redo", "");
                for (int i = 0; i < 8; i++) hx_render(h, 1);
                hx_set_param(h, "song_undo_drop", "");  /* (an undo step keeps the rows it names) */
                HX_ASSERT(!I->song.prows[4] && !au_slot(I, 4, CLIP_HID0 + pr0)->name[0], "deleted: its parts' rows outlived it");   /* internal: the rows composites name as parts (song.prows) — no read-back */
            }
            hx_destroy(h);
        }
    }
    /* ---- near the cap, counted exactly (one row index once, whichever
     * tracks use it): each linked region an Audio Combine copies takes a row
     * of the Audio track's own, beside the composite's.
     *   - the unique regions on the Audio track itself: its copies need
     *     indices it does not use — 59 leave room for the three (62), 60 do
     *     not (SONG FULL, nothing changed);
     *   - the unique regions on another track (60): the Audio track's rows
     *     take indices that track already uses, costing nothing — it
     *     combines, and the song still uses 60 ---- */
    g_mode = M_PITCH;
    for (int v = 0; v < 3; v++) {
        const int own = v < 2, nu = v == 0 ? 59 : 60, ut = own ? 4 : 1;
        hx_t *h = rig();
        seq8_instance_t *I = (seq8_instance_t *)h->inst;
        song_note(h, 1, 0, 0, 60);
        for (int r = 0; r < nu; r++) {
            key(h, "song_link", "%d %d %d", r * 16, ut, 0); hx_set_param(h, "song_link_done", "");
            key(h, "song_len", "%d %d", r * 16, 16, 0);
            key(h, "song_unique", "%d", r * 16, 0, 0);
            wait_jobs(h);
        }
        for (int r = nu; r < nu + 2; r++) {
            key(h, "song_link", "%d %d %d", r * 16, 4, 0); hx_set_param(h, "song_link_done", "");
            key(h, "song_len", "%d %d", r * 16, 16, 0);
        }
        const int n = sr_unique(h);
        int rows = song_uq_rows(&I->song);              /* internal: row indices in use song-wide, held ones too (song_uq_rows) — no read-back */
        snprintf(m, sizeof m, "setup: %d unique regions on track %d (%d), two linked Audio ones after", nu, ut, n);
        HX_ASSERT(n == nu && sr_n(h) == nu + 2 && rows == nu, m);
        const int n0 = sr_n(h);
        const int e = combine(h, nu * 16, (nu + 1) * 16);
        const int refused = own && nu == 60;
        rows = song_uq_rows(&I->song);                  /* internal: row indices in use song-wide (song_uq_rows) — no read-back */
        snprintf(m, sizeof m, "%d unique regions on track %d: the Audio Combine %s (answered %d, %d rows in use)", nu, ut,
                 refused ? "refused, SONG FULL" : "combines", e, rows);
        HX_ASSERT(refused ? (e == SONG_JOB_UFULL && sr_n(h) == n0) : (e == SONG_JOB_OK && sr_n(h) == n0 - 1), m);
        HX_ASSERT(rows == (refused ? nu : own ? nu + 3 : nu), m);
        uint64_t held = 0;
        for (int t = 0; t < SONG_TRACKS; t++) held |= I->song.hold[t];   /* internal: the rows an edit holds (song.hold) — no read-back */
        HX_ASSERT(!held && !song_jobs_busy(I), "rows held");
        hx_destroy(h);
    }
    /* ---- three Audio tracks, 11 linked regions each in the span (33 parts
     * copied song-wide): the limit is a track's own 16 parts, so it combines,
     * each track a composite of its 11 ---- */
    {
        hx_t *h = rig();
        seq8_instance_t *I = (seq8_instance_t *)h->inst;
        for (int t = 5; t <= 6; t++) {
            char k[32];
            snprintf(k, sizeof k, "t%d_convert_to_audio", t); hx_set_param(h, k, "");
            snprintf(k, sizeof k, "t%d_au_pick", t);
            snprintf(pth, sizeof pth, "0|%s/src/%s", g_root, g_smp);
            hx_set_param(h, k, pth);
            for (int i = 0; i < 4000 && au_slot(I, t, 0)->state != 2; i++) { hx_render(h, 1); usleep(500); }
            HX_ASSERT(au_slot(I, t, 0)->state == 2, "setup: a second Audio track's sample did not load");
        }
        for (int r = 0; r < 11; r++) {
            for (int t = 4; t <= 6; t++) key(h, "song_link", "%d %d %d", r * 16, t, 0);
            hx_set_param(h, "song_link_done", "");
            key(h, "song_len", "%d %d", r * 16, 16, 0);
        }
        HX_ASSERT(sr_n(h) == 11, "setup: 11 linked regions on three Audio tracks");
        const int e = combine(h, 0, 160);
        const int nr = sr_n(h);
        snprintf(m, sizeof m, "33 linked Audio parts over three tracks: answered %d, %d regions", e, nr);
        HX_ASSERT(e == SONG_JOB_OK && nr == 1, m);
        for (int t = 4; t <= 6; t++) {
            song_rb_entry_t l[SONG_RB_MAX];
            const int ln = song_entries(h, t, l);
            const au_clip_t *cl = au_slot(I, t, CLIP_HID0 + l[0].row);
            snprintf(m, sizeof m, "track %d: a composite of 11 parts (%d)", t, cl->npart);
            HX_ASSERT(ln == 1 && cl->npart == 11, m);
        }
        uint64_t held = 0;
        for (int t = 0; t < SONG_TRACKS; t++) held |= I->song.hold[t];   /* internal: the rows an edit holds (song.hold) — no read-back */
        HX_ASSERT(!held && !song_jobs_busy(I), "rows held");
        hx_destroy(h);
    }
    /* ---- at the cap on the Audio track itself: a plain unique region's row
     * stays in use as its part, so combining two of them frees no row and
     * takes the composite's — at 62 unique regions (62 rows) that is a 63rd:
     * SONG FULL, nothing changed. At 61 it combines, into 62 rows; and a
     * composite combined again gives its own row back (only its parts stay),
     * so that fits at 62 rows too ---- */
    for (int nu = 61; nu <= 62; nu++) {
        hx_t *h = rig();
        seq8_instance_t *I = (seq8_instance_t *)h->inst;
        for (int r = 0; r < nu; r++) {
            key(h, "song_link", "%d %d %d", r * 16, 4, 0); hx_set_param(h, "song_link_done", "");
            key(h, "song_len", "%d %d", r * 16, 16, 0);
            key(h, "song_unique", "%d", r * 16, 0, 0);
            wait_jobs(h);
        }
        const int n = sr_unique(h);
        int rows = song_uq_rows(&I->song);              /* internal: row indices in use song-wide, held ones too (song_uq_rows) — no read-back */
        snprintf(m, sizeof m, "setup: %d unique Audio regions (%d), %d rows (%d)", nu, n, nu, rows);
        HX_ASSERT(n == nu && rows == nu, m);
        const int n0 = sr_n(h);
        const int e = combine(h, 0, 16);
        rows = song_uq_rows(&I->song);                  /* internal: row indices in use song-wide (song_uq_rows) — no read-back */
        snprintf(m, sizeof m, "%d unique Audio regions: Combine of two %s (answered %d, %d rows in use)", nu,
                 nu == 62 ? "refused, SONG FULL" : "combines", e, rows);
        HX_ASSERT(nu == 62 ? (e == SONG_JOB_UFULL && sr_n(h) == n0) : (e == SONG_JOB_OK && sr_n(h) == n0 - 1), m);
        HX_ASSERT(rows <= SONG_UQ_MAX, m);
        if (nu == 61) {
            HX_ASSERT(rows == 62, "61: the composite's row beside its two parts' (62)");
            const int e2 = combine(h, 0, 32);              /* the composite + the region after it */
            rows = song_uq_rows(&I->song);              /* internal: row indices in use song-wide (song_uq_rows) — no read-back */
            snprintf(m, sizeof m, "a composite combined again at 62 rows: answered %d, %d rows in use", e2, rows);
            HX_ASSERT(e2 == SONG_JOB_OK && rows == 62, m);
        }
        uint64_t held = 0;
        for (int t = 0; t < SONG_TRACKS; t++) held |= I->song.hold[t];   /* internal: the rows an edit holds (song.hold) — no read-back */
        HX_ASSERT(!held && !song_jobs_busy(I), "rows held");
        hx_destroy(h);
    }
    /* ---- a Merge of Audio regions only (no copy job waits for a row): its
     * composite's row is locked by the feeder before the swap writes into it,
     * never by the swap itself — an mlock on the SPI thread ---- */
    {
        hx_t *h = rig();
        seq8_instance_t *I = (seq8_instance_t *)h->inst;
        for (int r = 0; r < 2; r++) {
            key(h, "song_link", "%d %d %d", r * 16, 4, 0); hx_set_param(h, "song_link_done", "");
            key(h, "song_len", "%d %d", r * 16, 16, 0);
            key(h, "song_unique", "%d", r * 16, 0, 0);
            wait_jobs(h);
        }
        HX_ASSERT(sr_unique(h) == 2, "setup: two unique Audio regions");
        /* the feeder holds off, and its spare rows (locked, never used) are
         * not locked yet: the Merge gets a row no one has locked (a burst of
         * edits used the spares). A row once used stays locked (seq8.c). */
        g_hid_refill_hold = 1;
        __atomic_and_fetch(&I->hid_locked, I->hid_inited, __ATOMIC_RELEASE);   /* internal: the row masks (hid_locked / hid_inited) — no read-back */
        HX_ASSERT(song_shared_row(I, 1u << 4, 0, 0) >= 0
                  && !((I->hid_locked >> song_shared_row(I, 1u << 4, 0, 0)) & 1u), "setup: the Merge's row is not locked");
        g_hid_self_locks = 0;
        key(h, "song_combine", "%d %d", 0, 16, 0);
        for (int b = 0; b < 16; b++) hx_render(h, 1);
        snprintf(m, sizeof m, "the swap wrote into a row the feeder had not locked (%u rows locked on the render thread)", g_hid_self_locks);
        HX_ASSERT(g_hid_self_locks == 0, m);
        HX_ASSERT(song_jobs_busy(I) && sr_n(h) == 2, "the Merge did not wait for its row");
        g_hid_refill_hold = 0;                              /* the feeder: the row locked, then the swap */
        wait_jobs(h);
        snprintf(m, sizeof m, "merged once the row was locked (answered %d, %d regions, %u self-locks)", song_dg(h).err, sr_n(h), g_hid_self_locks);
        HX_ASSERT(song_dg(h).err == SONG_JOB_OK && sr_n(h) == 1 && g_hid_self_locks == 0, m);
        hx_destroy(h);
    }
    printf("PASS: song combine on an Audio track: a composite of its regions, frame for frame in every play mode "
           "(made longer, split, save / load, deleted; the rows its copies take, at the cap; at the cap on the Audio track itself; 16 parts a track, not song-wide)\n");
    return 0;
}
