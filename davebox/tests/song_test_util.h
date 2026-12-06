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

/* ---- the song as the UI sees it (the refactor's contract) -----------------
 * Tests read the song through these, never through song_t's fields: the
 * Song mode refactor changes the store, the job queue and undo, and a test
 * pinned to a field breaks on a change that keeps every behavior. Each parses
 * the read-back the UI itself reads (song_sr, song_rg_<t> + song_rgx_<t>,
 * song_digest, song_pos, song_ms). */

/* ⭑ THE one definition of "the song's background work is done": a copy, a
 * print, a Make unique / Combine under way, an Unroll or a Flatten. The only
 * place a test looks at the job machinery — when the refactor changes it,
 * this changes, and every test with it. */
static int song_jobs_busy(const seq8_instance_t *inst) {
    const song_t *s = &inst->song;
    return s->ur.busy || s->fl.busy || s->uq.op || s->job_head != s->job_tail;
}
/* Render a block at a time until that work is done (max blocks; returns the
 * blocks it took, or -1 when it never finished). sleep_us > 0: also sleep
 * that long a block once past 200 blocks, for work waiting on a thread (a
 * sample loading). */
static int song_jobs_wait_n(hx_t *h, int max, int sleep_us) {
    seq8_instance_t *inst = (seq8_instance_t *)h->inst;
    for (int k = 0; k < max; k++) {
        if (!song_jobs_busy(inst)) return k;
        hx_render(h, 1);
        if (sleep_us > 0 && k > 200) usleep((useconds_t)sleep_us);
    }
    return song_jobs_busy(inst) ? -1 : max;
}
static void song_jobs_wait(hx_t *h) {
    HX_ASSERT(song_jobs_wait_n(h, 40000, 0) >= 0, "the song's jobs never finished");
}

/* song_digest: what an edit's answer is read from */
typedef struct {
    unsigned rev, len, loop_a, loop_b, jseq, udseq;
    int loop_set, loop_on, jobs, err, owner;   /* owner: SONG_UD_OWNER_* */
} song_dg_t;
static song_dg_t song_dg(hx_t *h) {
    char b[256];
    song_dg_t d;
    memset(&d, 0, sizeof d);
    b[0] = 0;
    hx_get_param(h, "song_digest", b, sizeof b);
    HX_ASSERT(sscanf(b, "%u %u %d %d %u %u %d %d %u %u %d", &d.rev, &d.len, &d.loop_set, &d.loop_on, &d.loop_a,
                     &d.loop_b, &d.jobs, &d.err, &d.jseq, &d.udseq, &d.owner) == 11, "song_digest did not parse");
    return d;
}

/* song_sr: the song-wide regions, in song order */
/* as many as the engine holds: the regions table, a track's entries */
#define SONG_RB_MAX (SONG_SR_MAX > SONG_ROWS ? SONG_SR_MAX : SONG_ROWS)
typedef struct {
    int id, flags, tracks, color;
    uint32_t start, len;
    int slot[8];          /* each track's linked Session slot, -1: none (or a copy) */
} song_rb_region_t;
static int song_regions(hx_t *h, song_rb_region_t *out) {
    static char b[16384];
    b[0] = 0;
    hx_get_param(h, "song_sr", b, sizeof b);
    const char *p = b;
    const int n = atoi(p);
    p = strchr(p, '|');
    HX_ASSERT(p, "song_sr did not parse");
    p++;
    HX_ASSERT(n >= 0 && n <= SONG_RB_MAX, "song_sr: more regions than a list holds");
    for (int k = 0; k < n; k++) {
        song_rb_region_t *w = &out[k];
        int used = 0;
        HX_ASSERT(sscanf(p, "%d:%u:%u:%d:%d:%n", &w->id, &w->start, &w->len, &w->flags, &w->tracks, &used) == 5,
                  "song_sr region did not parse");
        p += used;
        for (int t = 0; t < 8; t++) { w->slot[t] = (int)strtol(p, (char **)&p, 10); p++; }
        w->color = (int)strtol(p, (char **)&p, 10);
        HX_ASSERT(*p == ';', "song_sr region did not end");
        p++;
    }
    return n;
}
/* the region over step pos (its index in the song_regions list), or -1 */
static int song_region_at(hx_t *h, uint32_t pos, song_rb_region_t *w) {
    static song_rb_region_t l[SONG_RB_MAX];
    const int n = song_regions(h, l);
    for (int k = 0; k < n; k++)
        if (pos >= l[k].start && pos < l[k].start + l[k].len) { if (w) *w = l[k]; return k; }
    return -1;
}

