/* tests/test_song_unique_swap.c — what a Split swap must not disturb while
 * the song plays (Make unique runs only with the transport stopped): a note a table groove fired early just before
 * the swap does not fire again on its tick; an Audio track's sample plays on
 * through the swap, frame for frame, its copy's sample loaded before it. */
#include "song_test_util.h"
#include <sys/stat.h>
#include <unistd.h>

#define ST(n) ((uint32_t)(n) * TICKS_PER_STEP)

static void wait_jobs(hx_t *h) {
    seq8_instance_t *inst = (seq8_instance_t *)h->inst;
    for (int k = 0; k < 8000 && (inst->song.ur.busy || inst->song.job_head != inst->song.job_tail); k++) hx_render(h, 1);
    HX_ASSERT(!inst->song.ur.busy && inst->song.job_head == inst->song.job_tail, "the jobs never finished");
}
static void key(hx_t *h, const char *k, const char *fmt, int a, int b, int c, int d) {
    char v[64];
    snprintf(v, sizeof v, fmt, a, b, c, d);
    hx_set_param(h, k, v);
}
static void link1(hx_t *h, int start, int t, int c) {
    key(h, "song_link", "%d %d %d", start, t, c, 0);
    hx_set_param(h, "song_link_done", "");
}
static int sr_at(seq8_instance_t *I, uint32_t start) {
    for (int k = 0; k < I->song.sr_n; k++) if (I->song.sr[k].start == start) return k;
    return -1;
}
static int rg_at(seq8_instance_t *I, int t, uint32_t start) {
    for (int i = 0; i < I->song.rg_n[t]; i++) if (I->song.rg[t][i].start == start) return i;
    return -1;
}
static const song_rg_t *ent(seq8_instance_t *I, int t, uint32_t start) {
    const int i = rg_at(I, t, start);
    return i < 0 ? NULL : &I->song.rg[t][i];
}
static int n_unique(seq8_instance_t *I) {
    int n = 0;
    for (int k = 0; k < I->song.sr_n; k++) n += (I->song.sr[k].flags & SONG_SR_UNIQUE) != 0;
    return n;
}
static uint64_t held(seq8_instance_t *I) {
    uint64_t m = 0;
    for (int t = 0; t < SONG_TRACKS; t++) m |= I->song.hold[t];
    return m;
}
static void expect_sr(seq8_instance_t *I, uint32_t start, uint32_t len, int unique, const char *what) {
    char m[200];
    const int k = sr_at(I, start);
    snprintf(m, sizeof m, "%s: region at %u %s len %u flags %d (want len %u %s)", what, start, k >= 0 ? "found" : "MISSING",
             k >= 0 ? I->song.sr[k].len : 0, k >= 0 ? I->song.sr[k].flags : -1, len, unique ? "unique" : "linked");
    HX_ASSERT(k >= 0 && I->song.sr[k].len == len && !!(I->song.sr[k].flags & SONG_SR_UNIQUE) == !!unique, m);
}

/* ---- playback: note-ons (and program changes) on master ticks ----------- */
typedef struct { uint32_t tick; uint8_t note; } on_t;
static int g_pc, g_seen, g_held[16][128];
static void drain(on_t *out, int *n, uint32_t tick) {
    for (; g_seen < hx_stub_event_count(); g_seen++) {
        const hx_midi_event *e = hx_stub_event(g_seen);
        if (e->kind == HX_PARAM_SET) continue;
        const uint8_t st = e->bytes[1] & 0xF0, ch = e->bytes[1] & 0x0F, nn = e->bytes[2] & 0x7F;
        if (st == 0xC0) g_pc++;
        if (st == 0x90 && e->bytes[3] > 0) {
            g_held[ch][nn]++;
            if (*n < 2048) { out[*n].tick = tick; out[*n].note = e->bytes[2]; (*n)++; }
        } else if ((st == 0x80 || st == 0x90) && g_held[ch][nn] > 0) g_held[ch][nn]--;
    }
}
/* Play from step 0 to step `end`; a key k = v sent when the clock reaches
 * master tick `at` (none: at < 0). Every note-on gets its note-off. */
