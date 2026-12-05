/* tests/test_song_take_out_audio.c — an Audio track taken out of a region
 * (song_out) while the song plays, its linked region and its unique copy
 * alike: the track goes silent there within a few blocks, the region with it
 * (its last track), and the copy's row is freed. */
#include "song_test_util.h"
#include <sys/stat.h>
#include <unistd.h>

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
static void wait_load(hx_t *h) {
    seq8_instance_t *I = (seq8_instance_t *)h->inst;
    for (int k = 0; k < 8000 && (song_jobs_busy(I) || au_slot(I, 4, I->tracks[4].active_clip)->state == 1); k++) {
        hx_render(h, 1);
        usleep(200);
    }
}
/* the loudest frame of track 4's output over nb blocks */
static int peak(hx_t *h, int nb) {
    int p = 0;
    for (int b = 0; b < nb; b++) {
        au_warp_service((seq8_instance_t *)h->inst);
        hx_render(h, 1);
        const int16_t *x = hx_stub_feed_last(4);
        for (int f = 0; x && f < 128; f++) { const int v = x[f * 2] < 0 ? -x[f * 2] : x[f * 2]; if (v > p) p = v; }
    }
    return p;
}

int main(void) {
    char root[256], pth[400];
    snprintf(root, sizeof root, "/tmp/hx_auout_%d", (int)getpid());
    mkdir(root, 0775);
    snprintf(pth, sizeof pth, "%s/src", root); mkdir(pth, 0775);
    snprintf(pth, sizeof pth, "%s/proj", root); mkdir(pth, 0775);
    snprintf(pth, sizeof pth, "%s/proj/dAVEBOx", root); mkdir(pth, 0775);
    snprintf(pth, sizeof pth, "%s/src/ramp.wav", root); write_ramp(pth, 4.0);

    au_warp_manual = 1;
    hx_t *h = hx_create(NULL);
    HX_NO_LEAD(h);
    seq8_instance_t *I = (seq8_instance_t *)h->inst;
    song_rb_region_t sr[SONG_RB_MAX];
    song_rb_entry_t rg[SONG_RB_MAX];
    snprintf(I->state_path, sizeof I->state_path, "%s/proj/dAVEBOx/seq8sa-state.json", root);
    hx_set_param(h, "t4_convert_to_audio", "");
    snprintf(pth, sizeof pth, "0|%s/src/ramp.wav", root);
    hx_set_param(h, "t4_au_pick", pth);
    for (int i = 0; i < 4000 && au_slot(I, 4, 0)->state != 2; i++) { hx_render(h, 1); usleep(500); }
    HX_ASSERT(au_slot(I, 4, 0)->state == 2, "setup: the ramp did not load");
    hx_set_param(h, "t4_au_set_orig", "0 0");

    for (int uq = 0; uq < 2; uq++) {
        char m[160];
        hx_set_param(h, "song_clear", "");
        hx_set_param(h, "song_link", "0 4 0"); hx_set_param(h, "song_len", "0 64"); hx_set_param(h, "song_link_done", "");
        wait_load(h);
        if (uq) { hx_set_param(h, "song_unique", "0"); wait_load(h); }
        HX_ASSERT(song_regions(h, sr) == 1 && sr[0].tracks == (1u << 4) && (!uq || (sr[0].flags & SONG_SR_UNIQUE)), "set up: track 4 in the region");
        hx_stub_feed_reset();
        song_play_from(h, 0);
        const int before = peak(h, 200);
        hx_set_param(h, "song_out", "8 4");
        (void)peak(h, 40);                             /* (its release) */
        const int after = peak(h, 200);
        hx_set_param(h, "transport", "stop");
        (void)peak(h, 64);
        hx_set_param(h, "song_undo_drop", "");          /* (an undo step keeps the rows it names) */
        const int nsr = song_regions(h, sr), nrg = song_entries(h, 4, rg);
        const uint64_t rows = song_hid_mask(&I->song);   /* internal: the hidden rows in use, undo steps' included — no read-back */
        snprintf(m, sizeof m, "%s: playing %d before, %d after the take-out (want 0), regions %d, rows %llx", uq ? "unique" : "linked",
                 before, after, nsr, (unsigned long long)rows);
        HX_ASSERT(before > 1000 && after == 0 && nsr == 0 && nrg == 0 && rows == 0, m);
    }
    hx_destroy(h);
    printf("PASS: an Audio track taken out of a linked or unique region while playing: silent, region and row gone\n");
    return 0;
}
