/* tests/harness/stub_host.c */
#include "stub_host.h"
#include <stdlib.h>
#include <string.h>
#include <stdio.h>

#define HX_CAP_MAX  8192
#define HX_LOG_MAX  65536

static hx_midi_event g_events[HX_CAP_MAX];
static int           g_event_count;
static char          g_log[HX_LOG_MAX];
static size_t        g_log_len;
static float         g_bpm = 120.0f;
static int           g_block;

static void push_event(hx_midi_kind kind, const uint8_t *msg, int len, int slot) {
    if (g_event_count >= HX_CAP_MAX) return;
    hx_midi_event *e = &g_events[g_event_count++];
    e->kind = kind;
    e->block = g_block;
    e->len = (len > 4) ? 4 : len;
    e->slot = slot;
    e->key[0] = '\0'; e->value[0] = '\0';
    memset(e->bytes, 0, sizeof(e->bytes));
    memcpy(e->bytes, msg, (size_t)e->len);
}

static void  stub_log(const char *m) {
    if (!m) return;
    size_t n = strlen(m);
    if (g_log_len + n + 1 >= HX_LOG_MAX) return;
    memcpy(g_log + g_log_len, m, n);
    g_log_len += n;
    g_log[g_log_len++] = '\n';
    g_log[g_log_len] = '\0';
}
static int   stub_internal(const uint8_t *m, int n) { push_event(HX_MIDI_INTERNAL, m, n, -1); return n; }
static int   stub_internal_slot(int slot, const uint8_t *m, int n) { push_event(HX_MIDI_INTERNAL, m, n, slot); return n; }
static int   stub_external(const uint8_t *m, int n) { push_event(HX_MIDI_EXTERNAL, m, n, -1); return n; }
static int   stub_inject(const uint8_t *m, int n)   { push_event(HX_MIDI_INJECT,   m, n, -1); return n; }
static float stub_get_bpm(void) { return g_bpm; }

static int g_ext_refuse;
static int stub_set_slot_param(int slot, const char *key, const char *value) {
    if (g_ext_refuse || !key || !value) return 0;
    if (g_event_count >= HX_CAP_MAX) return 1;
    hx_midi_event *e = &g_events[g_event_count++];
    memset(e, 0, sizeof(*e));
    e->kind = HX_PARAM_SET;
    e->block = g_block;
    e->slot = slot;
    strncpy(e->key, key, sizeof(e->key) - 1);
    strncpy(e->value, value, sizeof(e->value) - 1);
    return 1;
}
static float g_ext_tempo = -1.0f;
static int   g_ext_tempo_calls;
static void stub_set_tempo(float bpm) { g_ext_tempo = bpm; g_ext_tempo_calls++; }
static int stub_send_slot_direct(int slot, const uint8_t *m, int n) { push_event(HX_MIDI_DIRECT, m, n, slot); return n; }
float hx_stub_ext_tempo(void)       { return g_ext_tempo; }
int   hx_stub_ext_tempo_calls(void) { return g_ext_tempo_calls; }
static move_info_t g_ext_mi;
static int         g_ext_mi_calls, g_ext_mi_live;
static void stub_set_move_info(const void *info, size_t size) {
    g_ext_mi_calls++;
    g_ext_mi_live = info != NULL;
    memset(&g_ext_mi, 0, sizeof g_ext_mi);
    if (info) memcpy(&g_ext_mi, info, size < sizeof g_ext_mi ? size : sizeof g_ext_mi);
}
const move_info_t *hx_stub_move_info(void) { return g_ext_mi_live ? &g_ext_mi : NULL; }
int hx_stub_move_info_calls(void)          { return g_ext_mi_calls; }
/* The offline MIDI FX job (midi_fx_offline_*), synchronous: a stand-in
 * module that answers every note `up` semitones higher (and, with `third`,
 * a major third on top of that). begin BORROWS the input, as the host does;
 * the next poll renders it from that borrowed input (unless held,
 * hx_stub_mfo_hold, which keeps it RUNNING) onto the heap, and take hands it
 * over. With hx_stub_mfo_lag a cancel ends the job only at the next poll, as
 * the host's ends at its next block; every poll while it runs checks the
 * borrowed input is still what was lent (hx_stub_mfo_lent_bad). */
