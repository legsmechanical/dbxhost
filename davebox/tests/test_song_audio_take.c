/* tests/test_song_audio_take.c — Rec on an Audio track in the region clip
 * editor: the Move's input into a song region's clip (seq8_audio_rec.c,
 * song_ar_ask / song_ar_pos / song_ar_land in seq8_song_take.c).
 *
 * The input is a known function of the stream's position and the track's own
 * feed is kept, so every frame of a take is checked against what was played
 * and what came in: take(n) = in(P0 + lat + n) + fed(P0 + n).
 *   1. a unique region's copy with a sample, stopped: the count-in, one pass of
 *      the region (20 steps, not whole bars); landed while the region loops, it
 *      is the region's one clip and plays what was heard, at once and on every
 *      pass after; one Undo step;
 *   2. a copy with nothing in it (song_blank: an Audio track, and a Slicer),
 *      the song playing: it waits for the region's top; Rec again punches out,
 *      the take still the region's length;
 *   3. a linked region's Session clip: one pass of the clip inside the region,
 *      whatever the region's length; an empty one grows to the region's end at
 *      most, or to the bar Rec was pressed in;
 *   4. refused, with the reason: a linked region shorter than its clip, one
 *      played with no editor on it, a merged region in parts, another clip;
 *   5. the take's ends: a jump and a stop cancel it; the editor closing cancels
 *      one that waits and punches out one that runs, kept though the song's end
 *      is the region's. */
#include "song_test_util.h"
#include <sys/stat.h>

#define T 4
#define LAT 599
#define STEP_FR 11025u                       /* frames in two steps, 120 bpm */
#define ST(n) ((uint32_t)(n) * TICKS_PER_STEP)
#define FR(steps) ((uint32_t)(steps) * STEP_FR / 2u)
#define LOG (1u << 23)

static char g_root[256];
static int16_t *g_fed;                       /* the track's feed by stream position */
static uint32_t g_in_on;

static void put_le16(FILE *f, int v) { fputc(v & 255, f); fputc((v >> 8) & 255, f); }
static void put_le32(FILE *f, uint32_t v) { put_le16(f, (int)(v & 0xFFFF)); put_le16(f, (int)(v >> 16)); }
static void write_wav(const char *path, const int16_t *lr, uint32_t n) {
    FILE *f = fopen(path, "wb");
    HX_ASSERT(f, "write_wav");
    fwrite("RIFF", 1, 4, f); put_le32(f, 36 + n * 4); fwrite("WAVEfmt ", 1, 8, f);
    put_le32(f, 16); put_le16(f, 1); put_le16(f, 2); put_le32(f, 44100); put_le32(f, 176400);
    put_le16(f, 4); put_le16(f, 16);
    fwrite("data", 1, 4, f); put_le32(f, n * 4);
    for (uint32_t i = 0; i < n * 2; i++) put_le16(f, lr[i]);
    fclose(f);
}
/* the input: a slow triangle, 1000..3000, never silent and never the same
 * shape as the sample's */
static int in_at(uint64_t q) { const int x = (int)(q / 7 % 4000); return g_in_on ? 1000 + (x < 2000 ? x : 4000 - x) : 0; }

static void block(hx_t *h) {
    seq8_instance_t *I = (seq8_instance_t *)h->inst;
    int16_t *in = hx_stub_input();
    const uint64_t p = I->ar_pos;
    for (int f = 0; f < 128; f++) in[f * 2] = in[f * 2 + 1] = (int16_t)in_at(p + (uint64_t)f);
    hx_stub_feed_reset();
    hx_render(h, 1);
    const int slot = I->tracks[T].pfx.slot;
    const int16_t *fd = hx_stub_feed_last(slot);
    const int got = hx_stub_feed(slot, NULL, NULL);
    HX_ASSERT(p + 128 < LOG, "the log is too short");
    for (int f = 0; f < 128; f++) g_fed[p + (uint64_t)f] = got ? fd[f * 2] : 0;
}
#define UNTIL(h, cond, max) ({ int _n = 0; while (!(cond) && _n < (max)) { block(h); _n++; } (cond) ? _n : -1; })