static void take_at(hx_t *h, uint32_t end, on_t *out, int *n, int64_t at, const char *k, const char *v) {
    seq8_instance_t *I = (seq8_instance_t *)h->inst;
    hx_clear_capture(h);
    g_seen = 0; g_pc = 0; *n = 0;
    memset(g_held, 0, sizeof g_held);
    song_play_from(h, 0);
    int guard = 4000000, sent = 0;
    while (I->playing && song_now(h) < ST(end) && guard-- > 0) {
        if (at >= 0 && !sent && song_now(h) >= (uint32_t)at) { hx_set_param(h, k, v); sent = 1; }
        hx_render(h, 1);
        drain(out, n, song_now(h) ? song_now(h) - 1 : 0);
    }
    HX_ASSERT(guard > 0, "the clock did not get there");
    HX_ASSERT(at < 0 || sent, "the key was never sent");
    hx_set_param(h, "transport", "stop");
    for (int i = 0; i < 64; i++) { hx_render(h, 1); drain(out, n, song_now(h)); }
    int hung = 0;
    for (int c = 0; c < 16; c++) for (int i = 0; i < 128; i++) hung += g_held[c][i];
    HX_ASSERT(!hung, "a note was left hanging");
}
static void take(hx_t *h, uint32_t end, on_t *out, int *n, int at, const char *k, const char *v) {
    take_at(h, end, out, n, at < 0 ? -1 : (int64_t)ST(at) + 7, k, v);
}
/* b must be a, then a again `by` ticks later */
static void repeats(const on_t *a, int an, const on_t *b, int bn, uint32_t by, const char *what) {
    char m[200];
    snprintf(m, sizeof m, "%s: %d note-ons, want %d", what, bn, 2 * an);
    HX_ASSERT(bn == 2 * an && an > 0, m);
    for (int i = 0; i < bn; i++) {
        const on_t want = { a[i % an].tick + (i >= an ? by : 0), a[i % an].note };
        snprintf(m, sizeof m, "%s: note-on %d is %u@%u, want %u@%u", what, i, b[i].note, b[i].tick, want.note, want.tick);
        HX_ASSERT(b[i].tick == want.tick && b[i].note == want.note, m);
    }
}
static on_t g_a[2048], g_b[2048];
static int g_an, g_bn;
/* within one tick the order is not heard (a ratchet's hit and a note on
 * the same tick go out in either order): compared by tick, then note */
static int on_cmp(const void *x, const void *y) {
    const on_t *a = x, *b = y;
    return a->tick != b->tick ? (a->tick < b->tick ? -1 : 1) : (int)a->note - (int)b->note;
}
static void same(const char *what) {
    char m[256];
    qsort(g_a, (size_t)g_an, sizeof g_a[0], on_cmp);
    qsort(g_b, (size_t)g_bn, sizeof g_b[0], on_cmp);
    for (int i = 0; i < g_an && i < g_bn; i++)
        if (g_a[i].tick != g_b[i].tick || g_a[i].note != g_b[i].note) {
            snprintf(m, sizeof m, "%s: note-on %d is %u@%u, was %u@%u", what, i, g_b[i].note, g_b[i].tick, g_a[i].note, g_a[i].tick);
            HX_ASSERT(0, m);
        }
    snprintf(m, sizeof m, "%s: %d note-ons, was %d", what, g_bn, g_an);
    HX_ASSERT(g_an == g_bn && g_an > 0, m);
}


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
static int wait_state(hx_t *h, int t, int c) {
    char k[32], b[512];
    int st = 1;
    for (int i = 0; i < 4000 && st == 1; i++) {
        hx_render(h, 1);
        snprintf(k, sizeof k, "t%d_au_info_%d", t, c);
        if (hx_get_param(h, k, b, sizeof b) > 0) sscanf(b, "%d", &st);
        if (st == 1) usleep(1000);
    }
    return st;
}

static void table(seq8_instance_t *I, int early) {
    groove_t *g = &I->groove;
    memset(g->off, 0, sizeof g->off);
    g->kind = early ? GROOVE_TABLE : 0; g->base = 24; g->n_slots = 2;
    g->off[1] = (int16_t)(-6 * 16);                  /* odd steps six ticks early */
    g->amt = 100;
}