static int   g_mfo_state, g_mfo_up = 12, g_mfo_third, g_mfo_refuse, g_mfo_hold, g_mfo_fail, g_mfo_lag;
static int   g_mfo_begins, g_mfo_cancels, g_mfo_in_n, g_mfo_slot, g_mfo_cancelled, g_mfo_lent_bad, g_mfo_takes;
static float g_mfo_bpm;
static uint32_t g_mfo_len, g_mfo_tail;
static const move_midi_fx_offline_ev_t *g_mfo_lent;
static move_midi_fx_offline_ev_t *g_mfo_in, *g_mfo_out;
static int g_mfo_out_n;
static int stub_mfo_begin(int slot, float bpm, uint32_t len, uint32_t tail,
                          const move_midi_fx_offline_ev_t *in, int n) {
    if (g_mfo_refuse || g_mfo_state != MOVE_MIDI_FX_OFFLINE_IDLE || n < 0) return 0;
    g_mfo_slot = slot; g_mfo_bpm = bpm; g_mfo_len = len; g_mfo_tail = tail; g_mfo_in_n = n;
    free(g_mfo_in);
    g_mfo_in = malloc((size_t)(n ? n : 1) * sizeof *in);     /* (a copy, to compare and inspect) */
    if (n) memcpy(g_mfo_in, in, (size_t)n * sizeof *in);
    g_mfo_lent = in;
    g_mfo_cancelled = 0;
    g_mfo_state = MOVE_MIDI_FX_OFFLINE_QUEUED;
    g_mfo_begins++;
    return 1;
}
static int stub_mfo_poll(int *err) {
    if (err) *err = 0;
    if (g_mfo_state == MOVE_MIDI_FX_OFFLINE_QUEUED || g_mfo_state == MOVE_MIDI_FX_OFFLINE_RUNNING) {
        if (g_mfo_in_n && memcmp(g_mfo_lent, g_mfo_in, (size_t)g_mfo_in_n * sizeof *g_mfo_in)) g_mfo_lent_bad++;
        if (g_mfo_cancelled) { g_mfo_cancelled = 0; g_mfo_state = MOVE_MIDI_FX_OFFLINE_IDLE; return g_mfo_state; }
        if (g_mfo_hold) { g_mfo_state = MOVE_MIDI_FX_OFFLINE_RUNNING; return g_mfo_state; }
        if (g_mfo_fail) g_mfo_state = MOVE_MIDI_FX_OFFLINE_FAILED;
        else {
            int i, n = 0;
            free(g_mfo_out);
            g_mfo_out = malloc((size_t)(g_mfo_in_n ? g_mfo_in_n * 2 : 1) * sizeof *g_mfo_out);
            for (i = 0; i < g_mfo_in_n; i++) {   /* from the BORROWED input, as the host renders it */
                g_mfo_out[n] = g_mfo_lent[i]; g_mfo_out[n].d1 = (uint8_t)(g_mfo_lent[i].d1 + g_mfo_up); n++;
                if (g_mfo_third) { g_mfo_out[n] = g_mfo_lent[i]; g_mfo_out[n].d1 = (uint8_t)(g_mfo_lent[i].d1 + g_mfo_up + 4); n++; }
            }
            g_mfo_out_n = n;
            g_mfo_state = MOVE_MIDI_FX_OFFLINE_DONE;
        }
    }
    if (g_mfo_state == MOVE_MIDI_FX_OFFLINE_FAILED && err) *err = MOVE_MIDI_FX_OFFLINE_ERR_LOAD;
    return g_mfo_state;
}
static int stub_mfo_take(move_midi_fx_offline_ev_t **out, int *n) {
    const int st = g_mfo_state;
    if (out) *out = NULL;
    if (n) *n = 0;
    if (st == MOVE_MIDI_FX_OFFLINE_DONE) {
        if (out) { *out = g_mfo_out; g_mfo_out = NULL; }
        if (n) *n = g_mfo_out_n;
        g_mfo_takes++;
        g_mfo_state = MOVE_MIDI_FX_OFFLINE_IDLE;
    } else if (st == MOVE_MIDI_FX_OFFLINE_FAILED) {
        if (n) *n = MOVE_MIDI_FX_OFFLINE_ERR_LOAD;
        g_mfo_state = MOVE_MIDI_FX_OFFLINE_IDLE;
    }
    return st;
}
static void stub_mfo_cancel(void) {
    g_mfo_cancels++;
    if (g_mfo_state == MOVE_MIDI_FX_OFFLINE_DONE || g_mfo_state == MOVE_MIDI_FX_OFFLINE_FAILED)
        g_mfo_state = MOVE_MIDI_FX_OFFLINE_IDLE;
    else if (g_mfo_state != MOVE_MIDI_FX_OFFLINE_IDLE) {
        if (g_mfo_lag) g_mfo_cancelled = 1;                 /* ends at the next poll */
        else g_mfo_state = MOVE_MIDI_FX_OFFLINE_IDLE;
    }
}
void hx_stub_mfo_module(int up, int third) { g_mfo_up = up; g_mfo_third = third; }
void hx_stub_mfo_refuse(int on) { g_mfo_refuse = on; }
void hx_stub_mfo_hold(int on)   { g_mfo_hold = on; }
void hx_stub_mfo_fail(int on)   { g_mfo_fail = on; }
void hx_stub_mfo_lag(int on)    { g_mfo_lag = on; }
int  hx_stub_mfo_begins(void)   { return g_mfo_begins; }
int  hx_stub_mfo_cancels(void)  { return g_mfo_cancels; }
int  hx_stub_mfo_takes(void)    { return g_mfo_takes; }
int  hx_stub_mfo_state(void)    { return g_mfo_state; }
int  hx_stub_mfo_lent_bad(void) { return g_mfo_lent_bad; }
const move_midi_fx_offline_ev_t *hx_stub_mfo_input(int *n, int *slot, float *bpm, uint32_t *len, uint32_t *tail) {
    if (n) *n = g_mfo_in_n; if (slot) *slot = g_mfo_slot; if (bpm) *bpm = g_mfo_bpm;
    if (len) *len = g_mfo_len; if (tail) *tail = g_mfo_tail;
    return g_mfo_in;
}