/* song_rg_<t> + song_rgx_<t>: one track's entries, in song order */
typedef struct {
    uint32_t start, len, off;
    int loop, row;        /* row: the hidden row a copy plays (CLIP_HID0 + row) */
    int slot;             /* the Session slot a link plays, -1: a copy */
    int id;               /* its song-wide region, 0: none */
} song_rb_entry_t;
static int song_entries(hx_t *h, int t, song_rb_entry_t *out) {
    static char a[16384], x[8192];
    char k[32];
    snprintf(k, sizeof k, "song_rg_%d", t);  a[0] = 0; hx_get_param(h, k, a, sizeof a);
    snprintf(k, sizeof k, "song_rgx_%d", t); x[0] = 0; hx_get_param(h, k, x, sizeof x);
    const int n = atoi(a);
    HX_ASSERT(atoi(x) == n, "song_rg and song_rgx disagree");
    const char *p = strchr(a, '|'), *q = strchr(x, '|');
    HX_ASSERT(p && q, "song_rg did not parse");
    p++; q++;
    HX_ASSERT(n >= 0 && n <= SONG_RB_MAX, "song_rg: more entries than a list holds");
    for (int i = 0; i < n; i++) {
        song_rb_entry_t *e = &out[i];
        int u1 = 0, u2 = 0;
        HX_ASSERT(sscanf(p, "%u:%u:%u:%d:%d;%n", &e->start, &e->len, &e->off, &e->loop, &e->row, &u1) == 5 && u1,
                  "song_rg entry did not parse");
        HX_ASSERT(sscanf(q, "%d:%d;%n", &e->slot, &e->id, &u2) == 2 && u2, "song_rgx entry did not parse");
        p += u1; q += u2;
    }
    return n;
}
/* track t's entry starting at step start (its index), or -1 */
static int song_entry_at(hx_t *h, int t, uint32_t start, song_rb_entry_t *e) {
    static song_rb_entry_t l[SONG_RB_MAX];
    const int n = song_entries(h, t, l);
    for (int i = 0; i < n; i++) if (l[i].start == start) { if (e) *e = l[i]; return i; }
    return -1;
}

/* song_pos: run (0 off, 1 playing), the song position, off (tracks off the song) */
typedef struct { int run, off; uint32_t pos; } song_rb_pos_t;
static song_rb_pos_t song_rb_pos(hx_t *h) {
    char b[64];
    song_rb_pos_t p = { 0, 0, 0 };
    b[0] = 0;
    hx_get_param(h, "song_pos", b, sizeof b);
    HX_ASSERT(sscanf(b, "%d %u %d", &p.run, &p.pos, &p.off) == 3, "song_pos did not parse");
    return p;
}
/* song_ms: recorded mute/solo events, full, armed, rev, rec_seq, rec_err */
typedef struct { int n, full, rec, rec_err; unsigned rev, rec_seq; } song_rb_ms_t;
static song_rb_ms_t song_rb_ms(hx_t *h) {
    char b[96];
    song_rb_ms_t m;
    memset(&m, 0, sizeof m);
    b[0] = 0;
    hx_get_param(h, "song_ms", b, sizeof b);
    HX_ASSERT(sscanf(b, "%d %d %d %u %u %d", &m.n, &m.full, &m.rec, &m.rev, &m.rec_seq, &m.rec_err) == 6, "song_ms did not parse");
    return m;
}