static const char *get(hx_t *h, const char *k) { static char b[128]; b[0] = 0; hx_get_param(h, k, b, sizeof b); return b; }
static const char *ask(hx_t *h, int c) { char k[40]; snprintf(k, sizeof k, "t%d_au_rec_ask_%d", T, c); return get(h, k); }
static int arm(hx_t *h, int c, const char *name) {
    char v[400];
    snprintf(v, sizeof v, "%d %d |%s/proj/dAVEBOx/samples/%s", c, LAT, g_root, name);
    hx_stub_cfeed_reset();
    hx_set_param(h, "t4_au_rec_arm", v);
    return ((seq8_instance_t *)h->inst)->ar_state;
}
static void edit(hx_t *h, int t, const song_rb_region_t *w) {
    char v[48];
    if (w) { snprintf(v, sizeof v, "%u %u", w->start, w->start + w->len); hx_set_param(h, "song_aud", v); }
    snprintf(v, sizeof v, "%d %d", t, w ? w->id : 0);
    hx_set_param(h, "song_edit", v);
    if (!w) hx_set_param(h, "song_aud", "-1");
}
static void loaded(hx_t *h, int c) {
    au_clip_t *a = au_slot((seq8_instance_t *)h->inst, T, c);
    for (int i = 0; i < 6000 && a->state == 1; i++) { block(h); usleep(300); }
}
/* the take the host was fed, checked frame by frame; `punch`: from there on
 * the input is out (0: none) */
static void take_is(hx_t *h, uint32_t frames, uint32_t punch, const char *what) {
    seq8_instance_t *I = (seq8_instance_t *)h->inst;
    uint32_t n = 0;
    const int16_t *b = hx_stub_cfeed(&n, NULL);
    char m[200];
    snprintf(m, sizeof m, "%s: state %d err %d, %u frames, want %u", what, I->ar_state, I->ar_err, n, frames);
    HX_ASSERT(I->ar_state == AR_DONE && n == frames, m);
    for (uint32_t k = 0; k < n; k++) {
        if (punch && k >= punch && k < punch + 4096) continue;          /* (its fade) */
        const int want = (punch && k >= punch ? 0 : in_at(I->ar_p0 + LAT + k)) + g_fed[I->ar_p0 + k];
        if (b[k * 2] != want) {
            snprintf(m, sizeof m, "%s: frame %u is %d, want %d (input %d + clip %d)", what, k, b[k * 2], want,
                     in_at(I->ar_p0 + LAT + k), g_fed[I->ar_p0 + k]);
            HX_ASSERT(0, m);
        }
    }
}
/* the host has written the file; the UI lands it */
static void land(hx_t *h) {
    seq8_instance_t *I = (seq8_instance_t *)h->inst;
    uint32_t n = 0;
    const int16_t *b = hx_stub_cfeed(&n, NULL);
    write_wav(I->ar_path, b, n);
    hx_set_param(h, "t4_au_rec_land", "");
}
static int comps(hx_t *h, int *seq) { int ok = -1; *seq = -1; sscanf(get(h, "song_comps"), "%d %d", seq, &ok); return ok; }
static int land_own(hx_t *h) {               /* ...a region's own copy: song_comps answers */
    int s0, s, ok = 1;
    comps(h, &s0);
    land(h);
    for (int i = 0; i < 6000; i++) { ok = comps(h, &s); if (s != s0 && ok != 1) break; block(h); usleep(300); }
    return ok;
}
/* ...and then plays without the stretcher (its own thread, which a test does
 * not wait for): its tempo is the project's, so the file as it is */
static void plain(hx_t *h, int c) {
    char v[16];
    snprintf(v, sizeof v, "%d 2", c); hx_set_param(h, "t4_au_set_sync", v);
    snprintf(v, sizeof v, "%d 0", c); hx_set_param(h, "t4_au_set_orig", v);
}
/* what the track plays from stream frame `at` is the take, frames [a, b) of
 * it (a file played back: within a hair) */
static void plays(const int16_t *take, uint64_t at, uint32_t a, uint32_t b, const char *what) {
    char m[200];
    uint32_t bad = 0, first = 0;
    for (uint32_t k = a; k < b; k++) {
        const int d = g_fed[at + k] - take[k * 2];
        if (d < -3 || d > 3) { if (!bad++) first = k; }
    }
    snprintf(m, sizeof m, "%s: %u of %u frames differ, first %u (%d, want %d)", what, bad, b - a, first, g_fed[at + first], take[first * 2]);
    HX_ASSERT(bad == 0, m);
}