/* capture_start / capture_stop — the host's module take (a scene resample). */
static int      g_cap_starts, g_cap_stops, g_cap_block = -1, g_cap_refuse;
static uint32_t g_cap_frames;
static char     g_cap_path[256];
static int      g_cap_kind = -1, g_cap_index = -1;
static int stub_capture_start(const char *path, uint32_t frames) {
    if (g_cap_refuse) return 0;
    g_cap_starts++; g_cap_block = g_block; g_cap_frames = frames; g_cap_kind = 0; g_cap_index = 0;
    snprintf(g_cap_path, sizeof g_cap_path, "%s", path ? path : "");
    return 1;
}
static void stub_capture_stop(void) { g_cap_stops++; }
static int stub_capture_start_src(const char *path, uint32_t frames, int kind, int index) {
    if (!stub_capture_start(path, frames)) return 0;
    g_cap_kind = kind; g_cap_index = index;
    return 1;
}
int hx_stub_capture_src(int *kind, int *index) {
    if (kind) *kind = g_cap_kind; if (index) *index = g_cap_index;
    return g_cap_starts;
}
void hx_stub_capture_reset(void) {
    g_cap_starts = g_cap_stops = g_cap_refuse = 0; g_cap_block = -1;
    g_cap_frames = 0; g_cap_path[0] = '\0';
    g_cap_kind = -1; g_cap_index = -1;
}
void hx_stub_capture_refuse(int on) { g_cap_refuse = on; }
int  hx_stub_capture(int *stops, int *block, uint32_t *frames, const char **path) {
    if (stops) *stops = g_cap_stops; if (block) *block = g_cap_block;
    if (frames) *frames = g_cap_frames; if (path) *path = g_cap_path;
    return g_cap_starts;
}

