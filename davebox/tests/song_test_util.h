/* tests/song_test_util.h — shared by the test_song_*.c units: save a project to
 * a string the way the engine does, and load one into a fresh instance. */
#ifndef SONG_TEST_UTIL_H
#define SONG_TEST_UTIL_H
#include "harness.h"
#include <unistd.h>

#define SONG_BLOB_MAX (1u << 20)
static char song_blob[SONG_BLOB_MAX];

static int song_save_blob(seq8_instance_t *inst, char *out) {
    FILE *fp = fmemopen(out, SONG_BLOB_MAX, "w");
    HX_ASSERT(fp, "fmemopen");
    seq8_do_serialize(inst, fp);
    long n = ftell(fp);
    fclose(fp);
    HX_ASSERT(n > 0 && (size_t)n < SONG_BLOB_MAX, "the blob did not fit");
    out[n] = '\0';
    return (int)n;
}

static void song_load_blob(seq8_instance_t *inst, const char *blob) {
    char path[128];
    snprintf(path, sizeof path, "/tmp/hx_song_%d.json", (int)getpid());
    FILE *f = fopen(path, "w");
    HX_ASSERT(f && fputs(blob, f) >= 0, "scratch write");
    fclose(f);
    strncpy(inst->state_path, path, sizeof(inst->state_path) - 1);
    inst->state_path[sizeof(inst->state_path) - 1] = '\0';
    seq8_load_state(inst);
    remove(path);
}

static void song_setp(hx_t *h, const char *k, const char *v) { hx_set_param(h, k, v); }

/* Place Session clip src of track t at step `start` for `len` steps (0 = the
 * clip's length), looping or not, and let the audio thread copy it. */
static void song_put(hx_t *h, int t, int src, int start, int len, int loop) {
    char v[64];
    snprintf(v, sizeof v, "%d %d %d %d %d", t, src, start, len, loop);
    hx_set_param(h, "song_put", v);
    hx_render(h, 24);
}
/* The same, but the region's row then holds the Session clip as it is — its
 * Iter and direction unprinted — so a test can play what the clip plays live
 * (the reference a print or an Unroll must sound like). */
static void song_put_live(hx_t *h, int t, int src, int start, int len, int loop) {
    seq8_instance_t *inst = (seq8_instance_t *)h->inst;
    song_put(h, t, src, start, len, loop);
    for (int k = 0; k < 4000 && (inst->song.ur.busy || inst->song.job_head != inst->song.job_tail); k++) hx_render(h, 1);
    int i = -1;
    for (int q = 0; q < inst->song.rg_n[t]; q++) if (inst->song.rg[t][q].start == (uint32_t)start) i = q;
    HX_ASSERT(i >= 0, "song_put_live: the region");
    const song_rg_t keep = inst->song.rg[t][i];
    int r = 0;
    for (int k = 0; k < 4000 && (r = song_copy_slot(inst, t, src, keep.row)) == 0; k++) hx_render(h, 1);
    HX_ASSERT(r == 1, "song_put_live: the clip copied in");
    inst->song.rg[t][i].off = (uint32_t)0;   /* a print may have moved it: the region as placed */
    inst->song.rg[t][i].loop = (uint8_t)loop;
    inst->tracks[t].clips[CLIP_HID0 + keep.row].loop_cycle = 0;
}
/* Queue a print of region i of track t, as a placement does, and run it out. */
static int song_print_now(hx_t *h, int t, int i) {
    seq8_instance_t *inst = (seq8_instance_t *)h->inst;
    song_t *s = &inst->song;
    song_job_t *j = &s->job[s->job_head % SONG_JOBS];
    memset(j, 0, sizeof *j);
    j->t = (uint8_t)t; j->kind = SONG_JOB_PRINT; j->src = (uint8_t)(CLIP_HID0 + s->rg[t][i].row);
    j->start = s->rg[t][i].start; j->len = s->rg[t][i].len; j->off = s->rg[t][i].off; j->loop = s->rg[t][i].loop;
    s->job_head++;
    int k;
    for (k = 0; k < 20000 && (s->ur.busy || s->job_head != s->job_tail); k++) hx_render(h, 1);
    return k;
}
/* ---- playback: every note-on with the master tick it played on ---------- */
typedef struct { uint32_t tick; uint8_t note; } song_on_t;
static song_on_t song_ons[1024];
static int song_on_n, song_ev_seen, song_held[128];

