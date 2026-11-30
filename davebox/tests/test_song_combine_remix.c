/* tests/test_song_combine_remix.c — Combine over a Slicer track with REMIX on:
 * the remix is written into the combined copy's notes (each remixed hit, its
 * source step's sound with the remix's flip and semitones on top, as Bake
 * writes REMIX), and REMIX is off in the copy. A one-bar sample in 16 chops,
 * each a square wave at its own level ramping up (test_remix_slicer.c's), laid
 * on the 16 steps; REMIX T1 REVERSE 9 (sources moved, some chops reversed).
 * Two linked regions and the song plays; they are combined; it plays again:
 * the Slicer's audio, frame for frame, as before. The Session clip keeps
 * its REMIX and its notes. Combined while it plays (the copy's remix built
 * beside the live one, which is put back): frame for frame too. */
#include "harness.h"
#include "song_test_util.h"
#include <sys/stat.h>
#include <unistd.h>

static char g_root[256];
static void put_le16(FILE *f, int v) { fputc(v & 255, f); fputc((v >> 8) & 255, f); }
static void put_le32(FILE *f, uint32_t v) { put_le16(f, (int)(v & 0xFFFF)); put_le16(f, (int)(v >> 16)); }
#define BAR 88200u                  /* one bar at 120 bpm */
static void write_bar(const char *path) {
    FILE *f = fopen(path, "wb");
    uint32_t n = BAR, i;
    fwrite("RIFF", 1, 4, f); put_le32(f, 36 + n * 2); fwrite("WAVEfmt ", 1, 8, f);
    put_le32(f, 16); put_le16(f, 1); put_le16(f, 1); put_le32(f, 44100); put_le32(f, 88200);
    put_le16(f, 2); put_le16(f, 16);
    fwrite("data", 1, 4, f); put_le32(f, n * 2);
    for (i = 0; i < n; i++) {
        double k = (double)i * 16.0 / BAR, pos = k - (int)k;
        int a = (int)((1500.0 * ((int)k + 1)) * (0.6 + 0.4 * pos));
        put_le16(f, (i / 40) % 2 ? a : -a);
    }
    fclose(f);
}
static void wait_jobs(hx_t *h) {
    seq8_instance_t *I = (seq8_instance_t *)h->inst;
    for (int k = 0; k < 40000 && (I->song.fl.busy || I->song.ur.busy || I->song.job_head != I->song.job_tail); k++) {
        hx_render(h, 1);
        if (k > 400) usleep(100);
    }
    HX_ASSERT(!I->song.fl.busy && I->song.job_head == I->song.job_tail, "the jobs never finished");
}
static void keyf(hx_t *h, const char *k, const char *fmt, int a, int b, int c) {
    char v[64];
    snprintf(v, sizeof v, fmt, a, b, c);
    hx_set_param(h, k, v);
}
static void region_at(hx_t *h, int start, int len, int t, int c) {
    keyf(h, "song_link", "%d %d %d", start, t, c);
    hx_set_param(h, "song_link_done", "");
    keyf(h, "song_len", "%d %d", start, len, 0);
}
#define NB 2400
static int16_t F[NB * 128], G[NB * 128];
/* the song from 0 for NB blocks: the Slicer's slot, left channel (at >= 0:
 * the two regions combined at that block, while it plays) */
static const char *g_comb = "0 16";
static void take_at(hx_t *h, int16_t *out, int at) {
    seq8_instance_t *I = (seq8_instance_t *)h->inst;
    const int slot = I->tracks[5].pfx.slot;
    hx_stub_feed_reset();
    song_play_from(h, 0);
    for (int b = 0; b < NB; b++) {
        if (b == at) hx_set_param(h, "song_combine", g_comb);
        if (at >= 0 && b >= at && (I->song.fl.busy || I->song.job_head != I->song.job_tail)) usleep(100);
        hx_render(h, 1);
        const int16_t *x = hx_stub_feed(slot, NULL, NULL) > 0 ? hx_stub_feed_last(slot) : NULL;
        for (int f = 0; f < 128; f++) out[b * 128 + f] = x ? x[f * 2] : 0;
        hx_stub_feed_reset();
    }
    hx_set_param(h, "transport", "stop");
    for (int i = 0; i < 64; i++) hx_render(h, 1);
}
static void take(hx_t *h, int16_t *out) { take_at(h, out, -1); }