/* slot_audio_feed — audio an Audio track hands its slot. Per slot: calls, the
 * first block with sound, the summed |sample|, and the last block. */
#define HX_FEED_SLOTS 8
static int      g_feed_calls[HX_FEED_SLOTS], g_feed_first[HX_FEED_SLOTS];
static uint64_t g_feed_energy[HX_FEED_SLOTS];
static int16_t  g_feed_last[HX_FEED_SLOTS][256];
static int stub_slot_audio_feed(int slot, const int16_t *lr, uint32_t frames) {
    uint32_t i;
    int loud = 0;
    if (slot < 0 || slot >= HX_FEED_SLOTS || !lr || frames > 128) return 0;
    g_feed_calls[slot]++;
    for (i = 0; i < frames * 2; i++) {
        int v = lr[i] < 0 ? -lr[i] : lr[i];
        g_feed_energy[slot] += (uint64_t)v;
        if (v > 8) loud = 1;
        g_feed_last[slot][i] = lr[i];
    }
    if (loud && g_feed_first[slot] < 0) g_feed_first[slot] = g_block;
    return 1;
}
void hx_stub_feed_reset(void) {
    int s;
    for (s = 0; s < HX_FEED_SLOTS; s++) { g_feed_calls[s] = 0; g_feed_first[s] = -1; g_feed_energy[s] = 0; }
    memset(g_feed_last, 0, sizeof g_feed_last);
}
int hx_stub_feed(int slot, int *first_block, uint64_t *energy) {
    if (slot < 0 || slot >= HX_FEED_SLOTS) return 0;
    if (first_block) *first_block = g_feed_first[slot];
    if (energy) *energy = g_feed_energy[slot];
    return g_feed_calls[slot];
}
const int16_t *hx_stub_feed_last(int slot) { return (slot >= 0 && slot < HX_FEED_SLOTS) ? g_feed_last[slot] : NULL; }

/* capture_feed — a FEED take's frames, kept in order (up to HX_FEED_MAX). */
#define HX_FEED_MAX (44100 * 40)
static int16_t  g_cf_buf[HX_FEED_MAX * 2];
static uint32_t g_cf_n;
static int      g_cf_calls, g_cf_refuse;
static int stub_capture_feed(const int16_t *lr, uint32_t frames) {
    if (g_cf_refuse || !lr || frames == 0 || frames > MOVE_CAPTURE_FEED_MAX) return 0;
    g_cf_calls++;
    if (g_cf_n + frames <= HX_FEED_MAX) memcpy(g_cf_buf + g_cf_n * 2, lr, (size_t)frames * 4);
    g_cf_n += frames;
    return 1;
}
void hx_stub_cfeed_reset(void) { g_cf_n = 0; g_cf_calls = 0; g_cf_refuse = 0; }
void hx_stub_cfeed_refuse(int on) { g_cf_refuse = on; }
const int16_t *hx_stub_cfeed(uint32_t *frames, int *calls) {
    if (frames) *frames = g_cf_n; if (calls) *calls = g_cf_calls;
    return g_cf_buf;
}

/* The hardware mailbox: the input block a render reads (audio_in_offset). */
static uint8_t g_mailbox[4096];
#define HX_AUDIO_IN_OFFSET 2048
int16_t *hx_stub_input(void) { return (int16_t *)(g_mailbox + HX_AUDIO_IN_OFFSET); }

/* stems_* — the host's stem take (a Live Merge's Audio tracks). A start
 * records what it was given; a limit or stop ends it; the state answers
 * RECORDING until hx_stub_stems_finish, then IDLE (or FAILED). */