static hx_t *rig(void) {
    hx_t *h = hx_create(NULL);
    seq8_instance_t *I = (seq8_instance_t *)h->inst;
    char v[400];
    HX_NO_LEAD(h);
    snprintf(I->state_path, sizeof I->state_path, "%s/proj/dAVEBOx/seq8sa-state.json", g_root);
    hx_set_param(h, "t4_convert_to_audio", "");
    hx_set_param(h, "au_in_mon", "1");       /* Monitor Off: the slot hears the clip alone */
    I->ain_mon = AR_MON_OFF;
    I->active_track = T;
    g_in_on = 1;
    snprintf(v, sizeof v, "0|%s/src/ramp.wav", g_root);
    hx_set_param(h, "t4_au_pick", v);        /* clip 0: two bars of a ramp */
    loaded(h, 0);
    hx_set_param(h, "t4_au_set_sync", "0 2");    /* Pitch at its own tempo: the file as it is (Warp is its own thread's) */
    hx_set_param(h, "t4_au_set_orig", "0 0");
    HX_ASSERT(au_slot(I, T, 0)->state == 2 && I->tracks[T].clips[0].length == 32, "rig: the sample");
    return h;
}
/* a linked region switched to an empty Session clip (the editor's side button) */
static int link_empty(hx_t *h, int start, int c, int len) {
    const int l = sv_link_len(h, start, T, 0, len), e = sv_keyf(h, "song_link", "%d %d %d %d", start, T, c, 1);
    sv_key(h, "song_link_done", "");
    return l ? l : e;
}
static int copy_at(hx_t *h, int start) {
    song_rb_entry_t e;
    HX_ASSERT(song_entry_at(h, T, (uint32_t)start, &e) >= 0 && e.slot < 0, "rig: the copy");
    return CLIP_HID0 + e.row;
}
static void stop(hx_t *h) { hx_set_param(h, "transport", "stop"); for (int i = 0; i < 40; i++) block(h); }