static note_t own[MAX_NOTES_PER_CLIP];
static uint16_t own_n;
static int g_lead;                                  /* song(): another clip's region first */
/* the Slicer song: two linked regions of its REMIXed clip, a region after */
static hx_t *song(void) {
    char p[400];
    hx_t *h = hx_create(NULL); HX_NO_LEAD(h);
    seq8_instance_t *I = (seq8_instance_t *)h->inst;
    hx_set_param(h, "bpm", "120");
    snprintf(I->state_path, sizeof I->state_path, "%s/proj/dAVEBOx/seq8sa-state.json", g_root);
    hx_set_param(h, "t5_convert_to_slicer", "");
    snprintf(p, sizeof p, "%d|%s/src/bar.wav", AU_SLC, g_root);
    hx_set_param(h, "t5_au_pick", p);
    for (int i = 0; i < 4000 && au_slot(I, 5, AU_SLC)->state == 1; i++) { hx_render(h, 1); usleep(1000); }
    HX_ASSERT(au_slot(I, 5, AU_SLC)->state == 2, "setup: the sample did not load");
    hx_set_param(h, "t5_au_set_bpm", "16 1200");
    hx_set_param(h, "t5_au_set_even", "16 16");
    hx_set_param(h, "t5_au_chop", "0");                 /* the 16 chops onto the 16 steps */
    clip_t *cl = &I->tracks[5].clips[0];
    HX_ASSERT(cl->note_count >= 16 && cl->length == 16, "setup: the chops were not laid on the 16 steps");
    cl->step_xsemi[3] = (uint8_t)(int8_t)5;             /* a step's own pitch, under the remix's */
    hx_set_param(h, "t5_remix_type", "0");
    hx_set_param(h, "t5_remix_var", "24");              /* T1 REVERSE 9 */
    hx_set_param(h, "t5_remix_on", "1");
    HX_ASSERT(cl->pfx_params.rmx_on, "setup: REMIX on");
    own_n = cl->note_count;
    memcpy(own, cl->notes, sizeof own);
    song_note(h, 7, 2, 0, 40);
    if (g_lead) {
        /* slot 1: the same chops under another REMIX (T1 REVERSE 3, ROLL), played
         * first — what the track plays live while the span's copy is built */
        hx_set_param(h, "clip_copy", "5 0 5 1");
        clip_t *c1 = &I->tracks[5].clips[1];
        HX_ASSERT(c1->note_count == own_n, "setup: the chops copied to slot 1");
        c1->pfx_params = cl->pfx_params;
        c1->pfx_params.rmx_var = 18;
        c1->pfx_params.rmx_roll = 100;                  /* (ROLL: its repeats make it more notes than slot 0's) */
        region_at(h, 0, 16, 5, 1);
    }
    const int o = g_lead ? 16 : 0;
    region_at(h, o, 16, 5, 0);
    region_at(h, o + 16, 16, 5, 0);
    region_at(h, o + 32, 4, 7, 2);
    return h;
}