static int      g_st_starts, g_st_stops, g_st_n, g_st_block = -1, g_st_state, g_st_refuse;
static int      g_st_slots[MOVE_STEMS_MAX];
static char     g_st_paths[MOVE_STEMS_MAX][256];
static uint32_t g_st_frames, g_st_limit;
static uint16_t g_st_peaks[MOVE_STEMS_MAX];
static int stub_stems_start(int n, const int *slots, const char *const *paths, uint32_t frames) {
    int i;
    if (g_st_refuse || g_st_state == MOVE_STEMS_RECORDING || n < 1 || n > MOVE_STEMS_MAX) return 0;
    g_st_starts++; g_st_n = n; g_st_block = g_block; g_st_frames = frames; g_st_limit = 0;
    for (i = 0; i < n; i++) {
        g_st_slots[i] = slots[i];
        snprintf(g_st_paths[i], sizeof g_st_paths[i], "%s", paths[i]);
    }
    g_st_state = MOVE_STEMS_RECORDING;
    return 1;
}
static void stub_stems_limit(uint32_t frames) { if (g_st_state == MOVE_STEMS_RECORDING) g_st_limit = frames; }
static void stub_stems_stop(void) { if (g_st_state == MOVE_STEMS_RECORDING) { g_st_stops++; g_st_state = MOVE_STEMS_IDLE; } }
static int stub_stems_state(uint16_t *peaks, int cap) {
    int i;
    if (peaks) for (i = 0; i < cap && i < MOVE_STEMS_MAX; i++) peaks[i] = g_st_peaks[i];
    return g_st_state;
}
void hx_stub_stems_reset(void) {
    g_st_starts = g_st_stops = g_st_n = g_st_state = g_st_refuse = 0; g_st_block = -1;
    g_st_frames = g_st_limit = 0;
    memset(g_st_peaks, 0, sizeof g_st_peaks);
}
void hx_stub_stems_refuse(int on) { g_st_refuse = on; }
void hx_stub_stems_peak(int i, uint16_t p) { if (i >= 0 && i < MOVE_STEMS_MAX) g_st_peaks[i] = p; }
void hx_stub_stems_finish(int failed) { g_st_state = failed ? MOVE_STEMS_FAILED : MOVE_STEMS_IDLE; }
int  hx_stub_stems(int *n, int *block, uint32_t *limit, int *stops) {
    if (n) *n = g_st_n; if (block) *block = g_st_block;
    if (limit) *limit = g_st_limit; if (stops) *stops = g_st_stops;
    return g_st_starts;
}
int         hx_stub_stems_slot(int i) { return (i >= 0 && i < g_st_n) ? g_st_slots[i] : -1; }
const char *hx_stub_stems_path(int i) { return (i >= 0 && i < g_st_n) ? g_st_paths[i] : ""; }

/* offline_take_* — the host's offline take. REFUSES (no engine) until a test
 * turns it on, so every other test keeps the real-time take. A begin records
 * what it was given; the state is what the test sets. */
static int      g_ot_on, g_ot_refuse, g_ot_begins, g_ot_cancels, g_ot_state;
static uint32_t g_ot_done, g_ot_total;
static move_offline_take_t g_ot_take;
static char     g_ot_state_copy[1u << 20], g_ot_setup_copy[16384];
static int stub_ot_begin(const move_offline_take_t *t) {
    uint32_t n;
    if (!g_ot_on) return MOVE_OFFLINE_ERR_NO_HOST;
    if (g_ot_refuse) return g_ot_refuse;
    if (g_ot_state != MOVE_OFFLINE_IDLE) return MOVE_OFFLINE_ERR_BUSY;
    g_ot_begins++;
    g_ot_take = *t;
    n = t->state_len < sizeof g_ot_state_copy - 1 ? t->state_len : (uint32_t)sizeof g_ot_state_copy - 1;
    memcpy(g_ot_state_copy, t->state, n); g_ot_state_copy[n] = '\0';
    snprintf(g_ot_setup_copy, sizeof g_ot_setup_copy, "%s", t->setup ? t->setup : "");
    g_ot_state = MOVE_OFFLINE_RUNNING; g_ot_done = g_ot_total = 0;
    return 1;
}
static int stub_ot_state(uint32_t *done, uint32_t *total) {
    if (done) *done = g_ot_done; if (total) *total = g_ot_total;
    return g_ot_state;
}
static void stub_ot_cancel(void) { g_ot_cancels++; g_ot_state = MOVE_OFFLINE_IDLE; }
void hx_stub_ot_enable(int on)  { g_ot_on = on; g_ot_refuse = 0; g_ot_begins = g_ot_cancels = 0; g_ot_state = MOVE_OFFLINE_IDLE; }
void hx_stub_ot_refuse(int err) { g_ot_refuse = err; }
void hx_stub_ot_set(int state, uint32_t done, uint32_t total) { g_ot_state = state; g_ot_done = done; g_ot_total = total; }
int  hx_stub_ot_begins(void)    { return g_ot_begins; }
int  hx_stub_ot_cancels(void)   { return g_ot_cancels; }
const move_offline_take_t *hx_stub_ot_take(const char **state, const char **setup) {
    if (state) *state = g_ot_state_copy; if (setup) *setup = g_ot_setup_copy;
    return &g_ot_take;
}