static uint32_t song_now(hx_t *h) {
    seq8_instance_t *inst = (seq8_instance_t *)h->inst;
    return inst->global_tick * TICKS_PER_STEP + inst->master_tick_in_step;
}
static void song_cap_reset(hx_t *h) {
    hx_clear_capture(h);
    song_on_n = song_ev_seen = 0;
    memset(song_held, 0, sizeof song_held);
}
static void song_cap_drain(uint32_t tick) {
    for (; song_ev_seen < hx_stub_event_count(); song_ev_seen++) {
        const hx_midi_event *e = hx_stub_event(song_ev_seen);
        uint8_t st = e->bytes[1] & 0xF0, n = e->bytes[2] & 0x7F;
        if (e->kind == HX_PARAM_SET) continue;
        if (st == 0x90 && e->bytes[3] > 0) {
            if (song_on_n < 1024) { song_ons[song_on_n].tick = tick; song_ons[song_on_n].note = n; song_on_n++; }
            song_held[n]++;
        } else if ((st == 0x80 || st == 0x90) && song_held[n] > 0) song_held[n]--;
    }
}
/* One block at a time (a tick is longer than a block at the test tempo), so
 * the tick a note-on belongs to is the one the clock just moved past. */
static void song_run_to(hx_t *h, uint32_t tick) {
    seq8_instance_t *inst = (seq8_instance_t *)h->inst;
    int guard = 400000;
    while (inst->playing && song_now(h) < tick && guard-- > 0) {
        hx_render(h, 1);
        song_cap_drain(song_now(h) ? song_now(h) - 1 : 0);
    }
    HX_ASSERT(guard > 0, "the clock did not reach the tick");
}
/* A few blocks with the transport stopped: queued note-offs go out. */
static void song_flush(hx_t *h) {
    uint32_t t = song_now(h);
    for (int i = 0; i < 64; i++) { hx_render(h, 1); song_cap_drain(t); }
}
static int song_hung(void) { int c = 0; for (int i = 0; i < 128; i++) c += song_held[i]; return c; }
static void song_expect(const song_on_t *want, int n, const char *what) {
    char m[256];
    for (int i = 0; i < n && i < song_on_n; i++)
        if (song_ons[i].tick != want[i].tick || song_ons[i].note != want[i].note) {
            snprintf(m, sizeof m, "%s: note-on %d is %u@%u, want %u@%u", what, i,
                     song_ons[i].note, song_ons[i].tick, want[i].note, want[i].tick);
            HX_ASSERT(0, m);
        }
    snprintf(m, sizeof m, "%s: %d note-ons, want %d", what, song_on_n, n);
    HX_ASSERT(song_on_n == n, m);
}
/* A note on melodic track t, clip c, at a step. */
/* A track-type conversion that goes a slice a block (a track with many
 * notes, or clips longer than 16 bars), waited for to the end. */
static void conv_wait(hx_t *h, int t) {
    seq8_instance_t *I = (seq8_instance_t *)h->inst;
    for (int k = 0; k < 20000 && (I->cv[t].run || (I->cv[t].kind && I->cv[t].state == 0 && I->cv[t].defer)); k++) hx_render(h, 1);
}
static void song_note(hx_t *h, int t, int c, int step, int pitch) {
    char k[48], v[16];
    snprintf(k, sizeof k, "t%d_c%d_step_%d_toggle", t, c, step);
    snprintf(v, sizeof v, "%d 100", pitch);
    hx_set_param(h, k, v);
}
/* Play the song from step `pos`. */
static void song_play_from(hx_t *h, int pos) {
    char v[16];
    snprintf(v, sizeof v, "%d", pos);
    hx_set_param(h, "song_play", v);
}
#define SONG_BAR (16u * TICKS_PER_STEP)
#endif