int main(void) {
    char p[400];
    snprintf(g_root, sizeof g_root, "/tmp/hx_combine_remix_%d", (int)getpid());
    mkdir(g_root, 0775);
    snprintf(p, sizeof p, "%s/src", g_root); mkdir(p, 0775);
    snprintf(p, sizeof p, "%s/proj", g_root); mkdir(p, 0775);
    snprintf(p, sizeof p, "%s/proj/dAVEBOx", g_root); mkdir(p, 0775);
    snprintf(p, sizeof p, "%s/src/bar.wav", g_root); write_bar(p);
    au_warp_manual = 0;

    hx_t *h = song();
    seq8_instance_t *I = (seq8_instance_t *)h->inst;
    clip_t *cl = &I->tracks[5].clips[0];
    take(h, F);
    long loud = 0;
    for (int x = 0; x < NB * 128; x++) loud += F[x] != 0;
    HX_ASSERT(loud > NB * 128 / 4, "setup: the Slicer is heard");

    const uint32_t seq = I->song.job_seq;
    hx_set_param(h, "song_combine", "0 16");
    wait_jobs(h);
    HX_ASSERT(I->song.job_seq == seq + 1 && I->song.job_err == SONG_JOB_OK, "REMIX on: combined (not refused)");
    const song_rg_t *r = NULL;
    for (int i = 0; i < I->song.rg_n[5]; i++) if (I->song.rg[5][i].start == 0) r = &I->song.rg[5][i];
    HX_ASSERT(r && !SONG_RG_LINKED(r) && r->len == 32, "one region over both");
    const clip_t *cp = &I->tracks[5].clips[CLIP_HID0 + r->row];
    HX_ASSERT(!cp->pfx_params.rmx_on, "the copy plays its notes: REMIX written in, off");
    HX_ASSERT(cl->pfx_params.rmx_on && cl->note_count == own_n && !memcmp(cl->notes, own, sizeof own),
              "the Session clip keeps its REMIX and its notes");

    take(h, G);
    int first = -1;
    for (int x = 0; x < NB * 128 && first < 0; x++) if (F[x] != G[x]) first = x;
    if (first >= 0) printf("    first difference at frame %d (block %d): before %d, combined %d\n", first, first / 128, F[first], G[first]);
    HX_ASSERT(first < 0, "the combined region sounds as the remix did, frame for frame");
    hx_destroy(h);

    /* combined while the Slicer plays its REMIX: the copy's remix is built
     * from the same clip on the same thread, and the live remix (its notes,
     * the setting it latched) is put back — so it plays on untouched until
     * the swap, and the copy from there: frame for frame */
    for (int at = 0; at < 2; at++) {
        h = song();
        I = (seq8_instance_t *)h->inst;
        take(h, F);
        const int blk = at ? 1500 : 300;                /* in the first region; in the second */
        take_at(h, G, blk);
        wait_jobs(h);
        HX_ASSERT(I->song.job_err == SONG_JOB_OK && I->song.sr_n == 2, "combined while playing");
        first = -1;
        for (int x = 0; x < NB * 128 && first < 0; x++) if (F[x] != G[x]) first = x;
        if (first >= 0) printf("    combined at block %d: first difference at frame %d (block %d): before %d, combined %d\n",
                               blk, first, first / 128, F[first], G[first]);
        HX_ASSERT(first < 0, "combined while its REMIX plays: frame for frame");
        hx_destroy(h);
    }
    /* combined while ANOTHER clip's REMIX plays (slot 1, its own setting, in
     * a region before the span): the build of slot 0's remix must leave the
     * live one as it was — the region playing sounds on as before */
    g_lead = 1; g_comb = "16 32";
    {
        h = song();
        I = (seq8_instance_t *)h->inst;
        take(h, F);
        take_at(h, G, 300);
        wait_jobs(h);
        HX_ASSERT(I->song.job_err == SONG_JOB_OK && I->song.sr_n == 3, "combined while another clip plays");
        first = -1;
        for (int x = 0; x < NB * 128 && first < 0; x++) if (F[x] != G[x]) first = x;
        if (first >= 0) printf("    another clip playing: first difference at frame %d (block %d): before %d, combined %d\n",
                               first, first / 128, F[first], G[first]);
        HX_ASSERT(first < 0, "combined while another clip's REMIX plays: it plays on untouched, frame for frame");
        hx_destroy(h);
    }
    printf("PASS: song combine remix (a Slicer's REMIX written into the combined copy: as it sounded, its Session clip untouched; combined while it plays, and while another clip's REMIX plays)\n");
    return 0;
}