const move_host_ext_v1_t *hx_stub_ext(void) {
    static const move_host_ext_v1_t ext = {
        .size = sizeof(move_host_ext_v1_t),
        .set_slot_param = stub_set_slot_param,
        .set_tempo = stub_set_tempo,
        .midi_send_slot_direct = stub_send_slot_direct,
        .set_move_info = stub_set_move_info,
        .midi_fx_offline_begin = stub_mfo_begin,
        .midi_fx_offline_poll = stub_mfo_poll,
        .midi_fx_offline_cancel = stub_mfo_cancel,
        .midi_fx_offline_take = stub_mfo_take,
        .capture_start = stub_capture_start,
        .capture_stop = stub_capture_stop,
        .capture_start_src = stub_capture_start_src,
        .slot_audio_feed = stub_slot_audio_feed,
        .stems_start = stub_stems_start,
        .stems_limit = stub_stems_limit,
        .stems_stop = stub_stems_stop,
        .stems_state = stub_stems_state,
        .offline_take_begin = stub_ot_begin,
        .offline_take_state = stub_ot_state,
        .offline_take_cancel = stub_ot_cancel,
        .capture_feed = stub_capture_feed,
    };
    return &ext;
}
void hx_stub_ext_refuse(int on) { g_ext_refuse = on; }

host_api_v1_t *hx_stub_host(void) {
    static host_api_v1_t host;
    memset(&host, 0, sizeof(host));
    host.api_version        = MOVE_PLUGIN_API_VERSION_2;
    host.sample_rate        = MOVE_SAMPLE_RATE;
    host.frames_per_block   = MOVE_FRAMES_PER_BLOCK;
    host.log                = stub_log;
    host.mapped_memory      = g_mailbox;
    host.audio_in_offset    = HX_AUDIO_IN_OFFSET;
    memset(g_mailbox, 0, sizeof g_mailbox);
    host.midi_send_internal = stub_internal;
    host.midi_send_internal_slot = stub_internal_slot;
    host.midi_send_external = stub_external;
    host.midi_inject_to_move = stub_inject;
    host.get_bpm            = stub_get_bpm;
    return &host;
}

void                 hx_stub_reset_capture(void) { g_event_count = 0; g_block = 0; g_log_len = 0; g_log[0] = '\0'; }
void                 hx_stub_next_block(void)    { g_block++; }
int                  hx_stub_event_count(void)   { return g_event_count; }
const hx_midi_event *hx_stub_event(int i)        { return (i >= 0 && i < g_event_count) ? &g_events[i] : NULL; }
int                  hx_stub_count_kind(hx_midi_kind k) {
    int c = 0; for (int i = 0; i < g_event_count; i++) if (g_events[i].kind == k) c++; return c;
}
void                 hx_stub_set_bpm(float bpm)  { g_bpm = bpm; }
const char          *hx_stub_log_text(void)      { return g_log; }