int main(void) {
    char pth[400], v[400], m[200];
    static int16_t ramp[88200 * 2 * 2], kept[LOG / 8];
    uint32_t n;
    song_rb_region_t w;
    g_fed = calloc(LOG, sizeof *g_fed);
    snprintf(g_root, sizeof g_root, "/tmp/hx_sautake_%d", (int)getpid());
    const char *dirs[] = { "", "/src", "/proj", "/proj/dAVEBOx", "/proj/dAVEBOx/samples" };
    for (int i = 0; i < 5; i++) { snprintf(pth, sizeof pth, "%s%s", g_root, dirs[i]); mkdir(pth, 0775); }
    for (uint32_t i = 0; i < 88200 * 2; i++) ramp[i * 2] = ramp[i * 2 + 1] = (int16_t)(2000 + i / 16);
    snprintf(pth, sizeof pth, "%s/src/ramp.wav", g_root);
    write_wav(pth, ramp, 88200 * 2);

    /* ---- 1: a copy with a sample, stopped ---- */
    {
        hx_t *h = rig();
        seq8_instance_t *I = (seq8_instance_t *)h->inst;
        HX_ASSERT(sv_link_len(h, 100, T, 0, 20) == 0 && sv_unique(h, 100) == 0, "rig: the region");
        const int c = copy_at(h, 100);
        loaded(h, c);
        au_clip_t *a = au_slot(I, T, c);
        clip_t *cl = &I->tracks[T].clips[c];
        snprintf(v, sizeof v, "%d -6", c); hx_set_param(h, "t4_au_set_gain", v);
        HX_ASSERT(a->gain_db == -6 && a->state == 2, "rig: its Gain");
        song_region_at(h, 100, &w);
        HX_ASSERT(!strncmp(ask(h, c), "12 ", 3), "a copy with neither the editor on it nor the song playing it");
        edit(h, T, &w);
        HX_ASSERT(!strcmp(ask(h, c), "0 1 480"), ask(h, c));
        HX_ASSERT(!strncmp(ask(h, 0), "12 ", 3), "the Session clip, the editor on the copy");
        hx_set_param(h, "record_count_in", "4");
        HX_ASSERT(I->count_in_ticks == 0, "counted in with no input take armed");
        HX_ASSERT(arm(h, c, "t1.wav") == AR_ARMED && I->ar_fixed, "armed");
        I->undo_valid = 0;
        hx_set_param(h, "record_count_in", "4");
        HX_ASSERT(UNTIL(h, I->playing, 4000) > 0, "the count-in");
        HX_ASSERT(UNTIL(h, I->ar_state == AR_RECORDING, 4) >= 0 && !I->tracks[T].recording && !I->undo_valid, "not from the top");
        HX_ASSERT(UNTIL(h, I->ar_state >= AR_DONE, 3000) > 0, "never ended");
        take_is(h, FR(20), 0, "the copy's take");
        HX_ASSERT(I->playing && song_rb_pos(h).run, "the region plays on");
        const uint64_t p0 = I->ar_p0;
        const int16_t *b = hx_stub_cfeed(&n, NULL);
        memcpy(kept, b, n * 4);
        HX_ASSERT(kept[FR(10) * 2] != g_fed[p0 + FR(10)] && g_fed[p0 + FR(10)] > 1000, "rig: the take is a layer");
        for (int i = 0; i < 200; i++) block(h);             /* (the file written meanwhile) */
        HX_ASSERT(land_own(h) == 2, "landed");
        const uint32_t at = (uint32_t)(I->ar_pos - p0);
        HX_ASSERT(a->state == 2 && !strcmp(a->name, "t1.wav") && a->gain_db == 0 && a->bpm10 == 1200, "the take, at its defaults");
        HX_ASSERT((uint32_t)cl->length * cl->ticks_per_step == ST(20) && cl->loop_start == 0, "as long as the region");
        plain(h, c);
        /* at once, from where the region was... */
        HX_ASSERT(at / FR(20) == 1 && at % FR(20) < FR(16), "rig: landed early in the second pass");
        HX_ASSERT(UNTIL(h, I->ar_pos > p0 + FR(60) + 512, 4000) > 0, "two passes more");
        plays(kept, p0 + FR(20), at % FR(20) + 1200, FR(20) - 600, "the pass it landed in");
        plays(kept, p0 + FR(40), 600, FR(20) - 600, "the next pass");
        /* one Undo step: the clip as it was */
        hx_set_param(h, "undo_restore", "1");
        loaded(h, c);
        HX_ASSERT(!strcmp(a->name, "ramp.wav") && a->gain_db == -6, "Undo: the clip as it was");
        stop(h);
        hx_set_param(h, "redo_restore", "1");
        loaded(h, c);
        HX_ASSERT(!strcmp(a->name, "t1.wav") && a->gain_db == 0 && (uint32_t)cl->length * cl->ticks_per_step == ST(20), "Redo");
        hx_destroy(h);
        printf("  ok   — a copy with a sample: one pass, every frame; landed while it loops; Undo, Redo\n");
    }

    /* ---- 2: nothing in it ---- */
    {
        hx_t *h = rig();
        seq8_instance_t *I = (seq8_instance_t *)h->inst;
        HX_ASSERT(sv_new(h, 32, 20) == 0 && sv_blank(h, 32, T) == 0, "an empty Audio clip of the region's own");
        hx_set_param(h, "t5_convert_to_slicer", "");
        HX_ASSERT(I->tracks[5].pad_mode == PAD_MODE_SLICER && sv_blank(h, 32, 5) == 0, "...and a Slicer's");
        song_rb_entry_t e;
        HX_ASSERT(song_entry_at(h, 5, 32, &e) >= 0 && e.slot < 0 && I->tracks[5].clips[CLIP_HID0 + e.row].length == 20, "as long as the region");
        const int c = copy_at(h, 32);
        HX_ASSERT(I->tracks[T].clips[c].length == 20 && !au_slot(I, T, c)->name[0], "as long as the region");
        song_region_at(h, 32, &w);
        edit(h, T, &w);
        song_play_from(h, 32);
        UNTIL(h, I->playing, 100);
        for (int i = 0; i < 300; i++) block(h);
        HX_ASSERT(arm(h, c, "t2.wav") == AR_ARMED && I->ar_fixed && !I->ar_replace, "armed as it plays");
        for (int i = 0; i < 100; i++) block(h);
        HX_ASSERT(I->ar_state == AR_ARMED, "it started mid-region");
        HX_ASSERT(UNTIL(h, I->ar_state == AR_RECORDING, 2000) > 0 && song_rb_pos(h).pos == 32, "not on the region's top");
        HX_ASSERT(UNTIL(h, I->ar_done > FR(8), 2000) > 0, "recording");
        const uint32_t punch = (uint32_t)I->ar_done;
        hx_set_param(h, "t4_au_rec_stop", "");
        HX_ASSERT(UNTIL(h, I->ar_state >= AR_DONE, 3000) > 0, "never ended");
        take_is(h, FR(20), punch, "punched out");
        stop(h);                                             /* (and landed stopped) */
        HX_ASSERT(land_own(h) == 2 && !strcmp(au_slot(I, T, c)->name, "t2.wav"), "landed, stopped");
        hx_set_param(h, "undo_restore", "1");
        loaded(h, c);
        HX_ASSERT(!au_slot(I, T, c)->name[0], "Undo: empty again");
        /* the region another length by the time it lands: nothing changes */
        hx_set_param(h, "song_play", "32");
        HX_ASSERT(arm(h, c, "t2b.wav") == AR_ARMED && UNTIL(h, I->ar_state >= AR_DONE, 4000) > 0 && I->ar_state == AR_DONE, "again");
        stop(h);
        edit(h, T, NULL);
        HX_ASSERT(sv_len(h, 32, 12) == 0, "rig: shorter");
        HX_ASSERT(land_own(h) == 0 && !au_slot(I, T, copy_at(h, 32))->name[0], "landed on a region that changed");
        hx_destroy(h);
        printf("  ok   — an empty copy: from the region's top, punched out, its length kept; a Slicer's empty copy\n");
    }

    /* ---- 3 and 4: a linked region ---- */
    {
        hx_t *h = rig();
        seq8_instance_t *I = (seq8_instance_t *)h->inst;
        HX_ASSERT(sv_link_len(h, 0, T, 0, 40) == 0, "rig: 40 steps of a 32-step clip");
        song_region_at(h, 0, &w);
        edit(h, T, &w);
        HX_ASSERT(!strcmp(ask(h, 0), "0 2 768"), ask(h, 0));
        song_play_from(h, 0);
        UNTIL(h, I->playing, 100);
        for (int i = 0; i < 300; i++) block(h);
        HX_ASSERT(arm(h, 0, "t3.wav") == AR_ARMED, "armed");
        /* (the clip's own loop comes round at step 32, with 8 steps of the region left) */
        HX_ASSERT(UNTIL(h, I->ar_state == AR_RECORDING, 4000) > 0 && song_rb_pos(h).pos == 0, "a pass with no room for the clip");
        HX_ASSERT(UNTIL(h, I->ar_state >= AR_DONE, 4000) > 0, "never ended");
        take_is(h, FR(32), 0, "the linked clip's layer");
        I->undo_valid = 0;
        land(h);
        loaded(h, 0);
        HX_ASSERT(!strcmp(au_slot(I, T, 0)->name, "t3.wav") && I->tracks[T].clips[0].length == 32 && I->undo_valid, "the Session clip's, its length kept");
        stop(h);
        edit(h, T, NULL);

        /* an empty one: to the region's end */
        HX_ASSERT(link_empty(h, 100, 3, 20) == 0, "rig: an empty clip linked");
        song_region_at(h, 100, &w);
        edit(h, T, &w);
        HX_ASSERT(!strcmp(ask(h, 3), "0 2 480"), ask(h, 3));
        HX_ASSERT(arm(h, 3, "t4.wav") == AR_ARMED && !I->ar_fixed, "armed");
        hx_set_param(h, "record_count_in", "4");
        UNTIL(h, I->playing, 4000);
        HX_ASSERT(UNTIL(h, I->ar_state >= AR_DONE, 4000) > 0, "never ended");
        take_is(h, FR(20), 0, "an empty linked clip's take");
        uint64_t p0 = I->ar_p0;
        memcpy(kept, hx_stub_cfeed(&n, NULL), FR(20) * 4);
        land(h);
        loaded(h, 3);
        plain(h, 3);
        HX_ASSERT((uint32_t)I->tracks[T].clips[3].length * I->tracks[T].clips[3].ticks_per_step == ST(20) && au_slot(I, T, 3)->rot == 0, "as long as the region, from its top");
        HX_ASSERT(UNTIL(h, I->ar_pos > p0 + FR(60) + 512, 4000) > 0, "two passes more");
        plays(kept, p0 + FR(40), 600, FR(20) - 600, "the linked clip's next pass");
        stop(h);
        edit(h, T, NULL);
        /* ...or the bar Rec was pressed in, armed in the song's third pass */
        HX_ASSERT(link_empty(h, 200, 5, 36) == 0, "rig: another");
        song_region_at(h, 200, &w);
        edit(h, T, &w);
        song_play_from(h, 200);
        UNTIL(h, I->playing, 100);
        for (int i = 0; i < 2000; i++) block(h);
        HX_ASSERT(arm(h, 5, "t5.wav") == AR_ARMED, "armed");
        UNTIL(h, I->ar_state == AR_RECORDING, 4000);
        p0 = I->ar_p0;
        for (int i = 0; i < 100; i++) block(h);
        hx_set_param(h, "t4_au_rec_stop", "");
        HX_ASSERT(UNTIL(h, I->ar_state >= AR_DONE, 4000) > 0, "never ended");
        take_is(h, FR(16), 0, "Rec in its first bar");
        memcpy(kept, hx_stub_cfeed(&n, NULL), FR(16) * 4);
        land(h);
        loaded(h, 5);
        plain(h, 5);
        HX_ASSERT(UNTIL(h, I->ar_pos > p0 + FR(36) * 2 + FR(36) + 512, 6000) > 0, "two passes more");
        plays(kept, p0 + FR(72), 600, FR(16) - 600, "one bar, in step with the region");
        plays(kept, p0 + FR(72) + FR(16), 600, FR(16) - 600, "...and again");
        stop(h);
        edit(h, T, NULL);
        /* at a resolution the region does not fit (a step of a beat, 18 steps):
         * the clip is still the take's length */
        HX_ASSERT(link_empty(h, 300, 9, 18) == 0 && song_region_at(h, 300, &w) >= 0 && w.len == 18, "rig: 18 steps");
        edit(h, T, &w);
        I->tracks[T].clips[9].ticks_per_step = 96;
        HX_ASSERT(arm(h, 9, "t9.wav") == AR_ARMED, "armed");
        song_play_from(h, 300);
        HX_ASSERT(UNTIL(h, I->ar_state >= AR_DONE, 4000) > 0, "never ended");
        take_is(h, FR(18), 0, "18 steps");
        land(h);
        loaded(h, 9);
        HX_ASSERT(I->tracks[T].clips[9].length * (uint32_t)I->tracks[T].clips[9].ticks_per_step == 18 * TICKS_PER_STEP,
                  "a coarse clip did not become the take's length");
        stop(h);
        edit(h, T, NULL);

        /* a linked region cut from the middle of another plays its clip on from
         * there: the layer still holds the clip from its top, an empty clip's
         * take the region's own */
        HX_ASSERT(sv_link_len(h, 400, T, 0, 80) == 0 && sv_split(h, 416) == 0, "rig: cut half way round its clip");
        HX_ASSERT(song_region_at(h, 416, &w) >= 0 && w.start == 416 && w.len == 64, "rig: the second piece");
        edit(h, T, &w);
        HX_ASSERT(!strcmp(ask(h, 0), "0 2 768") && arm(h, 0, "t6l.wav") == AR_ARMED, ask(h, 0));
        song_play_from(h, 416);
        HX_ASSERT(UNTIL(h, I->ar_state == AR_RECORDING, 4000) > 0 && song_rb_pos(h).pos == 432, "not where the clip comes round to its top");
        HX_ASSERT(UNTIL(h, I->ar_state >= AR_DONE, 4000) > 0, "never ended");
        take_is(h, FR(32), 0, "a cut region's layer");
        stop(h);
        edit(h, T, NULL);
        song_rb_entry_t ce;
        HX_ASSERT(link_empty(h, 500, 7, 80) == 0 && sv_split(h, 520) == 0, "rig: an empty one cut");
        HX_ASSERT(song_entry_at(h, T, 520, &ce) >= 0 && ce.off == 20 && song_region_at(h, 520, &w) >= 0 && w.len == 60, "rig: its second piece, 20 steps in");
        edit(h, T, &w);
        HX_ASSERT(arm(h, 7, "t7.wav") == AR_ARMED, "armed");
        song_play_from(h, 520);
        HX_ASSERT(UNTIL(h, I->ar_state >= AR_DONE, 6000) > 0, "never ended");
        take_is(h, FR(60), 0, "a cut region's empty clip");
        p0 = I->ar_p0;
        memcpy(kept, hx_stub_cfeed(&n, NULL), FR(60) * 4);
        land(h);
        loaded(h, 7);
        plain(h, 7);
        HX_ASSERT(UNTIL(h, I->ar_pos > p0 + FR(180) + 512, 9000) > 0, "two passes more");
        plays(kept, p0 + FR(120), 600, FR(60) - 600, "in step with the region");
        stop(h);
        edit(h, T, NULL);

        /* refused */
        HX_ASSERT(sv_link_len(h, 300, T, 0, 12) == 0, "rig: shorter than its clip");
        song_region_at(h, 300, &w);
        edit(h, T, &w);
        HX_ASSERT(!strncmp(ask(h, 0), "11 ", 3) && arm(h, 0, "no.wav") != AR_ARMED && I->ar_err == AR_ERR_SHORT, "a region shorter than its clip");
        edit(h, T, NULL);
        song_play_from(h, 0);
        UNTIL(h, I->playing, 100);
        block(h);
        HX_ASSERT(!strncmp(ask(h, 0), "8 ", 2) && arm(h, 0, "no.wav") != AR_ARMED && I->ar_err == AR_ERR_LINKED, "written through a link");
        stop(h);
        HX_ASSERT(!strcmp(ask(h, 0), "0 0 0") && !strncmp(ask(h, 16), "12 ", 3), "a Session clip, as ever");
        HX_ASSERT(sv_combine(h, 0, 100) == 0, "rig: merged");
        song_rb_entry_t e;
        song_entry_at(h, T, 0, &e);
        song_region_at(h, 0, &w);
        edit(h, T, &w);
        HX_ASSERT(!strncmp(ask(h, CLIP_HID0 + e.row), "9 ", 2) && arm(h, CLIP_HID0 + e.row, "no.wav") != AR_ARMED, "a merged region in parts");
        hx_destroy(h);
        printf("  ok   — a linked region's clip: one pass of it, an empty one to the region's end; refusals\n");
    }

    /* ---- 5: its ends ---- */
    {
        hx_t *h = rig();
        seq8_instance_t *I = (seq8_instance_t *)h->inst;
        HX_ASSERT(sv_link_len(h, 0, T, 0, 16) == 0 && sv_link_len(h, 16, T, 0, 20) == 0 && sv_unique(h, 16) == 0, "rig: the last region");
        const int c = copy_at(h, 16);
        loaded(h, c);
        song_region_at(h, 16, &w);
        for (int how = 0; how < 4; how++) {
            edit(h, T, &w);
            song_play_from(h, 16);
            UNTIL(h, I->playing, 100);
            for (int i = 0; i < 100; i++) block(h);
            HX_ASSERT(arm(h, c, "t6.wav") == AR_ARMED, "armed");
            if (how == 0) {                                  /* the editor closes while it waits */
                edit(h, T, NULL);
                HX_ASSERT(I->ar_state == AR_CANCELLED, "a take waiting outlived the editor");
                stop(h);
                continue;
            }
            HX_ASSERT(UNTIL(h, I->ar_state == AR_RECORDING && I->ar_done > 5000, 4000) > 0, "recording");
            if (how == 1) {                                  /* a jump (Play again) */
                song_play_from(h, 16);
                UNTIL(h, I->ar_state != AR_RECORDING, 20);
                HX_ASSERT(I->ar_state == AR_CANCELLED, "a jump left the take running");
                stop(h);
            } else if (how == 2) {
                stop(h);
                HX_ASSERT(I->ar_state == AR_CANCELLED, "a stop left the take running");
            } else {                                         /* the editor closes: punched out, the song ends with the region */
                const uint32_t punch = (uint32_t)I->ar_done;
                edit(h, T, NULL);
                HX_ASSERT(UNTIL(h, I->ar_state >= AR_DONE, 3000) > 0, "never ended");
                take_is(h, FR(20), punch, "the editor closed");
                HX_ASSERT(UNTIL(h, !I->playing, 400) >= 0, "the song's end, after the take");
                HX_ASSERT(land_own(h) == 2 && !strcmp(au_slot(I, T, c)->name, "t6.wav"), "landed after the song ended");
            }
        }
        hx_destroy(h);
        printf("  ok   — the editor closing, a jump, a stop, the song's end\n");
    }
    (void)m;
    snprintf(pth, sizeof pth, "rm -rf %s", g_root);
    if (system(pth)) { /* (a temp folder) */ }
    printf("PASS: an input take into a song region's clip\n");
    return 0;
}