/* ---- building a song as the UI does ------------------------------------- *
 * Only the keys the Song screen sends (the engine→UI contract the goldens
 * pin). Each sends one key, runs the song's jobs out, and returns the
 * answer's refusal code from song_digest (0: done). */
static int sv_key(hx_t *h, const char *k, const char *v) {
    hx_set_param(h, k, v);
    song_jobs_wait(h);
    return song_dg(h).err;
}
static int sv_keyf(hx_t *h, const char *k, const char *fmt, int a, int b, int c, int d) {
    char v[96];
    snprintf(v, sizeof v, fmt, a, b, c, d);
    return sv_key(h, k, v);
}
/* Session clip c of track t linked into the region over step `start`: a new
 * region there, as long as the clip, if none (a step held, a pad, the step
 * let go). On an existing linked region the track joins it at its length; on
 * a unique one it takes a copy (built). A link plays the Session clip itself,
 * live, looping. */
static int sv_link(hx_t *h, int start, int t, int c) {
    const int e = sv_keyf(h, "song_link", "%d %d %d", start, t, c, 0);
    sv_key(h, "song_link_done", "");
    return e;
}
/* every track's clip in Session row c (the tracks with one) linked at start */
static int sv_link_row(hx_t *h, int start, int c) {
    const int e = sv_keyf(h, "song_link_row", "%d %d", start, c, 0, 0);
    sv_key(h, "song_link_done", "");
    return e;
}
/* the region over step `start` made `len` steps long (every track in it) */
static int sv_len(hx_t *h, int start, int len) { return sv_keyf(h, "song_len", "%d %d", start, len, 0, 0); }
/* sv_link, then the region made `len` steps long (len 0: the clip's length) */
static int sv_link_len(hx_t *h, int start, int t, int c, int len) {
    const int e = sv_link(h, start, t, c);
    return e || len <= 0 ? e : sv_len(h, start, len);
}
/* Make unique: the linked region over pos, every track a copy of its own (a
 * looping clip's copy written out as it plays) */
static int sv_unique(hx_t *h, int pos) { return sv_keyf(h, "song_unique", "%d", pos, 0, 0, 0); }
/* the region over pos split there */
static int sv_split(hx_t *h, int pos) { return sv_keyf(h, "song_split", "%d", pos, 0, 0, 0); }
/* the region starting at src pasted at `at` (mode 0 over, 1 ripple; cut 1 moves it) */
static int sv_paste(hx_t *h, int src, int at, int mode, int cut) { return sv_keyf(h, "song_paste", "%d %d %d %d", src, at, mode, cut); }
/* the regions over a and b and everything between made one unique region */
static int sv_combine(hx_t *h, int a, int b) { return sv_keyf(h, "song_combine", "%d %d", a, b, 0, 0); }
/* an empty unique region [start, start+len); a track given an empty clip in it */
static int sv_new(hx_t *h, int start, int len) { return sv_keyf(h, "song_new", "%d %d", start, len, 0, 0); }
static int sv_blank(hx_t *h, int start, int t) { return sv_keyf(h, "song_blank", "%d %d", start, t, 0, 0); }
/* track t out of the region over pos */
static int sv_out(hx_t *h, int pos, int t) { return sv_keyf(h, "song_out", "%d %d", pos, t, 0, 0); }
/* song-wide: steps [a, b) cleared; n steps inserted / removed at `at` */
static int sv_clr(hx_t *h, int a, int b) { return sv_keyf(h, "song_clr", "-1 %d %d", a, b, 0, 0); }
static int sv_ins(hx_t *h, int at, int n) { return sv_keyf(h, "song_ins", "-1 %d %d", at, n, 0, 0); }
static int sv_rm(hx_t *h, int at, int n) { return sv_keyf(h, "song_rm", "-1 %d %d", at, n, 0, 0); }
static int sv_undo(hx_t *h) { return sv_key(h, "song_undo", ""); }
static int sv_redo(hx_t *h) { return sv_key(h, "song_redo", ""); }
#endif