int main(void) {
    hx_t *h = hx_create(NULL);
    seq8_instance_t *I = (seq8_instance_t *)h->inst;
    song_t *s = &I->song;
    HX_NO_LEAD(h);
    for (int st = 0; st < 16; st++) song_note(h, 1, 0, st, 48 + st);
    for (int st = 0; st < 16; st++) { char v[32]; snprintf(v, sizeof v, "%d 100 6", st * 24); hx_set_param(h, "t2_l1_note_add", v); }
    song_note(h, 7, 2, 0, 40);
    table(I, 1);

    /* ================= a groove's early note at the swap ================= */
    for (int op = 1; op < 2; op++)                 /* (a split: Make unique runs only stopped, Josh 2026-11-30) */
        for (int tk = -9; tk <= 3; tk++) {
            char m[128];
            hx_set_param(h, "song_clear", "");
            hx_set_param(h, "song_link_row", "0 0"); hx_set_param(h, "song_link_done", "");   /* tracks 1 and 2 (drum) */
            hx_set_param(h, "song_len", "0 32");
            link1(h, 32, 7, 2);
            take(h, 32, g_a, &g_an, -1, NULL, NULL);
            take_at(h, 32, g_b, &g_bn, (int64_t)ST(9) + tk, op ? "song_split" : "song_unique", op ? "4" : "0");
            snprintf(m, sizeof m, "%s swapping %d ticks from step 9 (odd: played early)", op ? "a split" : "Make unique", tk);
            same(m);
            HX_ASSERT(s->job_err == SONG_JOB_OK, "the edit");
        }

    hx_destroy(h);

    /* ================= an Audio track's sample through the swap ================= */
    {
        char root[256], pth[400];
        static int16_t A[4000][128], B[4000][128];
        snprintf(root, sizeof root, "/tmp/hx_uqswap_%d", (int)getpid());
        mkdir(root, 0775);
        snprintf(pth, sizeof pth, "%s/src", root); mkdir(pth, 0775);
        snprintf(pth, sizeof pth, "%s/proj", root); mkdir(pth, 0775);
        snprintf(pth, sizeof pth, "%s/proj/dAVEBOx", root); mkdir(pth, 0775);
        snprintf(pth, sizeof pth, "%s/src/ramp.wav", root); write_ramp(pth, 4.0);
        h = hx_create(NULL); HX_NO_LEAD(h);
        I = (seq8_instance_t *)h->inst;
        s = &I->song;
        snprintf(I->state_path, sizeof I->state_path, "%s/proj/dAVEBOx/seq8sa-state.json", root);
        hx_set_param(h, "t4_convert_to_audio", "");
        snprintf(pth, sizeof pth, "0|%s/src/ramp.wav", root);
        hx_set_param(h, "t4_au_pick", pth);
        HX_ASSERT(wait_state(h, 4, 0) == 2, "setup: the ramp did not load");
        hx_set_param(h, "t4_au_set_sync", "0 2");      /* as recorded, frame for frame */
        hx_set_param(h, "t4_au_set_orig", "0 0");
        song_note(h, 7, 2, 0, 40);
        for (int run = 0; run < 3; run += 2) {         /* (no 1, Make unique: only stopped, Josh 2026-11-30) */
            int16_t (*F)[128] = run ? B : A;
            hx_set_param(h, "song_clear", "");
            link1(h, 0, 4, 0);
            hx_set_param(h, "song_len", "0 64");
            link1(h, 64, 7, 2);
            hx_stub_feed_reset();
            song_play_from(h, 0);
            int nb = 0, sent = 0, swapped = -1;
            const int at = run == 1 ? 300 : 700;          /* blocks in: one within the sample's first pass, one later */
            for (; nb < 2000; nb++) {
                if (run && !sent && nb == at) { hx_set_param(h, run == 1 ? "song_unique" : "song_split", run == 1 ? "0" : "40"); sent = 1; }
                hx_render(h, 1);
                if (sent && swapped < 0 && !s->uq.op) swapped = nb;
                const int16_t *blk = hx_stub_feed_last(4);
                memcpy(F[nb], blk ? blk : (const int16_t *)A[3999], sizeof F[nb]);
                if (sent && swapped < 0) usleep(300);       /* (the copy's sample loads on its own thread) */
            }
            hx_set_param(h, "transport", "stop");
            for (int i = 0; i < 64; i++) hx_render(h, 1);
            if (!run) continue;
            char m[160];
            snprintf(m, sizeof m, "%s: no swap (err %d)", run == 1 ? "Make unique" : "Split", s->job_err);
            HX_ASSERT(swapped > 0 && s->job_err == SONG_JOB_OK && swapped < 1900, m);
            {
                const song_rg_t *r = NULL;
                for (int i = 0; i < s->rg_n[4]; i++) if (s->rg[4][i].start == (run == 1 ? 0u : 40u)) r = &s->rg[4][i];
                /* (a linked region's split keeps both halves linked, Josh
                 * 2026-12-03: no copy, so nothing to swap — the sample still
                 * plays on frame for frame) */
                HX_ASSERT(r && (run == 1 ? !SONG_RG_LINKED(r) : SONG_RG_LINKED(r)), run == 1 ? "the Audio track is not on its copy" : "a linked split made a copy");
            }
            for (int b = 0; b < 2000; b++)
                for (int f = 0; f < 128; f++)
                    if (A[b][f] != B[b][f]) {
                        snprintf(m, sizeof m, "%s: the sample differs at block %d frame %d (%d, was %d; swap at block %d)",
                                 run == 1 ? "Make unique" : "Split", b, f, B[b][f], A[b][f], swapped);
                        HX_ASSERT(0, m);
                    }
        }
        hx_destroy(h);
    }
    printf("PASS: unique swaps under a playing song: early groove notes, an Audio track's sample\n");
    return 0;
}
