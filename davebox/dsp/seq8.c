/*
 * SEQ8 — RS7000-inspired 8-track MIDI sequencer for Ableton Move.
 * Phase 5: 8 tracks, 256 steps per clip. Tracks 0-3 route to native Move tracks
 *          via ROUTE_MOVE (fallback: SCHWUNG). Tracks 4-7 route to Schwung chains.
 *
 * Param namespace:
 *   tN_cM_step_S     — track N, clip M, step S on/off (S: 0..255)
 *   tN_cM_steps      — bulk get: 256-char '0'/'1' string for all steps
 *   tN_cM_length     — clip length (1..256)
 *   tN_launch_clip   — queue clip M on track N
 *   launch_scene     — queue clip M on all tracks
 *   tN_route         — "schwung" or "move"
 *   tN_<pfx_key>     — play effects (same as Phase 3)
 *
 * GLIBC SAFE: no C23 calls, no complex static initializers,
 * inline my_atoi() in place of atoi().
 */

#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <time.h>
#include <fcntl.h>
#include <unistd.h>
#include <dirent.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <pthread.h>
#include <stddef.h>
#include <dlfcn.h>

#include "host/plugin_api_v1.h"
#define MOVE_INFO_NO_READER
#include "host/move_info.h"

/* ------------------------------------------------------------------ */
/* Build constants                                                      */
/* ------------------------------------------------------------------ */

/* Basename prefix for every file this module owns under set_state/. Overridable
 * at build time (-DSEQ8_STATE_PREFIX=\"seq8sm\") so a SECOND davebox can be
 * installed alongside the daily driver without sharing its session data. The
 * state files are keyed by set UUID alone — nothing in the path carries the
 * module id — so two installs would otherwise read and write the same
 * seq8-state.json. JS mirrors this via esbuild --define (see bundle_ui.sh);
 * the two MUST agree or the DSP and the sidecar land in different files. */
#ifndef SEQ8_STATE_PREFIX
#define SEQ8_STATE_PREFIX "seq8"
#endif

/* The state file's format: 37 = Audio and Slicer tracks. 36 still loads. Its
 * own guard: SEQ8_STATE_PREFIX is passed in by build_sound.sh, which would
 * otherwise skip this define. */
#ifndef SEQ8_STATE_V
#define SEQ8_STATE_V 37
#endif
/* A project WITH A SONG is written as v38; one without stays v37, byte for byte. */
#define SEQ8_STATE_V_SONG 38

/* This build's module id — the directory name it installs under, which the
 * schwung-manager also uses to locate web_ui.html for the remote UI (see the
 * "module_id" probe in get_param). SA is `davebox-sound`, Legacy `davebox`, a
 * test build its own again; the default is Legacy's, the one build that does
 * not inject it. Mirrors SEQ8_STATE_PREFIX: set in build_sound.sh for BOTH
 * halves, and the JS half gets the matching esbuild --define. */
#ifndef DAVEBOX_MODULE_ID
#define DAVEBOX_MODULE_ID "davebox"
#endif

/* Base directories, overridable at compile time.
 *
 * These exist as macros so the native test harness can point them at a temp
 * tree. That matters for exactly one caller: the orphan prune DELETES a set's
 * patterns, UI state and snapshots, and a guard that cannot actually exercise
 * the deletion is not much of a guard. Defaults are the real device paths, so
 * nothing changes on device.
 *
 * ⚠ SEQ8_SET_PAGES_DIR_* are GONE (2026-08-12). They pointed at the set-pages
 * stash — a set parked on an inactive page was absent from Sets/ while being
 * perfectly alive — but the 8-page stash itself died in P3 of the
 * re-architecture (src/host/shadow_set_pages.c, src/host/shadow_constants.h:
 * set_pages_enabled is RESERVED). Nothing writes a stash any more, so the
 * defensive walk was guarding a feature that does not exist. */
#ifndef SEQ8_SETS_DIR
#define SEQ8_SETS_DIR           "/data/UserData/UserLibrary/Sets"
#endif

/* ⭑⭑ Per-project state lives INSIDE the project's own set dir, in a reserved
 * subfolder beside Move's inner <Name>/ dir (Phase B of the state-co-location
 * plan, 2026-08-12):
 *
 *     Sets/<uuid>/<state dir>/seq8sa-state.json   (dAVEBOx or dAVEBOx~<n>)
 *
 * NOT in a tree parallel to the projects. The parallel-tree model (the stock
 * host's shared set_state/, keyed by uuid) needed a liveness test, an orphan
 * prune, a two-root delete and a name index just to keep the two in step — and
 * every one of those had a real bug on hardware. Inside the set dir, the state
 * travels with the project because it IS in the project: delete/copy/rename of
 * the set dir take it along, and an orphan cannot exist.
 *
 * ⚠⚠ The subfolder's NAME is not fixed (set-folder order fix, 2026-09-14):
 * `dAVEBOx` or `dAVEBOx~<n>`, whichever lists AFTER Move's song folder, because
 * Move opens the first subfolder it lists as the song. dbx_state_subdir.h holds
 * the rule — a byte-identical copy of src/host/'s, pinned by check-config.sh
 * with the shell copy (standalone/scripts/state_subdir.py). Never spell the
 * name here: a plain mkdir of `dAVEBOx` is the bug.
 *
 * ⚠ In-session, Sets/ is the standalone library via the bind mount, so this
 * path is only ever a dAVEBOx project's dir. The root stays overridable for
 * the test harness (real deletes need a real temp tree to be exercised in). */
#include "dbx_state_subdir.h"
#include "dbx_project_path.h"
#ifndef SEQ8_SET_STATE_ROOT
#define SEQ8_SET_STATE_ROOT     SEQ8_SETS_DIR
#endif

/* ⭑ THIS BUILD'S OWN TREE, and nothing of ours lives outside it. The install
 * dir is the one declared in standalone/config.sh (DBX_DIR); check-config.sh
 * pins this literal against it, as it does the JS half's copies. The DSP cannot
 * source that file — its Docker build sees only davebox/ — so the constant is
 * carried and pinned rather than discovered.
 *
 * ⚠ The log used to be written into the STOCK install, which we do not own and
 * must never write to; it was the last dAVEBOx file left there. Anything new
 * belongs here. */
#ifndef SEQ8_DBX_DIR
#define SEQ8_DBX_DIR            "/data/UserData/daveboxSA"
#endif

#ifndef SEQ8_LOG_PATH
#define SEQ8_LOG_PATH           SEQ8_DBX_DIR "/" SEQ8_STATE_PREFIX ".log"
#endif

/* Where a save with NO identity is PARKED rather than dropped or guessed at.
 * See seq8_save_state: this should be unreachable, and exists because a parked
 * file can still be recovered while a refused save is gone for good. Never
 * auto-adopted — nothing in the DSP or JS ever reads this directory back. */
#ifndef SEQ8_QUARANTINE_DIR
#define SEQ8_QUARANTINE_DIR     SEQ8_DBX_DIR "/quarantine"
#endif

/* Chunk size for the chunked state readback. Must leave room for the caller's
 * NUL inside the shadow parameter transport (SHADOW_PARAM_VALUE_LEN, 128 KB
 * since the v1.3.0 port of upstream #444; it was 64 KB when this was written);
 * kept well under it so a smaller caller buffer is the binding limit instead
 * and the protocol does not depend on the transport's exact size. */
#define SEQ8_STATE_CHUNK_MAX 32768u

/* ⛔ THERE IS NO FALLBACK STATE FILE. One lived here and WAS the bug: it made
 * "no project" a legal save destination, so a session that never resolved an
 * identity ran happily against an install-wide file (in the stock tree, no
 * less) and the project's own state was never touched once. An
 * instance with no identity now has NO path at all — saving parks (see
 * seq8_save_state) and loading is refused. Do not reintroduce a default. */

/* Sets/<uuid>/<state dir>/<prefix>-state.json. create = 0 resolves an existing
 * state dir (or names the default, making nothing); create = 1 runs the
 * chooser when none exists yet — every SAVE passes 1, so the first save of a
 * project never makes a `dAVEBOx/` that lists before the song. Directory I/O:
 * never from the audio thread. */
static void seq8_set_state_path(char *out, size_t sz, const char *uuid, int create) {
    char uuid_dir[192];
    char sub[DBX_STATE_NAME_MAX];
    dbx_project_dir(SEQ8_SET_STATE_ROOT, uuid, uuid_dir, sizeof(uuid_dir));
    dbx_state_subdir_resolve(uuid_dir, create, sub, sizeof(sub));
    snprintf(out, sz, "%s/%s/" SEQ8_STATE_PREFIX "-state.json", uuid_dir, sub);
}
#define SEQ8_SNAP_PREFIX        SEQ8_STATE_PREFIX "-snap-"

/* ⛔ THE DSP NO LONGER RESOLVES ITS OWN IDENTITY. It used to read the session
 * marker (fresh_session) and active_set.txt at create_instance and decide for
 * itself which project it was in — a second, independent answer to a question
 * the host now answers once, typed, for everyone. It always starts awaiting a
 * selection with no path; JS issues the `state_load` on a CONFIRMED identity
 * and that is the only thing that makes a project live. The marker file itself
 * still exists and is still the launcher's word to the JS half — it is only the
 * DSP's reading of it that is gone. */

#define NUM_TRACKS          8
#define NUM_CLIPS           16
/* Past the Session rows: index 16 is the Slicer's slot in au_store (AU_SLC),
 * then one hidden row per possible unique song section. A hidden row is the
 * same index on every track, is never shown on the grid, and takes part only
 * while a section owns it (song_hid_mask). NUM_CLIPS keeps meaning "Session
 * rows": scene launch, row copy / clear and export stay at 16. */
#define CLIP_HID0           17
#define CLIP_SLOTS          (CLIP_HID0 + 64)
/* The largest project blob, in bytes (state_buf, and the offline render's). */
#define SEQ8_STATE_MAX      (1u << 22)

/* A clip index that names a clip: a Session row or a hidden row. */
static inline int clip_idx_ok(int c) { return c >= 0 && c < CLIP_SLOTS && c != NUM_CLIPS; }
/* Is c a Session row, or a hidden row in mask? */
static inline int clip_row_live(int c, uint64_t mask) {
    if (c >= 0 && c < NUM_CLIPS) return 1;
    return c >= CLIP_HID0 && c < CLIP_SLOTS && ((mask >> (c - CLIP_HID0)) & 1u);
}
static inline int clip_next(int c, uint64_t mask) {
    for (c++; c < CLIP_SLOTS; c++) if (clip_row_live(c, mask)) return c;
    return -1;
}
/* The same, with the Slicer's column: every au_store slot in use. */
static inline int au_slot_next(int c, uint64_t mask) {
    for (c++; c < CLIP_SLOTS; c++) if (c == NUM_CLIPS || clip_row_live(c, mask)) return c;
    return -1;
}
/* Every clip of a track that holds data: the Session rows + the owned hidden ones. */
#define FOR_CLIPS_IN(c, mask)    for ((c) = clip_next(-1, (mask)); (c) >= 0; (c) = clip_next((c), (mask)))
#define FOR_AU_SLOTS_IN(c, mask) for ((c) = au_slot_next(-1, (mask)); (c) >= 0; (c) = au_slot_next((c), (mask)))
#define FOR_LIVE_CLIPS(inst, c)  FOR_CLIPS_IN(c, song_hid_mask(&(inst)->song))
#define FOR_AU_SLOTS(inst, c)    FOR_AU_SLOTS_IN(c, song_hid_mask(&(inst)->song))

/* MIDI routing: where track output is delivered */
#define ROUTE_SCHWUNG  0   /* host->midi_send_internal_slot → addressed chain slot */
#define ROUTE_MOVE     1   /* host->midi_inject_to_move → Move native tracks */
#define ROUTE_EXTERNAL 2   /* USB-A out: host->midi_send_external → shim audio-thread SPSC ring */
#define ROUTE_NONE     3   /* no instrument (Josh, 2026-09-05): the pattern plays, nothing is emitted;
                            * the track's chain slot is PARKED, not destroyed (TRACK_OWNS_ITS_INSTRUMENT
                            * decision 1) — midi_dest_resolve drops every event before any route sees it */

/* THE LEAD. Move plays what is injected into it LEAD_BLOCKS blocks after a
 * Schwung slot plays the same note (measured on the device, 2026-11-01: one
 * block because the shim drains the inject ring before the render that made
 * the note, about two inside Move; load adds more, never less). So the
 * sequencer's output for Move goes out at once and everything else it sends
 * is held LEAD_BLOCKS blocks (lead_hold): both sound together. Whole blocks,
 * because no MIDI send takes a frame offset. Live playing is never held, and
 * nothing is while following Move's clock (its ticks cannot be led). */
#define LEAD_BLOCKS 3
#define AR_RING 4096   /* frames the recorder holds the base back (seq8_audio_rec.c): > latency + a block */
#define LEAD_FRAMES (LEAD_BLOCKS * MOVE_FRAMES_PER_BLOCK)   /* an Audio track's sequenced sound, delayed as much */
#define LEAD_RING   1024           /* a power of two */
#define LEAD_PA_RING 64            /* held chain-parameter writes (a power of two) */
#define LEAD_MELODIC 0
#define LEAD_DRUM    1
#define LEAD_PARAM   2             /* a set_slot_param: its words in lead_pa[aux] */
#define LEAD_CLOCK   3             /* a realtime byte (st): track 0 = to the slots, 1 = to USB-A */
#define LEAD_POST    4             /* a note INTO a track's POST module (post_raw_send) */
typedef struct {
    uint32_t due;                  /* block_count it goes out in */
    uint8_t  kind;                 /* LEAD_MELODIC / LEAD_DRUM / LEAD_PARAM / LEAD_CLOCK / LEAD_POST */
    uint8_t  track, lane;          /* whose play-effects send it (drum: the lane's) */
    uint8_t  st, d1, d2;
    uint16_t aux;                  /* LEAD_PARAM: its lead_pa slot */
} lead_ev_t;
typedef struct {
    uint8_t  slot;
    uint16_t target, val;          /* the automation target and value (for the fallback) */
    char     key[64];              /* PA_TARGET_LEN */
    char     value[32];
} lead_pa_t;

/* Pad input modes */
#define PAD_MODE_MELODIC_SCALE  0   /* isomorphic 4ths diatonic layout */
#define PAD_MODE_DRUM           1   /* 32-lane drum sequencer */
#define PAD_MODE_CONDUCT        2   /* Conductor: drives transposition, emits no MIDI */
#define PAD_MODE_AUDIO          3   /* Audio: each clip plays its own sample, locked
                                     * to the clip's playhead (seq8_audio.c) */
#define PAD_MODE_SLICER         4   /* Slicer: ONE sample and its chops for the whole
                                     * track (au_store[t][AU_SLC]); a note's pitch is a
                                     * CHOP (AU_NOTE_BASE + chop), never a pitch to
                                     * transform — see pad_mode_pitched() */
#define PAD_MODE_MAX            PAD_MODE_SLICER
/* A track whose clips play samples (Audio or Slicer): no MIDI, its sound goes
 * to its own chain slot. */
static inline int pad_mode_sampled(uint8_t pm) {
    return pm == PAD_MODE_AUDIO || pm == PAD_MODE_SLICER;
}
/* Does this mode's pitch mean a pitch? Every transform that moves a note
 * (transpose, NOTE FX octave/offset/random, HARMONY, DELAY pitch, Key/Scale
 * commit, perf pitch mods) asks this, not `!= PAD_MODE_DRUM`: on an Audio
 * track a moved pitch is a different slice. */
static inline int pad_mode_pitched(uint8_t pm) {
    return pm == PAD_MODE_MELODIC_SCALE || pm == PAD_MODE_CONDUCT;
}

/* Chain slots the host renders, which a ROUTE_SCHWUNG track addresses by index
 * (tN_slot). Must match the host's SHADOW_CHAIN_INSTANCES and the module's
 * CHAIN_SLOTS in ui/ui_engine.mjs — pinned by
 * tests/host/test_slot_count_is_single_sourced.sh.
 * ⚠ Not to be confused with Move's four native tracks: `t < 4` in the route
 * defaults below is that other four, and must NOT move with this one. */
#define SEQ8_CHAIN_SLOTS    8
/* The slot count sets SAVED BEFORE slot addressing existed were written under.
 * Frozen forever: it is not a capacity, it is the divisor those files' implicit
 * slot was computed with, and re-deriving them against a wider count would move
 * their tracks onto slots that are empty in those sets. See seq8_state.c. */
#define SEQ8_LEGACY_CHAIN_SLOTS 4

/* Drum mode */
#define DRUM_LANES          32
#define PAD_CHORD_MAX       6   /* notes on one Chord-layout pad */
/* Baseline MIDI note for lane 0 — standard Ableton Drum Rack layout.
 * Lane L plays note (DRUM_BASE_NOTE + L). Verify against live device before shipping. */
#define DRUM_BASE_NOTE      36

/* Scale-aware play effects: interval tables matching JS SCALE_INTERVALS order */
static const uint8_t SCALE_IVLS[14][8] = {
    {0, 2, 4, 5, 7, 9,11, 0},  /* 0  Major           */
    {0, 2, 3, 5, 7, 8,10, 0},  /* 1  Minor           */
    {0, 2, 3, 5, 7, 9,10, 0},  /* 2  Dorian          */
    {0, 1, 3, 5, 7, 8,10, 0},  /* 3  Phrygian        */
    {0, 2, 4, 6, 7, 9,11, 0},  /* 4  Lydian          */
    {0, 2, 4, 5, 7, 9,10, 0},  /* 5  Mixolydian      */
    {0, 1, 3, 5, 6, 8,10, 0},  /* 6  Locrian         */
    {0, 2, 3, 5, 7, 8,11, 0},  /* 7  Harmonic Minor  */
    {0, 2, 3, 5, 7, 9,11, 0},  /* 8  Melodic Minor   */
    {0, 2, 4, 7, 9, 0, 0, 0},  /* 9  Pent Major      */
    {0, 3, 5, 7,10, 0, 0, 0},  /* 10 Pent Minor      */
    {0, 3, 5, 6, 7,10, 0, 0},  /* 11 Blues           */
    {0, 2, 4, 6, 8,10, 0, 0},  /* 12 Whole Tone      */
    {0, 2, 3, 5, 6, 8, 9,11},  /* 13 Diminished      */
};
static const uint8_t SCALE_SIZES[14] = {7,7,7,7,7,7,7,7,7,5,5,6,6,8};

/* Sequencer engine */
#define BPM_DEFAULT         140
#define PPQN                96
#define TICKS_PER_STEP      24

/* ---- Clock-follow sync (Tier-1) constants ----------------------------------
 * Sample-domain thresholds assume Move's 44100 Hz / 128-frame blocks. */
#define MOVE_PLAY_CC              85      /* Move's Play button (CC), toggles transport */
#define CLKFOLLOW_STALE_SAMPLES   33075   /* 750 ms — mirrors host CLOCK_TICK_STALE_MS */
#define MOVE_PLAY_RELEASE_SAMPLES 2205   /* ~50 ms press→release gap (matches song-mode inject) */
#define FOLLOW_START_TIMEOUT_SAMPLES 66150 /* 1.5 s wait for Move's clock after a start inject */
#define GATE_TICKS          12
static const uint16_t TPS_VALUES[6] = {12, 24, 48, 96, 192, 384};
#define SEQ_STEPS           256   /* max steps per clip (array size) */
#define SEQ_STEPS_DEFAULT   16    /* default clip length on init     */
#define SEQ_NOTE            60
#define SEQ_VEL             100

/* Play effects (ported from NoteTwist) */
#define MAX_PFX_EVENTS      256
#define MAX_GEN_NOTES       6
#define MAX_REPEATS         16
#define NUM_CLOCK_VALUES       17
#define DEFAULT_DELAY_TIME_IDX      10   /* 1/8D = 360 clocks at 480 PPQN */
#define DEFAULT_DRUM_DELAY_TIME_IDX  5   /* 1/16 */
#define MAX_DELAY_SAMPLES   (30ULL * 44100)

/* 1 SEQ8 tick = 480/96 = 5 clocks at 480 PPQN (NoteTwist's resolution) */
#define TICKS_TO_480PPQN    5

/* CLOCK_VALUES: delay intervals in 480 PPQN clocks.
 * Indices: 0=1/64 1=1/64D 2=1/32 3=1/16T 4=1/32D 5=1/16 6=1/8T 7=1/16D
 *          8=1/8  9=1/4T 10=1/8D 11=1/4 12=1/4D 13=1/2 14=1/2D 15=1/1 16=1/1D */
static const int CLOCK_VALUES[NUM_CLOCK_VALUES] = {
    30, 45, 60, 80, 90, 120, 160, 180, 240, 320, 360, 480, 720, 960, 1440, 1920, 2880
};

/* GATE_FIXED_TICKS: fixed gate durations in 96 PPQN ticks.
 * Index = fb_gate_time - 1 (value 1..10): 0=1/64 1=1/32 2=1/16T 3=1/16 4=1/8T
 *         5=1/8 6=1/4T 7=1/4 8=1/2 9=1bar */
#define NUM_GATE_FIXED 10
static const int GATE_FIXED_TICKS[NUM_GATE_FIXED] = {
    6, 12, 16, 24, 32, 48, 64, 96, 192, 384
};

/* QUANT_STEPS: launch quantization in steps. 0=Now(1), 1=1/16(1), 2=1/8(2), 3=1/4(4), 4=1/2(8), 5=1-bar(16) */
static const uint32_t QUANT_STEPS[6] = {1, 1, 2, 4, 8, 16};


/* ------------------------------------------------------------------ */
/* Play effects structs (direct port from NoteTwist)                   */
/* ------------------------------------------------------------------ */

/* ------------------------------------------------------------------ */
/* Groove: the one global timing feel. Two built-in swings and a table. */
/* ------------------------------------------------------------------ */

#define GROOVE_OFF        0
#define GROOVE_SWING_16   1   /* every other 1/16 late */
#define GROOVE_SWING_8    2   /* every other 1/8 late */
#define GROOVE_TABLE      3   /* per-slot offsets */
#define GROOVE_MAX_SLOTS  128
#define GROOVE_FINE       16  /* table offsets are in 1/16ths of a tick */

typedef struct {
    uint8_t  kind;                     /* GROOVE_* */
    uint8_t  amt;                      /* 0-100. Swings: 50%-75% of the pair (0=straight) */
    uint8_t  timing;                   /* 0-100: how much of the timing is applied (default 100) */
    uint8_t  quantize;                 /* 0-100 */
    uint8_t  random;                   /* 0-100 */
    uint8_t  velocity;                 /* 0-100 */
    uint8_t  base;                     /* table: slot length in ticks */
    uint8_t  n_slots;                  /* table: slots before it repeats */
    int16_t  off[GROOVE_MAX_SLOTS];    /* table: offset per slot, fine ticks; <0 = early */
    uint8_t  vel[GROOVE_MAX_SLOTS];    /* table: velocity per slot; 0 = leave alone */
    char     name[24];
} groove_t;

static inline int groove_has_table(const groove_t *g) { return g->base > 0 && g->n_slots > 0; }

/* A table as text — "base n o0 v0 o1 v1 ..." — the one form it travels in:
 * saved in the project and read back for the UI. Returns the length written. */
static int groove_table_print(const groove_t *g, char *out, int cap) {
    int pos = snprintf(out, (size_t)cap, "%d %d", (int)g->base, (int)g->n_slots);
    for (int i = 0; i < (int)g->n_slots && pos < cap - 12; i++)
        pos += snprintf(out + pos, (size_t)(cap - pos), " %d %d", (int)g->off[i], (int)g->vel[i]);
    return pos < cap ? pos : cap - 1;
}

/* ...and back. Reads up to the first character that is not part of a number
 * list. Returns 1 when a whole, sane table was read. */
static int groove_table_parse(groove_t *g, const char *p) {
    long v[2 + 2 * GROOVE_MAX_SLOTS];
    int n = 0;
    while (n < (int)(sizeof(v) / sizeof(v[0]))) {
        while (*p == ' ') p++;
        if (!(*p == '-' || (*p >= '0' && *p <= '9'))) break;
        int neg = (*p == '-'); if (neg) p++;
        long x = 0;
        if (!(*p >= '0' && *p <= '9')) return 0;
        while (*p >= '0' && *p <= '9') { x = x * 10 + (*p - '0'); if (x > 100000) return 0; p++; }
        v[n++] = neg ? -x : x;
    }
    if (n < 4 || v[0] < 1 || v[0] > 255 || v[1] < 1 || v[1] > GROOVE_MAX_SLOTS) return 0;
    if (n != 2 + 2 * (int)v[1]) return 0;
    g->base = (uint8_t)v[0]; g->n_slots = (uint8_t)v[1];
    for (int i = 0; i < (int)v[1]; i++) {
        long o = v[2 + 2 * i], ve = v[3 + 2 * i];
        g->off[i] = (int16_t)(o > 32767 ? 32767 : o < -32767 ? -32767 : o);
        g->vel[i] = (uint8_t)(ve < 0 ? 0 : ve > 127 ? 127 : ve);
    }
    return 1;
}

/* A groove's name: letters, digits, space and - _ . only — it is written
 * between quotes in the project file. */
static void groove_set_name(groove_t *g, const char *s) {
    size_t k = 0;
    while (*s == ' ') s++;
    for (; *s && k + 1 < sizeof(g->name); s++) {
        char c = *s;
        int ok = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9')
                 || c == ' ' || c == '-' || c == '_' || c == '.' || c == '/';
        g->name[k++] = ok ? c : '_';
    }
    g->name[k] = '\0';
}

/* A project starts with a groove chosen and nothing applied: straight. */
static inline void groove_reset(groove_t *g) {
    memset(g, 0, sizeof(*g));
    g->kind   = GROOVE_SWING_16;
    g->timing = 100;
}

static inline int groove_is_swing(const groove_t *g) {
    return g->kind == GROOVE_SWING_16 || g->kind == GROOVE_SWING_8;
}

/* Amount actually applied to timing. Exactly `amt` while timing is 100. */
static inline uint32_t groove_eff_amt(const groove_t *g) {
    return (uint32_t)g->amt * (uint32_t)g->timing / 100u;
}

/* How often the per-slot delay is re-derived, in ticks. */
static inline uint32_t groove_slot_ticks(const groove_t *g) {
    return (g->kind == GROOVE_TABLE && g->base > 0) ? (uint32_t)g->base : 24u;
}

/* Swings: whole ticks an offbeat step is late. INTEGER truncation is the
 * behaviour — it is what every existing project's swing sounds like. */
static inline uint32_t groove_swing_off_ticks(const groove_t *g) {
    uint32_t pair_ticks = (g->kind == GROOVE_SWING_16) ? 24u * 2 : 24u * 4;
    return groove_eff_amt(g) * pair_ticks / 400;
}

static inline int groove_swing_offbeat(const groove_t *g, uint64_t step) {
    return (g->kind == GROOVE_SWING_16) ? (int)(step % 2 == 1)
                                        : (int)((step / 2) % 2 == 1);
}

/* Table: the offset of the slot holding `tick`, in fine ticks: + late,
 * - early. Scaled by the amount. Never more than half a slot early (the
 * lookahead is that long) and never a whole slot late: a hard swing puts its
 * off-beat note past the half-way mark, and a slot that reached the next
 * line would play after the note that belongs there. */
static inline int32_t groove_slot_off(const groove_t *g, uint64_t tick) {
    if (g->kind != GROOVE_TABLE || g->base == 0 || g->n_slots == 0) return 0;
    int32_t off = (int32_t)g->off[(tick / g->base) % g->n_slots];
    int32_t early = (int32_t)g->base * GROOVE_FINE / 2;
    /* two ticks short of the next line: its parked notes and its held lock
     * must be out before the next slot's tick writes its own */
    int32_t late  = g->base > 4 ? ((int32_t)g->base - 2) * GROOVE_FINE : early;
    off = off * (int32_t)groove_eff_amt(g) / 100;
    return off > late ? late : off < -early ? -early : off;
}

/* Table: Random's reach, in fine ticks. A sequenced note lands anywhere from
 * this much before its grooved position to this much after: half a slot each
 * way at Random 100 and full amount. */
static inline uint32_t groove_rand_fine(const groove_t *g) {
    if (g->kind != GROOVE_TABLE || g->random == 0) return 0;
    return (uint32_t)g->base * GROOVE_FINE / 2 * (uint32_t)g->random / 100u
           * (uint32_t)g->amt / 100u;
}

/* How late (fine ticks) the slot holding `tick` is, for everything that is
 * only ever played late: arps, repeats, echoes, the looper. */
static inline uint32_t groove_table_late_fine(const groove_t *g, uint64_t tick) {
    int32_t off = groove_slot_off(g, tick);
    /* Never more than HALF a slot for these: their note-ons and note-offs are
     * each delayed by the slot they land in, so a note-on held nearly a whole
     * slot could come out after its own note-off from the next, on-time slot.
     * A sequenced note carries its delay to its note-off and may take the full
     * offset (groove_table_seq_late_fine). */
    int32_t half = (int32_t)g->base * GROOVE_FINE / 2;
    if (off > half) off = half;
    return off > 0 ? (uint32_t)off : 0;
}

/* The most a slot can be played ahead of its tick, in ticks (the per-tick
 * lookahead is this long). */
#define GROOVE_MAX_EARLY_TICKS 48

/* For a SEQUENCED note: the earliest it can sound, as fine ticks before its
 * tick — the slot's own earliness plus Random's reach. 0 when even the
 * earliest is on or after the tick. */
static inline uint32_t groove_table_early_fine(const groove_t *g, uint64_t tick) {
    int32_t e = (int32_t)groove_rand_fine(g) - groove_slot_off(g, tick);
    if (e <= 0) return 0;
    if (e > GROOVE_MAX_EARLY_TICKS * GROOVE_FINE) e = GROOVE_MAX_EARLY_TICKS * GROOVE_FINE;
    return (uint32_t)e;
}

/* ...and when that earliest is after the tick: how long after. */
static inline uint32_t groove_table_seq_late_fine(const groove_t *g, uint64_t tick) {
    int32_t l = groove_slot_off(g, tick) - (int32_t)groove_rand_fine(g);
    return l > 0 ? (uint32_t)l : 0;
}

/* One slot that is due NOW although its tick is `k` ticks away: sequenced
 * notes on that tick fire this tick, parked `delay` samples. */
typedef struct { uint8_t k; uint64_t delay; } groove_early_t;
#define GROOVE_EARLY_PASSES 2   /* a half-slot lookahead spans two slots at most */
#define GROOVE_TOK_MAX      48

#define PFX_EV_KEEP         0x02  /* a table groove's own note-off, timed from its note-on: a later note-on's echo flush may bring it forward, never push it back */
#define PFX_EV_BYPASS_SWING 0x01  /* event already swing-deferred; route directly, skip pfx_send */
#define PFX_EV_ECHO         0x04  /* a DELAY echo: on an Audio track its velocity is its volume */
#define PFX_EV_HELD         0x10  /* a note-off moved past its note's swung note-on (its length kept): a next note of the pitch brings it forward; a Retrig flush keeps it. Not BYPASS: it fires through pfx_send, so Live Merge, the looper and SEQ ARP see it */
#define PFX_EV_OWN          0x20  /* a note's own queued note-off (not an echo's): a next note of the pitch may bring it forward */
#define PFX_EV_WAITS        0x08  /* an echo's on whose off waits for its note's end: the one a full queue may drop then */
#define PFX_EV_PRE          0x40  /* the song's recorder (seq8_record.c): queued by what sounded before the span it records */
#define PFX_EV_ARP          0x80  /* SEQ ARP's own output, parked, or a written-in copy's own note's off handed to the queue (song_tail_out): it fires as the arp's (arp_emitting) — never counted as gone past the arp (arp_past), never taken by it */

typedef struct {
    uint64_t fire_at;
    uint8_t  msg[3];
    uint8_t  flags;
    uint16_t rec_off;              /* the song's recorder: what a note-off ends (seq8_record.c) */
} pfx_event_t;

typedef struct {
    uint8_t  active;
    uint8_t  channel;
    uint64_t on_time;
    uint64_t on_delay;          /* table groove: how long the note-on was parked; its note-off waits the same */
    uint64_t on_park_at;        /* when its note-on, held back by swing or a groove slot, sounds (0 = not held): its note-off never goes before it */
    uint64_t gate_override_smp; /* sequenced note: Len-aware gate in samples; 0 = use pfx_gate_smp() */
    uint8_t  orig_velocity;
    uint8_t  gen_notes[MAX_GEN_NOTES];
    int      gen_count;
    /* The Conductor shift this note was pitched with (sounding flag + both
     * offsets), so a "Now" retrigger leaves alone a note already at the
     * current shift — one born this tick (see conductor_apply_now_retrigger). */
    int16_t  cond_deg;
    int16_t  cond_semi;
    uint8_t  cond_snd;
    /* The key it was struck by, 0x100 | key: a live note's own pitch before
     * NOTE FX, or a written-in copy's note's (the key of the clip note it was
     * baked from, its pad: playback strikes it on that key, seq8_render.c);
     * 0 not known — a baked copy's note without one (Track View added it),
     * keyed on what it sounds. Across a song section's edge a carried note
     * ends when its key strikes again (song_carry_end_pitch), as live; one
     * not known, when the new note sounds its pitch (song_carry_end_out). */
    uint16_t skey;
    uint8_t  pre;                      /* the recorder: struck before the span it records (seq8_record.c) */
    double   spc;
    int      stored_repeat_count;
    struct {
        uint64_t cumul_delay;
        int8_t   pitch_offset;
        uint8_t  velocity;
        double   gate_factor;
        /* as the echo was queued at the strike, for its off at the note's
         * end: its (swung) fire time, the pitches it went out on (a Conductor
         * "Now" retrigger rewrites gen_notes meanwhile) and which of them
         * wait for that end (bit j: off at the note's end, not queued with
         * the on — every default-Gate echo, and the fixed-Gate ones in
         * pfx_echo_waits) */
        uint64_t fire_at;
        uint8_t  qpitch[MAX_GEN_NOTES];
        uint8_t  qn;
        uint8_t  waits;
    } reps[MAX_REPEATS];
} pfx_active_t;

/* SEQ ARP runtime engine state (per-track). Sits between NOTE FX and HARMZ in
 * the chain: when on=1, pfx_note_on funnels orig_note into held_pitch[] and the
 * render-tick-driven arp emits one note at a time, which is then passed through
 * NOTE FX + HARMZ + DELAY just like a normal sequenced note.
 *
 * Sole emit path while on=1: arp owns active_notes[primary] keying. */
#define ARP_MAX_HELD     32   /* pitches held at once; a note offered past this is dropped */
#define ARP_MAX_OCTAVES  4
/* The note pool's cap: arp_build_pool trims the octave count to fit (16
 * notes x 5 copies would be 80; 32 notes play no octave copies above +1).
 * Kept at 64: Random Other marks used positions in a 64-bit mask, and the
 * pool is rebuilt and sorted on every step (measured on the Move: ~2 us at
 * 64, ~75 us at 512). Every held note must fit with no copies. */
#define ARP_MAX_CYCLE    64
_Static_assert(ARP_MAX_HELD <= ARP_MAX_CYCLE, "every held note fits the arp's pool");
#define ARP_RATE_DEFAULT 1                                /* 1/16 */

/* SEQ ARP rate index → master 96-PPQN ticks per arp step.
 * 0=1/32, 1=1/16, 2=1/16t, 3=1/8, 4=1/8t, 5=1/4, 6=1/4t, 7=1/2, 8=1/2t, 9=1-bar. */
static const uint16_t ARP_RATE_TICKS[10] = { 12, 24, 16, 48, 32, 96, 64, 192, 128, 384 };

/* Drum Repeat rate pad index → ticks per repeat step (96 PPQN).
 * Pad 0-3 (bottom row): 1/32 1/16 1/8 1/4
 * Pad 4-7 (row 2):      1/32T 1/16T 1/8T 1/4T */
static const uint16_t DRUM_REPEAT_RATE_TICKS[8] = { 12, 24, 48, 96, 8, 16, 32, 64 };

/* Per-track drum input quantize snap intervals (96 PPQN).
 * Index 0=Off, 1=1/64, 2=1/32, 3=1/16, 4=1/16T, 5=1/8, 6=1/8T, 7=1/4, 8=1/4T */
static const uint8_t DRUM_INQ_TICKS[9] = { 0, 6, 12, 24, 16, 48, 32, 96, 64 };

#include "seq8_param_auto.h"
#include "seq8_song.h"
#include "seq8_remix.h"
#include "seq8_audio.h"

/* Per-clip pad-pressure (aftertouch) automation. Interpolated breakpoints like
 * per-clip breakpoints, keyed by pitch (poly) rather than by fixed knob:
 * pitch[lane] = 0..127 poly note, 255 = channel-wide, 254 = free slot.
 * 1/32-snapped on record, linear-interpolated + hold on playback. */
#define AT_MAX_LANES   12     /* max distinct AT pitches per clip (poly) */
#define AT_MAX_POINTS  512    /* breakpoints per lane (1/32-snapped → 16 bars) */
#define AT_LANE_FREE   254
#define AT_LANE_CHAN   255
#define AT_RING        16     /* power of two */
#define AT_SPARE_TARGET 8     /* one spare per track, ready before it is needed */
typedef struct {
    uint8_t  pitch[AT_MAX_LANES];
    uint16_t count[AT_MAX_LANES];
    uint32_t ticks[AT_MAX_LANES][AT_MAX_POINTS];   /* clip ticks: a long region passes 65,535 */
    uint8_t  vals [AT_MAX_LANES][AT_MAX_POINTS];
    /* 0, or the ticks after which the pressure comes round (Unroll writes one
     * playback cycle of it): it plays at clip tick mod loop_len, and a
     * recording into it writes into the loop, as a lane with its own window. */
    uint32_t loop_len;
} at_auto_t;

/* Retrospective Capture (Move-style Capture MIDI): a rolling ring of live
 * input events (pad/ext notes + CC-bank knob turns) recorded while the track
 * is NOT armed. Commit turns the buffer into clip notes
 * (tN_capture_commit); the ring clears on transport edges, explicit clear
 * (tN_capture_clear), and commit. Transient — never serialized. Events carry
 * three time bases so commit can map them whether transport was running
 * (abs_tick / ctick) or stopped (frame, against the free-running rui_frames
 * device clock, later scaled by the estimated tempo). */
#define CAP_MAX_EVENTS  2048
#define CAP_REACH_BARS  8   /* how far back a Capture press reaches */
#define CAP_EV_NOTE_ON  0
#define CAP_EV_NOTE_OFF 1
#define CAP_EV_CC       2
typedef struct {
    uint64_t frame;     /* inst->rui_frames at event time (wall clock, stopped mode) */
    uint32_t abs_tick;  /* global master tick at event (playing mode) */
    uint32_t ctick;     /* tr->current_clip_tick at event (playing melodic, active clip) */
    uint8_t  type;      /* CAP_EV_* */
    uint8_t  track;
    uint8_t  a;         /* pitch (notes) / knob index 0-7 (CC) */
    uint8_t  b;         /* velocity (note-on) / CC value (CC) */
    uint32_t loop_pos;  /* where in the LOOPING clip it was played, CAP_NO_LOOP if none */
} cap_ev_t;
#define CAP_NO_LOOP 0xFFFFFFFFu

/* Frozen snapshot of a stopped-capture take, kept while the tempo selector is
 * open so re-tempo can re-derive the clip from the original wall-clock timing
 * (exact, no cumulative rounding) at any candidate BPM. */
typedef struct {
    uint64_t frame;
    uint8_t  type, a, b;
} cap_take_ev_t;
/* Forward decl: at_auto_reset is used in create_instance + seq8_load_state, both
 * defined above the helper bodies. */
static void at_auto_reset(at_auto_t *a);
static int at_auto_has_data(const at_auto_t *a);

typedef struct {
    /* Live params mirrored from clip_pfx_params_t via pfx_apply_params */
    uint8_t  style;        /* 0=Off (bypass), 1..9=Up/Dn/U-D/D-U/Cnv/Div/Ord/Rnd/RnO */
    uint8_t  rate_idx;     /* 0..9 (index into ARP_RATE_TICKS) */
    int8_t   octaves;      /* -4..-1 or +1..+4 (signed; 0 skipped). Negative = descend by 12 per oct.
                            * LIVE ARP on an Audio track: -15..+15, each repeat one chop (oct_step 1). */
    uint8_t  oct_step;     /* the jump per repeat: 0 = 12 (an octave); 1 on Audio (a chop) */
    uint16_t gate_pct;     /* 1..200 percent of rate */
    uint8_t  steps_mode;   /* 0=Off, 1=Mute, 2=Skip */
    uint8_t  retrigger;    /* 0/1 — reset cycle/step on new note + clip wrap */
    uint8_t  step_vel[8];  /* level 0..4 (0=off, 1..4=row 0..3) */
    int8_t   step_int[8];  /* per-step scale-degree offset -24..+24; default 0 */
    uint8_t  step_loop_len; /* 1..8, default 8 — step pattern loop length */
    uint32_t master_anchor; /* arp_master_tick at last retrigger; step_pos = ((master-anchor)/rate) % step_loop_len */

    /* Held input notes (insertion-ordered; index 0..held_count-1 valid) */
    uint8_t  held_pitch[ARP_MAX_HELD];
    uint8_t  held_vel[ARP_MAX_HELD];
    uint8_t  held_order[ARP_MAX_HELD];
    /* TARP only: 1 = pad still physically held; 0 = latched (pad released, kept
     * in buffer because latch is on). Used by the tarp_latch off handler to drop
     * latched entries while preserving still-held ones. Unused by SEQ ARP. */
    uint8_t  held_physical[ARP_MAX_HELD];
    /* How many sources hold each entry's pitch (two notes, or a note and a
     * harmony, can give the same pitch). SEQ ARP lets go with
     * arp_release_note, which drops the pitch only when the last one ends.
     * TARP removes outright (arp_remove_note). */
    uint8_t  held_refs[ARP_MAX_HELD];
    uint8_t  held_count;
    uint8_t  next_order;

    /* Cycle iteration */
    int16_t  cyc_pos;            /* index into ordered/expanded sequence */
    int8_t   ud_dir;             /* +1 / -1 for up_down / down_up */
    uint16_t cycle_step_count;   /* for vel_decay */
    uint64_t random_used;        /* bitmask of cycle indices used this round (Random Other) */

    /* Step pattern position */
    uint8_t  step_pos;           /* 0..7 */

    /* Clock — units: master 96-PPQN ticks */
    int32_t  ticks_until_next;
    uint8_t  pending_first_note;
    uint8_t  pending_retrigger;       /* set by arp_add_note + clip-wrap; consumed by arp_tick */

    /* Currently sounding emitted note */
    uint8_t  sounding_active;
    uint8_t  sounding_pitch;     /* primary pitch sent into NOTE FX */
    uint32_t gate_remaining;     /* in master ticks */
    /* Gate above 100 %: the previous note, still ringing after the next one
     * started (gate <= 200 % = at most one overlap). */
    uint8_t  tail_active;
    uint8_t  tail_pitch;
    uint32_t tail_remaining;     /* in master ticks */

    /* Monotonic counter of step-fire events. Incremented at the end of each
     * arp_fire_step / tarp_fire_step. JS polls per-track via tN_tarp_fc to
     * derive a blink phase synced to the arp's pulse (Loop button indicator
     * while TARP is latched). Wraps freely — only parity is consumed. */
    uint16_t fire_count;
} arp_engine_t;

typedef struct {
    /* Note FX (stages 1+3 from NoteTwist: octave + note page) */
    int octave_shift;       /* -4..+4 */
    int note_offset;        /* -24..+24 */
    int gate_time;          /* 0..400 percent */
    int velocity_offset;    /* -127..+127 */
    /* Input quantize: 100=fully quantized (tick_offset ignored), 0=raw */
    int quantize;           /* 0..100 */
    /* Harmonize (stage 2 from NoteTwist) */
    int octaver;            /* -4..+4, 0=off */
    int harmonize_1;        /* -24..+24, 0=off */
    int harmonize_2;        /* -24..+24, 0=off */
    int harmonize_3;        /* -24..+24, 0=off */
    /* MIDI Delay (stage 5 from NoteTwist) */
    int delay_time_idx;     /* 0..16, index into CLOCK_VALUES */
    int delay_level;        /* 0..127 */
    int repeat_times;       /* 0..16 */
    int fb_velocity;        /* -127..+127 */
    int fb_note;            /* -24..+24 */
    int fb_note_random;      /* 0..24, random pitch range in semitones */
    int fb_note_random_mode; /* 0=Uniform, 1=Gaussian, 2=Walk */
    int fb_gate_time;        /* 0..10: 0=Off, 1..10=fixed gate (1/64..1bar) */
    int fb_clock;            /* -100..+100 */
    int delay_retrig;        /* 0=tails overlap (legacy), 1=new note drops in-flight delay echoes */
    int note_random;         /* 0..24, random semitone offset applied after oct+offset */
    int note_random_mode;    /* 0=Uniform, 1=Gaussian, 2=Walk */
    int note_random_walk;    /* runtime walk accumulator (reset on clip switch) */
    /* SEQ ARP — last stage of the chain. NOTE FX → HARMZ → MIDI DLY emit
     * via pfx_send; when arp.on && !arp_emitting, pfx_send routes note-on/off
     * to the arp's held buffer instead of out. arp_fire_step emits raw via
     * pfx_send with arp_emitting=1 (no further chain processing). */
    arp_engine_t arp;
    uint8_t      arp_emitting;
    /* Per pitch, how many notes went out PAST the arp (sent while it was
     * off, sent straight from the queue, or a written-in copy's own) and have
     * not ended. Their note-off may arrive after the arp came on, and the arp
     * would swallow it — the note then hung until a reset or Stop (device,
     * 2026-10-16). pfx_send lets such an off through. A count, not a bit: one
     * of two such notes ending must not let the other's off be swallowed, nor
     * a note the arp did take have its off let through. */
    uint8_t      arp_past[128];
    uint8_t      seq_arp_sync;   /* 0=free, 1=sync to global rate boundary */
    /* Runtime */
    uint64_t    sample_counter;
    double      cached_bpm;
    uint32_t    rng;
    pfx_event_t  events[MAX_PFX_EVENTS];
    int          event_count;
    pfx_active_t active_notes[128];
    /* Routing */
    uint8_t      route;     /* ROUTE_SCHWUNG or ROUTE_MOVE */
    uint8_t      slot;      /* 0-based chain slot for ROUTE_SCHWUNG (slot-addressed dispatch) */
    /* 0 = this track plays its OWN instrument (route/slot above).
     * 1..NUM_TRACKS = it plays track (midi_to-1)'s instrument instead — the
     * `MIDI to Track N` selection, which is how one instrument is played by
     * several tracks now that a track owns its chain. Resolved at EMIT
     * (midi_dest_resolve), never copied here: one source of truth, so the
     * target's own instrument change is followed with nothing to keep in sync. */
    uint8_t      midi_to;
    /* Global MIDI Looper: 1 = this track's post-fx output is captured by the
     * looper and silenced during playback; 0 = bypass entirely. Default 1. */
    uint8_t      looper_on;
    /* This track's own say over the global groove's four amounts: -1 = follow
     * the global setting (the default), 0..100 = its own. Amount 0 is the old
     * "Groove Off": the track plays straight. */
    int8_t       g_amt, g_timing, g_velocity, g_random;
    /* Table groove: how long each pitch's last note-on was parked (+1; 0 =
     * none on record). Its note-off waits the same — see pfx_send. */
    uint32_t     on_park[128];
    uint8_t      track_idx;  /* 0..NUM_TRACKS-1; back-pointer for looper events */
    /* Output-pitch refcount: counts how many distinct chain sources (input pads
     * × HARMZ copies + delay echoes + arp emits) are currently sounding each
     * MIDI pitch on this track. pfx_emit gates wire-level note-on/off by this
     * so two pads producing overlapping output pitches via HARMZ don't envelope-
     * retrigger the synth, and a note-off from one pad doesn't silence a pitch
     * another still-held pad is legitimately sourcing. Runtime only — not
     * persisted; zeroed by pfx_reset and at the top of send_panic. */
    uint8_t      pitch_refcount[128];
} play_fx_t;

/* ------------------------------------------------------------------ */
/* Note-centric model (v10+)                                           */
/* ------------------------------------------------------------------ */

#define MAX_NOTES_PER_CLIP  512
#define PLAY_PENDING_MAX    64    /* notes a track ends at their gate (a full list makes room: pp_push) */
#define SONG_CARRY_MAX      PLAY_PENDING_MAX    /* as many as play_pending holds: one boundary always fits */

typedef struct {
    uint32_t tick;               /* absolute clip tick 0..clip_len*TPS-1 */
    uint16_t gate;               /* gate duration in ticks */
    uint8_t  pitch;              /* MIDI note 0..127 */
    uint8_t  vel;                /* velocity 0..127 */
    uint8_t  active;             /* 1=in use, 0=tombstoned */
    uint8_t  suppress_until_wrap; /* 1=skip playback until clip wraps (recording suppressor) */
    uint8_t  pad[2];
} note_t; /* 12 bytes */
/* A written-in copy's note (Flatten, Combine: seq8_flatten.c fl_src_on), how
 * it is struck — pad[1]: FL_PAD_KEY | the clip key it was struck by live, or
 * FL_PAD_OWN, a strike of no key (an echo's or an arpeggio's note); 0, an
 * ordinary note (keyed on its own pitch). Saved as the note's fifth field. */
#define CLIP_MIG_MARKS 64             /* marked notes an edited step may carry over (clip_migrate_to_notes) */
#define CLIP_XS    32                 /* a clip's note sounds (clip_t.xs) */
#define OWN_PENDING_MAX 128
#define FL_PAD_KEY 0x80
#define FL_PAD_OWN 0x40
/* ...and an echo the copy's span still had to sound past its end, stored past
 * its length: its TAIL (seq8_record.c song_tail_out), a strike of its own */
#define FL_PAD_TAIL 0x60
/* ...and an off its span sent with nothing of its pitch sounding (a stray,
 * which goes out as it is): sent so again, on its tick, before what the tick
 * strikes */
#define FL_PAD_OFF 0x50
/* ...and on a drum lane's echo (FL_PAD_OWN or FL_PAD_TAIL): its off waits
 * for the end of the hit that made it, as a live drum echo's does (the hit
 * still sounding when it went out: drum_echo_queue) */
#define FL_PAD_WAIT 0x08
/* ...and on a melodic TAIL: an arpeggio's note (not an echo), handed on past
 * the arpeggiator as it went out (song_tail_out) */
#define FL_PAD_ARPT 0x04

/* Note index by section (long regions). A clip's notes are listed per section
 * of SEQ_NB_STEPS steps, so a tick checks only the notes that could play in
 * its own section instead of the whole list. Built for the clip a track is
 * playing, when it is first needed after any change (note_epoch). A clip that
 * fits in one section is scanned whole, as before: with the default section
 * of 256 steps, that is every clip but a grown one, which keeps its index in
 * its own outside block. Tests build with a smaller section, and then a
 * 256-step clip uses the track's own storage (st_inl / idx_inl). */
#ifndef SEQ_NB_STEPS
#define SEQ_NB_STEPS        256
#endif
/* The longest clip: 64 x 256 steps (1,024 bars at 1/16), past the song's 999. */
#define CLIP_CAP_MAX        (SEQ_STEPS * 64)
#define SEQ_NB_MAX          (SEQ_STEPS / SEQ_NB_STEPS)     /* sections in a 256-step clip */
#define SEQ_NB_CAP          (MAX_NOTES_PER_CLIP * 4)
#define NB_SECS_MAX         ((CLIP_CAP_MAX + SEQ_NB_STEPS - 1) / SEQ_NB_STEPS)
typedef struct {
    const void *cl;              /* the clip it was built for; NULL = none */
    uint32_t *start;             /* ...and the storage: the clip's, or st_inl */
    uint16_t *idx;
    uint32_t nsec, icap;         /* sections; entries the storage holds */
    uint32_t epoch;              /* note_epoch (+ the track's) when built */
    uint32_t gen;                /* g_ext_gen when built */
    uint32_t win_end;            /* loop window end tick, when audio reverse */
    uint32_t win_start;          /* loop window start tick, and its length in steps: a note in */
    uint16_t win_len;            /* the window's last step is filed at its start too */
    uint16_t tps;
    uint16_t n;                  /* note_count when built: an added note rebuilds it */
    uint8_t  arev;               /* built with audio reverse on */
    uint8_t  whole;              /* too many entries: scan the whole list */
#if SEQ_NB_MAX > 1
    uint32_t st_inl[SEQ_NB_MAX + 1];
    uint16_t idx_inl[SEQ_NB_CAP];
#endif
} note_index_t;
#define NIDX_DROP(tr)       ((tr)->nidx.cl = NULL)
/* A message that can never write a clip's notes: the clock, active sensing,
 * aftertouch and pitch bend. Everything else bumps note_epoch. They are the
 * steady streams, so skipping them keeps the index from being rebuilt on
 * nearly every tick while the user plays. */
#define NIDX_INERT_MSG(m, len) ((len) >= 1 && ((m)[0] == 0xF8 || (m)[0] == 0xFE \
        || ((m)[0] & 0xF0) == 0xA0 || ((m)[0] & 0xF0) == 0xD0 || ((m)[0] & 0xF0) == 0xE0))

/* ------------------------------------------------------------------ */
/* Per-clip play-effect params (17 fields, ~68 bytes)                  */
/* Runtime state (events, active_notes, sample_counter, cached_bpm,   */
/* rng, route) stays in play_fx_t inside seq8_track_t.                */
/* ------------------------------------------------------------------ */

typedef struct {
    int octave_shift;       /* -4..+4  */
    int note_offset;        /* -24..+24 */
    int gate_time;          /* 0..400 percent; default 100 */
    int velocity_offset;    /* -127..+127 */
    int quantize;           /* 0..100 */
    int octaver;            /* -4..+4 */
    int harmonize_1;        /* -24..+24 */
    int harmonize_2;        /* -24..+24 */
    int harmonize_3;        /* -24..+24 */
    int delay_time_idx;     /* 0..16, index into CLOCK_VALUES */
    int delay_level;        /* 0..127 */
    int repeat_times;       /* 0..16 */
    int fb_velocity;        /* -127..+127 */
    int fb_note;            /* -24..+24 */
    int fb_note_random;      /* 0..24, random pitch range in semitones */
    int fb_note_random_mode; /* 0=Uniform, 1=Gaussian, 2=Walk */
    int fb_gate_time;        /* 0..10: 0=Off, 1..10=fixed gate (1/64..1bar) */
    int fb_clock;            /* -100..+100 */
    int delay_retrig;        /* 0/1: when 1, new note drops in-flight delay echoes */
    int note_random;         /* 0..24, random semitone offset applied after oct+offset */
    int note_random_mode;    /* 0=Uniform, 1=Gaussian, 2=Walk */
    /* SEQ ARP per-clip params */
    int seq_arp_style;         /* 0=Off (bypass), 1..9=Up/Dn/U-D/D-U/Cnv/Div/Ord/Rnd/RnO */
    int seq_arp_rate;          /* 0..9 (index into ARP_RATE_TICKS) */
    int seq_arp_octaves;       /* -4..-1 or +1..+4 (skip 0; default +1) */
    int seq_arp_gate;          /* 1..200 percent */
    int seq_arp_steps_mode;    /* 0..2 (Off/Mute/Skip) */
    int seq_arp_retrigger;     /* 0/1; default 1 */
    int seq_arp_sync;          /* 0=free, 1=sync to global rate boundary */
    uint8_t seq_arp_step_vel[8]; /* ABSOLUTE step velocity 0..127 (0=off); default 100 (name kept for state compat; legacy 5-state levels migrate on load) */
    int8_t  seq_arp_step_int[8]; /* per-step scale-degree offset -24..+24; default 0 */
    uint8_t seq_arp_step_loop_len; /* 1..8, default 8 — step pattern loop length */
    /* NOTE FX K5 "Len": non-destructive fixed pre-gate note length.
     * 0=`--` passthrough, 1..8 = fixed multiples of tps (.25/.5/.75/1/2/4/8/16).
     * Destructive legato lives on CLIP K8 as a one-shot action — see the
     * lgto_apply handler. State v=36. */
    uint8_t note_length_mode;
    /* REMIX (Audio / Slicer clips): Loop Remix on, its TYPE 0..15 and its
     * setting 0..79 (family x 16 + variation; seq8_remix.h). Per clip. */
    uint8_t rmx_on, rmx_type, rmx_var;
    uint8_t rmx_rvel;      /* ROLL's repeats at their velocity ramp (1, default) or all at full level (0) */
    /* REMIX's dials (seq8_remix.h rmx_dials_t), set by the preset (rmx_var), then the user's */
    uint8_t rmx_shuf, rmx_rev, rmx_roll, rmx_brk, rmx_rate;
    int8_t  rmx_pit;                 /* -24..24: negative mirrors the pitch shape */
    uint8_t rmx_bdep;                /* Gaps' Depth 0..100 (100: a gap silent) */
} clip_pfx_params_t;

/* ------------------------------------------------------------------ */
/* Per-lane drum play-effect params (9 fields, ~36 bytes)              */
/* No harmony, pitch shifts, or SEQ ARP — drum lanes are monophonic.  */
/* ------------------------------------------------------------------ */

typedef struct {
    int gate_time;          /* 0..400 percent; default 100 */
    int velocity_offset;    /* -127..+127 */
    int quantize;           /* 0..100 */
    int delay_time_idx;     /* 0..16, index into CLOCK_VALUES */
    int delay_level;        /* 0..127 */
    int repeat_times;       /* 0..16 */
    int fb_velocity;        /* -127..+127 */
    int fb_gate_time;       /* 0..10: 0=Off, 1..10=fixed gate (1/64..1bar) */
    int fb_clock;           /* -100..+100 */
    int delay_retrig;       /* 0/1: when 1, new note drops in-flight delay echoes */
    /* NOTE FX K5 "Len" — see clip_pfx_params_t.note_length_mode. */
    uint8_t note_length_mode;
} drum_pfx_params_t;

#define DRUM_PFX_MAX_EVENTS 64

/* Per-lane drum pfx runtime state: slimmed play_fx_t for monophonic lanes.
 * One instance per drum lane; 32 per track in seq8_track_t.drum_lane_pfx[]. */
typedef struct {
    int gate_time;          /* mirrored from drum_pfx_params_t via drum_pfx_apply_params */
    int velocity_offset;
    int quantize;
    int delay_time_idx;
    int delay_level;
    int repeat_times;
    int fb_velocity;
    int fb_gate_time;
    int fb_clock;
    int delay_retrig;       /* 0/1: when 1, new note drops in-flight delay echoes */
    uint64_t     sample_counter;
    double       cached_bpm;
    uint32_t     rng;
    pfx_event_t  events[DRUM_PFX_MAX_EVENTS];
    int          event_count;
    pfx_active_t active_note;  /* single active note — monophonic per lane */
    uint8_t      route;
    uint8_t      slot;      /* 0-based chain slot for ROUTE_SCHWUNG; mirrored from track pfx */
    uint8_t      midi_to;   /* see play_fx_t.midi_to; mirrored from track pfx */
    uint8_t      looper_on;
    uint32_t     on_park;   /* table groove: the lane's last note-on park, +1 (see pfx_send) */
    uint8_t      track_idx;
    uint8_t      lane_idx;
} drum_pfx_t;

/* ------------------------------------------------------------------ */
/* Clip and track structs                                               */
/* ------------------------------------------------------------------ */

/* A clip's step arrays, 256 steps of them: the storage every clip has in
 * the struct (`grid`). A grown clip (a long song region) keeps its arrays in
 * an outside block instead (`ext`); either way the clip's array pointers say
 * where they are, and every reader indexes them the same way. */
typedef struct {
    uint8_t  steps[SEQ_STEPS];            /* 0=off, 1=on */
    uint8_t  step_notes[SEQ_STEPS][8];    /* up to 8 notes per step (chord); [0] = primary */
    uint8_t  step_note_count[SEQ_STEPS];  /* 0..8; 0 = step deactivated */
    uint8_t  step_vel[SEQ_STEPS];         /* default SEQ_VEL */
    uint16_t step_gate[SEQ_STEPS];        /* gate ticks 1..clip_len*TICKS_PER_STEP; raw, scaled at render */
    int16_t  note_tick_offset[SEQ_STEPS][8]; /* per-note ±23 within-step offset; 0=quantized */
    /* Per-step trig conditions (v=34): 0 = default in all three.
     *  step_iter:    0 = always play; else (cycle_len<<4) | cycle_idx with
     *                cycle_len in 1..8 and cycle_idx in 1..cycle_len.
     *  step_random:  0 = 100% (always); else 1..100 = probability percent.
     *                RNG roll is per-emitted-note (chord notes roll independently).
     *  step_ratchet: 0 or 1 = no ratchet; 2..4 = sub-hit count within step gate. */
    uint8_t  step_iter[SEQ_STEPS];
    uint8_t  step_random[SEQ_STEPS];
    uint8_t  step_ratchet[SEQ_STEPS];
    /* A Slicer step's own sound (Josh, 2026-11-11: per-step reverse and pitch,
     * "that's the way"): its chop played reversed (1), and transposed by
     * step_xsemi semitones (int8 bits, -24..+24). 0 = as the chop is. Kept
     * with the step like its conditions, so every step edit carries them. */
    uint8_t  step_xrev[SEQ_STEPS];
    uint8_t  step_xsemi[SEQ_STEPS];
    /* ...and the part of its chop it plays (Josh, 2026-11-11: "why not have
     * start be the alt to length and have length set sample length for that
     * step"): from step_xstart % of the chop, step_xlen % of it (0 = all, 100 %) */
    uint8_t  step_xstart[SEQ_STEPS];
    uint8_t  step_xlen[SEQ_STEPS];
    note_t   notes[MAX_NOTES_PER_CLIP];
} clip_grid_t;

typedef struct {
    /* The step arrays: point into `grid`, or into `ext` when grown. Never
     * copy a clip with = or memcpy: clip_copy() keeps these pointing at the
     * copy's own storage. */
    uint8_t  *steps;
    uint8_t (*step_notes)[8];
    uint8_t  *step_note_count;
    uint8_t  *step_vel;
    uint16_t *step_gate;
    int16_t (*note_tick_offset)[8];
    uint8_t  *step_iter;
    uint8_t  *step_random;
    uint8_t  *step_ratchet;
    uint8_t  *step_xrev;
    uint8_t  *step_xsemi;
    uint8_t  *step_xstart;
    uint8_t  *step_xlen;
    note_t   *notes;                      /* the note list: note_cap long */
    void     *ext;                        /* outside storage of cap steps; NULL = grid */
    uint16_t  cap;                        /* steps of storage: 256 in grid, a multiple of 256 grown */
    uint16_t  note_cap;                   /* notes it can hold: 512 per 256 steps */
    uint32_t *ix_start;                   /* grown: the note index's storage (NULL in grid) */
    uint16_t *ix_idx;
    /* Conductor per-clip control banks (meaningful only on the Conductor
     * track's clips; storage exists on every clip). One entry per dAVEBOx
     * track. Phase 3 reads these; stored + persisted here in Phase 2. */
    uint8_t  cond_resp[NUM_TRACKS];   /* Conductor: responder on/off per track; default 1 */
    int8_t   cond_oct [NUM_TRACKS];   /* Conductor: octave offset per track -4..+4; default 0 */
    uint8_t  cond_when[NUM_TRACKS];   /* Conductor: 0=Next, 1=Now; default 0 */
    uint8_t  cond_lock;               /* Conductor CdLk: 0=Off (gate-hold), 1=Lock (sample-and-hold); default 0 */
    /* Loop-cycle counter for Iter trig. Increments on each loop wrap during
     * playback. Reset to 0 on transport-start edge (not on un-pause). Not
     * persisted — always starts at 0 after load. */
    uint16_t loop_cycle;
    uint16_t length;                      /* 1..256, default 16 — size of the loop window in steps */
    /* Loop window anchor in steps. Playback wraps inside [loop_start, loop_start+length).
     * Default 0 (anchored at step 0). Pattern data outside the window is preserved but silent.
     * Bake resets this to 0 (window is re-anchored at step 0 by the bake re-write). */
    uint16_t loop_start;
    uint8_t  active;                      /* 1 if any step is on */
    /* Per-clip: cumulative rotation offset for display. Destructive — step
     * data is actually rotated; this counter tracks how far from "origin".
     * Range 0..length-1. Reset to 0 on transport stop (active clip only). */
    uint16_t clock_shift_pos;
    /* Stretch exponent: 0=1x, +1=x2, +2=x4, -1=/2, -2=/4. Not persisted. */
    int8_t   stretch_exp;
    /* Cumulative nudge ticks since last clear — display only, not persisted. */
    int16_t  nudge_pos;
    /* Per-clip tick resolution; TPS_VALUES[0..5] = 12/24/48/96/192/384; default 24 (1/16). */
    uint16_t ticks_per_step;
    /* Per-clip play-effect params: NOTE FX, HARMZ, MIDI DLY. */
    clip_pfx_params_t pfx_params;
    /* Note-centric model (Stage B+): note list derived from step arrays at init.
     * The list itself is `notes` (in grid, or in ext when grown). */
    uint16_t note_count;         /* slots used (active+tombstoned); updated by set_param, not render */
    uint8_t  occ_cache[32];      /* 256-bit occupancy: bit S=1 if any active note in step S */
    uint8_t  occ_dirty;          /* 1 = occ_cache needs recomputation */
    /* Playback direction: 0=Forward, 1=Backward, 2=Pingpong-Forward (start at
     * loop_start, ascend), 3=Pingpong-Backward (start at last step, descend).
     * Persisted with the clip. */
    uint8_t  playback_dir;
    /* Playback style: 0=Step (default; current behavior — note-on at note's
     * recorded start in any direction), 1=Audio (in reverse motion, note-on
     * fires at the note's END position so the note plays "in reverse" — the
     * note's start position becomes its note-off). In PP this also switches
     * the cycle to endpoint-plays-twice (cycle = 2L) so each note gets one
     * forward and one audio-reverse playthrough per cycle (fugue-machine
     * semantics). Persisted with the clip. */
    uint8_t  playback_audio_reverse;
    /* Pingpong runtime direction: +1 ascending, -1 descending. Initialized on
     * clip launch / transport start from playback_dir. Not persisted. */
    int8_t   pp_dir_state;
    /* Program change / bank select for THIS clip (2026-09-03): -1 = unset.
     * Sent on launch (clip_send_program) and when set (tN_cC_program …). */
    int16_t  program, bank_msb, bank_lsb;
    /* A Slicer step holds ONE sound (Dir, pitch, chop start and length). A
     * written copy's note that sounded otherwise than its step — a
     * ratchet's later hit, a note early for the next step, a written-in
     * REMIX (a ROLL repeat's level too) — carries its own: note_t pad[0] = 1 + an index into these
     * (0: its step's). Saved with the clip (_xs) and the note (sixth field). */
    uint8_t  xs_n;
    uint8_t  xs[CLIP_XS][5];              /* Dir (AU_SDIR_*), semitones (int8), start, length, level % (0: the one level) */
    clip_grid_t grid;                     /* the step arrays' own storage (256 steps) */
} clip_t;

#define CLIP_NOTE_CAP(cap)  ((size_t)MAX_NOTES_PER_CLIP * ((cap) / SEQ_STEPS))
#define CLIP_IX_SECS(cap)   (((size_t)(cap) + SEQ_NB_STEPS - 1) / SEQ_NB_STEPS)
#define CLIP_IX_CAP(cap)    (CLIP_NOTE_CAP(cap) * 2)

/* A grown clip's BLOCK. One address range, reserved (no memory) for the
 * longest clip and laid out for it: a header, then each array in its own
 * page-aligned region at a fixed place. Growing a clip makes more of each
 * region usable (cb_commit: memory is taken then, and locked) without moving
 * anything, so the arrays' pointers never change and nothing is copied. The
 * SPI thread never reserves, commits or frees: the feeder thread does (or a
 * load / test, synchronously). */
enum { CB_HDR, CB_NOTES, CB_IXS, CB_TOFF, CB_GATE, CB_SNOTES, CB_STEPS, CB_NC, CB_VEL,
       CB_ITER, CB_RAND, CB_RATCH, CB_XREV, CB_XSEMI, CB_XSTART, CB_XLEN, CB_IXI, CB_N };
typedef struct {
    uint32_t cap;                /* steps committed */
    uint32_t magic;
    size_t   bytes;              /* bytes committed, the header's page included */
} cb_hdr_t;
#define CB_MAGIC            0x43424c4bu
/* What every block in the song may commit, together: past it a clip is not
 * grown and the song says it is full. Measured on the Move (CM5 4 GB, 4 KB
 * pages, 2026-11-24): a max-length clip commits 1.15 MB; 80 of them (92 MB)
 * left 2.9 GB available, and loading 80 took ~107 ms (~1.35 ms each, on the
 * SPI thread). Running out OOM-kills rather than failing, so this is the guard;
 * 96 MB is ~3 % of what is free. */
#define CLIP_POOL_BYTES     ((size_t)96 << 20)
#define CB_REL_RING         4096              /* >= every clip slot (8 x 81) + every automation lane (640) + the
                                              * grown drum lanes the budget allows + answers */
/* A block let go is unmapped this many feeder passes later (~100 ms), not at
 * once: the remote-UI snapshot reads clips on a host thread of its own. */
#define CB_GRACE_PASSES     25
static size_t g_cb_off[CB_N + 1];    /* region byte offsets; [CB_N] = the whole range */
static size_t g_cb_pg;               /* the page size, read once */
static size_t g_cb_bytes;            /* committed by all blocks (atomic) */
static size_t g_cb_budget = CLIP_POOL_BYTES;   /* tests lower it to reach "full" */
/* FEEDER: background growth (the Undo blocks, lanes) is not retried every
 * pass once the budget refused it — only when something has been given back
 * since. One memo per requester: a refused 1 MB Undo block must not stop an
 * 8 KB lane from growing. */
typedef struct { size_t at; int failed; } cb_memo_t;
static cb_memo_t g_memo_ub, g_memo_lane;
static int cb_retry_ok(const cb_memo_t *m) {
    return !__atomic_load_n(&m->failed, __ATOMIC_RELAXED)
        || __atomic_load_n(&g_cb_bytes, __ATOMIC_RELAXED) < __atomic_load_n(&m->at, __ATOMIC_RELAXED);
}
/* after the refused attempt has given back what it took (its header page) */
static void cb_note_result(cb_memo_t *m, int ok) {
    __atomic_store_n(&m->at, __atomic_load_n(&g_cb_bytes, __ATOMIC_RELAXED), __ATOMIC_RELAXED);
    __atomic_store_n(&m->failed, !ok, __ATOMIC_RELAXED);
}

/* units a region holds for `cap` steps, and the bytes of one unit */
static size_t cb_units(int r, uint32_t cap) {
    switch (r) {
    case CB_HDR:   return 1;
    case CB_NOTES: return CLIP_NOTE_CAP(cap);
    case CB_IXS:   return CLIP_IX_SECS(cap) + 1;
    case CB_IXI:   return CLIP_IX_CAP(cap);
    default:       return cap;
    }
}
static size_t cb_elem(int r) {
    switch (r) {
    case CB_HDR:   return sizeof(cb_hdr_t);
    case CB_NOTES: return sizeof(note_t);
    case CB_IXS:   return sizeof(uint32_t);
    case CB_IXI:   return sizeof(uint16_t);
    case CB_TOFF:  return 8 * sizeof(int16_t);
    case CB_GATE:  return sizeof(uint16_t);
    case CB_SNOTES: return 8;
    default:       return 1;
    }
}
static size_t cb_round(size_t n) { return (n + g_cb_pg - 1) / g_cb_pg * g_cb_pg; }
static void cb_layout_init(void) {
    if (g_cb_pg) return;
    long pg = sysconf(_SC_PAGESIZE);
    g_cb_pg = pg > 0 ? (size_t)pg : 4096;
    size_t off = 0;
    for (int r = 0; r < CB_N; r++) {
        g_cb_off[r] = off;
        off += cb_round(cb_units(r, CLIP_CAP_MAX) * cb_elem(r));
    }
    g_cb_off[CB_N] = off;
}
/* bytes of region r committed for `cap` steps (whole pages) */
static size_t cb_have(int r, uint32_t cap) {
    return r == CB_HDR ? g_cb_pg : (cap ? cb_round(cb_units(r, cap) * cb_elem(r)) : 0);
}

/* Point a clip's step arrays at its storage: `grid`, or its block. */
static inline void clip_bind(clip_t *cl) {
    if (!cl->ext) {
        cl->cap = SEQ_STEPS;
        clip_grid_t *g = &cl->grid;
        cl->steps = g->steps; cl->step_notes = g->step_notes;
        cl->step_note_count = g->step_note_count; cl->step_vel = g->step_vel;
        cl->step_gate = g->step_gate; cl->note_tick_offset = g->note_tick_offset;
        cl->step_iter = g->step_iter; cl->step_random = g->step_random;
        cl->step_ratchet = g->step_ratchet; cl->step_xrev = g->step_xrev;
        cl->step_xsemi = g->step_xsemi; cl->step_xstart = g->step_xstart;
        cl->step_xlen = g->step_xlen;
        cl->notes = g->notes; cl->note_cap = MAX_NOTES_PER_CLIP;
        cl->ix_start = NULL; cl->ix_idx = NULL;
        return;
    }
    char *b = (char *)cl->ext;
    cl->note_cap = (uint16_t)CLIP_NOTE_CAP(cl->cap);
    cl->notes            = (note_t *)(b + g_cb_off[CB_NOTES]);
    cl->ix_start         = (uint32_t *)(b + g_cb_off[CB_IXS]);
    cl->ix_idx           = (uint16_t *)(b + g_cb_off[CB_IXI]);
    cl->note_tick_offset = (int16_t (*)[8])(b + g_cb_off[CB_TOFF]);
    cl->step_gate        = (uint16_t *)(b + g_cb_off[CB_GATE]);
    cl->step_notes       = (uint8_t (*)[8])(b + g_cb_off[CB_SNOTES]);
    cl->steps            = (uint8_t *)(b + g_cb_off[CB_STEPS]);
    cl->step_note_count  = (uint8_t *)(b + g_cb_off[CB_NC]);
    cl->step_vel         = (uint8_t *)(b + g_cb_off[CB_VEL]);
    cl->step_iter        = (uint8_t *)(b + g_cb_off[CB_ITER]);
    cl->step_random      = (uint8_t *)(b + g_cb_off[CB_RAND]);
    cl->step_ratchet     = (uint8_t *)(b + g_cb_off[CB_RATCH]);
    cl->step_xrev        = (uint8_t *)(b + g_cb_off[CB_XREV]);
    cl->step_xsemi       = (uint8_t *)(b + g_cb_off[CB_XSEMI]);
    cl->step_xstart      = (uint8_t *)(b + g_cb_off[CB_XSTART]);
    cl->step_xlen        = (uint8_t *)(b + g_cb_off[CB_XLEN]);
}

/* A clip's storage as one read sees it: everything from ONE read of `ext`,
 * so a reader on another thread (the save worker) never mixes a block's
 * size with the grid's arrays when the SPI thread grows or lets go of the
 * clip mid-read. The block cannot be freed under the save worker: the feeder
 * frees blocks, on the same thread, between passes. */
typedef struct {
    uint16_t cap, ncap;
    const note_t *notes;
    const uint8_t *iter, *rnd, *ratch, *xrev, *xsemi, *xstart, *xlen;
} clip_view_t;
static void clip_view(const clip_t *cl, clip_view_t *v) {
    const char *b = (const char *)__atomic_load_n(&cl->ext, __ATOMIC_ACQUIRE);
    if (!b) {
        const clip_grid_t *g = &cl->grid;
        v->cap = SEQ_STEPS; v->ncap = MAX_NOTES_PER_CLIP; v->notes = g->notes;
        v->iter = g->step_iter; v->rnd = g->step_random; v->ratch = g->step_ratchet;
        v->xrev = g->step_xrev; v->xsemi = g->step_xsemi; v->xstart = g->step_xstart; v->xlen = g->step_xlen;
        return;
    }
    uint32_t cap = __atomic_load_n(&cl->cap, __ATOMIC_ACQUIRE);
    const uint32_t have = __atomic_load_n(&((const cb_hdr_t *)b)->cap, __ATOMIC_ACQUIRE);
    if (cap > have) cap = have;                     /* never past what is committed */
    cap = cap / SEQ_STEPS * SEQ_STEPS;
    if (cap < SEQ_STEPS) cap = SEQ_STEPS;
    v->cap = (uint16_t)cap; v->ncap = (uint16_t)CLIP_NOTE_CAP(cap);
    v->notes  = (const note_t *)(b + g_cb_off[CB_NOTES]);
    v->iter   = (const uint8_t *)(b + g_cb_off[CB_ITER]);
    v->rnd    = (const uint8_t *)(b + g_cb_off[CB_RAND]);
    v->ratch  = (const uint8_t *)(b + g_cb_off[CB_RATCH]);
    v->xrev   = (const uint8_t *)(b + g_cb_off[CB_XREV]);
    v->xsemi  = (const uint8_t *)(b + g_cb_off[CB_XSEMI]);
    v->xstart = (const uint8_t *)(b + g_cb_off[CB_XSTART]);
    v->xlen   = (const uint8_t *)(b + g_cb_off[CB_XLEN]);
}

/* Is the clip's every array pointing into its own storage? */
static inline int clip_bound_ok(const clip_t *cl) {
    if (!cl->ext) return cl->steps == cl->grid.steps && cl->step_xlen == cl->grid.step_xlen
                         && cl->note_tick_offset == cl->grid.note_tick_offset && cl->cap == SEQ_STEPS
                         && cl->notes == cl->grid.notes;
    return (char *)cl->notes == (char *)cl->ext + g_cb_off[CB_NOTES] && cl->cap > 0
        && cl->cap % SEQ_STEPS == 0 && cl->cap <= ((const cb_hdr_t *)cl->ext)->cap;
}

/* Copy every array of steps [0, n) from one clip to another. */
static inline void clip_steps_copy(clip_t *d, const clip_t *s, size_t n) {
    memcpy(d->steps, s->steps, n);
    memcpy(d->step_notes, s->step_notes, n * 8);
    memcpy(d->step_note_count, s->step_note_count, n);
    memcpy(d->step_vel, s->step_vel, n);
    memcpy(d->step_gate, s->step_gate, n * sizeof(uint16_t));
    memcpy(d->note_tick_offset, s->note_tick_offset, n * 8 * sizeof(int16_t));
    memcpy(d->step_iter, s->step_iter, n);
    memcpy(d->step_random, s->step_random, n);
    memcpy(d->step_ratchet, s->step_ratchet, n);
    memcpy(d->step_xrev, s->step_xrev, n);
    memcpy(d->step_xsemi, s->step_xsemi, n);
    memcpy(d->step_xstart, s->step_xstart, n);
    memcpy(d->step_xlen, s->step_xlen, n);
}

/* Are two clips the same: settings, notes and steps (not where each keeps them)? */
static inline int clip_same(const clip_t *a, const clip_t *b) {
    size_t n = a->cap;
    if (a->cap != b->cap) return 0;
    if (memcmp((const char *)a + offsetof(clip_t, cond_resp), (const char *)b + offsetof(clip_t, cond_resp),
               offsetof(clip_t, grid) - offsetof(clip_t, cond_resp))) return 0;
    return !memcmp(a->steps, b->steps, n) && !memcmp(a->step_notes, b->step_notes, n * 8)
        && !memcmp(a->step_note_count, b->step_note_count, n) && !memcmp(a->step_vel, b->step_vel, n)
        && !memcmp(a->step_gate, b->step_gate, n * sizeof(uint16_t))
        && !memcmp(a->note_tick_offset, b->note_tick_offset, n * 8 * sizeof(int16_t))
        && !memcmp(a->step_iter, b->step_iter, n) && !memcmp(a->step_random, b->step_random, n)
        && !memcmp(a->step_ratchet, b->step_ratchet, n) && !memcmp(a->step_xrev, b->step_xrev, n)
        && !memcmp(a->step_xsemi, b->step_xsemi, n) && !memcmp(a->step_xstart, b->step_xstart, n)
        && !memcmp(a->step_xlen, b->step_xlen, n)
        && !memcmp(a->notes, b->notes, (size_t)a->note_cap * sizeof(note_t));
}

/* Steps [a, b) back to an empty step's values. */
static inline void clip_steps_reset(clip_t *cl, size_t a, size_t b) {
    if (b <= a) return;
    size_t n = b - a;
    memset(cl->steps + a, 0, n);
    memset(cl->step_notes[a], 0, n * 8);
    memset(cl->step_note_count + a, 0, n);
    memset(cl->step_vel + a, SEQ_VEL, n);
    for (size_t s = a; s < b; s++) cl->step_gate[s] = GATE_TICKS;
    memset(cl->note_tick_offset[a], 0, n * 8 * sizeof(int16_t));
    memset(cl->step_iter + a, 0, n);
    memset(cl->step_random + a, 0, n);
    memset(cl->step_ratchet + a, 0, n);
    memset(cl->step_xrev + a, 0, n);
    memset(cl->step_xsemi + a, 0, n);
    memset(cl->step_xstart + a, 0, n);
    memset(cl->step_xlen + a, 0, n);
}

/* A whole-clip copy: settings, notes and steps, the copy keeping its own
 * storage. It never allocates (the SPI thread may call it), so a grown
 * source needs a destination with room: 0 = refused, nothing changed. */
static int clip_copy(clip_t *dst, const clip_t *src) {
    if (dst == src) return 1;
    if (src->ext && (!dst->ext || dst->cap < src->cap)) {
        if (!clip_bound_ok(dst)) clip_bind(dst);   /* refused: unchanged, but never unbound */
        return 0;
    }
    void *dext = dst->ext;
    uint16_t dcap = dst->ext ? dst->cap : SEQ_STEPS;
    if (!src->ext && !dext) {             /* the common case: one memcpy, as before */
        /* Everything after the pointers: a reader on another thread (the
         * save worker) never sees this clip's pointers on the source. */
        memcpy((char *)dst + offsetof(clip_t, cond_resp), (const char *)src + offsetof(clip_t, cond_resp),
               sizeof *dst - offsetof(clip_t, cond_resp));
        if (!clip_bound_ok(dst)) clip_bind(dst);
        return 1;
    }
    memcpy(dst, src, offsetof(clip_t, grid));  /* settings + notes (not the arrays) */
    dst->ext = dext; dst->cap = dcap;
    clip_bind(dst);
    clip_steps_copy(dst, src, src->cap);
    clip_steps_reset(dst, src->cap, dcap);
    memcpy(dst->notes, src->notes, (size_t)src->note_cap * sizeof(note_t));
    if (dst->note_cap > src->note_cap)
        memset(dst->notes + src->note_cap, 0, (size_t)(dst->note_cap - src->note_cap) * sizeof(note_t));
    return 1;
}

/* ---- blocks: reserve, commit, free. NEVER on the SPI thread. ---- */
/* A new block: the range reserved, only its header usable. NULL = no address space. */
static void *cb_reserve(void) {
    cb_layout_init();
    void *m = mmap(NULL, g_cb_off[CB_N], PROT_NONE, MAP_PRIVATE | MAP_ANON | MAP_NORESERVE, -1, 0);
    if (m == MAP_FAILED) return NULL;
    if (mprotect(m, g_cb_pg, PROT_READ | PROT_WRITE) != 0) { munmap(m, g_cb_off[CB_N]); return NULL; }
    cb_hdr_t *h = (cb_hdr_t *)m;
    h->cap = 0; h->magic = CB_MAGIC; h->bytes = g_cb_pg;
    __atomic_add_fetch(&g_cb_bytes, g_cb_pg, __ATOMIC_RELAXED);
    return m;
}
/* Make `cap` steps of the block usable (more of each region; nothing moves),
 * the new steps empty steps. Within the song's budget, else 0 and the block
 * is as it was. */
static int cb_commit(void *blk, uint32_t cap) {
    cb_hdr_t *h = (cb_hdr_t *)blk;
    if (cap <= h->cap) return 1;
    size_t add = 0;
    for (int r = CB_HDR + 1; r < CB_N; r++) add += cb_have(r, cap) - cb_have(r, h->cap);
    {   /* reserve the bytes first: a load and the feeder may commit at the same time */
        size_t cur = __atomic_load_n(&g_cb_bytes, __ATOMIC_RELAXED);
        do { if (cur + add > g_cb_budget) return 0; }
        while (!__atomic_compare_exchange_n(&g_cb_bytes, &cur, cur + add, 1, __ATOMIC_RELAXED, __ATOMIC_RELAXED));
    }
    for (int r = CB_HDR + 1; r < CB_N; r++) {
        size_t had = cb_have(r, h->cap), need = cb_have(r, cap);
        if (need > had && mprotect((char *)blk + g_cb_off[r] + had, need - had, PROT_READ | PROT_WRITE) != 0) {
            for (int q = CB_HDR + 1; q < r; q++) {      /* back to as it was */
                size_t qh = cb_have(q, h->cap), qn = cb_have(q, cap);
                if (qn > qh) mprotect((char *)blk + g_cb_off[q] + qh, qn - qh, PROT_NONE);
            }
            __atomic_sub_fetch(&g_cb_bytes, add, __ATOMIC_RELAXED);
            return 0;
        }
    }
    {   /* fresh pages are zero; an empty step's velocity and gate are not */
        uint8_t  *vel  = (uint8_t *)((char *)blk + g_cb_off[CB_VEL]);
        uint16_t *gate = (uint16_t *)((char *)blk + g_cb_off[CB_GATE]);
        memset(vel + h->cap, SEQ_VEL, cap - h->cap);
        for (uint32_t s = h->cap; s < cap; s++) gate[s] = GATE_TICKS;
    }
    __atomic_add_fetch(&h->bytes, add, __ATOMIC_ACQ_REL);   /* g_cb_bytes was reserved above */
    __atomic_store_n(&h->cap, cap, __ATOMIC_RELEASE);
    return 1;
}
/* An automation lane's block: a header page, then up to PA_POINTS_MAX points,
 * the same reserve-and-commit as a clip's. */
#define PB_MAGIC            0x50424c4bu
static size_t pb_total(void) { return g_cb_pg + cb_round(PA_POINTS_MAX * sizeof(pa_point_t)); }
static void *pb_reserve(void) {
    cb_layout_init();
    void *m = mmap(NULL, pb_total(), PROT_NONE, MAP_PRIVATE | MAP_ANON | MAP_NORESERVE, -1, 0);
    if (m == MAP_FAILED) return NULL;
    if (mprotect(m, g_cb_pg, PROT_READ | PROT_WRITE) != 0) { munmap(m, pb_total()); return NULL; }
    cb_hdr_t *h = (cb_hdr_t *)m;
    h->cap = 0; h->magic = PB_MAGIC; h->bytes = g_cb_pg;
    __atomic_add_fetch(&g_cb_bytes, g_cb_pg, __ATOMIC_RELAXED);
    return m;
}
/* `cap` points usable; within the song's budget, else 0 and unchanged. */
static int pb_commit(void *blk, uint32_t cap) {
    cb_hdr_t *h = (cb_hdr_t *)blk;
    if (cap <= h->cap) return 1;
    if (cap > PA_POINTS_MAX) return 0;
    size_t had = cb_round((size_t)h->cap * sizeof(pa_point_t)), need = cb_round((size_t)cap * sizeof(pa_point_t));
    size_t add = need - had;
    size_t cur = __atomic_load_n(&g_cb_bytes, __ATOMIC_RELAXED);
    do { if (cur + add > g_cb_budget) return 0; }
    while (!__atomic_compare_exchange_n(&g_cb_bytes, &cur, cur + add, 1, __ATOMIC_RELAXED, __ATOMIC_RELAXED));
    if (add && mprotect((char *)blk + g_cb_pg + had, add, PROT_READ | PROT_WRITE) != 0) {
        __atomic_sub_fetch(&g_cb_bytes, add, __ATOMIC_RELAXED);
        return 0;
    }
    __atomic_add_fetch(&h->bytes, add, __ATOMIC_ACQ_REL);
    __atomic_store_n(&h->cap, cap, __ATOMIC_RELEASE);
    return 1;
}
/* A Slicer step's region copies' notes (shu_snap): a header page, then up
 * to SHU_NOTES_MAX notes — every hidden row of a track, each as long as a
 * clip grows — the same reserve-and-commit. */
#define SHU_MAGIC           0x5348554eu
#define SHU_NOTES_MAX       ((size_t)(CLIP_SLOTS - CLIP_HID0) * CLIP_NOTE_CAP(CLIP_CAP_MAX))
static size_t shu_total(void) { return g_cb_pg + cb_round(SHU_NOTES_MAX * sizeof(note_t)); }
static void *shu_reserve(void) {
    cb_layout_init();
    void *m = mmap(NULL, shu_total(), PROT_NONE, MAP_PRIVATE | MAP_ANON | MAP_NORESERVE, -1, 0);
    if (m == MAP_FAILED) return NULL;
    if (mprotect(m, g_cb_pg, PROT_READ | PROT_WRITE) != 0) { munmap(m, shu_total()); return NULL; }
    cb_hdr_t *h = (cb_hdr_t *)m;
    h->cap = 0; h->magic = SHU_MAGIC; h->bytes = g_cb_pg;
    __atomic_add_fetch(&g_cb_bytes, g_cb_pg, __ATOMIC_RELAXED);
    return m;
}
/* `cap` notes usable, their pages touched here (never first on the SPI
 * thread); within the song's budget, else 0 and unchanged. */
static int shu_commit(void *blk, uint32_t cap) {
    cb_hdr_t *h = (cb_hdr_t *)blk;
    if (cap <= h->cap) return 1;
    if (cap > SHU_NOTES_MAX) return 0;
    size_t had = cb_round((size_t)h->cap * sizeof(note_t)), need = cb_round((size_t)cap * sizeof(note_t));
    size_t add = need - had;
    size_t cur = __atomic_load_n(&g_cb_bytes, __ATOMIC_RELAXED);
    do { if (cur + add > g_cb_budget) return 0; }
    while (!__atomic_compare_exchange_n(&g_cb_bytes, &cur, cur + add, 1, __ATOMIC_RELAXED, __ATOMIC_RELAXED));
    if (add && mprotect((char *)blk + g_cb_pg + had, add, PROT_READ | PROT_WRITE) != 0) {
        __atomic_sub_fetch(&g_cb_bytes, add, __ATOMIC_RELAXED);
        return 0;
    }
    if (add) memset((char *)blk + g_cb_pg + had, 0, add);
    __atomic_add_fetch(&h->bytes, add, __ATOMIC_ACQ_REL);
    __atomic_store_n(&h->cap, cap, __ATOMIC_RELEASE);
    return 1;
}
static note_t *shu_notes(void *blk) { return blk ? (note_t *)((char *)blk + g_cb_pg) : NULL; }
static void cb_free(void *blk) {
    if (!blk) return;
    const cb_hdr_t *h = (const cb_hdr_t *)blk;
    __atomic_sub_fetch(&g_cb_bytes, __atomic_load_n(&h->bytes, __ATOMIC_ACQUIRE), __ATOMIC_RELAXED);
    munmap(blk, h->magic == PB_MAGIC ? pb_total() : h->magic == SHU_MAGIC ? shu_total() : g_cb_off[CB_N]);
}

/* A clip onto block `blk` (committed for `cap`): its 256 steps and notes go
 * across. SPI-thread safe: no allocation, ~22 KB copied. */
static uint32_t g_ext_gen;           /* bumped by every grow / release: a note index built
                                      * on a block at a reused address is not reused */
static void clip_adopt_block(clip_t *cl, void *blk, uint32_t cap) {
    const clip_t old = *cl;              /* pointers into cl->grid, which stays put */
    cl->ext = blk; cl->cap = (uint16_t)cap;
    clip_bind(cl);
    clip_steps_copy(cl, &old, old.cap);
    memcpy(cl->notes, old.notes, (size_t)old.note_cap * sizeof(note_t));
    g_ext_gen++;
}

/* Give a clip room for `cap` steps (a multiple of 256, up to CLIP_CAP_MAX),
 * keeping everything it holds. Synchronous, so NEVER on the SPI thread: a
 * load or a test (the SPI thread asks the feeder: clip_grow_request).
 * 0 = no memory / over the song's budget / a bad size, nothing changed. */
static int clip_grow(clip_t *cl, uint32_t cap) {
    if (cap % SEQ_STEPS || cap > CLIP_CAP_MAX || cap <= cl->cap) return cap == cl->cap;
    if (cl->ext) {
        if (!cb_commit(cl->ext, cap)) return 0;
        cl->cap = (uint16_t)cap;
        clip_bind(cl);
        g_ext_gen++;
        return 1;
    }
    void *blk = cb_reserve();
    if (!blk) return 0;
    if (!cb_commit(blk, cap)) { cb_free(blk); return 0; }
    clip_adopt_block(cl, blk, cap);
    return 1;
}

/* dst takes everything src holds — a grown src's block with it, moved, not
 * copied — and src is left on its grid, empty (its settings kept). Nothing
 * is allocated or freed: SPI-thread safe. A src on its grid, or a dst that
 * holds a block of its own, is copied instead (clip_copy). */
static void clip_hand_over(clip_t *dst, clip_t *src) {
    if (!src->ext || dst->ext) { (void)clip_copy(dst, src); return; }
    memcpy(dst, src, offsetof(clip_t, grid));        /* the settings, the notes' count and the block */
    clip_bind(dst);
    /* the count first: a save reading src must never walk the grid's
     * notes as if they were the block's */
    __atomic_store_n(&src->note_count, (uint16_t)0, __ATOMIC_RELEASE);
    src->ext = NULL;
    clip_bind(src);
    clip_steps_reset(src, 0, SEQ_STEPS);
    memset(src->notes, 0, sizeof(note_t) * MAX_NOTES_PER_CLIP);
    if (src->length + src->loop_start > SEQ_STEPS) { src->loop_start = 0; if (src->length > SEQ_STEPS) src->length = SEQ_STEPS; }
    src->occ_dirty = 1;
    dst->occ_dirty = 1;
    g_ext_gen++;                                      /* a note index built on either is stale */
}

/* A grown clip back onto its grid: its first 256 steps kept, the notes
 * rebuilt from them. Returns the block, for the caller to free (off the SPI
 * thread). SPI-thread safe itself. */
static void clip_migrate_to_notes(clip_t *cl);
static void *clip_leave_block(clip_t *cl) {
    if (!cl->ext) return NULL;
    void *blk = cl->ext;
    const clip_t old = *cl;
    /* the count first: a save reading this clip must never walk the grid's
     * 512 notes as if they were the block's */
    if (cl->note_count > MAX_NOTES_PER_CLIP)
        __atomic_store_n(&cl->note_count, (uint16_t)MAX_NOTES_PER_CLIP, __ATOMIC_RELEASE);
    cl->ext = NULL;
    clip_bind(cl);
    clip_steps_copy(cl, &old, SEQ_STEPS);
    memcpy(cl->notes, old.notes, sizeof(note_t) * MAX_NOTES_PER_CLIP);
    if (cl->note_count > MAX_NOTES_PER_CLIP) cl->note_count = MAX_NOTES_PER_CLIP;
    if (cl->length + cl->loop_start > SEQ_STEPS) { cl->loop_start = 0; if (cl->length > SEQ_STEPS) cl->length = SEQ_STEPS; }
    clip_migrate_to_notes(cl);          /* the notes, from the 256 steps it kept: none left past them */
    g_ext_gen++;
    return blk;
}

/* Give back a grown clip's block, synchronously: NOT on the SPI thread. */
static void clip_release_ext(clip_t *cl) { cb_free(clip_leave_block(cl)); }

/* ------------------------------------------------------------------ */
/* Drum mode data model                                                */
/* ------------------------------------------------------------------ */

/* One drum lane: a full monophonic melodic clip (all clip machinery reused).
 * All params (length, tps, pfx, gate, vel, nudge) live here — there are no
 * container-wide params. The note a lane plays is NOT here: it is the TRACK's
 * (seq8_track_t.drum_lane_note), one per lane for every clip of the track.
 * pfx applies at render time so harmonize/delay can sound other pitches. */
typedef struct {
    clip_t  clip;             /* full clip_t — notes[], step arrays, length, tps */
    drum_pfx_params_t pfx_params; /* per-lane drum pfx storage (replaces clip.pfx_params for drum) */
    /* Growth past 256 steps (a long song region), as a melodic clip grows:
     * cb_gen bumps whenever the lane lets its block go or is recycled, so an
     * answer asked for before is dropped; cb_pending / cb_refused as the
     * clip slot's. SPI thread. */
    uint8_t cb_gen, cb_pending, cb_refused;
    /* The lane's note index (a grown lane: which notes each section of steps
     * holds, in its block), as a melodic track's tr->nidx. Render only; a
     * recycled lane block starts from the shared lane's empty one (dl_w). */
    note_index_t nidx;
} drum_lane_t;

/* A drum clip is a container of 32 independent monophonic lanes. It appears and
 * behaves like a melodic clip for launch, cut/copy/paste, session view, and undo,
 * but has no container-wide params — everything is per-lane.
 *
 * LAZY LANES: the container is a table of lane POINTERS. A lane nobody has
 * written points at g_drum_empty[l], a shared read-only lane holding lane l's
 * defaults; a lane is given its own memory on its first write. Never touch
 * lane_p directly:
 *   dl_r(dc, l)        readers — always valid, const (a write is a build error)
 *   dl_w(inst, dc, l)  writers — materialises the lane; NULL only on real OOM
 *   dl_rt(dc, l)       render's runtime writes — the owned lane, or NULL
 * Lane memory is never freed while the instance lives (the remote-UI snapshot
 * reads lanes from a worker thread): once owned, a lane stays with its
 * container (a clear re-initialises it in place), and every lane is freed by
 * destroy_instance (lane_pool_shutdown walks the instance's all-list). */
typedef struct {
    drum_lane_t *lane_p[DRUM_LANES];   /* never NULL once made by drum_clip_new */
    uint32_t real_mask;                /* bit l = lane l is owned (not the shared empty lane) */
    uint16_t empty_loop_cycle;         /* Iter counter every unowned lane shares (render) */
} drum_clip_t;

/* One lane's memory, as the pool hands it out. The links live OUTSIDE the
 * lane, so recycling never writes a byte a reader of the lane can see. */
typedef struct lane_blk {
    struct lane_blk *all_next;         /* every block the instance owns: freed at destroy */
    struct lane_blk *free_next;        /* the SPI thread's free stack */
    drum_lane_t lane;
} lane_blk_t;

#define LANE_RING          128         /* feeder -> SPI ring, power of two */
#define LANE_SPARE_TARGET  96          /* spares the feeder keeps ready (~1.5 MB) */

/* One drum lane's Undo / Redo image: its first 256 steps, its settings and,
 * of a lane no longer than that, its notes (a grown one's are in its block
 * with the rest of it: dsnap_blk_put). */
typedef struct {
    uint8_t  steps[SEQ_STEPS];
    uint8_t  step_notes[SEQ_STEPS][8];
    uint8_t  step_note_count[SEQ_STEPS];
    uint8_t  step_vel[SEQ_STEPS];
    uint16_t step_gate[SEQ_STEPS];
    int16_t  note_tick_offset[SEQ_STEPS][8];
    uint8_t  step_iter[SEQ_STEPS];
    uint8_t  step_random[SEQ_STEPS];
    uint8_t  step_ratchet[SEQ_STEPS];
    uint16_t length;
    uint16_t loop_start;
    /* The lane's grid: an Import MIDI sets it, so undo has to put it back or the
     * restored hits are rebuilt on the import's grid and play at the wrong speed. */
    uint16_t ticks_per_step;
    uint8_t  active;
    /* Per-lane playback direction + reverse style snapshot so drum-clip
     * bake/undo restores K5 Dir and AltMode RvSt back to pre-bake values. */
    uint8_t  playback_dir;
    uint8_t  playback_audio_reverse;
    drum_pfx_params_t pfx_params;
    uint16_t note_count;
    note_t   notes[MAX_NOTES_PER_CLIP];    /* the first note_count of them written */
} drum_rec_snap_lane_t;

/* A drum row's undo image. Only lanes that own data take a block: NULL in a
 * track that has a clip means "the shared empty lane". */
typedef struct drum_snap_blk {
    drum_rec_snap_lane_t  s;
    struct drum_snap_blk *next;
} drum_snap_blk_t;
typedef struct {
    drum_snap_blk_t *lane[NUM_TRACKS][DRUM_LANES];
    uint8_t has_clip;   /* bit t: track t had a drum clip on this row */
    uint8_t failed;     /* bit t: out of memory, or not taken; a restore leaves track t alone */
    uint8_t only;       /* the tracks it was taken of (its Redo image takes the same) */
    /* a grown lane, whole: in rub block gk-1 of its side (0: not grown),
     * gcap steps; ng blocks taken; bad: a grown lane found no block (the
     * step is refused whole, never half restored) */
    uint16_t gk[NUM_TRACKS][DRUM_LANES];
    uint32_t gcap[NUM_TRACKS][DRUM_LANES];
    uint16_t ng;
    uint8_t  bad;
} drum_row_snap_t;
#define DRUM_SNAP_RING 256   /* power of two */

/* A POST track's notes on their way INTO its MIDI FX module (fx_post), per
 * pitch: when the note-on is due (a swung note is held back as the clip's
 * own effects would hold it), and when its note-off is (its gate). Kept apart
 * from the effects' own records (pfx.active_notes), which hold what the
 * module sends BACK -- a chord module gives the root back on the same pitch.
 * Serviced once a block (post_raw_service). Runtime only. */
typedef struct {
    uint64_t on_time[128];   /* when it entered: its gate counts from here */
    uint64_t gate[128];      /* a sequenced note's own gate in samples (0 = the track's) */
    uint64_t on_at[128];     /* 0 = sent; else the parked note-on's time */
    uint64_t off_at[128];    /* 0 = none; else when its note-off goes in */
    uint64_t park[128];      /* how long its note-on was held: its note-off waits as long */
    uint8_t  vel[128];
    uint8_t  held[128];      /* 1 = sounding in (or bound for) the module */
    uint8_t  lane_pitch[DRUM_LANES]; /* a drum lane's note in the module, + 1 (0 = none) */
    uint8_t  pending;        /* some on_at / off_at is set */
    /* What came BACK: the module's notes, per pitch, the lane each plays on
     * (+ 1; 0 = none), so its note-off finds the same lane however the map
     * moved in between. */
    uint8_t  ret_lane[128];
    /* What the track's own output has sounding at its destination, counted
     * at the emitters (pfx_emit, drum_pfx_emit) while the module is in, and
     * where that is (one place). A stop, a panic, the module switched off or
     * a route change closes exactly these, there -- the returned notes'
     * records are wiped by those paths, and nothing else would. */
    uint8_t  out[128];
    uint8_t  out_route, out_slot, out_ch;
    /* ...closed at the next render (a set_param-context send does not release
     * a Move voice): the pitches, and where they sounded. */
    uint8_t  flush[128];
    uint8_t  flush_any, flush_route, flush_slot, flush_ch;
    /* Counters (wrap freely): note-ons sent into the module, note-ons it
     * handed back, and note-ons a Live Merge / print captured on the track.
     * Read as tN_post_diag; they localise a lost note to a stage. */
    uint32_t n_sent, n_back, n_captured;
} post_raw_t;

typedef struct {
    uint8_t   channel;              /* MIDI channel 0-3 */
    clip_t   *clips;                /* CLIP_SLOTS long, inside inst->clip_map */
    uint8_t   active_clip;          /* clip currently active */
    int8_t    queued_clip;          /* next clip to launch at bar boundary (-1 = none) */
    uint16_t  current_step;
    uint8_t   note_active;
    /* Per-note deferred dispatch: notes with positive tick_offset fired mid-step */
    uint8_t   step_dispatch_mask;       /* bit N set = note index N not yet fired this step */
    uint8_t   step_dispatch_tick[8];    /* tick_in_step to fire each pending note */
    /* Lookahead: notes of the NEXT step already fired early (negative offset) */
    uint8_t   next_early_mask;          /* bit N set = note N of next step fired early */
    uint16_t  pending_gate;             /* effective gate stored at note-on */
    uint16_t  gate_ticks_remaining;     /* countdown to note-off; decrements every tick */
    uint8_t   pending_notes[8];         /* notes fired at note-on; matched at note-off */
    uint8_t   pending_note_count;       /* how many entries in pending_notes are valid */
    play_fx_t pfx;
    uint8_t   pad_octave;           /* live pad root octave (0-8, default 3) */
    /* Track transpose: a semitone offset on EVERYTHING this track plays, live
     * and sequenced, applied once on the way out — so it lands the same however
     * the track is routed (Schwung slot, Move instrument, MIDI out, or another
     * track's instrument). ±24, the usual synth range.
     *
     * Deliberately applied in raw semitones and NOT scale-aware: a transpose
     * that silently snapped to the current scale would stop being a transpose.
     * Key/Scale and the conductor already own the scale-degree world.
     *
     * ⚠ Drum tracks get it too, on purpose — it is how you match an external
     * device whose drum map sits in a different note region. On an internally
     * routed drum track it will re-map which sounds the pads fire while the
     * on-screen kit names still describe the untransposed mapping, because the
     * offset is applied downstream of the pad model. That is the honest cost of
     * one offset serving both cases. */
    int8_t    transpose;            /* -24..+24 semitones, 0 = off */
    uint8_t   pad_mode;             /* PAD_MODE_MELODIC_SCALE = 0 */
    uint8_t   pa_seq_resync;        /* tr->pfx was reloaded from the clip: sequencer lanes re-send */
    uint8_t   stretch_blocked;      /* 1 if last compress was blocked by collision */
    uint8_t   recording;            /* 1 = actively recording (overdub) into active clip */
    uint8_t   clip_playing;         /* 1 = clip is actively running */
    uint8_t   will_relaunch;        /* 1 = was playing; restarts when transport plays */
    uint8_t   pending_page_stop;    /* 1 = stop at next main clock bar boundary (global_tick%16==0) */
    /* Groove: notes already played AHEAD of their tick, so the tick itself
     * does not play them again. `due` is the master tick they belong to. */
    struct { uint32_t due; uint16_t ni; uint8_t lane; uint8_t clip; } early_tok[GROOVE_TOK_MAX];
    uint8_t   early_tok_n;
    note_index_t nidx;            /* notes by section, for the clip playing */
    uint8_t   record_armed;         /* 1 = set recording=1 atomically when queued clip launches */
    uint8_t   recording_pending_page; /* 1 = set recording=1 at next bar boundary (global_tick%16==0) */
    uint8_t   recording_adaptive_arm; /* 1 = at recording_pending_page fire, reset playhead to loop_start
                                       *     (adaptive-mode arms only — fixed-mode records mid-page) */
    /* Steps recorded in the current recording pass; cleared on clip wrap so they play
     * back starting from the next loop (not the pass they were recorded on). */
    uint8_t   live_recorded_steps[32]; /* 256-bit mask: 1 bit per step */
    /* Note-centric recording: in-flight note-ons awaiting note-off for gate capture */
    struct { uint8_t pitch; uint32_t tick_at_on; int16_t groove_shift; /* what un-grooving moved the note-on by; the release moves with it */
             uint8_t clip; uint32_t abs_on; /* the clip it went into, and when on the master clock: a song may move on before the release */ } rec_pending[10];
    uint8_t  rec_pending_count;
    /* Open notes recorded from the instrument's MIDI effect (slot_fx_note),
     * waiting for their note-off to set the length. Its own table, never
     * rec_pending: that one is closed by PITCH when a pad is released, and a
     * pad and a generated note can share a pitch. */
    struct { uint8_t pitch; uint32_t tick_at_on; int16_t groove_shift; } fx_pending[16];
    uint8_t  fx_pending_count;
    /* Note-centric playback: per-note gate countdown (render state, not persisted) */
    struct { uint8_t pitch; uint16_t ticks_remaining; uint8_t lane_idx; uint8_t src_pitch; } play_pending[PLAY_PENDING_MAX];
    uint8_t  play_pending_count;
    /* A written-in copy's notes of no strike (FL_PAD_OWN: an echo's, an
     * arpeggio's) sounding, each ended when its count runs out, as the queue
     * and the arpeggiator end them live: past every strike rule and the
     * arpeggiator (own_push). Runtime only. */
    struct { uint8_t pitch, when; uint16_t ticks; } own_pending[OWN_PENDING_MAX];
    uint8_t  own_pending_count;
    /* Song: notes still sounding from an earlier section. Same countdown as
     * play_pending, but no clip owns them any more (song_carry_*).
     * Runtime only, empty without a song. */
    struct { uint8_t pitch; uint16_t ticks_remaining; uint8_t lane_idx; uint8_t baked; } carry[SONG_CARRY_MAX];
    uint32_t song_origin;    /* SONG_ORIGIN_TICKS. Runtime only. */
    /* Where the clip playing is, whoever launched it: it is master tick −
     * rec_origin ticks from its top, as the song's own placement counts
     * (track_launch_at sets it for every kind of launch; a transport start
     * zeroes it, every clip then starting at the clock's 0). What a song
     * recording reads a track's place off (seq8_song_sq.c). Runtime only. */
    uint32_t rec_origin;
    uint8_t  carry_count;
    /* v=34 Ratchet: deferred note-on schedule for step_ratchet sub-hits 1..r-1.
     * Each tick, ticks_until_fire decrements; at 0 the sub-hit fires (note-on +
     * push to play_pending for its own gate countdown) and the slot is dropped.
     * lane_idx = 0xFF means melodic track (calls pfx_note_on); else drum lane. */
    struct {
        uint8_t  pitch;
        uint8_t  vel;
        uint16_t ticks_until_fire;
        uint16_t gate;
        uint8_t  lane_idx;
        uint8_t  has_park;   /* table groove: sub-hits wait as long as the step's first hit did */
        uint64_t park;
        uint8_t  xon, xrev;  /* a Slicer step's own sound, for each sub-hit (au_track_t.nm_*) */
        int8_t   xsemi;
        uint8_t  xstart, xlen;
        uint8_t  xvg;        /* ...its level, % (a ROLL repeat's) */
        uint8_t  pre;        /* the recorder: struck before the span it records */
        uint8_t  wri;        /* a written-in copy's strike: it ends only its own lane's note */
    } ratchet_pending[24];
    uint8_t  ratchet_pending_count;
    /* Per-track tick position within current step; wraps at cl->ticks_per_step */
    uint32_t tick_in_step;
    /* Atomic render-state snapshot for set_param timing reads */
    uint32_t current_clip_tick;     /* current_step * TPS + tick_in_step; written each render tick */

    /* Drum mode: 16 clips, each containing 32 monophonic lanes.
     * Active when pad_mode == PAD_MODE_DRUM. active_clip/queued_clip/clip_playing
     * apply to drum_clips[] exactly as they do to clips[] in melodic mode. */
    drum_clip_t *drum_clips[CLIP_SLOTS];
    /* Per-lane pfx runtime state (monophonic delay chains, not persisted as live runtime). */
    drum_pfx_t drum_lane_pfx[DRUM_LANES];
    /* Per-lane render-state tick counters (not persisted; reset on transport play/clip launch). */
    uint16_t drum_current_step[DRUM_LANES];
    uint32_t drum_tick_in_step[DRUM_LANES];
    /* Per-pass accumulation detector for Rpt1/Rpt2 recording: tracks the last
     * clip-step rs we wrote in this recording pass. -1 = none. On the first
     * fire of a new lane-step in a pass we obey the existing write-once gate;
     * on subsequent fires of the same lane-step (sub-step repeats) we
     * accumulate notes into the step with their sub-step offsets (InQ Off only). */
    int16_t  drum_last_rec_step[DRUM_LANES];
    /* Per-lane recording pending state (runtime only, not persisted). */
    uint32_t drum_rec_pending_tick[DRUM_LANES];
    uint16_t drum_rec_pending_step[DRUM_LANES];
    uint8_t  drum_rec_pending_active[DRUM_LANES];
    uint8_t  drum_rec_pending_clip[DRUM_LANES];   /* as rec_pending: the clip, and the master tick of the press */
    uint32_t drum_rec_pending_abs[DRUM_LANES];
    /* Per-lane mute/solo bitmasks (persisted). bit l = lane l. */
    uint32_t drum_lane_mute;
    uint32_t drum_lane_solo;
    /* The note each lane plays, for EVERY clip of the track (Session clips,
     * song rows, copies): one per lane, default DRUM_BASE_NOTE + l. Persisted
     * as t%dl%dmn (sparse); see seq8_state.c for the older per-clip keys. */
    uint8_t  drum_lane_note[DRUM_LANES];
    /* TRACK ARP — per-track live arpeggiator, first stage of pfx chain.
     * Intercepts live pad + external MIDI note-on/off only; sequenced notes
     * bypass tarp and enter pfx_note_on directly. Bypassed on drum tracks. */
    arp_engine_t tarp;
    uint8_t      tarp_on;       /* K1: 0=bypassed, 1=enabled */
    uint8_t      tarp_latch;    /* K8: 0=release clears held, 1=latch keeps running */
    uint8_t      tarp_sync;     /* 0=free (fires immediately), 1=sync to next rate boundary */
    uint8_t      tarp_physical; /* runtime: physical keys currently held (not persisted) */
    /* Phase 1 / Bundle 2A: mirror of JS S.activeDrumLane[t]. JS pushes via
     * tN_active_drum_lane on every assignment site (8 in ui.js + init + sidecar
     * restore). on_midi reads it in drum_pad_event to fire the active lane's
     * note for vel-pad preview. Runtime, not persisted — JS sidecar owns
     * persistence for activeDrumLane. */
    uint8_t      active_drum_lane;
    /* Phase 1 / Bundle 2C-Rpt2: mirror of JS S.drumLanePage[t]. JS pushes
     * via tN_drum_lane_page on every page change (Up/Down arrow on drum
     * track + init + sidecar restore). on_midi reads it in drum_pad_event
     * to translate a left-half padIdx → absolute drum lane index (mirror
     * of JS drumPadToLane formula: page*16 + row*4 + col). Runtime, not
     * persisted. */
    uint8_t      drum_lane_page;
    /* Phase 1 / Bundle 2A: mirror of JS S.drumPerformMode[t] (0=NORMAL,
     * 1=Rpt1, 2=Rpt2). JS pushes via tN_drum_perform_mode whenever it
     * cycles (2 sites in ui.js). drum_pad_event reads this to decide
     * whether to fire vel-pad preview — Rpt modes use JS-side rate/lane
     * pad classification today (Bundle 2C will replace). Gating on this
     * mirror instead of drum_repeat_active fixes the first-hit double
     * trigger: drum_repeat_active flips AFTER the rate-pad set_param
     * processes, but mode is set BEFORE the user can press any rate pad,
     * so on_midi sees the right state. */
    uint8_t      drum_perform_mode;
    uint8_t      track_vel_override; /* TRACK K5: 0=Global, 1-127=absolute, 128=Live */
    /* Drum Repeat: gate mask, vel scale, nudge (per-lane, persisted) */
    uint8_t drum_repeat_gate[DRUM_LANES];         /* 8-step bitmask; bit s=step s; default 0xFF */
    uint8_t drum_repeat_gate_len[DRUM_LANES];     /* gate cycle length 1-8; default 8 */
    uint8_t drum_repeat_vel_scale[DRUM_LANES][8]; /* step vel: 1..127 absolute, 0 unused, 255 = Thru (default; pass held-pad vel). Name kept for state compat */
    int8_t  drum_repeat_nudge[DRUM_LANES][8];     /* -50..50 pct, default 0 */
    /* Repeat engine (runtime, not persisted) */
    uint8_t  drum_repeat_active;
    uint8_t  drum_repeat_lane;
    uint8_t  drum_repeat_rate_idx;
    uint8_t  drum_repeat_vel;
    uint8_t  drum_repeat_step;
    uint32_t drum_repeat_phase;
    /* Phase 1 / Bundle 2C: latched-flag mirror for audio-thread unlatch detection.
     * JS owns the latch decision (engages on Loop-held press) and pushes
     * `tN_drum_repeat_latched 1` as a one-shot edge after start; the helper
     * `drum_repeat_start_internal` defensively clears this to 0 on every
     * start so JS only ever needs to push the 1-edge. drum_pad_event reads
     * this on rate-pad re-press to detect "unlatch tap" synchronously on
     * the audio thread, eliminating the JS-tick race that could otherwise
     * fire one extra repeat at fast rates. Stock Schwung: harmless flag
     * that nothing reads (drum_pad_event never reached). */
    uint8_t  drum_repeat_latched;
    /* Repeat 2 engine: multi-lane simultaneous repeat (runtime, not persisted) */
    uint32_t drum_repeat2_active;          /* bitmask: bit l = lane l held in Rpt 2 */
    uint8_t  drum_repeat2_rate_idx[DRUM_LANES]; /* per-lane rate index 0-7 */
    uint8_t  drum_repeat2_step[DRUM_LANES];     /* per-lane gate mask step 0-7 */
    uint32_t drum_repeat2_phase[DRUM_LANES];    /* per-lane phase within step */
    uint8_t  drum_repeat2_vel[DRUM_LANES];      /* per-lane velocity in Rpt 2 */
    /* Phase 1 / Bundle 2C-Rpt2: per-lane latched-flag bitmask. JS pushes
     * the 1-edge via tN_drum_repeat2_lane_latched <lane> 1 immediately
     * after a Loop-held lane-pad press; _lane_on_internal defensively
     * clears the lane's bit at entry so JS never needs to push the
     * 0-edge. drum_pad_event reads the bit to detect re-tap-to-unlatch
     * synchronously on the audio thread. */
    uint32_t drum_repeat2_latched_lanes;
    /* Per-track drum input quantize (persisted) */
    uint8_t  drum_inp_quant;    /* 0=Off, 1-8 = index into DRUM_INQ_TICKS */
    uint8_t  drum_repeat_sync;  /* 1=first fire snaps to rate grid via arp_master_tick; 0=instant. Per-track. */
    /* Pending sync flags (runtime, not persisted): repeat waits for InQ boundary */
    uint8_t  drum_repeat_pending;
    uint32_t drum_repeat2_pending;  /* bitmask: bit l = lane l pending InQ sync */
    /* Per-clip pad-pressure aftertouch automation (melodic clips; persisted).
     * NULL = none recorded: read through at_r(), write through at_w(). A block
     * stays with its clip once made; the save worker may be reading it. */
    at_auto_t *clip_at_auto[CLIP_SLOTS];
    /* Last AT value sent per lane slot during playback; 0xFF = force resend.
     * Indexed by lane slot of the currently-playing clip; reset on play + clip change. */
    uint8_t   at_last_sent[AT_MAX_LANES];
    uint8_t   at_last_clip;   /* active_clip the at_last_sent[] cache reflects */
    /* Param automation's LANE CLOCK (audio-thread owned): how many times the
     * active clip's playhead has wrapped since play, and the last clip tick
     * seen — so an entry with a RATE below x1 spans several clip cycles (a
     * lane at /2 plays over two). See pa_entry_tick. */
    uint32_t  pa_cycle;
    uint32_t  pa_last_ct;
    /* ...and the clip length that tick wrapped in, so a read off the audio
     * thread (tN_cC_pa_pos) can place every lane where playback last did. */
    uint32_t  pa_last_clip_ticks;
    uint32_t  pa_last_abs;      /* pa_lane_abs at that tick (cycled lanes) */
    /* Where every CYCLED lane (a lane with its own Loop) on this track counts
     * from, on the master clock: 0 = the song (Play), or the master tick of a
     * launch at Launch 1-bar — which restarts EVERYTHING from its beginning
     * (Josh, 2026-09-26: "1bar needs to restart at the beginning for
     * EVERYTHING.  any other setting launches in step with song for
     * EVERYTHING"). */
    uint32_t  pa_origin;
    /* The AUTOMATION bank's selected lane (tN_pa_view), for its playhead: the
     * pool slot + 1 and the target id + 1 (0 = none — so a calloc'd instance
     * views nothing), and the lane tick playback last evaluated it at, written
     * by pa_playback_scan (AUDIO THREAD; one aligned word) and reported in
     * state_snapshot. Display only. */
    uint16_t  pa_view_slot;
    uint16_t  pa_view_target;
    int32_t   pa_view_lt;
    /* Last poly-AT pressure value received via tN_live_at. Replayed on every
     * arp/TARP step so new voices spawn with the pressure currently being
     * applied (without this, holding pressure steady means no AT stream and
     * each new arp voice starts at 0). 0 = no replay (after release or fresh
     * track). Channel-pressure mode doesn't need this — the synth's channel
     * AT register holds the value. */
    uint8_t   last_poly_at_press;
    /* Pitches sounding from tN_audition (Import MIDI's preview), one bit each,
     * so `alloff` can release exactly those and nothing a pad holds. Runtime
     * only — never persisted. */
    uint8_t   audition_held[16];
    /* …and, per pitch, the drum lane it sounded on (0xFF = melodic), so its
     * release goes where its start went even if the lane map or the track's
     * type changed in between. */
    uint8_t   audition_lane[128];
    /* The track's MIDI FX module is POST (tN_fxpost), on any kind of track:
     * the module runs FIRST. What the track plays -- the clip, LIVE ARP, note
     * repeat, the pads -- goes into its own chain slot raw (post_raw_*: the
     * note's length already decided, its swing already applied), the slot
     * hands the module's whole output back (chain key `midi_fx_host_route`,
     * which the UI turns on with this), and post_handback plays that through
     * the track's own effects (NOTE FX, HARMZ, MIDI delay, SEQ ARP) to where
     * the track's notes go, past the module (via_slot_divert). A Move or MIDI
     * track borrows its parked slot this way. Set by the UI while a MIDI FX is
     * loaded at Post; saved with the project (t%d_fo). */
    uint8_t   fx_post;
    post_raw_t post;
    /* The track's MIDI FX module is PRE (tN_fxpre): what is PLAYED goes
     * through it and its output is what is heard, captured and recorded; what
     * the clip plays back skips it. Played notes are caught at live_note_on /
     * live_note_off and sent into the track's own slot (whose
     * `midi_fx_host_route` the UI turns on with this); the slot hands the
     * effect's output back to pre_handback, which plays it through
     * live_note_on as if it had been played, and records it. Every emission
     * then skips the effect: on a Schwung track it goes to the slot DIRECT
     * (move_host_ext_v1_t.midi_send_slot_direct), on Move / MIDI straight out.
     * Saved with the project (t%d_fp). */
    uint8_t   fx_pre;
} seq8_track_t;

/* What makes a track the MIDI / drum / Conductor track it was before it
 * became an Audio track (FLATTEN'S UNDO, seq8_convert.c flat_begin): its
 * clips ride the ordinary undo slots; these are the rest the conversion
 * resets. The field names are the track's own. */
typedef struct {
    uint8_t      pad_mode;
    int8_t       transpose;
    uint8_t      fx_pre, fx_post;
    uint8_t      route;
    uint8_t      lane_route[DRUM_LANES];
    arp_engine_t tarp;
    uint8_t      tarp_on, tarp_latch, tarp_sync;
    uint32_t     drum_lane_mute, drum_lane_solo;
    uint8_t      drum_lane_note[DRUM_LANES];
    uint8_t      active_drum_lane, drum_perform_mode;
    uint8_t      drum_repeat_gate[DRUM_LANES];
    uint8_t      drum_repeat_gate_len[DRUM_LANES];
    uint8_t      drum_repeat2_rate_idx[DRUM_LANES];
    uint8_t      drum_repeat_vel_scale[DRUM_LANES][8];
    int8_t       drum_repeat_nudge[DRUM_LANES][8];
    uint8_t      au_layout, au_cond;     /* a Slicer's (au_track_t): its slot rides undo_slc */
    uint8_t      au_in_len, au_in_ovr;   /* an Audio track's INPUT Length / Overdub (au_track_t) */
} flat_keep_t;
/* 256 steps of mask: a grown clip's steps past them are not marked (no reader needs them) */
#define LRS_SET(tr, s)  do { if ((unsigned)(s) < SEQ_STEPS) (tr)->live_recorded_steps[(s)>>3] |= (uint8_t)(1u<<((s)&7)); } while (0)
#define LRS_TEST(tr, s) ((unsigned)(s) < SEQ_STEPS && ((tr)->live_recorded_steps[(s)>>3] & (1u<<((s)&7))))

/* The MIDI browser's in-time preview (it began as the phrase library's): a
 * part swapped into one clip, or into one or
 * several drum lanes, in place of what they hold, on the next beat, and the
 * originals put back when the preview ends. `held` are the lanes the phrase is
 * in now, each with its original in `backup`; `staged` the phrase waiting for
 * its beat. A new staging may name other lanes: on its beat the new lanes go
 * in and the lanes it no longer names come back, together. A grown clip's
 * block moves into its backup and back (clip_hand_over). Nothing here is
 * saved: the serializer reads `backup` for a previewed clip (aud_saved_clip),
 * so a save mid-preview writes the original. */
#define AUD_MAX_LANES 8
typedef struct {
    uint8_t  active;          /* the phrase is in the clip now (n > 0) */
    uint8_t  pending;         /* 1 = swap `staged` in, 2 = restore every `backup` — at the next beat */
    uint8_t  track, clip;
    uint8_t  n;                             /* lanes held */
    uint8_t  lanes[AUD_MAX_LANES];          /* 0xFF = the melodic clip, else a drum lane */
    uint8_t  sn;                            /* lanes staged */
    uint8_t  slanes[AUD_MAX_LANES];
    clip_t   backup[AUD_MAX_LANES];
    clip_t   staged[AUD_MAX_LANES];
} audclip_t;

typedef struct {
    float        sample_rate;
    uint32_t     block_count;
    FILE        *log_fp;

    audclip_t    aud;
    seq8_track_t tracks[NUM_TRACKS];
    uint8_t      active_track;

    /* Remote-UI (piano-roll) selection + change revision. The browser sets the
     * snapshot target via tN_cC_ruisel; rui_rev bumps on any clip/param edit so
     * the browser can cheaply detect device-side changes. lane = -1 for melodic. */
    uint8_t  rui_sel_track;   /* 0..NUM_TRACKS-1 */
    uint8_t  rui_sel_clip;    /* 0..NUM_CLIPS-1 */
    int16_t  rui_sel_lane;    /* -1 melodic, 0..DRUM_LANES-1 drum */
    uint32_t rui_rev;         /* monotonic edit counter (REMOTE-edit signal for the
                               * on-device JS: a bump makes it re-read rui_dirty
                               * clips — never bumped by local recording, see
                               * rui_content below) */
    uint32_t rui_content_rev; /* monotonic CONTENT counter (browser-facing):
                               * superset of rui_rev — bumped on EVERY content
                               * change incl. local recording / arp record /
                               * state load. Drives the rui_poll digest + the
                               * "state" snapshot rev so the browser re-pulls,
                               * WITHOUT triggering the device JS resync
                               * machinery (whose full-sync fallback is the
                               * 4.3s frozen-tick hazard). */
    uint64_t rui_frames;      /* free-running rendered-frames counter (device clock
                               * for remote-UI playhead timestamps). Survives
                               * state_load (field-wise parse, no memset); resets
                               * ONLY on full re-instantiation — the browser detects
                               * the backward devms jump and re-learns its offset. */
    uint32_t rui_live_sig;    /* fingerprint of the session state the browser grid
                               * shows (transport, each track's active / queued /
                               * playing clip, mute, solo, route) — see
                               * rui_live_check. A change bumps rui_content_rev. */
    uint64_t rui_play_ms;     /* devms of the last block rendered while PLAYING.
                               * The stopped rui_play carries it +1 as its order
                               * key: later than every playing snapshot sent
                               * before the stop, frozen while stopped (so the
                               * idle snapshot stays byte-stable). Without it a
                               * playing snapshot delivered after the stop
                               * restarted the browser's playhead for good. */

    /* Targeted re-sync accumulator: which clips changed since the on-device JS
     * last read `rui_dirty`. A bumped rui_rev tells JS "something changed"; the
     * dirty list tells it WHICH (t,c) to re-read, so a single-clip edit costs a
     * few get_params instead of a full 128-clip syncClipsFromDsp() (~1,540
     * round-trips ≈ 4.3 s frozen tick). `full` = scope unknown / overflow /
     * mixed drum+melodic → JS falls back to a full sync. Read-and-cleared by the
     * `rui_dirty` get_param. rui_mark() records a clip; rui_touch() sets full. */
#define RUI_DIRTY_MAX 8
    uint8_t  rui_dirty_full;                 /* 1 = JS must do a full re-sync */
    uint8_t  rui_dirty_n;                    /* # entries in the (t,c) list */
    uint8_t  rui_dirty_t[RUI_DIRTY_MAX];     /* touched track per entry */
    uint8_t  rui_dirty_c[RUI_DIRTY_MAX];     /* touched clip  per entry */

    /* The browser's asks to the device UI, and its answers (seq8_remote.c).
     * Not saved. Each text twice: the snapshot reads one while the other is
     * written. */
#define RASK_RING 8
#define RASK_LEN  256                        /* what one browser write carries */
#define RANS_LEN  512
#define RCAT_LEN  12288
    uint32_t rask_n;                         /* asks taken since create */
    char     rask[RASK_RING][RASK_LEN];
    uint8_t  rans_at, rbusy_at, rcat_at;
    char     rans[2][RANS_LEN], rbusy[2][RANS_LEN], rcat[2][RCAT_LEN];
    /* A small picture of each clip the song plays, for its timeline there
     * (seq8_song_remote.c): redrawn a few notes' worth a snapshot. */
#define RPIC_W 32
    char     rpic[NUM_TRACKS][CLIP_SLOTS][RPIC_W];
    uint32_t rpic_rev;                       /* the content rev this round draws */
    uint16_t rpic_at, rpic_left;             /* next one, and how many to go */

    /* Phase 1 / Bundle 2C-Rpt2: global Delete-held flag. JS pushes the
     * edge via a single `t0_delete_held` set_param on every Delete CC
     * edge (per-track-shaped key, but read here at instance level —
     * Delete is a global modifier). drum_pad_event returns 1 at top
     * when set, so on_midi does NOT classify the pad press; mirrors
     * JS's "bail on Delete-held" branches in the drum-mode pad handlers.
     *
     * Why one push, not 8: a tight for-loop fan-out of 8 tN_* writes
     * within one onMidiMessage callback was empirically observed to
     * coalesce (only the last N landed) — likely a host queue depth
     * limit on rapid same-shape pushes. Single push is reliable.
     *
     * Scope today is Delete only. Shift / Copy / Mute / Capture also
     * gate JS-side pad handlers and would need similar mirrors when
     * porting more pad logic into on_midi; see parked memory
     * project-modal-pad-interception-regression. Generalizing to a
     * `modal_pad_block` bitmask at that point is straightforward. */
    uint8_t      delete_held;

    /* Shared transport — all tracks run on the same timing grid */
    uint8_t  playing;
    uint32_t tick_accum;
    uint32_t tick_threshold;        /* sample_rate * 60 */
    uint32_t tick_delta;            /* MOVE_FRAMES_PER_BLOCK * BPM * PPQN */
    uint32_t master_tick_in_step;     /* drives global_tick and launch-quant at master 1/16 boundary */
    uint32_t global_tick;             /* steps elapsed since transport play; bar boundary = global_tick % 16 == 0 */
    uint32_t arp_master_tick;         /* free-running master tick for SEQ ARP; advances even while stopped, resets on transport play / count-in fire */
    int      emit_bypass_swing;       /* set to 1 around live-tap emissions; pfx_send/drum_pfx_send skip swing when nonzero */
    int      pre_returning;           /* 1 while pre_handback plays a PRE effect's output: live_note_on/off must not send it back in */
    int      post_returning;          /* 1 while post_handback plays a POST module's output: it goes through the track's effects, not back into the module */
    uint8_t  note_skey;               /* the next pfx_note_on is a written-in copy's note struck by its key (FL_PAD_KEY); read once */
    uint8_t  note_own;                /* ...or one of no strike (FL_PAD_OWN: an echo's, an arpeggio's): read once */
    uint8_t  note_slane;              /* the next drum_pfx_note_on: a written-in copy's note's pad[1] (FL_PAD_*: the lane it played on); read once */
    uint8_t  note_gen_n;              /* ...and the pitches that strike made, as they sound (its NOTE FX in them): read once */
    uint8_t  note_gen[MAX_GEN_NOTES];
    uint8_t  in_tick;                 /* inside render's per-tick loop: a Move note-off sent now is heard */
    /* THE RECORDER (seq8_record.c): a song job playing a scratch copy of
     * track rec_t through the real engine, faster than real time. While
     * rec_on, that track's slot holds the copy and what it sends is captured
     * (rec_emit), never sent. rec_tag: the key of the strike sending now. */
    uint8_t  rec_on, rec_t;
    uint16_t rec_tag;
    uint8_t  rec_pre;                 /* ...what is sent now comes from before the span it records (a leftover) */
    uint16_t rec_off;                 /* ...what a note-off sent now ends (seq8_record.c REC_OFF_*: kind << 8 | key) */
    int      in_queue_drain;          /* set inside pfx_q_fire/drum_pfx_q_fire so re-entered pfx_send/drum_pfx_send skip the swing block (preserving arp/looper/merge hooks but preventing re-queue) */
    lead_ev_t lead_q[LEAD_RING];      /* THE LEAD: what is held LEAD_BLOCKS (lead_hold) */
    lead_pa_t lead_pa[LEAD_PA_RING];  /* the held parameter writes' words */
    uint32_t lead_pa_head;            /* lead_pa: next free (freed in order with lead_q) */
    uint32_t lead_pa_tail;
    uint32_t lead_head, lead_tail;    /* lead_q: head the writer's, tail the drain's (one thread) */
    uint32_t lead_full;               /* sends that found lead_q full and went at once (should stay 0) */
    int      lead_draining;           /* 1 inside lead_drain: what it sends is never held again */
    uint8_t  lead_off;                /* 1 = no lead at all: the tests that pin the engine's own timing (the lead is test_move_lead's) */
    int      lead_rendering;          /* 1 inside the render: only what the sequencer plays there is held (a set_param handler's sends — stop, panic, a load — go at once) */
    uint64_t swing_step_delay_offbeat;/* offbeat-step swing offset in samples; kept current independent of which step we're on so schedule-time swing helper doesn't recompute */

    /* ---- Clock-follow sync (Tier-1) ----------------------------------------
     * When clock_follow_on, the playhead advances from Move's incoming MIDI
     * clock (0xF8, 24 PPQN → +PPQN/24 master ticks each) instead of the
     * internal sample-counted accumulator. Transport follows Move's
     * 0xFA/FB/FC plus clock-staleness (hybrid detection, mirroring the host's
     * chain_get_clock_status). Default 0 = unchanged internal free-run.
     *
     * The clock_follow_on bool is deliberately the ONLY mode discriminator the
     * two seam helpers (seq8_clock_advance / seq8_tick_due) consult, so a later
     * 3-way Internal/Sync/Auto enum drops in by widening this field without
     * touching the call sites. */
    uint8_t  clock_follow_on;          /* 0 = internal free-run (default), 1 = follow Move's MIDI clock */
    int32_t  ext_tick_pending;        /* queued 96-PPQN master ticks from incoming 0xF8 (each clock = +PPQN/24) */
    uint8_t  ext_transport_running;   /* davebox's view of Move's transport (0xFA/FB set, 0xFC / staleness clear) */
    uint32_t ext_sample_clock;        /* monotonic sample counter advanced each render_block (staleness time base) */
    uint32_t ext_clock_last_sample;   /* ext_sample_clock value at the most recent 0xF8 (for staleness check) */
    uint8_t  ext_clock_seen;          /* 1 once any 0xF8 has been observed since follow-mode armed (gates staleness) */
    /* Tempo capture: EMA of the inter-0xF8 sample period while following, used to
     * track Move's tempo into db's internal tick_delta + cached_bpm so the
     * stopped-state fallback runs at Move's tempo and the BPM readout stays
     * honest without manual matching. 0 = no estimate yet. */
    float    ext_clock_period_ema;    /* smoothed samples per Move 0xF8 (24 PPQN) */
    double   clock_follow_bpm_applied; /* last BPM pushed to tick_delta/cached_bpm from the estimate (change-gate) */
    /* Clock OUT: db emits realtime (0xF8/FA/FC) to external gear (cable 2 / USB-A)
     * when free-running (db is master). Suppressed while clock_follow_on (Move's
     * own MIDI Clock Out owns external sync — db relaying would double the clock
     * on the shared port). Toggle persists as "_cs"; default off. */
    uint8_t  clock_send_on;           /* 0 = no clock out (default), 1 = emit when free-running */
    uint8_t  clock_send_phase;        /* 0xF8 divider: emit every 4th 96-PPQN master tick (24 PPQN) */
    uint8_t  clock_send_was_playing;  /* db transport edge tracker for 0xFA/0xFC emission */
    uint8_t  clock_send_was_active;   /* clock-out enabled edge tracker (handles enable/disable mid-play) */
    /* Transport to the instrument slots: Start / 24-PPQN clock / Stop sent
     * through the host while db plays on its own clock, so a slot's
     * clock-driven MIDI FX (a step generator) and its synced LFOs run with
     * db's transport. Not a setting. Silent while clock_follow_on — Move's
     * transport reaches the slots from the host then. */
    uint8_t  slot_clock_phase;        /* 0xF8 divider, as clock_send_phase */
    uint8_t  slot_clock_running;      /* Start sent, Stop not yet */
    /* db's tempo as last declared to the host (the extension's set_tempo), so
     * a module asking the host for the tempo gets db's — exactly, and while
     * stopped too. 0 = none: while following Move (the host measures Move's
     * clock), and before the first block. */
    float    declared_bpm;
    /* What db last published as the session's key / scale / tempo /
     * transport (the extension's set_move_info), so modules that follow the
     * host's key follow db's. Republished only when one of them changes;
     * mi_published 0 = never (the first block publishes). */
    uint8_t  mi_published;
    int8_t   mi_key;
    uint8_t  mi_scale;
    uint8_t  mi_playing;
    float    mi_bpm;
    /* MovePlay (CC 85) inject state machine — fired from render_block (NOT
     * set_param: a set_param-context inject is unreliable). follow_play_request
     * is the desired Move transport; the drain compares it against
     * ext_transport_running (Move's assumed state) and toggles only on a
     * genuine edge, so Mute+Play / Delete+Play never poke Move. */
    uint8_t  follow_play_request;      /* desired Move transport: 1 = want running, 0 = want stopped */
    uint8_t  move_play_inject_phase;  /* 0 = idle, 1 = send press(127), 2 = send release(0) */
    int32_t  move_play_inject_wait;   /* samples to wait between press and release */
    int32_t  follow_start_timeout;     /* samples remaining to wait for Move's clock after a start inject; <=0 = inactive */
    uint8_t  follow_start_kind;        /* what to do on timeout: 0 = none, 1 = plain play, 2 = count-in */
    /* A stop asked for while our start press was already on its way to Move
     * (sent, its 0xFA not back yet): 1 = the 0xFA that answers it starts
     * nothing and toggles Move off again; 2 = that toggle waits for the press's
     * release to finish. follow_cancel_left: samples it stays armed (the start
     * wait it replaced), so a later start of Move's own is not swallowed. */
    uint8_t  follow_start_cancelled;
    int32_t  follow_cancel_left;
    /* Solo-clock fallback: if Move never starts (Link sync didn't land in the
     * window), run THIS take on a scratch internal clock at the last-known tempo.
     * Ephemeral — db's real tempo state (tick_delta/cached_bpm) is never written,
     * only read to size solo_tick_delta. Cleared on stop / real Move start.
     * Compares against the shared constant tick_threshold (= sample_rate*60). */
    uint8_t  follow_solo;             /* 1 = take is running on the scratch solo clock (clock-follow only) */
    uint32_t solo_tick_accum;         /* scratch accumulator (mirrors tick_accum) */
    uint32_t solo_tick_delta;         /* scratch per-block delta from last-known tempo */
    uint8_t  solo_fallback_pending;   /* one-shot for the JS popup; cleared on get_param("clock_follow_fallback") */
    /* Confirm-build instrumentation (Tier-1 bring-up; harmless to keep). */
    uint32_t dbg_f8_count;            /* total 0xF8 observed */
    uint16_t dbg_fa_count, dbg_fb_count, dbg_fc_count; /* transport msg counts */
    uint8_t  dbg_last_rt;             /* last realtime status byte seen */

    /* DSP-side count-in: counts down in DSP ticks; fires transport+recording when done */
    int32_t  count_in_ticks;        /* remaining ticks; 0 = inactive */
    uint8_t  count_in_track;        /* track to arm for recording on fire */
    uint8_t  count_in_song;         /* 1 = this count-in starts a song recording from Session
                                     * (song_sq): at completion the transport and the song start,
                                     * and no track's take is armed */
    uint8_t  count_in_merge;        /* 1 = this count-in starts a LIVE MERGE (not recording): at
                                     * completion, start transport + will_relaunch'd clips and let
                                     * merge_state ARMED→CAPTURING fire, but do NOT arm recording. */

    /* Metronome: clicks on quarter notes while recording/count-in is active */
    uint8_t  metro_on;              /* 0=off,1=count-in only,2=count+rec,3=always */
    uint8_t  metro_vol;             /* 0-150, default 80 */
    uint16_t metro_beat_count;      /* monotonic counter; incremented on each quarter-note beat */

    /* Metro click: DSP-side WAV playback */
    int      metro_wav_fd;
    void    *metro_wav_map;
    size_t   metro_wav_map_size;
    const int16_t *metro_wav_data;  /* points into mmap; NULL = not loaded */
    uint32_t metro_wav_frames;
    uint32_t metro_click_pos;       /* UINT32_MAX = not playing */
    uint32_t metro_wait;            /* frames before it starts (the lead: metro_click_start) */

    /* Print mode: bake chain output into step data */
    uint8_t  printing;

    /* Live Merge: multi-track real-time capture of all 8 tracks' pfx-chain
     * output into a deferred-placement buffer. User chooses the destination
     * scene row post-stop via merge_place_row. Per-track pending arrays so
     * each track's captured notes can be written to its own column at the
     * chosen row; tracks with zero captured notes are skipped at placement
     * (existing clips on those tracks at the destination row are preserved). */
#define MERGE_STATE_IDLE      0
#define MERGE_STATE_ARMED     1
#define MERGE_STATE_CAPTURING 2
#define MERGE_STATE_STOPPING  3  /* stop requested; finalize at next 16-step page boundary */
#define MERGE_STATE_CAPTURED  4  /* capture complete, waiting for placement (merge_place_row) */
    uint8_t  merge_state;
    uint32_t merge_start_abs;    /* abs master tick (global_tick*TPS + master_tick_in_step) */
    uint32_t merge_tps;          /* TPS used for captured timing (TICKS_PER_STEP for all tracks) */
    /* PRINT (Bake of a clip whose track has an active POST MIDI FX module):
     * a solo Live Merge of that track that records the module's OUTPUT (the
     * slot's hand-back, not this engine's own output, which is before the
     * module), stops itself after print_laps passes of the clip, and writes
     * the take back over print_clip. print_state: 0 idle, 1 armed (its room
     * made, then the count-in),
     * 2 printing, 3 done (the UI then bypasses the module). */
    uint8_t  print_track;        /* meaningful only while print_state != 0 */
    uint8_t  print_clip;
    uint8_t  print_state;
    uint32_t print_end;          /* the take's length, in merge ticks */
    /* OFFLINE print (seq8_bake_post.c): a bake job (bk_print) whose result
     * the host's copy of the module makes on its own thread (print_state 2
     * until it lands). */
    uint8_t  print_offline;
    uint8_t  print_err;          /* why the last print did not run / failed (0 = it did): PRINT_ERR_* */
    /* A LIVE print's take (seq8_print_live.c): captured straight into its
     * bake job's result (bk_print 2), on the heap the feeder gave it, so a
     * take is as long as the clip can grow. lp_res is the result being
     * captured into (NULL when none); lp_open the open note of each pitch
     * (an index into its notes, -1 none). */
    void    *lp_res;
    int32_t  lp_open[128];
    /* SCENE RESAMPLE (seq8_resample.c): a scene's audio through the host's
     * module take. resample_state is RS_*; the ticks are master ticks. */
    uint8_t  resample_state;
    uint8_t  resample_err;
    uint32_t resample_start_tick, resample_end_tick;
    uint32_t resample_frames;     /* the take: bars + tail */
    uint32_t resample_bar_frames; /* one bar, for the progress readout */
    uint32_t resample_done;       /* frames captured so far */
    char     resample_path[256];
    uint8_t  resample_src;        /* RS_SRC_WET (the mix) / RS_SRC_DRY (resample_slot's stem) */
    uint8_t  resample_slot;       /* the source's index: a chain slot, or (resample_move) a Move track */
    uint8_t  resample_move;       /* 1: a Move track's bus (MOVE_CAPTURE_MOVE*), not a chain slot */
    uint8_t  resample_restore;    /* put the armed clips back at the next transport stop */
    uint8_t  resample_lead_wait;  /* renders STARTING waits before capturing (LEAD_BLOCKS) */
    uint8_t  resample_hear;       /* track + 1 an export take plays muted or not (0 = none) */
    uint16_t resample_tracks;     /* bit t: track t launched for this take (rs_relaunch_once) */
    uint8_t  resample_offline;    /* this take is the host's offline take (offline_take_*) */
    uint8_t  resample_snap;       /* ...waiting for its state, snapshotted on the feeder (seq8_resample.c) */
    uint8_t  resample_rt_why;     /* RS_RT_*: why this take records in real time (0: offline, or none) */
    uint8_t  resample_prev_clip[NUM_TRACKS], resample_prev_relaunch[NUM_TRACKS];
    /* AUDIO INPUT RECORDING (seq8_audio_rec.c): the Move's input into an
     * Audio clip, as a FEED take (move_host_ext_v1_t.capture_feed). Positions
     * are frames of the render stream (ar_pos: this block's first). */
    uint8_t  ar_state, ar_err, ar_track, ar_clip;
    uint8_t  ar_fixed;            /* 1: the clip had a sample — a layer the clip's length; 0: grows to the bar */
    /* a take into a song region's clip (song_ar_ask): ar_rg SONG_AR_*, the
     * region's id, where in the region it starts and how long it is, in ticks
     * (0: a Free Shot's one pass, however long) */
    uint8_t  ar_rg, ar_rg_id;
    uint32_t ar_rg_x0, ar_rg_len;
    uint8_t  ar_stop_req;         /* Rec again: adaptive ends at the next bar, a layer punches out */
    uint8_t  ar_in_gain;          /* 0..64: the input into the take (a punch-out fades it) */
    uint16_t ar_peak;             /* the input's largest sample in the take */
    uint32_t ar_lat;              /* frames from feeding the slot to reading it back at the input */
    uint8_t  ar_replace;          /* a layer that replaces: the clip's sound out while the input is in */
    uint8_t  ar_len_bars;         /* a growing take's Length (0 = until Rec) */
    uint16_t ar_mtr_l, ar_mtr_r;  /* the input's meter: largest sample since the last read */
    /* THE INPUT, device-wide (the UI's global menu and every Audio track's
     * INPUT bank; the UI keeps and sends them, the project does not): ain_mon
     * AR_MON_* (0 Rec, 1 Off, 2 On), ain_mode 0 Stereo / 1 Mono L / 2 Mono R,
     * ain_gain dB. ar_dir_g: the direct monitor's ramp (Monitor On, no take). */
    uint8_t  ain_mon, ain_mode, ar_dir_g;
    int8_t   ain_gain;
    uint8_t  ar_mon_last1;        /* Monitor On's track: the last Audio track selected, +1 (0 = none yet) */
    int16_t  ar_dir[256];         /* this block's direct monitor, for the output (render_block_audio) */
    uint8_t  ar_dir_on;
    uint64_t ar_pos;              /* stream position of this block's first frame */
    uint64_t ar_p0;               /* the take's first frame, where it is fed (feed side) */
    uint64_t ar_total;            /* its length in frames, once its end tick has played (0 = not yet) */
    uint64_t ar_done;             /* frames handed to the host */
    uint32_t ar_start_abs, ar_ticks;    /* master tick of its start, its length in ticks */
    char     ar_path[256];
    int32_t  ar_blk[256];         /* this block's base: the track's sequenced sound (au_render) */
    int32_t  ar_ring[AR_RING * 2];      /* the base by feed position, held back for the latency */
    uint8_t  merge_solo_track;   /* 0xFF = capture all 8 tracks (scene mode); else only this
                                  * track's output is captured (Track-View single-clip merge).
                                  * Set on every merge_arm; only read while a merge is active. */
    uint32_t merge_end_abs;      /* abs tick at finalize — used to size destination clips */
    /* gate=0 while the note is still held (closed at merge_stop with the
     * elapsed tick); non-zero once the matching note-off arrived during
     * CAPTURING. Both forms are written into clips at merge_place_row time.
     * Slot count must be high enough to cover a long multi-track merge —
     * 32 was insufficient (drum-heavy passes capped after one bar). 512
     * matches MAX_NOTES_PER_CLIP. */
    struct { uint8_t pitch; uint32_t tick_at_on; uint8_t vel; uint16_t gate; } merge_pending[NUM_TRACKS][512];
    uint16_t merge_pending_count[NUM_TRACKS];
    /* The tracks the last placed Live Merge wrote on whose POST module is in
     * their output (bit t): the UI bypasses those modules, so the merged
     * clip does not play through them twice. A print bypasses its own. */
    uint8_t  merge_post_mask;
    /* LIVE MERGE on Audio tracks records their sound (seq8_merge_audio.c):
     * the paths the UI sent, the take's phase (MS_*), its tracks in stem
     * order, and after placement the tracks whose take has sound and the
     * clip they go to. */
    char     merge_stem_path[NUM_TRACKS][256];
    uint8_t  merge_stem_phase;
    uint8_t  merge_stem_lead;
    uint8_t  merge_stem_n;
    uint8_t  merge_stem_track[NUM_TRACKS];
    uint8_t  merge_stem_mask;
    uint8_t  merge_audio_mask;
    int8_t   merge_audio_row;

    /* Live pad input: global key/scale stored for state persistence */
    uint8_t  pad_key;               /* root key 0-11, default 9 (A) */
    uint8_t  pad_scale;             /* 0=Major (matches JS SCALE_NAMES index) */

    /* Transpose-on-key/scale-change — live preview + commit. Transient: NOT
     * serialized. preview_active gates both the note-emit LUT and the
     * scale-aware tonality reads (eff_pad_key/eff_pad_scale) so harmonies/arps
     * track the candidate while browsing. Cleared defensively on load + suspend. */
    uint8_t  xpose_preview_active;  /* 1=apply xpose_lut at emit + use candidate tonality */
    uint8_t  xpose_preview_key;     /* candidate root 0-11 during preview */
    uint8_t  xpose_preview_scale;   /* candidate scale 0-13 during preview */
    uint8_t  xpose_lut[128];        /* per-pitch remap, rebuilt from the 4-val descriptor */
    uint8_t  launch_quant;          /* 0=Now,1=1/16,2=1/8,3=1/4,4=1/2,5=1-bar; default 5 */
    groove_t groove;                /* the global groove; swing is two of its kinds */
    groove_t groove_stage;          /* a table arriving from the UI in pieces; swapped in whole on commit */
    uint8_t  groove_stage_open;
    /* AUDITION. While the UI's groove list is open, the groove under the
     * cursor is committed as a trial: the groove that was playing is kept
     * here, and comes back on groove_revert. It is also what is SAVED while a
     * trial plays, so a save mid-browse never stores a groove nobody chose. */
    groove_t groove_backup;
    uint8_t  groove_backup_valid;
    /* Re-derived every tick while playing — see groove_scan_early. */
    /* PER TRACK. Each track plays the one global groove through its own four
     * amounts (play_fx_t.g_*), so everything derived from an amount is kept
     * per track: tgroove[t] is the global groove with that track's amounts
     * written in (rebuilt every tick — it is a copy, never a second source),
     * and grt[t] what follows from it for the slot and tick in hand. The
     * instance's own swing_step_delay / _offbeat are the GLOBAL amounts'. */
    groove_t tgroove[NUM_TRACKS];
    struct {
        uint64_t delay;             /* how late this slot plays (arps, echoes, repeats; swings: sequenced too) */
        uint64_t delay_offbeat;     /* swings: the off-beat delay, for scheduling by fire time */
        groove_early_t early[GROOVE_EARLY_PASSES];
        uint8_t  early_n;
        uint8_t  kmax;              /* longest early reach, whole ticks; 0 = none */
        uint8_t  lead;              /* ticks a stepped automation lane reads ahead */
        uint64_t lead_delay;        /* ...and how long its value is then held */
    } grt[NUM_TRACKS];
    /* swing_step_delay doubles as THE park for a note being made right now.
     * Nonzero here = it was set for that note (a scan pass, a ratchet hit, a
     * note-off following its note-on) and is taken as it stands; zero = no
     * note has claimed it and a track uses its own grt[].delay. */
    uint8_t  park_explicit;
    uint32_t groove_rng;            /* Random's own generator, seeded from the clock: every run differs */
    uint8_t  groove_ahead;          /* while an early pass fires a note: how many ticks ahead of the clock that note belongs */
    uint32_t groove_last_mt;        /* the master tick last scanned; going backwards drops every claim */
    uint32_t note_epoch;            /* bumped on anything that may change a clip's notes */
    uint32_t note_epoch_t[NUM_TRACKS]; /* ...the same, for one track's clips only */
    uint64_t swing_step_delay;      /* samples to defer notes in current even step; 0=no defer */

    /* Conductor live transposition offset — transient: NOT serialized. Set from
     * the Conductor's currently-played note relative to reference pitch R, applied
     * at responder emit. Phase 3. */
    uint8_t  conductor_sounding;    /* 1 while a Conductor note is held this step (transient) */
    int16_t  conductor_off_deg;     /* scale-degree offset (scale-aware path) (transient) */
    int16_t  conductor_off_semi;    /* semitone offset (chromatic path) (transient) */
    int      conductor_held;        /* count of held Conductor notes (legato/sequenced) (transient) */
    int16_t  conductor_off_deg_prev;   /* prev-tick offset for Now-retrigger change detection (transient) */
    int16_t  conductor_off_semi_prev;  /* prev-tick offset for Now-retrigger change detection (transient) */
    uint8_t  conductor_sounding_prev;  /* prev-tick sounding for Now-retrigger change detection (transient) */


    /* State file path — set by JS via set_param("state_path") before first load/save */
    char state_path[256];
    /* The set uuid state_path was built FROM — the authority for get_param
     * "state_uuid". ⚠ Stored, never parsed back out of state_path: the old
     * getter grepped "/set_state/" out of the path string, which silently
     * returned "" the moment the path shape changed (as it did in Phase B,
     * when state moved inside the set dir). Empty on the fallback path, which
     * readers already treat as "no set". */
    char state_uuid[64];

    /* Monotonic nonce: unique per create_instance call; JS polls to detect DSP hot-reload */
    uint32_t instance_nonce;

    /* Set by seq8_load_state when a genuine version mismatch is found (sv>0 && sv!=36).
     * JS reads via get_param, shows confirm dialog. On "Yes" JS sends state_load which
     * re-enters seq8_load_state — flag being set means "delete and start clean". */
    uint8_t state_version_mismatch;

    /* SELECT-BEFORE-LOAD: 1 = create_instance deliberately did NOT load state, so
     * this instance holds defaults and NO project is live. Armed unconditionally
     * at create_instance — the DSP never resolves its own identity — and cleared
     * by the first seq8_load_state. While set, saving is suppressed EVERYWHERE — an empty
     * instance must never serialize over a real project's state file. JS reads it
     * via get_param("awaiting_select") and keeps its own surfaces in step; the DSP
     * is the single source of truth for "is anything loaded". */
    uint8_t awaiting_select;
    /* A load cut a long clip or lane short (the song's memory was full):
     * every save refuses, so the cut project never overwrites the file. */
    uint8_t load_short;
    /* The first track a load cut short (0-based), for the load's notice;
     * -1 while none is. */
    int8_t load_short_t;
    /* An Undo/Redo step whose automation snapshot missed a lane grown past 512
     * points: its notes may come back alone only while each such clip's own
     * automation is as it was (pa_undo_long_ok). _long: the step's slots that
     * missed (bit i = slot i; the drum steps' one clip, bit 0); _seq: those
     * clips' automation hashed at the snapshot (pa_clip_hash, summed). */
    uint32_t undo_pa_long, redo_pa_long, dundo_pa_long, dredo_pa_long;
    uint64_t undo_pa_seq, redo_pa_seq, dundo_pa_seq, dredo_pa_seq;
    /* A PRIVATE COPY of the engine that the host runs to record an offline
     * take (move_host_ext_v1_t.offline_take_*, created with config
     * {"offline":1}): it plays a snapshot of the live project and must never
     * write it, nor anything of the live session's — no save (destroy's
     * included), no log. Its sample threads do not run: each block runs them
     * by hand first (au_offline_pump), so the copy waits for its audio. */
    uint8_t offline;
    uint8_t native_mode;    /* 1 = no Move in this session (seq8_native_session); set once, at create */
    /* ...and the live project's samples/ (offline_samples): its own state file
     * is the host's snapshot, nowhere near them. */
    char    au_offline_dir[256];

    /* Mute/solo per track: 0=off, 1=on */
    uint8_t mute[NUM_TRACKS];
    uint8_t solo[NUM_TRACKS];
    /* MUTE MODE per track (TRACK CONFIG "Mute"): 0 = MIDI, the notes stop (the
     * default, and how mute always worked); 1 = Audio, the notes play on and the
     * track's audio bus is muted instead (amute_apply). Saved as tN_ma. */
    uint8_t mute_audio[NUM_TRACKS];
    /* What amute_apply last wrote for each track: the target (a chain slot,
     * AMUTE_BUS + bus, or -1 = nothing of ours) and its value. -1 also means
     * "not yet asserted", so a loaded Audio-mode track writes its state once. */
    int8_t  amute_tgt[NUM_TRACKS];
    uint8_t amute_on[NUM_TRACKS];

    /* Conductor role: track index that is the Conductor, or -1 = none */
    int8_t   conductor_track;

    /* Mute/solo snapshots: 16 slots */
    uint8_t snap_mute[16][NUM_TRACKS];
    uint8_t snap_solo[16][NUM_TRACKS];
    uint8_t snap_valid[16];

    /* Scale-aware play effects: interpret Ofs/Hrm/delay-pitch in scale degrees */
    uint8_t scale_aware;
    /* Input quantize: 1=snap live recording to step grid (zero offset), 0=unquantized */
    uint8_t inp_quant;
    /* External MIDI channel filter: 0=All, 1-16=specific channel */
    uint8_t midi_in_channel;

    /* 1-level undo/redo: up to UNDO_MAX_CLIPS clip snapshots per operation.
     * Row cut+paste needs 8 src + 8 dst = 16 slots. */
#define UNDO_MAX_CLIPS (NUM_TRACKS * 2)
    clip_t  undo_clips[UNDO_MAX_CLIPS];
    /* Per-parameter automation for the same clips. See pa_undo_capture:
     * a clip with more automated parameters than a slot holds is marked
     * partial and restored not at all, rather than partially. */
    pa_entry_t undo_pa[UNDO_MAX_CLIPS][PA_UNDO_ENTRIES];
    uint8_t    undo_pa_count[UNDO_MAX_CLIPS];
    uint8_t    undo_pa_partial[UNDO_MAX_CLIPS];
    at_auto_t undo_auto_at[UNDO_MAX_CLIPS];
    uint8_t undo_clip_tracks[UNDO_MAX_CLIPS];
    uint8_t undo_clip_indices[UNDO_MAX_CLIPS];
    uint8_t undo_stopped[UNDO_MAX_CLIPS];   /* this edit stopped that playing clip */
    uint8_t redo_stopped[UNDO_MAX_CLIPS];
    uint8_t drum_undo_stopped, drum_redo_stopped;
    uint8_t undo_clip_count;
    uint8_t undo_valid;
    clip_t  redo_clips[UNDO_MAX_CLIPS];
    pa_entry_t redo_pa[UNDO_MAX_CLIPS][PA_UNDO_ENTRIES];
    uint8_t    redo_pa_count[UNDO_MAX_CLIPS];
    uint8_t    redo_pa_partial[UNDO_MAX_CLIPS];
    at_auto_t redo_auto_at[UNDO_MAX_CLIPS];
    uint8_t redo_clip_tracks[UNDO_MAX_CLIPS];
    uint8_t redo_clip_indices[UNDO_MAX_CLIPS];
    uint8_t redo_clip_count;
    uint8_t redo_valid;
    /* An Audio clip's sample side, with the same slots (au_undo_snap): its
     * sample's name and every setting. on = the clip was an Audio clip. */
    au_clip_t undo_au[UNDO_MAX_CLIPS];
    uint8_t   undo_au_on[UNDO_MAX_CLIPS];
    au_clip_t redo_au[UNDO_MAX_CLIPS];
    uint8_t   redo_au_on[UNDO_MAX_CLIPS];
    /* A Slicer's slot (its sample and chops), when the step holds one
     * (undo_begin_slicer: with every clip of the track, its region copies'
     * notes in shu_blk); -1 = none. */
    au_clip_t undo_slc, redo_slc;
    int8_t    undo_slc_t, redo_slc_t;
    /* FLATTEN'S UNDO: a track made Audio (Flatten, or Audio picked in
     * Instmt/Dest) takes all 16 of its clips into the slots above and keeps
     * the rest here — swapped with the track's own on Undo, and again on
     * Redo. flat_state: 0 none, 1 Undo holds it, 2 Redo does; every other
     * undo step clears it. A drum track's clips are SWAPPED, never copied
     * (flat_drum: allocated on the first drum Flatten, kept, as drum clips
     * are — see drum_clips_free). flat_mode: the pad mode the track has
     * while the step is held; anything else means it was converted since. */
    uint8_t      flat_state;
    uint8_t      flat_track;
    uint8_t      flat_mode;
    uint8_t      flat_has_drum;
    flat_keep_t  flat;
    drum_clip_t *flat_drum[NUM_CLIPS];

    /* Drum-clip recording undo/redo — mutually exclusive with melodic undo_valid. */
    uint8_t  drum_undo_valid;
    uint8_t  drum_undo_track;
    uint8_t  drum_undo_clip;
    uint8_t  drum_redo_valid;
    uint8_t  drum_redo_track;
    uint8_t  drum_redo_clip;
    /* The drum clip's automation, with it (plan 6c): an ALL LANES Double now
     * copies automation too, and undo restoring the notes without it would be
     * the half-restore pa_undo_capture exists to prevent. */
    pa_entry_t drum_undo_pa[PA_UNDO_ENTRIES];
    uint8_t    drum_undo_pa_count, drum_undo_pa_partial;
    pa_entry_t drum_redo_pa[PA_UNDO_ENTRIES];
    uint8_t    drum_redo_pa_count, drum_redo_pa_partial;
    char     last_restore_info[64]; /* "d t c" or "m t0 c0 t1 c1 ..." — set by undo/redo restore */

    /* Drum effective-mute bitmask per snapshot slot per track (bit L = lane L muted). */
    uint32_t snap_drum_eff_mute[16][NUM_TRACKS];

    drum_rec_snap_lane_t drum_undo_lanes[DRUM_LANES];
    drum_rec_snap_lane_t drum_redo_lanes[DRUM_LANES];
    /* ...and a grown lane whole, in a block of its side ([0] Undo, [1] Redo):
     * the block it went into (k + 1; 0 none), the storage it was taken from, and
     * whether a grown lane found no block (the step is then refused whole) */
    int8_t   dsnap_blk[2][DRUM_LANES];
    uint16_t dsnap_cap[2][DRUM_LANES];
    uint8_t  dsnap_bad[2];

    /* Drum row undo/redo — active alongside undo_valid for row_copy/cut/clear.
     * valid=1: one row (copy/clear); valid=2: two rows (cut, [0]=dst [1]=src). */
    uint8_t drum_row_undo_valid;
    uint8_t drum_row_redo_valid;
    uint8_t drum_row_undo_clips[2];
    uint8_t drum_row_redo_clips[2];
    uint8_t undo_locked; /* set during scene bake to block individual undo_begin calls */
    uint32_t undo_opens; /* moves each time a clip undo step opens (song_undo_opened) */
    uint8_t bake_au_kept; /* the last scene bake's Audio tracks left following the Conductor (bit t) */
    uint32_t bake_seq;    /* scene bakes done: the UI waits for its own before reading bake_au_kept */
    /* A bake that touches a grown clip: a job (seq8_bake.c, "The bake job").
     * bk_state is the SPI thread's; the feeder reads it (and bk_seq, the
     * target) and answers through bk_res, the SPI thread handing a result
     * back through bk_free. */
    int8_t   bk_state;                      /* BK_*: idle, room, compute, done, refused, busy */
    uint8_t  bk_kind, bk_t, bk_c, bk_lane, bk_loops, bk_wrap, bk_tries, bk_asked, bk_undone;
    uint8_t  bk_cond;                       /* a scene's: Apply Conductor */
    uint8_t  bk_rmx;                        /* a scene's: the Slicer tracks whose REMIX it applied (bit t) */
    uint8_t  bk_print;                      /* a print: 1 offline, through the host's copy of the POST module
                                               (seq8_bake_post.c); 2 live, its take (seq8_print_live.c) */
    uint32_t bk_seq;                        /* the bake the UI waits for (bake_ready) */
    uint32_t bk_cap;                        /* steps the clip grows to for the result */
    uint32_t bk_span, bk_from, bk_at;       /* a unique region's copy: the ticks of it the region plays, [from, span), and the song's tick it starts on (seq8_bake_region.c); span 0 a Session clip */
    uint32_t bk_uopen;                      /* undo_opens when a Slicer's REMIX took its step */
    void    *bk_res;                        /* feeder -> SPI: a result (bk_res_t) */
    void    *bk_free;                       /* SPI -> feeder: a result to free */
    /* The export's note render (seq8_bake.c, "The export render"): asked by
     * export_render, rendered by the feeder (a copy of each clip, a file
     * each), each clip checked by the SPI thread against its live one. ex_turn
     * says whose the job is: 0 the SPI thread's, 1 the feeder's (posted), 2
     * back from the feeder; ex_redo / ex_hdr / ex_nomem pass with it. */
    uint8_t  ex_turn;
    int8_t   ex_ans;                        /* export_ready: 0 working, 1 done, -1 no room, -2 busy */
    uint8_t  ex_cond, ex_tmask, ex_tries, ex_pend, ex_nomem, ex_cur;
    uint8_t  ex_job_cond;
    uint16_t ex_cmask;
    uint32_t ex_seq;                        /* the render the UI waits for */
    uint32_t ex_job_seq;                    /* ...and the one posted */
    uint16_t ex_redo[NUM_TRACKS];           /* posted: to render; back: to check */
    struct { uint32_t span; int32_t n; uint64_t hash; } ex_hdr[NUM_TRACKS][NUM_CLIPS];
    drum_row_snap_t drum_row_undo_lanes[2];
    drum_row_snap_t drum_row_redo_lanes[2];

    /* Global MIDI Looper.
     * State machine: IDLE -> ARMED (waiting for boundary) -> CAPTURING ->
     * LOOPING. Stop drops back to IDLE.
     * Capture/loop window length is in master 96-PPQN ticks. While CAPTURING
     * or LOOPING, looper_pos counts 0..capture_ticks-1.
     * pfx_send hooks: in CAPTURING, mirror note-on/off into looper_events[];
     * in LOOPING, suppress emit from looper_on tracks (the playback path
     * sets looper_emitting=1 to bypass the suppress). */
#define LOOPER_STATE_IDLE      0
#define LOOPER_STATE_ARMED     1
#define LOOPER_STATE_CAPTURING 2
#define LOOPER_STATE_LOOPING   3
#define LOOPER_MAX_EVENTS      1024
/* Performance modifier bitmask — 24 mods across 3 rows (bits 0-7=R1 Pitch, 8-15=R2 Vel/Gate, 16-23=R3 Wild). */
#define PERF_MOD_OCT_UP       (1u <<  0)  /* R1: +12 semitones */
#define PERF_MOD_OCT_DOWN     (1u <<  1)  /* R1: -12 semitones */
#define PERF_MOD_SCALE_UP     (1u <<  2)  /* R1: +1 scale degree (scale-aware) */
#define PERF_MOD_SCALE_DOWN   (1u <<  3)  /* R1: -1 scale degree (scale-aware) */
#define PERF_MOD_FIFTH        (1u <<  4)  /* R1: +7 semitones */
#define PERF_MOD_TRITONE      (1u <<  5)  /* R1: +6 semitones */
#define PERF_MOD_DRIFT        (1u <<  6)  /* R1: random walk ±6st, updates each cycle */
#define PERF_MOD_STORM        (1u <<  7)  /* R1: random ±12st per event */
#define PERF_MOD_DECRSC       (1u <<  8)  /* R2: vel ×(1-0.15*cycle), floor 10% — decrescendo */
#define PERF_MOD_SWELL        (1u <<  9)  /* R2: vel follows 16-cycle triangle (loud→quiet→loud) */
#define PERF_MOD_CRESC        (1u << 10)  /* R2: vel ×(1+0.15*cycle), ceil 127 — crescendo */
#define PERF_MOD_PULSE        (1u << 11)  /* R2: even cycles full vel, odd cycles ×0.2 */
#define PERF_MOD_SIDECHAIN    (1u << 12)  /* R2: vel ×(1-0.15*note_idx), floor 10% per cycle */
#define PERF_MOD_STACCATO     (1u << 13)  /* R2: gate = cap/8, via staccato queue */
#define PERF_MOD_LEGATO       (1u << 14)  /* R2: gate = cap-1, via staccato queue */
#define PERF_MOD_RAMP_GATE    (1u << 15)  /* R2: gate ramps up across note-ons in cycle */
#define PERF_MOD_HALFTIME     (1u << 16)  /* R3: suppress every odd cycle */
#define PERF_MOD_TRIPLET_SKIP (1u << 17)  /* R3: suppress every 3rd cycle */
#define PERF_MOD_PHANTOM      (1u << 18)  /* R3: ghost note at pitch-12, vel/4, short gate */
#define PERF_MOD_SPARSE       (1u << 19)  /* R3: ~50% random suppression */
#define PERF_MOD_GLITCH       (1u << 20)  /* R3: random ±5st per event */
#define PERF_MOD_STAGGER      (1u << 21)  /* R3: note N gets +N semitones chromatic */
#define PERF_MOD_SHUFFLE      (1u << 22)  /* R3: randomise pitch order each cycle (drums: hit order) */
#define PERF_MOD_BACKWARDS    (1u << 23)  /* R3: reverse pitch order each cycle */
    uint8_t  looper_state;
    uint8_t  looper_emitting;       /* set during playback emit; pfx_send skips capture/suppress */
    uint16_t looper_capture_ticks;  /* total length of the loop window in master ticks */
    uint32_t looper_pos;            /* 0..capture_ticks-1; advances each master tick while CAPTURING/LOOPING */
    uint16_t looper_play_idx;       /* next event index during LOOPING playback */
    uint16_t looper_event_count;
    /* Queued rate change: while LOOPING, looper_arm with a different rate sets
     * this; at the next loop boundary we transition LOOPING → ARMED with the
     * new rate so the switch lands cleanly on the beat. 0 = no pending. */
    uint16_t looper_pending_rate_ticks;
    struct {
        uint16_t tick;              /* 0..capture_ticks-1 */
        uint8_t  status;
        uint8_t  d1;
        uint8_t  d2;
        uint8_t  track;
        uint8_t  pad[2];
    } looper_events[LOOPER_MAX_EVENTS];
    /* Performance Mode state.
     * perf_emitted_pitch[t][raw] = emitted pitch (0xFF = not sounding).
     * Replaces the old 128-byte bitmap; carries pitch translation for cross-cycle
     * note-off correctness and staccato pending cleanup. */
    uint32_t perf_mods_active;
    uint32_t looper_cycle;
    uint8_t  looper_sync;               /* 1=wait for clock boundary (default), 0=start immediately */
    uint8_t  looper_pending_silence;    /* 1=call looper_silence_active at next render_block tick (ROUTE_MOVE safe) */
    uint8_t  looper_stop_was_looping;   /* the pending stop ended a LOOPING pass: the drain clears the looper's note counts */
    uint8_t  looper_stop_counts[NUM_TRACKS][128]; /* each looped track's per-pitch output count AT that stop: the looper's share, cleared by the drain */
    uint8_t  perf_emitted_pitch[NUM_TRACKS][128];
    struct {
        uint8_t  raw_pitch, emitted_pitch, track;
        uint8_t  _pad;
        uint16_t fire_at;
    } perf_staccato_notes[32];           /* staccato, legato, ramp-gate, phantom note-offs */
    uint8_t  perf_staccato_count;
    int8_t   perf_drift_offset;          /* current Drift pitch offset, ±6 semitones */
    uint16_t perf_cycle_note_idx;        /* note-on count for current cycle (sidechain/ramp/stagger) */
    uint16_t perf_note_on_count;         /* total note-ons in loop (for ramp gate divisor) */
    uint16_t perf_current_event_idx;     /* set before each perf_apply() call (shuffle lookup) */
    uint8_t  perf_shuffle_pitches[LOOPER_MAX_EVENTS]; /* pitch permutation built at cycle start */
    /* Deferred save: JS pulls the blob in chunks (state_chunk_N); the audio
     * thread only ever sets state_dirty. Sized for a full project INCLUDING
     * its automation — the serializer refuses rather than truncates if this is
     * ever exceeded, and the chunked readback means the transport no longer
     * caps it. 1 MB: a project of dense clips passed the old 256 KB and was
     * refused with nothing on screen. JS's chunk loop bound must cover it. */
    uint8_t save_over_keys;   /* the last refusal: too many keys, not too many bytes */
    /* Reserved, not resident: only the pages a save has reached take RAM, and
     * those are locked before the SPI thread reads them (Move has swap). */
    char   *state_buf;
    size_t  state_buf_locked;     /* leading bytes locked so far (save worker) */
    uint8_t state_buf_mapped;     /* munmap, not free */
    uint8_t state_dirty;
    uint32_t state_snap_len;      /* bytes of state_buf held by the current chunked snapshot */
    /* The last chunk-0 serialization did not fit state_buf. A CONDITION, not an
     * event: set by the refusal, cleared by the next serialization that fits,
     * never by being read. JS reads it (get_param save_refused) to tell the
     * user, and to stop asking again until something has changed. */
    uint8_t  save_refused;
    /* OFF-THREAD SAVE (seq8_state.c, "The save worker"). save_phase says who
     * owns state_buf: the worker from REQUESTED until it publishes, the SPI
     * thread otherwise.
     *   save_gen         every set_param / on_midi / slot hand-off, odd while
     *                    one runs; also moved by a render that marks the state
     *                    dirty while a save is in flight
     *   save_render_seq  odd while a render block runs, kept only while a save
     *                    (or an offline take's snapshot) is in flight
     *   save_epoch       which project the instance holds
     * state_dirty is PARKED at SAVE_DIRTY_PARKED when a snapshot is asked for:
     * still dirty, but no edit since. Every site that marks an edit writes 1,
     * so the last chunk clears the flag only if it is still parked. */
    uint8_t  save_phase;
    uint32_t save_gen;
    uint32_t save_render_seq;
    uint32_t save_epoch;
    uint32_t save_ready_len, save_ready_epoch;
    /* An offline take's state, snapshotted on the feeder as a save's is
     * (seq8_resample.c, rs_off_*): take_phase a SAVE_* phase of its own, its
     * result the request take_ready_seq answers (the one asked last wins). */
    uint8_t  take_phase;
    uint32_t take_seq, take_ready_seq, take_ready_len;

    /* Per-parameter automation (Front 3). Resident pool — see
     * seq8_param_auto.c for the model. Serialized as a section of the one
     * project state file; the param transport that used to cap that file is
     * now chunked (see "state_chunk_" in get_param). ⚠ That transport is 128 KB
     * since the #444 port, not the 64 KB this used to say — the chunking is
     * what makes the number not matter, which is the point. */
    pa_entry_t pa_entries[PA_MAX_ENTRIES];
    /* used / track / clip of each entry, so the per-tick scans do not walk
     * 2 KB structs. Written with the entry, under the same seqlock. */
    pa_key_t   pa_keys[PA_MAX_ENTRIES];
    uint8_t    pa_release_due;   /* some entry may have release set */
    /* pa_extend's base: the lane's points as they were before the hold's
     * FIRST extend, so a later press in the same hold (shorter, longer, the
     * same end again) rebuilds from them rather than from its own last write. */
    pa_point_t pa_ext_base[PA_POINTS_MAX];
    uint16_t   pa_ext_base_count;
    int16_t    pa_ext_base_track, pa_ext_base_clip, pa_ext_base_target;
    uint8_t    pa_ext_base_valid;
    char       pa_targets[PA_MAX_TARGETS][PA_TARGET_LEN];
    /* How to write each target's chain parameter directly — see pa_res_t. */
    pa_res_t   pa_res[PA_MAX_TARGETS];
    /* THE RESTING VALUE, per target (a target belongs to one track): where the
     * parameter sits when no clip's automation drives it — heard on Stop and in
     * every clip without a lane for it, and what a new lane's start point
     * carries. Set by hand, only while nothing automates the parameter. Bit t
     * of pa_knob_valid says pa_knob[t] is known; cleared when the target's
     * slot is interned afresh (pa_target_id), so a reused id never inherits. */
    uint16_t   pa_knob[PA_MAX_TARGETS];
    uint64_t   pa_knob_valid;
    pa_defer_t pa_defer[PA_DEFER_MAX];
    uint16_t   pa_host_writes;        /* this render_block's direct writes (capped) */
    uint32_t   pa_host_write_total;   /* direct writes since create (diagnostic) */
    uint8_t    pa_dirty;          /* automation changed since the last save */
    uint8_t    pa_store_full;     /* a write was refused; JS reports it and clears */
    /* Store-wide seqlock: odd while a write is in flight. See pa_write_begin. */
    uint32_t   pa_seq;
    /* Staged changes the DSP cannot write itself, audio thread -> SPI thread. */
    pa_change_t pa_ring[PA_RING_SLOTS];
    uint32_t   pa_ring_head;
    uint32_t   pa_ring_tail;
    uint8_t    pa_ring_dropped;   /* the ring overflowed; reported and cleared on read */
    uint16_t   pa_scan_rot;       /* where the capped playback scan resumes — see pa_playback_scan */
    /* Transport-stop release requests, served on the audio thread so the ring
     * keeps its single producer. Bit t = track t; clip index alongside. */
    uint8_t    pa_release_mask;
    uint8_t    pa_release_clip[NUM_TRACKS];
    /* The INCOMING clip of a switch, asserted right after the release so the
     * parameter lands on the NEW clip's resting value instead of sitting at the
     * old one's until a point comes round (Josh, 2026-09-13: it "should jump
     * immediately to the new clip's resting value"). Runtime only — never
     * serialized, so no state-version bump. */
    /* ⭐ ONE mask for a clip SWITCH, carrying both indices — never two, so the
     * two halves can neither be applied in the wrong order nor with mismatched
     * clips. See pa_switch_track. */
    uint8_t    pa_switch_mask;
    uint8_t    pa_assert_clip[NUM_TRACKS];
    /* Writer lock — see pa_lock. The SPI thread spins for it (the audio thread
     * holds it for one point write); the audio thread only TRIES it. */
    uint8_t    pa_wlock;
    /* Targets under a hand, per track. See pa_live_t. */
    pa_live_t  pa_live[NUM_TRACKS][PA_LIVE_MAX];
    /* A write was refused because another track owns the target: owner+1,
     * reported and cleared on read. */
    uint8_t    pa_owner_conflict;
    /* CAPTURE (plan 6e): knob moves heard while Record was OFF, kept until a
     * Capture tap commits them into the lanes. Transient — never serialized,
     * cleared at every transport edge, exactly like the note capture ring. */
    pa_cap_t   pa_cap[PA_CAP_LANES];
    uint8_t    pa_cap_full;       /* a capture found no free lane; reported and cleared on read */
    uint8_t    pa_cap_seq;        /* bumped by a commit, so JS can toast the edge */

    /* Result of last all_lanes_beat_stretch: 0=none, 1=ok, -1=blocked */
    int all_lanes_stretch_result;

    /* Phase 1: inbound pad MIDI on the audio thread.
     * dsp_inbound_enabled is flipped by JS during the capability handshake
     * once it's confirmed the patched Schwung shim delivers pad presses to
     * on_midi. While 0, on_midi only logs — JS-side pendingLiveNotes still
     * owns the dispatch (stock-Schwung-compatible path).
     * pad_note_map[t][padIdx] holds the resolved MIDI pitch (post key /
     * scale / scale-aware / layout / octave) for each pad on track t. JS
     * pushes the table via tN_padmap whenever its computePadNoteMap output
     * changes. 0xFF = unmapped (skip dispatch). */
    uint8_t  dsp_inbound_enabled;
    uint8_t  pad_note_map[NUM_TRACKS][32];
    /* Pitch actually emitted at each pad's last note-on, so the note-off uses the
     * same pitch even if pad_note_map was repushed mid-hold (e.g. a Key/Scale
     * preview re-layout). 0xFF = no note held on that pad. */
    uint8_t  pad_live_pitch[NUM_TRACKS][32];
    /* Chord pads (the melodic Chord layout): a pad may carry up to
     * PAD_CHORD_MAX pitches, pushed as "p+p+p" tokens in tN_padmap.
     * pad_chord_n = 0 or 1 is an ordinary one-note pad (pad_note_map alone);
     * pad_chord[..][0] always equals pad_note_map. pad_live_chord holds what
     * a press actually started, so its release (and a re-voice) ends exactly
     * those notes whatever the map says by then. */
    uint8_t  pad_chord[NUM_TRACKS][32][PAD_CHORD_MAX];
    uint8_t  pad_chord_n[NUM_TRACKS][32];
    uint8_t  pad_live_chord[NUM_TRACKS][32][PAD_CHORD_MAX];
    uint8_t  pad_live_n[NUM_TRACKS][32];
    uint8_t  pad_live_vel[NUM_TRACKS][32];
    /* Set while a chord pad dispatches: a latched Track Arp keeps a
     * re-pressed chord rather than plucking its notes back out. */
    uint8_t  pad_chord_press;

    /* JS-driven modal pad-dispatch mute. Set via the 33rd tN_padmap token
     * whenever JS's _padDispatchMutedNow() is true (Shift/Delete/Loop/Mute/
     * Copy/Capture/TapTempo holds, session view, etc.). When set, on_midi
     * skips drum_pad_event so modal gestures don't trigger Rpt1/Rpt2 on
     * the prior active track. */
    uint8_t  pad_dispatch_muted;

    /* JS-driven co-run left-pad-silence flag. Set via the 35th tN_padmap
     * token whenever computePadNoteMap intentionally maps the left-column
     * drum lane pads to 0xFF for Move-native co-run (so DSP on_midi doesn't
     * double-hit Move's injected pad). Distinct from the real pad-drop bug:
     * a 0xFF here is deliberate, so the DROP diagnostic skips it. */
    uint8_t  corun_left_silent;
    /* The MIDI browser owns a drum track's right-hand pads (they are a
     * file's sounds): no velocity zone, Note Repeat or preview hit from them,
     * while the lane pads play as always. 36th padmap token. */
    uint8_t  drum_right_inert;

    /* Phase 1 / Bundle 2: pad-source intent scratch. Set by on_midi just
     * before calling live_note_on / drum_record_note_on / etc., reset at
     * end of dispatch. Holds a pad_source_t value (declared above on_midi).
     * Consumers (Bundle 2A vel-zone bypass, 2B VelIn application, 2C Rpt
     * classifier) read it to decide whether to apply VelIn or skip it.
     * Per-track because on_midi processes one event at a time on the audio
     * thread and the consumer runs synchronously within the same call. */
    uint8_t  pad_source_scratch[NUM_TRACKS];

    /* Phase 1 / Bundle 2A: drum vel-zone mirror. on_midi arms these in
     * drum_pad_event when a right-half pad is pressed on a drum track in
     * NORMAL perform mode (i.e. Rpt1/Rpt2 not running). Volatile session
     * state — JS S.drumVelZoneArmed owns sidecar persistence; this DSP
     * mirror exists for Bundle 2C consumers and to make the JS↔DSP
     * separation explicit. The two mirrors update in parallel on the same
     * hardware event (JS via _onPadPress, DSP via on_midi). */
    uint8_t  drum_vel_zone_armed[NUM_TRACKS];
    uint8_t  drum_last_vel_zone[NUM_TRACKS];  /* 0..15 */

    /* Phase 1: per-(track,pitch) press/release tick snapshots. on_midi writes
     * these at the actual audio buffer the pad event arrives in (audio-thread,
     * single-buffer precision). record_note_on / record_note_off read them
     * back instead of reading tr->current_clip_tick at handler-arrival time,
     * which is 1-2 audio buffers late (JS → tick → set_param hop). Fixes the
     * "press+release in same buffer → gate=1 tick" bug for short staccato.
     * active flag is set on write, cleared on consume. */
    uint32_t on_midi_press_tick[NUM_TRACKS][128];
    uint32_t on_midi_release_tick[NUM_TRACKS][128];
    uint8_t  on_midi_press_active[NUM_TRACKS][128];
    uint8_t  on_midi_release_active[NUM_TRACKS][128];

    /* Drum equivalent: per-(track,lane) step + tick_in_step at press/release.
     * on_midi looks up lane by matching pitch to tr->drum_lane_note (same as
     * drum_record_note_on). Smaller than per-pitch since DRUM_LANES < 128. */
    uint16_t on_midi_drum_press_step[NUM_TRACKS][DRUM_LANES];
    int16_t  on_midi_drum_press_off[NUM_TRACKS][DRUM_LANES];
    uint8_t  on_midi_drum_press_active[NUM_TRACKS][DRUM_LANES];
    uint16_t on_midi_drum_release_step[NUM_TRACKS][DRUM_LANES];
    int16_t  on_midi_drum_release_off[NUM_TRACKS][DRUM_LANES];
    uint8_t  on_midi_drum_release_active[NUM_TRACKS][DRUM_LANES];

    /* Ext-MIDI (cable-2 echo) press-track snapshot, keyed by pitch — the DSP
     * analog of JS extHeldNotes[d1].track. on_midi records which track an
     * external note was pressed on so a cross-track note-off (active track
     * changed mid-hold) releases/records on the ORIGINAL press track, not the
     * current active track. 0xFF = no tracked press. */
    uint8_t  ext_press_track[128];

    /* Retrospective Capture ring (see cap_ev_t). head = oldest entry; count
     * events live at (head+i) % CAP_MAX_EVENTS. Overflow drops the oldest.
     * cap_bpm_est / cap_last_* describe the most recent stopped-mode commit
     * (read back by JS via get_param "capture_info" for the BPM toast). */
#define CAP_MAX_CAND 8         /* tempo candidates offered by the selector */
    cap_ev_t cap_ring[CAP_MAX_EVENTS];
    uint16_t cap_head;
    uint16_t cap_count;
    uint64_t cap_last_frame;       /* rui_frames of the last buffered event (new-take gap timer) */
    double   cap_bpm_est[CAP_MAX_CAND];  /* candidate tempos, sorted ascending */
    uint8_t  cap_bpm_count;        /* how many of cap_bpm_est[] are valid (>=1) */
    uint16_t cap_last_len_steps;   /* clip length written by last stopped commit */
    uint8_t  cap_last_was_stopped; /* 1 = last commit ran the stopped/tempo path */
    uint32_t cap_commit_seq;       /* bumped per successful commit (JS toast edge) */
    uint32_t cap_cancel_seq;       /* bumped per tN_capture_cancel, with what it did: */
    uint8_t  cap_cancel_kind;      /* 0 only the buffer (no chooser open), 1 taken back,
                                    * 2 kept (edited since: its undo step is not the newest) */

    /* Tempo selector (Move-style post-capture BPM chooser). While active, the
     * frozen take lives in cap_take[] and tN_capture_retempo re-derives the
     * clip at cap_bpm_est[cap_select_idx]; tN_capture_confirm closes it. */
    cap_take_ev_t cap_take[CAP_MAX_EVENTS];
    uint16_t cap_take_count;
    uint64_t cap_take_first;
    uint64_t cap_take_span;        /* take duration in frames (for warp mode) */
    uint8_t  cap_take_is_drum;
    uint8_t  cap_select_active;
    uint8_t  cap_select_warp;      /* 0 = tempo chooser (bpm), 1 = warp chooser (bars) */
    uint8_t  cap_select_track;
    uint8_t  cap_select_clip;
    uint8_t  cap_select_idx;       /* index of the applied candidate */
    uint16_t cap_bar_cand[CAP_MAX_CAND];  /* warp mode: candidate lengths in bars */
    int32_t  cap_warp_ticks;       /* warp fine: ticks the take is scaled to fill
                                    * (0 = exact fill of the loop). Larger than the
                                    * loop pushes trailing notes off the last bar
                                    * (dropped); smaller packs the take to the front. */
    /* What a stopped commit changed, so Back on the selector can take it all
     * back (capture_cancel): the undo step it opened, the tempo, and the
     * track's clip state before the commit armed and launched it. */
    uint32_t cap_sel_uopen;
    double   cap_sel_prev_bpm;
    uint8_t  cap_sel_prev_clip;
    int8_t   cap_sel_prev_queued;
    uint8_t  cap_sel_prev_relaunch;

    /* AUDIO (seq8_audio.h / seq8_audio.c). au_store is per track per clip
     * (an Audio track's clips), plus one more column, AU_SLC: a Slicer
     * track's sample and chops, shared by every clip of it. Reached through
     * au_cl() (what a clip of the track plays) or au_slot() (the storage
     * itself) — never indexed bare. The voices and rings are the audio
     * thread's; the loader thread owns its pool and is the only one that
     * reads files or frees samples. */
    au_clip_t  (*au_store)[CLIP_SLOTS];       /* NUM_TRACKS long: see hid_storage_init */
    au_track_t  au_trk[NUM_TRACKS];
    rmx_work_t  rmx_w;          /* REMIX scratch (audio thread only) */
    note_t      rmx_sn[NUM_TRACKS][AU_RMX_SN];   /* REMIX: a Slicer clip's remixed notes (au_track_t.rmx_sn_n) */
    uint8_t     rmx_sv[NUM_TRACKS][AU_RMX_SN];   /* ...each one's ROLL velocity (0: none, the Slicer's one level) */
    uint8_t     rmx_sr[NUM_TRACKS][AU_RMX_SN];   /* ...reversed by the remix */
    int8_t      rmx_ss[NUM_TRACKS][AU_RMX_SN];   /* ...its semitones */
    au_req_t    au_req[AU_RING];
    uint32_t    au_req_head, au_req_tail;     /* head: audio thread writes; tail: loader */
    au_res_t    au_res[AU_RING];
    uint32_t    au_res_head, au_res_tail;     /* head: loader writes; tail: audio thread */
    uint32_t    au_req_dropped;               /* a full ring (should never happen) */
    void       *au_drop_pend[16];             /* samples whose release found the ring full: retried (au_drop) */
    uint8_t     au_drop_npend;
    void       *au_loader;                    /* the loader thread's own state */
    uint32_t    au_lazy_pos;                  /* Lazy chop: frame position for the UI */
    int8_t      au_lazy_track, au_lazy_clip;  /* -1 = no chop running */
    uint8_t     au_lazy_n;                    /* slices tapped so far */
    uint8_t     au_lazy_state;                /* AU_LAZY_* */
    uint8_t     au_lazy_bak_n, au_lazy_bak_even, au_lazy_bak_whole;  /* the hand set the chop replaces, until it is kept */
    au_slice_t  au_lazy_bak[AU_MAX_SLICES];
    uint8_t     au_echo;                      /* a DELAY echo is being sent (its velocity is its volume) */
    uint64_t    au_tick0;                     /* arp_master_tick before this block's render */
    uint8_t     au_tick_off;                  /* the frame of this block the tick being played fell on (Slice timing) */
    uint8_t     au_last_tick_off;             /* the frame of the last tick this block played, kept past the tick loop (a Loop voice starts on it) */
    /* STREAMING (seq8_audio.c): the audio thread's side */
    void       *au_streamer;                  /* the streamer thread's own state */
    au_watch_t  au_watch[NUM_TRACKS][AU_VOICES + 1];
    au_clipw_t (*au_clipw)[CLIP_SLOTS];
    uint32_t    au_block;                     /* blocks rendered: a freed chunk waits two */
    uint32_t    au_underruns;                 /* frames a streamed voice found no chunk for */
    void       *au_warper;                    /* WARP: the stretcher thread's state (seq8_audio.c) */
    /* CONVERT TO KIT, per track (tN_au_kit): 0 none, 1 baking, 2 done, 3 failed;
     * the failure's AU_ERR_*; the dB of the Gain the bake could not take (the pads' to add) */
    uint8_t     au_kit_state[NUM_TRACKS], au_kit_err[NUM_TRACKS];
    float       au_kit_db[NUM_TRACKS];
    uint32_t    au_kit_seq[NUM_TRACKS];       /* the request's number, echoed (a read can overtake the write) */
    /* LAZY DRUM LANES: the lane pool (see drum_clip_t). The feeder thread
     * (lane_feeder_main) callocs and pre-faults lanes into the ring; the SPI
     * thread takes them from it. The free stack and the all-list are the SPI
     * thread's alone. */
    lane_blk_t *lane_ring[LANE_RING];
    uint32_t    lane_ring_head, lane_ring_tail;   /* head: feeder writes; tail: SPI thread */
    lane_blk_t *lane_free;                        /* recycled lanes, SPI thread only (lane_unown) */
    lane_blk_t *lane_all;                         /* every lane taken from the ring or made inline */
    uint32_t    lane_owned;                       /* lanes in lane_all (diagnostic) */
    uint32_t    lane_rt_allocs;                   /* get_param lane_rt_allocs: dl_w found no spare and callocd inline */
    pthread_t   lane_feeder;
    uint8_t     lane_feeder_started;
    uint8_t     lane_feeder_run;
    uint8_t     lane_pump_inline;                 /* no feeder: lane_pool_pump runs before each block */
    /* Aftertouch blocks, the same arrangement as the lane pool: the feeder
     * makes and pre-faults them, the SPI thread takes them from the ring. */
    struct at_blk *at_ring[AT_RING];
    uint32_t    at_ring_head, at_ring_tail;       /* head: feeder writes; tail: SPI thread */
    struct at_blk *at_all;                        /* every block taken */
    uint32_t    at_owned;                         /* blocks in at_all (diagnostic) */
    uint32_t    at_rt_allocs;                     /* get_param at_rt_allocs: at_take found no spare and callocd inline */
    /* Drum row undo blocks: the feeder keeps about one spare per owned lane
     * ready, so a row edit in a real project does not allocate. */
    drum_snap_blk_t *snap_ring[DRUM_SNAP_RING];
    uint32_t    snap_ring_head, snap_ring_tail;   /* head: feeder writes; tail: SPI thread */
    drum_snap_blk_t *snap_free;                   /* recycled, SPI thread only */
    uint32_t    snap_rt_allocs;                   /* get_param snap_rt_allocs: no spare, callocd inline */
    /* Clip storage. The Session rows are always in RAM; a hidden row's pages
     * are reserved until the row is locked (hid_locked: the feeder keeps a few
     * spare) and first used (hid_inited, SPI thread). Rows stay ready once made. */
    clip_t     *clip_map;
    clip_t      song_scratch;                     /* a clip being unrolled (SPI thread) */
    /* drum clip containers, feeder -> SPI: a unique row's, and every clip of a
     * track made a drum track (16 Session clips and its song rows: room for a
     * whole track at once). Power of two. */
#define DC_RING 128
    drum_clip_t *dc_ring[DC_RING];
    uint32_t    dc_ring_head, dc_ring_tail;
    uint64_t    hid_locked, hid_inited;
    /* Clip blocks (a grown clip's storage), made on the feeder thread. The
     * SPI thread asks (cb_req), the feeder answers (cb_done); a block the SPI
     * thread has let go of waits in cb_rel for the feeder to free it. */
    struct { uint8_t t, c, gen, l; uint16_t cap; void *lp; } cb_req[16];   /* l: a drum lane (lp), CB_NO_LANE = the clip */
    uint32_t    cb_req_head, cb_req_tail;
    struct { uint8_t t, c, gen, fresh, ok, l; uint16_t cap; void *blk; void *lp; } cb_done[16];
    uint8_t     cb_pending[NUM_TRACKS][CLIP_SLOTS];  /* a growth asked for, not answered yet */
    uint8_t     cb_refused[NUM_TRACKS][CLIP_SLOTS];  /* the last growth asked for was refused */
    uint8_t     cb_gen[NUM_TRACKS][CLIP_SLOTS];   /* bumped when a clip lets its block go:
                                                   * an answer asked for before is dropped */
    uint32_t    cb_done_head, cb_done_tail;
    void       *cb_rel[CB_REL_RING];             /* every clip slot can wait here at once */
    uint32_t    cb_rel_at[CB_REL_RING];          /* the feeder pass it was queued at (the grace) */
    uint32_t    cb_pass;                          /* feeder passes, for the grace before unmapping */
    uint32_t    cb_rel_head, cb_rel_tail;
    uint8_t     cb_full;                          /* a growth was refused: the song is full */
    /* Undo / Redo for grown clips: [0] Undo, [1] Redo, a block per slot,
     * borrowed by the slot's snapshot (undo_snap). Slot 0 (the one a one-clip
     * edit uses) the feeder keeps committed to the largest grown clip, ahead
     * of any edit; a slot past it only as far as an edit's prep asked
     * (ub_want, SPI thread: a copy, cut or row of grown clips). ub_cap is what
     * is committed. */
    void       *ub_blk[2][UNDO_MAX_CLIPS];
    uint32_t    ub_cap[2][UNDO_MAX_CLIPS];
    uint32_t    ub_want[UNDO_MAX_CLIPS];          /* [0] unused: slot 0 follows the largest grown clip */
    /* A Slicer step's region copies ([0] Undo, [1] Redo): a chop edit
     * renumbers the owned hidden rows' notes too, so the step holds them
     * beside the 16 Session clips (shu_snap). One block a side, which the
     * feeder commits to the notes the Slicer track with the most in its
     * region copies holds, with room to grow (shu_cap notes; it only grows,
     * and goes with the instance). The step's rows in it: shu_n of them, row
     * shu_c[k]'s notes at shu_off[k], shu_cnt[k] of them. */
    void       *shu_blk[2];
    uint32_t    shu_cap[2];
    uint8_t     shu_n[2];
    uint8_t     shu_c[2][CLIP_SLOTS - CLIP_HID0];
    uint16_t    shu_cnt[2][CLIP_SLOTS - CLIP_HID0];
    uint32_t    shu_off[2][CLIP_SLOTS - CLIP_HID0];
    /* Undo / Redo of automation lanes past 512 points: [0] Undo, [1] Redo,
     * per slot (undo_pa[k] / redo_pa[k]; LUB_DRUM = drum_undo_pa /
     * drum_redo_pa), up to PA_UNDO_ENTRIES blocks, each the points of one
     * long lane. The feeder commits them: slot 0 and the drum slot ahead of
     * any edit (as many as the clip with the most long lanes has, each as
     * long as the longest lane), a slot past 0 as an edit's prep asked
     * (lub_want_n / lub_want_cap, SPI thread). A capture binds a lane's
     * snapshot to one (lub_bind); a restore whose live lane has no room hands
     * it over (pa_undo_restore). lub_drop: SPI asks the feeder to free them. */
#define LUB_DRUM  UNDO_MAX_CLIPS
#define LUB_SLOTS (UNDO_MAX_CLIPS + 1)
    void       *lub_blk[2][LUB_SLOTS][PA_UNDO_ENTRIES];
    uint32_t    lub_cap[2][LUB_SLOTS][PA_UNDO_ENTRIES];
    uint8_t     lub_want_n[LUB_SLOTS];
    uint32_t    lub_want_cap[LUB_SLOTS];
    uint8_t     lub_drop;
    /* The blocks of the lanes an Undo or Redo restore clears, kept for the
     * lanes it writes back (pa_undo_restore) rather than given to the feeder:
     * a long lane comes back in one of them and its snapshot keeps its own
     * block, ready for the next step. What is left goes to the feeder after. */
#define PA_SPARE_MAX (UNDO_MAX_CLIPS * PA_UNDO_ENTRIES)
    void       *pa_spare[PA_SPARE_MAX];
    uint32_t    pa_spare_cap[PA_SPARE_MAX];
    uint16_t    pa_spare_n;
    uint8_t     pa_spare_on;
    uint8_t     ub_drop;                          /* SPI asks the feeder to free the Undo blocks */
    /* drum Undo / Redo of grown lanes ([0] Undo, [1] Redo): as many blocks as
     * the drum clip with the most grown lanes has, each committed to the
     * longest grown lane; freed with the others (ub_drop) */
    void       *dub_blk[2][DRUM_LANES];
    uint32_t    dub_cap[2][DRUM_LANES];
    /* drum ROW images' grown lanes ([0] Undo, [1] Redo): a pool per side the
     * images of a step take in order (drum_row_snap_tracks), committed by
     * the feeder to what an edit's prep asked (rub_want_n of rub_want_cap
     * steps); freed with the others (ub_drop) */
#define RUB_MAX (2 * NUM_TRACKS * DRUM_LANES)
    void       *rub_blk[2][RUB_MAX];
    uint32_t    rub_cap[2][RUB_MAX];
    uint16_t    rub_want_n;
    uint32_t    rub_want_cap;
    /* a cut's or a clear's source: lane_release keeps a grown lane's block
     * (its contents cleared), so the step's Undo puts the lane back whole */
    uint8_t     lane_keep;
    uint8_t     ub_check;                         /* a block was let go: is anything still grown? (once a block) */
    /* a track-type conversion and the memory a grown clip needs for it
     * (seq8_convert.c, conv_*): per track what it converts to (CV_*), whether
     * the conversion itself waits for that memory (else it was only asked
     * ahead: tN_convert_prep), its argument, and where it stands (1 ready,
     * 0 waiting, -1 refused: the song's memory, -2 refused: playing, 2
     * converting), whether it runs a clip a block now (`run`: every clip
     * below `below` done) and whether its conversion took an undo step */
    struct { uint8_t kind, defer; int8_t state; char val[4]; uint8_t run, below, undo;
             /* readiness: counting each clip's needs (rc, rpos, racc*) until
              * counted (rcnt); rfresh: asked anew, a refusal asked again.
              * Running: clip `below`, its phase, lane and position. */
             uint8_t rcnt, rfresh, rc, phase, lane, umask_ok;
             uint32_t rpos, pos, umask, racc_ticks, racc_notes; uint16_t rtps; } cv[NUM_TRACKS];
    /* A Session copy / cut (a clip or a row) of a grown clip or a lane past
     * 512 points, asked ahead (copy_prep): the room it needs is made by the
     * feeder before the edit is sent (sp_globals_edit.c, cp_*). seq: the
     * UI's number for it; state 1 ready, 0 waiting, -1 refused (the song's
     * memory); op CP_*; a..d its arguments; grew: destination clips this
     * prep grew (given back if it is not made). */
    struct { uint32_t seq; int8_t state; uint8_t busy, fresh, op, cut, a, b, c, d;
             uint8_t src[NUM_TRACKS];   /* a Capture's (CP_CAP) */
             uint8_t grew[NUM_TRACKS]; uint32_t lgrew[NUM_TRACKS];
             uint8_t inside;            /* row_capture's copies: their room checked as one */
           } cp;
    /* per track: a clip's pitch counts and their lanes (the clip being counted
     * or converted), and each clip's need (melodic -> drum: the lanes its
     * notes go into; drum -> melodic: the steps its merge needs). Melodic ->
     * drum plans ONE lane map for the track (lane notes are per track): tpc
     * the pitch counts over every clip, tlo the lane each pitch goes into,
     * pset each clip's pitches (a bit each) for its need. */
    struct { uint16_t pcount[128]; int8_t lane_of[128]; uint32_t need[CLIP_SLOTS];
             uint32_t tpc[128]; int8_t tlo[128]; uint32_t pset[CLIP_SLOTS][4]; } cvw[NUM_TRACKS];
    uint8_t     cv_run;                           /* a waiting conversion being run now (it is ready) */
    uint8_t     cv_keep;                          /* an undoable conversion running: its grown clips keep their blocks (emptied) */
    uint8_t     undo_bad, redo_bad;               /* a clip snapshot of the step was refused */
    /* Automation lanes that grow: the feeder sees a lane nearly full and makes
     * (or extends) its block; the SPI thread adopts it under the writer lock. */
    struct { uint16_t i; uint8_t gen, fresh, ok; uint32_t cap; void *blk; } pg_done[16];
    uint32_t    pg_done_head, pg_done_tail;
    uint8_t     pg_gen[PA_MAX_ENTRIES];           /* bumped when a lane is freed */
    uint8_t     pg_pending[PA_MAX_ENTRIES];       /* the feeder has answered; not adopted yet */
    uint32_t    pg_want[PA_MAX_ENTRIES];          /* points a copy needs this lane to hold (0 = none) */
    uint8_t     pg_refused[PA_MAX_ENTRIES];       /* the last growth of this lane was refused */
    song_t      song;                             /* Song mode: sections, lengths, loop (seq8_song.c) */
    /* song_uq_claims' scratch: a track's early tokens kept across the
     * relaunch that clears them (per instance: never shared between two) */
    __typeof__(((seq8_track_t *)0)->early_tok) song_tok_keep;
    /* song_edge_go_on's scratch: the ratchet hits of a drum copy's live lanes,
     * kept across the hand-off (per instance: the host's offline take is a
     * second instance, playing on another thread) */
    __typeof__(((seq8_track_t *)0)->ratchet_pending) song_rp_keep;
} seq8_instance_t;

/* The engine's seam with the song: all it may call there (tests/test_song_seam.sh). */
#include "seq8_song_api.h"

/* What the serializer should write for clip (t,c) / lane: the original while a
 * preview holds it. */
static const clip_t *aud_saved_clip(const seq8_instance_t *inst, int t, int c, int lane, const clip_t *live) {
    const audclip_t *a = &inst->aud;
    int i;
    if (a->active && a->track == t && a->clip == c) {
        /* Read once and bounded: the save worker runs this against a live store. */
        int n = __atomic_load_n(&a->n, __ATOMIC_RELAXED);
        if (n > AUD_MAX_LANES) n = AUD_MAX_LANES;
        for (i = 0; i < n; i++) if (a->lanes[i] == (uint8_t)lane) return &a->backup[i];
    }
    return live;
}

/* note_count for the serializer: one read, never past the array, because the
 * save worker reads clips the SPI thread is rewriting. */
static inline uint16_t clip_saved_note_count(const clip_t *cl) {
    uint16_t n = __atomic_load_n(&cl->note_count, __ATOMIC_RELAXED);
    return n > cl->note_cap ? cl->note_cap : n;
}

/* ---- the off-thread save: see "The save worker" in seq8_state.c ---- */
/* What chunk 0 answers while the worker is preparing the blob. A state
 * document starts with '{', so this cannot be mistaken for one. */
#define SEQ8_STATE_PENDING "~pending"
enum { SAVE_IDLE, SAVE_REQUESTED, SAVE_WORKING, SAVE_READY, SAVE_TOOBIG, SAVE_GAVE_UP };
enum { SAVE_CK_NONE, SAVE_CK_SERVE, SAVE_CK_PENDING };
#define SAVE_DIRTY_PARKED 2

#ifdef SEQ8_TESTING
static int      g_save_test_async;           /* the worker is pumped by hand */
static uint32_t g_save_test_inline;          /* inline serializations */
static uint32_t g_save_test_attempts;        /* worker attempts started */
static uint32_t g_save_test_freed_live;      /* destroy freed drum clips with the worker running */
static int      g_save_test_render_dirty;    /* the next render marks the state dirty */
static void   (*g_save_test_hook)(seq8_instance_t *inst, int stage);
#define SAVE_TEST_HOOK(i, st) do { if (g_save_test_hook) g_save_test_hook((i), (st)); } while (0)
static inline int save_async(const seq8_instance_t *inst) {
    return inst->lane_feeder_started || g_save_test_async;
}
#else
#define SAVE_TEST_HOOK(i, st) do { } while (0)
static inline int save_async(const seq8_instance_t *inst) { return inst->lane_feeder_started; }
#endif

static inline int save_worker_owns_buf(const seq8_instance_t *inst) {
    const uint8_t ph = __atomic_load_n(&inst->save_phase, __ATOMIC_ACQUIRE);
    return ph == SAVE_REQUESTED || ph == SAVE_WORKING;
}

/* A snapshot that will not be delivered: back to plain dirty. */
static inline void save_unpark(seq8_instance_t *inst) {
    if (inst->state_dirty == SAVE_DIRTY_PARKED) inst->state_dirty = 1;
}

/* Forget a finished result nobody collected. */
static inline void save_drop_finished(seq8_instance_t *inst) {
    if (!save_worker_owns_buf(inst))
        __atomic_store_n(&inst->save_phase, SAVE_IDLE, __ATOMIC_RELEASE);
}

/* Around every entry point that edits. ACQ_REL on the way in, as pa_write_begin:
 * the data stores that follow must not become visible before the count is odd. */
static inline void save_mut_begin(seq8_instance_t *inst) {
    __atomic_add_fetch(&inst->save_gen, 1, __ATOMIC_ACQ_REL);
}
static inline void save_mut_end(seq8_instance_t *inst) {
    __atomic_add_fetch(&inst->save_gen, 1, __ATOMIC_RELEASE);
}

/* A render block with a save in flight. The ~200 places that set state_dirty
 * cannot each be taught about the generation, so the flag itself is the
 * tripwire: parked for the block, a site that marks an edit writes 1 and is
 * seen here. With no save in flight this is one atomic load. Returns what the
 * flag was, or -1 for "not watching". */
static inline int take_snap_in_flight(const seq8_instance_t *inst) {
    const uint8_t ph = __atomic_load_n(&inst->take_phase, __ATOMIC_ACQUIRE);
    return ph == SAVE_REQUESTED || ph == SAVE_WORKING;
}
static inline int save_render_begin(seq8_instance_t *inst) {
    /* (an offline take's snapshot is watched the same way) */
    if (!save_worker_owns_buf(inst) && !take_snap_in_flight(inst)) return -1;
    __atomic_add_fetch(&inst->save_render_seq, 1, __ATOMIC_ACQ_REL);
    const int before = inst->state_dirty;
    if (before == 1) inst->state_dirty = SAVE_DIRTY_PARKED;
    return before;
}
static inline void save_render_end(seq8_instance_t *inst, int before) {
    int edited;
    if (before == 1) {
        edited = inst->state_dirty != SAVE_DIRTY_PARKED;
        inst->state_dirty = 1;               /* an edit from before the block stays marked */
    } else {
        edited = inst->state_dirty != before;
    }
    if (edited) __atomic_add_fetch(&inst->save_gen, 2, __ATOMIC_ACQ_REL);
    __atomic_add_fetch(&inst->save_render_seq, 1, __ATOMIC_RELEASE);
}

static const host_api_v1_t *g_host = NULL;
/* Host extensions (plugin_api_v1.h). The host calls this once after
 * create_instance if it has any; a host that has none never calls it and
 * g_ext stays NULL — every user of it keeps its fallback. */
static const move_host_ext_v1_t *g_ext = NULL;
void move_plugin_host_ext_v1(const move_host_ext_v1_t *ext) { g_ext = ext; }
static seq8_instance_t     *g_inst = NULL;

/* The park for a note-on or note-off of track `t` made right now. */
static inline uint64_t groove_park_now(const seq8_instance_t *inst, int t) {
    return inst->park_explicit ? inst->swing_step_delay
                               : inst->grt[(unsigned)t % NUM_TRACKS].delay;
}

/* ------------------------------------------------------------------ */
/* Drum clip lazy allocation helpers                                    */
/* ------------------------------------------------------------------ */

/* Where a new project's track t plays: tracks 1-4 on Move's instruments, the
 * rest on their Schwung chains; without Move, every track on its own chain. */
static uint8_t track_route_default(const seq8_instance_t *inst, int t) {
    return (t < 4 && !inst->native_mode) ? ROUTE_MOVE : ROUTE_SCHWUNG;
}
/* The one door every loaded or chosen route passes: a session without Move has
 * nothing at ROUTE_MOVE, so the track plays its own (parked) chain instead. */
static uint8_t track_route_allowed(const seq8_instance_t *inst, uint8_t route) {
    return (inst->native_mode && route == ROUTE_MOVE) ? ROUTE_SCHWUNG : route;
}

static void seq8_ilog(seq8_instance_t *inst, const char *msg);
/* Clock-follow transport edges — defined with the transport set_param handler
 * (seq8_set_param.c, #included below) but called from on_midi (above the
 * include), so forward-declare them here. */
static void ext_transport_start(seq8_instance_t *inst);
static void ext_transport_stop(seq8_instance_t *inst);
static void clip_init(clip_t *cl);
static void clip_wipe_notes(clip_t *cl);
static void au_step_take(clip_t *cl, uint16_t sidx, uint32_t tps);
static void au_track_release(seq8_instance_t *inst, int t);
static void drum_pfx_params_init(drum_pfx_params_t *p);
static inline void rui_mark(seq8_instance_t *inst, int t, int c);
static inline void rui_content(seq8_instance_t *inst);

static int8_t initial_pp_dir(uint8_t dir);
static void clip_migrate_to_notes(clip_t *cl);

/* ------------------------------------------------------------------ */
/* Lazy drum lanes                                                      */
/* ------------------------------------------------------------------ */

/* The 32 shared empty lanes: lane l's defaults (clip_init, the drum pfx
 * defaults). Built once, at the first
 * create_instance, and never written again. Under SEQ8_TESTING they sit on
 * their own pages and are mprotect()ed read-only, so a stray write through a
 * shared lane crashes the test instead of corrupting every drum clip. */
static drum_lane_t *g_drum_empty;

static void drum_lane_defaults(drum_lane_t *dl, int l) {
    (void)l;
    clip_init(&dl->clip);
    drum_pfx_params_init(&dl->pfx_params);
}

/* A track's lane notes back to the defaults (lane l plays DRUM_BASE_NOTE + l). */
static void drum_lane_notes_default(seq8_track_t *tr) {
    for (int l = 0; l < DRUM_LANES; l++) tr->drum_lane_note[l] = (uint8_t)(DRUM_BASE_NOTE + l);
}

static int drum_empty_init(void) {
    int l;
    size_t sz;
    void *mem = NULL;
    if (g_drum_empty) return 1;
    sz = sizeof(drum_lane_t) * DRUM_LANES;
#ifdef SEQ8_TESTING
    {
        long pg = sysconf(_SC_PAGESIZE);
        if (pg <= 0) pg = 4096;
        sz = (sz + (size_t)pg - 1) / (size_t)pg * (size_t)pg;
        if (posix_memalign(&mem, (size_t)pg, sz) != 0) return 0;
        memset(mem, 0, sz);
    }
#else
    mem = calloc(1, sz);
    if (!mem) return 0;
#endif
    for (l = 0; l < DRUM_LANES; l++) drum_lane_defaults(&((drum_lane_t *)mem)[l], l);
#ifdef SEQ8_TESTING
    mprotect(mem, sz, PROT_READ);
#endif
    g_drum_empty = (drum_lane_t *)mem;
    return 1;
}

/* A fresh container: every lane the shared empty one, nothing owned. */
#ifdef SEQ8_TESTING
static int g_dc_new_calls;               /* drum clips allocated: the conversion path must take none */
#endif
static drum_clip_t *drum_clip_new(void) {
#ifdef SEQ8_TESTING
    g_dc_new_calls++;
#endif
    drum_clip_t *dc = (drum_clip_t *)calloc(1, sizeof(drum_clip_t));
    int l;
    if (!dc) return NULL;
    for (l = 0; l < DRUM_LANES; l++) dc->lane_p[l] = &g_drum_empty[l];
    /* The save worker may see the pointer as soon as a caller stores it, and
     * must then see these lanes rather than calloc zeros. */
    __atomic_thread_fence(__ATOMIC_RELEASE);
    return dc;
}

static inline const drum_lane_t *dl_r(const drum_clip_t *dc, int l) {
    return __atomic_load_n(&dc->lane_p[l], __ATOMIC_ACQUIRE);
}

/* dl_r for the serializer: a lane to read whatever the race. */
static inline const drum_lane_t *dl_saved(const drum_clip_t *dc, int l) {
    const drum_lane_t *p = dl_r(dc, l);
    return p ? p : &g_drum_empty[l];
}

static inline drum_lane_t *dl_rt(drum_clip_t *dc, int l) {
    return (dc->real_mask >> l) & 1u ? dc->lane_p[l] : NULL;
}

static inline int dl_owned(const drum_clip_t *dc, int l) {
    return (int)((dc->real_mask >> l) & 1u);
}

static inline lane_blk_t *lane_blk_of(drum_lane_t *dl) {
    return (lane_blk_t *)((char *)dl - offsetof(lane_blk_t, lane));
}

/* NON-RT: one pre-faulted lane block (calloc, then every page written). */
static lane_blk_t *lane_blk_make(void) {
    lane_blk_t *b = (lane_blk_t *)calloc(1, sizeof(lane_blk_t));
    if (b) {
        volatile char *p = (volatile char *)b;
        size_t i;
        for (i = 0; i < sizeof(lane_blk_t); i += 4096) p[i] = 0;
        p[sizeof(lane_blk_t) - 1] = 0;
    }
    return b;
}

/* ---- Aftertouch storage: a block only for a clip that has pressure ---- */
typedef struct at_blk {
    at_auto_t      at;          /* first: a clip's pointer is the block's */
    struct at_blk *all_next;
} at_blk_t;

static const at_auto_t *g_at_empty;   /* every clip without a block reads this */

static int at_empty_init(void) {
    at_auto_t *a = NULL;
    size_t sz = sizeof(at_auto_t);
    if (g_at_empty) return 1;
#ifdef SEQ8_TESTING
    {   /* read-only in tests: a write through at_r() faults */
        long pg = sysconf(_SC_PAGESIZE);
        void *mem = NULL;
        if (pg <= 0) pg = 4096;
        sz = (sz + (size_t)pg - 1) / (size_t)pg * (size_t)pg;
        if (posix_memalign(&mem, (size_t)pg, sz) != 0) return 0;
        a = (at_auto_t *)mem;
    }
#else
    a = (at_auto_t *)malloc(sz);
    if (!a) return 0;
#endif
    at_auto_reset(a);
#ifdef SEQ8_TESTING
    mprotect(a, sz, PROT_READ);
#endif
    g_at_empty = a;
    return 1;
}

/* Any thread: what clip c holds. Never NULL. */
static inline const at_auto_t *at_r(const seq8_track_t *tr, int c) {
    const at_auto_t *a = __atomic_load_n(&tr->clip_at_auto[c], __ATOMIC_ACQUIRE);
    return a ? a : g_at_empty;
}

/* NON-RT: one pre-faulted, reset block. */
static at_blk_t *at_blk_make(void) {
    at_blk_t *b = (at_blk_t *)calloc(1, sizeof(at_blk_t));
    if (b) at_auto_reset(&b->at);   /* writes every page */
    return b;
}

static void at_pool_refill(seq8_instance_t *inst) {
    for (;;) {
        uint32_t h = inst->at_ring_head;
        uint32_t t = __atomic_load_n(&inst->at_ring_tail, __ATOMIC_ACQUIRE);
        at_blk_t *b;
        if (h - t >= AT_SPARE_TARGET) return;
        b = at_blk_make();
        if (!b) return;
        inst->at_ring[h & (AT_RING - 1)] = b;
        __atomic_store_n(&inst->at_ring_head, h + 1, __ATOMIC_RELEASE);
    }
}

static at_blk_t *at_ring_pop(seq8_instance_t *inst) {
    uint32_t t = inst->at_ring_tail;
    at_blk_t *b;
    if (t == __atomic_load_n(&inst->at_ring_head, __ATOMIC_ACQUIRE)) return NULL;
    b = inst->at_ring[t & (AT_RING - 1)];
    __atomic_store_n(&inst->at_ring_tail, t + 1, __ATOMIC_RELEASE);
    return b;
}

static at_auto_t *at_attach(seq8_instance_t *inst, seq8_track_t *tr, int c, at_blk_t *b) {
    b->all_next = inst->at_all;
    inst->at_all = b;
    inst->at_owned++;
    __atomic_store_n(&tr->clip_at_auto[c], &b->at, __ATOMIC_RELEASE);
    return &b->at;
}

/* An edit or a load: clip c's own block, made inline (and counted) if no spare
 * is ready, because dropping the user's data is worse than one late block. */
static at_auto_t *at_w(seq8_instance_t *inst, seq8_track_t *tr, int c) {
    at_blk_t *b;
    if (tr->clip_at_auto[c]) return tr->clip_at_auto[c];
    b = at_ring_pop(inst);
    if (!b) {
        b = at_blk_make();
        if (!b) return NULL;
        inst->at_rt_allocs++;
    }
    return at_attach(inst, tr, c, b);
}

/* Live recording: the ring only, never calloc. NULL = this point is skipped. */
static at_auto_t *at_w_pool(seq8_instance_t *inst, seq8_track_t *tr, int c) {
    at_blk_t *b;
    if (tr->clip_at_auto[c]) return tr->clip_at_auto[c];
    b = at_ring_pop(inst);
    return b ? at_attach(inst, tr, c, b) : NULL;
}

static void at_clear(seq8_track_t *tr, int c) {
    if (tr->clip_at_auto[c]) at_auto_reset(tr->clip_at_auto[c]);
}

/* Clip c becomes a copy of src. An empty src takes no block. */
static void at_put(seq8_instance_t *inst, seq8_track_t *tr, int c, const at_auto_t *src) {
    at_auto_t *d;
    if (!at_auto_has_data(src)) { at_clear(tr, c); return; }
    d = at_w(inst, tr, c);
    if (d && d != src) memcpy(d, src, sizeof(at_auto_t));
}

static void at_pool_shutdown(seq8_instance_t *inst) {
    at_blk_t *b, *n;
    uint32_t k;
    for (k = inst->at_ring_tail; k != inst->at_ring_head; k++)
        free(inst->at_ring[k & (AT_RING - 1)]);
    inst->at_ring_tail = inst->at_ring_head;
    for (b = inst->at_all; b; b = n) { n = b->all_next; free(b); }
    inst->at_all = NULL;
    inst->at_owned = 0;
}

/* NON-RT, the ring's ONE producer (the feeder thread, or lane_pool_pump when
 * there is no feeder): top the ring up to LANE_SPARE_TARGET. */
static void snap_pool_refill(seq8_instance_t *inst) {
    uint32_t want = __atomic_load_n(&inst->lane_owned, __ATOMIC_RELAXED);
    if (want > DRUM_SNAP_RING - 1) want = DRUM_SNAP_RING - 1;
    for (;;) {
        uint32_t h = inst->snap_ring_head;
        uint32_t t = __atomic_load_n(&inst->snap_ring_tail, __ATOMIC_ACQUIRE);
        drum_snap_blk_t *b;
        size_t i;
        if (h - t >= want) return;
        b = (drum_snap_blk_t *)calloc(1, sizeof *b);
        if (!b) return;
        for (i = 0; i < sizeof *b; i += 4096) ((volatile char *)b)[i] = 0;
        inst->snap_ring[h & (DRUM_SNAP_RING - 1)] = b;
        __atomic_store_n(&inst->snap_ring_head, h + 1, __ATOMIC_RELEASE);
    }
}

/* SPI thread: recycled, else a spare, else inline (counted). */
static drum_snap_blk_t *snap_take(seq8_instance_t *inst) {
    drum_snap_blk_t *b = inst->snap_free;
    if (b) { inst->snap_free = b->next; b->next = NULL; return b; }
    {
        uint32_t t = inst->snap_ring_tail;
        if (t != __atomic_load_n(&inst->snap_ring_head, __ATOMIC_ACQUIRE)) {
            b = inst->snap_ring[t & (DRUM_SNAP_RING - 1)];
            __atomic_store_n(&inst->snap_ring_tail, t + 1, __ATOMIC_RELEASE);
            return b;
        }
    }
    b = (drum_snap_blk_t *)calloc(1, sizeof *b);
    if (b) inst->snap_rt_allocs++;
    return b;
}

static void snap_row_release(seq8_instance_t *inst, drum_row_snap_t *r) {
    for (int t = 0; t < NUM_TRACKS; t++)
        for (int l = 0; l < DRUM_LANES; l++) {
            drum_snap_blk_t *b = r->lane[t][l];
            if (!b) continue;
            b->next = inst->snap_free;
            inst->snap_free = b;
            r->lane[t][l] = NULL;
        }
    r->has_clip = r->failed = 0;
    memset(r->gk, 0, sizeof r->gk);
    r->ng = 0;
    r->bad = 0;
}

static void snap_pool_shutdown(seq8_instance_t *inst) {
    drum_snap_blk_t *b, *n;
    uint32_t k;
    for (int i = 0; i < 2; i++) {
        snap_row_release(inst, &inst->drum_row_undo_lanes[i]);
        snap_row_release(inst, &inst->drum_row_redo_lanes[i]);
    }
    for (b = inst->snap_free; b; b = n) { n = b->next; free(b); }
    inst->snap_free = NULL;
    for (k = inst->snap_ring_tail; k != inst->snap_ring_head; k++)
        free(inst->snap_ring[k & (DRUM_SNAP_RING - 1)]);
    inst->snap_ring_tail = inst->snap_ring_head;
}

static int state_buf_init(seq8_instance_t *inst) {
    void *m = mmap(NULL, SEQ8_STATE_MAX, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANON, -1, 0);
    if (m == MAP_FAILED) {
        inst->state_buf = (char *)calloc(1, SEQ8_STATE_MAX);
        inst->state_buf_locked = SEQ8_STATE_MAX;
        return inst->state_buf != NULL;
    }
    /* Move runs mlockall(MCL_FUTURE), which has just made all of this resident. */
    munlock(m, SEQ8_STATE_MAX);
    madvise(m, SEQ8_STATE_MAX, MADV_DONTNEED);
    inst->state_buf = (char *)m;
    inst->state_buf_mapped = 1;
    return 1;
}

static void state_buf_lock(seq8_instance_t *inst, size_t n) {
    long pg = sysconf(_SC_PAGESIZE);
    if (pg <= 0) pg = 4096;
    n = (n + (size_t)pg) / (size_t)pg * (size_t)pg;   /* through the terminator's page */
    if (n > SEQ8_STATE_MAX) n = SEQ8_STATE_MAX;
    if (n <= inst->state_buf_locked) return;
    if (mlock(inst->state_buf, n) == 0) inst->state_buf_locked = n;
}

static void state_buf_free(seq8_instance_t *inst) {
    if (inst->state_buf_mapped) munmap(inst->state_buf, SEQ8_STATE_MAX);
    else free(inst->state_buf);
    inst->state_buf = NULL;
}

static uint32_t master_abs_tick(const seq8_instance_t *inst) {
    return inst->global_tick * (uint32_t)TICKS_PER_STEP + inst->master_tick_in_step;
}

#include "seq8_hidrows.c"

/* ---- clip blocks: the SPI thread asks, the feeder makes, the SPI thread adopts ---- */
static void pa_grow_service(seq8_instance_t *inst);   /* seq8_param_auto.c: feeder */
static int pa_clip_fits(const seq8_instance_t *inst, int t, int c);   /* ...a clip's lanes fit fresh ones */
static void pa_grow_apply(seq8_instance_t *inst);     /* ...and the SPI thread */
static void lub_service(seq8_instance_t *inst);       /* seq8_param_auto.c: feeder, lane Undo blocks */

/* SPI thread: ask for clip (t,c) to hold `cap` steps. It grows a few blocks
 * later (clip_grow_apply). 0 = a bad size or too many requests waiting. */
#define CB_NO_LANE 0xFF
static int clip_grow_request(seq8_instance_t *inst, int t, int c, uint32_t cap) {
    if (t < 0 || t >= NUM_TRACKS || !clip_idx_ok(c) || cap <= SEQ_STEPS || cap % SEQ_STEPS || cap > CLIP_CAP_MAX) return 0;
    uint32_t h = inst->cb_req_head;
    if (h - __atomic_load_n(&inst->cb_req_tail, __ATOMIC_ACQUIRE) >= 16) return 0;
    inst->cb_req[h % 16].t = (uint8_t)t; inst->cb_req[h % 16].c = (uint8_t)c;
    inst->cb_req[h % 16].cap = (uint16_t)cap;
    inst->cb_req[h % 16].gen = inst->cb_gen[t][c];
    inst->cb_req[h % 16].l = CB_NO_LANE; inst->cb_req[h % 16].lp = NULL;
    inst->cb_pending[t][c] = 1;
    inst->cb_refused[t][c] = 0;
    __atomic_store_n(&inst->cb_req_head, h + 1, __ATOMIC_RELEASE);
    return 1;
}

/* SPI thread: clip (t,c) lets go of its block: back onto its grid at once,
 * the block queued for the feeder to free. A growth asked for before is not
 * wanted now, grown or not (its answer is dropped). 0 = the queue is full
 * (it is sized so that cannot happen; the clip would stay grown). */
/* SPI thread: queue a block let go for the feeder to unmap (after the grace).
 * Its bytes go back to the budget NOW, so a load that lets old blocks go and
 * takes new ones at once is never refused for the old project's. 0 = full. */
static int cb_rel_push(seq8_instance_t *inst, void *blk) {
    if (!blk) return 1;
    uint32_t h = inst->cb_rel_head;
    if (h - __atomic_load_n(&inst->cb_rel_tail, __ATOMIC_ACQUIRE) >= CB_REL_RING) return 0;
    cb_hdr_t *hd = (cb_hdr_t *)blk;
    /* exchange: the feeder may be adding to it (a commit for a stale request) */
    __atomic_sub_fetch(&g_cb_bytes, __atomic_exchange_n(&hd->bytes, 0, __ATOMIC_ACQ_REL), __ATOMIC_RELAXED);
    inst->cb_rel[h % CB_REL_RING] = blk;
    inst->cb_rel_at[h % CB_REL_RING] = __atomic_load_n(&inst->cb_pass, __ATOMIC_ACQUIRE);
    __atomic_store_n(&inst->cb_rel_head, h + 1, __ATOMIC_RELEASE);
    return 1;
}

static void undo_blocks_drop(seq8_instance_t *inst);
static void flat_drop(seq8_instance_t *inst);
/* Does drum clip dc hold a grown lane? */
static int drum_clip_grown(const drum_clip_t *dc) {
    if (!dc) return 0;
    for (int l = 0; l < DRUM_LANES; l++)
        if (((dc->real_mask >> l) & 1u) && dc->lane_p[l]->clip.ext) return 1;
    return 0;
}
/* Is clip slot c of track t grown — its clip, or one of its drum lanes? */
static int slot_grown(const seq8_instance_t *inst, int t, int c) {
    return inst->tracks[t].clips[c].ext || drum_clip_grown(inst->tracks[t].drum_clips[c]);
}
/* Is any clip or drum lane grown? (A lane is grown only while owned.) */
static int cb_any_grown(const seq8_instance_t *inst) {
    for (int t = 0; t < NUM_TRACKS; t++)
        for (int c = 0; c < CLIP_SLOTS; c++) {
            if (!clip_idx_ok(c) || !hid_row_inited(inst, c)) continue;
            if (inst->tracks[t].clips[c].ext) return 1;
            const drum_clip_t *dc = inst->tracks[t].drum_clips[c];
            if (!dc) continue;
            for (int l = 0; l < DRUM_LANES; l++)
                if (((dc->real_mask >> l) & 1u) && dc->lane_p[l]->clip.ext) return 1;
        }
    return 0;
}
static int clip_release_request(seq8_instance_t *inst, int t, int c) {
    if (t < 0 || t >= NUM_TRACKS || !clip_idx_ok(c)) return 0;
    clip_t *cl = &inst->tracks[t].clips[c];
    inst->cb_gen[t][c]++;
    inst->cb_refused[t][c] = 0;          /* a refusal was for what the slot held: it holds nothing now */
    if (!cl->ext) return 1;
    if (inst->cb_rel_head - __atomic_load_n(&inst->cb_rel_tail, __ATOMIC_ACQUIRE) >= CB_REL_RING) return 0;
    cb_rel_push(inst, clip_leave_block(cl));
    {   /* the last grown clip gone: the Undo blocks can go too (checked once a block) */
        inst->ub_check = 1;
    }
    return 1;
}

/* SPI thread: drum lane l of clip (t,c) to hold `cap` steps, grown by the
 * feeder as a clip is. The lane must be owned (dl_w). 0 = bad size / queue full. */
static int lane_grow_request(seq8_instance_t *inst, int t, int c, int l, uint32_t cap) {
    if (t < 0 || t >= NUM_TRACKS || !clip_idx_ok(c) || l < 0 || l >= DRUM_LANES
        || cap <= SEQ_STEPS || cap % SEQ_STEPS || cap > CLIP_CAP_MAX) return 0;
    drum_clip_t *dc = inst->tracks[t].drum_clips[c];
    if (!dc || !((dc->real_mask >> l) & 1u)) return 0;
    drum_lane_t *dl = dc->lane_p[l];
    uint32_t h = inst->cb_req_head;
    if (h - __atomic_load_n(&inst->cb_req_tail, __ATOMIC_ACQUIRE) >= 16) return 0;
    inst->cb_req[h % 16].t = (uint8_t)t; inst->cb_req[h % 16].c = (uint8_t)c;
    inst->cb_req[h % 16].cap = (uint16_t)cap;
    inst->cb_req[h % 16].gen = dl->cb_gen;
    inst->cb_req[h % 16].l = (uint8_t)l; inst->cb_req[h % 16].lp = dl;
    dl->cb_pending = 1;
    dl->cb_refused = 0;
    __atomic_store_n(&inst->cb_req_head, h + 1, __ATOMIC_RELEASE);
    return 1;
}

/* SPI thread: a drum lane lets go of its block (it is being reset, cleared,
 * recycled or freed): back onto its grid at once, the block queued for the
 * feeder, and any growth asked for before is not wanted now. Every path that
 * re-initialises or recycles an owned lane calls this first. */
static void lane_release(seq8_instance_t *inst, drum_lane_t *dl) {
    if (!dl) return;
    dl->cb_gen++;
    dl->cb_pending = 0;
    dl->cb_refused = 0;
    if (!dl->clip.ext || inst->lane_keep) return;
    /* the queue full (it is sized so that cannot happen): the lane stays grown
     * and bound rather than lose its block */
    if (inst->cb_rel_head - __atomic_load_n(&inst->cb_rel_tail, __ATOMIC_ACQUIRE) >= CB_REL_RING) return;
    cb_rel_push(inst, clip_leave_block(&dl->clip));
    inst->ub_check = 1;                          /* the last grown one gone: the Undo blocks too (once a block) */
}

/* FEEDER: answer the requests and free what was let go. The save worker runs
 * on this thread too, so a block is never freed under a save pass. A clip's
 * `ext` is read once: if the SPI thread lets it go meanwhile, the answer
 * names a block the clip no longer has and is dropped (clip_grow_apply). */
static void cb_service(seq8_instance_t *inst) {
    const uint32_t pass = __atomic_add_fetch(&inst->cb_pass, 1, __ATOMIC_ACQ_REL);
    for (;;) {
        uint32_t t = inst->cb_rel_tail;
        if (t == __atomic_load_n(&inst->cb_rel_head, __ATOMIC_ACQUIRE)) break;
        if (pass - inst->cb_rel_at[t % CB_REL_RING] < CB_GRACE_PASSES) break;   /* in order: the rest are newer */
        cb_free(inst->cb_rel[t % CB_REL_RING]);
        __atomic_store_n(&inst->cb_rel_tail, t + 1, __ATOMIC_RELEASE);
    }
    for (;;) {
        uint32_t t = inst->cb_req_tail;
        if (t == __atomic_load_n(&inst->cb_req_head, __ATOMIC_ACQUIRE)) break;
        uint32_t dh = inst->cb_done_head;
        if (dh - __atomic_load_n(&inst->cb_done_tail, __ATOMIC_ACQUIRE) >= 16) break;   /* next time */
        const int tr = inst->cb_req[t % 16].t, c = inst->cb_req[t % 16].c, l = inst->cb_req[t % 16].l;
        const uint32_t cap = inst->cb_req[t % 16].cap;
        /* a lane's memory is never freed while the instance lives: reading a
         * lane recycled since is safe, and its answer is dropped (cb_gen) */
        drum_lane_t *lp = (drum_lane_t *)inst->cb_req[t % 16].lp;
        void *blk = __atomic_load_n(l == CB_NO_LANE ? &inst->tracks[tr].clips[c].ext : &lp->clip.ext, __ATOMIC_ACQUIRE);
        int fresh = 0, ok;
        if (!blk) { blk = cb_reserve(); fresh = 1; }
        ok = blk && cb_commit(blk, cap);
        if (!ok && fresh) { cb_free(blk); blk = NULL; }
        inst->cb_done[dh % 16].t = (uint8_t)tr; inst->cb_done[dh % 16].c = (uint8_t)c;
        inst->cb_done[dh % 16].cap = (uint16_t)cap; inst->cb_done[dh % 16].blk = blk;
        inst->cb_done[dh % 16].fresh = (uint8_t)fresh; inst->cb_done[dh % 16].ok = (uint8_t)ok;
        inst->cb_done[dh % 16].gen = inst->cb_req[t % 16].gen;
        inst->cb_done[dh % 16].l = (uint8_t)l; inst->cb_done[dh % 16].lp = lp;
        __atomic_store_n(&inst->cb_done_head, dh + 1, __ATOMIC_RELEASE);
        __atomic_store_n(&inst->cb_req_tail, t + 1, __ATOMIC_RELEASE);
    }
    {   /* the Undo / Redo blocks: committed to the largest grown clip. They
         * only grow (a block in use is never shrunk under it); the SPI thread
         * asks for them to be freed (ub_drop) when no grown clip is left. */
        if (__atomic_load_n(&inst->ub_drop, __ATOMIC_ACQUIRE)) {
            for (int i = 0; i < 2; i++) {
                for (int k = 0; k < UNDO_MAX_CLIPS; k++) {
                    cb_free(inst->ub_blk[i][k]);
                    __atomic_store_n(&inst->ub_cap[i][k], 0, __ATOMIC_RELEASE);
                    __atomic_store_n(&inst->ub_blk[i][k], NULL, __ATOMIC_RELEASE);
                }
                for (int k = 0; k < DRUM_LANES; k++) {
                    cb_free(inst->dub_blk[i][k]);
                    __atomic_store_n(&inst->dub_cap[i][k], 0, __ATOMIC_RELEASE);
                    __atomic_store_n(&inst->dub_blk[i][k], NULL, __ATOMIC_RELEASE);
                }
                for (int k = 0; k < RUB_MAX; k++) {
                    cb_free(inst->rub_blk[i][k]);
                    __atomic_store_n(&inst->rub_cap[i][k], 0, __ATOMIC_RELEASE);
                    __atomic_store_n(&inst->rub_blk[i][k], NULL, __ATOMIC_RELEASE);
                }
            }
            __atomic_store_n(&inst->ub_drop, 0, __ATOMIC_RELEASE);
        }
        /* none grows while a song edit's copies are being built: the bytes
         * promised to them (song_promised) were checked against the budget
         * when the edit was taken, and a block grown here meanwhile would
         * leave a copy that passed that check short of room (they grow once
         * the copies are in) */
        const int wait = song_promised(inst) != 0;
        uint32_t want = 0, lwant = 0, lmost = 0;
        for (int tr = 0; !wait && tr < NUM_TRACKS; tr++)
            for (int c = 0; c < CLIP_SLOTS; c++) {
                if (!clip_idx_ok(c) || !hid_row_inited(inst, c)) continue;
                const clip_t *x = &inst->tracks[tr].clips[c];
                if (__atomic_load_n(&x->ext, __ATOMIC_ACQUIRE)) {
                    uint32_t cap = __atomic_load_n(&x->cap, __ATOMIC_RELAXED);
                    if (cap > want) want = cap;
                }
                /* drum lanes: the longest grown lane, and the most in one clip */
                const drum_clip_t *dc = __atomic_load_n(&inst->tracks[tr].drum_clips[c], __ATOMIC_ACQUIRE);
                if (!dc) continue;
                uint32_t n = 0;
                for (int l = 0; l < DRUM_LANES; l++) {
                    const drum_lane_t *lp = __atomic_load_n(&dc->lane_p[l], __ATOMIC_ACQUIRE);
                    if (!lp || !__atomic_load_n(&lp->clip.ext, __ATOMIC_ACQUIRE)) continue;
                    const uint32_t cap = __atomic_load_n(&lp->clip.cap, __ATOMIC_RELAXED);
                    if (cap > lwant) lwant = cap;
                    n++;
                }
                if (n > lmost) lmost = n;
            }
        for (int i = 0; i < 2 && lwant > SEQ_STEPS; i++)
            for (uint32_t k = 0; k < lmost && k < DRUM_LANES && cb_retry_ok(&g_memo_ub); k++) {
                if (__atomic_load_n(&inst->dub_cap[i][k], __ATOMIC_RELAXED) >= lwant) continue;
                void *b = inst->dub_blk[i][k];
                if (!b && !(b = cb_reserve())) break;
                if (!cb_commit(b, lwant)) { if (!inst->dub_blk[i][k]) cb_free(b); cb_note_result(&g_memo_ub, 0); break; }
                cb_note_result(&g_memo_ub, 1);
                __atomic_store_n(&inst->dub_blk[i][k], b, __ATOMIC_RELEASE);
                __atomic_store_n(&inst->dub_cap[i][k], lwant, __ATOMIC_RELEASE);
            }
        {   /* the drum row images' pool: what a prep asked */
            const uint32_t rn = __atomic_load_n(&inst->rub_want_n, __ATOMIC_ACQUIRE);
            const uint32_t rc = __atomic_load_n(&inst->rub_want_cap, __ATOMIC_ACQUIRE);
            for (int i = 0; i < 2 && rc > SEQ_STEPS && !wait; i++)
                for (uint32_t k = 0; k < rn && k < RUB_MAX && cb_retry_ok(&g_memo_ub); k++) {
                    if (__atomic_load_n(&inst->rub_cap[i][k], __ATOMIC_RELAXED) >= rc) continue;
                    void *b = inst->rub_blk[i][k];
                    if (!b && !(b = cb_reserve())) break;
                    if (!cb_commit(b, rc)) { if (!inst->rub_blk[i][k]) cb_free(b); cb_note_result(&g_memo_ub, 0); break; }
                    cb_note_result(&g_memo_ub, 1);
                    __atomic_store_n(&inst->rub_blk[i][k], b, __ATOMIC_RELEASE);
                    __atomic_store_n(&inst->rub_cap[i][k], rc, __ATOMIC_RELEASE);
                }
        }
        /* slot 0 to the largest grown clip; a slot past it to what an
         * edit's prep asked (ub_want) */
        for (int k = 0; k < UNDO_MAX_CLIPS && cb_retry_ok(&g_memo_ub); k++) {
            const uint32_t w = k ? __atomic_load_n(&inst->ub_want[k], __ATOMIC_ACQUIRE) : want;
            if (w <= SEQ_STEPS || wait) continue;
            for (int i = 0; i < 2 && cb_retry_ok(&g_memo_ub); i++) {
                if (__atomic_load_n(&inst->ub_cap[i][k], __ATOMIC_RELAXED) >= w) continue;
                void *b = inst->ub_blk[i][k];
                if (!b && !(b = cb_reserve())) break;
                if (!cb_commit(b, w)) { if (!inst->ub_blk[i][k]) cb_free(b); cb_note_result(&g_memo_ub, 0); break; }
                cb_note_result(&g_memo_ub, 1);
                __atomic_store_n(&inst->ub_blk[i][k], b, __ATOMIC_RELEASE);
                __atomic_store_n(&inst->ub_cap[i][k], w, __ATOMIC_RELEASE);
            }
        }
    }
    {   /* a Slicer step's region copies: as many notes as the Slicer track
         * with the most in its region copies holds, and room to grow */
        const uint64_t m = song_hid_mask(&inst->song);
        uint32_t want = 0;
        for (int tr = 0; m && tr < NUM_TRACKS; tr++) {
            if (__atomic_load_n(&inst->tracks[tr].pad_mode, __ATOMIC_RELAXED) != PAD_MODE_SLICER) continue;
            uint32_t n = 0;
            for (int h = 0; h < CLIP_SLOTS - CLIP_HID0; h++)
                if (((m >> h) & 1u) && hid_row_inited(inst, CLIP_HID0 + h))
                    n += __atomic_load_n(&inst->tracks[tr].clips[CLIP_HID0 + h].note_count, __ATOMIC_RELAXED);
            if (n > want) want = n;
        }
        if (want) want += want / 4 + MAX_NOTES_PER_CLIP;
        if (want > SHU_NOTES_MAX) want = (uint32_t)SHU_NOTES_MAX;
        for (int i = 0; i < 2 && want && cb_retry_ok(&g_memo_ub); i++) {
            if (__atomic_load_n(&inst->shu_cap[i], __ATOMIC_RELAXED) >= want) continue;
            void *b = inst->shu_blk[i];
            if (!b && !(b = shu_reserve())) break;
            if (!shu_commit(b, want)) { if (!inst->shu_blk[i]) cb_free(b); cb_note_result(&g_memo_ub, 0); break; }
            cb_note_result(&g_memo_ub, 1);
            __atomic_store_n(&inst->shu_blk[i], b, __ATOMIC_RELEASE);
            __atomic_store_n(&inst->shu_cap[i], want, __ATOMIC_RELEASE);
        }
    }
    pa_grow_service(inst);
    lub_service(inst);
}

/* SPI thread: snapshot clip `src` into Undo/Redo slot `dst` (one of
 * undo_clips[] / redo_clips[]). A grown clip borrows the slot's block
 * (ub_blk, that side, that slot), sized to it; a 256-step clip puts the slot
 * back on its own grid. A refusal
 * (no block ready, or a slot with none) leaves the slot on its grid and marks
 * the step (undo_bad / redo_bad): it is then refused whole, never restored
 * from what the slot held before. */
static int undo_snap(seq8_instance_t *inst, clip_t *dst, const clip_t *src) {
    const int side = dst >= inst->redo_clips && dst < inst->redo_clips + UNDO_MAX_CLIPS;
    const int slot = (int)(dst - (side ? inst->redo_clips : inst->undo_clips));
    uint8_t *bad = side ? &inst->redo_bad : &inst->undo_bad;
    if (dst->ext) { dst->ext = NULL; clip_bind(dst); }        /* its own grid unless taken below */
    if (!src->ext) return clip_copy(dst, src);
    void *b = !__atomic_load_n(&inst->ub_drop, __ATOMIC_ACQUIRE)
              ? __atomic_load_n(&inst->ub_blk[side][slot], __ATOMIC_ACQUIRE) : NULL;
    uint32_t have = b ? __atomic_load_n(&inst->ub_cap[side][slot], __ATOMIC_ACQUIRE) : 0;
    if (!b || have < src->cap) {
        if (!clip_bound_ok(dst)) clip_bind(dst);              /* a slot never used: bound, empty */
        *bad = 1;
        return 0;
    }
    dst->ext = b; dst->cap = src->cap;                        /* sized to the clip it holds */
    clip_bind(dst);
    return clip_copy(dst, src);
}

/* SPI thread: can't this step's clips be restored? A snapshot was refused,
 * or one would not fit the clip it goes back to (the clip let its block go,
 * or shrank, since). Checked before anything is restored: never half. */
static int undo_step_unrestorable(const seq8_instance_t *inst, uint8_t bad, const clip_t *clips,
                                  const uint8_t *tracks, const uint8_t *indices, uint8_t count) {
    if (bad) return 1;
    for (int i = 0; i < (int)count; i++) {
        const clip_t *live = &inst->tracks[tracks[i]].clips[indices[i]];
        if (clips[i].ext && (!live->ext || live->cap < clips[i].cap)) return 1;
    }
    return 0;
}

/* SPI thread: are the Undo blocks committed past what is grown now (a
 * longer clip or lane than any grown, or more lane blocks than the drum
 * clip with the most grown lanes has)? The feeder's sizing, read here. */
static int ub_oversized(const seq8_instance_t *inst) {
    uint32_t want = 0, lwant = 0, lmost = 0;
    for (int t = 0; t < NUM_TRACKS; t++)
        for (int c = 0; c < CLIP_SLOTS; c++) {
            if (!clip_idx_ok(c) || !hid_row_inited(inst, c)) continue;
            const clip_t *x = &inst->tracks[t].clips[c];
            if (x->ext && x->cap > want) want = x->cap;
            const drum_clip_t *dc = inst->tracks[t].drum_clips[c];
            if (!dc) continue;
            uint32_t n = 0;
            for (int l = 0; l < DRUM_LANES; l++) {
                if (!((dc->real_mask >> l) & 1u) || !dc->lane_p[l]->clip.ext) continue;
                if (dc->lane_p[l]->clip.cap > lwant) lwant = dc->lane_p[l]->clip.cap;
                n++;
            }
            if (n > lmost) lmost = n;
        }
    for (int i = 0; i < 2; i++) {
        if (inst->ub_blk[i][0] && inst->ub_cap[i][0] > (want > SEQ_STEPS ? want : 0)) return 1;
        for (int k = 1; k < UNDO_MAX_CLIPS; k++)
            if (inst->ub_blk[i][k] && inst->ub_cap[i][k] > (inst->ub_want[k] > SEQ_STEPS ? inst->ub_want[k] : 0)) return 1;
        for (int k = 0; k < DRUM_LANES; k++)
            if (inst->dub_blk[i][k] && ((uint32_t)k >= lmost || lwant <= SEQ_STEPS || inst->dub_cap[i][k] > lwant)) return 1;
        for (int k = 0; k < RUB_MAX; k++)
            if (inst->rub_blk[i][k] && (k >= inst->rub_want_n || inst->rub_cap[i][k] > inst->rub_want_cap)) return 1;
    }
    return 0;
}
/* Does a valid drum row image hold a grown lane in a rub block? */
static int rub_held(const seq8_instance_t *inst) {
    for (int s = 0; s < (int)inst->drum_row_undo_valid && s < 2; s++) if (inst->drum_row_undo_lanes[s].ng) return 1;
    for (int s = 0; s < (int)inst->drum_row_redo_valid && s < 2; s++) if (inst->drum_row_redo_lanes[s].ng) return 1;
    return 0;
}
/* ...and does an Undo or Redo step hold one of them? (slot i: its clip
 * snapshot, in a valid step, is on a block) */
static int ub_slot_held(const seq8_instance_t *inst, int i) {
    return (inst->undo_valid && i < inst->undo_clip_count && inst->undo_clips[i].ext)
        || (inst->redo_valid && i < inst->redo_clip_count && inst->redo_clips[i].ext);
}
/* ...and is any clip Undo block made? */
static int ub_any(const seq8_instance_t *inst) {
    for (int i = 0; i < 2; i++)
        for (int k = 0; k < UNDO_MAX_CLIPS; k++) if (inst->ub_blk[i][k]) return 1;
    return 0;
}
static int ub_in_use(const seq8_instance_t *inst) {
    for (int i = 0; i < UNDO_MAX_CLIPS; i++)
        if (ub_slot_held(inst, i)) return 1;
    for (int l = 0; l < DRUM_LANES; l++)
        if ((inst->drum_undo_valid && inst->dsnap_blk[0][l]) || (inst->drum_redo_valid && inst->dsnap_blk[1][l])) return 1;
    return rub_held(inst);
}

/* SPI thread: no grown clip is left — the Undo blocks can go (the feeder
 * frees them). Slots on them go back to their grids, and Undo/Redo steps
 * holding a grown clip go with them. */
static void undo_blocks_drop(seq8_instance_t *inst) {
    for (int i = 0; i < UNDO_MAX_CLIPS; i++) {
        if (inst->undo_clips[i].ext) { inst->undo_clips[i].ext = NULL; clip_bind(&inst->undo_clips[i]); inst->undo_valid = 0; }
        if (inst->redo_clips[i].ext) { inst->redo_clips[i].ext = NULL; clip_bind(&inst->redo_clips[i]); inst->redo_valid = 0; }
    }
    for (int l = 0; l < DRUM_LANES; l++) {     /* a drum image with a grown lane in a block */
        if (inst->dsnap_blk[0][l]) inst->drum_undo_valid = 0;
        if (inst->dsnap_blk[1][l]) inst->drum_redo_valid = 0;
    }
    for (int s = 0; s < 2; s++) {              /* ...a drum row image with one */
        if (inst->drum_row_undo_lanes[s].ng) { inst->drum_row_undo_valid = 0; inst->undo_valid = 0; }
        if (inst->drum_row_redo_lanes[s].ng) { inst->drum_row_redo_valid = 0; inst->redo_valid = 0; }
    }
    __atomic_store_n(&inst->ub_drop, 1, __ATOMIC_RELEASE);
}

/* SPI thread, each block: take the feeder's answers. A fresh block is adopted
 * if the clip is still on its grid; a grown one gets the steps committed
 * for it. An answer the clip has moved past is let go again. */
static int aud_holds_grown(const seq8_instance_t *inst);
static void clip_grow_apply(seq8_instance_t *inst) {
    /* (not while a phrase preview holds a grown clip in its backups: it is
     * grown still, and its Undo block must be there when it comes back) */
    if (inst->ub_check && !aud_holds_grown(inst)) {
        inst->ub_check = 0;
        if ((ub_any(inst) || inst->dub_blk[0][0] || inst->dub_blk[1][0] || inst->rub_blk[0][0] || inst->rub_blk[1][0])
            && !cb_any_grown(inst))
            undo_blocks_drop(inst);
        else if (ub_oversized(inst) && !ub_in_use(inst))
            /* the grown set shrank and no step holds a block: all of them go
             * (no valid step is touched), and the feeder commits them again
             * to what is grown now */
            undo_blocks_drop(inst);
    }
    for (;;) {
        uint32_t t = inst->cb_done_tail;
        if (t == __atomic_load_n(&inst->cb_done_head, __ATOMIC_ACQUIRE)) break;
        const int tr = inst->cb_done[t % 16].t, c = inst->cb_done[t % 16].c;
        const uint32_t cap = inst->cb_done[t % 16].cap;
        void *blk = inst->cb_done[t % 16].blk;
        const int fresh = inst->cb_done[t % 16].fresh, ok = inst->cb_done[t % 16].ok;
        const int l = inst->cb_done[t % 16].l;
        drum_lane_t *lp = (drum_lane_t *)inst->cb_done[t % 16].lp;
        int current;
        clip_t *cl;
        if (l == CB_NO_LANE) {
            current = inst->cb_done[t % 16].gen == inst->cb_gen[tr][c];
            cl = &inst->tracks[tr].clips[c];
            inst->cb_pending[tr][c] = 0;
            if (!ok && current) inst->cb_refused[tr][c] = 1;
        } else {
            /* the same lane, still owned by the same container, not let go since */
            const drum_clip_t *dc = hid_row_inited(inst, c) ? inst->tracks[tr].drum_clips[c] : NULL;
            current = dc && ((dc->real_mask >> l) & 1u) && dc->lane_p[l] == lp
                      && inst->cb_done[t % 16].gen == lp->cb_gen;
            cl = &lp->clip;
            if (inst->cb_done[t % 16].gen == lp->cb_gen) lp->cb_pending = 0;   /* its answer, wherever the lane is */
            if (current && !ok) lp->cb_refused = 1;
        }
        if (ok && fresh && !(current && !cl->ext && hid_row_inited(inst, c) && cap > SEQ_STEPS)) {
            /* not adopted: give the block back — the answer stays until there
             * is room, so the block is never lost */
            if (!cb_rel_push(inst, blk)) break;
            /* the clip grew from an earlier answer: ask again for this size */
            if (current && cl->ext && cap > cl->cap) {
                if (l == CB_NO_LANE) clip_grow_request(inst, tr, c, cap);
                else lane_grow_request(inst, tr, c, l, cap);
            }
            __atomic_store_n(&inst->cb_done_tail, t + 1, __ATOMIC_RELEASE);
            continue;
        }
        __atomic_store_n(&inst->cb_done_tail, t + 1, __ATOMIC_RELEASE);
        if (!ok) { if (current) inst->cb_full = 1; continue; }
        if (fresh) {
            clip_adopt_block(cl, blk, cap);
            inst->note_epoch_t[tr]++;
        } else if (current && cl->ext == blk && cap > cl->cap) {
            cl->cap = (uint16_t)cap;          /* the new steps are committed and empty */
            clip_bind(cl);
            g_ext_gen++;
            inst->note_epoch_t[tr]++;
        }
    }
}

static void bk_service(seq8_instance_t *inst);       /* seq8_bake.c: the feeder bakes a grown clip */
static void bk_shutdown(seq8_instance_t *inst);      /* ...and its results freed (the feeder stopped) */
static void ex_service(seq8_instance_t *inst);       /* seq8_bake.c: ...and renders the export's clips */
static void lane_pool_refill(seq8_instance_t *inst) {
    cb_service(inst);
    bk_service(inst);
    ex_service(inst);
    at_pool_refill(inst);
    hid_pool_refill(inst);
    snap_pool_refill(inst);
    for (;;) {
        uint32_t h = inst->lane_ring_head;
        uint32_t t = __atomic_load_n(&inst->lane_ring_tail, __ATOMIC_ACQUIRE);
        lane_blk_t *b;
        if (h - t >= LANE_SPARE_TARGET) return;
        b = lane_blk_make();
        if (!b) return;
        inst->lane_ring[h & (LANE_RING - 1)] = b;
        __atomic_store_n(&inst->lane_ring_head, h + 1, __ATOMIC_RELEASE);
    }
}

/* Offline instances and the test harness: no feeder, so the pool is topped
 * up inline before each block (as au_offline_pump does for the loader). */
static void lane_pool_pump(seq8_instance_t *inst) {
    if (inst->lane_pump_inline) lane_pool_refill(inst);
}

static void au_thread_unrealtime(void);
/* The feeder only callocs and touches pages, so it gets a small stack. Move
 * locks its whole address space (VmLck = VmSize, measured on the device), so a
 * thread's default 8 MB stack is 8 MB of real memory: it cost more than lazy
 * lanes saved on a one-drum-track project. 256 KB clears PTHREAD_STACK_MIN on
 * every aarch64 glibc. */
#define LANE_FEEDER_STACK  (256u * 1024u)
static void save_worker_poll(seq8_instance_t *inst);   /* seq8_state.c: runs on this thread */
static void take_worker_poll(seq8_instance_t *inst);   /* seq8_resample.c: runs on this thread */
#ifdef SEQ8_TESTING
static size_t g_lane_feeder_stack_seen;   /* the stack the thread really got */
#endif
static void *lane_feeder_main(void *arg) {
    seq8_instance_t *inst = (seq8_instance_t *)arg;
#ifdef SEQ8_TESTING
#ifdef __APPLE__
    g_lane_feeder_stack_seen = pthread_get_stacksize_np(pthread_self());
#else
    {
        pthread_attr_t at;
        size_t sz = 0;
        if (pthread_getattr_np(pthread_self(), &at) == 0) {
            pthread_attr_getstacksize(&at, &sz);
            pthread_attr_destroy(&at);
        }
        g_lane_feeder_stack_seen = sz;
    }
#endif
#endif
    au_thread_unrealtime();            /* off the realtime class, as the loader */
    while (__atomic_load_n(&inst->lane_feeder_run, __ATOMIC_ACQUIRE)) {
        lane_pool_refill(inst);
        save_worker_poll(inst);
        take_worker_poll(inst);
        usleep(4000);
    }
    return NULL;
}

#ifdef SEQ8_TESTING
static int g_lane_test_feeder;         /* a test that wants the real feeder thread sets this */
#endif

static void lane_pool_init(seq8_instance_t *inst) {
    inst->lane_pump_inline = inst->offline ? 1 : 0;
#ifdef SEQ8_TESTING
    if (!g_lane_test_feeder) inst->lane_pump_inline = 1;
#endif
    lane_pool_refill(inst);            /* pre-fill: create_instance is not the audio thread */
    if (inst->lane_pump_inline) return;
    inst->lane_feeder_run = 1;
    {
        pthread_attr_t at;
        int have_at = pthread_attr_init(&at) == 0;
        if (have_at && pthread_attr_setstacksize(&at, LANE_FEEDER_STACK) != 0) {
            pthread_attr_destroy(&at);
            have_at = 0;
        }
        if (pthread_create(&inst->lane_feeder, have_at ? &at : NULL, lane_feeder_main, inst) == 0)
            inst->lane_feeder_started = 1;
        else
            inst->lane_feeder_run = 0;
        if (have_at) pthread_attr_destroy(&at);
    }
}

/* Stops the feeder, and with it the save worker. Before anything it can read
 * is freed: destroy_instance calls this first. */
static void lane_feeder_stop(seq8_instance_t *inst) {
    if (inst->lane_feeder_started) {
        __atomic_store_n(&inst->lane_feeder_run, 0, __ATOMIC_RELEASE);
        pthread_join(inst->lane_feeder, NULL);
        inst->lane_feeder_started = 0;
    }
}

static void lane_pool_shutdown(seq8_instance_t *inst) {
    lane_blk_t *b, *n;
    uint32_t k;
    lane_feeder_stop(inst);
    at_pool_shutdown(inst);
    snap_pool_shutdown(inst);
    state_buf_free(inst);
    for (k = inst->lane_ring_tail; k != inst->lane_ring_head; k++)
        free(inst->lane_ring[k & (LANE_RING - 1)]);
    inst->lane_ring_tail = inst->lane_ring_head;
    for (b = inst->lane_all; b; b = n) { n = b->all_next; cb_free(b->lane.clip.ext); free(b); }   /* a grown lane's block too */
    inst->lane_all = inst->lane_free = NULL;
    inst->lane_owned = 0;
}

/* SPI thread: a lane block from the free stack, else the ring, else (counted
 * in lane_rt_allocs) calloc inline. */
static lane_blk_t *lane_take(seq8_instance_t *inst) {
    lane_blk_t *b = inst->lane_free;
    if (b) { inst->lane_free = b->free_next; b->free_next = NULL; return b; }
    {
        uint32_t t = inst->lane_ring_tail;
        uint32_t h = __atomic_load_n(&inst->lane_ring_head, __ATOMIC_ACQUIRE);
        if (t != h) {
            b = inst->lane_ring[t & (LANE_RING - 1)];
            __atomic_store_n(&inst->lane_ring_tail, t + 1, __ATOMIC_RELEASE);
        }
    }
    if (!b) {
        b = (lane_blk_t *)calloc(1, sizeof(lane_blk_t));
        if (!b) return NULL;
        inst->lane_rt_allocs++;
    }
    b->all_next = inst->lane_all;
    inst->lane_all = b;
    inst->lane_owned++;
    return b;
}

/* Writers: lane l of dc, materialised on first write — defaults, then the
 * shared Iter count, then ONE atomic pointer store, then the mask bit. */
static drum_lane_t *dl_w(seq8_instance_t *inst, drum_clip_t *dc, int l) {
    lane_blk_t *b;
    drum_lane_t *dl;
    if ((dc->real_mask >> l) & 1u) return dc->lane_p[l];
    b = lane_take(inst);
    if (!b) return NULL;
    dl = &b->lane;
    {   /* a recycled block: its generation carries on (an answer asked for its
         * last owner must never match), and it holds no block (lane_release) */
        const uint8_t g = dl->cb_gen;
        if (dl->clip.ext) cb_rel_push(inst, clip_leave_block(&dl->clip));
        memcpy(dl, &g_drum_empty[l], sizeof *dl);
        dl->cb_gen = (uint8_t)(g + 1);
    }
    clip_bind(&dl->clip);            /* the copy's arrays: its own, not the shared lane's */
    dl->clip.loop_cycle = dc->empty_loop_cycle;
    __atomic_store_n(&dc->lane_p[l], dl, __ATOMIC_RELEASE);
    dc->real_mask |= 1u << l;
    return dl;
}

/* dl_w for the audio thread and live input: the pool only, never calloc.
 * NULL when no spare is ready (the write is skipped, as on OOM). */
static drum_lane_t *dl_w_pool(seq8_instance_t *inst, drum_clip_t *dc, int l) {
    if ((dc->real_mask >> l) & 1u) return dc->lane_p[l];
    if (!inst->lane_free
        && inst->lane_ring_tail == __atomic_load_n(&inst->lane_ring_head, __ATOMIC_ACQUIRE))
        return NULL;
    return dl_w(inst, dc, l);
}

/* SPI thread: lane l of dc back to the shared empty lane, its block (and any
 * grown block, lane_release) onto the free stack for the next dl_w — memory
 * asked for a conversion that did not happen goes back to the pool. The
 * block stays in lane_all (freed at destroy); a reader still holding it sees
 * a lane, as for any recycled block. */
static void lane_unown(seq8_instance_t *inst, drum_clip_t *dc, int l) {
    drum_lane_t *dl;
    lane_blk_t *b;
    if (!((dc->real_mask >> l) & 1u)) return;
    dl = dc->lane_p[l];
    lane_release(inst, dl);
    if (dl->clip.ext) return;                    /* (its block could not be let go: it stays owned) */
    dc->real_mask &= ~(1u << l);
    __atomic_store_n(&dc->lane_p[l], &g_drum_empty[l], __ATOMIC_RELEASE);
    b = lane_blk_of(dl);
    b->free_next = inst->lane_free;
    inst->lane_free = b;
}

/* Flatten's Undo (or Redo) step goes: what it kept of a drum track — its
 * drum clips' lanes and their grown blocks — back to the pool (the
 * containers stay, the next drum Flatten's spares). */
static void flat_drop(seq8_instance_t *inst) {
    inst->flat_state = 0;
    for (int c = 0; c < NUM_CLIPS; c++)
        if (inst->flat_drum[c])
            for (int l = 0; l < DRUM_LANES; l++) lane_unown(inst, inst->flat_drum[c], l);
}

/* Shared per-clip lane init (fresh defaults) — used by alloc AND reset. An
 * owned lane is re-initialised in place and stays owned; the unowned lanes
 * already read as defaults, and their shared Iter count restarts. */
static void drum_lanes_init(seq8_instance_t *inst, drum_clip_t *dc) {
    int l;
    for (l = 0; l < DRUM_LANES; l++) {
        if (!((dc->real_mask >> l) & 1u)) continue;
        lane_release(inst, dc->lane_p[l]);       /* a grown lane back onto its grid first */
        drum_lane_defaults(dc->lane_p[l], l);
    }
    dc->empty_loop_cycle = 0;
}

/* clip_init on every lane's CLIP (pfx_params kept): owned lanes
 * in place; the unowned ones already read as clip_init's, so only their
 * shared Iter count restarts. */
static void drum_clip_clips_init(seq8_instance_t *inst, drum_clip_t *dc) {
    int l;
    for (l = 0; l < DRUM_LANES; l++)
        if ((dc->real_mask >> l) & 1u) { lane_release(inst, dc->lane_p[l]); clip_init(&dc->lane_p[l]->clip); }
    dc->empty_loop_cycle = 0;
}

/* A bake's write-back: every lane's clip AND effects to their defaults,
 * then every lane on the grid (tps, len). A lane still on
 * the shared defaults is given memory only when that grid differs from them. */
static void drum_clip_reset_to_grid(seq8_instance_t *inst, drum_clip_t *dc, uint16_t tps, uint16_t len) {
    int l;
    for (l = 0; l < DRUM_LANES; l++) {
        drum_lane_t *ol = dl_rt(dc, l);
        if (!ol) continue;
        lane_release(inst, ol);
        clip_init(&ol->clip);
        drum_pfx_params_init(&ol->pfx_params);
    }
    dc->empty_loop_cycle = 0;                    /* clip_init's loop_cycle = 0, for the unowned */
    for (l = 0; l < DRUM_LANES; l++) {
        drum_lane_t *wl;
        if (!dl_owned(dc, l) && tps == TICKS_PER_STEP && len == SEQ_STEPS_DEFAULT) continue;
        wl = dl_w(inst, dc, l);
        if (!wl) continue;
        wl->clip.ticks_per_step = tps;
        wl->clip.length = len;
    }
}

/* Copy lane sl of src onto lane dl of dst, as every drum clip / row copy does:
 * the step data (conditions and chop fields too), geometry, direction (its
 * pingpong state restarts) and `active` (the note it plays is its track's);
 * `with_pfx`
 * copies the lane's effects as well. An unowned source onto an unowned
 * destination copies the defaults onto the defaults, so nothing is written.
 * Returns the destination lane written, or NULL. */
static drum_lane_t *drum_lane_copy_into(seq8_instance_t *inst, drum_clip_t *dst, int dl,
                                        const drum_clip_t *src, int sl, int with_pfx) {
    drum_lane_t *d;
    const drum_lane_t *s;
    clip_t *dc;
    const clip_t *sc;
    if (!dl_owned(src, sl) && !dl_owned(dst, dl)) return NULL;
    s = dl_r(src, sl);
    /* a grown lane fits only a lane grown as far (the callers refuse first;
     * this never writes a length past the copy's storage) */
    if (s->clip.ext && (!dl_owned(dst, dl) || !dst->lane_p[dl]->clip.ext || dst->lane_p[dl]->clip.cap < s->clip.cap)) return NULL;
    d = dl_w(inst, dst, dl);
    if (!d) return NULL;
    dc = &d->clip; sc = &s->clip;
    {   /* every step the source holds (a grown lane: past 256); storage
         * past that in the copy is cleared */
        const size_t n = sc->cap;
        memcpy(dc->steps,            sc->steps,            n);
        memcpy(dc->step_notes,       sc->step_notes,       n * 8);
        memcpy(dc->step_note_count,  sc->step_note_count,  n);
        memcpy(dc->step_vel,         sc->step_vel,         n);
        memcpy(dc->step_gate,        sc->step_gate,        n * sizeof(uint16_t));
        memcpy(dc->note_tick_offset, sc->note_tick_offset, n * 8 * sizeof(int16_t));
        memcpy(dc->step_iter,    sc->step_iter,    n);
        memcpy(dc->step_random,  sc->step_random,  n);
        memcpy(dc->step_ratchet, sc->step_ratchet, n);
        memcpy(dc->step_xrev,    sc->step_xrev,    n);
        memcpy(dc->step_xsemi,   sc->step_xsemi,   n);
        memcpy(dc->step_xstart,  sc->step_xstart,  n);
        memcpy(dc->step_xlen,    sc->step_xlen,    n);
        if (dc->cap > n) clip_steps_reset(dc, (int)n, (int)dc->cap);
    }
    dc->length         = sc->length;
    dc->loop_start     = sc->loop_start;
    dc->ticks_per_step = sc->ticks_per_step;
    dc->playback_dir   = sc->playback_dir;
    dc->playback_audio_reverse = sc->playback_audio_reverse;
    dc->pp_dir_state   = initial_pp_dir(dc->playback_dir);
    dc->active         = sc->active;
    if (with_pfx) d->pfx_params = s->pfx_params;
    clip_migrate_to_notes(dc);
    return d;
}

static void drum_clips_alloc(seq8_instance_t *inst, seq8_track_t *tr) {
    int c;
    FOR_LIVE_CLIPS(inst, c) {
        if (tr->drum_clips[c]) continue;
        tr->drum_clips[c] = drum_clip_new();
        if (!tr->drum_clips[c]) {
            seq8_ilog(inst, "drum_clips_alloc: calloc failed");
            continue;
        }
    }
}

/* SPI thread: a drum clip for every live clip of track t that has none, taken
 * from the ring the feeder keeps filled (never allocated here). 1 = every
 * one has its drum clip; 0 = the ring ran short (the rest next block). */
static drum_clip_t *dc_ring_take(seq8_instance_t *inst);
static int drum_clips_take(seq8_instance_t *inst, seq8_track_t *tr) {
    int c;
    FOR_LIVE_CLIPS(inst, c) {
        if (tr->drum_clips[c]) continue;
        drum_clip_t *dc = dc_ring_take(inst);
        if (!dc) return 0;
        __atomic_store_n(&tr->drum_clips[c], dc, __ATOMIC_RELEASE);
    }
    return 1;
}

/* SPI thread: clip c of drum track tr has its drum clip — taken from the ring
 * if it had none (never allocated here). 0 = the ring is empty: the caller
 * does not take the write. */
static int drum_clip_ensure(seq8_instance_t *inst, seq8_track_t *tr, int c) {
    if (tr->drum_clips[c]) return 1;
    drum_clip_t *dc = dc_ring_take(inst);
    if (!dc) return 0;
    __atomic_store_n(&tr->drum_clips[c], dc, __ATOMIC_RELEASE);
    return 1;
}

/* destroy_instance ONLY. Everywhere else use drum_clips_reset(inst, ): the remote-UI
 * snapshot (get_param "state") may be serialized on a host worker thread
 * concurrently with set_param (remote_snapshot_rt_safe contract), so instance
 * memory the snapshot can reach must never be freed while the instance lives.
 * Drum-clip allocation is therefore MONOTONIC: calloc on demand, keep until
 * destroy. The host guarantees the worker is idle before destroy/unload.
 * The lanes themselves are freed by lane_pool_shutdown. */
static void drum_clips_free(seq8_track_t *tr) {
    int c;
    for (c = 0; c < CLIP_SLOTS; c++) {
        free(tr->drum_clips[c]);
        tr->drum_clips[c] = NULL;
    }
}

/* Clear-and-keep: re-init every allocated drum clip's lanes without freeing
 * (see the snapshot-safety note on drum_clips_free above). The track's lane
 * notes go back to the defaults with them (the track leaves drum). */
static void drum_clips_reset(seq8_instance_t *inst, seq8_track_t *tr) {
    int c;
    for (c = 0; c < CLIP_SLOTS; c++) {
        if (tr->drum_clips[c]) drum_lanes_init(inst, tr->drum_clips[c]);
    }
    drum_lane_notes_default(tr);
}

/* ------------------------------------------------------------------ */
/* Mute/solo                                                            */
/* ------------------------------------------------------------------ */

static int effective_mute(seq8_instance_t *inst, int t) {
    int i, any_solo = 0;
    /* an export take (export_take_start) plays its track as it is set, muted
     * or soloed out: the export carries every track. States RS_ARMED ..
     * RS_RECORDING (seq8_resample.c). */
    if (inst->resample_hear == t + 1 && inst->resample_state >= 1 && inst->resample_state <= 3) return 0;
    /* The Conductor makes no sound, so solo has nothing to silence there:
     * soloing another track must not mute it or drop the shift it applies
     * (ruled 2026-11-21). Its own MUTE still works. */
    if (inst->tracks[t].pad_mode == PAD_MODE_CONDUCT) return inst->mute[t];   /* B1: solo never mutes the Conductor */
    for (i = 0; i < NUM_TRACKS; i++)
        if (inst->solo[i]) { any_solo = 1; break; }
    return inst->mute[t] || (any_solo && !inst->solo[t]);
}

/* MUTE MODE. An Audio-mode track keeps playing its notes while muted (or
 * soloed out) and is silenced at its audio bus — its chain slot's or its Move
 * bus's own mute — so tails, held notes and anything time-based carry on and
 * come straight back on unmute. Only where the track HAS a bus: a MIDI-routed
 * track and the Conductor mute their notes whatever the setting says. */
static int mute_is_audio(const seq8_instance_t *inst, int t) {
    const seq8_track_t *tr = &inst->tracks[t];
    return inst->mute_audio[t] && tr->pad_mode != PAD_MODE_CONDUCT &&
           (tr->pfx.route == ROUTE_SCHWUNG || tr->pfx.route == ROUTE_MOVE);
}
/* The note paths' gate: muted, and muted the MIDI way. */
static int note_mute(seq8_instance_t *inst, int t) {
    if (inst->rec_on) return 0;                  /* the recorder hears every note (a mute stays live) */
    if (inst->cv[t].run) return 1;               /* converting a clip a block: never heard half converted */
    return effective_mute(inst, t) && !mute_is_audio(inst, t);
}

#define AMUTE_BUS 64        /* amute_tgt: >= this is Move bus (value - AMUTE_BUS), 0-based */
#define AMUTE_MOVE_BUSES 4  /* move_fx:1..4 — ui_engine's MOVE_BUSES */
static void amute_write(int tgt, int on) {
    if (tgt >= AMUTE_BUS) {
        char key[24];
        snprintf(key, sizeof key, "move_fx:%d:muted", tgt - AMUTE_BUS + 1);
        g_ext->set_slot_param(0, key, on ? "1" : "0");
    } else {
        g_ext->set_slot_param(tgt, "slot:muted", on ? "1" : "0");
    }
}
/* Once per block (render_block): every Audio-mode track's bus follows its
 * effective mute — a mute, a solo elsewhere, a scene or snapshot recall, an
 * export take that plays it anyway — the block it changes. Writes only on a
 * change; a target the track left (a route, slot or channel change, or Mute
 * set back to MIDI) is unmuted on the way out. MIDI-mode tracks are never
 * written, so a bus mute set by hand in the sound menu is left alone there.
 * The host's setters are RT-safe (flags and atomics). Not on an offline take:
 * it renders one track on its own copy and never touches the live mix. */
static void amute_apply(seq8_instance_t *inst) {
    int t;
    if (inst->offline || !g_ext || !g_ext->set_slot_param) return;
    for (t = 0; t < NUM_TRACKS; t++) {
        int tgt = -1, on = 0;
        if (mute_is_audio(inst, t)) {
            const seq8_track_t *tr = &inst->tracks[t];
            if (tr->pfx.route == ROUTE_MOVE)
                tgt = AMUTE_BUS + (tr->channel < AMUTE_MOVE_BUSES ? tr->channel : AMUTE_MOVE_BUSES - 1);
            else
                tgt = tr->pfx.slot;
            on = effective_mute(inst, t);
        }
        if (tgt == inst->amute_tgt[t] && (tgt < 0 || on == inst->amute_on[t])) continue;
        if (inst->amute_tgt[t] >= 0 && inst->amute_tgt[t] != tgt && inst->amute_on[t])
            amute_write(inst->amute_tgt[t], 0);
        if (tgt >= 0) amute_write(tgt, on);
        inst->amute_tgt[t] = (int8_t)tgt;
        inst->amute_on[t]  = (uint8_t)on;
    }
}

/* A Slicer does not follow the Conductor until asked: a break or a chop is not
 * something to repitch by a key. It answers to the Conductor's RESPONDER bank
 * like every track (Josh, 2026-11-12: "Can't that be handled the way other
 * tracks handle it?"), so "off by default" is its RESPONDER turned off in
 * every Conductor clip — when a track becomes a Slicer, and when a Conductor
 * is made while Slicers are there. */
static void cond_resp_off_track(seq8_instance_t *inst, int t) {
    int c;
    if (inst->conductor_track < 0 || t == inst->conductor_track) return;
    FOR_LIVE_CLIPS(inst, c) inst->tracks[inst->conductor_track].clips[c].cond_resp[t] = 0;
}
static void cond_resp_off_slicers(seq8_instance_t *inst) {
    int t;
    for (t = 0; t < NUM_TRACKS; t++)
        if (inst->tracks[t].pad_mode == PAD_MODE_SLICER) cond_resp_off_track(inst, t);
}

static int effective_drum_mute(seq8_track_t *tr, int l) {
    uint32_t bit = 1u << (uint32_t)l;
    if (tr->drum_lane_mute & bit) return 1;
    if (tr->drum_lane_solo && !(tr->drum_lane_solo & bit)) return 1;
    return 0;
}

/* silence_muted_tracks defined after pfx_note_off below */

/* Forward declarations for note-centric helpers (defined after clip_init) */
static int  clip_insert_note(clip_t *cl, uint32_t tick, uint16_t gate, uint8_t pitch, uint8_t vel);
static void clip_migrate_to_notes(clip_t *cl);
static void clip_build_steps_from_notes(clip_t *cl);
static void silence_track_notes_v2(seq8_instance_t *inst, seq8_track_t *tr);
static void pp_push(seq8_instance_t *inst, seq8_track_t *tr, uint8_t pitch, uint8_t src_pitch, uint16_t ticks, uint8_t lane);
static void song_carry_end_pitch(seq8_instance_t *inst, seq8_track_t *tr, uint8_t pitch);
static void song_carry_end_lane(seq8_instance_t *inst, seq8_track_t *tr, uint8_t lane);
static void song_carry_end_out(seq8_instance_t *inst, seq8_track_t *tr, const uint8_t *gen, int gc, uint16_t skey);
static void song_carry_rekey(seq8_instance_t *inst, seq8_track_t *tr, uint8_t key);
static void song_carry_end_note(seq8_instance_t *inst, seq8_track_t *tr, uint8_t pitch);
static void song_drum_lane_ends(seq8_instance_t *inst, seq8_track_t *tr, drum_pfx_t *px, uint16_t skey, uint8_t pitch);
static void song_carry_silence(seq8_instance_t *inst, seq8_track_t *tr);
static void song_carry_hand_off(seq8_instance_t *inst, seq8_track_t *tr);
static void song_carry_tick(seq8_instance_t *inst, seq8_track_t *tr);
static void post_release_all(seq8_instance_t *inst, seq8_track_t *tr);
static void clip_pfx_params_init(clip_pfx_params_t *p);
/* v=34 trig conditions — defined after effective_note_tick */
static int  step_trig_pass(const clip_t *cl, uint16_t sidx, uint32_t cycle, uint32_t *rng);
static void pfx_sync_from_clip(seq8_track_t *tr);
static void drum_pfx_apply_params(drum_pfx_t *px, const drum_pfx_params_t *p);
static uint32_t effective_note_tick(const note_t *n, const clip_t *cl, int quantize);
static uint16_t note_step(uint32_t tick, uint16_t cap, uint16_t tps);
static inline int16_t note_step_off(uint32_t tick, uint16_t sidx, uint16_t tps, uint16_t cap);

/* ------------------------------------------------------------------ */
/* Utility                                                              */
/* ------------------------------------------------------------------ */

static int my_atoi(const char *s) {
    int sign = 1, v = 0;
    if (!s) return 0;
    while (*s == ' ' || *s == '\t') s++;
    if      (*s == '-') { sign = -1; s++; }
    else if (*s == '+') { s++; }
    while (*s >= '0' && *s <= '9') { v = v * 10 + (*s++ - '0'); }
    return v * sign;
}

static int clamp_i(int v, int lo, int hi) {
    return v < lo ? lo : (v > hi ? hi : v);
}

static int pfx_rand(play_fx_t *fx, int lo, int hi) {
    uint32_t x = fx->rng;
    x ^= x << 13; x ^= x >> 17; x ^= x << 5;
    fx->rng = x;
    return lo + (int)(x % (uint32_t)(hi - lo + 1));
}

static void seq8_ilog(seq8_instance_t *inst, const char *msg) {
    if (!inst || !inst->log_fp) return;
    fprintf(inst->log_fp, "%s\n", msg);
    fflush(inst->log_fp);
}

/* Debug probes call seq8_ilog (synchronous fprintf + fflush). On hot paths
 * (per-note inserts, per-block playhead checks, per-tick repeat invariants) the
 * forced writes can starve the audio thread → RT throttling → device freeze.
 * They MUST NOT ship enabled. Guard every hot-path probe with
 * `#if SEQ8_DEBUG_PROBES`; default OFF strips them entirely from release builds.
 * Flip to 1 and rebuild to re-enable for debugging. */
#ifndef SEQ8_DEBUG_PROBES
#define SEQ8_DEBUG_PROBES 0
#endif

/* Per-parameter automation is a SECTION of the state file, but its code lives
 * in seq8_param_auto.c further down (it needs the instance type, which is
 * declared above, while the serializer below needs these). */
static void pa_serialize(seq8_instance_t *inst, FILE *fp);
static void pa_serialize_locked(seq8_instance_t *inst, FILE *fp);
static uint32_t pa_read_seq(const seq8_instance_t *inst);
static uint32_t pa_read_seq_after(const seq8_instance_t *inst);
static void pa_parse(seq8_instance_t *inst, const char *buf, size_t blen);
static void pa_reset_all(seq8_instance_t *inst);
static void pa_copy_clip(seq8_instance_t *inst, int st, int sc, int dt, int dc);
static void pa_pin_clip_length(seq8_instance_t *inst, int track, int clip,
                               uint32_t old_start, uint32_t old_ticks);
static void pa_move_clip(seq8_instance_t *inst, int st, int sc, int dt, int dc);
static void pa_undo_capture(seq8_instance_t *inst, pa_entry_t *dst, uint8_t *count,
                            uint8_t *partial, int t, int c);
static void pa_undo_restore(seq8_instance_t *inst, pa_entry_t *src, uint8_t count,
                            uint8_t partial, int t, int c);

#include "seq8_state.c"

/* ------------------------------------------------------------------ */
/* MIDI output helpers                                                  */
/* ------------------------------------------------------------------ */

/* Send 3-byte MIDI message. Routes on fx->route:
 *   ROUTE_SCHWUNG  → midi_send_internal_slot (addressed chain slot, immediate)
 *   ROUTE_MOVE     → midi_inject_to_move (cable 2, CIN from status; NULL-safe)
 *   ROUTE_EXTERNAL → host->midi_send_external (shim audio-thread SPSC ring) */
/* ---- where a track's MIDI actually goes ----------------------------------
 *
 * A track owns its instrument, so normally the destination IS the track's own
 * route/slot. The one exception is `MIDI to Track N`: that track plays ANOTHER
 * track's instrument, and the two must not drift, so the target is resolved
 * here at emit rather than copied into the follower when it is assigned.
 *
 * ⚠ The CHANNEL is part of the destination, not decoration. Move addresses its
 * four instruments BY MIDI CHANNEL, so following a Move track means rewriting
 * the channel nibble to the target's — emitting the follower's own channel
 * would play a different Move instrument than the one on screen.
 *
 * ⭑ A target that is not itself an instrument (a MIDI track, whether plain
 * external or another follower) is REJECTED, not followed. That is what makes
 * routing cycles unrepresentable instead of something to detect: a follower's
 * own route is ROUTE_EXTERNAL, so a chain of followers can never resolve.
 *
 * Realtime: two array reads and no allocation — safe from the emit path. */
#define MIDI_DEST_KEEP_CH 0xFF

typedef struct {
    uint8_t route;
    uint8_t slot;
    uint8_t channel;   /* 0-15, or MIDI_DEST_KEEP_CH to keep the caller's */
    uint8_t emit;      /* 0 = drop: a follower pointing at a non-instrument */
} midi_dest_t;

static midi_dest_t midi_dest_resolve(uint8_t route, uint8_t slot, uint8_t midi_to) {
    midi_dest_t d;
    d.route = route; d.slot = slot; d.channel = MIDI_DEST_KEEP_CH; d.emit = 1;
    /* NONE: the one gate for notes, drum lanes, panic and the stop-time offs —
     * every dispatch site reads d.emit before touching a route. */
    if (route == ROUTE_NONE) { d.emit = 0; return d; }
    /* `midi_to` means something only on a MIDI track — exactly where the row
     * that sets it is shown. Gating HERE rather than clearing it on every route
     * change is what makes a leftover target harmless: picking `Move 2` on a
     * track that was following track 3 plays Move 2, and coming back to MIDI
     * finds the old target still there. Reading it unconditionally would have
     * made a Move-routed track silently keep following. */
    if (!midi_to || route != ROUTE_EXTERNAL) return d;
    if (!g_inst || midi_to > NUM_TRACKS) { d.emit = 0; return d; }
    {
        const seq8_track_t *tgt = &g_inst->tracks[midi_to - 1];
        if (tgt->pfx.route != ROUTE_SCHWUNG && tgt->pfx.route != ROUTE_MOVE) {
            d.emit = 0;
            return d;
        }
        d.route   = tgt->pfx.route;
        d.slot    = tgt->pfx.slot;
        d.channel = (uint8_t)(tgt->channel & 0x0F);
    }
    return d;
}

/* The track's MIDI FX module already ran on what it plays -- PRE on what was
 * played (pre_handback), POST on what the track plays (post_handback) -- so
 * its effects' output goes on PAST the module: a Schwung track's own slot is
 * reached direct (to its instrument), Move / the port as usual. Called by both
 * emitters once the destination and its channel are final. Returns 1 if it
 * took the message. */
static int via_slot_divert(uint8_t track_idx, const midi_dest_t *dst,
                           uint8_t status, uint8_t d1, uint8_t d2) {
    if (!g_inst || !g_host || track_idx >= NUM_TRACKS) return 0;
    const seq8_track_t *tr = &g_inst->tracks[track_idx];
    if (!tr->fx_pre && !tr->fx_post) return 0;
    if (dst->route == ROUTE_SCHWUNG && dst->slot == tr->pfx.slot &&
            g_ext && g_ext->midi_send_slot_direct) {
        const uint8_t msg[4] = { (uint8_t)(status >> 4), status, d1, d2 };
        g_ext->midi_send_slot_direct((int)dst->slot, msg, 4);
        return 1;
    }
    return 0;
}

/* PRE: a played note into the track's own slot, to run through its MIDI FX
 * (whose output comes back to pre_handback). Returns 1 if it was taken. */
static int pre_divert(seq8_instance_t *inst, seq8_track_t *tr, uint8_t status, uint8_t d1, uint8_t d2) {
    if (!tr->fx_pre || inst->pre_returning || !g_host || !g_host->midi_send_internal_slot) return 0;
    if (tr->pfx.route == ROUTE_NONE || tr->pad_mode == PAD_MODE_CONDUCT) return 0;
    const uint8_t st = (uint8_t)((status & 0xF0) | (tr->channel & 0x0F));
    const uint8_t msg[4] = { (uint8_t)(st >> 4), st, d1, d2 };
    g_host->midi_send_internal_slot((int)tr->pfx.slot, msg, 4);
    return 1;
}

/* ---- POST: the track's notes into its MIDI FX module (fx_post) ---- */

static uint64_t pfx_gate_smp(seq8_instance_t *inst, seq8_track_t *tr);

/* Does what this track plays go into its module first? Not while the
 * module's own output is coming back through the track (post_returning). */
static inline int post_takes(const seq8_instance_t *inst, const seq8_track_t *tr) {
    return tr->fx_post && !inst->post_returning && tr->pfx.route != ROUTE_NONE
        && tr->pad_mode != PAD_MODE_CONDUCT;
}

static int lead_hold(uint8_t route, uint8_t slot, uint8_t midi_to,
                     int track, int kind, int lane, uint8_t st, uint8_t d1, uint8_t d2);

static void post_raw_send_now(seq8_track_t *tr, uint8_t st, uint8_t d1, uint8_t d2) {
    if (!g_host || !g_host->midi_send_internal_slot) return;
    if ((st & 0xF0) == 0x90 && d2 > 0) tr->post.n_sent++;
    const uint8_t msg[4] = { (uint8_t)(st >> 4), st, d1, d2 };
    g_host->midi_send_internal_slot((int)tr->pfx.slot, msg, 4);
}
/* What the module hands back plays at once (post_handback runs after the
 * render, never held), so the LEAD is taken here, going in: held like the
 * track's own notes when they end up anywhere but Move. */
static void post_raw_send(seq8_track_t *tr, uint8_t type, uint8_t d1, uint8_t d2) {
    const uint8_t st = (uint8_t)(type | (tr->channel & 0x0F));
    if (lead_hold(tr->pfx.route, tr->pfx.slot, tr->pfx.midi_to, tr->pfx.track_idx, LEAD_POST, 0, st, d1, d2)) return;
    post_raw_send_now(tr, st, d1, d2);
}

/* A note-on into the module, now or -- swung, or held by a groove -- when the
 * track's own effects would have sent it. A pitch already in there is closed
 * first, so the module never holds two of one note. */
static void post_raw_on(seq8_instance_t *inst, seq8_track_t *tr, uint8_t p, uint8_t vel) {
    post_raw_t *r = &tr->post;
    const uint64_t now = tr->pfx.sample_counter;
    if (p > 127) return;
    if (r->held[p]) {
        if (!r->on_at[p]) post_raw_send(tr, 0x80, p, 0);   /* sent: close it; parked: it never went */
        r->held[p] = 0; r->on_at[p] = 0; r->off_at[p] = 0;
    }
    const uint64_t park = (inst->emit_bypass_swing || inst->in_queue_drain)
                        ? 0 : groove_park_now(inst, (int)tr->pfx.track_idx);
    r->held[p] = 1; r->on_time[p] = now; r->gate[p] = 0; r->park[p] = park; r->vel[p] = vel;
    if (park) { r->on_at[p] = now + park; r->pending = 1; }
    else post_raw_send(tr, 0x90, p, vel);
}

/* Its note-off: at the end of `gate` (0 = now), waiting as long as its
 * note-on was held, and never before its note-on. */
static void post_raw_off(seq8_track_t *tr, uint8_t p, uint64_t gate) {
    post_raw_t *r = &tr->post;
    const uint64_t now = tr->pfx.sample_counter;
    if (p > 127 || !r->held[p]) return;
    uint64_t at = gate ? r->on_time[p] + gate + r->park[p] : now;
    if (r->on_at[p] && at < r->on_at[p]) at = r->on_at[p];
    if (at > now) { r->off_at[p] = at; r->pending = 1; return; }
    post_raw_send(tr, 0x80, p, 0);
    r->held[p] = 0; r->off_at[p] = 0;
}

/* Once a block: send what has come due, note-ons before note-offs. */
static void post_raw_service(seq8_instance_t *inst) {
    int t, p;
    for (t = 0; t < NUM_TRACKS; t++) {
        seq8_track_t *tr = &inst->tracks[t];
        post_raw_t *r = &tr->post;
        if (!r->pending) continue;
        const uint64_t now = tr->pfx.sample_counter;
        int left = 0;
        for (p = 0; p < 128; p++) {
            if (!r->held[p]) continue;
            if (r->on_at[p]) {
                if (r->on_at[p] <= now) { post_raw_send(tr, 0x90, (uint8_t)p, r->vel[p]); r->on_at[p] = 0; }
                else { left = 1; continue; }
            }
            if (r->off_at[p]) {
                if (r->off_at[p] <= now) { post_raw_send(tr, 0x80, (uint8_t)p, 0); r->held[p] = 0; r->off_at[p] = 0; }
                else left = 1;
            }
        }
        r->pending = (uint8_t)left;
    }
}

/* Close everything the track has in its module, now (a parked note-on never
 * goes). Panic, the module switched off or moved, a route change. */
static void post_raw_release_all(seq8_track_t *tr) {
    post_raw_t *r = &tr->post;
    int p;
    for (p = 0; p < 128; p++) {
        if (!r->held[p]) continue;
        if (!r->on_at[p]) post_raw_send(tr, 0x80, (uint8_t)p, 0);
        r->held[p] = 0; r->on_at[p] = 0; r->off_at[p] = 0;
    }
    memset(r->lane_pitch, 0, sizeof r->lane_pitch);
    r->pending = 0;
}

/* Count what a POST track's output sounds at its destination (called by the
 * emitters once the destination and channel are final). */
static void post_out_count(uint8_t track_idx, const midi_dest_t *dst, uint8_t status, uint8_t d1, uint8_t d2) {
    if (!g_inst || track_idx >= NUM_TRACKS || d1 > 127) return;
    seq8_track_t *tr = &g_inst->tracks[track_idx];
    if (!tr->fx_post) return;
    post_raw_t *r = &tr->post;
    const uint8_t type = (uint8_t)(status & 0xF0);
    if (type == 0x90 && d2 > 0) {
        if (r->out[d1] < 255) r->out[d1]++;
        r->out_route = dst->route; r->out_slot = dst->slot; r->out_ch = (uint8_t)(status & 0x0F);
    } else if ((type == 0x80 || type == 0x90) && r->out[d1]) {
        r->out[d1]--;
    }
}

static void arp_silence(seq8_instance_t *inst, seq8_track_t *tr);

/* Close EVERYTHING a POST track's module path has: what went into the module
 * (raw offs into the slot, now) and what its output has sounding (closed
 * where it sounds, at the next render). The returned notes' records, their
 * queued events and SEQ ARP's hold on them go: the module's own late offs
 * then find nothing to close. Any thread. */
static void post_release_all(seq8_instance_t *inst, seq8_track_t *tr) {
    post_raw_t *r = &tr->post;
    int p, l;
    post_raw_release_all(tr);
    if (!tr->fx_post) return;
    {   /* SEQ ARP holds the module's notes: let go of them first */
        const int hr = inst->post_returning;
        inst->post_returning = 1;
        arp_silence(inst, tr);
        inst->post_returning = hr;
    }
    for (p = 0; p < 128; p++) {
        if (!r->out[p]) continue;
        if (!r->flush_any) { r->flush_route = r->out_route; r->flush_slot = r->out_slot; r->flush_ch = r->out_ch; }
        r->flush[p] = 1; r->flush_any = 1;
        r->out[p] = 0;
        tr->pfx.pitch_refcount[p] = 0;
    }
    memset(tr->pfx.active_notes, 0, sizeof(tr->pfx.active_notes));
    tr->pfx.event_count = 0;
    for (l = 0; l < DRUM_LANES; l++) {
        tr->drum_lane_pfx[l].active_note.active = 0;
        tr->drum_lane_pfx[l].event_count = 0;
    }
    memset(r->ret_lane, 0, sizeof r->ret_lane);
}

/* Once a block: the closes post_release_all left, where the notes sounded. */
static void post_flush_service(seq8_instance_t *inst) {
    int t, p;
    for (t = 0; t < NUM_TRACKS; t++) {
        post_raw_t *r = &inst->tracks[t].post;
        if (!r->flush_any) continue;
        r->flush_any = 0;
        const uint8_t st = (uint8_t)(0x80 | (r->flush_ch & 0x0F));
        for (p = 0; p < 128; p++) {
            if (!r->flush[p]) continue;
            r->flush[p] = 0;
            if (r->flush_route == ROUTE_MOVE) {
                if (g_host && g_host->midi_inject_to_move) {
                    uint8_t pkt[4] = { (uint8_t)(0x20 | (st >> 4)), st, (uint8_t)p, 0 };
                    g_host->midi_inject_to_move(pkt, 4);
                }
            } else if (r->flush_route == ROUTE_EXTERNAL) {
                if (g_host && g_host->midi_send_external) {
                    const uint8_t pkt[4] = { (uint8_t)(0x20 | ((st >> 4) & 0x0F)), st, (uint8_t)p, 0 };
                    g_host->midi_send_external(pkt, 4);
                }
            } else {
                /* a Schwung slot: past its MIDI FX (it is the one that made them) */
                const uint8_t msg[4] = { (uint8_t)(st >> 4), st, (uint8_t)p, 0 };
                if (g_ext && g_ext->midi_send_slot_direct) g_ext->midi_send_slot_direct((int)r->flush_slot, msg, 4);
                else if (g_host && g_host->midi_send_internal_slot) g_host->midi_send_internal_slot((int)r->flush_slot, msg, 4);
            }
        }
    }
}

/* The track's sample clock is about to restart from 0 (transport start, the
 * count-in's end): what is parked for the module keeps its distance. */
static void post_raw_rebase(seq8_track_t *tr, uint64_t old) {
    post_raw_t *r = &tr->post;
    int p;
    if (!r->pending) return;
    for (p = 0; p < 128; p++) {
        if (!r->held[p]) continue;
        r->on_time[p] = r->on_time[p] > old ? r->on_time[p] - old : 0;
        if (r->on_at[p])  r->on_at[p]  = r->on_at[p]  > old ? r->on_at[p]  - old : 1;
        if (r->off_at[p]) r->off_at[p] = r->off_at[p] > old ? r->off_at[p] - old : 1;
    }
}

/* A sequenced note's own gate (Len-aware), for whichever record holds it. */
static inline void pfx_set_gate_override(seq8_instance_t *inst, seq8_track_t *tr, uint8_t p, uint64_t smp) {
    if (post_takes(inst, tr)) { if (p < 128 && tr->post.held[p]) tr->post.gate[p] = smp; }
    else tr->pfx.active_notes[p].gate_override_smp = smp;
}

/* Forward decls — arp engine and scale_transpose defined further down. */
static void arp_add_note     (arp_engine_t *a, uint8_t pitch, uint8_t vel);
static void arp_remove_note  (arp_engine_t *a, uint8_t pitch);
static void arp_release_note (arp_engine_t *a, uint8_t pitch);
static void arp_silence      (seq8_instance_t *inst, seq8_track_t *tr);
static int  scale_transpose  (seq8_instance_t *inst, int note, int deg_offset);
static int  note_abs_degree  (seq8_instance_t *inst, int note);
static inline int eff_pad_scale(seq8_instance_t *inst);
static void conductor_set_offset_from_note(seq8_instance_t *inst, int played);
static void conductor_clear_offset(seq8_instance_t *inst);

/* Forward decls used by merge_place (defined later in the file). */
static void clip_init(clip_t *cl);
static void clip_build_steps_from_notes(clip_t *cl);
/* clip_insert_note already forward-declared at L942. */

/* Finalize an in-progress Live Merge: close any open note-ons at the current
 * tick (recording their gate), record the capture endpoint, and transition
 * to CAPTURED. The actual write to destination clips happens in merge_place
 * once the user picks a scene row via merge_place_row. Safe to call from
 * ARMED, CAPTURING, or STOPPING; no-op when IDLE/CAPTURED. */
static void merge_finalize(seq8_instance_t *inst);
static void merge_stems_finalize(seq8_instance_t *inst);   /* seq8_merge_audio.c */
static void merge_stems_place(seq8_instance_t *inst, int row);
static void merge_stems_abandon(seq8_instance_t *inst);
static void lp_capture(seq8_instance_t *inst, uint8_t st, uint8_t d1, uint8_t d2, uint32_t rel);   /* seq8_print_live.c */
/* Live Merge's capture of one message on track `tri` (melodic and drum-lane
 * output alike). Capture continues during STOPPING (the user tapped stop but
 * the bar has not landed) so trailing notes in the final page still make it
 * in. Single-clip merge: only the solo track. A PRINT is one of those: its
 * track's output already has its POST module in it (the module runs first). */
static void merge_capture(uint8_t tri, uint8_t status, uint8_t d1, uint8_t d2) {
    if (!g_inst || (g_inst->merge_state != MERGE_STATE_CAPTURING &&
                    g_inst->merge_state != MERGE_STATE_STOPPING)) return;
    uint8_t st = status & 0xF0;
    if (g_inst->merge_solo_track != 0xFF && tri != g_inst->merge_solo_track) return;
    if (tri >= NUM_TRACKS || (st != 0x90 && st != 0x80)) return;
    /* An Audio track's merge records its sound, not the chops it plays
     * (seq8_merge_audio.c). */
    if (g_inst->tracks[tri].pad_mode == PAD_MODE_AUDIO) return;
    /* + groove_ahead: a note played ahead of its tick is captured at the tick
     * it belongs to, not the one it was fired on */
    uint32_t abs_now = (uint32_t)g_inst->groove_ahead + g_inst->global_tick * TICKS_PER_STEP
                       + g_inst->master_tick_in_step;
    uint32_t rel = abs_now > g_inst->merge_start_abs ? abs_now - g_inst->merge_start_abs : 0;
    if (g_inst->lp_res) {                    /* a PRINT's take: its own room, as long as the clip grows */
        if (st == 0x90 && d2 > 0) g_inst->tracks[tri].post.n_captured++;
        lp_capture(g_inst, st, d1, d2, rel);
        return;
    }
    if (rel >= 256u * g_inst->merge_tps) {
        merge_finalize(g_inst);              /* max length reached */
    } else if (st == 0x90 && d2 > 0) {
        g_inst->tracks[tri].post.n_captured++;
        if (g_inst->merge_pending_count[tri] < 512) {
            int _pi = (int)g_inst->merge_pending_count[tri]++;
            g_inst->merge_pending[tri][_pi].pitch      = d1;
            g_inst->merge_pending[tri][_pi].tick_at_on = rel;
            g_inst->merge_pending[tri][_pi].vel        = d2;
            g_inst->merge_pending[tri][_pi].gate       = 0; /* open */
        }
    } else {
        /* note-off: close the most recent matching open pending entry. */
        int _pi;
        for (_pi = (int)g_inst->merge_pending_count[tri] - 1; _pi >= 0; _pi--) {
            if (g_inst->merge_pending[tri][_pi].pitch == d1 && g_inst->merge_pending[tri][_pi].gate == 0) {
                uint32_t gate = rel > g_inst->merge_pending[tri][_pi].tick_at_on
                                ? rel - g_inst->merge_pending[tri][_pi].tick_at_on : 1;
                if (gate == 0)     gate = 1;
                if (gate > 65535u) gate = 65535u;
                g_inst->merge_pending[tri][_pi].gate = (uint16_t)gate;
                break;
            }
        }
    }
}

static void merge_finalize(seq8_instance_t *inst) {
    if (!inst || inst->merge_state == MERGE_STATE_IDLE) return;
    if (inst->merge_state == MERGE_STATE_CAPTURED) return;
    if (inst->merge_state == MERGE_STATE_ARMED) {
        int t;
        for (t = 0; t < NUM_TRACKS; t++) inst->merge_pending_count[t] = 0;
        inst->merge_state = MERGE_STATE_IDLE;
        merge_stems_abandon(inst);
        return;
    }
    /* CAPTURING / STOPPING: close any still-open pending notes at current pos. */
    uint32_t abs_now = inst->global_tick * TICKS_PER_STEP + inst->master_tick_in_step;
    uint32_t rel = abs_now > inst->merge_start_abs ? abs_now - inst->merge_start_abs : 0;
    inst->merge_end_abs = rel;
    int t;
    for (t = 0; t < NUM_TRACKS; t++) {
        int pi;
        for (pi = 0; pi < inst->merge_pending_count[t]; pi++) {
            if (inst->merge_pending[t][pi].gate != 0) continue;
            uint32_t g = rel > inst->merge_pending[t][pi].tick_at_on
                       ? rel - inst->merge_pending[t][pi].tick_at_on : 1;
            if (g == 0)        g = 1;
            if (g > 65535u)    g = 65535u;
            inst->merge_pending[t][pi].gate = (uint16_t)g;
        }
    }
    inst->merge_state = MERGE_STATE_CAPTURED;
    merge_stems_finalize(inst);
    /* state_dirty deferred until merge_place actually writes — there's
     * nothing on disk to update until then. */
}

/* Commit captured notes to the user-selected scene row. Per-track skip when
 * merge_pending_count[t] == 0 — existing clips on those tracks at the row
 * stay intact. Tracks with pending notes overwrite the existing clip at row. */
static void merge_place(seq8_instance_t *inst, int row) {
    if (!inst) return;
    if (row < 0 || row >= NUM_CLIPS) return;
    if (inst->merge_state != MERGE_STATE_CAPTURED) return;
    uint32_t steps = inst->merge_tps
                   ? (inst->merge_end_abs + inst->merge_tps - 1) / inst->merge_tps : 16;
    if (steps < 1)   steps = 1;
    if (steps > 256) steps = 256;
    int t;
    inst->merge_post_mask = 0;
    for (t = 0; t < NUM_TRACKS; t++) {
        if (inst->merge_pending_count[t] == 0) continue;
        seq8_track_t *tr = &inst->tracks[t];
        int is_drum = tr->pad_mode == PAD_MODE_DRUM;
        if (tr->fx_post && !inst->print_state) inst->merge_post_mask |= (uint8_t)(1u << t);
        if (is_drum) {
            /* Empty slot — every path that makes a track DRUM gives every slot
             * a drum clip, and a drum clip copy refuses an empty side, so NULL
             * here is a slot that never got one. One from the ring (the audio
             * thread allocates none); the ring empty, this track's merge is
             * not placed. */
            if (!drum_clip_ensure(inst, tr, row)) { inst->merge_pending_count[t] = 0; continue; }
            /* Wipe lanes for this row, then size + fill from pending pitches. */
            int l;
            drum_clip_t *mdc = tr->drum_clips[row];
            drum_clip_clips_init(inst, mdc);
            for (l = 0; l < DRUM_LANES; l++) {
                drum_lane_t *ml;
                if (!dl_owned(mdc, l) && steps == SEQ_STEPS_DEFAULT
                    && inst->merge_tps == TICKS_PER_STEP) continue;   /* the defaults already */
                ml = dl_w(inst, mdc, l);
                if (!ml) continue;
                ml->clip.length         = (uint16_t)steps;
                ml->clip.ticks_per_step = (uint16_t)inst->merge_tps;
            }
            int pi;
            for (pi = 0; pi < inst->merge_pending_count[t]; pi++) {
                uint8_t pitch = inst->merge_pending[t][pi].pitch;
                for (l = 0; l < DRUM_LANES; l++) {
                    if (tr->drum_lane_note[l] == pitch) {
                        drum_lane_t *ml = dl_w(inst, mdc, l);
                        if (ml)
                            clip_insert_note(
                                &ml->clip,
                                inst->merge_pending[t][pi].tick_at_on,
                                inst->merge_pending[t][pi].gate,
                                pitch, inst->merge_pending[t][pi].vel);
                        break;
                    }
                }
            }
            for (l = 0; l < DRUM_LANES; l++) {
                drum_lane_t *ml = dl_rt(mdc, l);
                if (ml && ml->clip.note_count > 0) clip_build_steps_from_notes(&ml->clip);
            }
        } else {
            clip_t *dc = &tr->clips[row];
            clip_init(dc);
            dc->length         = (uint16_t)steps;
            dc->ticks_per_step = (uint16_t)inst->merge_tps;
            int pi;
            for (pi = 0; pi < inst->merge_pending_count[t]; pi++) {
                /* a Slicer's step holds one chop: the later one takes it */
                if (tr->pad_mode == PAD_MODE_SLICER)
                    au_step_take(dc, note_step(inst->merge_pending[t][pi].tick_at_on, dc->cap,
                                               dc->ticks_per_step), dc->ticks_per_step);
                clip_insert_note(dc,
                    inst->merge_pending[t][pi].tick_at_on,
                    inst->merge_pending[t][pi].gate,
                    inst->merge_pending[t][pi].pitch,
                    inst->merge_pending[t][pi].vel);
            }
            /* Rebuild step arrays — sequencer playback reads step_notes /
             * step_vel / step_gate, not notes[]. Without this, the clip's
             * notes are stored but silent and invisible in Session View. */
            if (dc->note_count > 0) clip_build_steps_from_notes(dc);
        }
        inst->merge_pending_count[t] = 0;
    }
    merge_stems_place(inst, row);
    inst->state_dirty = 1;
    inst->merge_state      = MERGE_STATE_IDLE;
    inst->merge_solo_track = 0xFF;
}

/* ------------------------------------------------------------------ */
/* Retrospective Capture ring (Move-style Capture MIDI)                 */
/* ------------------------------------------------------------------ */

/* Drop all buffered capture input. Called on transport edges (start AND
 * stop — Move parity: starting then stopping transport clears the input),
 * on explicit clear (Shift+Capture), after a commit consumes the ring, and
 * on state load. RT-safe (no alloc/IO). */
static void capture_clear(seq8_instance_t *inst) {
    inst->cap_head  = 0;
    inst->cap_count = 0;
}

/* The one writer of active_track. Moving to ANOTHER track drops the buffer:
 * Capture takes what you just played, and after a track change that is
 * nothing yet. Compares old and new because tN_padmap is re-pushed for the
 * SAME track on every key/scale/octave recompute, which must not wipe a
 * phrase mid-play. */
static void capture_set_active_track(seq8_instance_t *inst, int t) {
    if ((uint8_t)t != inst->active_track) capture_clear(inst);
    inst->active_track = (uint8_t)t;
}

static inline uint32_t playback_audible_cct(const clip_t *cl,
                                            uint16_t current_step, uint16_t tick_in_step);

/* Where in its loop is this track right now, for a note of this pitch?
 * Only meaningful while the track's clip is actually LOOPING — a clip that
 * is not playing has no loop to come round again, and its playhead fields
 * are frozen (a drum track never writes current_clip_tick at all, so each
 * lane's own clock is read instead). CAP_NO_LOOP otherwise. */
static uint32_t capture_loop_pos(seq8_track_t *tr, uint8_t pitch) {
    if (!tr->clip_playing) return CAP_NO_LOOP;
    /* ⚠ An EMPTY clip loops silently at its default length, but there is no
     * earlier pass to redo — playing over it is a first take that grows the
     * clip. Without this, bar 2 of a 2-bar phrase over an empty 1-bar loop hit
     * bar 1's positions and threw it away (Josh, device, 2026-09-19: "if i
     * play 2 bars it only captures the last bar as a 1-bar loop"). */
    if (tr->pad_mode != PAD_MODE_DRUM)
        return tr->clips[tr->active_clip].note_count ? tr->current_clip_tick : CAP_NO_LOOP;
    drum_clip_t *dc = tr->drum_clips[tr->active_clip];
    if (!dc) return CAP_NO_LOOP;
    int l, any = 0;
    for (l = 0; l < DRUM_LANES; l++)
        if (dl_r(dc, l)->clip.note_count) { any = 1; break; }
    if (!any) return CAP_NO_LOOP;
    for (l = 0; l < DRUM_LANES; l++)
        if (tr->drum_lane_note[l] == pitch)
            return playback_audible_cct(&dl_r(dc, l)->clip, tr->drum_current_step[l],
                                        tr->drum_tick_in_step[l]);
    return CAP_NO_LOOP;
}

/* Append one live-input event to the capture ring. Called from
 * live_note_on / live_note_off (both the on_midi RT path and the JS
 * tN_live_notes fallback funnel through those) and from the cc_send
 * handler for CC-bank knob turns. Skipped while the track is armed —
 * armed input is recorded properly by the record path — and during a
 * count-in (that input belongs to the imminent take). Overflow drops the
 * oldest event. RT-safe: fixed-size array, no alloc/IO. */
static int lead_now(const seq8_instance_t *inst);
static uint32_t lead_ticks(const seq8_instance_t *inst);
static uint32_t lead_back(const seq8_instance_t *inst, uint32_t t, uint32_t ws, uint32_t wl);

static void capture_push(seq8_instance_t *inst, seq8_track_t *tr,
                         uint8_t type, uint8_t a, uint8_t b) {
    if (tr->recording || tr->record_armed) return;
    if (inst->count_in_ticks > 0) return;
    if (inst->cap_select_active) return;   /* tempo selector owns the take */
    /* New-take gap: if enough silence elapsed since the last buffered event,
     * the old input is stale — drop it and start a fresh take. Threshold is
     * ~2 bars at the current tempo, clamped to [2s, 8s]. */
    if (inst->cap_count > 0) {
        double bpm = (double)tr->pfx.cached_bpm;
        if (bpm < 20.0 || bpm > 400.0) bpm = 120.0;
        double gap = 2.0 * ((double)inst->sample_rate * 60.0 / bpm * 4.0);
        double lo  = (double)inst->sample_rate * 2.0;
        double hi  = (double)inst->sample_rate * 8.0;
        if (gap < lo) gap = lo;
        if (gap > hi) gap = hi;
        if ((double)(inst->rui_frames - inst->cap_last_frame) > gap)
            capture_clear(inst);
    }
    inst->cap_last_frame = inst->rui_frames;

    /* THE LATEST PASS WINS: playing over a spot an earlier pass of the loop
     * already covered means you are having another go — drop the earlier
     * take rather than stack them (movy, engine.rs). "Same spot" = within a
     * step of an earlier note-on's loop position, played at least two steps
     * earlier in time (a chord or a flam is the same pass). Only while the
     * clip loops; stopped or not-playing has no "again". */
    uint32_t here_pos = CAP_NO_LOOP;
    uint32_t now_abs  = inst->global_tick * TICKS_PER_STEP + inst->master_tick_in_step;
    if (type == CAP_EV_NOTE_ON && inst->playing) {
        here_pos = capture_loop_pos(tr, a);
        if (here_pos != CAP_NO_LOOP) {
            int i;
            uint8_t tidx = (uint8_t)(tr - inst->tracks);
            for (i = 0; i < (int)inst->cap_count; i++) {
                const cap_ev_t *o = &inst->cap_ring[(inst->cap_head + i) % CAP_MAX_EVENTS];
                if (o->type != CAP_EV_NOTE_ON || o->track != tidx || o->loop_pos == CAP_NO_LOOP)
                    continue;
                uint32_t d = here_pos > o->loop_pos ? here_pos - o->loop_pos : o->loop_pos - here_pos;
                if (d < TICKS_PER_STEP && now_abs - o->abs_tick >= 2u * TICKS_PER_STEP) {
                    capture_clear(inst);
                    break;
                }
            }
        }
    }

    if (inst->cap_count >= CAP_MAX_EVENTS) {
        inst->cap_head  = (uint16_t)((inst->cap_head + 1) % CAP_MAX_EVENTS);
        inst->cap_count = CAP_MAX_EVENTS - 1;
    }
    cap_ev_t *ev = &inst->cap_ring[(inst->cap_head + inst->cap_count)
                                   % CAP_MAX_EVENTS];
    ev->frame    = inst->rui_frames;
    /* placed where it was heard, not at the sequencer's tick (the lead) */
    {
        const clip_t *ccl = &tr->clips[tr->active_clip];
        uint32_t lt = lead_ticks(inst);
        ev->abs_tick = now_abs > lt ? now_abs - lt : 0;
        ev->ctick    = lead_back(inst, tr->current_clip_tick, (uint32_t)ccl->loop_start * ccl->ticks_per_step,
                                 (uint32_t)ccl->length * ccl->ticks_per_step);
    }
    ev->loop_pos = here_pos;
    ev->type     = type;
    ev->track    = (uint8_t)(tr - inst->tracks);
    ev->a        = a;
    ev->b        = b;
    inst->cap_count++;

    /* REACH BACK 8 BARS AT MOST: a minute of continuous playing captures the
     * last phrase, not a clip's worth of everything. Frames are the one clock
     * that runs stopped and playing alike, so both paths share the rule. A
     * note-off left behind by a trimmed note-on is harmless — offs are only
     * matched forward from an on. */
    {
        double bpm = (double)tr->pfx.cached_bpm;
        if (bpm < 20.0 || bpm > 400.0) bpm = 120.0;
        uint64_t window = (uint64_t)(CAP_REACH_BARS *
                          ((double)inst->sample_rate * 60.0 / bpm * 4.0));
        while (inst->cap_count > 1 &&
               inst->cap_ring[inst->cap_head].frame + window < inst->rui_frames) {
            inst->cap_head = (uint16_t)((inst->cap_head + 1) % CAP_MAX_EVENTS);
            inst->cap_count--;
        }
    }
}

/* A note whose length is known when it starts -- a Note Repeat hit. Its
 * note-off is stamped `gate` ticks ahead so the take holds the note at that
 * length, however long the pad stays down. (The commit pairs an on with the
 * next off of its pitch, so the off must sit right behind it in the ring.) */
static void capture_push_gated(seq8_instance_t *inst, seq8_track_t *tr,
                               uint8_t pitch, uint8_t vel, uint16_t gate) {
    capture_push(inst, tr, CAP_EV_NOTE_ON, pitch, vel);
    /* Refused (armed, count-in, tempo selector)? Then the ring's newest event
     * is not this note, and no off is owed. */
    if (inst->cap_count == 0) return;
    cap_ev_t *on = &inst->cap_ring[(inst->cap_head + inst->cap_count - 1) % CAP_MAX_EVENTS];
    if (on->type != CAP_EV_NOTE_ON || on->a != pitch || on->frame != inst->rui_frames ||
        on->track != (uint8_t)(tr - inst->tracks)) return;
    capture_push(inst, tr, CAP_EV_NOTE_OFF, pitch, 0);
    cap_ev_t *off = &inst->cap_ring[(inst->cap_head + inst->cap_count - 1) % CAP_MAX_EVENTS];
    if (off->type == CAP_EV_NOTE_OFF && off->a == pitch) {
        /* Both clocks: a take made while playing measures in ticks, one made
         * stopped in frames (that path sets the tempo from them). */
        double bpm = (double)tr->pfx.cached_bpm;
        if (bpm < 20.0 || bpm > 400.0) bpm = 120.0;
        off->abs_tick += gate;
        off->frame    += (uint64_t)((double)gate * (double)inst->sample_rate * 60.0
                                    / (bpm * (double)(4 * TICKS_PER_STEP)) + 0.5);
    }
}

/* Count buffered capture events for one track (notes + CC). Drives the
 * Capture-button LED and the JS tap-context decision (capture vs bake). */
static int capture_pending_for_track(seq8_instance_t *inst, int tidx) {
    int i, n = 0;
    for (i = 0; i < (int)inst->cap_count; i++) {
        const cap_ev_t *ev = &inst->cap_ring[(inst->cap_head + i) % CAP_MAX_EVENTS];
        if (ev->track == (uint8_t)tidx &&
            (ev->type == CAP_EV_NOTE_ON || ev->type == CAP_EV_CC)) n++;
    }
    return n;
}

static void pfx_emit(play_fx_t *fx, uint8_t status, uint8_t d1, uint8_t d2);
static void pfx_q_insert(play_fx_t *fx, uint64_t fire_at, uint8_t s, uint8_t d1, uint8_t d2, uint8_t flags);
static inline void looper_mark_active(seq8_instance_t *inst, uint8_t track,
                                       uint8_t raw_pitch, uint8_t emitted_pitch);
static int perf_apply(seq8_instance_t *inst, uint8_t tr_idx,
                      uint8_t status, uint8_t *d1, uint8_t *d2);
static void perf_end_overlap(seq8_instance_t *inst, uint8_t tr, uint8_t raw, uint8_t status);

/* The fire time of the LAST swing-parked note-on for this channel + pitch in
 * events[0..n), or 0 if there is none (fire times are sample counts, never 0
 * for a parked event). The retrigger drains use it so a note-off they send
 * cannot overtake its own parked note-on: sent while swing is not deferring (an
 * on-beat, a live tap) it would go out at once and the note-on after it,
 * leaving the note with no off (review of the swing drain fix, 2026-09-30). */
static uint64_t pfx_parked_on_at(const pfx_event_t *ev, int n, uint8_t ch, uint8_t note) {
    uint64_t at = 0;
    int i;
    for (i = 0; i < n; i++)
        if ((ev[i].flags & PFX_EV_BYPASS_SWING) && ev[i].msg[0] == (uint8_t)(0x90 | ch) &&
                ev[i].msg[1] == note && ev[i].msg[2] > 0 && ev[i].fire_at > at)
            at = ev[i].fire_at;
    return at;
}

/* Where the looper stores an event captured now. A note played live is heard
 * the output lead behind the sequencer, so it is stepped back by the lead (a
 * sequenced send, inside render, is already held by the lead). lead_back wraps
 * inside the capture window: a note heard in the first lead's worth of ticks
 * would land at the window's END with its note-off near the start — off before
 * on — so it is clamped to tick 0 instead. Used by both capture sites (melodic
 * and drum: drum hits used to keep the raw position, ~3 blocks late). */
static uint32_t looper_heard_pos(const seq8_instance_t *inst) {
    uint32_t pos = inst->looper_pos;
    if (lead_now(inst) || !inst->looper_capture_ticks) return pos;
    uint32_t back = lead_back(inst, pos, 0, inst->looper_capture_ticks);
    if (back > pos) back = 0;   /* B6-clamp: never wrap to the loop end */
    return back;
}

/* Store one captured event, keeping the buffer SORTED by tick. Replay walks it
 * in order and fires only events whose tick equals the position, so one event
 * stored earlier than the one before it (a live note stepped back by the lead
 * behind an already-captured sequenced note) stalled the replay for the rest of
 * every cycle. A stable insert: equal ticks keep arrival order. Bounded (it
 * moves at most the events of the last lead's worth of ticks), no allocation.
 * Returns the event's index. Caller has checked there is room. */
static int looper_capture_store(seq8_instance_t *inst, uint32_t tick, uint8_t track,
                                uint8_t status, uint8_t d1, uint8_t d2) {
    int ei = (int)inst->looper_event_count++;
    while (ei > 0 && inst->looper_events[ei - 1].tick > (uint16_t)tick) {   /* B6-sorted */
        inst->looper_events[ei] = inst->looper_events[ei - 1];
        ei--;
    }
    inst->looper_events[ei].tick   = (uint16_t)tick;
    inst->looper_events[ei].status = status;
    inst->looper_events[ei].d1     = d1;
    inst->looper_events[ei].d2     = d2;
    inst->looper_events[ei].track  = track;
    return ei;
}

/* A Combine's copy carries its first region's SEQ ARP (seq8_flatten.c): what
 * the arpeggiator played is in its notes, so playing it the arpeggiator
 * only TAKES what still comes out of the queue from before it (an echo of
 * the region before, which the region's arpeggiator took live) and plays
 * nothing — its notes, struck or not, go past it. */
static int arp_absorbs(const play_fx_t *fx) {
    if (!g_inst || fx->arp.style == 0 || fx->track_idx >= NUM_TRACKS) return 0;
    return g_inst->tracks[fx->track_idx].clip_playing && song_track_baked(g_inst, fx->track_idx);
}
static void pfx_send(play_fx_t *fx, uint8_t status, uint8_t d1, uint8_t d2) {
    /* SEQ ARP is the last chain stage. Any note-on/off coming out of the
     * upstream stages (NOTE FX → HARMZ → MIDI DLY immediate emit and queued
     * delay echoes) gets captured into the arp's held buffer instead of out.
     * arp_emitting=1 marks arp's own raw output so it bypasses the gate. */
    if (!fx->arp_emitting && d1 < 128) {
        uint8_t st = status & 0xF0;
        int is_on  = (st == 0x90 && d2 > 0);
        int is_off = (st == 0x80 || (st == 0x90 && d2 == 0));
        /* No SEQ ARP on Audio: its octaves and intervals would move slices. */
        if (fx->arp.style != 0 && !(arp_absorbs(fx) && !g_inst->in_queue_drain) && !(g_inst && fx->track_idx < NUM_TRACKS &&
                                    pad_mode_sampled(g_inst->tracks[fx->track_idx].pad_mode))) {
            if (is_on) {
                arp_add_note(&fx->arp, d1, d2);
                return;
            }
            if (is_off) {
                arp_release_note(&fx->arp, d1);
                /* A note that went out before the arp came on: its off must
                 * reach the instrument, or it hangs. */
                if (!fx->arp_past[d1]) return;   /* (pfx_emit counts it off) */
            }
            /* CC and other messages pass through. */
        }   /* (what goes past it is marked where it goes out: pfx_emit) */
    }
    /* Global MIDI Looper hook (post-arp emit). Capture into ring during
     * CAPTURING; suppress emission during LOOPING. Looper-emitted playback
     * sets g_inst->looper_emitting=1 to bypass both branches and pass through. */
    if (g_inst && fx->looper_on && !g_inst->looper_emitting) {
        uint8_t st = status & 0xF0;
        if (g_inst->looper_state == LOOPER_STATE_CAPTURING &&
                (st == 0x90 || st == 0x80) &&
                g_inst->looper_event_count < LOOPER_MAX_EVENTS) {
            /* played live: where it was heard (looper_heard_pos); sorted in */
            int ei = looper_capture_store(g_inst, looper_heard_pos(g_inst), fx->track_idx,
                                          status, d1, d2);
            /* Apply perf mods to live emit so mods kick in immediately during
             * the first capture cycle. Captured event (above) stays raw —
             * LOOPING playback re-applies perf_apply on the clean events. */
            if (g_inst->perf_mods_active) {
                uint8_t raw_d1 = d1;
                if (st == 0x90 && d2 > 0) perf_end_overlap(g_inst, fx->track_idx, raw_d1, status);
                g_inst->perf_current_event_idx = (uint16_t)ei;
                if (!perf_apply(g_inst, fx->track_idx, status, &d1, &d2)) {
                    if (raw_d1 < 128)
                        g_inst->perf_emitted_pitch[fx->track_idx][raw_d1] = 0xFF;
                    return; /* suppressed (sparse/halftime/staccato/legato/ramp) */
                }
                if (st == 0x90 && d2 > 0) {
                    looper_mark_active(g_inst, fx->track_idx, raw_d1, d1);
                    /* Phantom: ghost note at pitch-12, vel/4, gate=cap/8. */
                    if ((g_inst->perf_mods_active & PERF_MOD_PHANTOM) &&
                            !pad_mode_sampled(g_inst->tracks[fx->track_idx].pad_mode) &&
                            g_inst->perf_staccato_count < 32) {
                        int gp = (int)d1 - 12;
                        if (gp >= 0) {
                            uint8_t gpb = (uint8_t)gp;
                            uint8_t gv  = d2 / 4 < 1 ? 1 : d2 / 4;
                            uint16_t cap = g_inst->looper_capture_ticks;
                            uint16_t gap = cap / 8 < 2 ? 2 : cap / 8;
                            uint16_t gfire = (uint16_t)((g_inst->looper_pos + gap) % cap);
                            g_inst->looper_emitting = 1;
                            pfx_send(fx, status, gpb, gv);
                            g_inst->looper_emitting = 0;
                            int si = (int)g_inst->perf_staccato_count++;
                            g_inst->perf_staccato_notes[si].raw_pitch     = 0xFF;
                            g_inst->perf_staccato_notes[si].emitted_pitch = gpb;
                            g_inst->perf_staccato_notes[si].track         = fx->track_idx;
                            g_inst->perf_staccato_notes[si].fire_at       = gfire;
                        }
                    }
                } else {
                    looper_mark_active(g_inst, fx->track_idx, raw_d1, 0xFF);
                }
            }
            /* fall through and emit normally so capture is parallel */
        } else if (g_inst->looper_state == LOOPER_STATE_LOOPING) {
            return; /* silenced track during loop playback */
        }
    }

    /* AFTERTOUCH INTO THE TRACK'S MIDI FX MODULE, as its notes go (a tester:
     * an aftertouch-driven effect in front of the instrument heard no
     * pressure in dAVEBOx, while stock Schwung runs pad pressure through the
     * chain's MIDI FX). Every pressure source -- the pad, the arp replay, a
     * recorded poly lane, the `at` automation lane -- comes through here, so
     * this is the one place. PRE: into the effect, as played; POST: into the
     * module, as played by the track. What the module makes of it comes back
     * through pre_handback / post_handback, which emit non-notes past the
     * module (pfx_emit, never here again). */
    if (g_inst && fx->track_idx < NUM_TRACKS) {
        const uint8_t _at = status & 0xF0;
        if (_at == 0xA0 || _at == 0xD0) {
            seq8_track_t *_tr = &g_inst->tracks[fx->track_idx];
            if (pre_divert(g_inst, _tr, status, d1, d2)) return;
            if (post_takes(g_inst, _tr)) { post_raw_send(_tr, _at, d1, d2); return; }
        }
    }

    /* Live Merge hook: multi-track capture. Append note-ons to the
     * per-track pending array and close gate when the matching note-off
     * fires. Destination scene row is chosen post-stop via merge_place_row.
     * Falls through so the note is also emitted normally (parallel capture).
     * Capture continues during STOPPING (user has tapped merge_stop but the
     * bar boundary hasn't landed yet) so trailing notes in the final partial
     * page still make it in. */
    merge_capture(fx->track_idx, status, d1, d2);

    /* Swing deferral: note-on and note-off on even steps are queued and routed
     * directly (bypass_swing) so they don't re-enter pfx_send on fire.
     * Applies whether transport is playing or stopped (so ARP IN, SEQ ARP, and
     * drum repeats still swing with transport off). Live one-shot pad taps
     * bypass via emit_bypass_swing so they never feel laggy. Events re-entering
     * from a queue drain (in_queue_drain) skip swing here — schedule-time swing
     * already baked their fire_at, so re-queueing would scramble pair order. */
    uint64_t _park = g_inst ? groove_park_now(g_inst, (int)fx->track_idx) : 0;
    /* A TABLE GROOVE'S NOTE-OFF WAITS AS LONG AS ITS NOTE-ON DID. Slots differ
     * in how late they are, so an arp or repeat step whose note-on was held in
     * a late slot and whose note-off fell in the next, on-time one came out
     * off-first: a stuck note (Josh, on the device, 2026-10-13, the input arp
     * under a groove). The park each pitch's note-on was given is kept, and
     * its note-off takes that instead of its own slot's. The two swings are
     * left as they are: a swung step and its note-off share a slot. */
    if (g_inst && g_inst->groove.kind == GROOVE_TABLE && d1 < 128
            && !g_inst->emit_bypass_swing && !g_inst->in_queue_drain) {
        uint8_t _st = status & 0xF0;
        if (_st == 0x90 && d2 > 0) {
            fx->on_park[d1] = (uint32_t)(_park > 0xFFFFFFFEull ? 0xFFFFFFFEull : _park) + 1u;
        } else if (_st == 0x80 || _st == 0x90) {
            if (fx->on_park[d1]) { _park = (uint64_t)fx->on_park[d1] - 1u; fx->on_park[d1] = 0; }
        }
    }
    /* A NOTE-OFF NEVER OVERTAKES ITS OWN PARKED NOTE-ON. A note-on held back
     * by swing or a groove is still in the queue; a note-off for it that is
     * not held as long — sent on an on-time step, or at once because a hand
     * let go (the input arp silenced on pad release is the case that left
     * notes stuck on the device, 2026-10-13, and it predates the groove) —
     * went out first, and the note-on after it rang for ever. It waits behind
     * the note-on instead: same time, and the queue puts it after. */
    if (g_inst && !g_inst->in_queue_drain) {
        uint8_t _st = status & 0xF0;
        if (_st == 0x80 || (_st == 0x90 && d2 == 0)) {
            uint64_t _at  = pfx_parked_on_at(fx->events, fx->event_count, (uint8_t)(status & 0x0F), d1);
            uint64_t _own = fx->sample_counter + (g_inst->emit_bypass_swing ? 0 : _park);
            if (_at && _at >= _own) {
                pfx_q_insert(fx, _at, (uint8_t)(0x80 | (status & 0x0F)), d1, 0, PFX_EV_BYPASS_SWING | (fx->arp_emitting ? PFX_EV_ARP : 0));
                return;
            }
        }
    }
    if (g_inst && _park > 0
            && !g_inst->emit_bypass_swing
            && !g_inst->in_queue_drain) {
        uint8_t st = status & 0xF0;
        if (st == 0x90 || st == 0x80) {
            pfx_q_insert(fx, fx->sample_counter + _park,
                         status, d1, d2, PFX_EV_BYPASS_SWING | (fx->arp_emitting ? PFX_EV_ARP : 0));
            return;
        }
    }
    pfx_emit(fx, status, d1, d2);
}

/* Hold a message the sequencer sends anywhere but Move for LEAD_BLOCKS blocks
 * (see LEAD_BLOCKS). 1 = held, the caller sends nothing now. Not held: live
 * playing (emit_bypass_swing), what the drain itself sends, anything bound for
 * Move or nowhere, anything sent outside the render (a set_param handler: a
 * stop, a panic, a load, the UI's own sends), and everything while the clock
 * follows Move's. A full ring
 * sends at once (counted in lead_full). */
/* Is there a lead at all? Not while following Move's clock (its ticks cannot
 * be led), nor with lead_off (the engine-timing tests). */
static inline int lead_active(const seq8_instance_t *inst) {
    return !inst->lead_off && !inst->clock_follow_on && !inst->follow_solo;
}
/* RECORDING under the lead: a press is stamped with the sequencer's position,
 * which is the lead ahead of what the player hears and plays along to. These
 * step a stamp back to the heard moment, so a note played on the beat is
 * recorded on it (and, held on playback, heard where it was played). */
static uint32_t lead_ticks(const seq8_instance_t *inst) {
    if (!lead_active(inst) || !inst->tick_threshold || !inst->tick_delta) return 0;
    /* tick_accum gains tick_delta a block; a tick is tick_threshold of it */
    double t = (double)LEAD_FRAMES * (double)inst->tick_delta
             / ((double)inst->tick_threshold * (double)MOVE_FRAMES_PER_BLOCK);
    return (uint32_t)(t + 0.5);
}
/* tick `t` stepped back by the lead, wrapping inside the window [ws, ws+wl) */
static uint32_t lead_back(const seq8_instance_t *inst, uint32_t t, uint32_t ws, uint32_t wl) {
    uint32_t b = lead_ticks(inst);
    if (!b || !wl) return t;
    uint32_t r = t >= ws ? (t - ws) % wl : 0;
    return ws + (r + wl - b % wl) % wl;
}

/* Is what is being played now the sequencer's (led), not live playing? */
static int lead_now(const seq8_instance_t *inst) {
    return inst && inst->lead_rendering && !inst->emit_bypass_swing && !inst->lead_draining
        && lead_active(inst);
}
/* A note message that is not held (live playing, or sent between renders)
 * still never goes AHEAD of a held one of its own pitch from the same sender:
 * it waits behind it, and the due of the last such is returned (0 = none).
 * LIVE ARP is the case that hung notes: the arp fires inside the render, so
 * its note-on is held; a pad release between renders ends that note, and its
 * off went out first -- the off found nothing sounding, then the on sounded
 * with nothing left to end it, and the output refcount stayed up. */
static uint32_t lead_own_pitch_due(const seq8_instance_t *inst, int track, int kind,
                                   int lane, uint8_t st, uint8_t d1) {
    const uint8_t ty = st & 0xF0;
    if (ty != 0x80 && ty != 0x90) return 0;
    uint32_t due = 0;
    for (uint32_t q = inst->lead_tail; q != inst->lead_head; q++) {
        const lead_ev_t *e = &inst->lead_q[q & (LEAD_RING - 1)];
        if (e->kind != kind || e->track != track || e->d1 != d1) continue;
        if (kind == LEAD_DRUM && e->lane != lane) continue;
        if ((e->st & 0xF0) != 0x80 && (e->st & 0xF0) != 0x90) continue;
        if ((e->st & 0x0F) != (st & 0x0F)) continue;
        due = e->due ? e->due : 1;
    }
    return due;
}

static int lead_hold(uint8_t route, uint8_t slot, uint8_t midi_to,
                     int track, int kind, int lane, uint8_t st, uint8_t d1, uint8_t d2) {
    seq8_instance_t *inst = g_inst;
    uint32_t due = 0;
    if (!lead_now(inst)) {
        if (!inst || inst->lead_draining || !lead_active(inst)) return 0;
        due = lead_own_pitch_due(inst, track, kind, lane, st, d1);
        if (!due) return 0;
    }
    midi_dest_t dst = midi_dest_resolve(route, slot, midi_to);
    if (!dst.emit || dst.route == ROUTE_MOVE) return 0;
    if (inst->lead_head - inst->lead_tail >= LEAD_RING) { inst->lead_full++; return 0; }
    lead_ev_t *e = &inst->lead_q[inst->lead_head & (LEAD_RING - 1)];
    e->due   = due ? due : inst->block_count + LEAD_BLOCKS;
    e->kind  = (uint8_t)kind;
    e->track = (uint8_t)track;
    e->lane  = (uint8_t)lane;
    e->st = st; e->d1 = d1; e->d2 = d2;
    inst->lead_head++;
    return 1;
}

/* The same hold for a chain-parameter write the render makes (an automation
 * lane, a step's lock): it goes out with the notes it was written beside.
 * 1 = held. */
static int lead_hold_param(seq8_instance_t *inst, uint8_t slot, const char *key, const char *value,
                           uint16_t target, uint16_t val) {
    if (!inst->lead_rendering || inst->lead_draining || !lead_active(inst)) return 0;
    if (inst->lead_head - inst->lead_tail >= LEAD_RING ||
            inst->lead_pa_head - inst->lead_pa_tail >= LEAD_PA_RING) { inst->lead_full++; return 0; }
    lead_pa_t *p = &inst->lead_pa[inst->lead_pa_head & (LEAD_PA_RING - 1)];
    p->slot = slot; p->target = target; p->val = val;
    snprintf(p->key, sizeof p->key, "%s", key);
    snprintf(p->value, sizeof p->value, "%s", value);
    lead_ev_t *e = &inst->lead_q[inst->lead_head & (LEAD_RING - 1)];
    e->due  = inst->block_count + LEAD_BLOCKS;
    e->kind = LEAD_PARAM;
    e->aux  = (uint16_t)(inst->lead_pa_head & (LEAD_PA_RING - 1));
    inst->lead_pa_head++;
    inst->lead_head++;
    return 1;
}

/* The same hold for a realtime byte the render sends (Start / clock / Stop
 * to the slots' MIDI FX and synced LFOs, or to USB-A): it keeps time with the
 * notes. to_ext 1 = USB-A. 1 = held. */
static int lead_hold_clock(seq8_instance_t *inst, int to_ext, uint8_t rt) {
    if (!inst || !inst->lead_rendering || inst->lead_draining || !lead_active(inst)) return 0;
    if (inst->lead_head - inst->lead_tail >= LEAD_RING) { inst->lead_full++; return 0; }
    lead_ev_t *e = &inst->lead_q[inst->lead_head & (LEAD_RING - 1)];
    e->due   = inst->block_count + LEAD_BLOCKS;
    e->kind  = LEAD_CLOCK;
    e->track = (uint8_t)(to_ext ? 1 : 0);
    e->st    = rt;
    inst->lead_head++;
    return 1;
}

static void pfx_emit_now(play_fx_t *fx, uint8_t status, uint8_t d1, uint8_t d2);
static void clock_send_raw(seq8_instance_t *inst, uint8_t rt);
static void slot_clock_send(uint8_t rt);
static void lead_drain(seq8_instance_t *inst, int all, int drop_ons);
static void pa_ring_push(seq8_instance_t *inst, uint16_t target, uint16_t val);

/* Route a MIDI message directly to the track's output bus, bypassing all
 * pfx_send hooks (ARP, looper, merge, swing). Used for already-deferred events. */
static void rec_emit(play_fx_t *fx, uint8_t status, uint8_t d1, uint8_t d2);
/* A note going out past SEQ ARP, or its off (arp_past). */
static inline void arp_past_count(play_fx_t *fx, uint8_t status, uint8_t d1, uint8_t d2) {
    const uint8_t st = status & 0xF0;
    if (st == 0x90 && d2 > 0) { if (fx->arp_past[d1] < 255) fx->arp_past[d1]++; }
    else if ((st == 0x80 || st == 0x90) && fx->arp_past[d1]) fx->arp_past[d1]--;
}
static void pfx_emit(play_fx_t *fx, uint8_t status, uint8_t d1, uint8_t d2) {
    /* A pitch sounding past SEQ ARP — not its own note: one sent with the arp
     * off, or one the queue sends straight here (a swing-parked or quantized
     * note-on, PFX_EV_BYPASS_SWING) — is marked until the off that ends it,
     * so that off reaches the instrument even if the arp is on by then
     * (pfx_send). Counted (arp_past), so two such notes on one pitch each
     * keep their off. Marked in pfx_send alone, as one bit any off
     * cleared, a note sounding as a region launched a
     * clip with its arp on lost its off there: a stuck note. Marked before
     * the recorder takes it, too: the recorder plays the span through this
     * very path, and a note it lost the off of was written in as ringing on
     * for 16 bars (REC_TAIL), a stuck note in the combined copy. */
    if (!fx->arp_emitting && d1 < 128) arp_past_count(fx, status, d1, d2);
    /* the recorder's copy: captured, never sent (seq8_record.c) */
    if (g_inst && g_inst->rec_on && fx == &g_inst->tracks[g_inst->rec_t].pfx) { rec_emit(fx, status, d1, d2); return; }
    if (!g_host) return;
    /* Conductor track emits NO MIDI. This is the single hardware-send choke
     * point (all three routes flow through here, reached both from pfx_send and
     * from the deferred-queue drain), so dropping here guarantees no note/CC/AT
     * from a Conductor track ever leaves. The Conductor's sequencer still
     * advances steps/playhead in the render path — only the output is silenced;
     * a later phase reads its currently-playing note to drive transposition. */
    if (g_inst && fx->track_idx < NUM_TRACKS &&
            g_inst->tracks[fx->track_idx].pad_mode == PAD_MODE_CONDUCT)
        return;
    /* An AUDIO track's notes play slices (pitch AU_NOTE_BASE + slice) instead
     * of leaving as MIDI — every path (steps, pads, ratchets, swing, quantize)
     * funnels through here. Nothing else (CC, AT) leaves, and no DELAY echo:
     * DELAY left Audio tracks (Josh, 2026-10-28: "let's get rid of delay"), so
     * an older project's DELAY settings stay quiet. */
    if (g_inst && fx->track_idx < NUM_TRACKS &&
            pad_mode_sampled(g_inst->tracks[fx->track_idx].pad_mode)) {
        uint8_t st = status & 0xF0;
        if ((st == 0x90 || st == 0x80) && !g_inst->au_echo)
            au_note_event((int)fx->track_idx, (int)d1 - AU_NOTE_BASE, status, d2, g_inst->au_echo);
        return;
    }
    if (lead_hold(fx->route, fx->slot, fx->midi_to, fx->track_idx, LEAD_MELODIC, 0, status, d1, d2)) return;
    pfx_emit_now(fx, status, d1, d2);
}

/* What pfx_emit sends, when it goes: at once, or out of the lead's hold. The
 * refcount gate is HERE so it counts what is actually sent, in the order it
 * is sent — counted when held, a live note on the same pitch as a held one
 * would be dropped, and its off sent ahead of the held on would leave that
 * on hanging. */
static void pfx_emit_now(play_fx_t *fx, uint8_t status, uint8_t d1, uint8_t d2) {
    /* Conductor responder transposition is now applied at note-record level in
     * pfx_note_on (stored into an->gen_notes), so every emitted on AND its
     * matching off carry the same transposed pitch — no emit-time latch needed.
     * Output-pitch refcount gate. See play_fx_t.pitch_refcount comment.
     * Note-on (0x90 with vel>0): increment; drop if was already sounding.
     * Note-off (0x80, or 0x90 with vel=0): decrement (clamp at 0); drop if
     * still sounding from another source. When refcount is already 0 we let
     * the off through unchanged — panic sweeps, stray offs, and the safety
     * silence-all paths must still reach the synth. CC/AT/PB pass through. */
    {
        uint8_t st = status & 0xF0;
        if (st == 0x90 && d2 > 0) {
            if (d1 < 128 && fx->pitch_refcount[d1]++ != 0) return;
        } else if (st == 0x80 || (st == 0x90 && d2 == 0)) {
            if (d1 < 128 && fx->pitch_refcount[d1] > 0) {
                if (--fx->pitch_refcount[d1] != 0) return;
            }
        }
    }
    {
    /* Resolve AFTER the refcount gate above: the gate is about this track's own
     * output pitches, which is true wherever the notes end up. */
    midi_dest_t dst = midi_dest_resolve(fx->route, fx->slot, fx->midi_to);
    if (!dst.emit) return;
    if (dst.channel != MIDI_DEST_KEEP_CH)
        status = (uint8_t)((status & 0xF0) | dst.channel);
    post_out_count(fx->track_idx, &dst, status, d1, d2);
    if (via_slot_divert(fx->track_idx, &dst, status, d1, d2)) return;
    if (dst.route == ROUTE_MOVE) {
        if (!g_host->midi_inject_to_move) return;
        uint8_t pkt[4] = { (uint8_t)(0x20 | (status >> 4)), status, d1, d2 };
        g_host->midi_inject_to_move(pkt, 4);
        return;
    }
    if (dst.route == ROUTE_EXTERNAL) {
        /* Push directly to the host's audio-thread-safe SPSC ring (the shim
         * drains it into the MIDI_OUT mailbox on its own per-block SPI
         * cadence). Packet byte 0 is the USB-MIDI header: cable<<4 | CIN.
         * USB-A out lives on cable-2 (per SPI_PROTOCOL.md), so the cable
         * nibble is 0x20. Requires Schwung 0.9.16+. */
        if (g_host->midi_send_external) {
            const uint8_t pkt[4] = { (uint8_t)(0x20 | ((status >> 4) & 0x0F)), status, d1, d2 };
            g_host->midi_send_external(pkt, 4);
        }
        return;
    }
    {
        const uint8_t msg[4] = { (uint8_t)(status >> 4), status, d1, d2 };
        if (g_host->midi_send_internal_slot)
            g_host->midi_send_internal_slot((int)dst.slot, msg, 4);
    }
    }
}

/* LOAD-BEARING SPACING: the blank lines flanking this cold-path include are
 * part of the phase-3 re-runnable gate — the split is proven by the
 * preprocessed TU being byte-identical pre/post (`clang -E -P`). Do not tidy. */
#include "seq8_looper.c"

/* Silence every route a track is assigned to.
 *
 * `full`: the note-off sweep covers all 16 MIDI channels of a chain slot —
 * the PANIC gesture and a project clear, where nothing is too thorough.
 * Otherwise only the channels the tracks playing into that slot send on:
 * every transport stop runs this, and 16 x 128 note-offs into a synth in one
 * set_param measured 1.3-1.45 ms on the device against a 0.9 ms frame budget
 * (more with several slots sounding). All Notes Off still goes to all 16
 * channels either way. */
static void send_panic_ex(seq8_instance_t *inst, int full) {
    play_fx_t *route_pfx[3] = { NULL, NULL, NULL };
    /* The Schwung route by SLOT: a panic must reach every chain slot that a
     * track plays into, not the first track's slot only (the sweep used to
     * pick ONE representative per route — a second slot never got it). */
    play_fx_t *slot_pfx[SEQ8_CHAIN_SLOTS] = { 0 };
    uint8_t    slot_hot[SEQ8_CHAIN_SLOTS] = { 0 };   /* a note is (or was) sounding there */
    uint16_t   slot_chs[SEQ8_CHAIN_SLOTS] = { 0 };   /* channels its tracks send on */
    int t, ch, n, s;
    /* What the lead holds goes first — its note-offs, never its note-ons:
     * those were due after this stop / panic in what is heard. */
    lead_drain(inst, 1, 1);
    /* Notes carried across a song section end here, with their own offs: the
     * sweep below never reaches a Move instrument. */
    for (t = 0; t < NUM_TRACKS; t++)
        if (inst->tracks[t].carry_count) song_carry_silence(inst, &inst->tracks[t]);
    /* Which chain slots have anything sounding, BEFORE the refcounts are
     * zeroed: those get the full sweep; a silent slot costs nothing. */
    for (t = 0; t < NUM_TRACKS; t++) {
        play_fx_t *fx = &inst->tracks[t].pfx;
        midi_dest_t d = midi_dest_resolve(fx->route, fx->slot, fx->midi_to);
        if (!d.emit || d.route != ROUTE_SCHWUNG || d.slot >= SEQ8_CHAIN_SLOTS) continue;
        for (n = 0; n < 128; n++) if (fx->pitch_refcount[n]) { slot_hot[d.slot] = 1; break; }
    }
    /* Zero every track's output-pitch refcount so the panic sweep's note-offs
     * (which decrement) don't go negative and so the next note-ons fire fresh. */
    for (t = 0; t < NUM_TRACKS; t++) {
        memset(inst->tracks[t].pfx.pitch_refcount, 0,
               sizeof(inst->tracks[t].pfx.pitch_refcount));
    }
    /* A panic ends all sounding notes — drop the conductor offset/held count so
     * stale state can't transpose the next note-ons. */
    conductor_clear_offset(inst);
    inst->conductor_held = 0;
    /* Reset Now-retrigger prev-offset so a stale prev can't suppress a needed
     * retrigger after panic / clear-session. */
    inst->conductor_off_deg_prev  = 0;
    inst->conductor_off_semi_prev = 0;
    inst->conductor_sounding_prev = 0;
    for (t = 0; t < NUM_TRACKS; t++) {
        play_fx_t *fx = &inst->tracks[t].pfx;
        /* By EFFECTIVE route. A `MIDI to Track N` follower emits into its
         * TARGET's instrument, so bucketing it by its own ROUTE_EXTERNAL would
         * let it stand as the external representative and fire the CC 120/123
         * sweep below straight into a Move instrument — which is exactly what
         * the ROUTE_MOVE branch refuses to do, because it corrupts Move's voice
         * allocator. A follower with no valid target represents nothing. */
        midi_dest_t d = midi_dest_resolve(fx->route, fx->slot, fx->midi_to);
        if (d.emit && d.route < 3 && !route_pfx[d.route])
            route_pfx[d.route] = fx;
        if (d.emit && d.route == ROUTE_SCHWUNG && d.slot < SEQ8_CHAIN_SLOTS) {
            /* A follower's notes go out on its TARGET's channel (pfx_emit). */
            uint8_t och = d.channel != MIDI_DEST_KEEP_CH ? d.channel : (uint8_t)(inst->tracks[t].channel & 0x0F);
            slot_chs[d.slot] |= (uint16_t)(1u << och);
            if (!slot_pfx[d.slot]) slot_pfx[d.slot] = fx;
        }
    }
    /* The route's representative always sweeps (the old behaviour, so a stuck
     * note the refcounts never saw still dies); every OTHER slot only when it
     * had something sounding — eight full sweeps would be 16k messages. */
    for (s = 0; s < SEQ8_CHAIN_SLOTS; s++) {
        play_fx_t *fx = slot_pfx[s];
        if (!fx) continue;
        /* Straight to the output (pfx_emit), like the CC 123 below: through
         * pfx_send, a clip with SEQ ARP on diverted every off into the arp's
         * held list (none was emitted), and under swing 2048 offs were parked
         * in a 256-slot queue that drops the rest (2026-10-04 review). The
         * refcounts are zeroed above, so pfx_emit lets every off through. */
        if (fx == route_pfx[ROUTE_SCHWUNG] || slot_hot[s])
            for (ch = 0; ch < 16; ch++) {
                if (!full && !(slot_chs[s] & (1u << ch))) continue;
                for (n = 0; n < 128; n++)
                    pfx_emit(fx, (uint8_t)(0x80 | ch), (uint8_t)n, 0);
            }
        /* ...and All Notes Off to EVERY routed slot, swept or not (Josh,
         * 2026-09-30: a dspreset voice "Kept sounding after transport stop"
         * though the note-off sweep above reached its slot). Per-note offs
         * cannot free a voice the module holds for its own reasons; CC 123
         * releases every voice it has, and at 16 messages it costs nothing.
         * Never on ROUTE_MOVE — see the note at the end. Straight to the
         * output (pfx_emit): pfx_send's looper branch swallows everything on a
         * track while the looper LOOPS, and a CC has no pairing to keep. */
        for (ch = 0; ch < 16; ch++)
            pfx_emit(fx, (uint8_t)(0xB0 | ch), 123, 0);
    }
    if (route_pfx[ROUTE_EXTERNAL]) {
        /* 128 note-offs/channel would overflow the shim's 64-packet send ring;
         * CC 120 + 123 per channel silences everything in 32 messages. */
        play_fx_t *fx = route_pfx[ROUTE_EXTERNAL];
        for (ch = 0; ch < 16; ch++) {
            pfx_emit(fx, (uint8_t)(0xB0 | ch), 120, 0); /* All Sound Off */
            pfx_emit(fx, (uint8_t)(0xB0 | ch), 123, 0); /* All Notes Off */
        }
    }
    /* POST modules: everything the tracks have in them. What a module had
     * sounding is the tracks' own output, released above. */
    for (t = 0; t < NUM_TRACKS; t++) post_release_all(inst, &inst->tracks[t]);
    /* ROUTE_MOVE: skip CC 123 sweep. Move's voice allocator corrupts when
     * CC 123 (all-notes-off) is followed by explicit note-offs for pitches
     * already killed by the CC. silence_track_notes_v2 already sent
     * per-note note-offs for every sounding voice, so the sweep is
     * redundant here. */
}

static void send_panic(seq8_instance_t *inst) { send_panic_ex(inst, 0); }

/* ------------------------------------------------------------------ */
/* BPM and timing                                                       */
/* ------------------------------------------------------------------ */

/* Samples per clock at 480 PPQN — used for MIDI delay time values. */
static double pfx_spc(seq8_instance_t *inst, seq8_track_t *tr) {
    double bpm = tr->pfx.cached_bpm > 0 ? tr->pfx.cached_bpm : (double)BPM_DEFAULT;
    return ((double)inst->sample_rate * 60.0) / (bpm * 480.0);
}

/* Gate duration in samples for the current step, scaled by gate_time%. */
static uint64_t pfx_gate_smp(seq8_instance_t *inst, seq8_track_t *tr) {
    double sp  = pfx_spc(inst, tr);
    double raw = (double)(GATE_TICKS * TICKS_TO_480PPQN) * sp;
    double g   = raw * (double)tr->pfx.gate_time / 100.0;
    if (g < 1.0 && tr->pfx.gate_time > 0) g = 1.0;
    return (uint64_t)(g + 0.5);
}

/* Convert a Len/gate-aware sequencer-tick duration (96 PPQN) to samples for the
 * pfx event queue. Used by sequenced playback so the emitted note-off honors the
 * full per-note gate (NOTE FX Len + gate_time) rather than pfx_gate_smp's fixed
 * GATE_TICKS floor — which otherwise clamped short Len values (e.g. .25) up. */
static inline uint64_t pfx_ticks_to_smp(seq8_instance_t *inst, seq8_track_t *tr,
                                        uint32_t ticks) {
    double sp = pfx_spc(inst, tr);
    double s  = (double)ticks * (double)TICKS_TO_480PPQN * sp;
    if (s < 1.0 && ticks > 0) s = 1.0;
    return (uint64_t)(s + 0.5);
}

/* ------------------------------------------------------------------ */
/* Event queue (direct port from NoteTwist)                            */
/* ------------------------------------------------------------------ */

/* An echo's queued event: its note-on (not one swing holds back) or its
 * note-off (not a note's own). What a full queue may give up for the rest. */
#define PFX_EV_NOTE_OWN (PFX_EV_BYPASS_SWING | PFX_EV_HELD | PFX_EV_OWN | PFX_EV_KEEP)
static inline int pfx_ev_echo_on(uint8_t s, uint8_t d2, uint8_t flags) {
    return (s & 0xF0) == 0x90 && d2 > 0 && !(flags & PFX_EV_BYPASS_SWING);
}
static inline int pfx_ev_echo_off(uint8_t s, uint8_t d2, uint8_t flags) {
    return ((s & 0xF0) == 0x80 || ((s & 0xF0) == 0x90 && d2 == 0)) && !(flags & PFX_EV_NOTE_OWN);
}

/* The queue is full and a note's own event — its note-off, or a note-on or
 * -off swing holds back — needs a place: losing one hangs a note or drops it.
 * The echo due to sound last gives up its place: it never sounds, and its off
 * goes with it — queued (removed), or still due at its note's end (that
 * note's record, in rec[], forgets it). 1 = a place was freed. */
static int pfx_q_evict_echo(pfx_event_t *ev, int *n, pfx_active_t *const *rec, int nrec) {
    int i, v = -1;
    for (i = *n - 1; i >= 0 && v < 0; i--)
        if (pfx_ev_echo_on(ev[i].msg[0], ev[i].msg[2], ev[i].flags)) v = i;
    if (v < 0) return 0;
    const pfx_event_t on = ev[v];
    memmove(&ev[v], &ev[v + 1], (size_t)(*n - v - 1) * sizeof *ev);
    (*n)--;
    const uint8_t ch = on.msg[0] & 0x0F, pitch = on.msg[1];
    if (on.flags & PFX_EV_WAITS) {
        int r, k, j;
        for (r = 0; r < nrec; r++) {
            pfx_active_t *a = rec[r];
            if (a->channel != ch) continue;
            for (k = 0; k < a->stored_repeat_count; k++) {
                if (a->reps[k].fire_at != on.fire_at) continue;
                for (j = 0; j < a->reps[k].qn; j++)
                    if ((a->reps[k].waits & (1u << j)) && a->reps[k].qpitch[j] == pitch) {
                        a->reps[k].waits &= (uint8_t)~(1u << j);
                        return 1;
                    }
            }
        }
    }
    /* its off is queued: the last of the pitch's echo offs after it */
    for (i = *n - 1; i >= 0; i--)
        if (pfx_ev_echo_off(ev[i].msg[0], ev[i].msg[2], ev[i].flags) && (ev[i].msg[0] & 0x0F) == ch
                && ev[i].msg[1] == pitch && ev[i].fire_at >= on.fire_at) {
            memmove(&ev[i], &ev[i + 1], (size_t)(*n - i - 1) * sizeof *ev);
            (*n)--;
            break;
        }
    return 1;
}

static void pfx_q_insert(play_fx_t *fx, uint64_t fire_at,
                         uint8_t s, uint8_t d1, uint8_t d2, uint8_t flags) {
    if (g_inst && g_inst->rec_on && g_inst->rec_pre) flags |= PFX_EV_PRE;   /* (the recorder: a leftover's) */
    if (fx->event_count >= MAX_PFX_EVENTS) {
        /* an echo's own event: its caller made room first, or handles none */
        if (pfx_ev_echo_on(s, d2, flags) || pfx_ev_echo_off(s, d2, flags)) return;
        pfx_active_t *rec[128];
        int p, nrec = 0;
        for (p = 0; p < 128; p++) if (fx->active_notes[p].active) rec[nrec++] = &fx->active_notes[p];
        if (!pfx_q_evict_echo(fx->events, &fx->event_count, rec, nrec)) {
            /* no echo to give way (all sounding, their offs queued): send it
             * now, early, rather than lose it */
            if (flags & PFX_EV_BYPASS_SWING) { pfx_emit(fx, s, d1, d2); return; }
            const uint8_t drain = g_inst ? g_inst->in_queue_drain : 0;
            if (g_inst) g_inst->in_queue_drain = 1;   /* as from the queue: no park again */
            pfx_send(fx, s, d1, d2);
            if (g_inst) g_inst->in_queue_drain = drain;
            return;
        }
    }
    int lo = 0, hi = fx->event_count;
    while (lo < hi) {
        int mid = (lo + hi) >> 1;
        if (fx->events[mid].fire_at <= fire_at) lo = mid + 1;
        else hi = mid;
    }
    if (lo < fx->event_count)
        memmove(&fx->events[lo + 1], &fx->events[lo],
                (size_t)(fx->event_count - lo) * sizeof(pfx_event_t));
    fx->events[lo].fire_at  = fire_at;
    fx->events[lo].msg[0]   = s;
    fx->events[lo].msg[1]   = d1;
    fx->events[lo].msg[2]   = d2;
    fx->events[lo].flags    = flags;
    fx->events[lo].rec_off  = (g_inst && g_inst->rec_on) ? g_inst->rec_off : 0;
    fx->event_count++;
}

/* Schedule-time swing: returns the swing offset (samples) to add to fire_at if
 * its target step is offbeat. Used at MIDI DLY echo and deferred note-off
 * schedule sites so each event individually evaluates its
 * own swing based on where its fire_at lands — instead of being auto-shifted
 * at fire time (which could reorder on/off pairs and produce hanging notes). */
static uint64_t swing_offset_for_fire_at(seq8_instance_t *inst, int track,
                                         uint64_t fx_sample_counter,
                                         uint64_t fire_at) {
    if (!inst) return 0;
    unsigned t = (unsigned)track % NUM_TRACKS;
    const groove_t *g = &inst->tgroove[t];
    uint64_t offbeat = inst->grt[t].delay_offbeat;
    int swing = groove_is_swing(g);
    if (swing) {
        if (g->amt == 0) return 0;
        if (offbeat == 0) return 0;
    } else if (g->kind != GROOVE_TABLE || groove_eff_amt(g) == 0) {
        return 0;
    }
    if (inst->tick_delta == 0) return 0;
    double spt = (double)MOVE_FRAMES_PER_BLOCK
                 * (double)inst->tick_threshold / (double)inst->tick_delta;
    if (spt <= 0.0) return 0;
    int64_t delta_samples = (int64_t)fire_at - (int64_t)fx_sample_counter;
    int64_t target_tick   = (int64_t)inst->arp_master_tick
                            + (int64_t)((double)delta_samples / spt);
    if (target_tick < 0) return 0;
    if (!swing)
        return (uint64_t)(groove_table_late_fine(g, (uint64_t)target_tick) * spt
                          / (double)GROOVE_FINE + 0.5);
    uint64_t target_step = (uint64_t)target_tick / (uint64_t)TICKS_PER_STEP;
    return groove_swing_offbeat(g, target_step) ? offbeat : (uint64_t)0;
}

/* The global groove as track `t` plays it: the same kind and table, the
 * track's own amounts where it has them. Rebuilt every tick. */
static void groove_sync_tracks(seq8_instance_t *inst) {
    int t;
    for (t = 0; t < NUM_TRACKS; t++) {
        const play_fx_t *fx = &inst->tracks[t].pfx;
        groove_t *g = &inst->tgroove[t];
        *g = inst->groove;
        if (fx->g_amt      >= 0) g->amt      = (uint8_t)fx->g_amt;
        if (fx->g_timing   >= 0) g->timing   = (uint8_t)fx->g_timing;
        if (fx->g_velocity >= 0) g->velocity = (uint8_t)fx->g_velocity;
        if (fx->g_random   >= 0) g->random   = (uint8_t)fx->g_random;
    }
}

/* How late the slot starting at master `tick` plays under groove `g`, the
 * swings' off-beat delay, and the table's longest early reach in ticks. */
static void groove_slot_delays(const seq8_instance_t *inst, const groove_t *g, uint64_t tick,
                               uint64_t *delay, uint64_t *offbeat, uint8_t *kmax_out) {
    *delay = 0; *offbeat = 0;
    if (groove_is_swing(g)) {
        if (g->amt != 0) {
            uint32_t off_ticks = groove_swing_off_ticks(g);
            double spt = (double)MOVE_FRAMES_PER_BLOCK
                         * (double)inst->tick_threshold / (double)inst->tick_delta;
            *offbeat = (uint64_t)(off_ticks * spt + 0.5);
            if (groove_swing_offbeat(g, tick / (uint64_t)TICKS_PER_STEP)) *delay = *offbeat;
        }
    } else if (g->kind == GROOVE_TABLE && inst->tick_delta > 0) {
        double spt = (double)MOVE_FRAMES_PER_BLOCK
                     * (double)inst->tick_threshold / (double)inst->tick_delta;
        *delay = (uint64_t)(groove_table_late_fine(g, tick) * spt / (double)GROOVE_FINE + 0.5);
    }
    /* The lookahead is as long as the table's earliest slot, and no longer. */
    uint32_t kmax = 0;
    if (g->kind == GROOVE_TABLE && g->base > 0) {
        for (int s = 0; s < (int)g->n_slots && s < GROOVE_MAX_SLOTS; s++) {
            uint32_t e = groove_table_early_fine(g, (uint64_t)s * g->base);
            uint32_t a = (e + GROOVE_FINE - 1) / GROOVE_FINE;
            if (a > kmax) kmax = a;
        }
    }
    *kmax_out = (uint8_t)kmax;
}

/* Re-derive how late the slot starting at master `tick` plays — for the
 * global amounts and for each track's. Called on each slot boundary, playing
 * or stopped. */
static void groove_recompute_step_delay(seq8_instance_t *inst, uint64_t tick) {
    uint8_t kmax;
    int t;
    groove_slot_delays(inst, &inst->groove, tick,
                       &inst->swing_step_delay, &inst->swing_step_delay_offbeat, &kmax);
    groove_sync_tracks(inst);
    for (t = 0; t < NUM_TRACKS; t++)
        groove_slot_delays(inst, &inst->tgroove[t], tick,
                           &inst->grt[t].delay, &inst->grt[t].delay_offbeat, &inst->grt[t].kmax);
}

static inline uint32_t groove_master_tick(const seq8_instance_t *inst) {
    return (uint32_t)inst->global_tick * (uint32_t)TICKS_PER_STEP
           + (uint32_t)inst->master_tick_in_step;
}

/* EARLY SLOTS. A slot `e` early is played by firing its notes `a` whole ticks
 * ahead (a = e rounded up) and parking them for the remainder — the same park
 * a late note uses, so nothing new reaches the output path. Each tick this
 * finds, per track, the ticks ahead whose turn it is now (at most two: the
 * lookahead is half a slot), and how far a value that holds — a stepped
 * automation lane — may read ahead so a step's lock still lands with its
 * note. */
static void groove_scan_early(seq8_instance_t *inst) {
    int t;
    /* The master clock went back (transport restarted): a claim made for a
     * tick of the last run must not be honoured in this one. */
    {
        uint32_t now = groove_master_tick(inst);
        if (now < inst->groove_last_mt)
            for (t = 0; t < NUM_TRACKS; t++) inst->tracks[t].early_tok_n = 0;
        inst->groove_last_mt = now;
    }
    groove_sync_tracks(inst);
    uint64_t mt = (uint64_t)inst->global_tick * (uint64_t)TICKS_PER_STEP
                  + (uint64_t)inst->master_tick_in_step;
    for (t = 0; t < NUM_TRACKS; t++) {
        const groove_t *g = &inst->tgroove[t];
        inst->grt[t].early_n    = 0;
        inst->grt[t].lead       = 0;
        inst->grt[t].lead_delay = 0;
        if (g->kind != GROOVE_TABLE || inst->grt[t].kmax == 0 || inst->tick_delta == 0) continue;
        double spt = (double)MOVE_FRAMES_PER_BLOCK
                     * (double)inst->tick_threshold / (double)inst->tick_delta;
        for (uint32_t k = 1; k <= inst->grt[t].kmax; k++) {
            uint32_t e = groove_table_early_fine(g, mt + k);
            if (!e) continue;
            uint32_t a = (e + GROOVE_FINE - 1) / GROOVE_FINE;
            if (a < k) continue;                       /* not due yet */
            uint64_t rest = (a == k)
                ? (uint64_t)((double)(a * GROOVE_FINE - e) * spt / (double)GROOVE_FINE + 0.5) : 0;
            inst->grt[t].lead       = (uint8_t)k;
            inst->grt[t].lead_delay = rest;
            if (a == k && inst->grt[t].early_n < GROOVE_EARLY_PASSES) {
                inst->grt[t].early[inst->grt[t].early_n].k     = (uint8_t)k;
                inst->grt[t].early[inst->grt[t].early_n].delay = rest;
                inst->grt[t].early_n++;
            }
        }
    }
}

/* How many early slots a track plays this tick. None while a launch or a stop
 * is waiting: a note played ahead of its tick could belong to a pass that the
 * launch then replaces. Such a track plays its early slots on time. */
static inline int groove_track_early_n(const seq8_instance_t *inst, const seq8_track_t *tr) {
    const int n = (int)inst->grt[tr - inst->tracks].early_n;
    if (!n) return 0;                    /* (no early slots: the song's edge is not asked) */
    if (tr->queued_clip >= 0 || tr->pending_page_stop || song_edge(inst, (int)(tr - inst->tracks))) return 0;
    return n;
}

/* A stepped lane's read-ahead for this track — the same rule, so a lock never
 * leads a note that is being played on time. */
static inline uint32_t groove_track_lead(const seq8_instance_t *inst, const seq8_track_t *tr,
                                         uint64_t *delay) {
    int t = (int)(tr - inst->tracks);
    const groove_t *g = &inst->tgroove[t];
    /* A melodic clip not playing Forward plays its early slots on time, so
     * its locks must too. (A drum track's automation runs on the master
     * clock, which only goes forward.) */
    int fwd = (tr->pad_mode == PAD_MODE_DRUM) || tr->clips[tr->active_clip].playback_dir == 0;
    if (inst->grt[t].lead == 0 || !fwd || tr->queued_clip >= 0 || tr->pending_page_stop) {
        *delay = inst->grt[t].delay;
        /* a table: the lock waits as long as the step's sequenced note does */
        if (g->kind == GROOVE_TABLE && inst->tick_delta > 0) {
            double spt = (double)MOVE_FRAMES_PER_BLOCK
                         * (double)inst->tick_threshold / (double)inst->tick_delta;
            *delay = (uint64_t)((double)groove_table_seq_late_fine(g,
                                    (uint64_t)groove_master_tick(inst))
                                * spt / (double)GROOVE_FINE + 0.5);
        }
        return 0;
    }
    *delay = inst->grt[t].lead_delay;
    return inst->grt[t].lead;
}

/* ------------------------------------------------------------------ */
/* Groove: recording                                                    */
/* ------------------------------------------------------------------ */
/* What you play is what you get back. A recorded note is stored where the
 * groove will PLAY IT at the moment it was heard — the tick minus the groove's
 * offset there — instead of where the clock stood, which the groove would then
 * move a second time. Only with Input Quantize off: with it on, the note snaps
 * to the grid and the groove moves it from there, as it always has.
 *
 * Whole ticks: a clip stores nothing finer. Random is not undone (there is
 * nothing to undo: it has no expected direction). */

/* The groove's offset at master tick `mt`, whole ticks, + late / - early. */
static int32_t groove_off_ticks(const groove_t *g, uint32_t mt) {
    if (groove_is_swing(g))
        return groove_swing_offbeat(g, (uint64_t)mt / (uint64_t)TICKS_PER_STEP)
               ? (int32_t)groove_swing_off_ticks(g) : 0;
    int32_t f = groove_slot_off(g, (uint64_t)mt);
    return f >= 0 ? (f + GROOVE_FINE / 2) / GROOVE_FINE : -((-f + GROOVE_FINE / 2) / GROOVE_FINE);
}

/* Ticks to add to the position of a note HEARD at master tick `mt` so that
 * the sequencer, grooving it, plays it back there. */
static int32_t groove_record_shift(const seq8_instance_t *inst, const seq8_track_t *tr,
                                   uint32_t mt) {
    const groove_t *g = &inst->tgroove[tr - inst->tracks];
    if (g->kind == GROOVE_OFF) return 0;
    uint32_t L  = groove_slot_ticks(g);
    uint32_t S  = mt - mt % L;
    int32_t  o1 = groove_off_ticks(g, mt);
    if (o1 == 0) return 0;
    int64_t  m1 = (int64_t)mt - o1;
    if (m1 < 0) m1 = 0;
    /* Stored in its own slot: played back exactly where it was heard. */
    if (m1 >= (int64_t)S && m1 < (int64_t)(S + L)) return -o1;
    /* It was heard before its own slot starts playing (a late slot) or after
     * it has finished (an early one). The neighbour's slot may reach it. */
    int32_t o2 = groove_off_ticks(g, (uint32_t)m1);
    int64_t m2 = (int64_t)mt - o2;
    if (m2 >= 0 && (uint32_t)m2 / L == (uint32_t)m1 / L) return -o2;
    /* Neither can: the nearest tick of its own slot. */
    return o1 > 0 ? (int32_t)S - (int32_t)mt : (int32_t)(S + L - 1) - (int32_t)mt;
}

/* The same for a note the groove itself only ever DELAYS (an arp step, a
 * repeat): it was heard late by the slot's delay, then stored as above. */
static int32_t groove_record_shift_late(const seq8_instance_t *inst, const seq8_track_t *tr,
                                        uint32_t mt) {
    const groove_t *g = &inst->tgroove[tr - inst->tracks];
    if (g->kind == GROOVE_OFF) return 0;
    int32_t late = groove_off_ticks(g, mt);
    if (late < 0) late = 0;
    return late + groove_record_shift(inst, tr, mt + (uint32_t)late);
}

/* A melodic clip tick moved by `shift`, kept inside the clip's loop window. */
static uint32_t groove_shift_clip_tick(const clip_t *cl, uint32_t tick, int32_t shift) {
    uint32_t tps = cl->ticks_per_step, win = (uint32_t)cl->length * tps;
    if (!shift || !win) return tick;
    int64_t ws = (int64_t)cl->loop_start * tps, t = (int64_t)tick + shift;
    /* Not across the loop's edge: a note moved past the end would be played
     * again as soon as the loop wraps, one moved back before the start would
     * sit silent through the next pass — and a count-in note belongs on the
     * first tick. Such a note stays where the clock put it. */
    if (t < ws || t >= ws + (int64_t)win) return tick;
    return (uint32_t)t;
}

/* A drum lane position (step, offset in [-12, 12)) moved by `shift`, kept
 * inside the lane's loop window. */
static void groove_shift_drum_pos(const clip_t *dlc, uint16_t *step, int16_t *off, int32_t shift) {
    if (!shift || dlc->length == 0) return;
    int32_t ls = dlc->loop_start, le = ls + dlc->length;
    int32_t s = *step, o = (int32_t)*off + shift;
    while (o >= TICKS_PER_STEP)  { o -= TICKS_PER_STEP; s++; }
    while (o < -(TICKS_PER_STEP / 2)) { o += TICKS_PER_STEP; s--; }
    if (s < ls || s >= le) return;               /* not across the loop's edge: see groove_shift_clip_tick */
    *step = (uint16_t)s; *off = (int16_t)o;
}

/* How long ago, in ticks, a position snapshotted at a press was the playhead
 * (0 when it is not plausibly recent) — to find the master tick it was heard. */
static uint32_t groove_ticks_since(uint32_t now_pos, uint32_t then_pos, uint32_t win) {
    if (!win) return 0;
    uint32_t d = (now_pos + win - then_pos % win) % win;
    return d > 96u ? 0 : d;
}

/* How long a note-on of track `t` made right now is parked, for a table
 * groove: its note-off waits the same, so the groove moves a note and never
 * resizes it. */
static inline uint64_t groove_note_park(const seq8_instance_t *inst, int t) {
    if (inst->groove.kind != GROOVE_TABLE) return 0;
    if (inst->emit_bypass_swing || inst->in_queue_drain) return 0;
    return groove_park_now(inst, t);
}

static void pfx_q_fire(play_fx_t *fx, uint64_t now) {
    if (g_inst) g_inst->in_queue_drain = 1;
    const uint8_t rpk = g_inst ? g_inst->rec_pre : 0;
    const uint16_t rok = g_inst ? g_inst->rec_off : 0;
    int f = 0;
    while (f < fx->event_count && fx->events[f].fire_at <= now) {
        if (g_inst) g_inst->au_echo = (fx->events[f].flags & PFX_EV_ECHO) ? 1 : 0;
        if (g_inst && g_inst->rec_on) {
            g_inst->rec_pre = (fx->events[f].flags & PFX_EV_PRE) ? 1 : 0;
            /* (a note's own queued off ends that strike's note, as queued; any
             * other, an echo's) */
            g_inst->rec_off = (fx->events[f].flags & (PFX_EV_OWN | PFX_EV_HELD | PFX_EV_KEEP))
                              ? (fx->events[f].rec_off ? fx->events[f].rec_off : (uint16_t)(2u << 8)) : 0;
        }
        if (fx->events[f].flags & PFX_EV_BYPASS_SWING) {
            const uint8_t ae = fx->arp_emitting;
            fx->arp_emitting = (fx->events[f].flags & PFX_EV_ARP) ? 1 : ae;   /* (the arp's own, as it was sent) */
            pfx_emit(fx, fx->events[f].msg[0], fx->events[f].msg[1], fx->events[f].msg[2]);
            fx->arp_emitting = ae;
        } else if (fx->events[f].flags & PFX_EV_ARP) {   /* (a copy's own note's off, handed on: song_tail_out) */
            const uint8_t ae = fx->arp_emitting;
            fx->arp_emitting = 1;
            pfx_send(fx, fx->events[f].msg[0], fx->events[f].msg[1], fx->events[f].msg[2]);
            fx->arp_emitting = ae;
        } else
            pfx_send(fx, fx->events[f].msg[0], fx->events[f].msg[1], fx->events[f].msg[2]);
        f++;
    }
    if (g_inst) { g_inst->au_echo = 0; g_inst->rec_pre = rpk; g_inst->rec_off = rok; }
    if (f > 0) {
        fx->event_count -= f;
        if (fx->event_count > 0)
            memmove(&fx->events[0], &fx->events[f],
                    (size_t)fx->event_count * sizeof(pfx_event_t));
    }
    if (g_inst) g_inst->in_queue_drain = 0;
}

/* Drop a track's queued events, but SEND the note-offs among them first.
 *
 * A note-off whose gate has not elapsed is not sent by pfx_note_off — it is
 * queued for the gate's end. So a stop (or a route switch) that silences
 * the track and then simply empties the queue throws away the very note-off
 * that silencing produced, and the synth holds the note forever. ROUTE_MOVE
 * avoids this by rescheduling the queue to fire from render_block (Move
 * voices need that); the other routes deliver immediately, so the offs go
 * now, direct to the output (pfx_emit: no arp/looper hooks, refcount-gated
 * like any other off), and everything else in the queue is discarded. */
/* A queue a Stop (or a silence from set_param) ends, for a Move route: the
 * note-offs stay, all due now, and the note-ons still to come go. An inject
 * from set_param does not release Move's voices, so the offs go out from the
 * next render's drain; moving the ons to "now" too played every echo still to
 * come at once. */
static void pfx_q_keep_offs_due(pfx_event_t *ev, int *count, uint64_t now) {
    int n = 0;
    for (int i = 0; i < *count; i++) {
        uint8_t st = ev[i].msg[0] & 0xF0;
        if (st == 0x80 || (st == 0x90 && ev[i].msg[2] == 0)) {
            ev[n] = ev[i];
            ev[n++].fire_at = now;
        }
    }
    *count = n;
}

static void pfx_q_drop_keep_offs(play_fx_t *fx) {
    for (int i = 0; i < fx->event_count; i++) {
        uint8_t st = fx->events[i].msg[0] & 0xF0;
        if (st == 0x80 || (st == 0x90 && fx->events[i].msg[2] == 0))
            pfx_emit(fx, fx->events[i].msg[0], fx->events[i].msg[1], fx->events[i].msg[2]);
    }
    fx->event_count = 0;
}

#include "seq8_tonality.c"

/* Record on an active note the Conductor shift it is pitched with. */
static inline void pfx_cond_stamp(const seq8_instance_t *inst, pfx_active_t *an) {
    an->cond_deg  = inst->conductor_off_deg;
    an->cond_semi = inst->conductor_off_semi;
    an->cond_snd  = inst->conductor_sounding;
}

/* Reference R = root pitch-class at MIDI octave 4 (eff key + 60). Set the live
 * conductor transposition offset from the Conductor's currently-played note. */
static void conductor_set_offset_from_note(seq8_instance_t *inst, int played) {
    int R = eff_pad_key(inst) + 60;
    inst->conductor_off_semi = (int16_t)(played - R);
    inst->conductor_off_deg  = (int16_t)(note_abs_degree(inst, played) - note_abs_degree(inst, R));
    inst->conductor_sounding = 1;
}
static void conductor_clear_offset(seq8_instance_t *inst) {
    inst->conductor_sounding = 0;
    inst->conductor_off_deg = 0;
    inst->conductor_off_semi = 0;
}

/* LOAD-BEARING SPACING: the blank lines flanking this include are part of the
 * phase-3 re-runnable gate — the split is proven by the preprocessed TU being
 * byte-identical pre/post (`clang -E -P`). Do not tidy. The playback-geometry
 * cluster (note_audio_reverse_cmp_tick etc.) deliberately stays below in core. */
#include "seq8_pfx.c"

/* Compare-tick a note should match against `cct` for note-on to fire. In Step
 * style (or Forward / ascending PP), this is the note's quantized start
 * position. In Audio style during reverse motion, it's the note's quantized
 * end position (start + gate), clamped to the loop-window end so a sustained
 * note never points outside its clip. */
static inline uint32_t note_audio_reverse_cmp_tick(const note_t *n, const clip_t *cl, int quantize) {
    uint32_t base = effective_note_tick(n, cl, quantize);
    if (!cl->playback_audio_reverse) return base;
    if (!clip_in_reverse_motion(cl))  return base;
    uint32_t end_tick = base + (uint32_t)n->gate;
    uint32_t win_end_ticks = (uint32_t)(cl->loop_start + cl->length) * (uint32_t)cl->ticks_per_step;
    if (win_end_ticks > 0 && end_tick >= win_end_ticks) end_tick = win_end_ticks - 1u;
    return end_tick;
}

/* The sections a note may play in, into out[]; returns how many. Quantize
 * pulls a note toward its nearest step, and sections begin on a step, so a
 * note never moves back across a section's start; it can move forward onto
 * the next one. Audio reverse plays it from its end. So the span runs from
 * its start to a step past its end. A note in the top half step of the clip
 * rounds to step 0, where quantize can pull it anywhere: it is listed
 * everywhere. With audio reverse an end past the loop window plays on the
 * window's last tick, so that section too. */
static int nidx_sections(const note_t *n, uint32_t tps, uint32_t cap, uint32_t nsec,
                         int arev, uint32_t win_end, uint32_t ws, uint32_t we, uint16_t *out) {
    const int64_t bt = (int64_t)SEQ_NB_STEPS * tps, ext = (int64_t)cap * tps;
    int64_t lo = (int64_t)n->tick;
    int64_t hi = (int64_t)n->tick + (int64_t)n->gate + (int64_t)tps;
    int c = 0, k;
    if ((int64_t)n->tick + (int64_t)tps >= ext || hi - lo >= ext) {
        for (k = 0; k < (int)nsec; k++) out[k] = (uint16_t)k;
        return (int)nsec;
    }
    int64_t b0 = lo / bt, b1 = hi / bt;
    if (b1 - b0 + 1 >= (int64_t)nsec) {
        for (k = 0; k < (int)nsec; k++) out[k] = (uint16_t)k;
        return (int)nsec;
    }
    for (int64_t b = b0; b <= b1; b++)
        out[c++] = (uint16_t)(b % (int64_t)nsec);
    if (arev && win_end > 0 && hi + 1 >= (int64_t)win_end) {
        uint16_t eb = (uint16_t)((((int64_t)win_end - 1) / bt) % (int64_t)nsec);
        for (k = 0; k < c && out[k] != eb; k++) ;
        if (k == c) out[c++] = eb;
    }
    /* in the window's last step: quantize can carry it to the window's start
     * (effective_note_tick), so that section too */
    if (we > ws && n->tick >= ws && n->tick < we && (int64_t)n->tick + (int64_t)tps >= (int64_t)we) {
        uint16_t sb = (uint16_t)(((int64_t)ws / bt) % (int64_t)nsec);
        for (k = 0; k < c && out[k] != sb; k++) ;
        if (k == c) out[c++] = sb;
    }
    return c;
}

static void nidx_build(note_index_t *x, const clip_t *cl, uint32_t epoch, int arev, uint32_t win_end, uint32_t ws) {
    uint32_t cnt[NB_SECS_MAX], pos[NB_SECS_MAX];
    uint16_t b[NB_SECS_MAX + 1];
    uint32_t tot = 0, tps = cl->ticks_per_step;
    int i, k, m;
    memset(cnt, 0, sizeof(uint32_t) * x->nsec);
    for (i = 0; i < (int)cl->note_count; i++) {
        if (!cl->notes[i].active) continue;
        m = nidx_sections(&cl->notes[i], tps, cl->cap, x->nsec, arev, win_end, ws, ws + (uint32_t)cl->length * tps, b);
        for (k = 0; k < m; k++) cnt[b[k]]++;
        tot += (uint32_t)m;
    }
    x->cl = cl; x->epoch = epoch; x->tps = (uint16_t)tps;
    x->arev = (uint8_t)arev; x->win_end = win_end; x->win_start = ws; x->n = cl->note_count;
    x->whole = tot > x->icap;
    if (x->whole) return;
    x->start[0] = 0;
    for (k = 0; k < (int)x->nsec; k++) x->start[k + 1] = x->start[k] + cnt[k];
    memcpy(pos, x->start, sizeof(uint32_t) * x->nsec);
    for (i = 0; i < (int)cl->note_count; i++) {          /* ascending: the order a whole scan plays them */
        if (!cl->notes[i].active) continue;
        m = nidx_sections(&cl->notes[i], tps, cl->cap, x->nsec, arev, win_end, ws, ws + (uint32_t)cl->length * tps, b);
        for (k = 0; k < m; k++) x->idx[pos[b[k]]++] = (uint16_t)i;
    }
}

/* The notes a track's playing clip may play at clip tick `cct`: a list of
 * indices into cl->notes, or NULL to scan the whole list. */
/* The notes of clip cl that may play at cct (section of steps), from index x
 * built for it; NULL = scan the whole list. `ep` is the epoch the index must
 * match (the global note epoch + the track's); `q` the quantize playback
 * compares with (the check build only). */
static inline const uint16_t *nidx_for_x(note_index_t *x, const clip_t *cl, uint32_t cct,
                                         uint32_t ep, int q, uint16_t *n_out) {
    (void)q;
    uint32_t tps = cl->ticks_per_step;
    uint32_t *st; uint16_t *ix; uint32_t nsec, icap;
    if (!tps || cl->cap <= SEQ_NB_STEPS) return NULL;       /* one section: the whole list */
    if (cl->ext) {
        st = cl->ix_start; ix = cl->ix_idx;
        nsec = (uint32_t)CLIP_IX_SECS(cl->cap); icap = (uint32_t)CLIP_IX_CAP(cl->cap);
    } else {
#if SEQ_NB_MAX > 1
        st = x->st_inl; ix = x->idx_inl; nsec = SEQ_NB_MAX; icap = SEQ_NB_CAP;
#else
        return NULL;
#endif
    }
    int arev = cl->playback_audio_reverse ? 1 : 0;
    uint32_t win_end = arev ? (uint32_t)(cl->loop_start + cl->length) * tps : 0;
    uint32_t ws = (uint32_t)cl->loop_start * tps;
    if (x->cl != cl || x->start != st || x->gen != g_ext_gen || x->epoch != ep || x->tps != tps
            || x->arev != arev || x->win_end != win_end || x->n != cl->note_count
            || x->win_start != ws || x->win_len != cl->length) {
        x->start = st; x->idx = ix; x->nsec = nsec; x->icap = icap; x->gen = g_ext_gen;
        x->win_len = cl->length;
        nidx_build(x, cl, ep, arev, win_end, ws);
    }
    if (x->whole) return NULL;
    uint32_t b = cct / ((uint32_t)SEQ_NB_STEPS * tps);
    if (b >= x->nsec) return NULL;
    *n_out = (uint16_t)(x->start[b + 1] - x->start[b]);
#ifdef SEQ_NB_VERIFY
    /* tests: the list keeps the notes' order (two on one tick play in it),
     * and every note a whole scan would match is in it */
    for (uint16_t k = 1; k < *n_out; k++)
        if (x->idx[x->start[b] + k - 1] >= x->idx[x->start[b] + k]) {
            fprintf(stderr, "SEQ_NB_VERIFY: section %u out of order at %u\n", (unsigned)b, (unsigned)k);
            abort();
        }
    for (uint16_t i = 0; i < cl->note_count; i++) {
        const note_t *n = &cl->notes[i];
        if (!n->active || note_audio_reverse_cmp_tick(n, cl, q) != cct) continue;
        uint16_t k;
        for (k = 0; k < *n_out && x->idx[x->start[b] + k] != i; k++) ;
        if (k == *n_out) {
            fprintf(stderr, "SEQ_NB_VERIFY: note %u (tick %u) missing from section %u at cct %u\n",
                    (unsigned)i, (unsigned)n->tick, (unsigned)b, (unsigned)cct);
            abort();
        }
    }
#endif
    return &x->idx[x->start[b]];
}
static inline const uint16_t *nidx_for(seq8_instance_t *inst, seq8_track_t *tr, const clip_t *cl,
                                       uint32_t cct, uint16_t *n_out) {
    return nidx_for_x(&tr->nidx, cl, cct, inst->note_epoch + inst->note_epoch_t[tr - inst->tracks],
                      tr->pfx.quantize, n_out);
}

/* Playback cycle length in steps for a given direction + style. Forward and
 * Backward = L. Pingpong Step = 2L-2 (endpoint plays once). Pingpong Audio =
 * 2L (endpoint plays twice, fugue-machine cycle). Returns L for degenerate
 * length < 2. */
static inline uint16_t playback_cycle_steps(uint8_t pdir, uint8_t audio_reverse, uint16_t length) {
    if (pdir == 2 || pdir == 3) {
        if (length < 2) return length;
        return audio_reverse ? (uint16_t)(2u * length) : (uint16_t)(2u * length - 2u);
    }
    return length;
}

/* Compute the output-cycle position(s) where a source note at `rel_tick`
 * (relative to the clip window) with `gate` ticks should audibly fire during
 * one playback cycle. Used by bake / Ableton export to lay out forward-baked
 * notes that mirror what live playback sounded like.
 *
 * Returns 0..2; fills positions_out[] with output ticks each in [0, cycle_ticks).
 * Forward / Backward: one position per note. Pingpong: 1-2 positions per note
 * (endpoints emit once; middle steps emit twice — one per half-cycle).
 *
 * Audio reverse style fires note-on at the note's END position with reversed
 * within-step micro-timing, so a note's audible "head" in reverse motion
 * lands at (note_end_step + reversed_micro_offset). */
/* `cap`: the steps a note's tick is read against (note_step's wrap). The bake
 * passes SEQ_STEPS, as it always has; Unroll passes the clip's own storage, so
 * a loop longer than 256 steps keeps its steps past 256. */
static int compute_emit_positions_cap(uint8_t pdir, uint8_t audio_reverse,
                                      uint16_t length, uint16_t tps, uint16_t cap,
                                      uint32_t rel_tick, uint32_t gate,
                                      uint32_t positions_out[2]) {
    if (length == 0 || tps == 0) return 0;
    /* Step index uses note_step-style rounding so a note recorded just below
     * a step boundary (e.g. tick 335 with tps=24, intended for step 14) maps
     * to its quantized step rather than the floor below. Without rounding the
     * descending-position math (2L-2-S, etc.) collides with the next-lower
     * step and the baked output ends up with two notes piled on the wrong
     * cycle slot. micro can be negative when the source tick rounded up. */
    uint16_t S      = note_step(rel_tick, cap, tps);
    int32_t  micro  = (int32_t)rel_tick - (int32_t)S * (int32_t)tps;
    uint32_t end_tick = rel_tick + gate;
    uint32_t win_end  = (uint32_t)length * tps;
    if (end_tick >= win_end) end_tick = win_end - 1u;
    uint16_t S_end   = note_step(end_tick, cap, tps);
    int32_t  micro_e = (int32_t)end_tick - (int32_t)S_end * (int32_t)tps;

    int count = 0;
    /* Helper macro: compute a position from a position-in-cycle (P) plus a
     * forward sub-step offset; clamp to >= 0 (signed-safe). */
    #define _POS_FWD(P, M) ((uint32_t)((int32_t)(P) * (int32_t)tps + (int32_t)(M) >= 0 \
                              ? (int32_t)(P) * (int32_t)tps + (int32_t)(M) : 0))
    /* Audio-reverse sub-step offset = (tps - 1 - micro_e). When micro_e < 0
     * (source rounded up), that becomes tps - 1 - (negative) > tps - 1 — we
     * fold it back into the next step's beginning. */
    #define _POS_REV(P, ME) ((uint32_t)((int32_t)(P) * (int32_t)tps + (int32_t)tps - 1 - (int32_t)(ME) >= 0 \
                              ? (int32_t)(P) * (int32_t)tps + (int32_t)tps - 1 - (int32_t)(ME) : 0))

    switch (pdir) {
    case 1: /* Backward */
        if (audio_reverse)
            positions_out[count++] = _POS_REV((int32_t)(length - 1u) - (int32_t)S_end, micro_e);
        else
            positions_out[count++] = _POS_FWD((int32_t)(length - 1u) - (int32_t)S, micro);
        break;
    case 2: /* Pingpong Forward */
        /* Ascending half — forward note-on at start (always). */
        positions_out[count++] = _POS_FWD((int32_t)S, micro);
        if (audio_reverse) {
            /* Cycle = 2L, endpoint repeats. Descending half: position = 2L-1-S_end. */
            positions_out[count++] = _POS_REV((int32_t)(2u * length - 1u) - (int32_t)S_end, micro_e);
        } else if (S > 0 && S < (uint16_t)(length - 1) && length >= 2) {
            /* Cycle = 2L-2, endpoint plays once. Only middle steps emit twice. */
            positions_out[count++] = _POS_FWD((int32_t)(2u * length - 2u) - (int32_t)S, micro);
        }
        break;
    case 3: /* Pingpong Backward */
        if (audio_reverse) {
            /* Descending first (0..L-1), ascending second (L..2L-1). */
            positions_out[count++] = _POS_REV((int32_t)(length - 1u) - (int32_t)S_end, micro_e);
            positions_out[count++] = _POS_FWD((int32_t)length + (int32_t)S, micro);
        } else {
            positions_out[count++] = _POS_FWD((int32_t)(length - 1u) - (int32_t)S, micro);
            if (S > 0 && S < (uint16_t)(length - 1) && length >= 2)
                positions_out[count++] = _POS_FWD((int32_t)(length - 1u) + (int32_t)S, micro);
        }
        break;
    case 0:
    default: /* Forward */
        positions_out[count++] = rel_tick;
        break;
    }
    #undef _POS_FWD
    #undef _POS_REV
    return count;
}
static int compute_bake_emit_positions(uint8_t pdir, uint8_t audio_reverse,
                                       uint16_t length, uint16_t tps,
                                       uint32_t rel_tick, uint32_t gate,
                                       uint32_t positions_out[2]) {
    return compute_emit_positions_cap(pdir, audio_reverse, length, tps, SEQ_STEPS, rel_tick, gate, positions_out);
}

/* ------------------------------------------------------------------ */
/* NOTE FX "Len" — pre-gate fixed note length                          */
/* ------------------------------------------------------------------ */
/* Len mode 0..8: 0=`--` passthrough, 1..8 = fixed multiples of tps.
 * Multipliers: .25, .50, .75, 1, 2, 4, 8, 16. Destructive Lgto is a
 * separate one-shot action (see apply_legato_to_clip). */
static const uint8_t LEN_TICK_NUM[9] = { 0, 1, 1, 3, 1, 2, 4, 8, 16 };
static const uint8_t LEN_TICK_DEN[9] = { 1, 4, 2, 4, 1, 1, 1, 1,  1 };

/* Resolve effective per-note gate (ticks) for step-playback paths
 * (live render + bake + Ableton export). Honors NOTE FX K5 Len +
 * K6 gate_time. No cycle awareness needed — Len is a position-
 * independent fixed multiplier. */
static inline uint32_t compute_effective_gate_ticks(
    uint16_t tps,
    uint16_t source_gate,
    uint8_t  len_mode,
    int      gate_time_pct)
{
    uint32_t base;
    if (len_mode == 0u || len_mode > 8u || tps == 0u) {
        base = (uint32_t)source_gate;
    } else {
        uint32_t num = (uint32_t)LEN_TICK_NUM[len_mode];
        uint32_t den = (uint32_t)LEN_TICK_DEN[len_mode];
        base = (num * (uint32_t)tps + den / 2u) / den;
    }
    if (base < 1u) base = 1u;
    uint32_t eff = (base * (uint32_t)gate_time_pct + 50u) / 100u;
    if (eff < 1u) eff = 1u;
    if (eff > 65535u) eff = 65535u;
    return eff;
}

/* Destructive legato: for each note in the loop window, set its gate to the
 * distance between this note's tick and the next note's tick in the window
 * (the window's end for the last note). Same-tick chord notes share one gate.
 * Notes outside [loop_start, loop_start + length) are not played, so they are
 * neither changed nor anyone's "next". */
static void apply_legato_to_clip(clip_t *cl) {
    if (cl->note_count == 0) return;
    uint16_t tps = cl->ticks_per_step ? cl->ticks_per_step : (uint16_t)TICKS_PER_STEP;
    uint32_t win_start = (uint32_t)cl->loop_start * tps;
    uint32_t win_end   = win_start + (uint32_t)cl->length * tps;
    uint16_t i, j;
    for (i = 0; i < cl->note_count; i++) {
        note_t *n = &cl->notes[i];
        if (!n->active) continue;
        if (n->tick < win_start || n->tick >= win_end) continue;
        /* every candidate below lies past n->tick, so inside the window */
        uint32_t next_tick = win_end;
        for (j = 0; j < cl->note_count; j++) {
            if (j == i) continue;
            note_t *m = &cl->notes[j];
            if (!m->active) continue;
            if (m->tick <= n->tick) continue;          /* skip same-tick chords + earlier notes */
            if (m->tick < next_tick) next_tick = m->tick;
        }
        if (next_tick <= n->tick) continue;            /* defensive */
        uint32_t new_gate = next_tick - n->tick;
        if (new_gate < 1u) new_gate = 1u;
        if (new_gate > 65535u) new_gate = 65535u;
        n->gate = (uint16_t)new_gate;
    }
    /* Rebuild step_gate[] mirror so step-edit displays + step-write paths
     * see the new gates. occ_dirty also flips for the occupancy bitmap. */
    clip_build_steps_from_notes(cl);
}

/* Audible cct: where the playhead is currently sounding in clip-tick space.
 *   Step style, or Forward / PP ascending half: tick_in_step counts forward
 *   within each step → cct = current_step*tps + tick_in_step.
 *   Audio style + reverse motion (Bwd always, PP descending half only):
 *   tick_in_step counts backward within each step → cct = current_step*tps
 *   + (tps - 1 - tick_in_step). This descends monotonically as time
 *   advances so when transport starts in Bwd-Audio the playhead lands at
 *   the clip's last tick (where the last step's note's END position is)
 *   and the first audible note fires immediately. */
static inline uint32_t playback_audible_cct(const clip_t *cl,
                                            uint16_t current_step,
                                            uint16_t tick_in_step) {
    uint16_t tps = cl->ticks_per_step;
    if (tps == 0) return (uint32_t)current_step;
    if (cl->playback_audio_reverse && clip_in_reverse_motion(cl))
        return (uint32_t)current_step * tps + (uint32_t)(tps - 1u - tick_in_step);
    return (uint32_t)current_step * tps + (uint32_t)tick_in_step;
}

/* ------------------------------------------------------------------ */
/* Core play effects processing                                         */
/* ------------------------------------------------------------------ */

static void arp_clear_runtime(arp_engine_t *a) {
    a->held_count          = 0;
    a->next_order          = 0;
    a->cyc_pos             = 0;
    a->ud_dir              = 1;
    a->cycle_step_count    = 0;
    a->random_used         = 0;
    a->step_pos            = 0;
    a->ticks_until_next    = 0;
    a->pending_first_note  = 0;
    a->pending_retrigger   = 0;
    a->sounding_active     = 0;
    a->sounding_pitch      = 0;
    a->gate_remaining      = 0;
    a->tail_active         = 0;
    a->tail_pitch          = 0;
    a->tail_remaining      = 0;
    a->master_anchor       = 0;
}

/* Reset cycle position only — NOT timing. Called when retrigger=1 sees a new
 * note enter the buffer or the active clip wraps. Resets which note plays next
 * (cyc_pos / ud_dir / cycle_step_count / random_used) but leaves the rate-grid
 * countdown (ticks_until_next / pending_first_note / master_anchor) intact, so
 * the next fire lands on the same beat it was already scheduled for. Without
 * this, every new pitch under retrigger=on zeroed the countdown and re-armed
 * a first-note wait — up to one rate-interval of silence per added pitch,
 * audible as stutters/pauses during rapid live chord changes. sync handles
 * absolute-grid alignment on the existing fire boundaries either way.
 *
 * master_tick arg retained for API stability (callers unchanged); intentionally
 * unused now. */
static void arp_retrigger(arp_engine_t *a, uint32_t master_tick) {
    (void)master_tick;
    a->cyc_pos          = 0;
    a->ud_dir           = 1;
    a->cycle_step_count = 0;
    a->random_used      = 0;
}

static void arp_init_defaults(arp_engine_t *a) {
    a->style     = 0;
    a->rate_idx  = ARP_RATE_DEFAULT;
    a->octaves   = 0;
    a->gate_pct  = 100;
    a->steps_mode = 1;
    a->retrigger = 1;
    int i;
    /* step_vel level: 0=off, 1=row0(min), 4=row3(full incoming). Default 4. */
    for (i = 0; i < 8; i++) a->step_vel[i] = 255;   /* Thru */
    /* step_int: per-step scale-degree offset -24..+24. Default 0. */
    for (i = 0; i < 8; i++) a->step_int[i] = 0;
    a->step_loop_len = 8;
    arp_clear_runtime(a);
}

/* Set all play effects parameters to neutral / passthrough. */
static void pfx_reset(play_fx_t *fx) {
    fx->octave_shift    = 0;
    fx->note_offset     = 0;
    fx->gate_time       = 100;
    fx->velocity_offset = 0;
    fx->octaver         = 0;
    fx->harmonize_1     = 0;
    fx->harmonize_2     = 0;
    fx->harmonize_3     = 0;
    fx->delay_time_idx  = DEFAULT_DELAY_TIME_IDX;
    fx->delay_level     = 0;
    fx->repeat_times    = 0;
    fx->fb_velocity     = 0;
    fx->fb_note         = 0;
    fx->fb_note_random      = 0;
    fx->fb_note_random_mode = 0;
    fx->fb_gate_time    = 0;
    fx->fb_clock        = 0;
    fx->delay_retrig    = 1;
    fx->quantize        = 0;
    fx->note_random      = 0;
    fx->note_random_mode = 2;     /* Walk, as clip_pfx_params_init */
    fx->note_random_walk = 0;
    arp_init_defaults(&fx->arp);
    memset(fx->pitch_refcount, 0, sizeof(fx->pitch_refcount));
}

/* Process a note-on through the chain. Sends immediate output via
 * pfx_send; queues delay repeats.
 *
 * SEQ ARP intercepts at pfx_send (last stage). All callers (sequencer,
 * live pad, external MIDI) flow through this function the same way; if
 * arp.on, the chain's emissions get captured into the arp's held buffer
 * and the arp re-emits the picked note via pfx_send with arp_emitting=1. */
/* Move every event of the queue matching (status, pitch, flag mask) and due
 * past `at` to `at`, after the events already there. Returns how many. */
static int pfx_q_pull(pfx_event_t *ev, int *n, uint8_t status, uint8_t pitch, uint8_t mask, int on, uint64_t at) {
    int i, moved = 0;
    for (i = 0; i < *n; i++) {
        if (!(ev[i].flags & mask) || ev[i].msg[0] != status || ev[i].msg[1] != pitch || ev[i].fire_at <= at) continue;
        if (on != (ev[i].msg[2] > 0)) continue;
        pfx_event_t e = ev[i];
        memmove(&ev[i], &ev[i + 1], (size_t)(*n - i - 1) * sizeof *ev);
        (*n)--;
        int lo = 0, hi = *n;                      /* back in, at `at`, after equal times */
        while (lo < hi) { int mid = (lo + hi) >> 1; if (ev[mid].fire_at <= at) lo = mid + 1; else hi = mid; }
        memmove(&ev[lo + 1], &ev[lo], (size_t)(*n - lo) * sizeof *ev);
        e.fire_at = at;
        ev[lo] = e;
        (*n)++;                                   /* lo <= i: those shifted were seen; go on from i + 1 */
        moved++;
    }
    return moved;
}

/* A note of `pitch` sounds at `at`. What a note of the pitch before it still
 * has queued past `at` comes forward to `at`, ahead of the new note-on, so it
 * cannot cut the new note short: its note-on held back by swing (the two
 * collide: the older one sounds first, for no time), then its off — given
 * past its swung note-on (PFX_EV_HELD: its length kept), its own plain
 * queued off (PFX_EV_OWN), or held back by swing (PFX_EV_BYPASS_SWING). Never an echo's off (unflagged): one moved
 * before its own on would leave the echo ringing. When the new note sounds
 * now, the caller then fires what is due, so all of it goes out first. */
static void pfx_offs_before(pfx_event_t *ev, int *n, uint8_t ch, uint8_t pitch, uint64_t at) {
    pfx_q_pull(ev, n, (uint8_t)(0x90 | ch), pitch, PFX_EV_BYPASS_SWING, 1, at);
    pfx_q_pull(ev, n, (uint8_t)(0x80 | ch), pitch, PFX_EV_HELD | PFX_EV_OWN | PFX_EV_BYPASS_SWING, 0, at);
}

/* DELAY Retrig, at a note-on: the echoes still queued are dropped. One that
 * has not sounded goes silently, with its off — queued with it, or due at its
 * note's end (that note's record, in rec[], forgets it) — so no off of an
 * echo that never played reaches a note sounding on its pitch, now or later.
 * One already sounding is cut: its off is returned in offs[] for the caller to
 * send now. What is not an echo stays: what swing holds back, a note's own
 * off. Returns how many offs; one cancelled has pitch 0xFF. */
static void rec_key_end(uint8_t key);   /* (seq8_record.c) */
static uint8_t pfx_retrig_pre[MAX_PFX_EVENTS];   /* (the recorder: which offs a leftover's echoes) */
static int pfx_retrig_drop(pfx_event_t *ev, int *n, pfx_active_t *const *rec, int nrec,
                           uint8_t (*offs)[2]) {
    struct { uint64_t at; uint8_t ch, pitch, waits; } on[MAX_PFX_EVENTS];
    int qi, k = 0, no = 0, nn = 0;
    for (qi = 0; qi < *n; qi++) {
        const pfx_event_t e = ev[qi];
        const uint8_t st = e.msg[0] & 0xF0;
        if (e.flags & (PFX_EV_BYPASS_SWING | PFX_EV_HELD | PFX_EV_OWN)) { ev[k++] = e; continue; }
        if (st == 0x80 || (st == 0x90 && e.msg[2] == 0)) {
            pfx_retrig_pre[no] = (e.flags & PFX_EV_PRE) != 0;
            offs[no][0] = (uint8_t)(0x80 | (e.msg[0] & 0x0F)); offs[no][1] = e.msg[1]; no++;
        } else if (st == 0x90) {
            on[nn].at = e.fire_at; on[nn].ch = e.msg[0] & 0x0F; on[nn].pitch = e.msg[1];
            on[nn].waits = (e.flags & PFX_EV_WAITS) != 0; nn++;
        }
    }
    *n = k;
    for (qi = 0; qi < nn; qi++) {
        int r, i, j, done = 0;
        /* its off not queued yet: its note, still held, forgets it */
        for (r = 0; r < nrec && on[qi].waits && !done; r++) {
            pfx_active_t *a = rec[r];
            if (a->channel != on[qi].ch) continue;
            for (i = 0; i < a->stored_repeat_count && !done; i++) {
                if (a->reps[i].fire_at != on[qi].at) continue;
                for (j = 0; j < a->reps[i].qn && !done; j++)
                    if ((a->reps[i].waits & (1u << j)) && a->reps[i].qpitch[j] == on[qi].pitch) {
                        a->reps[i].waits &= (uint8_t)~(1u << j);
                        done = 1;
                    }
            }
        }
        /* else its off is queued: that one goes too */
        for (j = 0; j < no && !done; j++)
            if (offs[j][1] == on[qi].pitch && (offs[j][0] & 0x0F) == on[qi].ch) { offs[j][1] = 0xFF; done = 1; }
    }
    return no;
}

static void pfx_note_on(seq8_instance_t *inst, seq8_track_t *tr,
                        uint8_t orig_note, uint8_t vel) {
    const uint8_t nsk = inst->note_skey;    /* (read once, whatever this call does) */
    const uint8_t nown = inst->note_own;
    inst->note_own = 0;
    const int ngn = inst->note_gen_n;
    uint8_t ngen[MAX_GEN_NOTES];
    memcpy(ngen, inst->note_gen, sizeof ngen);
    inst->note_skey = 0; inst->note_gen_n = 0;
    /* its key known: a live note's, or a written-in copy's (else a baked
     * copy's note is keyed on what it sounds: pfx_active_t.skey) */
    const int kknown = nsk || !song_track_baked(inst, (int)(tr - inst->tracks));
    /* A Slicer has no velocity (Josh, 2026-11-02: "no velocity modulation"):
     * every chop, played, sequenced or merged, enters at one level, so a DELAY
     * echo's level never follows how hard a pad was hit. */
    if (tr->pad_mode == PAD_MODE_SLICER) vel = SEQ_VEL;
    /* The same pitch still ringing from the last song section ends here, so
     * its later note-off cannot close this note. A module's own output coming
     * back is not the note the list holds. */
    if (tr->carry_count && !inst->post_returning && kknown) song_carry_end_pitch(inst, tr, orig_note);
    /* POST: the module first; what it makes comes back here (post_handback). */
    if (post_takes(inst, tr)) { post_raw_on(inst, tr, orig_note, vel); return; }
    play_fx_t   *fx  = &tr->pfx;
    uint8_t      ch  = tr->channel;
    uint64_t     now = fx->sample_counter;
    pfx_active_t *an = &fx->active_notes[orig_note];
    int t_idx = (int)(tr - inst->tracks);

    /* Conductor drives the live transpose offset from its OWN played note —
     * but from the POST-NOTE-FX pitch (gen[0]), not the raw orig_note, so the
     * Conductor's slimmed NOTE FX bank (Octave/Offset/Random) shapes the note
     * BEFORE the responder offset is derived. The offset SET is deferred until
     * after pfx_build_gen_notes fills gen[] (below). Held count is bumped here
     * so on/off counting is unaffected; it handles legato overlap (monophonic
     * conductor → 0/1). Covers BOTH sequenced (sequencer → pfx_note_on) and
     * live-pad (live_note_on → pfx_note_on) input, since both flow here. The
     * conductor's own gen/emit still runs but is suppressed at pfx_emit. */
    int _is_conductor = (t_idx == inst->conductor_track &&
                         tr->pad_mode == PAD_MODE_CONDUCT);
    if (_is_conductor) inst->conductor_held++;

    int v = clamp_i((int)vel + fx->velocity_offset, 1, 127);

    /* Conductor is scale-aware (NOTE FX Offset/Random apply as scale degrees
     * when global Scale-Aware is on); melodic-scale tracks likewise. Octave is
     * ×12 inside pfx_build_gen_notes regardless. */
    int is_scale_aware = inst->scale_aware &&
        (tr->pad_mode == PAD_MODE_MELODIC_SCALE || tr->pad_mode == PAD_MODE_CONDUCT);
    uint8_t gen[MAX_GEN_NOTES];
    int gc = pfx_build_gen_notes(inst, is_scale_aware, fx, (int)orig_note,
                                 (int)tr->transpose, gen);
    if (ngn > 0) {                               /* a written-in strike: its own pitches (the track's transpose live) */
        gc = 0;
        for (int q = 0; q < ngn && gc < MAX_GEN_NOTES; q++) {
            uint8_t one[MAX_GEN_NOTES];
            if (pfx_build_gen_notes(inst, is_scale_aware, fx, (int)ngen[q], (int)tr->transpose, one) > 0) gen[gc++] = one[0];
        }
        if (!gc) gen[gc++] = orig_note;
    }

    /* Conductor offset from the post-NOTE-FX primary pitch. gen[1+] harmonies
     * are irrelevant for the conductor (its own emit is suppressed). */
    if (_is_conductor)
        conductor_set_offset_from_note(inst, (int)gen[0]);

    /* Conductor responder transpose ("Next"): apply the conductor offset to
     * each gen[] note (primary + harmonies) HERE — before the record is stored
     * and before any on/off is emitted — so the on, every future off (read from
     * an->gen_notes), and the retrigger-guard release all use the SAME pitch.
     * Captured at note-on; the note keeps this pitch for its whole life even if
     * the conductor offset changes later (off matches on → no stuck notes).
     * Non-destructive: clip note data untouched; only transient gen[] shifts.
     * SEQ ARP and the global looper follow the conductor automatically and
     * correctly: this transpose runs BEFORE the gen[] notes are handed to
     * pfx_send, which is exactly where SEQ ARP captures into held_pitch[] and
     * where the looper records (post-arp emit). So both see already-transposed
     * pitches. The shift is sampled ONCE here, at the moment the note enters
     * the chain, and frozen for that note's life — a held arp note or a looped
     * recording does NOT dynamically re-pitch as the conductor moves later.
     * That freeze is intentional (matches on/off pairing; a loop is a frozen
     * recording), not a gap. */
    conductor_transpose_gen(inst, t_idx, gen, gc);

    /* ...and one still ringing from a BAKED region, or ringing into one, ends
     * here when this note sounds its pitch (song_carry_end_out). */
    /* its key, as a carried note matches it (pfx_active_t.skey) */
    const uint16_t skey = kknown ? (uint16_t)(0x100 | (orig_note & 0x7F)) : 0;
    /* (a written-in copy's echo or arpeggio note ends nothing: live it came
     * out of the queue or the arpeggiator, past these rules) */
    if (tr->carry_count && !inst->post_returning && !nown) {
        song_carry_end_out(inst, tr, gen, gc, skey);
        if (an->active) song_carry_rekey(inst, tr, orig_note);   /* (a carried note of this key it did not end) */
    }

    /* Retrigger guard: if this note is already active, clean up first. */
    if (an->active) {
        const uint8_t rpk = inst->rec_pre;
        const uint16_t rok = inst->rec_off;
        if (inst->rec_on) {                /* (the recorder: the note's own, as its off) */
            inst->rec_pre = an->pre; inst->rec_off = (uint16_t)(1u << 8 | orig_note);
            if (tr == &inst->tracks[inst->rec_t]) rec_key_end(orig_note);
        }
        uint8_t off_s = (uint8_t)(0x80 | an->channel);
        int i;
        for (i = 0; i < an->gen_count; i++)
            pfx_send(fx, off_s, an->gen_notes[i], 0);
        /* ⚠ ...and its delay echoes, as a note-off would. The record is
         * overwritten below, and an echo's note-off is only ever scheduled
         * from THIS record when the note ends (pfx_sched_delay_offs). Without
         * this, echoes that had already sounded never got their offs: the
         * output refcount stayed up, later hits on the pitch were dropped,
         * and the synth held the note until a panic (2026-10-04 review). With
         * delay_retrig on, the drain below sends these at once. */
        pfx_sched_delay_offs(fx, an, an->on_time,
                             an->gate_override_smp ? an->gate_override_smp
                                                   : pfx_gate_smp(inst, tr));
        an->active = 0;   /* ended: its echoes' offs are queued, not waiting on it */
        inst->rec_pre = rpk; inst->rec_off = rok;
    }

    /* Delay retrig: when enabled, a new note-on drops in-flight delay echoes,
     * so the prior tail doesn't pile on top of the new note's repeats: one
     * not yet sounded goes silently, one sounding is cut now
     * (pfx_retrig_drop). It used to send an off for every queued event: an
     * echo that never played took a note of its pitch with it — a chord kept
     * only its last note, a held note ended at the next one, and the off due
     * at a dropped echo's note end cut a later note.
     * A note's own queued off stays too. Runs BEFORE the new note's immediate
     * emission below so we don't silence what we're about to play. */
    /* ⚠⚠ SWING SHARES THIS QUEUE. Swing parks off-beat note-ons and note-offs
     * here too (PFX_EV_BYPASS_SWING); they are not echoes, so they STAY. The
     * old drain zeroed the whole ring AFTER sending its offs through pfx_send,
     * where swing re-queued them into that very ring — so on a swung track
     * every note-on deleted the parked note-offs (stuck notes) and the parked
     * note-ons of other notes (most of a pattern went silent), and
     * delay_retrig is on by default (Josh, 2026-09-30: mngk, 22% swing). The
     * offs are collected first and the ring compacted BEFORE they are sent,
     * so a re-queued off lands in the kept ring, on the swing grid. */
    /* A chord is one strike: its notes do not drop each other's echoes. The
     * first of them dropped what was older; a note already struck at this
     * same instant means this is not the first (it used to leave a chord
     * echoing only its last note). */
    int chord = 0;
    if (fx->delay_retrig && fx->event_count > 0) {
        int p;
        for (p = 0; p < 128 && !chord; p++)
            chord = fx->active_notes[p].active && fx->active_notes[p].on_time == now && &fx->active_notes[p] != an;
    }
    if (fx->delay_retrig && fx->event_count > 0 && !chord) {
        uint8_t offs[MAX_PFX_EVENTS][2];
        pfx_active_t *rec[128];
        int qi, nrec = 0, p;
        for (p = 0; p < 128; p++) if (fx->active_notes[p].active) rec[nrec++] = &fx->active_notes[p];
        const int no = pfx_retrig_drop(fx->events, &fx->event_count, rec, nrec, offs);
        const uint8_t rpk = inst->rec_pre;
        const uint16_t rok = inst->rec_off;
        if (inst->rec_on) inst->rec_off = 0;
        for (qi = 0; qi < no; qi++) {
            if (offs[qi][1] == 0xFF) continue;
            if (inst->rec_on) inst->rec_pre = pfx_retrig_pre[qi];
            /* Behind its own parked note-on, if one is kept; bypass-flagged
             * like it, and pfx_q_insert puts it AFTER equal times. The ring
             * cannot be full here: what is kept plus these is at most the
             * old count. */
            uint64_t at = pfx_parked_on_at(fx->events, fx->event_count, (uint8_t)(offs[qi][0] & 0x0F), offs[qi][1]);
            if (at) pfx_q_insert(fx, at, offs[qi][0], offs[qi][1], 0, PFX_EV_BYPASS_SWING);
            else    pfx_send(fx, offs[qi][0], offs[qi][1], 0);
        }
        inst->rec_pre = rpk; inst->rec_off = rok;
    }

    /* Store active-note record. */
    memset(an, 0, sizeof(pfx_active_t));
    an->active        = 1;
    an->channel       = ch;
    an->on_time       = now;
    an->on_delay      = groove_note_park(inst, (int)fx->track_idx);
    an->orig_velocity = (uint8_t)v;
    an->gen_count     = gc;
    an->skey          = skey;
    an->pre           = inst->rec_on ? inst->rec_pre : 0;
    memcpy(an->gen_notes, gen, (size_t)gc);
    pfx_cond_stamp(inst, an);   /* A1-stamp */

    double sp    = pfx_spc(inst, tr);
    uint8_t on_s = (uint8_t)(0x90 | ch);

    /* Immediate note-ons — after any off of the pitch still queued past
     * where this one sounds is brought forward (pfx_offs_before). */
    int i;
    {
        /* not when SEQ ARP takes the note: it does not sound itself, and
         * what is queued of its pitch is the arp's own output — left alone */
        const int arp_takes = fx->arp.style != 0 && !pad_mode_sampled(tr->pad_mode) && !arp_absorbs(fx);
        const uint64_t sounds = now + ((inst->emit_bypass_swing || inst->in_queue_drain) ? 0
                                       : groove_park_now(inst, (int)fx->track_idx));
        if (!arp_takes)
            for (i = 0; i < gc; i++) pfx_offs_before(fx->events, &fx->event_count, ch, gen[i], sounds);
        else
            /* the arp holds the note from now: an older note's own off of the
             * pitch still queued goes first, or it would take this one out of
             * the arp (a chord held to the loop's end lost its restruck notes) */
            for (i = 0; i < gc; i++) {
                int e = 0;
                while (e < fx->event_count) {
                    pfx_event_t *q = &fx->events[e];
                    if ((q->flags & PFX_EV_OWN) && q->msg[0] == (uint8_t)(0x80 | ch) && q->msg[1] == gen[i]) {
                        memmove(q, q + 1, (size_t)(fx->event_count - e - 1) * sizeof *q);
                        fx->event_count--;
                        pfx_send(fx, (uint8_t)(0x80 | ch), gen[i], 0);
                    } else e++;
                }
            }
        /* sounding now: what is already due goes out first, in time order
         * (a moved off, an older note-on parked to this instant) — never
         * from inside a drain, which would re-enter it */
        if (sounds <= now && !inst->in_queue_drain && !arp_takes) pfx_q_fire(fx, now);
    }
    inst->rec_tag = skey;                /* (the recorder: struck by its key, as playback keys it) */
    for (i = 0; i < gc; i++)
        pfx_send(fx, on_s, gen[i], (uint8_t)v);
    inst->rec_tag = 0;
    /* held back by swing or a groove slot? Its own parked note-on — the one
     * just queued, at now + the park — not another note's of the pitch */
    if (gc > 0 && g_inst && !inst->emit_bypass_swing && !inst->in_queue_drain
            && !(fx->arp.style != 0 && !pad_mode_sampled(tr->pad_mode) && !arp_absorbs(fx))) {   /* SEQ ARP took it: nothing of its own parked */
        const uint64_t want = now + groove_park_now(inst, (int)fx->track_idx);
        const uint64_t at = pfx_parked_on_at(fx->events, fx->event_count, ch, gen[0]);
        if (want > now && at == want) an->on_park_at = at;
    }

    /* Delay repeats (note-ons only; note-offs scheduled at note-off time). */
    pfx_sched_delay_ons(inst, is_scale_aware, fx, an, now, sp);

    /* Print mode: capture primary output note and velocity into active clip. */
    if (inst->printing) {
        clip_t *cl = &tr->clips[tr->active_clip];
        cl->step_notes[tr->current_step][0] = gen[0];
        cl->step_note_count[tr->current_step] = 1;
        cl->step_vel[tr->current_step]  = (uint8_t)v;
    }
}

/* When the conductor offset changes, retrigger sounding notes on responder
 * tracks set to "Now" (cond_when==1) at the new pitch, preserving remaining
 * gate. "Next" tracks (cond_when==0) are left untouched. Call once per tick
 * AFTER the conductor offset for this tick is settled.
 *
 * Notes: pfx_build_gen_notes is deterministic given fx params EXCEPT for NOTE
 * FX Random, which RE-ROLLS on rebuild — acceptable for a retrigger. Delay
 * echoes already in flight are not re-pitched (edge). Non-destructive: only
 * transient active-note records + MIDI; clip data untouched. */
static void conductor_apply_now_retrigger(seq8_instance_t *inst) {
    if (inst->conductor_off_deg  == inst->conductor_off_deg_prev &&
        inst->conductor_off_semi == inst->conductor_off_semi_prev &&
        inst->conductor_sounding == inst->conductor_sounding_prev) return;
    inst->conductor_off_deg_prev  = inst->conductor_off_deg;
    inst->conductor_off_semi_prev = inst->conductor_off_semi;
    inst->conductor_sounding_prev = inst->conductor_sounding;
    if (inst->conductor_track < 0) return;
    seq8_track_t *cnd = &inst->tracks[inst->conductor_track];
    clip_t *cc = &cnd->clips[cnd->active_clip];
    int t;
    for (t = 0; t < NUM_TRACKS; t++) {
        if (t == inst->conductor_track) continue;
        seq8_track_t *tr = &inst->tracks[t];
        if (tr->pad_mode != PAD_MODE_MELODIC_SCALE) continue;
        if (cc->cond_when[t] != 1) continue;        /* Now only */
        play_fx_t *fx = &tr->pfx;
        int p;
        for (p = 0; p < 128; p++) {
            pfx_active_t *an = &fx->active_notes[p];
            if (!an->active) continue;
            /* Already at this shift (born this tick, after the Conductor
             * played it): one note-on per tick, never a second. */
            if (an->cond_snd == inst->conductor_sounding &&
                an->cond_deg == inst->conductor_off_deg &&
                an->cond_semi == inst->conductor_off_semi) continue;   /* A1-now-once */
            uint8_t off_s = (uint8_t)(0x80 | an->channel);
            uint8_t on_s  = (uint8_t)(0x90 | an->channel);
            int i;
            /* off the OLD (currently-sounding) transposed gen */
            for (i = 0; i < an->gen_count; i++)
                pfx_send(fx, off_s, an->gen_notes[i], 0);
            /* rebuild this note's gen from its orig pitch p (NOTE FX) +
             * new conductor offset */
            int is_sa = inst->scale_aware &&
                        (tr->pad_mode == PAD_MODE_MELODIC_SCALE);
            uint8_t gen[MAX_GEN_NOTES];
            int gc = pfx_build_gen_notes(inst, is_sa, fx, p, (int)tr->transpose, gen);
            conductor_transpose_gen(inst, t, gen, gc);
            /* on the NEW transposed gen at the note's original velocity */
            for (i = 0; i < gc; i++)
                pfx_send(fx, on_s, gen[i], an->orig_velocity);
            /* update the record so the eventual gate-off matches the new pitch */
            an->gen_count = gc;
            memcpy(an->gen_notes, gen, (size_t)gc);
            pfx_cond_stamp(inst, an);   /* A1-restamp */
        }
    }
}

/* Process a note-off. Sends/queues note-offs for harmony copies and all
 * delay repeat echoes. Echoes never re-enter the chain. SEQ ARP captures
 * each emitted note-off via pfx_send, mirroring the note-on flow. */
static void pfx_note_off_in(seq8_instance_t *inst, seq8_track_t *tr, uint8_t orig_note);
static void pfx_note_off(seq8_instance_t *inst, seq8_track_t *tr, uint8_t orig_note) {
    /* (the recorder: a note's off is its own, before the span or in it) */
    const uint8_t rpk = inst->rec_pre;
    const uint16_t rok = inst->rec_off;
    if (inst->rec_on && orig_note < 128) {
        inst->rec_pre = tr->pfx.active_notes[orig_note].pre; inst->rec_off = (uint16_t)(1u << 8 | orig_note);
        if (tr->pfx.active_notes[orig_note].active && tr == &inst->tracks[inst->rec_t]) rec_key_end(orig_note);
    }
    pfx_note_off_in(inst, tr, orig_note);
    inst->rec_pre = rpk; inst->rec_off = rok;
}
static void pfx_note_off_in(seq8_instance_t *inst, seq8_track_t *tr,
                            uint8_t orig_note) {
    /* POST: a note the module has gets its off there, at its gate's end. A
     * pitch it does not have is one of the module's own, coming back. */
    if (post_takes(inst, tr) && orig_note < 128 && tr->post.held[orig_note]) {
        post_raw_off(tr, orig_note, tr->post.gate[orig_note] ? tr->post.gate[orig_note]
                                                             : pfx_gate_smp(inst, tr));
        return;
    }
    play_fx_t   *fx  = &tr->pfx;
    pfx_active_t *an = &fx->active_notes[orig_note];

    /* Conductor release: drop the live offset when the last held note ends. */
    if ((int)(tr - inst->tracks) == inst->conductor_track &&
            tr->pad_mode == PAD_MODE_CONDUCT) {
        if (inst->conductor_held > 0) inst->conductor_held--;
        /* CdLk Lock (sample-and-hold): keep the offset held through the gap;
         * only the next conductor note-on overwrites it. Off = gate-hold:
         * clear at held==0 (original behavior). Mute still snaps to zero
         * unconditionally (per-tick safety in render_block). */
        if (inst->conductor_held == 0 &&
                !tr->clips[tr->active_clip].cond_lock)
            conductor_clear_offset(inst);
    }

    if (!an->active) return;

    uint64_t now      = fx->sample_counter;
    uint64_t gate_smp = an->gate_override_smp ? an->gate_override_smp
                                              : pfx_gate_smp(inst, tr);
    uint64_t off_time = an->on_time + gate_smp;
    uint8_t  off_s    = (uint8_t)(0x80 | an->channel);

    /* The two swings: the note-off takes the delay of the step it lands on,
     * as it always has. A table groove: it takes its own note-on's delay. */
    int      keep = (g_inst && g_inst->groove.kind == GROOVE_TABLE);
    uint64_t held = keep ? g_inst->swing_step_delay : 0;
    uint8_t  held_x = keep ? g_inst->park_explicit : 0;
    if (keep) { g_inst->swing_step_delay = an->on_delay; g_inst->park_explicit = 1; }
    int i;
    for (i = 0; i < an->gen_count; i++) {
        if (off_time <= now && an->on_park_at > now) {
            /* due now, its note-on still held back: its length from there */
            pfx_q_insert(fx, an->on_park_at + gate_smp, off_s, an->gen_notes[i], 0, PFX_EV_HELD);
        } else if (off_time <= now) {
            pfx_send(fx, off_s, an->gen_notes[i], 0);
        } else {
            uint64_t ft = off_time + (keep ? an->on_delay
                                      : swing_offset_for_fire_at(g_inst, (int)fx->track_idx, now, off_time));
            /* Never before its own note-on, still held back by swing: a short
             * note late in a swung step whose off lands in the next, on-time
             * one went out off-first and rang on (pfx_send's guard does not
             * see a queued off — it fires from the drain). It keeps its
             * length from where its note-on sounds; a next note of the pitch
             * struck sooner brings it forward (pfx_offs_before). */
            uint8_t fl = (uint8_t)((keep ? PFX_EV_KEEP : 0) | PFX_EV_OWN);
            if (an->on_park_at && ft <= an->on_park_at) { ft = an->on_park_at + gate_smp; fl |= PFX_EV_HELD; }
            pfx_q_insert(fx, ft, off_s, an->gen_notes[i], 0, fl);
        }
    }
    if (keep) { g_inst->swing_step_delay = held; g_inst->park_explicit = held_x; }

    pfx_sched_delay_offs(fx, an, an->on_time, gate_smp);
    an->active = 0;
}

/* Immediate note-off for live pad releases — bypasses gate_smp minimum.
 * gate_smp is a sequencer concept (note rings for its step duration); pads
 * should stop the moment the finger lifts regardless of how long gate_time is. */
static void pfx_note_off_imm_in(seq8_instance_t *inst, seq8_track_t *tr, uint8_t orig_note);
static void pfx_note_off_imm(seq8_instance_t *inst, seq8_track_t *tr, uint8_t orig_note) {
    const uint8_t rpk = inst->rec_pre;
    const uint16_t rok = inst->rec_off;
    if (inst->rec_on && orig_note < 128) {
        inst->rec_pre = tr->pfx.active_notes[orig_note].pre; inst->rec_off = (uint16_t)(1u << 8 | orig_note);
        if (tr->pfx.active_notes[orig_note].active && tr == &inst->tracks[inst->rec_t]) rec_key_end(orig_note);
    }
    pfx_note_off_imm_in(inst, tr, orig_note);
    inst->rec_pre = rpk; inst->rec_off = rok;
}
static void pfx_note_off_imm_in(seq8_instance_t *inst, seq8_track_t *tr,
                                uint8_t orig_note) {
    if (post_takes(inst, tr) && orig_note < 128 && tr->post.held[orig_note]) {
        post_raw_off(tr, orig_note, 0);
        return;
    }
    play_fx_t   *fx  = &tr->pfx;
    pfx_active_t *an = &fx->active_notes[orig_note];

    /* Conductor release: drop the live offset when the last held note ends. */
    if ((int)(tr - inst->tracks) == inst->conductor_track &&
            tr->pad_mode == PAD_MODE_CONDUCT) {
        if (inst->conductor_held > 0) inst->conductor_held--;
        /* CdLk Lock (sample-and-hold): keep the offset held through the gap;
         * only the next conductor note-on overwrites it. Off = gate-hold:
         * clear at held==0 (original behavior). Mute still snaps to zero
         * unconditionally (per-tick safety in render_block). */
        if (inst->conductor_held == 0 &&
                !tr->clips[tr->active_clip].cond_lock)
            conductor_clear_offset(inst);
    }

    if (!an->active) return;

    uint64_t now     = fx->sample_counter;
    uint8_t  off_s   = (uint8_t)(0x80 | an->channel);

    int i;
    for (i = 0; i < an->gen_count; i++)
        pfx_send(fx, off_s, an->gen_notes[i], 0);

    pfx_sched_delay_offs(fx, an, an->on_time, pfx_gate_smp(inst, tr));
    an->active = 0;
    (void)now;
}

/* LOAD-BEARING SPACING: the spacing around these cold-path includes is part of
 * the phase-3 re-runnable gate — the split is proven by the preprocessed TU
 * being byte-identical pre/post (`clang -E -P`). The two includes are back-to-
 * back (NO blank between them, like the phase-2 bake/convert pair); adding one
 * shifts the -E -P output. Do not tidy. */
#include "seq8_drum.c"
#include "seq8_audio.c"
#include "seq8_arp.c"

/* Send what the lead held and is now due, in the order it was held (every
 * held message, so a note-off never overtakes its note-on). all = 1 sends
 * everything at once: the clock went to following Move's, or a panic / stop
 * that bypasses the emit paths must not be followed by notes held from
 * before it. drop_ons = 1 drops the held note-ons instead (their offs still
 * go, harmless when the on never did). */
static void lead_drain(seq8_instance_t *inst, int all, int drop_ons) {
    if (!lead_active(inst)) all = 1;
    inst->lead_draining = 1;
    while (inst->lead_tail != inst->lead_head) {
        const lead_ev_t *e = &inst->lead_q[inst->lead_tail & (LEAD_RING - 1)];
        if (!all && (int32_t)(e->due - inst->block_count) > 0) break;
        inst->lead_tail++;
        if (e->kind == LEAD_PARAM) {
            lead_pa_t *p = &inst->lead_pa[e->aux & (LEAD_PA_RING - 1)];
            inst->lead_pa_tail++;
            if (!(g_ext && g_ext->set_slot_param && g_ext->set_slot_param((int)p->slot, p->key, p->value)))
                pa_ring_push(inst, p->target, p->val);
            continue;
        }
        if (e->kind == LEAD_CLOCK) {
            if (e->track) clock_send_raw(inst, e->st);
            else          slot_clock_send(e->st);
            continue;
        }
        if (drop_ons && (e->st & 0xF0) == 0x90 && e->d2 > 0) continue;
        if (e->track >= NUM_TRACKS) continue;
        if (e->kind == LEAD_POST) {
            post_raw_send_now(&inst->tracks[e->track], e->st, e->d1, e->d2);
        } else if (e->kind == LEAD_DRUM) {
            if (e->lane < DRUM_LANES)
                drum_pfx_emit_now(&inst->tracks[e->track].drum_lane_pfx[e->lane], e->st, e->d1, e->d2);
        } else {
            pfx_emit_now(&inst->tracks[e->track].pfx, e->st, e->d1, e->d2);
        }
    }
    inst->lead_draining = 0;
}

/* ------------------------------------------------------------------ */
/* TRACK ARP engine (per-track, live-input first stage)               */
/* ------------------------------------------------------------------ */

static void tarp_init_defaults(seq8_track_t *tr) {
    tr->tarp_on    = 0;
    tr->tarp_latch = 0;
    tr->tarp_sync  = 1;
    arp_init_defaults(&tr->tarp);
    tr->tarp.style     = 0; /* 0=Off; style drives tarp_on */
    tr->tarp.retrigger = 0; /* TARP default off; arp_init_defaults sets 1 */
}

static void drum_repeat_init_defaults(seq8_track_t *tr) {
    int l, s;
    for (l = 0; l < DRUM_LANES; l++) {
        tr->drum_repeat_gate[l]      = 0xFF;
        tr->drum_repeat_gate_len[l]  = 8;
        tr->drum_repeat2_rate_idx[l] = 2; /* 1/8 default */
        for (s = 0; s < 8; s++) {
            tr->drum_repeat_vel_scale[l][s] = 255;   /* Thru */
            tr->drum_repeat_nudge[l][s]     = 0;
        }
    }
}

/* Silence TRACK ARP sounding note (via immediate note-off through the chain)
 * and reset runtime state. */
/* CAPTURE TAKES WHAT LIVE ARP PLAYS, NOT WHAT FEEDS IT (Josh, 2026-10-09:
 * "capture doesn't actually capture the arpeggiated notes, just what the pads
 * play"). Record already works that way -- tarp_fire_step writes the arp's own
 * notes into the clip -- and Capture is Record after the fact, so it has to
 * agree. With the arp on, the ring is fed from the arp's note-ons and the
 * moments its notes end (the four places that clear sounding_active), and
 * live_note_on/off stop feeding it the held pads. */
static void tarp_capture_off(seq8_instance_t *inst, seq8_track_t *tr, uint8_t pitch) {
    capture_push(inst, tr, CAP_EV_NOTE_OFF, pitch, 0);
}

/* End a LIVE ARP note now: Capture's off, then the chain's. */
static void tarp_note_end(seq8_instance_t *inst, seq8_track_t *tr, uint8_t pitch) {
    tarp_capture_off(inst, tr, pitch);
    pfx_note_off_imm(inst, tr, pitch);
}

/* End every LIVE ARP note still sounding: the current one and, with gate
 * above 100 %, the previous one's tail. */
static void tarp_end_all(seq8_instance_t *inst, seq8_track_t *tr) {
    arp_engine_t *a = &tr->tarp;
    if (a->tail_active) {
        tarp_note_end(inst, tr, a->tail_pitch);
        a->tail_active = 0;
    }
    if (a->sounding_active) {
        tarp_note_end(inst, tr, a->sounding_pitch);
        a->sounding_active = 0;
    }
}

static void tarp_silence(seq8_instance_t *inst, seq8_track_t *tr) {
    arp_engine_t *a = &tr->tarp;
    tarp_end_all(inst, tr);
    if (tr->tarp_latch) {
        /* Preserve held buffer so TARP resumes on next transport start */
        a->sounding_pitch     = 0;
        a->gate_remaining     = 0;
        a->ticks_until_next   = 0;
        a->pending_first_note = 0;
        a->pending_retrigger  = 0;
        a->master_anchor      = 0;
    } else {
        arp_clear_runtime(a);
        tr->tarp_physical = 0;
    }
}

/* The last pad let go (latch off): the arp stops, but the note it is playing
 * ends at its gate, as every arp note does (ruled 2026-12-11) — tarp_tick
 * counts the gate and the tail down with nothing held. What else ends one
 * early still does: the next chord's first note (tarp_fire_step), and every
 * silence (stop, mute, clip switch, arp off) through tarp_silence. */
static void tarp_release(seq8_instance_t *inst, seq8_track_t *tr) {
    arp_engine_t *a = &tr->tarp;
    const uint8_t  s_on = a->sounding_active, s_p = a->sounding_pitch;
    const uint32_t s_g  = a->gate_remaining;
    const uint8_t  t_on = a->tail_active, t_p = a->tail_pitch;
    const uint32_t t_g  = a->tail_remaining;
    (void)inst;
    arp_clear_runtime(a);
    a->sounding_active = s_on; a->sounding_pitch = s_p; a->gate_remaining = s_g;
    a->tail_active     = t_on; a->tail_pitch     = t_p; a->tail_remaining = t_g;
    tr->tarp_physical = 0;
}

/* Drop latched (non-physical) entries from TARP held buffer. If nothing is
 * physically held afterward, fall through to full silence. Used by both
 * tarp_latch=0 and the explicit tarp_clear_latched user shortcut. */
static void tarp_drop_latched(seq8_instance_t *inst, seq8_track_t *tr) {
    arp_engine_t *a = &tr->tarp;
    int w = 0, r;
    for (r = 0; r < a->held_count; r++) {
        if (a->held_physical[r]) {
            if (w != r) {
                a->held_pitch[w]    = a->held_pitch[r];
                a->held_vel[w]      = a->held_vel[r];
                a->held_order[w]    = a->held_order[r];
                a->held_physical[w] = a->held_physical[r];
                a->held_refs[w]     = a->held_refs[r];
            }
            w++;
        }
    }
    for (r = w; r < a->held_count; r++) {
        a->held_pitch[r]    = 0;
        a->held_vel[r]      = 0;
        a->held_order[r]    = 0;
        a->held_physical[r] = 0;
        a->held_refs[r]     = 0;
    }
    a->held_count = (uint8_t)w;

    if (a->held_count == 0) {
        /* No physical pads → full silence via tarp_silence; with latch=1 the
         * tarp_silence branch resets runtime but keeps the (now empty) buffer
         * so the engine sits idle until the user plays a new chord. */
        tarp_silence(inst, tr);
    } else {
        /* Physical pads remain → silence current sounding note;
         * tarp_tick re-fires from the compacted buffer next tick. */
        tarp_end_all(inst, tr);
        a->sounding_pitch     = 0;
        a->gate_remaining     = 0;
        a->ticks_until_next   = 0;
        a->pending_first_note = 1;
        a->pending_retrigger  = 0;
        a->master_anchor      = 0;
        a->cyc_pos            = 0;
        a->cycle_step_count   = 0;
        a->random_used        = 0;
    }
}

/* Resolve effective input velocity for a track.
 * 0=Live (pass raw), 1-127=fixed absolute. */
static int effective_vel(seq8_track_t *tr, int raw_vel) {
    if (tr->track_vel_override > 0) return (int)tr->track_vel_override;
    return raw_vel;
}

/* Phase 1 / Bundle 2C: Rpt1 engine entry points, extracted from the
 * tN_drum_repeat_{start,stop,lane} set_param handlers so on_midi's
 * drum_pad_event can drive the engine directly on the audio thread.
 * Both paths (set_param + on_midi) share these so behavior stays in
 * one place. Stock Schwung reaches them via the set_param handlers
 * (JS still pushes those keys on stock); patched Schwung reaches them
 * via on_midi (JS pushes are PHASE-1-gated dead).
 *
 * `drum_repeat_latched` bit lifecycle (read by drum_pad_event for
 * unlatch-tap detection):
 *   SET    by JS edge push tN_drum_repeat_latched 1 on Loop-held start
 *   CLEAR  by drum_repeat_stop_internal (engine off → bit must drop)
 *   NEVER  touched inside drum_repeat_start_internal — host drains
 *          set_params before on_midi, so the latched=1 from THIS press
 *          would already be in tr->drum_repeat_latched at entry; a
 *          defensive clear would stomp it. JS is authoritative: pushes
 *          0 OR 1 on every rate-pad press (`if (loopHeld) push 1 else push 0`).
 * drum_repeat_tick contains an invariant check that warns if
 * latched=1 with active=0 && pending=0 (phantom latch). */
static void drum_repeat_start_internal(seq8_instance_t *inst, seq8_track_t *tr,
                                       int lane, int rate_idx, int vel) {
    lane     = clamp_i(lane,     0, DRUM_LANES - 1);
    rate_idx = clamp_i(rate_idx, 0, 7);
    vel      = clamp_i(vel,      1, 127);
    tr->drum_repeat_lane     = (uint8_t)lane;
    tr->drum_repeat_rate_idx = (uint8_t)rate_idx;
    tr->drum_repeat_vel      = (uint8_t)vel;
    tr->drum_repeat_step     = 0;
    tr->drum_repeat_phase    = 0;
    /* Latched bit: do NOT touch here — see header comment on this
     * function for the full lifecycle contract. */
    tr->drum_repeat_active   = 1;
    /* Repeat Sync: when on, first fire snaps to the next rate-grid boundary
     * on arp_master_tick. arp_master_tick free-runs across playing/stopped/
     * count-in (resets at transport play and count-in fire), so the snap
     * works in every transport state. Strict-next, not round-to-nearest:
     * a press at tick T where T % rate_ticks != 0 ALWAYS waits for the next
     * T' where T' % rate_ticks == 0. */
    {
        if (tr->drum_repeat_sync) {
            uint16_t rate_ticks = DRUM_REPEAT_RATE_TICKS[rate_idx];
            if (inst->arp_master_tick % (uint32_t)rate_ticks == 0) {
                tr->drum_repeat_pending = 0;  /* on boundary — fire on next tick */
            } else {
                tr->drum_repeat_pending = 1;  /* off boundary — wait */
            }
        } else {
            tr->drum_repeat_pending = 0;
        }
    }
}

static void drum_repeat_stop_internal(seq8_track_t *tr) {
    tr->drum_repeat_active  = 0;
    tr->drum_repeat_pending = 0;
    tr->drum_repeat_latched = 0;
}

static void drum_repeat_lane_internal(seq8_track_t *tr, int lane) {
    tr->drum_repeat_lane = (uint8_t)clamp_i(lane, 0, DRUM_LANES - 1);
}

/* Phase 1 / Bundle 2C-Rpt2: Rpt2 engine entry points + pad-to-lane helper.
 * Same extract-from-set_param-handler pattern as Rpt1.
 *
 * `drum_repeat2_latched_lanes` bit lifecycle (read by drum_pad_event
 * for unlatch-tap detection per-lane):
 *   SET    by JS edge push, one of:
 *            - tN_drum_repeat2_lane_latched <lane> 1  (single lane edge)
 *            - tN_drum_repeat2_latch_held             (atomic, ORs
 *              active|pending into latched in one set_param)
 *          Use the atomic form when multiple lanes may engage in one
 *          buffer (Loop-pressed → multi-pad press, or Loop-tap while
 *          multiple pads held); the per-lane edge form coalesces (same
 *          key, different args → last write wins).
 *   CLEAR  by drum_repeat2_lane_off_internal (per-lane) or
 *          tN_drum_repeat2_stop handler (all lanes on engine stop).
 *   NEVER  touched inside drum_repeat2_lane_on_internal — same reason
 *          as Rpt1: host drains set_params before on_midi, so JS's edge
 *          push has already landed at entry; a clear would stomp it.
 *          JS is authoritative.
 * drum_repeat2_tick contains an invariant check that warns if
 * latched_lanes has bits not in (active | pending). */
static inline int drum_pad_to_lane(int padIdx, uint8_t drum_lane_page) {
    int col = padIdx % 8;
    if (col >= 4) return -1;
    int row = padIdx / 8;
    return (int)drum_lane_page * 16 + row * 4 + col;
}

static void drum_repeat2_lane_on_internal(seq8_instance_t *inst, seq8_track_t *tr,
                                          int lane, int vel) {
    lane = clamp_i(lane, 0, DRUM_LANES - 1);
    vel  = clamp_i(vel,  1, 127);
    tr->drum_repeat2_vel[lane]   = (uint8_t)vel;
    tr->drum_repeat2_phase[lane] = 0;
    tr->drum_repeat2_step[lane]  = 0;
    /* Latched bit: do NOT touch here — see header comment on
     * drum_pad_to_lane for the full lifecycle contract. */
    /* Repeat Sync: strict-next snap on per-lane rate. See drum_repeat_start_internal. */
    {
        if (tr->drum_repeat_sync) {
            uint16_t rate_ticks = DRUM_REPEAT_RATE_TICKS[tr->drum_repeat2_rate_idx[lane]];
            if (inst->arp_master_tick % (uint32_t)rate_ticks == 0) {
                tr->drum_repeat2_pending &= ~(1u << (unsigned)lane);
                tr->drum_repeat2_active  |=  (1u << (unsigned)lane);
            } else {
                tr->drum_repeat2_pending |=  (1u << (unsigned)lane);
                tr->drum_repeat2_active  &= ~(1u << (unsigned)lane);
            }
        } else {
            tr->drum_repeat2_pending &= ~(1u << (unsigned)lane);
            tr->drum_repeat2_active  |=  (1u << (unsigned)lane);
        }
    }
}

static void drum_repeat2_lane_off_internal(seq8_track_t *tr, int lane) {
    lane = clamp_i(lane, 0, DRUM_LANES - 1);
    /* Clear from both bitmasks — pending too, or an InQ-pending lane
     * unlatched before fire would ghost-fire at next boundary crossing. */
    tr->drum_repeat2_active        &= ~(1u << (unsigned)lane);
    tr->drum_repeat2_pending       &= ~(1u << (unsigned)lane);
    tr->drum_repeat2_latched_lanes &= ~(1u << (unsigned)lane);
}

static void drum_repeat2_rate_internal(seq8_track_t *tr, int lane, int rate_idx) {
    lane     = clamp_i(lane,     0, DRUM_LANES - 1);
    rate_idx = clamp_i(rate_idx, 0, 7);
    tr->drum_repeat2_rate_idx[lane] = (uint8_t)rate_idx;
    if (tr->drum_repeat2_active & (1u << (unsigned)lane)) {
        uint16_t new_rate = DRUM_REPEAT_RATE_TICKS[rate_idx];
        if (tr->drum_repeat2_phase[lane] >= (uint32_t)new_rate)
            tr->drum_repeat2_phase[lane] = 0;
    }
}

/* Fire the drum repeat note for the current step if conditions are met.
 * Called each render tick for drum tracks with repeat active.
 * Check-then-advance order: fires at phase==fire_at, then phase wraps to 0 and
 * step increments, so the first fire happens immediately on the tick after activation. */
static void drum_repeat_tick(seq8_instance_t *inst, seq8_track_t *tr) {
    /* Phase 1 / Bundle 2C invariant: latched implies (active || pending).
     * A phantom latch (latched=1 without an engine running) would make
     * drum_pad_event's unlatch-tap branch fire stop() against a stopped
     * engine — harmless but signals a JS/DSP lifecycle bug. Logged once
     * per ~200-block burst across all tracks to avoid log spam. */
#if SEQ8_DEBUG_PROBES
    if (tr->drum_repeat_latched && !tr->drum_repeat_active && !tr->drum_repeat_pending) {
        static uint32_t s_last_warn_block = 0;
        if (inst->block_count - s_last_warn_block > 200) {
            char dbg[96];
            snprintf(dbg, sizeof(dbg),
                "[repeat-invariant] Rpt1 latched=1 active=0 pending=0 (block=%u)",
                (unsigned)inst->block_count);
            seq8_ilog(inst, dbg);
            s_last_warn_block = inst->block_count;
        }
    }
#endif
    if (!tr->drum_repeat_active || tr->pad_mode != PAD_MODE_DRUM) return;
    /* Mute gate: skip emission for *latched* (no current pad hold) repeats.
     * Currently-held pad repeats bypass mute to match live-monitor semantics
     * (a held pad is monitoring through the chain, mute or not). Bypassed
     * during count-in so live input is always audible. */
    if (inst->count_in_ticks == 0 && tr->drum_repeat_latched
            && note_mute(inst, (int)(tr - inst->tracks))) return;
    /* Repeat Sync pending: wait for next rate-grid boundary on arp_master_tick. */
    if (tr->drum_repeat_pending) {
        uint16_t rate_ticks = DRUM_REPEAT_RATE_TICKS[tr->drum_repeat_rate_idx];
        if (inst->arp_master_tick % (uint32_t)rate_ticks != 0) return;
        tr->drum_repeat_pending = 0;
        tr->drum_repeat_step    = 0;
        tr->drum_repeat_phase   = 0;
    }
    uint8_t  lane = tr->drum_repeat_lane;
    uint8_t  step = tr->drum_repeat_step;
    uint16_t rate = DRUM_REPEAT_RATE_TICKS[tr->drum_repeat_rate_idx];

    /* Determine fire time within this step (nudge shifts ±50% from step start) */
    int nudge_ticks = (int)(int8_t)tr->drum_repeat_nudge[lane][step] * (int)rate / 100;
    int fire_at = nudge_ticks >= 0 ? nudge_ticks : (int)rate + nudge_ticks;

    if ((int)tr->drum_repeat_phase == fire_at) {
        /* The active slot can be EMPTY (NULL) — cleared, or a clip-copy of an
         * empty source — and the fire below dereferences it. Skip the note;
         * the phase still advances. */
        /* A muted (or soloed-out) LANE does not repeat, held pad or not
         * (ruled 2026-11-21); the phase still advances, so an unmute
         * resumes in step. Track mute keeps its own held-pad rule above. */
        if ((tr->drum_repeat_gate[lane] & (uint8_t)(1u << step))
                && tr->drum_clips[tr->active_clip]
                && !effective_drum_mute(tr, lane) /* B3-rpt1 */) {
            /* Absolute per-step velocity; Thru (255, the default) passes the
             * held-pad velocity (incl. VelIn) through. */
            int vel = (int)tr->drum_repeat_vel_scale[lane][step];
            if (vel > 127) vel = effective_vel(tr, (int)tr->drum_repeat_vel);
            if (vel < 1) vel = 1;
            if (vel > 127) vel = 127;

            uint8_t pitch = tr->drum_lane_note[lane];

            /* Cancel pending note-off for this pitch if still open */
            { int pp;
              for (pp = 0; pp < (int)tr->play_pending_count; pp++) {
                  if (tr->play_pending[pp].pitch == pitch) {
                      drum_pfx_note_off(inst, tr, &tr->drum_lane_pfx[lane], pitch);
                      tr->play_pending[pp] = tr->play_pending[tr->play_pending_count - 1];
                      tr->play_pending_count--;
                      break;
                  }
              }
            }
            drum_pfx_note_on(inst, tr, &tr->drum_lane_pfx[lane], pitch, (uint8_t)vel);
            /* NOTE REPEAT IS AN INPUT STAGE, like LIVE ARP (Josh, 2026-10-09:
             * "drum repeat ... it's also an INPUT modifier"): Capture takes
             * each repeated hit, as Record does just below. A lane pad held
             * for a repeat never reaches live_note_on, so without this the
             * take held nothing at all. Same fixed length Record writes. */
            capture_push_gated(inst, tr, pitch, (uint8_t)vel, (uint16_t)GATE_TICKS);
            /* Record into sequencer if armed.
             * First fire on a new lane-step this pass: write-once-across-passes
             * (existing semantic). Subsequent fires on the same lane-step
             * (sub-step repeats, rate finer than lane TPS) accumulate notes
             * with their own sub-step offsets — InQ Off only, since InQ On
             * snaps every fire to offset 0 and stacking duplicates is
             * degenerate. */
            if (tr->recording) {
                int ac = (int)tr->active_clip;
                const clip_t *rlc = &dl_r(tr->drum_clips[ac], lane)->clip;
                uint16_t rs = tr->drum_current_step[lane];
                /* The playhead runs inside the lane's loop window
                 * [loop_start, loop_start + length): test and wrap against
                 * that, as the pad recorder does — not against the length. */
                const uint16_t r_ls = rlc->loop_start;
                const uint16_t r_le = (uint16_t)(r_ls + rlc->length);
                if (rs >= r_ls && rs < r_le) {
                    int16_t off = (int16_t)tr->drum_tick_in_step[lane];
                    /* (Not un-grooved: a repeat is only ever DELAYED by the groove,
                     * and stored where the clock stood it plays back with the same
                     * delay. Stored later, it would also play on this very pass.) */
                    if (off >= (int16_t)(TICKS_PER_STEP / 2)) {
                        rs = (uint16_t)(rs + 1);
                        if (rs >= r_le) rs = r_ls;
                        off -= (int16_t)TICKS_PER_STEP;
                    }
                    /* Sub-feature 3: preserve actual sub-step offset; stack regardless of InQ.
                     * Reader (note_step, clip_build_steps_from_notes) handles sub-step notes
                     * via midpoint rounding — symmetric write/read invariant per dsp/CLAUDE.md. */
                    int new_step_this_pass = (tr->drum_last_rec_step[lane] != (int16_t)rs);
                    int can_write = 0;
                    if (new_step_this_pass) {
                        can_write = (rlc->step_note_count[rs] == 0);
                        tr->drum_last_rec_step[lane] = (int16_t)rs;
                    } else {
                        can_write = (rlc->step_note_count[rs] < 8);
                    }
                    if (can_write) {
                        drum_lane_t *wl = dl_w_pool(inst, tr->drum_clips[ac], lane);
                        clip_t *wlc = wl ? &wl->clip : NULL;
                        if (wlc) {
                        int slot = (int)wlc->step_note_count[rs];
                        wlc->step_notes[rs][slot]       = pitch;
                        wlc->note_tick_offset[rs][slot] = off;
                        if (slot == 0) {
                            wlc->step_vel[rs]  = (uint8_t)vel;
                            wlc->step_gate[rs] = (uint16_t)GATE_TICKS;
                        }
                        wlc->step_note_count[rs]++;
                        wlc->steps[rs] = 1;
                        wlc->active   = 1;
                        clip_migrate_to_notes(wlc);
                        wl->nidx.cl = NULL;          /* the lane's notes moved: its index rebuilds */
                        }
                    }
                }
            }
            /* Schedule note-off: half the step interval */
            uint16_t gate = rate / 2;
            if (gate < 1) gate = 1;
            pp_push(inst, tr, pitch, pitch, gate, lane);
        }
    }

    /* Advance phase; wrap and advance step at end of period */
    tr->drum_repeat_phase++;
    if (tr->drum_repeat_phase >= (uint32_t)rate) {
        tr->drum_repeat_phase = 0;
        tr->drum_repeat_step  = (tr->drum_repeat_step + 1) % tr->drum_repeat_gate_len[lane];
    }
}

/* Rpt 2 repeat tick — fires all held lanes at independent per-lane rates.
 * Each lane has its own rate_idx, phase, step, nudge, gate, vel_scale. */
static void drum_repeat2_tick(seq8_instance_t *inst, seq8_track_t *tr) {
    /* Phase 1 / Bundle 2C-Rpt2 invariant: every bit in latched_lanes
     * must also be in (active | pending). Phantom latches signal a
     * JS/DSP lifecycle bug. Rate-limited to one warn per ~200 blocks. */
#if SEQ8_DEBUG_PROBES
    {
        uint32_t phantom = tr->drum_repeat2_latched_lanes &
                          ~(tr->drum_repeat2_active | tr->drum_repeat2_pending);
        if (phantom) {
            static uint32_t s_last_warn_block = 0;
            if (inst->block_count - s_last_warn_block > 200) {
                char dbg[128];
                snprintf(dbg, sizeof(dbg),
                    "[repeat-invariant] Rpt2 phantom latched=0x%x latched=0x%x active=0x%x pending=0x%x",
                    (unsigned)phantom, (unsigned)tr->drum_repeat2_latched_lanes,
                    (unsigned)tr->drum_repeat2_active, (unsigned)tr->drum_repeat2_pending);
                seq8_ilog(inst, dbg);
                s_last_warn_block = inst->block_count;
            }
        }
    }
#endif
    if (!(tr->drum_repeat2_active | tr->drum_repeat2_pending) || tr->pad_mode != PAD_MODE_DRUM) return;
    /* Mute gate is now per-lane below: latched lanes respect mute, currently-held
     * lanes (active without the latched bit) bypass mute to match live-monitor
     * semantics. Bypassed during count-in so live input is always audible. */
    int _track_muted = (inst->count_in_ticks == 0)
                       && note_mute(inst, (int)(tr - inst->tracks));
    /* Resolve any lanes pending repeat-rate boundary. Each lane has its own
     * rate; activate per-lane when its rate divides arp_master_tick. */
    if (tr->drum_repeat2_pending) {
        int pl; for (pl = 0; pl < DRUM_LANES; pl++) {
            if (!(tr->drum_repeat2_pending & (1u << (unsigned)pl))) continue;
            uint16_t rate_ticks = DRUM_REPEAT_RATE_TICKS[tr->drum_repeat2_rate_idx[pl]];
            if (inst->arp_master_tick % (uint32_t)rate_ticks == 0) {
                tr->drum_repeat2_phase[pl] = 0;
                tr->drum_repeat2_step[pl]  = 0;
                tr->drum_repeat2_active   |= (1u << (unsigned)pl);
                tr->drum_repeat2_pending  &= ~(1u << (unsigned)pl);
            }
        }
    }
    if (!tr->drum_repeat2_active) return;
    int l;
    for (l = 0; l < DRUM_LANES; l++) {
        if (!(tr->drum_repeat2_active & (1u << (unsigned)l))) continue;
        /* Per-lane mute gate: latched lanes go silent under mute; currently-
         * held lanes fire through. A "latched" lane has its bit set in
         * drum_repeat2_latched_lanes; without the latched bit the lane is
         * actively being held by the player. */
        if (_track_muted && (tr->drum_repeat2_latched_lanes & (1u << (unsigned)l)))
            goto advance_l;
        uint8_t  step = tr->drum_repeat2_step[l];
        uint16_t rate = DRUM_REPEAT_RATE_TICKS[tr->drum_repeat2_rate_idx[l]];
        int nudge_ticks = (int)(int8_t)tr->drum_repeat_nudge[l][step] * (int)rate / 100;
        int fire_at     = nudge_ticks >= 0 ? nudge_ticks : (int)rate + nudge_ticks;
        if ((int)tr->drum_repeat2_phase[l] != fire_at) goto advance_l;
        if (!(tr->drum_repeat_gate[l] & (uint8_t)(1u << step))) goto advance_l;
        if (effective_drum_mute(tr, l)) goto advance_l;   /* B3-rpt2: a muted lane does not repeat */
        if (!tr->drum_clips[tr->active_clip]) goto advance_l;   /* empty slot: see drum_repeat_tick */
        {
            /* Absolute per-step velocity, Thru = held-pad vel — same rule as Rpt1. */
            int vel = (int)tr->drum_repeat_vel_scale[l][step];
            if (vel > 127) vel = effective_vel(tr, (int)tr->drum_repeat2_vel[l]);
            if (vel < 1) vel = 1;
            if (vel > 127) vel = 127;
            uint8_t pitch = tr->drum_lane_note[l];
            { int pp;
              for (pp = 0; pp < (int)tr->play_pending_count; pp++) {
                  if (tr->play_pending[pp].pitch == pitch) {
                      drum_pfx_note_off(inst, tr, &tr->drum_lane_pfx[l], pitch);
                      tr->play_pending[pp] = tr->play_pending[tr->play_pending_count - 1];
                      tr->play_pending_count--;
                      break;
                  }
              }
            }
            drum_pfx_note_on(inst, tr, &tr->drum_lane_pfx[l], pitch, (uint8_t)vel);
            /* Capture takes each repeated hit -- see drum_repeat_tick. */
            capture_push_gated(inst, tr, pitch, (uint8_t)vel, (uint16_t)GATE_TICKS);
            if (tr->recording) {
                int ac = (int)tr->active_clip;
                const clip_t *rlc = &dl_r(tr->drum_clips[ac], l)->clip;
                uint16_t rs = tr->drum_current_step[l];
                /* The playhead runs inside the lane's loop window
                 * [loop_start, loop_start + length): test and wrap against
                 * that, as the pad recorder does — not against the length. */
                const uint16_t r_ls = rlc->loop_start;
                const uint16_t r_le = (uint16_t)(r_ls + rlc->length);
                if (rs >= r_ls && rs < r_le) {
                    int16_t off = (int16_t)tr->drum_tick_in_step[l];
                    /* (Not un-grooved: a repeat is only ever DELAYED by the groove,
                     * and stored where the clock stood it plays back with the same
                     * delay. Stored later, it would also play on this very pass.) */
                    if (off >= (int16_t)(TICKS_PER_STEP / 2)) {
                        rs = (uint16_t)(rs + 1);
                        if (rs >= r_le) rs = r_ls;
                        off -= (int16_t)TICKS_PER_STEP;
                    }
                    /* Sub-feature 3: preserve actual sub-step offset; stack regardless of InQ. */
                    int new_step_this_pass = (tr->drum_last_rec_step[l] != (int16_t)rs);
                    int can_write = 0;
                    if (new_step_this_pass) {
                        can_write = (rlc->step_note_count[rs] == 0);
                        tr->drum_last_rec_step[l] = (int16_t)rs;
                    } else {
                        can_write = (rlc->step_note_count[rs] < 8);
                    }
                    if (can_write) {
                        drum_lane_t *wl = dl_w_pool(inst, tr->drum_clips[ac], l);
                        clip_t *wlc = wl ? &wl->clip : NULL;
                        if (wlc) {
                        int slot = (int)wlc->step_note_count[rs];
                        wlc->step_notes[rs][slot]       = pitch;
                        wlc->note_tick_offset[rs][slot] = off;
                        if (slot == 0) {
                            wlc->step_vel[rs]  = (uint8_t)vel;
                            wlc->step_gate[rs] = (uint16_t)GATE_TICKS;
                        }
                        wlc->step_note_count[rs]++;
                        wlc->steps[rs] = 1;
                        wlc->active   = 1;
                        clip_migrate_to_notes(wlc);
                        wl->nidx.cl = NULL;          /* the lane's notes moved: its index rebuilds */
                        }
                    }
                }
            }
            uint16_t gate = rate / 2;
            if (gate < 1) gate = 1;
            pp_push(inst, tr, pitch, pitch, gate, (uint8_t)l);
        }
advance_l:
        tr->drum_repeat2_phase[l]++;
        if (tr->drum_repeat2_phase[l] >= (uint32_t)rate) {
            tr->drum_repeat2_phase[l] = 0;
            tr->drum_repeat2_step[l]  = (tr->drum_repeat2_step[l] + 1) % tr->drum_repeat_gate_len[l];
        }
    }
}

/* Intercept wrapper for live note-on. Routes through TRACK ARP when enabled;
 * bypasses TRACK ARP (→ pfx_note_on directly) for drum tracks or when off. */
static void live_note_on(seq8_instance_t *inst, seq8_track_t *tr,
                         uint8_t pitch, uint8_t vel) {
    if (pre_divert(inst, tr, 0x90, pitch, vel)) return;   /* PRE: into the effect first */
    if (tr->pad_mode == PAD_MODE_DRUM) {
        /* Defense-in-depth: the active drum clip can transiently be NULL (the
         * documented window between pad_mode being set and drum_clips being
         * allocated; see dsp/CLAUDE.md render_block guard). Drop the pad hit
         * rather than deref NULL. The alloc invariant is also enforced at the
         * copy/cut/restore sources so this should not fire in practice. */
        drum_clip_t *dc = tr->drum_clips[tr->active_clip];
        if (!dc) return;
        for (int l = 0; l < DRUM_LANES; l++) {
            if (tr->drum_lane_note[l] == pitch) {
                capture_push(inst, tr, CAP_EV_NOTE_ON, pitch, vel);
                inst->emit_bypass_swing = 1;
                drum_pfx_note_on(inst, tr, &tr->drum_lane_pfx[l], pitch, vel);
                inst->emit_bypass_swing = 0;
                return;
            }
        }
        return; /* no matching lane — drop silently */
    }
    /* LIVE ARP on Audio steps a chop per repeat, not an octave (Josh,
     * 2026-10-28: "change octave to "step" which sets the number of notes
     * (slices) to jump in single note intervals instead of octaves"). */
    tr->tarp.oct_step = pad_mode_sampled(tr->pad_mode) ? 1 : 0;
    if (!tr->tarp_on) {
        capture_push(inst, tr, CAP_EV_NOTE_ON, pitch, vel);
        inst->emit_bypass_swing = 1;
        pfx_note_on(inst, tr, pitch, vel);
        inst->emit_bypass_swing = 0;
        return;
    }
    /* LIVE ARP on: Capture takes the arp's notes, not the pads feeding it
     * (tarp_capture_off has the why). */
    if (tr->tarp_latch && tr->tarp_physical == 0) {
        /* New chord gesture (first pad press after all pads released, latch on).
         * With retrigger on, replace the latched buffer entirely; with retrigger
         * off, silence the sounding note but keep the buffer (chord stacking). */
        arp_engine_t *a = &tr->tarp;
        if (a->retrigger) {
            uint8_t saved = tr->tarp_latch;
            tr->tarp_latch = 0;
            tarp_silence(inst, tr); /* arp_clear_runtime branch — buffer dropped */
            tr->tarp_latch = saved;
        } else {
            tarp_silence(inst, tr); /* preserve branch — buffer kept */
        }
    }
    /* Accumulate + latch: re-press of a latched-only note toggles it off
     * instead of the default duplicate no-op. Lets the user pluck individual
     * notes out of a latched chord without dropping the whole buffer. Gated
     * on retrigger=0 (with retrigger=1 the gesture block above already
     * replaced the buffer, so there's nothing meaningful to toggle) and
     * held_physical==0 (don't drop notes the user is actively holding).
     * Never for a CHORD pad: re-pressing the latched chord keeps it — the
     * toggle would pull its notes out one by one. */
    if (tr->tarp_latch && !tr->tarp.retrigger && !inst->pad_chord_press) {
        arp_engine_t *a = &tr->tarp;
        int _i;
        for (_i = 0; _i < a->held_count; _i++) {
            if (a->held_pitch[_i] == pitch && !a->held_physical[_i]) {
                arp_remove_note(a, pitch);
                if (a->held_count == 0) tarp_silence(inst, tr);
                return;
            }
        }
    }
    arp_add_note(&tr->tarp, pitch, vel);
    /* Mark this pitch's slot as physically held so a later latch-off can
     * distinguish it from latched (released) entries. arp_add_note either
     * inserted a new slot at index held_count-1 or updated an existing slot
     * with this pitch — scan for the matching pitch to cover both. */
    {
        arp_engine_t *a = &tr->tarp;
        for (int i = 0; i < a->held_count; i++)
            if (a->held_pitch[i] == pitch) { a->held_physical[i] = 1; break; }
    }
    tr->tarp_physical++;
}

/* A note the engine HEARS but does not play: external MIDI on a Move-routed
 * track, which Move sounds natively (the engine re-sending it would double the
 * note and feed the cable-2 echo). It still belongs in the Capture ring --
 * Capture takes what you just played, whatever played it. Same lane rule as
 * live_note_on: a drum track keeps only pitches one of its lanes answers to. */
static void capture_note_only(seq8_instance_t *inst, seq8_track_t *tr,
                              int is_on, uint8_t pitch, uint8_t vel) {
    if (tr->pad_mode == PAD_MODE_DRUM) {
        drum_clip_t *dc = tr->drum_clips[tr->active_clip];
        if (!dc) return;
        int l;
        for (l = 0; l < DRUM_LANES; l++)
            if (tr->drum_lane_note[l] == pitch) break;
        if (l == DRUM_LANES) return;
    }
    capture_push(inst, tr, is_on ? CAP_EV_NOTE_ON : CAP_EV_NOTE_OFF, pitch, is_on ? vel : 0);
}

/* Intercept wrapper for live note-off. Removes from TRACK ARP held buffer;
 * when latch=0 and buffer empties, silences arp output. */
static void live_note_off(seq8_instance_t *inst, seq8_track_t *tr,
                          uint8_t pitch) {
    if (pre_divert(inst, tr, 0x80, pitch, 0)) return;     /* PRE: into the effect first */
    /* The arp's notes end where the arp ends them, not on the pad release. */
    if (!pad_mode_pitched(tr->pad_mode) || !tr->tarp_on)   /* drums; Audio (a pitch is a slice) */
        capture_push(inst, tr, CAP_EV_NOTE_OFF, pitch, 0);
    if (tr->pad_mode == PAD_MODE_DRUM) {
        inst->emit_bypass_swing = 1;
        drum_lane_note_off_imm(inst, tr, pitch);
        inst->emit_bypass_swing = 0;
        return;
    }
    if (!tr->tarp_on) {
        inst->emit_bypass_swing = 1;
        pfx_note_off_imm(inst, tr, pitch);
        inst->emit_bypass_swing = 0;
        return;
    }
    if (tr->tarp_physical > 0) tr->tarp_physical--;
    if (!tr->tarp_latch) {
        arp_remove_note(&tr->tarp, pitch);
        if (tr->tarp.held_count == 0)
            tarp_release(inst, tr);
    } else {
        /* Latch on: pad released but buffer keeps the pitch. Mark non-physical
         * so a later latch-off knows to drop this entry. */
        arp_engine_t *a = &tr->tarp;
        for (int i = 0; i < a->held_count; i++)
            if (a->held_pitch[i] == pitch) { a->held_physical[i] = 0; break; }
    }
    /* Safety belt: if pfx chain has this pitch active (e.g., tarp toggled on
     * while pad was held), release it now. No-op if already inactive.
     * Not when it is the ARP's note of that pitch: the arp ends it at its
     * gate (ruled 2026-12-11). The arp's fire took the pitch over — the
     * retrigger guard in pfx_note_on ended any pad note it found there. */
    {
        const arp_engine_t *a = &tr->tarp;
        if ((a->sounding_active && a->sounding_pitch == pitch) ||
            (a->tail_active && a->tail_pitch == pitch))
            return;
    }
    inst->emit_bypass_swing = 1;
    pfx_note_off_imm(inst, tr, pitch);
    inst->emit_bypass_swing = 0;
}

/* PRE: a record_note_on / _off (or the drum pair) batch on a track whose MIDI
 * FX module is PRE. Nothing of it is recorded — the effect's OUTPUT is, when
 * it comes back (pre_handback) — but the handler's live monitoring still
 * happens, and live_note_on / _off send it into the effect. `val` is the
 * handler's own payload: "[e]p v ..." for an on batch, "[e]p ..." for off. */
static void pre_record_batch(seq8_instance_t *inst, seq8_track_t *tr, const char *val, int is_on) {
    const int monitor = !inst->dsp_inbound_enabled &&
        (tr->pfx.route == ROUTE_MOVE || (tr->tarp_on && pad_mode_pitched(tr->pad_mode)));
    const char *sp = val ? val : "";
    while (*sp) {
        while (*sp == ' ') sp++;
        if (!*sp) break;
        if (*sp == 'e') sp++;
        if (*sp < '0' || *sp > '9') break;
        int pitch = 0, vel = SEQ_VEL;
        while (*sp >= '0' && *sp <= '9') pitch = pitch * 10 + (*sp++ - '0');
        if (is_on) {
            while (*sp == ' ') sp++;
            if (*sp >= '0' && *sp <= '9') { vel = 0; while (*sp >= '0' && *sp <= '9') vel = vel * 10 + (*sp++ - '0'); }
        }
        pitch = clamp_i(pitch, 0, 127);
        if (!monitor) continue;
        if (is_on) live_note_on(inst, tr, (uint8_t)pitch, (uint8_t)clamp_i(vel, 1, 127));
        else       live_note_off(inst, tr, (uint8_t)pitch);
    }
}

/* ---- Chord-layout pad voices ------------------------------------------
 * A melodic pad press may start several pitches, and two held pads may share
 * one (a chord slot and the strum row, or two overlapping chords). A pitch
 * sounds while ANY held pad on the track holds it: the count is taken from
 * the pads' own live lists rather than kept as a separate tally, so it can
 * never drift from what is actually held. */
static int pad_pitch_holders(const seq8_instance_t *inst, int t, int except_pad,
                             uint8_t pitch) {
    int n = 0;
    for (int i = 0; i < 32; i++) {
        if (i == except_pad) continue;
        for (int k = 0; k < inst->pad_live_n[t][i]; k++)
            if (inst->pad_live_chord[t][i][k] == pitch) { n++; break; }
    }
    return n;
}

/* Start `pitch` for pad `pad`. Already held by another pad: re-strike it
 * without a second live_note_on (the arp counts physical presses, and it
 * already holds the pitch), so each press still sounds. */
static void pad_pitch_on(seq8_instance_t *inst, seq8_track_t *tr, int t, int pad,
                         uint8_t pitch, uint8_t vel) {
    if (pad_pitch_holders(inst, t, pad, pitch) == 0) {
        live_note_on(inst, tr, pitch, vel);
    } else if (pre_divert(inst, tr, 0x90, pitch, vel)) {
        /* PRE: the re-strike goes into the effect too */
    } else if (!tr->tarp_on) {
        inst->emit_bypass_swing = 1;
        pfx_note_on(inst, tr, pitch, vel);      /* retrigger-guarded */
        inst->emit_bypass_swing = 0;
    }
}

/* End `pitch` for pad `pad` unless another held pad still holds it. */
static void pad_pitch_off(seq8_instance_t *inst, seq8_track_t *tr, int t, int pad,
                          uint8_t pitch) {
    if (pad_pitch_holders(inst, t, pad, pitch) == 0)
        live_note_off(inst, tr, pitch);
}

/* Release everything pad `pad` started. */
static void pad_voices_off(seq8_instance_t *inst, seq8_track_t *tr, int t, int pad) {
    uint8_t n = inst->pad_live_n[t][pad];
    uint8_t ps[PAD_CHORD_MAX];
    memcpy(ps, inst->pad_live_chord[t][pad], sizeof(ps));
    inst->pad_live_n[t][pad] = 0;              /* before the holder scans */
    inst->pad_live_pitch[t][pad] = 0xFF;
    for (int k = 0; k < n; k++) pad_pitch_off(inst, tr, t, pad, ps[k]);
}

/* Start pitches `ps` on pad `pad`, recording them as its live voices. */
static void pad_voices_on(seq8_instance_t *inst, seq8_track_t *tr, int t, int pad,
                          const uint8_t *ps, int n, uint8_t vel) {
    if (n > PAD_CHORD_MAX) n = PAD_CHORD_MAX;
    inst->pad_chord_press = (n > 1);
    for (int k = 0; k < n; k++) {
        pad_pitch_on(inst, tr, t, pad, ps[k], vel);
        /* Listed one at a time, so a pitch doubled inside one chord is not
         * counted as held by "another" pad. */
        inst->pad_live_chord[t][pad][k] = ps[k];
        inst->pad_live_n[t][pad] = (uint8_t)(k + 1);
    }
    inst->pad_chord_press = 0;
    inst->pad_live_vel[t][pad] = vel;
    inst->pad_live_pitch[t][pad] = n > 0 ? ps[0] : 0xFF;
}

/* Recording stamps for a note a re-voice starts or ends: the same
 * audio-thread press/release ticks on_midi writes for a pad, so the recorder
 * (sp_track_record) finds a stamp for every note that sounded. */
static void pad_revoice_stamp(seq8_instance_t *inst, seq8_track_t *tr, int t,
                              uint8_t pitch, int is_on) {
    int pre = (!tr->recording && inst->count_in_ticks > 0 &&
               inst->count_in_ticks <= (int32_t)(PPQN / 2) &&
               (int)inst->count_in_track == t);
    if (!tr->recording && !pre) return;
    uint32_t tick;
    if (pre) {
        clip_t *cl = &tr->clips[tr->active_clip];
        tick = (uint32_t)cl->loop_start * cl->ticks_per_step;
    } else {
        tick = tr->current_clip_tick;
    }
    if (is_on) { inst->on_midi_press_tick[t][pitch] = tick; inst->on_midi_press_active[t][pitch] = 1; }
    else       { inst->on_midi_release_tick[t][pitch] = tick; inst->on_midi_release_active[t][pitch] = 1; }
}

/* Re-voice a HELD pad in place (Inv up/down, or a stack button tapped while
 * the chord sounds): notes it no longer has end, notes it gains start at the
 * press velocity, common notes carry on untouched. */
static void pad_revoice(seq8_instance_t *inst, seq8_track_t *tr, int t, int pad,
                        const uint8_t *ps, int n) {
    if (pad < 0 || pad >= 32 || inst->pad_live_n[t][pad] == 0) return;
    if (n > PAD_CHORD_MAX) n = PAD_CHORD_MAX;
    uint8_t old[PAD_CHORD_MAX];
    int on = inst->pad_live_n[t][pad];
    memcpy(old, inst->pad_live_chord[t][pad], sizeof(old));
    uint8_t vel = inst->pad_live_vel[t][pad];
    /* Leaving: drop from the live list first so the holder scan sees it gone. */
    int keep = 0;
    for (int k = 0; k < on; k++) {
        int stays = 0;
        for (int j = 0; j < n; j++) if (ps[j] == old[k]) { stays = 1; break; }
        if (stays) inst->pad_live_chord[t][pad][keep++] = old[k];
    }
    inst->pad_live_n[t][pad] = (uint8_t)keep;
    for (int k = 0; k < on; k++) {
        int stays = 0;
        for (int j = 0; j < n; j++) if (ps[j] == old[k]) { stays = 1; break; }
        if (!stays) { pad_revoice_stamp(inst, tr, t, old[k], 0); pad_pitch_off(inst, tr, t, pad, old[k]); }
    }
    inst->pad_chord_press = 1;
    for (int j = 0; j < n; j++) {
        int had = 0;
        for (int k = 0; k < keep; k++) if (inst->pad_live_chord[t][pad][k] == ps[j]) { had = 1; break; }
        if (had) continue;
        pad_revoice_stamp(inst, tr, t, ps[j], 1);
        pad_pitch_on(inst, tr, t, pad, ps[j], vel);
        if (inst->pad_live_n[t][pad] < PAD_CHORD_MAX)
            inst->pad_live_chord[t][pad][inst->pad_live_n[t][pad]++] = ps[j];
    }
    inst->pad_chord_press = 0;
    inst->pad_live_pitch[t][pad] = inst->pad_live_n[t][pad] ? inst->pad_live_chord[t][pad][0] : 0xFF;
}

/* Parse one pad token, "p" or "p+p+p", from *spp into out[]. Returns the
 * number of notes stored (0 when no number is there). The first number is
 * kept as given (255 = unmapped); any further one must be a real pitch, and
 * at most PAD_CHORD_MAX are kept. */
static int pad_parse_chord(const char **spp, uint8_t *out) {
    const char *sp = *spp;
    int n = 0;
    while (*sp >= '0' && *sp <= '9') {
        int p = 0;
        while (*sp >= '0' && *sp <= '9') { if (p < 1000) p = p * 10 + (*sp - '0'); sp++; }
        if (n == 0) out[n++] = (uint8_t)(p > 255 ? 0xFF : p);
        else if (p <= 127 && out[0] <= 127 && n < PAD_CHORD_MAX) out[n++] = (uint8_t)p;
        if (*sp != '+') break;
        sp++;
    }
    *spp = sp;
    return n;
}

/* Fire one TRACK ARP step: silence prior sounding, emit next picked note
 * through pfx_note_on so it enters the full pfx chain (NOTE FX → HARMZ →
 * MIDI DLY → SEQ ARP). Mirror of arp_fire_step but emits via pfx chain. */
static void tarp_fire_step(seq8_instance_t *inst, seq8_track_t *tr) {
    arp_engine_t *a = &tr->tarp;
    play_fx_t   *fx = &tr->pfx;
    if (a->held_count == 0) return;
    /* Mute gate: silence latched/held TARP output without disturbing the
     * held buffer. silence_muted_tracks kills any sustaining note via
     * tarp_silence (latch-preserving). Unmute resumes mid-phrase.
     * Bypassed during count-in so live input is always audible. */
    if (inst->count_in_ticks == 0 && note_mute(inst, (int)(tr - inst->tracks))) return;

    uint16_t rate = ARP_RATE_TICKS[a->rate_idx];
    if (rate == 0) rate = 24;

    uint32_t master_pos = inst->arp_master_tick - a->master_anchor;
    uint8_t loop_len = a->step_loop_len ? a->step_loop_len : 8;
    if (loop_len > 8) loop_len = 8;
    int step_idx = (int)((master_pos / rate) % loop_len);
    a->step_pos = (uint8_t)step_idx;

    uint8_t level = a->step_vel[step_idx];
    if (a->steps_mode == 0) level = 255;   /* Off mode: treat as Thru */
    int step_off = (a->steps_mode != 0) && (level == 0);

    if (step_off && a->steps_mode == 2) {
        a->ticks_until_next = (int32_t)rate;
        return;
    }

    /* An earlier note's tail ends at a fire (it cannot outlast one). */
    if (a->tail_active) {
        tarp_note_end(inst, tr, a->tail_pitch);
        a->tail_active = 0;
    }
    /* Gate up to 100 %: the note ends at the next fire, as ever. Above 100 %
     * it rings on (ruled 2026-11-21): a rest leaves it, a new note hands over
     * below. */
    if (a->sounding_active && a->gate_pct <= 100) {   /* A2-tcut */
        tarp_note_end(inst, tr, a->sounding_pitch);
        a->sounding_active = 0;
    }

    if (step_off) {
        uint8_t pitch_unused, vel_unused;
        (void)arp_compute_step(a, fx, &pitch_unused, &vel_unused);
        a->cycle_step_count++;
        a->ticks_until_next = (int32_t)rate;
        return;
    }

    uint8_t pitch, base_vel;
    if (!arp_compute_step(a, fx, &pitch, &base_vel)) {
        a->ticks_until_next = (int32_t)rate;
        return;
    }

    /* Per-step scale-degree offset (Arp Steps interval bank). */
    if (a->step_int[step_idx])
        pitch = (uint8_t)scale_transpose(inst, (int)pitch, (int)a->step_int[step_idx]);

    /* ABSOLUTE step velocity, Thru (255) = incoming — mirrors arp_fire_step. */
    int v = (int)base_vel;
    if (a->steps_mode != 0 && level >= 1 && level <= 127)
        v = (int)level;
    if (v < 1)   v = 1;
    if (v > 127) v = 127;

    /* Gate above 100 %: the previous note is still sounding. The same pitch
     * hands over legato (its off goes now, just before the new on); another
     * pitch rings on as the tail for the rest of its gate. */
    if (a->sounding_active) {
        if (a->sounding_pitch == pitch || a->gate_remaining == 0) {   /* A2-tlegato */
            tarp_note_end(inst, tr, a->sounding_pitch);
        } else {
            a->tail_active    = 1;
            a->tail_pitch     = a->sounding_pitch;
            a->tail_remaining = a->gate_remaining;
        }
        a->sounding_active = 0;
    }

    /* Capture takes this note, as Record does below (see tarp_capture_off). */
    capture_push(inst, tr, CAP_EV_NOTE_ON, pitch, (uint8_t)v);
    /* Emit through pfx chain (NOTE FX → HARMZ → MIDI DLY → SEQ ARP). */
    pfx_note_on(inst, tr, pitch, (uint8_t)v);

    /* Replay the last poly-AT pressure onto the new voice (see arp_fire_step
     * comment). Only when SEQ ARP isn't downstream — when it is, SEQ ARP
     * captures this note into its held buffer and emits its own voice
     * separately, which arp_fire_step replays AT onto itself. */
    if (fx->arp.style == 0 && tr->last_poly_at_press > 0) {
        pfx_send(fx, (uint8_t)(0xA0 | tr->channel),
                 pitch, tr->last_poly_at_press);
    }

    a->sounding_pitch  = pitch;
    a->sounding_active = 1;

    a->ticks_until_next = (int32_t)rate;
    uint32_t gate = ((uint32_t)rate * (uint32_t)a->gate_pct) / 100U;
    if (gate < 1)     gate = 1;
    if (a->gate_pct <= 100 && gate >= rate) gate = (uint32_t)rate - 1;   /* A2-tcap */
    a->gate_remaining = gate;

    /* Record arp output into clip when recording. Also capture during the
     * last 1/8 note of count-in for sync=off tracks: arp fires immediately
     * on press in free mode, so late-window fires represent the chord the
     * user wants to record on step 0. sync=on doesn't need this — it aligns
     * to the rate grid and the first post-fire fire lands cleanly on step 0
     * via the current_clip_tick prime in the count-in fire branch. */
    int _is_preroll = (!tr->recording && inst->count_in_ticks > 0 &&
                       inst->count_in_ticks <= (int32_t)(PPQN / 2) &&
                       (int)inst->count_in_track == (int)(tr - inst->tracks) &&
                       !tr->tarp_sync);
    if (tr->recording || _is_preroll) {
        clip_t  *cl         = &tr->clips[tr->active_clip];
        uint16_t tps        = cl->ticks_per_step;
        uint32_t clip_ticks = (uint32_t)cl->length * tps;
        if (clip_ticks > 0) {
            /* Window-anchored — see record_note_on in seq8_set_param.c.
             * Preroll: synthetic tick at loop window start. */
            uint32_t abs_tick = _is_preroll
                ? (uint32_t)cl->loop_start * tps
                : tr->current_clip_tick;
            /* The track's own InQ, as a pad note records (ruled 2026-11-21);
             * the global inp_quant is kept for file compatibility only. */
            if (tr->drum_inp_quant > 0) {   /* A6-inq */
                uint32_t qt = (uint32_t)DRUM_INQ_TICKS[tr->drum_inp_quant];
                abs_tick = ((abs_tick + qt / 2) / qt) * qt;
            } else if (!_is_preroll)
                abs_tick = groove_shift_clip_tick(cl, abs_tick,
                               groove_record_shift_late(inst, tr, groove_master_tick(inst)));
            uint16_t gticks = (uint16_t)(gate > 65535u ? 65535u : gate);
            int rni = clip_insert_note(cl, abs_tick, gticks, pitch, (uint8_t)v);
            if (rni >= 0) {
                cl->notes[rni].suppress_until_wrap = 1;
                /* Round sidx via note_step() so the mirror agrees with the
                 * _steps reader (which also rounds). Truncation here would
                 * put sub-step notes on a different step than the LED shows. */
                uint16_t sidx = note_step(abs_tick, cl->cap, tps);
                int16_t  off  = note_step_off(abs_tick, sidx, tps, cl->cap);
                if (sidx < cl->cap) {
                    if (!cl->steps[sidx] && cl->step_note_count[sidx] > 0) {
                        int si;
                        for (si = 0; si < 8; si++) {
                            cl->step_notes[sidx][si]        = 0;
                            cl->note_tick_offset[sidx][si]  = 0;
                        }
                        cl->step_note_count[sidx] = 0;
                        cl->step_vel[sidx]  = (uint8_t)SEQ_VEL;
                        cl->step_gate[sidx] = gticks;
                    }
                    if (cl->step_note_count[sidx] < 8) {
                        int ni2 = (int)cl->step_note_count[sidx];
                        if (ni2 == 0) {
                            cl->step_vel[sidx]  = (uint8_t)v;
                            cl->step_gate[sidx] = gticks;
                        }
                        cl->step_notes[sidx][ni2]       = pitch;
                        cl->note_tick_offset[sidx][ni2] = off;
                        cl->step_note_count[sidx]++;
                        cl->steps[sidx] = 1;
                        cl->active      = 1;
                        LRS_SET(tr, sidx);
                    }
                }
                /* Arp output recorded into the clip is browser-visible content.
                 * Content-only bump: the device JS records this itself and must
                 * not resync mid-recording. RT-safe (single increment). */
                rui_content(inst);
            }
        }
    }

    a->cycle_step_count++;
    a->fire_count++;
}

/* Per master tick — called alongside arp_tick from render_block. */
static void tarp_tick(seq8_instance_t *inst, seq8_track_t *tr) {
    arp_engine_t *a = &tr->tarp;
    if (!tr->tarp_on || a->style == 0) return;
    if (tr->pad_mode == PAD_MODE_DRUM) return;
    a->oct_step = pad_mode_sampled(tr->pad_mode) ? 1 : 0;

    if (a->pending_retrigger) {
        a->pending_retrigger = 0;
        arp_retrigger(a, inst->arp_master_tick);
    }

    if (a->tail_active && a->tail_remaining > 0) {
        a->tail_remaining--;
        if (a->tail_remaining == 0) {   /* A2-ttail */
            tarp_note_end(inst, tr, a->tail_pitch);
            a->tail_active = 0;
        }
    }
    if (a->sounding_active && a->gate_remaining > 0) {
        a->gate_remaining--;
        if (a->gate_remaining == 0) {
            tarp_note_end(inst, tr, a->sounding_pitch);
            a->sounding_active = 0;
        }
    }

    if (a->held_count == 0) return;

    if (a->pending_first_note) {
        uint16_t rate = ARP_RATE_TICKS[a->rate_idx];
        if (rate == 0) rate = 24;
        if (tr->tarp_sync) {
            if ((inst->arp_master_tick % rate) == 0) {
                a->master_anchor      = inst->arp_master_tick;
                a->pending_first_note = 0;
                tarp_fire_step(inst, tr);
            }
        } else {
            /* Sync off = FREE: the pattern starts on the press. The anchor is
             * 0 at a press, so testing (tick - anchor) % rate here was the
             * Sync-on test again — up to a whole rate interval of latency. */
            a->master_anchor      = inst->arp_master_tick;
            a->pending_first_note = 0;
            tarp_fire_step(inst, tr);
        }
        return;
    }

    if (a->ticks_until_next > 0) a->ticks_until_next--;
    if (a->ticks_until_next <= 0) tarp_fire_step(inst, tr);
}

static void silence_muted_tracks(seq8_instance_t *inst) {
    int t;
    for (t = 0; t < NUM_TRACKS; t++) {
        seq8_track_t *tr = &inst->tracks[t];
        if (note_mute(inst, t)) {
            silence_track_notes_v2(inst, tr);
            tr->step_dispatch_mask = 0;
        }
    }
}

/* ------------------------------------------------------------------ */
/* Plugin lifecycle                                                     */
/* ------------------------------------------------------------------ */

/* Seed for each per-track / per-lane random generator. Not the same value at
 * every launch (ruled 2026-11-21): the first pass after a load is not the
 * same "random" pattern each time. create_instance stirs the clock into the
 * state; each call advances it, so tracks and lanes differ from each other
 * too. The test build fixes the seed (seq8_rng_fixed) so every unit test and
 * golden stays bit-identical; a test may clear it. Arithmetic only — safe on
 * the audio thread. */
#ifdef SEQ8_TESTING
static int seq8_rng_fixed = 1;
#else
static int seq8_rng_fixed = 0;
#endif
static uint32_t seq8_rng_state = 0x6A09E667u;
static uint32_t seq8_rng_seed(void) {
    if (seq8_rng_fixed) return 12345u;                   /* A9-fixed */
    seq8_rng_state += 0x9E3779B9u;                       /* A9-advance */
    uint32_t z = seq8_rng_state;
    z = (z ^ (z >> 16)) * 0x85EBCA6Bu;
    z = (z ^ (z >> 13)) * 0xC2B2AE35u;
    z ^= z >> 16;
    return z ? z : 1u;
}

static void pfx_init_defaults(play_fx_t *fx) {
    /* Whole-struct zero FIRST: the bakes build their play_fx_t on the STACK,
     * and pfx_reset sets only the fields it names — a field it misses keeps
     * whatever the stack held. note_random was one: a drum bake then gave
     * every hit a random pitch and routed it to that pitch's lane (device,
     * 2026-10-05: a baked copy landed on 12 lanes from 5). */
    memset(fx, 0, sizeof(*fx));
    pfx_reset(fx);                     /* explicit zero of all stages */
    fx->cached_bpm = (double)BPM_DEFAULT;
    fx->rng        = seq8_rng_seed();   /* A9-track (a bake sets its own after) */
    fx->route      = ROUTE_SCHWUNG;    /* default: Schwung chains */
}

static void clip_pfx_params_init(clip_pfx_params_t *p) {
    p->octave_shift    = 0;
    p->note_offset     = 0;
    p->gate_time       = 100;
    p->velocity_offset = 0;
    p->quantize        = 0;
    p->octaver         = 0;
    p->harmonize_1     = 0;
    p->harmonize_2     = 0;
    p->harmonize_3     = 0;
    p->delay_time_idx  = DEFAULT_DELAY_TIME_IDX;
    p->delay_level     = 127;
    p->repeat_times    = 0;
    p->fb_velocity     = 0;
    p->fb_note         = 0;
    p->fb_note_random      = 0;
    p->fb_note_random_mode = 2;  /* default Walk */
    p->fb_gate_time    = 0;
    p->fb_clock        = 0;
    p->delay_retrig    = 1;
    p->note_random      = 0;
    p->note_random_mode = 2;     /* default Walk */
    p->seq_arp_style     = 0;
    p->seq_arp_rate      = ARP_RATE_DEFAULT;
    p->seq_arp_octaves   = 0;
    p->seq_arp_gate      = 100;
    p->seq_arp_steps_mode = 1;
    p->seq_arp_retrigger = 1;
    p->seq_arp_sync      = 1;
    int i;
    for (i = 0; i < 8; i++) p->seq_arp_step_vel[i] = 255;   /* Thru */
    for (i = 0; i < 8; i++) p->seq_arp_step_int[i] = 0;
    p->seq_arp_step_loop_len = 8;
    p->note_length_mode = 0;  /* `--` passthrough */
    p->rmx_on = 0; p->rmx_type = 0; p->rmx_var = 0; p->rmx_rvel = 1;
    p->rmx_shuf = 100; p->rmx_rev = 0; p->rmx_roll = 0; p->rmx_brk = 0; p->rmx_pit = 0; p->rmx_rate = 0; p->rmx_bdep = 100;
}

static void drum_pfx_params_init(drum_pfx_params_t *p) {
    p->gate_time       = 100;
    p->velocity_offset = 0;
    p->quantize        = 0;
    p->delay_time_idx  = DEFAULT_DRUM_DELAY_TIME_IDX;
    p->delay_level     = 127;
    p->repeat_times    = 0;
    p->fb_velocity     = 0;
    p->fb_gate_time    = 0;
    p->fb_clock        = 0;
    p->delay_retrig    = 1;
    p->note_length_mode = 0;  /* `--` passthrough */
}

static void drum_pfx_init_defaults(drum_pfx_t *px, uint8_t t_idx, uint8_t l_idx) {
    memset(px, 0, sizeof(*px));
    px->gate_time   = 100;
    px->delay_time_idx = DEFAULT_DRUM_DELAY_TIME_IDX;
    px->cached_bpm  = (double)BPM_DEFAULT;
    px->rng         = seq8_rng_seed();   /* A9-lane */
    px->route       = ROUTE_SCHWUNG;
    px->looper_on   = 1;
    px->track_idx   = t_idx;
    px->lane_idx    = l_idx;
}

/* Copy per-lane drum pfx params into the lane's runtime drum_pfx_t surface.
 * Call this whenever the active clip changes (analogous to pfx_apply_params). */
static void drum_pfx_apply_params(drum_pfx_t *px, const drum_pfx_params_t *p) {
    px->gate_time       = p->gate_time;
    px->velocity_offset = p->velocity_offset;
    px->quantize        = p->quantize;
    px->delay_time_idx  = p->delay_time_idx;
    px->delay_level     = p->delay_level;
    px->repeat_times    = p->repeat_times;
    px->fb_velocity     = p->fb_velocity;
    px->fb_gate_time    = p->fb_gate_time;
    px->fb_clock        = p->fb_clock;
    px->delay_retrig    = p->delay_retrig;
}

/* Apply a single named param to a drum lane's pfx_params + runtime drum_pfx_t.
 * Handles the drum subset: gate_time, velocity_offset, quantize, delay_*, fb_*,
 * and the reset verbs pfx_reset / pfx_noteFx_reset / pfx_delay_reset. */
static void drum_pfx_set(seq8_instance_t *inst, seq8_track_t *tr,
                          drum_pfx_params_t *p, drum_pfx_t *px,
                          const char *key, const char *val) {
    (void)inst;
    if (!strcmp(key, "pfx_reset") || !strcmp(key, "pfx_noteFx_reset")) {
        p->gate_time         = 100;
        p->velocity_offset   = 0;
        p->quantize          = 0;
        p->note_length_mode  = 0;
    }
    if (!strcmp(key, "pfx_reset") || !strcmp(key, "pfx_delay_reset")) {
        /* A new lane's values (drum_pfx_params_init), as the melodic reset. */
        p->delay_time_idx = DEFAULT_DRUM_DELAY_TIME_IDX;
        p->delay_level    = 127;
        p->repeat_times   = 0;
        p->fb_velocity    = 0;
        p->fb_gate_time   = 0;
        p->fb_clock       = 0;
        p->delay_retrig   = 1;
    }
    /* Accept canonical names and melodic key aliases from applyBankParam dispatch */
    if (!strcmp(key, "gate_time")     || !strcmp(key, "noteFX_gate"))
        p->gate_time       = clamp_i(my_atoi(val), 0, 400);
    if (!strcmp(key, "velocity_offset") || !strcmp(key, "noteFX_velocity"))
        p->velocity_offset = clamp_i(my_atoi(val), -127, 127);
    if (!strcmp(key, "quantize"))
        p->quantize        = clamp_i(my_atoi(val), 0, 100);
    if (!strcmp(key, "delay_time_idx") || !strcmp(key, "delay_time"))
        p->delay_time_idx  = clamp_i(my_atoi(val), 0, 16);
    if (!strcmp(key, "delay_level"))
        p->delay_level     = clamp_i(my_atoi(val), 0, 127);
    if (!strcmp(key, "repeat_times")   || !strcmp(key, "delay_repeats"))
        p->repeat_times    = clamp_i(my_atoi(val), 0, 16);
    if (!strcmp(key, "fb_velocity")    || !strcmp(key, "delay_vel_fb"))
        p->fb_velocity     = clamp_i(my_atoi(val), -127, 127);
    if (!strcmp(key, "fb_gate_time")   || !strcmp(key, "delay_gate_fb"))
        p->fb_gate_time    = clamp_i(my_atoi(val), 0, 10);
    if (!strcmp(key, "fb_clock")       || !strcmp(key, "delay_clock_fb"))
        p->fb_clock        = clamp_i(my_atoi(val), -100, 100);
    if (!strcmp(key, "delay_retrig"))
        p->delay_retrig    = clamp_i(my_atoi(val), 0, 1);
    if (!strcmp(key, "note_length_mode") || !strcmp(key, "noteFX_length_mode"))
        p->note_length_mode = (uint8_t)clamp_i(my_atoi(val), 0, 8);
    /* Silence and sync note-offs when delay is cleared */
    if (!px) return;                 /* a clip that is not the active one: stored only */
    if (!strcmp(key, "pfx_delay_reset") || !strcmp(key, "pfx_reset") ||
            !strcmp(key, "delay_level") || !strcmp(key, "repeat_times")) {
        if (p->delay_level == 0 || p->repeat_times == 0)
            drum_pfx_note_off_imm(inst, tr, px, 0);
    }
    drum_pfx_apply_params(px, p);
    (void)tr;
}

/* Copy per-clip pfx params from active clip into tr->pfx (the render surface).
 * Call this whenever active_clip changes so the render path always sees the
 * correct clip's params via tr->pfx. */
static void pfx_apply_params(play_fx_t *fx, const clip_pfx_params_t *p) {
    fx->octave_shift    = p->octave_shift;
    fx->note_offset     = p->note_offset;
    fx->gate_time       = p->gate_time;
    fx->velocity_offset = p->velocity_offset;
    fx->quantize        = p->quantize;
    fx->octaver         = p->octaver;
    fx->harmonize_1     = p->harmonize_1;
    fx->harmonize_2     = p->harmonize_2;
    fx->harmonize_3     = p->harmonize_3;
    fx->delay_time_idx  = p->delay_time_idx;
    fx->delay_level     = p->delay_level;
    fx->repeat_times    = p->repeat_times;
    fx->fb_velocity     = p->fb_velocity;
    fx->fb_note         = p->fb_note;
    fx->fb_note_random      = p->fb_note_random;
    fx->fb_note_random_mode = p->fb_note_random_mode;
    fx->fb_gate_time    = p->fb_gate_time;
    fx->fb_clock        = p->fb_clock;
    fx->delay_retrig    = p->delay_retrig;
    fx->note_random      = p->note_random;
    fx->note_random_mode = p->note_random_mode;
    fx->note_random_walk = 0;   /* reset walk accumulator on clip switch */
    /* SEQ ARP — copy params without disturbing runtime state */
    fx->arp.style      = (uint8_t)clamp_i(p->seq_arp_style,    0, 9);
    fx->arp.rate_idx   = (uint8_t)clamp_i(p->seq_arp_rate,     0, 9);
    fx->arp.octaves = (int8_t)clamp_i(p->seq_arp_octaves, -ARP_MAX_OCTAVES, ARP_MAX_OCTAVES);
    fx->arp.gate_pct   = (uint16_t)clamp_i(p->seq_arp_gate,    1, 200);
    fx->arp.steps_mode = (uint8_t)clamp_i(p->seq_arp_steps_mode, 0, 2);
    fx->arp.retrigger  = (uint8_t)(p->seq_arp_retrigger != 0);
    fx->seq_arp_sync   = (uint8_t)(p->seq_arp_sync != 0);
    int i;
    for (i = 0; i < 8; i++) fx->arp.step_vel[i] = p->seq_arp_step_vel[i];
    for (i = 0; i < 8; i++) fx->arp.step_int[i] = p->seq_arp_step_int[i];
    fx->arp.step_loop_len = (uint8_t)clamp_i((int)p->seq_arp_step_loop_len, 1, 8);
}

static void pfx_sync_from_clip(seq8_track_t *tr) {
    if (tr->pad_mode == PAD_MODE_DRUM) {
        /* Drum clips are allocated lazily per-clip, so active_clip can point at
         * an unallocated (NULL) slot; guard the deref, per dsp/CLAUDE.md's rule
         * that every PAD_MODE_DRUM path also check tr->drum_clips[active_clip]. */
        drum_clip_t *dc = tr->drum_clips[tr->active_clip];
        if (dc) {
            int l;
            for (l = 0; l < DRUM_LANES; l++)
                drum_pfx_apply_params(&tr->drum_lane_pfx[l],
                                      &dl_r(dc, l)->pfx_params);
        }
        return;
    }
    pfx_apply_params(&tr->pfx, &tr->clips[tr->active_clip].pfx_params);
    tr->pa_seq_resync = 1;      /* a lane's playback value was live-only: it must go out again */
}

/* Anchor a drum lane's playhead to where it would be if the new clip's lane
 * params had been driving it since transport start. Keeps polyrhythmic lanes
 * (length<16, non-aligned cycles) in phase across clip switches mid-playback. */
static inline int8_t drum_lane_anchor_calc(seq8_instance_t *inst,
                                            seq8_track_t *tr, int dl,
                                            const clip_t *ncl);
static inline int8_t drum_lane_anchor_calc_at(seq8_track_t *tr, int dl,
                                              const clip_t *ncl, uint32_t elapsed);
static inline void drum_lane_anchor_playhead(seq8_instance_t *inst,
                                             seq8_track_t *tr, int dl,
                                             clip_t *ncl) {
    uint16_t ni;
    ncl->pp_dir_state = drum_lane_anchor_calc(inst, tr, dl, ncl);
    for (ni = 0; ni < ncl->note_count; ni++)
        ncl->notes[ni].suppress_until_wrap = 0;
}
/* The same for lane l of a drum clip, owned or not: an unowned lane is
 * Forward with no notes, so only the track's playhead moves. */
static inline void drum_lane_anchor_dc(seq8_instance_t *inst, seq8_track_t *tr,
                                       drum_clip_t *dc, int dl) {
    drum_lane_t *w = dl_rt(dc, dl);
    if (w) drum_lane_anchor_playhead(inst, tr, dl, &w->clip);
    else (void)drum_lane_anchor_calc(inst, tr, dl, &dl_r(dc, dl)->clip);
}
/* The same, `elapsed` ticks into the lane, whatever the master clock says. */
static inline void drum_lane_anchor_dc_at(seq8_track_t *tr, drum_clip_t *dc, int dl,
                                          uint32_t elapsed) {
    drum_lane_t *w = dl_rt(dc, dl);
    if (w) {
        uint16_t ni;
        w->clip.pp_dir_state = drum_lane_anchor_calc_at(tr, dl, &w->clip, elapsed);
        for (ni = 0; ni < w->clip.note_count; ni++)
            w->clip.notes[ni].suppress_until_wrap = 0;
    } else {
        (void)drum_lane_anchor_calc_at(tr, dl, &dl_r(dc, dl)->clip, elapsed);
    }
}
/* Phase-align lane dl's playhead (track state); returns the lane's pingpong
 * direction there, for the caller to store. */
static inline int8_t drum_lane_anchor_calc(seq8_instance_t *inst,
                                            seq8_track_t *tr, int dl,
                                            const clip_t *ncl) {
    return drum_lane_anchor_calc_at(tr, dl, ncl,
                                    (uint32_t)inst->global_tick * (uint32_t)TICKS_PER_STEP
                                    + (uint32_t)inst->master_tick_in_step);
}
static inline int8_t drum_lane_anchor_calc_at(seq8_track_t *tr, int dl,
                                              const clip_t *ncl, uint32_t elapsed) {
    uint16_t dlls  = ncl->loop_start;
    uint16_t dllen = ncl->length > 0 ? ncl->length : 1;
    uint16_t dltps = ncl->ticks_per_step > 0 ? ncl->ticks_per_step
                                             : (uint16_t)TICKS_PER_STEP;
    uint32_t steps   = elapsed / dltps;
    {
        /* Phase-align the playhead to where it would be if this lane had been
         * driving in its current direction since transport start — preserves
         * polyrhythmic phase across mid-play clip switches in all 4 modes. */
        uint16_t target;
        int8_t   target_pp = +1;
        switch (ncl->playback_dir) {
        case 1: /* Backward */
            target = (uint16_t)(dlls + (dllen - 1u - (steps % dllen)));
            break;
        case 2: { /* Pingpong Forward — Step style cycle=2L-2, Audio style cycle=2L */
            if (dllen <= 1) { target = dlls; break; }
            if (ncl->playback_audio_reverse) {
                /* Audio cycle = 2L. Endpoints play twice. Sequence 0,1,..,L-1,L-1,..,1,0,0,1,.. */
                uint32_t cyc = steps % (2u * (uint32_t)dllen);
                if (cyc < dllen)  { target = (uint16_t)(dlls + cyc);                       target_pp = +1; }
                else              { target = (uint16_t)(dlls + (2u * dllen - 1u - cyc));   target_pp = -1; }
            } else {
                uint32_t cyc = steps % (2u * (uint32_t)dllen - 2u);
                if (cyc <= (uint32_t)(dllen - 1)) { target = (uint16_t)(dlls + cyc);                       target_pp = +1; }
                else                              { target = (uint16_t)(dlls + (2u * dllen - 2u - cyc));   target_pp = -1; }
            }
            break;
        }
        case 3: { /* Pingpong Backward — Step style cycle=2L-2, Audio style cycle=2L */
            if (dllen <= 1) { target = dlls; break; }
            if (ncl->playback_audio_reverse) {
                uint32_t cyc = steps % (2u * (uint32_t)dllen);
                if (cyc < dllen)  { target = (uint16_t)(dlls + (dllen - 1u - cyc));       target_pp = -1; }
                else              { target = (uint16_t)(dlls + (cyc - dllen));            target_pp = +1; }
            } else {
                uint32_t cyc = steps % (2u * (uint32_t)dllen - 2u);
                if (cyc <= (uint32_t)(dllen - 1)) { target = (uint16_t)(dlls + (dllen - 1u - cyc));        target_pp = -1; }
                else                              { target = (uint16_t)(dlls + (cyc - (dllen - 1u)));     target_pp = +1; }
            }
            break;
        }
        case 0:
        default:
            target = (uint16_t)(dlls + (steps % dllen));
            break;
        }
        tr->drum_current_step[dl] = target;
        tr->drum_tick_in_step[dl] = elapsed % dltps;
        return target_pp;
    }
}

/* Anchor a melodic track's playhead to where it would be if the new clip had
 * been playing since transport start. Mirrors drum_lane_anchor_playhead but
 * for the single melodic playhead. */
static inline void melodic_anchor_at(seq8_track_t *tr, clip_t *ncl, uint32_t elapsed);
static inline void melodic_anchor_playhead(seq8_instance_t *inst,
                                           seq8_track_t *tr, clip_t *ncl) {
    melodic_anchor_at(tr, ncl, (uint32_t)inst->global_tick * (uint32_t)TICKS_PER_STEP
                               + (uint32_t)inst->master_tick_in_step);
}
/* The same, `elapsed` ticks into the clip, whatever the master clock says. */
/* Where a clip's playhead is `elapsed` ticks after it started from its top:
 * its step, its pingpong direction and the tick within the step. Pure — the
 * song launch (melodic_anchor_at) and Unroll (seq8_unroll.c) both use it. */
static inline void clip_anchor_pos(const clip_t *ncl, uint32_t elapsed,
                                   uint16_t *out_step, int8_t *out_pp, uint16_t *out_tis) {
    uint16_t ls  = ncl->loop_start;
    uint16_t len = ncl->length > 0 ? ncl->length : 1;
    uint16_t tps = ncl->ticks_per_step > 0 ? ncl->ticks_per_step
                                            : (uint16_t)TICKS_PER_STEP;
    uint32_t steps   = elapsed / tps;
    uint16_t target;
    int8_t   target_pp = +1;
    switch (ncl->playback_dir) {
    case 1: /* Backward */
        target = (uint16_t)(ls + (len - 1u - (steps % len)));
        break;
    case 2: { /* Pingpong Forward */
        if (len <= 1) { target = ls; break; }
        if (ncl->playback_audio_reverse) {
            uint32_t cyc = steps % (2u * (uint32_t)len);
            if (cyc < len)  { target = (uint16_t)(ls + cyc);                     target_pp = +1; }
            else            { target = (uint16_t)(ls + (2u * len - 1u - cyc));   target_pp = -1; }
        } else {
            uint32_t cyc = steps % (2u * (uint32_t)len - 2u);
            if (cyc <= (uint32_t)(len - 1)) { target = (uint16_t)(ls + cyc);                     target_pp = +1; }
            else                            { target = (uint16_t)(ls + (2u * len - 2u - cyc));   target_pp = -1; }
        }
        break;
    }
    case 3: { /* Pingpong Backward */
        if (len <= 1) { target = ls; break; }
        if (ncl->playback_audio_reverse) {
            uint32_t cyc = steps % (2u * (uint32_t)len);
            if (cyc < len)  { target = (uint16_t)(ls + (len - 1u - cyc));       target_pp = -1; }
            else            { target = (uint16_t)(ls + (cyc - len));            target_pp = +1; }
        } else {
            uint32_t cyc = steps % (2u * (uint32_t)len - 2u);
            if (cyc <= (uint32_t)(len - 1)) { target = (uint16_t)(ls + (len - 1u - cyc));       target_pp = -1; }
            else                            { target = (uint16_t)(ls + (cyc - (len - 1u)));     target_pp = +1; }
        }
        break;
    }
    case 0:
    default:
        target = (uint16_t)(ls + (steps % len));
        break;
    }
    *out_step = target;
    *out_pp   = target_pp;
    *out_tis  = (uint16_t)(elapsed % tps);
}
static inline void melodic_anchor_at(seq8_track_t *tr, clip_t *ncl, uint32_t elapsed) {
    uint16_t st, tis; int8_t pp;
    clip_anchor_pos(ncl, elapsed, &st, &pp, &tis);
    tr->current_step  = st;
    ncl->pp_dir_state = pp;
    tr->tick_in_step  = tis;
}

/* clip_init but its steps and notes arrays, which the caller resets (a
 * conversion does that a slice a block: clip_steps_reset, the notes memset) */
static void clip_init_fields(clip_t *cl) {
    cl->program = cl->bank_msb = cl->bank_lsb = -1;   /* unset: nothing sent */
    cl->length         = SEQ_STEPS_DEFAULT;
    cl->loop_start     = 0;
    cl->active         = 0;
    cl->clock_shift_pos = 0;
    cl->stretch_exp     = 0;
    cl->nudge_pos       = 0;
    cl->ticks_per_step  = TICKS_PER_STEP;
    clip_pfx_params_init(&cl->pfx_params);
    clip_bind(cl);                  /* a clip becomes live here: its arrays point at its own storage */
    {
        int ti;
        for (ti = 0; ti < NUM_TRACKS; ti++) {
            cl->cond_resp[ti] = 1;   /* responder ON by default */
            cl->cond_oct[ti]  = 0;   /* no octave offset */
            cl->cond_when[ti] = 0;   /* 0 = Next */
        }
        cl->cond_lock = 0;           /* CdLk Off (gate-hold) by default */
    }
    cl->loop_cycle = 0;
    cl->note_count = 0;
    cl->xs_n = 0;
    memset(cl->occ_cache, 0, sizeof(cl->occ_cache));
    cl->occ_dirty = 0;
    cl->playback_dir = 0;       /* Forward */
    cl->playback_audio_reverse = 0; /* Step style */
    cl->pp_dir_state = +1;
}
static void clip_init(clip_t *cl) {
    clip_init_fields(cl);
    clip_steps_reset(cl, 0, cl->cap);
    memset(cl->notes, 0, (size_t)cl->note_cap * sizeof(note_t));
}

#ifdef SEQ_CLIP_VERIFY
/* tests: every live clip's arrays point into its own storage — a whole-clip
 * copy that skipped clip_copy() leaves them on the source's. Live: the
 * Session rows, the hidden rows in use, every owned drum lane. */
static void clip_verify_all(seq8_instance_t *inst, const char *where) {
    for (int t = 0; t < NUM_TRACKS; t++) {
        seq8_track_t *tr = &inst->tracks[t];
        for (int c = 0; c < CLIP_SLOTS; c++) {
            if (!clip_idx_ok(c)) continue;
            if (c >= CLIP_HID0 && !(inst->hid_inited & (1ull << (c - CLIP_HID0)))) continue;
            if (!clip_bound_ok(&tr->clips[c])) {
                fprintf(stderr, "SEQ_CLIP_VERIFY (%s): t%d c%d arrays not its own\n", where, t, c);
                abort();
            }
            drum_clip_t *dc = tr->drum_clips[c];
            if (!dc) continue;
            for (int l = 0; l < DRUM_LANES; l++)
                if (dl_owned(dc, l) && !clip_bound_ok(&dl_r(dc, l)->clip)) {
                    fprintf(stderr, "SEQ_CLIP_VERIFY (%s): t%d c%d lane %d arrays not its own\n", where, t, c, l);
                    abort();
                }
        }
    }
    /* the copies held for Undo, Redo and a phrase preview */
    if (inst->undo_valid)
        for (int i = 0; i < (int)inst->undo_clip_count; i++)
            if (!clip_bound_ok(&inst->undo_clips[i])) {
                fprintf(stderr, "SEQ_CLIP_VERIFY (%s): undo %d arrays not its own\n", where, i); abort();
            }
    if (inst->redo_valid)
        for (int i = 0; i < (int)inst->redo_clip_count; i++)
            if (!clip_bound_ok(&inst->redo_clips[i])) {
                fprintf(stderr, "SEQ_CLIP_VERIFY (%s): redo %d arrays not its own\n", where, i); abort();
            }
    for (int i = 0; i < (int)inst->aud.n && i < AUD_MAX_LANES; i++)
        if (!clip_bound_ok(&inst->aud.backup[i])) {
            fprintf(stderr, "SEQ_CLIP_VERIFY (%s): preview backup %d arrays not its own\n", where, i); abort();
        }
    for (int i = 0; i < (int)inst->aud.sn && i < AUD_MAX_LANES; i++)
        if (!clip_bound_ok(&inst->aud.staged[i])) {
            fprintf(stderr, "SEQ_CLIP_VERIFY (%s): preview staged %d arrays not its own\n", where, i); abort();
        }
}
#define CLIP_VERIFY(inst, where) clip_verify_all((inst), (where))
#else
#define CLIP_VERIFY(inst, where) ((void)0)
#endif

/* Copy a clip's per-clip Conductor settings (responder mask / octave / when /
 * lock). These live on clip_t and must travel with clip/scene copy + cut. */
/* A clip's program change / bank select travels with it on copy and cut. */
static void clip_copy_program(clip_t *dst, const clip_t *src) {
    dst->program  = src->program;
    dst->bank_msb = src->bank_msb;
    dst->bank_lsb = src->bank_lsb;
}

static void clip_copy_cond_fields(clip_t *dst, const clip_t *src) {
    memcpy(dst->cond_resp, src->cond_resp, sizeof(dst->cond_resp));
    memcpy(dst->cond_oct,  src->cond_oct,  sizeof(dst->cond_oct));
    memcpy(dst->cond_when, src->cond_when, sizeof(dst->cond_when));
    dst->cond_lock = src->cond_lock;
}

static void drum_track_init(seq8_track_t *tr, int track_idx) {
    int l;
    /* NOTE: does NOT touch tr->drum_clips[] — at create_instance the calloc'd
     * struct already has NULL pointers, and on Clear Session the caller does
     * drum_clips_reset(inst, ) first (monotonic allocation: nulling a live pointer
     * here would leak it — see drum_clips_free). */
    for (l = 0; l < DRUM_LANES; l++) {
        tr->drum_rec_pending_tick[l]   = 0;
        tr->drum_rec_pending_step[l]   = 0;
        tr->drum_rec_pending_active[l] = 0;
        tr->drum_last_rec_step[l]      = -1;
        drum_pfx_init_defaults(&tr->drum_lane_pfx[l], (uint8_t)track_idx, (uint8_t)l);
    }
    tr->active_drum_lane  = 0;  /* Bundle 2A: JS pushes via tN_active_drum_lane */
    tr->drum_perform_mode = 0;  /* Bundle 2A: JS pushes via tN_drum_perform_mode */
    drum_lane_notes_default(tr);
}

/* ------------------------------------------------------------------ */
/* Note-centric helpers (Stage B+)                                     */
/* ------------------------------------------------------------------ */

/* Logical step for an absolute clip tick using midpoint assignment.
 * Modulo is against the clip's storage capacity (cap), not clip_len: with a
 * non-zero loop_start, clip_len is the window *size* and a note at an
 * absolute tick outside the window must still report its true step index
 * so the playhead (also absolute) can match it. */
/* A note's offset from the step note_step() gives it. A note in the clip's
 * top half step rounds to step 0: its offset is counted back from the clip's
 * end (a few ticks before step 0), not forward from step 0, which would not
 * fit an int16 once the clip is longer than 32,767 ticks. The note list
 * rebuilds it to the same tick either way. */
static inline int16_t note_step_off(uint32_t tick, uint16_t sidx, uint16_t tps, uint16_t cap) {
    int32_t off = (int32_t)tick - (int32_t)sidx * (int32_t)tps;
    if (sidx == 0 && off > (int32_t)tps) off -= (int32_t)(cap ? cap : SEQ_STEPS) * (int32_t)tps;
    return (int16_t)off;
}

static uint16_t note_step(uint32_t tick, uint16_t cap, uint16_t tps) {
    uint32_t shifted = tick + (uint32_t)(tps / 2);
    return (uint16_t)((shifted / (uint32_t)tps) % (uint32_t)(cap ? cap : SEQ_STEPS));
}

/* Find all active note indices in step S; returns count. */
static int notes_in_step(clip_t *cl, uint16_t s, uint16_t *idxs, int max_out) {
    int count = 0;
    uint16_t i;
    for (i = 0; i < cl->note_count && count < max_out; i++) {
        if (!cl->notes[i].active) continue;
        if (note_step(cl->notes[i].tick, cl->cap, cl->ticks_per_step) == s)
            idxs[count++] = i;
    }
    return count;
}

/* Rebuild the 256-bit occupancy cache from notes[]. */
static void clip_occ_update(clip_t *cl) {
    memset(cl->occ_cache, 0, sizeof(cl->occ_cache));
    uint16_t i;
    for (i = 0; i < cl->note_count; i++) {
        if (!cl->notes[i].active) continue;
        uint16_t s = note_step(cl->notes[i].tick, cl->cap, cl->ticks_per_step);
        if (s < SEQ_STEPS) cl->occ_cache[s >> 3] |= (uint8_t)(1u << (s & 7));   /* the first 256 steps */
    }
    cl->occ_dirty = 0;
}

static void clip_clear_suppress(clip_t *cl) {
    uint16_t i;
    for (i = 0; i < cl->note_count; i++)
        cl->notes[i].suppress_until_wrap = 0;
}

/* Where the master clock is, in ticks. */
static uint32_t master_abs_tick(const seq8_instance_t *inst);

/* A held note recorded into a clip the song has since left: one note, in the
 * clip it started in, as long as it was really held (capped as any gate). */
static void rec_close_carried(const seq8_instance_t *inst, seq8_track_t *tr, int ri) {
    clip_t *cl = &tr->clips[tr->rec_pending[ri].clip];
    const uint16_t tps = cl->ticks_per_step ? cl->ticks_per_step : TICKS_PER_STEP;
    uint32_t gate = master_abs_tick(inst) - tr->rec_pending[ri].abs_on;
    uint32_t gmax = (uint32_t)cl->cap * tps;
    const uint32_t on_tick = tr->rec_pending[ri].tick_at_on;
    if (gmax > 65535) gmax = 65535;
    if (gate < 1) gate = 1;
    if (gate > gmax) gate = gmax;
    for (uint16_t ni = cl->note_count; ni-- > 0; ) {
        note_t *n = &cl->notes[ni];
        if (n->active && n->pitch == tr->rec_pending[ri].pitch && n->tick == on_tick) {
            n->gate = (uint16_t)gate;
            const uint16_t sidx = note_step(on_tick, cl->cap, tps);
            if (sidx < cl->cap && cl->steps[sidx]) cl->step_gate[sidx] = (uint16_t)gate;
            break;
        }
    }
}

/* Finalize gates for notes still held in rec_pending at disarm time.
 * Must be called BEFORE clip_clear_suppress so suppress_until_wrap is still set. */
static void finalize_pending_notes(clip_t *cl, seq8_track_t *tr) {
    uint16_t tps = cl->ticks_per_step;
    NIDX_DROP(tr);                   /* gates change below */
    uint32_t clip_ticks = (uint32_t)cl->length * tps;
    if (clip_ticks == 0) { tr->rec_pending_count = 0; return; }
    /* Window-anchored — see record_note_on. */
    uint32_t off_tick = tr->current_clip_tick;
    uint32_t gmax = (uint32_t)cl->cap * tps;
    if (gmax > 65535) gmax = 65535;
    int ri;
    for (ri = 0; ri < (int)tr->rec_pending_count; ri++) {
        if (g_inst && tr->rec_pending[ri].clip != tr->active_clip
                && cl == &tr->clips[tr->active_clip]) {
            rec_close_carried(g_inst, tr, ri);
            continue;
        }
        uint32_t on_tick = tr->rec_pending[ri].tick_at_on;
        /* the release moves with an un-grooved note-on (record_note_off) */
        uint32_t eff_off = groove_shift_clip_tick(cl, off_tick, (int32_t)tr->rec_pending[ri].groove_shift);
        uint32_t gate_ticks = (eff_off >= on_tick) ? eff_off - on_tick
                                                   : clip_ticks - on_tick + eff_off;
        if (gate_ticks < 1) gate_ticks = 1;
        if (gate_ticks > gmax) gate_ticks = gmax;
        /* Update matching note in notes[] — scan newest first */
        uint16_t ni;
        for (ni = (cl->note_count > 0 ? cl->note_count - 1 : 0);
             ni < cl->note_count; ni--) {
            note_t *n = &cl->notes[ni];
            if (n->active
                    && n->pitch == tr->rec_pending[ri].pitch
                    && n->tick  == on_tick) {
                n->gate = (uint16_t)gate_ticks;
                uint16_t sidx = (uint16_t)(on_tick / tps);
                if (sidx < cl->cap && cl->steps[sidx])
                    cl->step_gate[sidx] = (uint16_t)gate_ticks;
                break;
            }
            if (ni == 0) break;
        }
    }
    tr->rec_pending_count = 0;
}

/* Insert a note; write all fields before incrementing note_count (render-thread safe). */
static int clip_insert_note(clip_t *cl, uint32_t tick, uint16_t gate,
                             uint8_t pitch, uint8_t vel) {
    if (cl->note_count >= cl->note_cap) return -1;
    int idx = (int)cl->note_count;
    cl->notes[idx].tick              = tick;
    cl->notes[idx].gate              = gate;
    cl->notes[idx].pitch             = pitch;
    cl->notes[idx].vel               = vel;
    cl->notes[idx].suppress_until_wrap = 0;
    cl->notes[idx].pad[0]            = 0;
    cl->notes[idx].pad[1]            = 0;
    cl->notes[idx].active            = 1;   /* activate last */
    cl->note_count++;
    cl->occ_dirty = 1;
#if SEQ8_DEBUG_PROBES
    /* Z4 probe: log every insertion into t1/c0 with caller-trace stub.
     * HOT PATH — fires on every clip note insert (e.g. step-edit rebuilds). */
    if (g_inst && cl == &g_inst->tracks[1].clips[0]) {
        char _zb[160]; snprintf(_zb, sizeof(_zb),
            "Z4 INSERT t1/c0 tick=%u pitch=%u vel=%u gate=%u nc_after=%u rec=%d cit=%d",
            (unsigned)tick, (unsigned)pitch, (unsigned)vel, (unsigned)gate,
            (unsigned)cl->note_count, (int)g_inst->tracks[1].recording,
            (int)g_inst->count_in_ticks);
        seq8_ilog(g_inst, _zb);
    }
#endif
    return idx;
}

/* ------------------------------------------------------------------ */
/* Notes the instrument's MIDI effect generated  (slot_fx_note)         */
/* ------------------------------------------------------------------ */
/*
 * A track's instrument can carry a MIDI effect that GENERATES notes — a drum
 * pattern from the clock, an arpeggio from its own tick. With "Notes to Seq"
 * on for that effect (the chain key `midi_fx_to_host`), the host hands each
 * generated note here, after this module's render for the frame
 * (move_plugin_slot_midi_v1, below).
 *
 * They are treated as LIVE INPUT on the track that owns the instrument:
 *
 *   recording (or in the count-in's last eighth)  ->  written into the clip
 *   otherwise, and only on the ACTIVE track        ->  kept by Capture
 *
 * ⚠ NEVER EMITTED. The note has already sounded — it came from the
 * instrument. Nothing here may reach live_note_on / pfx_note_on or any other
 * send: that would play it a second time, into the effect that made it.
 *
 * ⚠ Not pad input: LIVE ARP on the track, the pad mute and VelIn do not apply.
 * The pattern's own velocities are kept.
 *
 * ⚠ NO DUPLICATES. A generator repeats its bar for as long as it runs, and a
 * take usually spans several laps of the clip. Melodic: a pitch already on a
 * step is not added again. Drum: a hit is written only to an EMPTY step, the
 * rule Note Repeat recording already follows.
 *
 * ⚠ Capture is the active track's only. The ring is one ring for the whole
 * engine, wiped when the active track changes and cleared by "latest pass
 * wins"; a generator on another track must not be able to do either to what
 * the user just played.
 *
 * Timing: the note is stamped with the clip position at the hand-off, at
 * most one audio block (2.9 ms) after it sounded — well inside a step.
 */

/* The track whose instrument is chain slot `slot`, or NULL. */
static seq8_track_t *slot_owner_track(seq8_instance_t *inst, int slot) {
    int t;
    for (t = 0; t < NUM_TRACKS; t++) {
        seq8_track_t *tr = &inst->tracks[t];
        if (tr->pfx.route == ROUTE_SCHWUNG && (int)tr->pfx.slot == slot) return tr;
    }
    return NULL;
}

static void slot_fx_record_melodic_on(seq8_instance_t *inst, seq8_track_t *tr,
                                      int preroll, uint8_t pitch, uint8_t vel) {
    clip_t  *cl         = &tr->clips[tr->active_clip];
    uint16_t tps        = cl->ticks_per_step;
    uint32_t clip_ticks = (uint32_t)cl->length * tps;
    if (clip_ticks == 0) return;
    /* Window-anchored, as every recorder is. Count-in: the window's start. */
    uint32_t abs_tick = preroll ? (uint32_t)cl->loop_start * tps : tr->current_clip_tick;
    /* The track's own Input Quantize, as for a pad. */
    int32_t rec_shift = 0;
    if (tr->drum_inp_quant > 0) {
        uint32_t qt = (uint32_t)DRUM_INQ_TICKS[tr->drum_inp_quant];
        abs_tick = ((abs_tick + qt / 2) / qt) * qt;
    } else if (!preroll) {
        uint32_t was = abs_tick;
        abs_tick  = groove_shift_clip_tick(cl, abs_tick,
                        groove_record_shift(inst, tr, groove_master_tick(inst)));
        rec_shift = (int32_t)abs_tick - (int32_t)was;
    }
    uint16_t sidx = note_step(abs_tick, cl->cap, tps);
    /* Already there from an earlier lap? */
    {
        uint16_t ni;
        for (ni = 0; ni < cl->note_count; ni++) {
            const note_t *n = &cl->notes[ni];
            if (n->active && n->pitch == pitch && note_step(n->tick, cl->cap, tps) == sidx) return;
        }
    }
    int rni = clip_insert_note(cl, abs_tick, (uint16_t)GATE_TICKS, pitch, vel);
    if (rni < 0) return;
    cl->notes[rni].suppress_until_wrap = 1;
    if (tr->fx_pending_count < 16) {
        tr->fx_pending[tr->fx_pending_count].pitch      = pitch;
        tr->fx_pending[tr->fx_pending_count].tick_at_on = abs_tick;
        tr->fx_pending[tr->fx_pending_count].groove_shift = (int16_t)rec_shift;
        tr->fx_pending_count++;
    }
    /* The step mirror, rounded with note_step() like its readers. */
    if (sidx < cl->cap) {
        int16_t off = note_step_off(abs_tick, sidx, tps, cl->cap);
        if (!cl->steps[sidx] && cl->step_note_count[sidx] > 0) {
            int si;
            for (si = 0; si < 8; si++) {
                cl->step_notes[sidx][si]       = 0;
                cl->note_tick_offset[sidx][si] = 0;
            }
            cl->step_note_count[sidx] = 0;
            cl->step_vel[sidx]  = (uint8_t)SEQ_VEL;
            cl->step_gate[sidx] = (uint16_t)GATE_TICKS;
        }
        if (cl->step_note_count[sidx] < 8) {
            int ni2 = (int)cl->step_note_count[sidx];
            if (ni2 == 0) {
                cl->step_vel[sidx]  = vel;
                cl->step_gate[sidx] = (uint16_t)GATE_TICKS;
            }
            cl->step_notes[sidx][ni2]       = pitch;
            cl->note_tick_offset[sidx][ni2] = off;
            cl->step_note_count[sidx]++;
            cl->steps[sidx] = 1;
            cl->active      = 1;
            LRS_SET(tr, sidx);
        }
    }
    rui_content(inst);
}

/* The generated note ended: its length is the distance to here. */
static void slot_fx_record_melodic_off(seq8_track_t *tr, uint8_t pitch) {
    clip_t  *cl         = &tr->clips[tr->active_clip];
    uint16_t tps        = cl->ticks_per_step;
    uint32_t clip_ticks = (uint32_t)cl->length * tps;
    int ri;
    for (ri = 0; ri < (int)tr->fx_pending_count; ri++)
        if (tr->fx_pending[ri].pitch == pitch) break;
    if (ri >= (int)tr->fx_pending_count) return;
    uint32_t on_tick = tr->fx_pending[ri].tick_at_on;
    int32_t  shift   = (int32_t)tr->fx_pending[ri].groove_shift;   /* read before the slot is reused */
    tr->fx_pending[ri] = tr->fx_pending[--tr->fx_pending_count];
    if (clip_ticks == 0) return;
    /* the release moves with an un-grooved note-on, so the note keeps its length */
    uint32_t off_tick   = groove_shift_clip_tick(cl, tr->current_clip_tick, shift);
    uint32_t gate_ticks = (off_tick >= on_tick) ? off_tick - on_tick
                                                : clip_ticks - on_tick + off_tick;
    uint32_t gmax = (uint32_t)cl->cap * tps;
    if (gmax > 65535) gmax = 65535;
    if (gate_ticks < 1) gate_ticks = 1;
    if (gate_ticks > gmax) gate_ticks = gmax;
    uint16_t ni;
    for (ni = (uint16_t)(cl->note_count > 0 ? cl->note_count - 1 : 0); ni < cl->note_count; ni--) {
        note_t *n = &cl->notes[ni];
        if (n->active && n->pitch == pitch && n->tick == on_tick) {
            n->gate = (uint16_t)gate_ticks;
            break;
        }
        if (ni == 0) break;
    }
    {
        uint16_t sidx = note_step(on_tick, cl->cap, tps);
        if (sidx < cl->cap && cl->steps[sidx] && cl->step_notes[sidx][0] == pitch)
            cl->step_gate[sidx] = (uint16_t)gate_ticks;
    }
}

/* Drum track: the hit goes to the lane that answers to its note, on the step
 * the lane's playhead is nearest — and only if that step is empty. */
static void slot_fx_record_drum_on(seq8_instance_t *inst, seq8_track_t *tr,
                                   int preroll, uint8_t pitch, uint8_t vel) {
    drum_clip_t *dc = tr->drum_clips[tr->active_clip];
    int lane;
    if (!dc) return;
    for (lane = 0; lane < DRUM_LANES; lane++)
        if (tr->drum_lane_note[lane] == pitch) break;
    if (lane == DRUM_LANES) return;                 /* no lane plays this note */
    const clip_t *rrc = &dl_r(dc, lane)->clip;
    const uint16_t r_ls = rrc->loop_start;
    const uint16_t r_le = (uint16_t)(r_ls + rrc->length);
    uint16_t rs  = preroll ? r_ls : tr->drum_current_step[lane];
    int16_t  off = preroll ? 0 : (int16_t)tr->drum_tick_in_step[lane];
    if (rs < r_ls || rs >= r_le || rs >= rrc->cap) return;
    if (!preroll && tr->drum_inp_quant == 0)
        groove_shift_drum_pos(rrc, &rs, &off, groove_record_shift(inst, tr, groove_master_tick(inst)));
    if (off >= (int16_t)(TICKS_PER_STEP / 2)) {     /* past the middle: the next step */
        rs = (uint16_t)(rs + 1);
        if (rs >= r_le) rs = r_ls;
        off -= (int16_t)TICKS_PER_STEP;
    }
    if (tr->drum_inp_quant > 0) off = 0;            /* Input Quantize on: on the grid */
    if (rs >= rrc->cap || rrc->step_note_count[rs] != 0) return;
    drum_lane_t *rwl = dl_w_pool(inst, dc, lane);
    if (!rwl) return;                               /* no spare lane ready */
    clip_t *rlc = &rwl->clip;
    rlc->step_notes[rs][0]       = pitch;
    rlc->note_tick_offset[rs][0] = off;
    rlc->step_vel[rs]  = vel;
    rlc->step_gate[rs] = (uint16_t)GATE_TICKS;
    rlc->step_note_count[rs] = 1;
    rlc->steps[rs] = 1;
    rlc->active    = 1;
    clip_migrate_to_notes(rlc);
    rwl->nidx.cl = NULL;         /* the lane's notes moved: its index rebuilds */
    /* It has just sounded, from the instrument: the lane must not play it
     * again before the clip comes round (as for a recorded pad hit). */
    {
        const int32_t rec_tick = (int32_t)rs * (int32_t)rlc->ticks_per_step + (int32_t)off;
        uint16_t ni;
        for (ni = 0; ni < rlc->note_count; ni++)
            if ((int32_t)rlc->notes[ni].tick == rec_tick) rlc->notes[ni].suppress_until_wrap = 1;
    }
    rui_content(inst);
}

/* Record a note that came out of the track's instrument's MIDI effect, if the
 * track is recording (or in its count-in's last eighth). Returns 1 if it was
 * the recorder's to take. */
static int slot_fx_record(seq8_instance_t *inst, seq8_track_t *tr, int is_on, uint8_t d1, uint8_t d2) {
    const int tidx = (int)(tr - inst->tracks);
    const int drum = (tr->pad_mode == PAD_MODE_DRUM);
    /* The count-in's last eighth, as for every other recorder. */
    const int preroll = (!tr->recording && inst->count_in_ticks > 0 &&
                         inst->count_in_ticks <= (int32_t)(PPQN / 2) &&
                         (int)inst->count_in_track == tidx);
    if (!tr->recording && !preroll) return 0;
    if (drum) {
        if (is_on) slot_fx_record_drum_on(inst, tr, preroll, d1, d2);
    } else if (is_on) {
        slot_fx_record_melodic_on(inst, tr, preroll, d1, d2);
    } else if (tr->recording) {
        slot_fx_record_melodic_off(tr, d1);
    }
    return 1;
}

static void slot_fx_note(seq8_instance_t *inst, int slot, uint8_t status, uint8_t d1, uint8_t d2) {
    const uint8_t type = (uint8_t)(status & 0xF0);
    const int is_on  = (type == 0x90 && d2 > 0);
    const int is_off = (type == 0x80 || (type == 0x90 && d2 == 0));
    if ((!is_on && !is_off) || d1 > 127) return;
    seq8_track_t *tr = slot_owner_track(inst, slot);
    if (!tr) return;
    const int tidx = (int)(tr - inst->tracks);
    if (slot_fx_record(inst, tr, is_on, d1, d2)) return;
    if (tidx != (int)inst->active_track) return;
    capture_note_only(inst, tr, is_on, d1, d2);
}

/* PRE: what the track's effect made from what was PLAYED. It is played as if
 * it had been played (live_note_on / live_note_off — LIVE ARP, the sequencer's
 * own effects, Capture, all as for a pad), with pre_returning set so it is not
 * sent back in, and recorded in place of what was played (record_note_on and
 * its siblings skip a PRE track). LIVE ARP records its own output, so a track
 * with it on is not recorded twice. Anything other than a note goes out as
 * the track's own output. */
static void pre_handback(seq8_instance_t *inst, seq8_track_t *tr, uint8_t status, uint8_t d1, uint8_t d2) {
    const uint8_t type = (uint8_t)(status & 0xF0);
    const int is_on  = (type == 0x90 && d2 > 0);
    const int is_off = (type == 0x80 || (type == 0x90 && d2 == 0));
    if (type < 0x80 || type > 0xE0 || d1 > 127) return;
    if (!is_on && !is_off) {
        pfx_emit(&tr->pfx, (uint8_t)(type | (tr->channel & 0x0F)), d1, d2);
        return;
    }
    inst->pre_returning = 1;
    if (is_on) live_note_on(inst, tr, d1, d2);
    else       live_note_off(inst, tr, d1);
    inst->pre_returning = 0;
    if (!tr->tarp_on || !pad_mode_pitched(tr->pad_mode)) (void)slot_fx_record(inst, tr, is_on, d1, d2);
    rui_content(inst);
}

/* POST: what the track's module made from what the track played. It goes
 * through the track's own effects -- NOTE FX, HARMZ, MIDI delay, SEQ ARP --
 * to where the track's notes go, past the module (via_slot_divert). Not as a
 * pad (live_note_on): what was played is already recorded and captured, and
 * LIVE ARP ran before the module. Not swung again: what went in was. Its
 * note-offs are the module's, so each is a release, not a gate. A drum
 * track's note plays on the lane whose note it is; one that is no lane's has
 * nowhere to sound (as a pad, and as a bake). */
static void post_handback(seq8_instance_t *inst, seq8_track_t *tr, uint8_t status, uint8_t d1, uint8_t d2) {
    const uint8_t type = (uint8_t)(status & 0xF0);
    const int is_on  = (type == 0x90 && d2 > 0);
    const int is_off = (type == 0x80 || (type == 0x90 && d2 == 0));
    if (type < 0x80 || type > 0xE0 || d1 > 127) return;
    if (!is_on && !is_off) {
        pfx_emit(&tr->pfx, (uint8_t)(type | (tr->channel & 0x0F)), d1, d2);
        return;
    }
    const int held_bypass = inst->emit_bypass_swing;
    if (is_on) tr->post.n_back++;
    inst->post_returning = 1;
    inst->emit_bypass_swing = 1;
    if (tr->pad_mode == PAD_MODE_DRUM) {
        const drum_clip_t *dc = tr->drum_clips[tr->active_clip];
        int l = -1, i;
        if (is_off && tr->post.ret_lane[d1]) l = tr->post.ret_lane[d1] - 1;   /* where it went */
        for (i = 0; l < 0 && dc && i < DRUM_LANES; i++)
            if (tr->drum_lane_note[i] == d1) l = i;
        if (l >= 0) {
            if (is_on) { drum_pfx_note_on(inst, tr, &tr->drum_lane_pfx[l], d1, d2); tr->post.ret_lane[d1] = (uint8_t)(l + 1); }
            else       { drum_pfx_note_off_imm(inst, tr, &tr->drum_lane_pfx[l], d1); tr->post.ret_lane[d1] = 0; }
        }
    } else if (is_on) {
        pfx_note_on(inst, tr, d1, d2);
    } else {
        pfx_note_off_imm(inst, tr, d1);
    }
    inst->emit_bypass_swing = held_bypass;
    inst->post_returning = 0;
}

/* The host's entry (plugin_api_v1.h, MOVE_PLUGIN_SLOT_MIDI_V1_SYMBOL): called
 * on the audio thread after render_block, once per generated message. */
static void slot_midi_body(void *instance, int slot, const uint8_t *msg, int len) {
    seq8_instance_t *inst = (seq8_instance_t *)instance;
    if (!inst || !msg || len < 2 || slot < 0 || slot >= SEQ8_CHAIN_SLOTS) return;
    if ((msg[0] & 0xE0) == 0x80) inst->note_epoch++;   /* only a note on / off can be recorded */
    {
        int t;
        for (t = 0; t < NUM_TRACKS; t++) {
            seq8_track_t *tr = &inst->tracks[t];
            if ((int)tr->pfx.slot != slot || tr->pfx.route == ROUTE_NONE) continue;
            /* A PRE effect: its output is what was played (pre_handback). */
            if (tr->fx_pre) { pre_handback(inst, tr, msg[0], msg[1], len >= 3 ? msg[2] : 0); return; }
            /* A POST module: its output plays through the track's effects. */
            if (tr->fx_post) { post_handback(inst, tr, msg[0], msg[1], len >= 3 ? msg[2] : 0); return; }
        }
    }
    if (len < 3) return;
    slot_fx_note(inst, slot, msg[0], msg[1], msg[2]);
}

/* ------------------------------------------------------------------ */
/* Remote-UI note-centric editing helpers (piano roll).                 */
/* These edit notes[] directly (the canonical playback model) and run   */
/* only from set_param context, which the host drains at audio-buffer   */
/* boundaries — never concurrent with render — so array rewrites are     */
/* safe (same contract clip_migrate_to_notes already relies on).        */
/* ------------------------------------------------------------------ */

/* Bump the remote-UI revision so the browser notices device/remote edits, and
 * mark for a FULL on-device re-sync (scope unknown). Use rui_mark() instead when
 * the touched clip is known — it lets the on-device JS re-read just that clip. */
static inline void rui_touch(seq8_instance_t *inst) {
    if (!inst) return;
    inst->rui_rev++;
    inst->rui_content_rev++;
    inst->rui_dirty_full = 1;
}

/* Bump ONLY the browser-facing content rev — for content changes the device
 * JS must NOT resync on (its own live recording / arp record / state loads it
 * initiated). RT-safe: a single increment. */
static inline void rui_content(seq8_instance_t *inst) {
    if (!inst) return;
    inst->rui_content_rev++;
}

/* Discrete-op mark that must never resync the device JS MID-RECORDING (the
 * 2026-07-06 record-disarm-hang class): while the track is live-recording
 * (e.g. a pfx knob turned during a take), bump content only; otherwise a
 * normal rui_mark. */
static inline void rui_mark_rec(seq8_instance_t *inst, seq8_track_t *tr, int t, int c) {
    if (tr && tr->recording) rui_content(inst);
    else rui_mark(inst, t, c);
}

/* Bump the revision AND record clip (t,c) as dirty for a targeted on-device
 * re-sync. Dedups; on overflow or an already-full state, degrades to full. */
static inline void rui_mark(seq8_instance_t *inst, int t, int c) {
    if (!inst) return;
    inst->rui_rev++;
    inst->rui_content_rev++;
    if (inst->rui_dirty_full) return;
    if (t < 0 || t >= NUM_TRACKS || !clip_idx_ok(c)) { inst->rui_dirty_full = 1; return; }
    for (uint8_t i = 0; i < inst->rui_dirty_n; i++)
        if (inst->rui_dirty_t[i] == (uint8_t)t && inst->rui_dirty_c[i] == (uint8_t)c) return;
    if (inst->rui_dirty_n >= RUI_DIRTY_MAX) { inst->rui_dirty_full = 1; return; }
    inst->rui_dirty_t[inst->rui_dirty_n] = (uint8_t)t;
    inst->rui_dirty_c[inst->rui_dirty_n] = (uint8_t)c;
    inst->rui_dirty_n++;
}

/* Find an active note by exact tick+pitch. Returns index or -1. */
static int clip_find_note(clip_t *cl, uint32_t tick, uint8_t pitch) {
    uint16_t i;
    for (i = 0; i < cl->note_count; i++)
        if (cl->notes[i].active && cl->notes[i].tick == tick && cl->notes[i].pitch == pitch)
            return (int)i;
    return -1;
}

/* Drop tombstoned (active==0) notes, packing survivors down. Reclaims slots
 * so add/del/move churn from the piano roll never starves MAX_NOTES_PER_CLIP. */
static void clip_compact_notes(clip_t *cl) {
    uint16_t w = 0, r;
    for (r = 0; r < cl->note_count; r++) {
        if (!cl->notes[r].active) continue;
        if (w != r) cl->notes[w] = cl->notes[r];
        w++;
    }
    for (r = w; r < cl->note_count; r++) cl->notes[r].active = 0;
    cl->note_count = w;
    cl->occ_dirty = 1;
}

/* Apply one piano-roll note op to a melodic clip. op: a/d/m/r/v.
 *   a tick pitch [vel] [gate]      add (deduped on tick+pitch)
 *   d tick pitch                   delete (tombstone)
 *   m oldtick oldpitch newtick newpitch   move (in place)
 *   r tick pitch newgate           resize gate
 *   v tick pitch newvel            set velocity
 * Returns 1 if the clip changed. Clamps all inputs to the clip window. */
static int clip_note_apply_op(clip_t *cl, char op, const char *args) {
    uint32_t maxtick = (uint32_t)cl->length * cl->ticks_per_step;
    if (maxtick == 0) maxtick = 1;
    long a[4] = {0,0,0,0}; int na = 0; const char *p = args;
    while (na < 4) {
        while (*p == ' ') p++;
        if (!*p || *p == ';') break;
        a[na++] = my_atoi(p);
        while (*p && *p != ' ' && *p != ';') p++;
    }
    switch (op) {
    case 'a': {
        if (na < 2) return 0;
        uint32_t tick = (uint32_t)clamp_i((int)a[0], 0, (int)maxtick - 1);
        uint8_t  pitch = (uint8_t)clamp_i((int)a[1], 0, 127);
        uint8_t  vel   = (uint8_t)clamp_i(na > 2 ? (int)a[2] : SEQ_VEL, 1, 127);
        uint16_t gate  = (uint16_t)clamp_i(na > 3 ? (int)a[3] : GATE_TICKS, 1, 65535);
        if (clip_find_note(cl, tick, pitch) >= 0) return 0;   /* no duplicate */
        return clip_insert_note(cl, tick, gate, pitch, vel) >= 0 ? 1 : 0;
    }
    case 'd': {
        if (na < 2) return 0;
        int idx = clip_find_note(cl, (uint32_t)a[0], (uint8_t)clamp_i((int)a[1], 0, 127));
        if (idx < 0) return 0;
        cl->notes[idx].active = 0; cl->occ_dirty = 1; return 1;
    }
    case 'm': {
        if (na < 4) return 0;
        int idx = clip_find_note(cl, (uint32_t)a[0], (uint8_t)clamp_i((int)a[1], 0, 127));
        if (idx < 0) return 0;
        cl->notes[idx].tick  = (uint32_t)clamp_i((int)a[2], 0, (int)maxtick - 1);
        cl->notes[idx].pitch = (uint8_t)clamp_i((int)a[3], 0, 127);
        cl->occ_dirty = 1; return 1;
    }
    case 'r': {
        if (na < 3) return 0;
        int idx = clip_find_note(cl, (uint32_t)a[0], (uint8_t)clamp_i((int)a[1], 0, 127));
        if (idx < 0) return 0;
        cl->notes[idx].gate = (uint16_t)clamp_i((int)a[2], 1, 65535); return 1;
    }
    case 'v': {
        if (na < 3) return 0;
        int idx = clip_find_note(cl, (uint32_t)a[0], (uint8_t)clamp_i((int)a[1], 0, 127));
        if (idx < 0) return 0;
        cl->notes[idx].vel = (uint8_t)clamp_i((int)a[2], 1, 127); return 1;
    }
    }
    return 0;
}

/* An Audio clip's step holds one slice, the newest (as a step tap does,
 * `_toggle`). After a piano-roll add or move lands a note, drop every other
 * note in its step. Same parse and clamps as clip_note_apply_op. */
static void clip_note_keep_one(clip_t *cl, char op, const char *args) {
    uint32_t maxtick = (uint32_t)cl->length * cl->ticks_per_step;
    if (maxtick == 0) maxtick = 1;
    long a[4] = {0,0,0,0}; int na = 0; const char *p = args;
    while (na < 4) {
        while (*p == ' ') p++;
        if (!*p || *p == ';') break;
        a[na++] = my_atoi(p);
        while (*p && *p != ' ' && *p != ';') p++;
    }
    int ti = (op == 'm') ? 2 : 0;
    if (na < ti + 2) return;
    uint32_t tick = (uint32_t)clamp_i((int)a[ti], 0, (int)maxtick - 1);
    uint8_t pitch = (uint8_t)clamp_i((int)a[ti + 1], 0, 127);
    int keep = clip_find_note(cl, tick, pitch);
    if (keep < 0) return;
    uint16_t tps = cl->ticks_per_step ? cl->ticks_per_step : TICKS_PER_STEP;
    uint16_t s = note_step(tick, cl->cap, tps);
    for (int i = 0; i < (int)cl->note_count; i++) {
        if (i == keep || !cl->notes[i].active) continue;
        if (note_step(cl->notes[i].tick, cl->cap, tps) == s) { cl->notes[i].active = 0; cl->occ_dirty = 1; }
    }
}

/* Commit note edits: reclaim tombstones, re-derive the step/LED view, mark dirty.
 * (t,c) = the clip being finalized so the on-device JS re-syncs just it (drum
 * callers pass the active drum-clip index). */
static void clip_note_finalize(seq8_instance_t *inst, clip_t *cl, int t, int c) {
    clip_compact_notes(cl);
    clip_build_steps_from_notes(cl);
    rui_mark(inst, t, c);
    inst->state_dirty = 1;
}

/* Drop every note of a clip and its derived step view. Leaves resolution,
 * length, play effects and automation alone — the caller sets what it needs.
 * (MIDI import's replace; `_clear` does the same wipe plus its own resets.) */
static void clip_wipe_notes(clip_t *cl) {
    int i;
    for (i = 0; i < (int)cl->cap; i++) {
        cl->steps[i] = 0;
        memset(cl->step_notes[i], 0, 8);
        cl->step_note_count[i] = 0;
        cl->step_vel[i]  = (uint8_t)SEQ_VEL;
        cl->step_gate[i] = (uint16_t)GATE_TICKS;
        memset(cl->note_tick_offset[i], 0, 8 * sizeof(int16_t));
    }
    cl->active = 0;
    cl->note_count = 0;
    memset(cl->notes, 0, (size_t)cl->note_cap * sizeof(note_t));
    cl->occ_dirty = 1;
}

/* Set a clip's grid for an import: resolution, length, loop from the top.
 * Existing notes (a merge into an empty clip has none) are rescaled to the
 * new resolution as `_resolution` does, so nothing jumps position. */
static void clip_import_frame(clip_t *cl, uint16_t tps, uint16_t len) {
    uint16_t old = cl->ticks_per_step;
    if (old && old != tps) {
        uint16_t ni;
        for (ni = 0; ni < cl->note_count; ni++) {
            note_t *n = &cl->notes[ni];
            n->tick = (uint32_t)((uint64_t)n->tick * tps / old);
            uint32_t ng = (uint32_t)((uint64_t)n->gate * tps / old);
            n->gate = (uint16_t)(ng < 1 ? 1 : (ng > 65535 ? 65535 : ng));
        }
    }
    cl->ticks_per_step = tps;
    cl->length = len;
    cl->loop_start = 0;
    cl->occ_dirty = 1;
}

/* ---- phrase preview (tN_audclip) ---------------------------------------- */
/* The live clip (or drum lane) a preview swaps in and out — to WRITE it: a
 * drum lane is materialised (from the pool: aud_apply runs on the render
 * thread while playing). NULL when there is none. */
static clip_t *aud_live(seq8_instance_t *inst, int t, int c, int lane) {
    seq8_track_t *tr = &inst->tracks[t];
    drum_lane_t *dl;
    if (lane == 0xFF) return &tr->clips[c];
    if (!tr->drum_clips[c]) return NULL;
    dl = dl_w_pool(inst, tr->drum_clips[c], lane);
    return dl ? &dl->clip : NULL;
}
/* ...and to read it. */
static const clip_t *aud_live_r(seq8_instance_t *inst, int t, int c, int lane) {
    seq8_track_t *tr = &inst->tracks[t];
    if (lane == 0xFF) return &tr->clips[c];
    return tr->drum_clips[c] ? &dl_r(tr->drum_clips[c], lane)->clip : NULL;
}
/* Does the preview hold a grown clip or lane it replaced (in a backup)? */
static int aud_holds_grown(const seq8_instance_t *inst) {
    for (int j = 0; j < inst->aud.n && j < AUD_MAX_LANES; j++) if (inst->aud.backup[j].ext) return 1;
    return 0;
}
/* Put the original back AT ONCE if a preview holds anything on track t, and
 * forget the preview. The load keys call this first, so their undo snapshot is
 * of the ORIGINAL clip, never of a phrase being auditioned. */
static void aud_release_track(seq8_instance_t *inst, int t) {
    audclip_t *a = &inst->aud;
    int i;
    if (a->track != t || (!a->active && !a->pending)) return;
    for (i = 0; i < a->n; i++) {
        clip_t *live = aud_live(inst, a->track, a->clip, a->lanes[i]);
        if (live) clip_hand_over(live, &a->backup[i]);   /* (a grown one's block goes back with it) */
    }
    a->n = 0;
    a->sn = 0;
    a->active = 0;
    a->pending = 0;
}
/* After lane `lane` of the previewed clip changed under the playhead: end its
 * sounding note and put its playhead in phase. */
static void aud_settle(seq8_instance_t *inst, seq8_track_t *tr, audclip_t *a, uint8_t lane, clip_t *live) {
    int is_active = ((int)tr->active_clip == a->clip);
    if (lane == 0xFF) {
        if (is_active) silence_track_notes_v2(inst, tr);
        if (is_active && inst->playing) melodic_anchor_playhead(inst, tr, live);
        else if (is_active) { if (tr->current_step >= live->length) tr->current_step = 0; if (tr->tick_in_step >= live->ticks_per_step) tr->tick_in_step = 0; }
    } else {
        drum_pfx_note_off_imm(inst, tr, &tr->drum_lane_pfx[lane], tr->drum_lane_note[lane]);
        if (is_active && inst->playing) drum_lane_anchor_playhead(inst, tr, lane, live);
        else if (is_active) { tr->drum_current_step[lane] = 0; tr->drum_tick_in_step[lane] = 0; }
    }
}
/* Swap the staged phrase in (and the lanes it no longer names back), or every
 * original back. Runs on the beat from the render loop while playing, at once
 * while stopped; either way single-threaded with set_param. Playheads are
 * re-anchored to the master clock so the new material lands in phase. */
static void aud_apply(seq8_instance_t *inst) {
    audclip_t *a = &inst->aud;
    int p = a->pending, i, j;
    a->pending = 0;
    if (p) inst->note_epoch_t[a->track]++;   /* the clips' notes change under the note index */
    if (!p) return;
    seq8_track_t *tr = &inst->tracks[a->track];
    if (p == 1) {
        for (i = 0; i < a->sn; i++) {
            clip_t *live = aud_live(inst, a->track, a->clip, a->slanes[i]);
            if (!live) continue;
            for (j = 0; j < a->n && a->lanes[j] != a->slanes[i]; j++) {}
            if (j == a->n) {
                if (a->n >= AUD_MAX_LANES) continue;
                clip_hand_over(&a->backup[a->n], live);   /* a grown one: its block, moved */
                a->lanes[a->n++] = a->slanes[i];
            }
            clip_copy(live, &a->staged[i]);
            aud_settle(inst, tr, a, a->slanes[i], live);
        }
    }
    /* Lanes held but not (or no longer) staged come back. */
    for (j = 0; j < a->n; ) {
        int keep = 0;
        if (p == 1) for (i = 0; i < a->sn; i++) if (a->slanes[i] == a->lanes[j]) { keep = 1; break; }
        if (keep) { j++; continue; }
        clip_t *live = aud_live(inst, a->track, a->clip, a->lanes[j]);
        if (live) { clip_hand_over(live, &a->backup[j]); aud_settle(inst, tr, a, a->lanes[j], live); }
        a->n--;
        if (j < a->n) { a->lanes[j] = a->lanes[a->n]; clip_hand_over(&a->backup[j], &a->backup[a->n]); }
    }
    a->active = a->n > 0;
    rui_mark(inst, a->track, a->clip);
}

/* Drum-lane note op for the remote piano roll. A lane is monophonic at a fixed
 * pitch (lane_note), so ops key off tick only; pitch is forced to lane_note.
 *   t tick [vel] [gate]   toggle a hit at tick (add if absent, else remove)
 *   a tick [vel] [gate]   add (no-op if a hit already exists at tick)
 *   d tick                delete the hit at tick
 *   v tick vel            set velocity
 *   r tick gate           set gate
 *   m oldtick newtick      move in time
 * Returns 1 if the lane changed. */
static int lane_note_apply_op(clip_t *cl, uint8_t lane_note, char op, const char *args) {
    uint32_t maxtick = (uint32_t)cl->length * cl->ticks_per_step;
    if (maxtick == 0) maxtick = 1;
    long a[3] = {0,0,0}; int na = 0; const char *p = args;
    while (na < 3) {
        while (*p == ' ') p++;
        if (!*p || *p == ';') break;
        a[na++] = my_atoi(p);
        while (*p && *p != ' ' && *p != ';') p++;
    }
    if (na < 1) return 0;
    uint32_t tick = (uint32_t)clamp_i((int)a[0], 0, (int)maxtick - 1);
    int idx = -1; uint16_t i;
    for (i = 0; i < cl->note_count; i++)
        if (cl->notes[i].active && cl->notes[i].tick == tick) { idx = (int)i; break; }
    switch (op) {
    case 't':
        if (idx >= 0) { cl->notes[idx].active = 0; cl->occ_dirty = 1; return 1; }
        /* fall through to add */
    case 'a': {
        if (idx >= 0) return 0;
        uint8_t  vel  = (uint8_t)clamp_i(na > 1 ? (int)a[1] : SEQ_VEL, 1, 127);
        uint16_t gate = (uint16_t)clamp_i(na > 2 ? (int)a[2] : GATE_TICKS, 1, 65535);
        return clip_insert_note(cl, tick, gate, lane_note, vel) >= 0 ? 1 : 0;
    }
    case 'd':
        if (idx < 0) return 0;
        cl->notes[idx].active = 0; cl->occ_dirty = 1; return 1;
    case 'v':
        if (idx < 0 || na < 2) return 0;
        cl->notes[idx].vel = (uint8_t)clamp_i((int)a[1], 1, 127); return 1;
    case 'r':
        if (idx < 0 || na < 2) return 0;
        cl->notes[idx].gate = (uint16_t)clamp_i((int)a[1], 1, 65535); return 1;
    case 'm':
        if (idx < 0 || na < 2) return 0;
        cl->notes[idx].tick = (uint32_t)clamp_i((int)a[1], 0, (int)maxtick - 1);
        cl->occ_dirty = 1; return 1;
    }
    return 0;
}

/* Distribute 'hits' evenly across 'len' steps; returns count placed (<= hits, <= len).
 * Positions written ascending to out[]. First hit always at step 0.
 * Integer Bresenham distribution (pos[i] = (i * len) / hits) — yields the same
 * 0-anchored even spacing as classic Bjorklund for musical use. */
static int bjorklund_positions(int hits, int len, int *out) {
    if (hits <= 0 || len <= 0) return 0;
    if (hits > len) hits = len;
    int i;
    for (i = 0; i < hits; i++) out[i] = (i * len) / hits;
    return hits;
}

/* Rebuild step arrays from notes[] — used after v=11 state load. */
/* Notes [from, to) onto their steps (steps already cleared for them). */
static void clip_place_notes(clip_t *cl, uint32_t from, uint32_t to) {
    uint32_t ni;
    cl->occ_dirty = 1;
    if (to > cl->note_count) to = cl->note_count;
    for (ni = from; ni < to; ni++) {
        note_t *n = &cl->notes[ni];
        if (!n->active) continue;
        uint16_t sidx = note_step(n->tick, cl->cap, cl->ticks_per_step);
        if (sidx >= cl->cap || cl->step_note_count[sidx] >= 8) continue;
        int idx = (int)cl->step_note_count[sidx];
        if (idx == 0) {
            cl->step_vel[sidx]  = n->vel;
            cl->step_gate[sidx] = n->gate;
        }
        cl->step_notes[sidx][idx] = n->pitch;
        cl->note_tick_offset[sidx][idx] =
            note_step_off(n->tick, sidx, cl->ticks_per_step, cl->cap);
        cl->step_note_count[sidx]++;
        cl->steps[sidx] = 1;
        cl->active = 1;
    }
}
static void clip_build_steps_from_notes(clip_t *cl) {
    int s;
    for (s = 0; s < (int)cl->cap; s++) {
        cl->steps[s] = 0;
        memset(cl->step_notes[s], 0, 8);
        cl->step_note_count[s] = 0;
        cl->step_vel[s]  = (uint8_t)SEQ_VEL;
        cl->step_gate[s] = (uint16_t)GATE_TICKS;
        memset(cl->note_tick_offset[s], 0, 8 * sizeof(int16_t));
    }
    cl->active = 0;
    clip_place_notes(cl, 0, cl->note_count);
}

/* notes[] made to agree with the step arrays, which an edit (or a load) has
 * just written. A step the edit left as its notes already are keeps those
 * notes: the step holds one velocity and one length for all of them, and at
 * most 8, so rebuilding it would level a chord's own velocities and drop what
 * did not fit. A step that changed is rebuilt from the arrays, each note still
 * where it was and of its pitch keeping its marks (note_t pad: how a written-in
 * copy strikes it, its own Slicer sound). */
typedef struct { uint8_t hit, un; } clip_mig_t;         /* a step's listed notes found (a bit each); bit 0 others, 1 a note of its velocity, 2 of its length */
static void clip_migrate_to_notes(clip_t *cl) {
    const int tps = (int)cl->ticks_per_step, cap = (int)cl->cap;
    /* Iterate full storage extent, not just the loop window: with a non-zero
     * loop_start the window is a playback subset and step_notes[] outside it
     * must still rebuild into cl->notes[] to preserve out-of-window content. */
    const int clip_ticks = cap * tps;
    clip_mig_t st[cap > 0 ? cap : 1];
    note_t marked[CLIP_MIG_MARKS];
    int s, ni, k, kept = 0, nm = 0;
    memset(st, 0, sizeof st);
    if (cl->note_count > cl->note_cap) cl->note_count = cl->note_cap;
    for (ni = 0; tps > 0 && ni < (int)cl->note_count; ni++) {
        const note_t *n = &cl->notes[ni];
        if (!n->active) continue;
        s = note_step(n->tick, cl->cap, cl->ticks_per_step);
        if (s >= cap) continue;
        const int off = note_step_off(n->tick, (uint16_t)s, cl->ticks_per_step, cl->cap), cnt = cl->step_note_count[s];
        for (k = 0; k < cnt && k < 8; k++)
            if (!((st[s].hit >> k) & 1u) && cl->step_notes[s][k] == n->pitch && cl->note_tick_offset[s][k] == off) break;
        if (k < cnt && k < 8) st[s].hit |= (uint8_t)(1u << k);
        else st[s].un |= 1;
        if (n->vel == cl->step_vel[s]) st[s].un |= 2;
        if (n->gate == cl->step_gate[s]) st[s].un |= 4;
    }
    for (s = 0; s < cap; s++) {                /* hit: 1 = the step as its notes are */
        const int cnt = cl->step_note_count[s];
        st[s].hit = cnt > 0 && st[s].hit == (uint8_t)((1u << (cnt < 8 ? cnt : 8)) - 1u)
                 && (st[s].un & 6) == 6 && (cnt >= 8 || !(st[s].un & 1));
    }
    for (ni = 0; tps > 0 && ni < (int)cl->note_count; ni++) {
        const note_t n = cl->notes[ni];
        if (!n.active) continue;
        s = note_step(n.tick, cl->cap, cl->ticks_per_step);
        if (s < cap && st[s].hit) { cl->notes[kept] = n; cl->notes[kept++].suppress_until_wrap = 0; }
        else if ((n.pad[0] || n.pad[1]) && nm < CLIP_MIG_MARKS) marked[nm++] = n;
    }
    cl->note_count = (uint16_t)kept;
    memset(cl->notes + kept, 0, (size_t)(cl->note_cap - kept) * sizeof(note_t));
    cl->occ_dirty = 1;
    for (s = 0; s < cap; s++) {
        if (cl->step_note_count[s] == 0 || st[s].hit) continue;
        for (ni = 0; ni < (int)cl->step_note_count[s]; ni++) {
            int32_t abs_tick = (int32_t)s * tps
                               + (int32_t)cl->note_tick_offset[s][ni];
            if (abs_tick < 0) abs_tick += clip_ticks;
            if (abs_tick >= clip_ticks) abs_tick = clip_ticks - 1;
            const int at = clip_insert_note(cl, (uint32_t)abs_tick, cl->step_gate[s],
                                            cl->step_notes[s][ni], cl->step_vel[s]);
            for (k = 0; at >= 0 && k < nm; k++)
                if (marked[k].active && marked[k].tick == (uint32_t)abs_tick && marked[k].pitch == cl->step_notes[s][ni]) {
                    cl->notes[at].pad[0] = marked[k].pad[0];
                    cl->notes[at].pad[1] = marked[k].pad[1];
                    marked[k].active = 0;
                    break;
                }
            if (cl->note_count >= cl->note_cap) return;
        }
    }
}

/* A Slicer step's sound set (f: clip_t.xs's field, 0 Dir, 1 pitch, 2 start,
 * 3 length): its notes with a sound of their own (a written-in copy's) take it
 * too, or they would go on playing the old one. */
static void clip_xs_step_set(clip_t *cl, uint16_t s, int f, uint8_t v) {
    for (int i = 0; i < cl->note_count; i++) {
        note_t *n = &cl->notes[i];
        if (!n->active || !n->pad[0] || n->pad[0] > cl->xs_n || n->pad[1] || note_step(n->tick, cl->cap, cl->ticks_per_step) != s) continue;
        const int was = n->pad[0] - 1;
        uint8_t x[5];
        int q = 0, others = 0;
        memcpy(x, cl->xs[was], 5);
        x[f] = v;
        for (int k = 0; k < cl->note_count; k++) others |= k != i && cl->notes[k].active && cl->notes[k].pad[0] == was + 1;
        while (q < cl->xs_n && memcmp(cl->xs[q], x, 5)) q++;
        if (q == cl->xs_n) {
            if (!others) q = was;                      /* its own alone: changed in place */
            else if (cl->xs_n < CLIP_XS) cl->xs_n++;
            else { n->pad[0] = 0; continue; }          /* no room: it plays the step's */
            memcpy(cl->xs[q], x, 5);
        }
        n->pad[0] = (uint8_t)(q + 1);
    }
}

/* ------------------------------------------------------------------ */
/* LOOP-WINDOW TRANSFORMS                                               */
/*                                                                      */
/* Clock Shift, Nudge and Beat Stretch act on the steps the clip PLAYS: */
/* [loop_start, loop_start + length). They used to index [0, length),   */
/* so on a clip whose loop did not start at step 1 they moved notes the */
/* clip never plays (and Beat Stretch /2 wiped the rest of the clip).   */
/* With loop_start 0 each is exactly the old code — pinned against a    */
/* verbatim copy in tests/test_clock_shift_loop_start.c.                */
/* Step arrays only: callers rebuild notes[] (clip_migrate_to_notes).   */
/* ------------------------------------------------------------------ */

/* Per-step conditions — Iter, Random, Ratchet and the Slicer step fields —
 * travel with their step through Shift, Stretch and Double, as Crop and page
 * copy already carried them (ruled 2026-11-21: they used to stay put). */
#define CLIP_COND_ARRS(X) X(step_iter) X(step_random) X(step_ratchet) \
                          X(step_xrev) X(step_xsemi) X(step_xstart) X(step_xlen)
static void clip_copy_step_conds(clip_t *cl, int dst, int src) {
#define _CC(a) cl->a[dst] = cl->a[src];
    CLIP_COND_ARRS(_CC)
#undef _CC
}
/* Clearing a clip or lane clears its conditions with its notes (ruled
 * 2026-11-21: a clear used to leave Iter / Random / Ratchet behind). */
static void clip_clear_conds(clip_t *cl) {
#define _CZ(a) memset(cl->a, 0, cl->cap);
    CLIP_COND_ARRS(_CZ)
#undef _CZ
}
/* Rewrite the window's conditions: slot ls + x takes what slot ls + src[x]
 * held before (src[x] < 0 = cleared), for x in [0, n). Reads at most 256
 * steps from ls (the windows the transforms take). */
static void clip_remap_conds(clip_t *cl, int ls, const int *src, int n) {
    int x;
    const int w = (int)cl->cap - ls < SEQ_STEPS ? (int)cl->cap - ls : SEQ_STEPS;
    if (w <= 0) return;
#define _CR(a) { uint8_t t[SEQ_STEPS]; memcpy(t, cl->a + ls, (size_t)w); \
                 for (x = 0; x < n && x < w; x++) \
                     cl->a[ls + x] = (src[x] >= 0 && src[x] < w) ? t[src[x]] : 0; }
    CLIP_COND_ARRS(_CR)
#undef _CR
}

/* Rotate the window by one step: dir 1 = later (the last step wraps to the
 * first), anything else = earlier. Updates clock_shift_pos and active. */
static void clip_rotate_window(clip_t *cl, int dir) {
    const int len = (int)cl->length;
    const int first = (int)cl->loop_start;
    if (len < 2 || first + len > (int)cl->cap || len > SEQ_STEPS) return;   /* windows past 256 steps: not yet */
    const int last = first + len - 1;
    const size_t n = (size_t)(len - 1);
    uint8_t tmp_s, tmp_nc, tmp_ns[8], tmp_v;
    uint16_t tmp_g;
    int16_t tmp_toff[8];
    int from = dir == 1 ? last : first;    /* the step that wraps */
    int to   = dir == 1 ? first : last;
    int src  = dir == 1 ? first : first + 1;
    int dst  = dir == 1 ? first + 1 : first;
    tmp_s  = cl->steps[from];
    memcpy(tmp_ns, cl->step_notes[from], 8);
    tmp_nc = cl->step_note_count[from];
    tmp_v  = cl->step_vel[from];
    tmp_g  = cl->step_gate[from];
    memcpy(tmp_toff, cl->note_tick_offset[from], 8 * sizeof(int16_t));
    memmove(&cl->steps[dst],               &cl->steps[src],               n);
    memmove(&cl->step_notes[dst][0],       &cl->step_notes[src][0],       n * 8);
    memmove(&cl->step_note_count[dst],     &cl->step_note_count[src],     n);
    memmove(&cl->step_vel[dst],            &cl->step_vel[src],            n);
    memmove(&cl->step_gate[dst],           &cl->step_gate[src],           n * 2);
    memmove(&cl->note_tick_offset[dst][0], &cl->note_tick_offset[src][0], n * 8 * sizeof(int16_t));
    cl->steps[to]           = tmp_s;
    memcpy(cl->step_notes[to], tmp_ns, 8);
    cl->step_note_count[to] = tmp_nc;
    cl->step_vel[to]        = tmp_v;
    cl->step_gate[to]       = tmp_g;
    memcpy(cl->note_tick_offset[to], tmp_toff, 8 * sizeof(int16_t));
    {   /* the conditions rotate with their steps */
        int map[SEQ_STEPS], x;
        for (x = 0; x < len; x++) map[x] = dir == 1 ? (x + len - 1) % len : (x + 1) % len;
        clip_remap_conds(cl, first, map, len);
    }
    cl->clock_shift_pos = (uint16_t)((cl->clock_shift_pos + (uint16_t)(dir == 1 ? 1 : len - 1))
                                     % (uint16_t)len);
    int i, any = 0;
    for (i = first; i <= last; i++) if (cl->steps[i]) { any = 1; break; }
    cl->active = (uint8_t)any;
}

/* Nudge every note in the window by `dir` (+1/-1) ticks. A note that crosses
 * a step's midpoint moves to the neighbouring step, wrapping inside the
 * window. `at_midpoint`: the drum lanes cross AT the midpoint (>=), melodic
 * clips only PAST it (>) — two different feels, kept as they were. */
static void clip_nudge_window(clip_t *cl, int dir, int at_midpoint) {
    const int len = (int)cl->length;
    const int ls  = (int)cl->loop_start;
    if (len < 1 || ls + len > (int)cl->cap || len > SEQ_STEPS) return;   /* windows past 256 steps: not yet */
    int tps = (int)cl->ticks_per_step;
    int midpoint = tps / 2;
    /* crossing notes bounded at notes[] capacity; dst_off preserves absolute timing */
    struct { int16_t dst, dst_off; uint8_t pitch, vel, active; uint16_t gate; } cross[512];
    int ncross = 0;
    int s, ni, wi;
    for (s = ls; s < ls + len; s++) {
        if (cl->step_note_count[s] == 0) continue;
        wi = 0;
        for (ni = 0; ni < (int)cl->step_note_count[s]; ni++) {
            int new_off = (int)cl->note_tick_offset[s][ni] + dir;
            if (at_midpoint ? new_off >= midpoint : new_off > midpoint) {
                if (ncross < 512) {
                    cross[ncross].dst     = (int16_t)(ls + (s - ls + 1) % len);
                    cross[ncross].dst_off = (int16_t)(new_off - tps);
                    cross[ncross].pitch   = cl->step_notes[s][ni];
                    cross[ncross].vel     = cl->step_vel[s];
                    cross[ncross].gate    = cl->step_gate[s];
                    cross[ncross].active  = cl->steps[s];
                    ncross++;
                }
            } else if (new_off < -midpoint) {
                if (ncross < 512) {
                    cross[ncross].dst     = (int16_t)(ls + (s - ls - 1 + len) % len);
                    cross[ncross].dst_off = (int16_t)(new_off + tps);
                    cross[ncross].pitch   = cl->step_notes[s][ni];
                    cross[ncross].vel     = cl->step_vel[s];
                    cross[ncross].gate    = cl->step_gate[s];
                    cross[ncross].active  = cl->steps[s];
                    ncross++;
                }
            } else {
                cl->step_notes[s][wi]       = cl->step_notes[s][ni];
                cl->note_tick_offset[s][wi] = (int16_t)new_off;
                wi++;
            }
        }
        for (ni = wi; ni < (int)cl->step_note_count[s]; ni++) {
            cl->step_notes[s][ni]       = 0;
            cl->note_tick_offset[s][ni] = 0;
        }
        cl->step_note_count[s] = (uint8_t)wi;
        if (wi == 0) {
            cl->steps[s]     = 0;
            cl->step_vel[s]  = (uint8_t)SEQ_VEL;
            cl->step_gate[s] = (uint16_t)GATE_TICKS;
        }
    }
    { int ci;
      for (ci = 0; ci < ncross; ci++) {
        int dst = (int)cross[ci].dst;
        if (cl->step_note_count[dst] >= 8) continue;
        int slot = (int)cl->step_note_count[dst];
        cl->step_notes[dst][slot]       = cross[ci].pitch;
        cl->note_tick_offset[dst][slot] = cross[ci].dst_off;
        if (slot == 0) {
            cl->step_vel[dst]  = cross[ci].vel;
            cl->step_gate[dst] = cross[ci].gate;
        }
        if (cross[ci].active) cl->steps[dst] = 1;
        cl->step_note_count[dst]++;
      }
    }
    { int any2 = 0;
      for (s = ls; s < ls + len; s++) if (cl->steps[s]) { any2 = 1; break; }
      cl->active = (uint8_t)any2;
    }
    cl->nudge_pos += (int16_t)dir;
}

/* Can Beat Stretch run? 1 = yes; 0 = refused (x2 would carry the window past
 * the last step, or /2 of a 1-step window); -1 = /2 blocked because two active
 * steps would land on one. Touches nothing. */
static int clip_stretch_check(const clip_t *cl, int dir) {
    const int len = (int)cl->length;
    const int ls  = (int)cl->loop_start;
    int i;
    if (dir == 1) {
        if (ls + len * 2 > (int)cl->cap || len * 2 > SEQ_STEPS) return 0;
        /* ×2 grows the window over [ls+len, ls+2len). A step there holding a
         * note is content past the loop end — hidden, not junk (a shortened
         * lane keeps its hits) — and the doubling would overwrite it. Refuse
         * (-2, CROP FIRST) rather than destroy it silently. */
        for (i = ls + len; i < ls + len * 2; i++)
            if (cl->steps[i] || cl->step_note_count[i]) return -2;
        return 1;
    }
    if (len < 2 || ls + len > (int)cl->cap || len > SEQ_STEPS) return 0;
    uint8_t seen[SEQ_STEPS];
    memset(seen, 0, sizeof(seen));
    for (i = 0; i < len; i++) {
        if (cl->steps[ls + i]) {
            if (seen[i / 2]) return -1;
            seen[i / 2] = 1;
        }
    }
    return 1;
}

/* Beat Stretch x2 (dir 1) or /2 inside the window, anchored at loop_start.
 * Only [loop_start, loop_start + the larger length) changes. Call only after
 * clip_stretch_check returned 1. Updates length, stretch_exp and active. */
static void clip_stretch_window(clip_t *cl, int dir) {
    const int len = (int)cl->length;
    const int ls  = (int)cl->loop_start;
    int i, ni2;
    /* gate cap: per-clip resolution; capped at uint16_t max for large TPS */
    int gmax_bs = (int)cl->cap * cl->ticks_per_step; if (gmax_bs > 65535) gmax_bs = 65535;
    int off_clamp = cl->ticks_per_step - 1;
    if (dir == 1) {
        int new_len = len * 2;
        {   /* step i's conditions go to 2i; the new odd steps have none */
            int map[SEQ_STEPS], x;
            for (x = 0; x < new_len; x++) map[x] = (x & 1) ? -1 : x / 2;
            clip_remap_conds(cl, ls, map, new_len);
        }
        for (i = len - 1; i >= 1; i--) {
            int s = ls + i, d = ls + i * 2;
            int ng = (int)cl->step_gate[s] * 2;
            if (ng > gmax_bs) ng = gmax_bs;
            cl->steps[d]           = cl->steps[s];
            memcpy(cl->step_notes[d], cl->step_notes[s], 8);
            cl->step_note_count[d] = cl->step_note_count[s];
            cl->step_vel[d]        = cl->step_vel[s];
            cl->step_gate[d]       = (uint16_t)ng;
            for (ni2 = 0; ni2 < 8; ni2++) {
                int nt = (int)cl->note_tick_offset[s][ni2] * 2;
                if (nt > off_clamp) nt = off_clamp; else if (nt < -off_clamp) nt = -off_clamp;
                cl->note_tick_offset[d][ni2] = (int16_t)nt;
            }
            cl->steps[s] = 0;
        }
        /* the window's first step stays; scale its gate and offsets too */
        {
            int ng = (int)cl->step_gate[ls] * 2;
            if (ng > gmax_bs) ng = gmax_bs;
            cl->step_gate[ls] = (uint16_t)ng;
            for (ni2 = 0; ni2 < 8; ni2++) {
                int nt = (int)cl->note_tick_offset[ls][ni2] * 2;
                if (nt > off_clamp) nt = off_clamp; else if (nt < -off_clamp) nt = -off_clamp;
                cl->note_tick_offset[ls][ni2] = (int16_t)nt;
            }
        }
        for (i = 1; i < new_len; i += 2) {
            int d = ls + i;
            cl->steps[d]           = 0;
            memset(cl->step_notes[d], 0, 8);
            cl->step_note_count[d] = 0;
            cl->step_vel[d]        = SEQ_VEL;
            cl->step_gate[d]       = GATE_TICKS;
            memset(cl->note_tick_offset[d], 0, 8 * sizeof(int16_t));
        }
        cl->length = (uint16_t)new_len;
        cl->stretch_exp++;
    } else {
        /* Window-relative scratch: slot x is step ls + x. */
        uint8_t  tmp_steps[SEQ_STEPS];
        uint8_t  tmp_notes[SEQ_STEPS][8];
        uint8_t  tmp_nc[SEQ_STEPS];
        uint8_t  tmp_vel[SEQ_STEPS];
        uint16_t tmp_gate[SEQ_STEPS];
        int16_t  tmp_tick_offset[SEQ_STEPS][8];
        int      tmp_src[SEQ_STEPS];   /* which source step each slot took */
        for (i = 0; i < len; i++) {
            tmp_src[i] = -1;
            tmp_steps[i] = 0;
            memset(tmp_notes[i], 0, 8);
            tmp_nc[i]   = 0;
            tmp_vel[i]  = SEQ_VEL;
            tmp_gate[i] = GATE_TICKS;
            memset(tmp_tick_offset[i], 0, 8 * sizeof(int16_t));
        }
        /* First pass: active steps — these win any destination conflict */
        for (i = 0; i < len; i++) {
            int s = ls + i, d = i / 2;
            if (cl->steps[s] && !tmp_steps[d]) {
                int ng = ((int)cl->step_gate[s] + 1) / 2;
                if (ng < 1) ng = 1;
                tmp_src[d] = i;
                tmp_steps[d] = 1;
                memcpy(tmp_notes[d], cl->step_notes[s], 8);
                tmp_nc[d]   = cl->step_note_count[s];
                tmp_vel[d]  = cl->step_vel[s];
                tmp_gate[d] = (uint16_t)ng;
                for (ni2 = 0; ni2 < 8; ni2++)
                    tmp_tick_offset[d][ni2] = (int16_t)((int)cl->note_tick_offset[s][ni2] / 2);
            }
        }
        /* Second pass: inactive steps with notes — fill empty destinations only */
        for (i = 0; i < len; i++) {
            int s = ls + i, d = i / 2;
            if (!cl->steps[s] && cl->step_note_count[s] > 0 && tmp_nc[d] == 0) {
                int ng = ((int)cl->step_gate[s] + 1) / 2;
                if (ng < 1) ng = 1;
                /* tmp_steps[d] stays 0 (inactive) */
                tmp_src[d] = i;
                memcpy(tmp_notes[d], cl->step_notes[s], 8);
                tmp_nc[d]   = cl->step_note_count[s];
                tmp_vel[d]  = cl->step_vel[s];
                tmp_gate[d] = (uint16_t)ng;
                for (ni2 = 0; ni2 < 8; ni2++)
                    tmp_tick_offset[d][ni2] = (int16_t)((int)cl->note_tick_offset[s][ni2] / 2);
            }
        }
        /* Conditions follow the step whose notes won the slot; a slot with
         * no notes keeps the conditions of its first source that had any. */
        for (i = 0; i < len / 2; i++) if (tmp_src[i] < 0) {
            int a = 2 * i, b = 2 * i + 1, s0 = ls + a, s1 = ls + b;
            int ca = cl->step_iter[s0] | cl->step_random[s0] | cl->step_ratchet[s0] | cl->step_xrev[s0]
                   | cl->step_xsemi[s0] | cl->step_xstart[s0] | cl->step_xlen[s0];
            tmp_src[i] = ca ? a : (b < len ? b : -1);
        }
        clip_remap_conds(cl, ls, tmp_src, len);
        /* Back into the window only: whatever lies outside it is not ours. */
        memcpy(&cl->steps[ls],               tmp_steps,       (size_t)len);
        memcpy(&cl->step_notes[ls][0],       tmp_notes,       (size_t)len * 8);
        memcpy(&cl->step_note_count[ls],     tmp_nc,          (size_t)len);
        memcpy(&cl->step_vel[ls],            tmp_vel,         (size_t)len);
        memcpy(&cl->step_gate[ls],           tmp_gate,        (size_t)len * sizeof(uint16_t));
        memcpy(&cl->note_tick_offset[ls][0], tmp_tick_offset, (size_t)len * 8 * sizeof(int16_t));
        cl->length = (uint16_t)(len / 2);
        cl->stretch_exp--;
    }
    int any = 0;
    for (i = ls; i < ls + (int)cl->length; i++) if (cl->steps[i]) { any = 1; break; }
    cl->active = (uint8_t)any;
}

/* CROP: the loop window becomes the whole clip. Its steps move to
 * [0, length), everything else is cleared, loop_start becomes 0 and the
 * length stays. Every clip transform (Clock Shift, Nudge, Beat Stretch,
 * Legato, Zoom) needs the loop at step 1 and points the user here when it is
 * not; the window-aware helpers above stay correct for any loop start.
 * clip_crop_needed: 1 = the crop would change something (the loop starts
 * past step 1, or a step past the loop end holds a note). Touches nothing. */
static int clip_crop_needed(const clip_t *cl) {
    int s;
    if (cl->loop_start) return 1;
    for (s = (int)cl->length; s < (int)cl->cap; s++)
        if (cl->steps[s] || cl->step_note_count[s]) return 1;
    return 0;
}

/* Step arrays only: callers rebuild notes[] (clip_migrate_to_notes), move the
 * playhead and the automation (pa_link_crop, with the window read BEFORE this). */
static void clip_crop_window(clip_t *cl) {
    const int ls = (int)cl->loop_start;
    int len = (int)cl->length;
    int s, n;
    if (ls + len > (int)cl->cap) len = (int)cl->cap - ls;
    if (len < 0) len = 0;
    if (ls > 0 && len > 0) {
        const size_t k = (size_t)len;
        memmove(&cl->steps[0],               &cl->steps[ls],               k);
        memmove(&cl->step_notes[0][0],       &cl->step_notes[ls][0],       k * 8);
        memmove(&cl->step_note_count[0],     &cl->step_note_count[ls],     k);
        memmove(&cl->step_vel[0],            &cl->step_vel[ls],            k);
        memmove(&cl->step_gate[0],           &cl->step_gate[ls],           k * sizeof(uint16_t));
        memmove(&cl->note_tick_offset[0][0], &cl->note_tick_offset[ls][0], k * 8 * sizeof(int16_t));
        memmove(&cl->step_iter[0],           &cl->step_iter[ls],           k);
        memmove(&cl->step_random[0],         &cl->step_random[ls],         k);
        memmove(&cl->step_ratchet[0],        &cl->step_ratchet[ls],        k);
        memmove(&cl->step_xrev[0],        &cl->step_xrev[ls],        k);
        memmove(&cl->step_xsemi[0],        &cl->step_xsemi[ls],        k);
        memmove(&cl->step_xstart[0],        &cl->step_xstart[ls],        k);
        memmove(&cl->step_xlen[0],        &cl->step_xlen[ls],        k);
    }
    for (s = len; s < (int)cl->cap; s++) {
        cl->steps[s]           = 0;
        memset(cl->step_notes[s], 0, 8);
        cl->step_note_count[s] = 0;
        cl->step_vel[s]        = SEQ_VEL;
        cl->step_gate[s]       = GATE_TICKS;
        memset(cl->note_tick_offset[s], 0, 8 * sizeof(int16_t));
        cl->step_iter[s]       = 0;
        cl->step_random[s]     = 0;
        cl->step_ratchet[s]    = 0;
        cl->step_xrev[s]    = 0;
        cl->step_xsemi[s]    = 0;
        cl->step_xstart[s]    = 0;
        cl->step_xlen[s]    = 0;
    }
    /* An early note on the new first step would sit before tick 0, which the
     * note list wraps to the clip's END: it lands on step 1 instead. */
    for (n = 0; n < 8; n++)
        if (cl->note_tick_offset[0][n] < 0) cl->note_tick_offset[0][n] = 0;
    cl->loop_start = 0;
    {
        int any = 0;
        for (s = 0; s < len; s++) if (cl->steps[s]) { any = 1; break; }
        cl->active = (uint8_t)any;
    }
}

/* PAGE COPY: hold Loop + Copy, tap a page, tap another (pages are the 16
 * absolute 16-step pages the Loop view shows).
 *
 * The destination page becomes an exact copy of the source page AS IT PLAYS:
 * a source step outside the loop window copies as an empty step, so notes
 * left past the end of a clip that was shortened never ride along. An empty
 * source step clears the destination step (a page copy is a replica, as a
 * clip copy is). Cut then clears the source page's in-window steps.
 *
 * The window grows to take the destination page, at the back OR the front
 * (RULED, Josh 2026-09-30: a paste before the loop start moves the loop
 * start back). The steps between the old window and the new page are left as
 * they are, as lengthening with Loop + step leaves them.
 *
 * Notes only: no automation (RULED, the same as Copy + step).
 *
 * clip_page_copy_ok: 1 = the paste would run (both pages exist, differ, and
 * the source overlaps the window). Touches nothing, so a caller can refuse
 * BEFORE taking an undo snapshot. clip_page_copy: step arrays and window
 * only — callers rebuild notes[] and move the playhead. */
static int clip_page_copy_ok(const clip_t *cl, int src, int dst) {
    const int ls = (int)cl->loop_start, le = ls + (int)cl->length;
    if (src < 0 || src >= (int)cl->cap / 16 || dst < 0 || dst >= (int)cl->cap / 16) return 0;
    if (src == dst) return 0;
    return src * 16 < le && src * 16 + 16 > ls;
}

/* The verbs' payload: "src dst cut" (pages 0..15, cut 0/1). 0 = malformed. */
static int page_copy_args(const char *v, int *src, int *dst, int *cut) {
    int k[3], i;
    for (i = 0; i < 3; i++) {
        while (*v == ' ') v++;
        if (*v < '0' || *v > '9') return 0;
        k[i] = 0;
        while (*v >= '0' && *v <= '9') { if (k[i] < 1000) k[i] = k[i] * 10 + (*v - '0'); v++; }
    }
    *src = k[0]; *dst = k[1]; *cut = k[2] ? 1 : 0;
    return 1;
}

static void clip_step_wipe(clip_t *cl, int s) {
    cl->steps[s]           = 0;
    memset(cl->step_notes[s], 0, 8);
    cl->step_note_count[s] = 0;
    cl->step_vel[s]        = SEQ_VEL;
    cl->step_gate[s]       = GATE_TICKS;
    memset(cl->note_tick_offset[s], 0, 8 * sizeof(int16_t));
    cl->step_iter[s]       = 0;
    cl->step_random[s]     = 0;
    cl->step_ratchet[s]    = 0;
    cl->step_xrev[s]    = 0;
    cl->step_xsemi[s]    = 0;
    cl->step_xstart[s]    = 0;
    cl->step_xlen[s]    = 0;
}

static void clip_page_copy(clip_t *cl, int src, int dst, int cut) {
    const int ls = (int)cl->loop_start, le = ls + (int)cl->length;
    int i, n;
    for (i = 0; i < 16; i++) {
        const int s = src * 16 + i, d = dst * 16 + i;
        if (s < ls || s >= le) { clip_step_wipe(cl, d); continue; }
        cl->steps[d]           = cl->steps[s];
        memcpy(cl->step_notes[d], cl->step_notes[s], 8);
        cl->step_note_count[d] = cl->step_note_count[s];
        cl->step_vel[d]        = cl->step_vel[s];
        cl->step_gate[d]       = cl->step_gate[s];
        memcpy(cl->note_tick_offset[d], cl->note_tick_offset[s], 8 * sizeof(int16_t));
        cl->step_iter[d]       = cl->step_iter[s];
        cl->step_random[d]     = cl->step_random[s];
        cl->step_ratchet[d]    = cl->step_ratchet[s];
        cl->step_xrev[d]    = cl->step_xrev[s];
        cl->step_xsemi[d]    = cl->step_xsemi[s];
        cl->step_xstart[d]    = cl->step_xstart[s];
        cl->step_xlen[d]    = cl->step_xlen[s];
    }
    if (cut)
        for (i = 0; i < 16; i++) {
            const int s = src * 16 + i;
            if (s >= ls && s < le) clip_step_wipe(cl, s);
        }
    /* An early note pasted onto step 1 would sit before tick 0, which the
     * note list wraps to the clip's END (as clip_crop_window). */
    if (dst == 0)
        for (n = 0; n < 8; n++)
            if (cl->note_tick_offset[0][n] < 0) cl->note_tick_offset[0][n] = 0;
    {
        const int nls = dst * 16 < ls ? dst * 16 : ls;
        const int nle = dst * 16 + 16 > le ? dst * 16 + 16 : le;
        cl->loop_start = (uint16_t)nls;
        cl->length     = (uint16_t)(nle - nls);
    }
    {
        int s, any = 0;
        for (s = 0; s < (int)cl->cap; s++) if (cl->steps[s]) { any = 1; break; }
        cl->active = (uint8_t)any;
    }
}

static void seq8_clear_state(seq8_instance_t *inst) {
    int t, c;
    send_panic_ex(inst, 1);
    inst->playing        = 0;
    inst->count_in_ticks = 0;
    for (t = 0; t < NUM_TRACKS; t++) {
        seq8_track_t *tr = &inst->tracks[t];
        tr->note_active         = 0;
        tr->pending_note_count  = 0;
        tr->play_pending_count  = 0;
        tr->rec_pending_count   = 0;
        tr->pfx.event_count     = 0;
        memset(tr->pfx.active_notes, 0, sizeof(tr->pfx.active_notes));
        tr->clip_playing        = 0;
        tr->will_relaunch       = 0;
        tr->pending_page_stop   = 0;
        tr->recording_pending_page = 0;
        tr->recording_adaptive_arm = 0;
        tr->record_armed        = 0;
        tr->recording           = 0;
        tr->queued_clip         = -1;
        tr->active_clip         = 0;
        tr->current_step        = 0;
        tr->tick_in_step        = 0;
        tr->step_dispatch_mask  = 0;
        tr->next_early_mask     = 0;
        tr->current_clip_tick   = 0;
        for (c = 0; c < NUM_CLIPS; c++) {
            clip_release_request(inst, t, c);            /* a grown clip's block goes back */
            clip_init(&tr->clips[c]);
        }
    }
    inst->master_tick_in_step = 0;
    inst->arp_master_tick     = 0;
}

static void metro_wav_open(seq8_instance_t *inst, const char *module_dir) {
    char path[512];
    snprintf(path, sizeof(path), "%s/click-seq8.wav", module_dir);
    inst->metro_wav_fd = open(path, O_RDONLY);
    if (inst->metro_wav_fd < 0) return;

    struct stat st;
    if (fstat(inst->metro_wav_fd, &st) < 0 || st.st_size < 44) {
        close(inst->metro_wav_fd); inst->metro_wav_fd = -1; return;
    }
    inst->metro_wav_map_size = (size_t)st.st_size;
    inst->metro_wav_map = mmap(NULL, inst->metro_wav_map_size, PROT_READ, MAP_PRIVATE,
                               inst->metro_wav_fd, 0);
    if (inst->metro_wav_map == MAP_FAILED) {
        inst->metro_wav_map = NULL;
        close(inst->metro_wav_fd); inst->metro_wav_fd = -1; return;
    }

    const uint8_t *raw = (const uint8_t *)inst->metro_wav_map;
    if (memcmp(raw, "RIFF", 4) != 0 || memcmp(raw + 8, "WAVE", 4) != 0) goto fail;

    uint32_t offset = 12;
    uint16_t nch = 0, bps = 0, audio_fmt = 0;
    uint32_t data_off = 0, data_sz = 0;
    int found_fmt = 0, found_data = 0;
    while (offset + 8 <= inst->metro_wav_map_size) {
        const uint8_t *c = raw + offset;
        uint32_t csz = c[4] | ((uint32_t)c[5]<<8) | ((uint32_t)c[6]<<16) | ((uint32_t)c[7]<<24);
        if (memcmp(c, "fmt ", 4) == 0 && csz >= 16) {
            audio_fmt = (uint16_t)(c[8]  | (c[9] <<8));
            nch       = (uint16_t)(c[10] | (c[11]<<8));
            bps       = (uint16_t)(c[22] | (c[23]<<8));
            found_fmt = 1;
        } else if (memcmp(c, "data", 4) == 0) {
            data_off   = offset + 8;
            data_sz    = csz;
            found_data = 1;
            break;
        }
        offset += 8 + csz;
        if (csz & 1) offset++;
    }

    if (!found_fmt || !found_data || audio_fmt != 1 || bps != 16 || nch != 1) goto fail;
    if (data_off + data_sz > inst->metro_wav_map_size)
        data_sz = (uint32_t)(inst->metro_wav_map_size - data_off);

    inst->metro_wav_data   = (const int16_t *)(raw + data_off);
    inst->metro_wav_frames = data_sz / 2;
    return;

fail:
    munmap(inst->metro_wav_map, inst->metro_wav_map_size);
    inst->metro_wav_map  = NULL;
    close(inst->metro_wav_fd);
    inst->metro_wav_fd = -1;
}

/* Is this a session without Move? The stand-in host exports this symbol
 * (src/host/native_host.h NATIVE_HOST_SYMBOL, pinned by test_native_shim.sh)
 * and Move cannot. Asked once per instance, never on the audio thread. */
#define SEQ8_NATIVE_SYMBOL "dbx_native_driver"
#ifdef SEQ8_TESTING
static int seq8_test_native = 0;
#endif
static int seq8_native_session(void) {
#ifdef SEQ8_TESTING
    if (seq8_test_native) return 1;
#endif
    return dlsym(RTLD_DEFAULT, SEQ8_NATIVE_SYMBOL) != NULL;
}

static void *create_instance(const char *module_dir, const char *json_defaults) {
    cb_layout_init();                   /* once, before any thread can reserve a block */
    (void)json_defaults;

    seq8_instance_t *inst = (seq8_instance_t *)calloc(1, sizeof(seq8_instance_t));
    if (!inst) return NULL;
    if (!hid_storage_init(inst)) { hid_storage_free(inst); free(inst); return NULL; }
    g_inst = inst;
    inst->offline = json_defaults && strstr(json_defaults, "\"offline\"") != NULL;
    inst->native_mode = (uint8_t)seq8_native_session();
    au_init(inst);                 /* audio clips' defaults + the sample loader thread */
    if (!drum_empty_init() || !at_empty_init() || !state_buf_init(inst)) { au_shutdown(inst); hid_storage_free(inst); free(inst); g_inst = NULL; return NULL; }
    lane_pool_init(inst);          /* lazy drum lanes: pre-filled pool + its feeder thread */
    inst->undo_slc_t = inst->redo_slc_t = -1;
    memset(inst->amute_tgt, -1, sizeof inst->amute_tgt);   /* nothing asserted yet */

    inst->sample_rate    = (g_host && g_host->sample_rate > 0)
                           ? (float)g_host->sample_rate : 44100.0f;
    if (!inst->offline) {
        {   /* Capped, like the host's debug.log: past 1 MB this log becomes
             * <name>.log.1 (one previous kept) before it is opened again. */
            struct stat st;
            if (stat(SEQ8_LOG_PATH, &st) == 0 && st.st_size > 1048576)
                rename(SEQ8_LOG_PATH, SEQ8_LOG_PATH ".1");
        }
        inst->log_fp         = fopen(SEQ8_LOG_PATH, "a");
    }

    inst->rui_sel_lane  = -1;  /* remote-UI: melodic by default (calloc zeros the rest) */

    inst->pad_key      = 9;   /* A */
    inst->pad_scale    = 1;   /* Minor */
    inst->launch_quant = 0;   /* Now */
    groove_reset(&inst->groove);
    {   /* the clock, and a count so two instances made in one second differ */
        static uint32_t made;
        inst->groove_rng = ((uint32_t)time(NULL) * 2654435761u) ^ (++made * 0x9E3779B9u);
    }
    if (!inst->groove_rng) inst->groove_rng = 1;
    inst->metro_on     = 1;    /* default: Count (count-in only) */
    inst->metro_vol    = 80;
    inst->metro_wav_fd    = -1;
    inst->metro_wav_map   = NULL;
    inst->metro_wav_data  = NULL;
    inst->metro_wav_frames = 0;
    inst->metro_click_pos  = UINT32_MAX;
    metro_wav_open(inst, module_dir);
    inst->looper_sync            = 1;
    inst->looper_pending_silence = 0;
    inst->conductor_track        = -1;  /* no Conductor by default */
    inst->conductor_sounding     = 0;   /* transient live transposition offset */
    inst->conductor_off_deg      = 0;
    inst->conductor_off_semi     = 0;
    inst->conductor_held         = 0;   /* transient held-note count */
    inst->conductor_off_deg_prev  = 0;  /* transient Now-retrigger change detect */
    inst->conductor_off_semi_prev = 0;
    inst->conductor_sounding_prev = 0;
    memset(inst->perf_emitted_pitch, 0xFF, sizeof(inst->perf_emitted_pitch));
    memset(inst->pad_note_map, 0xFF, sizeof(inst->pad_note_map));
    memset(inst->pad_live_pitch, 0xFF, sizeof(inst->pad_live_pitch));
    memset(inst->pad_chord_n, 0, sizeof(inst->pad_chord_n));
    memset(inst->pad_live_n, 0, sizeof(inst->pad_live_n));
    memset(inst->ext_press_track, 0xFF, sizeof(inst->ext_press_track));
    memset(inst->pad_source_scratch, 0, sizeof(inst->pad_source_scratch)); /* PAD_SRC_NORMAL */
    memset(inst->drum_vel_zone_armed, 0, sizeof(inst->drum_vel_zone_armed));
    memset(inst->drum_last_vel_zone, 0, sizeof(inst->drum_last_vel_zone));
    /* NO IDENTITY, NO PATH, NOTHING LOADED. A fresh instance knows nothing
     * about which project it belongs to and does not go looking: it opens no
     * file here, and `state_path`/`state_uuid` stay empty (calloc'd above).
     *
     * This replaces a read of the host's identity pointer plus a prefix test
     * for a provisional uuid — the DSP deciding, from a file, which project it
     * was in. Two parties answering the same question is how a session ends up
     * saving somewhere nobody chose. JS drives every load now, off a
     * Move-CONFIRMED identity, and `awaiting_select` below is what makes the
     * gap between create_instance and that load safe rather than merely quiet. */

    /* Unique nonce: JS polls this to detect DSP hot-reload */
    inst->instance_nonce = (uint32_t)time(NULL) ^ (uint32_t)((uintptr_t)inst >> 3);
    /* Stir the clock into the random generators' seed state (see seq8_rng_seed). */
    seq8_rng_state ^= ((uint32_t)time(NULL) * 2654435761u) ^ (uint32_t)((uintptr_t)inst >> 3);   /* A9-stir */

    int t, c;
    for (t = 0; t < NUM_TRACKS; t++) {
        /* Default channels: track N → MIDI ch N (tracks 1-4 → ch 1-4 for Move,
         * tracks 5-8 → ch 5-8 for Schwung). */
        inst->tracks[t].channel     = (uint8_t)t;
        inst->tracks[t].queued_clip = -1;
        inst->tracks[t].pad_octave  = 3;
        inst->tracks[t].transpose   = 0;
        inst->tracks[t].pad_mode    = PAD_MODE_MELODIC_SCALE;
        for (c = 0; c < CLIP_HID0; c++)    /* a hidden row gets its defaults when first used */
            clip_init(&inst->tracks[t].clips[c]);
        drum_track_init(&inst->tracks[t], t);
        pfx_init_defaults(&inst->tracks[t].pfx);
        tarp_init_defaults(&inst->tracks[t]);
        drum_repeat_init_defaults(&inst->tracks[t]);
        inst->tracks[t].drum_repeat_sync = 1;
        /* AT automation: no block = no lanes (at_r reads the shared blank).
         * at_last_clip=0xFF forces a playback cache reset on first tick. */
        memset(inst->tracks[t].at_last_sent, 0xFF, AT_MAX_LANES);
        inst->tracks[t].at_last_clip = 0xFF;
        inst->tracks[t].pfx.looper_on = 1;
        inst->tracks[t].pfx.g_amt = inst->tracks[t].pfx.g_timing = inst->tracks[t].pfx.g_velocity = inst->tracks[t].pfx.g_random = -1;
        inst->tracks[t].pfx.track_idx = (uint8_t)t;
        /* Plays its OWN instrument. Explicit rather than left to the zeroed
         * allocation: this is a routing default, and a routing default that is
         * only true by accident of memory is one refactor from being wrong. */
        inst->tracks[t].pfx.midi_to = 0;
        { int _ml; for (_ml = 0; _ml < DRUM_LANES; _ml++) inst->tracks[t].drum_lane_pfx[_ml].midi_to = 0; }
        /* The track's OWN chain. Not a default, not a choice: a track owns its
         * instrument, so the slot IS the track index and `tN_slot` no longer
         * exists to say otherwise.
         * WARNING: still a product decision, not arithmetic. The modulo is a
         * BOUND, kept only so a build whose slot count is below its track count
         * cannot index out of range — if that ever happens two tracks fold onto
         * one instrument, which is the exact ambiguity this model makes
         * unrepresentable. Fix the counts, not this line. */
        {
            uint8_t _dsl = (uint8_t)(t % SEQ8_CHAIN_SLOTS);
            inst->tracks[t].pfx.slot = _dsl;
            { int _sl; for (_sl = 0; _sl < DRUM_LANES; _sl++) inst->tracks[t].drum_lane_pfx[_sl].slot = _dsl; }
        }
        inst->tracks[t].pfx.route = track_route_default(inst, t);
        { int _rl; for (_rl = 0; _rl < DRUM_LANES; _rl++) inst->tracks[t].drum_lane_pfx[_rl].route = inst->tracks[t].pfx.route; }
    }

    inst->tick_threshold = (uint32_t)(inst->sample_rate * 60.0f);
    {
        double init_bpm = (g_host && g_host->get_bpm)
            ? (double)g_host->get_bpm() : (double)BPM_DEFAULT;
        if (init_bpm < 20.0 || init_bpm > 300.0) init_bpm = (double)BPM_DEFAULT;
        for (t = 0; t < NUM_TRACKS; t++)
            inst->tracks[t].pfx.cached_bpm = init_bpm;
        inst->tick_delta = (uint32_t)((double)MOVE_FRAMES_PER_BLOCK * init_bpm * (double)PPQN);
    }

    /* SELECT-BEFORE-LOAD is now the ONLY way an instance is born. Nothing is
     * loaded here under any circumstance, so the instance holds defaults and
     * every save path is suppressed until a real `state_load` arrives — which
     * is the one thing that clears this flag.
     *
     * Previously this was conditional on a marker file, and the else branch
     * loaded whatever path the identity read above had produced. That made an
     * unconfirmed guess indistinguishable from a chosen project.
     * There is no else branch left to get wrong. */
    inst->awaiting_select = 1;

    /* Default track 0 to drum mode if no tracks loaded as drum.
     * Matches the JS first-run default (restoreUiSidecar else branch).
     * Schwung host drops tN_pad_mode, so JS's pendingDefaultSetParams
     * push never reaches DSP — set it here instead. */
    { int _any_drum = 0, _dt;
      for (_dt = 0; _dt < NUM_TRACKS; _dt++)
        if (inst->tracks[_dt].pad_mode == PAD_MODE_DRUM) { _any_drum = 1; break; }
      if (!_any_drum) {
        inst->tracks[0].pad_mode = PAD_MODE_DRUM;
        drum_clips_alloc(inst, &inst->tracks[0]);
      }
    }

    {
        int _dc_count = 0;
        { int _t, _c;
          for (_t = 0; _t < NUM_TRACKS; _t++)
            for (_c = 0; _c < NUM_CLIPS; _c++)
              if (inst->tracks[_t].drum_clips[_c]) _dc_count++;
        }
        char szlog[128];
        snprintf(szlog, sizeof(szlog),
                 "SEQ8 init: inst=%zu track=%zu drum_alloc=%d/%d bpm=%.1f",
                 sizeof(seq8_instance_t), sizeof(seq8_track_t),
                 _dc_count, NUM_TRACKS * NUM_CLIPS,
                 inst->tracks[0].pfx.cached_bpm);
        seq8_ilog(inst, szlog);
    }
    return inst;
}

static void destroy_instance(void *instance) {
    seq8_instance_t *inst = (seq8_instance_t *)instance;
    if (!inst) return;
    lane_feeder_stop(inst);        /* the save worker reads what is freed below */
    if (!inst->state_version_mismatch && !inst->load_short)
        seq8_save_state(inst);
    int t;
    for (t = 0; t < NUM_TRACKS; t++) {
        inst->tracks[t].pfx.event_count = 0;
        memset(inst->tracks[t].pfx.active_notes, 0,
               sizeof(inst->tracks[t].pfx.active_notes));
    }
    send_panic(inst);
    g_inst = NULL;
#ifdef SEQ8_TESTING
    if (inst->lane_feeder_started) g_save_test_freed_live++;
#endif
    { int _t; for (_t = 0; _t < NUM_TRACKS; _t++) drum_clips_free(&inst->tracks[_t]); }
    for (int c = 0; c < NUM_CLIPS; c++) free(inst->flat_drum[c]);   /* Flatten's kept drum clips (their lanes: below) */
    lane_pool_shutdown(inst);      /* joins the feeder; frees every drum lane */
    bk_shutdown(inst);             /* a bake job's result, if one is held */
    au_shutdown(inst);             /* joins the loader; frees every sample */
    { uint32_t k; for (k = inst->dc_ring_tail; k != inst->dc_ring_head; k++) free(inst->dc_ring[k % DC_RING]); }
    for (uint32_t k = inst->cb_rel_tail; k != inst->cb_rel_head; k++) cb_free(inst->cb_rel[k % CB_REL_RING]);
    for (int k = 0; k < 2; k++) for (int i = 0; i < UNDO_MAX_CLIPS; i++) cb_free(inst->ub_blk[k][i]);    /* the Undo / Redo blocks */
    for (int k = 0; k < 2; k++) for (int i = 0; i < LUB_SLOTS; i++)       /* ...and their lanes' */
        for (int j = 0; j < PA_UNDO_ENTRIES; j++) cb_free(inst->lub_blk[k][i][j]);
    for (int k = 0; k < 2; k++) for (int l = 0; l < DRUM_LANES; l++) cb_free(inst->dub_blk[k][l]);
    for (int k = 0; k < 2; k++) cb_free(inst->shu_blk[k]);    /* a Slicer step's region copies */
    for (uint32_t k = inst->pg_done_tail; k != inst->pg_done_head; k++)   /* lane blocks made, not adopted */
        if (inst->pg_done[k % 16].fresh && inst->pg_done[k % 16].ok) cb_free(inst->pg_done[k % 16].blk);
    for (int k = 0; k < PA_MAX_ENTRIES; k++) cb_free(inst->pa_entries[k].pblk);
    for (uint32_t k = inst->cb_done_tail; k != inst->cb_done_head; k++)   /* made, never adopted */
        if (inst->cb_done[k % 16].fresh && inst->cb_done[k % 16].ok) cb_free(inst->cb_done[k % 16].blk);
    for (int t = 0; t < NUM_TRACKS; t++)             /* grown clips' outside blocks */
        for (int c = 0; c < CLIP_SLOTS; c++)
            if (clip_idx_ok(c) && hid_row_inited(inst, c) && inst->tracks[t].clips[c].ext)
                cb_free(inst->tracks[t].clips[c].ext);
    hid_storage_free(inst);
    seq8_ilog(inst, "SEQ8 instance destroyed");
    if (inst->log_fp) fclose(inst->log_fp);
    free(inst);
}

/* ------------------------------------------------------------------ */
/* on_midi                                                              */
/* ------------------------------------------------------------------ */

/* Phase 1 / Bundle 2: pad source intent flag. on_midi sets a per-track
 * scratch slot (inst->pad_source_scratch[t]) before dispatching to
 * live_note_on / drum_record_note_on so downstream code knows whether
 * to apply VelIn (NORMAL = yes; all bypass sources = no). Sub-bundle
 * 2.0 wires the scaffold; 2A/B/C populate the non-NORMAL branches. */
typedef enum {
    PAD_SRC_NORMAL   = 0,  /* ordinary left-half pad press (apply VelIn) */
    PAD_SRC_VEL_ZONE = 1,  /* right-half drum pad, vel-zone substitute   */
    PAD_SRC_RPT_RATE = 2,  /* right-half drum pad, Rpt1 rate select      */
    PAD_SRC_RPT_LANE = 3,  /* right-half drum pad, Rpt2 lane toggle      */
    PAD_SRC_RPT_VEL  = 4,  /* right-half drum pad, Rpt repeat-vel zone   */
} pad_source_t;

/* Bundle 2A: mirrors of JS drumPadToVelZone (ui.js:1450) and
 * drumVelZoneToVelocity (ui.js:1458). Right-half pads (col 4..7) are
 * vel-zone control surface, not lane notes. zone 0..15 → vel 8..127. */
static inline int drum_pad_to_vel_zone(int padIdx) {
    int col = padIdx % 8;
    if (col < 4) return -1;
    int row = padIdx / 8;
    return row * 4 + (col - 4);
}

static inline uint8_t drum_vel_zone_to_velocity(int zone) {
    int v = ((zone + 1) * 127 + 8) / 16;  /* round((zone+1)*127/16) */
    if (v < 1) v = 1;
    if (v > 127) v = 127;
    return (uint8_t)v;
}

/* Bundle 2A/2C: classify right-half pad events on drum tracks.
 *
 * Returns 1 if the event was handled by drum_pad_event (caller MUST NOT
 * fall through to normal pad_note_map dispatch). Returns 0 if not
 * applicable (left-half pad, or right-half but no branch handles it) —
 * caller falls through to existing pitch-based dispatch.
 *
 * Rpt-mode collision gating: if tr->drum_repeat_active or any bit in
 * tr->drum_repeat2_active is set, JS Rpt1/Rpt2 set_params own
 * activation today (2C will replace). We return 1 (handled — don't
 * dispatch a lane note) without firing any preview. Bundle 2C fills
 * the Rpt branches in this slot.
 *
 * NORMAL mode (no Rpt running): arm the vel zone, fire the active
 * lane's note at zone velocity for audible preview. Release is a noop —
 * matches JS _onPadRelease which has no drum-vel-zone branches; synth
 * voice rings out via the natural envelope. */
static int drum_pad_event(seq8_instance_t *inst, seq8_track_t *tr,
                          int t, int padIdx, uint8_t vel, int is_on) {
    /* Phase 1 / Bundle 2C-Rpt2: Delete-held suppression. JS bails its
     * drum-mode pad handlers while Delete is held — mirror that here so
     * DSP doesn't fire vel-zone / Rpt classifier branches mid-gesture.
     * on_midi's pad_note_map dispatch is also suppressed because we
     * return 1 (handled, don't fall through). */
    if (inst->delete_held) return 1;
    int velZone = drum_pad_to_vel_zone(padIdx);

    /* Left-half pad (col 0-3). Different semantics per perform_mode. */
    if (velZone < 0) {
        if (tr->drum_perform_mode == 2) {
            /* Bundle 2C-Rpt2: Rpt2 lane-pad classifier on the audio thread.
             * Lane bit toggles in/out of the multi-lane repeat. On the
             * 1-edge of a Loop-held press JS pushes drum_repeat2_lane_latched
             * <lane> 1 separately.
             *
             * Release path: handle here so simultaneous multi-lane releases
             * don't collide on the JS-side tN_drum_repeat2_lane_off set_param
             * (same-key writes coalesce per buffer; only the last lane would
             * land). DSP-side release processes each lane synchronously. */
            int lane = drum_pad_to_lane(padIdx, tr->drum_lane_page);
            if (lane < 0 || lane >= DRUM_LANES) return 1;
            if (!is_on) {
                /* Pad released: if lane isn't latched, stop it now. Latched
                 * lanes keep firing (intentional). */
                if (!(tr->drum_repeat2_latched_lanes & (1u << (unsigned)lane)))
                    drum_repeat2_lane_off_internal(tr, lane);
                return 1;
            }
            /* Same-buffer race fix (advisor): write active_drum_lane synchronously
             * so a fast lane-then-rate-pad gesture in one buffer reads the new
             * lane in the rate-pad branch (which calls drum_repeat2_rate_internal
             * against tr->active_drum_lane). JS pushes the same value via
             * setActiveDrumLane one buffer later — no long-term divergence. */
            tr->active_drum_lane = (uint8_t)lane;
            inst->pad_source_scratch[t] = (uint8_t)PAD_SRC_RPT_LANE;
            if (tr->drum_repeat2_latched_lanes & (1u << (unsigned)lane)) {
                /* Re-tap of latched lane: stop now on audio thread.
                 * JS will also push lane_off shortly; idempotent. */
                drum_repeat2_lane_off_internal(tr, lane);
            } else {
                drum_repeat2_lane_on_internal(inst, tr, lane, (int)vel);
            }
            inst->pad_source_scratch[t] = (uint8_t)PAD_SRC_NORMAL;
            return 1;
        }
        if (tr->drum_perform_mode == 1) {
            /* Bundle 2C-Rpt2 (folded into 2C-Rpt2 commit): Rpt1 lane-swap
             * into DSP. Now that drum_lane_page mirror exists, translate
             * padIdx → lane on the audio thread and call lane_internal
             * directly. Closes the one-buffer set_param-drain latency the
             * 2C-Rpt1 JS-immediate fire still incurred. Also suppress the
             * single-hit lane-note dispatch when repeat is running so the
             * user only hears repeats, not a tap. */
            if (is_on && tr->drum_repeat_active) {
                int lane = drum_pad_to_lane(padIdx, tr->drum_lane_page);
                if (lane >= 0 && lane < DRUM_LANES) {
                    tr->active_drum_lane = (uint8_t)lane;  /* same-buffer race fix */
                    drum_repeat_lane_internal(tr, lane);
                }
            }
            if (tr->drum_repeat_active) return 1;  /* suppress single-hit during active repeat */
        }
        return 0;  /* left half — caller handles as lane note */
    }

    /* Right-half pad: vel-zone control surface (NORMAL mode) or Rpt
     * rate/gate/vel-zone control surface (Rpt1/Rpt2 modes). */

    /* Bundle 2C-Rpt1: rate-pad classifier on the audio thread.
     * Rate pads are right-half rows 0-1; gate-mask pads are rows 2-3
     * (config edit, JS-owned — no audio-thread urgency). */
    if (tr->drum_perform_mode == 1) {
        if (!is_on) return 1;  /* release: JS owns drum_repeat_stop via set_param */
        int row = padIdx / 8;
        if (row >= 2) return 1;  /* gate-mask pad → JS owns */
        int col = padIdx % 8;
        int rate_idx = row * 4 + (col - 4);
        int lane     = (int)tr->active_drum_lane;
        if (lane < 0 || lane >= DRUM_LANES) return 1;
        /* Unlatch tap: re-press of currently-active latched same lane+rate
         * → stop now on the audio thread. JS will also fire its own stop
         * set_param shortly after; idempotent (already stopped). */
        if (tr->drum_repeat_active && tr->drum_repeat_latched &&
            tr->drum_repeat_lane == (uint8_t)lane &&
            tr->drum_repeat_rate_idx == (uint8_t)rate_idx) {
            drum_repeat_stop_internal(tr);
        } else {
            inst->pad_source_scratch[t] = (uint8_t)PAD_SRC_RPT_RATE;
            drum_repeat_start_internal(inst, tr, lane, rate_idx, (int)vel);
            inst->pad_source_scratch[t] = (uint8_t)PAD_SRC_NORMAL;
        }
        return 1;
    }

    /* Bundle 2C-Rpt2: Rpt2 rate-pad classifier on the audio thread.
     * Rate pads are right-half rows 0-1; gate-mask pads are rows 2-3
     * (config edit, JS-owned). Rate-pad press assigns the rate to the
     * currently active drum lane (mirrors JS S.activeDrumLane semantics). */
    if (tr->drum_perform_mode == 2) {
        if (!is_on) return 1;
        int row = padIdx / 8;
        if (row >= 2) return 1;  /* gate-mask pad → JS owns */
        int col = padIdx % 8;
        int rate_idx = row * 4 + (col - 4);
        int lane     = (int)tr->active_drum_lane;
        if (lane < 0 || lane >= DRUM_LANES) return 1;
        inst->pad_source_scratch[t] = (uint8_t)PAD_SRC_RPT_RATE;
        drum_repeat2_rate_internal(tr, lane, rate_idx);
        inst->pad_source_scratch[t] = (uint8_t)PAD_SRC_NORMAL;
        return 1;
    }

    /* NORMAL drum mode + right-half pad. Resolve the target lane note now;
     * needed for both audible preview AND for record-slot population. */
    int lane = (int)tr->active_drum_lane;
    if (lane < 0 || lane >= DRUM_LANES) return 1;
    drum_clip_t *dc = tr->drum_clips[tr->active_clip];
    if (!dc) return 1;   /* an empty slot (a failed allocation) */
    uint8_t laneNote = tr->drum_lane_note[lane];
    if (laneNote == 0xFF) return 1;

    /* Bundle 2A recording fix: populate the on_midi_drum_press slot for
     * the active lane. JS pushes tN_drum_record_note_on for vel-pad hits
     * (path is unchanged from pre-2A). That DSP handler now requires
     * on_midi_drum_press_active[t][lane]=1 on patched Schwung (Bundle 1.5
     * preroll filter at seq8_set_param.c:4090). Without this populate
     * step, vel-pad records get dropped. JS does not push a record-off
     * for vel pads, so we only populate the PRESS slot. */
    int _is_preroll = (!tr->recording && inst->count_in_ticks > 0 &&
                       inst->count_in_ticks <= (int32_t)(PPQN / 2) &&
                       (int)inst->count_in_track == (int)t);
    if (is_on && (tr->recording || _is_preroll)) {
        uint16_t snap_step = _is_preroll
            ? dl_r(dc, lane)->clip.loop_start
            : tr->drum_current_step[lane];
        int16_t  snap_off  = _is_preroll ? (int16_t)0
            : (int16_t)tr->drum_tick_in_step[lane];
        inst->on_midi_drum_press_step[t][lane]   = snap_step;
        inst->on_midi_drum_press_off[t][lane]    = snap_off;
        inst->on_midi_drum_press_active[t][lane] = 1;
    }

    if (is_on) {
        inst->drum_vel_zone_armed[t] = 1;
        inst->drum_last_vel_zone[t]  = (uint8_t)velZone;
        uint8_t zoneVel = drum_vel_zone_to_velocity(velZone);
        inst->pad_source_scratch[t] = (uint8_t)PAD_SRC_VEL_ZONE;
        live_note_on(inst, tr, laneNote, zoneVel);
        inst->pad_source_scratch[t] = (uint8_t)PAD_SRC_NORMAL;
    } else {
        inst->pad_source_scratch[t] = (uint8_t)PAD_SRC_VEL_ZONE;
        live_note_off(inst, tr, laneNote);
        inst->pad_source_scratch[t] = (uint8_t)PAD_SRC_NORMAL;
    }
    return 1;
}

/* Ext-MIDI record-slot stamp. Mirrors the pad press/release slot stamping in
 * on_midi (melodic + drum) for external cable-2 notes, keyed by an EXPLICIT
 * track index `t` (the press-track snapshot) so a cross-track release still
 * lands on the track the note was pressed on. Only stamps while that track is
 * recording or in the preroll capture window (caller passes is_preroll).
 * RT-safe: pure slot writes, no alloc / I/O / logging. */
static void ext_stamp_record_slot(seq8_instance_t *inst, seq8_track_t *tr,
                                  int t, uint8_t pitch, int is_on, int is_preroll) {
    if (!(tr->recording || is_preroll)) return;
    if (tr->pad_mode == PAD_MODE_DRUM) {
        int ac = (int)tr->active_clip;
        drum_clip_t *dc = tr->drum_clips[ac];
        if (!dc) return;
        int lane = -1;
        { int l; for (l = 0; l < DRUM_LANES; l++)
            if (tr->drum_lane_note[l] == pitch) { lane = l; break; } }
        if (lane < 0) return;
        uint16_t snap_step = is_preroll ? dl_r(dc, lane)->clip.loop_start
                                        : tr->drum_current_step[lane];
        int16_t  snap_off  = is_preroll ? (int16_t)0
                                        : (int16_t)tr->drum_tick_in_step[lane];
        if (is_on) {
            inst->on_midi_drum_press_step[t][lane]   = snap_step;
            inst->on_midi_drum_press_off[t][lane]    = snap_off;
            inst->on_midi_drum_press_active[t][lane] = 1;
        } else {
            inst->on_midi_drum_release_step[t][lane]   = snap_step;
            inst->on_midi_drum_release_off[t][lane]    = snap_off;
            inst->on_midi_drum_release_active[t][lane] = 1;
        }
    } else {
        uint32_t snap_tick;
        if (is_preroll) {
            clip_t *cl = &tr->clips[tr->active_clip];
            snap_tick = (uint32_t)cl->loop_start * cl->ticks_per_step;
        } else {
            snap_tick = tr->current_clip_tick;
        }
        if (is_on) {
            inst->on_midi_press_tick[t][pitch]   = snap_tick;
            inst->on_midi_press_active[t][pitch] = 1;
        } else {
            inst->on_midi_release_tick[t][pitch]   = snap_tick;
            inst->on_midi_release_active[t][pitch] = 1;
        }
    }
}

/* Ext seq-echo gate: is `pitch` currently a sequencer-sounding output on tr?
 * davebox's own ROUTE_MOVE sequencer notes are injected to Move, which echoes
 * them back on cable-2 into on_midi — indistinguishable by bytes from the
 * performer's keyboard. play_pending[] is the per-track registry of
 * sequencer-emitted notes (pushed at the render step-fire sites, drained at
 * note-off) — the DSP analog of JS S.seqActiveNotes, and (unlike
 * pfx.pitch_refcount) NOT conflated with live input, since live pads/ext never
 * push play_pending. Consulted before stamping a record slot so we don't
 * capture our own echoes (JS gates the same way: isSeqEcho → don't record).
 * RT-safe: read-only scan of a small fixed array. */
static int ext_is_seq_echo(seq8_track_t *tr, uint8_t pitch) {
    int i;
    for (i = 0; i < (int)tr->play_pending_count; i++)
        if (tr->play_pending[i].pitch == pitch) return 1;
    return 0;
}

/* Phase 1 inbound: audio-thread pad MIDI from the patched Schwung shim.
 *
 * source: 0 = MOVE_MIDI_SOURCE_INTERNAL (Move pads / hardware controls),
 *         2 = MOVE_MIDI_SOURCE_EXTERNAL (cable-2 USB / external MIDI echo,
 *             schwung_shim.c:1305-1307; also the 1-byte realtime stream),
 *         3 = MOVE_MIDI_SOURCE_HOST (host-generated, e.g. boot CC reset —
 *             goes to chain slots, not the overtake gen, in practice).
 * (An earlier revision of this comment claimed EXTERNAL == 1; that was wrong —
 * host/plugin_api_v1.h has always defined it as 2, and the shim passes the
 * constant. The ext branch below keys on "not internal" rather than the
 * literal, so it is robust to any future source-constant drift.)
 *
 * We currently filter for cable-0 internal pad note events in d1 range
 * 68..99 (the Move pad note block). The resolved pitch comes from
 * pad_note_map[active_track][padIdx] — populated by JS via tN_padmap.
 *
 * Dispatch (live_note_on / live_note_off) is gated on inst->dsp_inbound_enabled
 * AND on the pad_note_map entry being initialized (!= 0xFF). While dormant we
 * just log so we can confirm parse + filter behavior on device without
 * double-firing notes alongside the existing JS pendingLiveNotes path. */
static void on_midi(void *instance, const uint8_t *msg, int len, int source) {
    seq8_instance_t *inst = (seq8_instance_t *)instance;
    if (!inst || !msg) return;
    if (!NIDX_INERT_MSG(msg, len)) inst->note_epoch++;   /* a played note may be recorded */

    /* ---- System realtime from Move's sequencer ----------------------------
     * The Schwung shim delivers Move's cable-0 realtime to the overtake DSP's
     * on_midi as a 1-byte message, source MOVE_MIDI_SOURCE_EXTERNAL
     * (schwung_shim.c:1211-1213). These
     * are otherwise dropped by the len<3 / source filters below. on_midi runs
     * on the RT SPI thread, so this branch stays allocation- and I/O-free: it
     * only bumps counters, queues ticks, and runs the (alloc/IO-free) transport
     * reset helpers on the rare transport edges. We always count clocks (lets
     * get_param("clock_dbg") confirm the clock is flowing) but only drive the
     * transport in clock-follow mode. */
    if (len == 1 && msg[0] >= 0xF8) {
        uint8_t rt = msg[0];
        inst->dbg_last_rt = rt;
        switch (rt) {
        case 0xF8: /* clock tick (24 PPQN) */
            inst->dbg_f8_count++;
            if (inst->clock_follow_on) {
                /* Tempo capture: EMA the inter-clock sample period so render's
                 * seq8_clock_follow_tick can track Move's tempo into tick_delta
                 * + cached_bpm. Only between consecutive clocks of a running
                 * transport; reject outliers (transport edges, dropped clocks)
                 * outside the 30..300 BPM band. ext_sample_clock is advanced on
                 * the audio thread — a one-block-stale read here is harmless. */
                if (inst->ext_clock_seen && inst->ext_transport_running) {
                    uint32_t dt = inst->ext_sample_clock - inst->ext_clock_last_sample;
                    double pmin = (double)inst->sample_rate * 60.0 / (300.0 * 24.0);
                    double pmax = (double)inst->sample_rate * 60.0 / (30.0 * 24.0);
                    if ((double)dt >= pmin && (double)dt <= pmax) {
                        if (inst->ext_clock_period_ema <= 0.0f)
                            inst->ext_clock_period_ema = (float)dt;
                        else
                            inst->ext_clock_period_ema +=
                                0.125f * ((float)dt - inst->ext_clock_period_ema);
                    }
                }
                inst->ext_clock_seen        = 1;
                inst->ext_clock_last_sample = inst->ext_sample_clock;
                /* Queue master ticks whenever Move's transport is running
                 * (covers playback AND the count-in lead-in bar, which runs
                 * while davebox itself is still "stopped"). Clamp so a stall
                 * can't let the backlog grow unbounded. */
                if (inst->ext_transport_running) {
                    inst->ext_tick_pending += (int32_t)(PPQN / 24);
                    if (inst->ext_tick_pending > (int32_t)(PPQN * 4))
                        inst->ext_tick_pending = (int32_t)(PPQN * 4);
                }
            }
            break;
        case 0xFA: /* start */
            inst->dbg_fa_count++;
            if (inst->clock_follow_on && inst->follow_start_cancelled) {
                /* the start we asked for, after a stop asked for it not to
                 * happen: Move is running, dAVEBOx stays stopped, and Move is
                 * toggled off again (after our press's release, if that is
                 * still going out) */
                inst->ext_transport_running = 1;
                inst->ext_clock_seen        = 1;
                inst->ext_clock_last_sample = inst->ext_sample_clock;
                inst->ext_tick_pending      = 0;
                inst->follow_cancel_left    = 0;
                if (inst->move_play_inject_phase == 0) {
                    inst->move_play_inject_phase = 1;
                    inst->follow_start_cancelled = 0;
                } else inst->follow_start_cancelled = 2;
                break;
            }
            if (inst->clock_follow_on) {
                /* Move finally started — drop any solo-clock fallback and let the
                 * real clock drive (ext_transport_start below re-anchors). */
                inst->follow_solo     = 0;
                inst->solo_tick_accum = 0;
                inst->ext_transport_running = 1;
                inst->ext_clock_seen        = 1;
                inst->ext_clock_last_sample = inst->ext_sample_clock;
                inst->ext_tick_pending      = 0;
                inst->follow_start_timeout   = 0;   /* clock arrived; cancel fallback */
                inst->follow_start_kind      = 0;
                /* During a count-in lead-in, do NOT hard-start davebox: let the
                 * count_in_ticks countdown (clocked by the incoming 0xF8s) arm
                 * + launch at the downbeat. Otherwise re-anchor to bar 1. */
                if (inst->count_in_ticks <= 0)
                    ext_transport_start(inst);
            }
            break;
        case 0xFB: /* continue */
            inst->dbg_fb_count++;
            if (inst->clock_follow_on) {
                inst->ext_transport_running = 1;
                inst->ext_clock_seen        = 1;
                inst->ext_clock_last_sample = inst->ext_sample_clock;
                inst->follow_start_timeout   = 0;
                inst->follow_start_kind      = 0;
                if (inst->count_in_ticks <= 0 && !inst->playing)
                    ext_transport_start(inst);
            }
            break;
        case 0xFC: /* stop */
            inst->dbg_fc_count++;
            if (inst->clock_follow_on) {
                inst->ext_transport_running = 0;
                inst->ext_tick_pending      = 0;
                if (inst->playing || inst->count_in_ticks > 0)
                    ext_transport_stop(inst);
            }
            break;
        default:
            break;
        }
        return;
    }

    if (len < 3) return;

    uint8_t status = msg[0];
    uint8_t d1     = msg[1];
    uint8_t d2     = msg[2];
    uint8_t type   = status & 0xF0;

    /* ---- External cable-2 MIDI notes (non-internal source) ----------------
     * ⚠ DORMANT-FOR-NOTES on current hardware. This branch was built to stamp
     * record slots from the Move MIDI_OUT echo of a ROUTE_MOVE external note
     * (schwung_shim.c:1305-1307, source = MOVE_MIDI_SOURCE_EXTERNAL = 2). Device
     * diagnosis (2026-07-11) proved Move plays cable-2 notes natively but does
     * NOT echo note-on/off to MIDI_OUT — only continuous controllers (poly/chan
     * pressure, CC, bend) pass through, and those hit the `type != note` return
     * below. So NO note ever stamps a slot here in practice; ROUTE_MOVE ext
     * recording runs entirely through the JS push (recordNoteOn → the ext
     * no-slot FALLBACK in sp_track_record / sp_track_drum2), with count-in
     * last-1/8 filtering done JS-side (extCountInCapture). This branch is kept
     * as the audio-thread landing pad for a FUTURE host MIDI_IN→on_midi note
     * delivery (Option B, board): if real note events ever arrive here, the
     * slot path lights up and wins over the fallback (tighter timing). We gate
     * on "not internal" (robust to source-constant drift); the inbound/route/
     * channel filters bound it and it never emits (Move plays natively; a
     * live_note_on would double-play + risk the cable-2 echo cascade). ext
     * pitches are real MIDI notes (not pad indices 68-99), so this runs before
     * the pad-note filter below. */
    if (source != MOVE_MIDI_SOURCE_INTERNAL) {
        if (type != 0x90 && type != 0x80) return;   /* CC/AT/PB → JS owns */
        if (!inst->dsp_inbound_enabled)   return;    /* dormant: JS fallback owns */
        uint8_t at = inst->active_track;
        if (at >= NUM_TRACKS) return;
        seq8_track_t *atr = &inst->tracks[at];
        /* Only ROUTE_MOVE ext echoes reach on_midi; non-Move never delivered. */
        if (atr->pfx.route != ROUTE_MOVE) return;
        /* Channel filter: the shim's cable-2 remap rewrites the echo channel to
         * the active track's channel, so matching subsumes the JS midiInChannel
         * filter (map §1) — a foreign-channel echo simply won't match. */
        if ((status & 0x0F) != (atr->channel & 0x0F)) return;

        uint8_t pitch = d1;
        int is_on = (type == 0x90) && (d2 > 0);
        if (is_on) {
            /* Seq-echo gate: our own sequencer's ROUTE_MOVE output echoes back
             * here on cable-2. Don't record it (and don't tag a press-track, so
             * the matching echo note-off is skipped too). */
            if (ext_is_seq_echo(atr, pitch)) return;
            inst->ext_press_track[pitch] = at;
            int is_preroll = (!atr->recording && inst->count_in_ticks > 0 &&
                              inst->count_in_ticks <= (int32_t)(PPQN / 2) &&
                              (int)inst->count_in_track == (int)at);
            ext_stamp_record_slot(inst, atr, at, pitch, 1, is_preroll);
        } else {
            uint8_t rt = inst->ext_press_track[pitch];
            if (rt >= NUM_TRACKS) return;   /* untracked (echo / never pressed) */
            inst->ext_press_track[pitch] = 0xFF;
            seq8_track_t *rtr = &inst->tracks[rt];
            int is_preroll = (!rtr->recording && inst->count_in_ticks > 0 &&
                              inst->count_in_ticks <= (int32_t)(PPQN / 2) &&
                              (int)inst->count_in_track == (int)rt);
            ext_stamp_record_slot(inst, rtr, rt, pitch, 0, is_preroll);
        }
        return;
    }

    /* Filter to internal pad note events only. (Redundant post-ext-branch —
     * every non-internal path above returns — kept as a defensive guard.) */
    if (source != 0)                          return; /* not internal */
    if (type != 0x90 && type != 0x80)         return; /* not note on/off */
    if (d1 < 68 || d1 > 99)                   return; /* not a pad note */

    int     is_on   = (type == 0x90) && (d2 > 0);
    int     padIdx  = (int)d1 - 68;
    uint8_t t       = inst->active_track;
    if (t >= NUM_TRACKS) return;
    uint8_t pitch   = inst->pad_note_map[t][padIdx];

    /* Dormant unless JS has signalled capability via tN_padmap. Until then
     * on_midi is no-op (JS pendingLiveNotes owns dispatch). The tN_padmap
     * handler is what sets dsp_inbound_enabled; JS only pushes tN_padmap
     * when shadow_inbound_pad_midi_active is exposed (patched Schwung). */
    if (!inst->dsp_inbound_enabled) return;

    seq8_track_t *tr = &inst->tracks[t];

    /* Note-off: release the pitch captured at this pad's press, not whatever
     * pad_note_map currently says — a repush between press and release (e.g. a
     * Key/Scale preview re-layout) would otherwise strand the held note on the
     * old pitch. Done before the 0xFF check so a now-unmapped pad still releases. */
    if (!is_on) {
        uint8_t held = inst->pad_live_pitch[t][padIdx];
        if (held != 0xFF) pitch = held;
    }

    /* Bundle 2A: classify right-half drum pads (vel zones + Rpt). If
     * handled (returns 1), don't fall through to normal lane-note dispatch.
     * Left-half drum pads + all melodic pads → return 0, fall through.
     *
     * Modal mute: when JS signals pad_dispatch_muted (Shift+bottom-row
     * track shortcut, modal holds, etc.), skip the right-half drum
     * classification too — otherwise Rpt1/Rpt2 latches on the prior
     * active track when the user is just switching tracks. */
    if (tr->pad_mode == PAD_MODE_DRUM && inst->drum_right_inert && (padIdx % 8) >= 4) return;
    if (tr->pad_mode == PAD_MODE_DRUM && !inst->pad_dispatch_muted) {
        if (drum_pad_event(inst, tr, t, padIdx, d2, is_on)) {
            return;
        }
    }

    if (pitch == 0xFF) {
        /* Unmapped pad: modal mutes (pad_dispatch_muted) and Move co-run
         * left-pad silence (corun_left_silent) both push 0xFF deliberately.
         * The pad-drop file-logging diagnostic that lived here was retired
         * 2026-07-03: two long captures were 100% benign DROP_CORUN, and
         * per-event fopen/fflush/fclose on the RT SPI thread violates the
         * RT-logging ban (audit dsp-rt-1). */
        return;
    }

    /* PHASE-1: snapshot the actual press/release moment so the record-path
     * handlers use this tick (audio-thread, single-buffer precision) instead
     * of their own current_clip_tick at set_param arrival (1-2 audio buffers
     * late due to the JS → tick → set_param hop). Two cases:
     *   - tr->recording: live recording. Snapshot tr->current_clip_tick.
     *   - count_in_ticks > 0 && count_in_track == t: preroll. Snapshot a
     *     synthetic tick at the clip's loop_start so the note lands at the
     *     start of the loop window when recording begins (clips with custom
     *     loop windows would otherwise record outside the window).
     * Both cases preserve real hold duration even when press+release land in
     * the same audio buffer of set_param processing. */
    /* Preroll capture is limited to the last 1/8 note of count-in (final half
     * of the 4th quarter). Earlier presses are warm-up — monitored but not
     * recorded. count_in_ticks counts DOWN from 4*PPQN, so "<= PPQN/2" means
     * "less than 1/8 note remaining". */
    int _is_preroll = (!tr->recording && inst->count_in_ticks > 0 &&
                       inst->count_in_ticks <= (int32_t)(PPQN / 2) &&
                       (int)inst->count_in_track == (int)t);
    if (tr->recording || _is_preroll) {
        if (tr->pad_mode == PAD_MODE_DRUM) {
            int ac = (int)tr->active_clip;
            drum_clip_t *dc = tr->drum_clips[ac];
            int lane = -1;
            /* NULL = an empty slot: nothing to stamp a lane into. */
            if (dc) { int l; for (l = 0; l < DRUM_LANES; l++) {
                if (tr->drum_lane_note[l] == pitch) { lane = l; break; }
            }}
            if (lane >= 0) {
                uint16_t snap_step = _is_preroll
                    ? dl_r(dc, lane)->clip.loop_start
                    : tr->drum_current_step[lane];
                int16_t  snap_off  = _is_preroll ? (int16_t)0
                    : (int16_t)tr->drum_tick_in_step[lane];
                if (is_on) {
                    inst->on_midi_drum_press_step[t][lane]   = snap_step;
                    inst->on_midi_drum_press_off[t][lane]    = snap_off;
                    inst->on_midi_drum_press_active[t][lane] = 1;
                } else {
                    inst->on_midi_drum_release_step[t][lane]   = snap_step;
                    inst->on_midi_drum_release_off[t][lane]    = snap_off;
                    inst->on_midi_drum_release_active[t][lane] = 1;
                }
            }
        } else {
            uint32_t snap_tick;
            if (_is_preroll) {
                clip_t *cl_p = &tr->clips[tr->active_clip];
                snap_tick = (uint32_t)cl_p->loop_start * cl_p->ticks_per_step;
            } else {
                snap_tick = tr->current_clip_tick;
            }
            /* A chord pad stamps every one of its pitches: the press from the
             * map, the release from what the press actually started. */
            const uint8_t *snap_ps = &pitch;
            int snap_n = 1;
            if (is_on && inst->pad_chord_n[t][padIdx] > 1) {
                snap_ps = inst->pad_chord[t][padIdx]; snap_n = inst->pad_chord_n[t][padIdx];
            } else if (!is_on && inst->pad_live_n[t][padIdx] > 0) {
                snap_ps = inst->pad_live_chord[t][padIdx]; snap_n = inst->pad_live_n[t][padIdx];
            }
            for (int _k = 0; _k < snap_n; _k++) {
                uint8_t sp_ = snap_ps[_k];
                if (sp_ > 127) continue;
                if (is_on) {
                    inst->on_midi_press_tick[t][sp_]   = snap_tick;
                    inst->on_midi_press_active[t][sp_] = 1;
                } else {
                    inst->on_midi_release_tick[t][sp_]   = snap_tick;
                    inst->on_midi_release_active[t][sp_] = 1;
                }
            }
        }
    }

    /* Audio-thread monitor: fire live_note_on/off regardless of recording
     * state. The record-path handlers (record_note_on / record_note_off /
     * drum_record_note_on) suppress their inline-monitor when
     * dsp_inbound_enabled so we don't double-fire — this gives armed input
     * the same single-buffer latency as unarmed. */
    /* Bundle 2.0: set pad source intent for downstream consumers. 2.0 only
     * publishes NORMAL; 2A adds VEL_ZONE before this point for right-half
     * drum pads, 2C adds the RPT_* variants. Reset after dispatch so a
     * stale value can't leak to the next call. */
    inst->pad_source_scratch[t] = (uint8_t)PAD_SRC_NORMAL;
    if (tr->pad_mode != PAD_MODE_DRUM) {
        /* Melodic: a pad may be a chord, and a pitch held by two pads lasts
         * until the last of them lets go (pad_voices_on/off). */
        if (is_on) {
            if (inst->pad_dispatch_muted) { inst->pad_source_scratch[t] = (uint8_t)PAD_SRC_NORMAL; return; }
            if (inst->pad_live_n[t][padIdx]) pad_voices_off(inst, tr, t, padIdx); /* missed release */
            if (inst->pad_chord_n[t][padIdx] > 1)
                pad_voices_on(inst, tr, t, padIdx, inst->pad_chord[t][padIdx],
                              inst->pad_chord_n[t][padIdx], (uint8_t)effective_vel(tr, (int)d2));
            else
                pad_voices_on(inst, tr, t, padIdx, &pitch, 1, (uint8_t)effective_vel(tr, (int)d2));
        } else if (inst->pad_live_n[t][padIdx]) {
            pad_voices_off(inst, tr, t, padIdx);
        } else if (!inst->pad_dispatch_muted) {
            live_note_off(inst, tr, pitch);     /* idempotent, as before */
        }
        inst->pad_source_scratch[t] = (uint8_t)PAD_SRC_NORMAL;
        return;
    }
    if (is_on) {
        if (inst->pad_dispatch_muted) { inst->pad_source_scratch[t] = (uint8_t)PAD_SRC_NORMAL; return; }
        inst->pad_live_pitch[t][padIdx] = pitch;   /* remember for the matching release */
        live_note_on(inst, tr, pitch, (uint8_t)effective_vel(tr, (int)d2));
    } else {
        /* pad_dispatch_muted gates NEW dispatch (the is_on branch above) and
         * the drum/vel-zone classification, but a voice that was already
         * started before the flag was set MUST still be released — else
         * setting the flag mid-hold (modal gestures: Shift shortcuts, session
         * view, knob touch) strands the note until panic/stop (audit
         * dsp-midi-out-2). pad_live_pitch != 0xFF means live_note_on actually
         * fired for this pad; if the press itself was suppressed by the flag,
         * it stays 0xFF and there is nothing to release. When unmuted, keep the
         * long-standing behavior of always releasing (idempotent for a pad
         * with no live voice). */
        if (!inst->pad_dispatch_muted || inst->pad_live_pitch[t][padIdx] != 0xFF) {
            live_note_off(inst, tr, pitch);
            inst->pad_live_pitch[t][padIdx] = 0xFF;    /* released */
        }
    }
    inst->pad_source_scratch[t] = (uint8_t)PAD_SRC_NORMAL;
}

/* ------------------------------------------------------------------ */
/* Undo/redo helpers                                                    */
/* ------------------------------------------------------------------ */

/* An Audio clip's sample side, kept with its undo snapshot: the name and
 * every setting, not the loaded audio — a restore loads the file again by
 * name (samples/ keeps it until a Purge). */
static void au_undo_snap(seq8_instance_t *inst, au_clip_t *dst, uint8_t *on, int t, int c) {
    /* only an Audio clip has a sample side of its own: a Slicer's is the
     * slot's (undo_begin_slicer takes it) */
    *on = inst->tracks[t].pad_mode == PAD_MODE_AUDIO && clip_idx_ok(c);
    if (!*on) return;
    *dst = *au_slot(inst, t, c);
    dst->smp = NULL;
    dst->gen = 0;
    dst->state = dst->err = 0;
    dst->ov = dst->ovs = 0;      /* a lane's live value is the moment's, not the clip's */
}

/* ...and back. The same file, loaded, keeps its audio and takes the
 * settings; another (or none) lets the clip's go and loads the snapshot's,
 * its settings kept (a load under the clip's own name is not a pick:
 * au_apply_results). Called after apply_clip_restore. */
static void au_undo_restore(seq8_instance_t *inst, const au_clip_t *src, uint8_t on, int t, int c) {
    au_clip_t *cl = au_slot(inst, t, c);
    uint32_t gen;
    if (!on) return;
    if (c == AU_SLC ? inst->tracks[t].pad_mode != PAD_MODE_SLICER : inst->tracks[t].pad_mode != PAD_MODE_AUDIO) return;
    /* a lane playing now keeps holding what it holds: the restore takes the
     * settings, not the moment */
    uint8_t ov = cl->ov, ov_rv = cl->ov_dir, ovs = cl->ovs, ovs_rv = cl->ovs_rev, ovs_pl = cl->ovs_play;
    int8_t ovs_p = cl->ovs_pitch, ovs_d = cl->ovs_detune, ovs_g = cl->ovs_gain;
    uint16_t ovs_a = cl->ovs_atk, ovs_dc = cl->ovs_dec;
    int8_t ov_p = cl->ov_pitch, ov_d = cl->ov_detune, ov_g = cl->ov_gain;
    uint16_t ov_b = cl->ov_bpm10;
    if (cl->smp && cl->state == 2 && src->name[0] && !strcmp(cl->name, src->name)) {
        au_sample_t *smp = cl->smp;
        gen = cl->gen;
        *cl = *src;
        cl->smp = smp;
        cl->gen = gen;
        cl->state = 2;
    } else {
        au_clip_reset(inst, t, c);
        gen = cl->gen;
        *cl = *src;
        cl->gen = gen;
        if (cl->name[0]) au_request_load(inst, t, c);
    }
    cl->ov = ov; cl->ov_pitch = ov_p; cl->ov_detune = ov_d; cl->ov_gain = ov_g;
    cl->ov_dir = ov_rv; cl->ov_bpm10 = ov_b;
    cl->ovs = ovs; cl->ovs_pitch = ovs_p; cl->ovs_detune = ovs_d; cl->ovs_gain = ovs_g;
    cl->ovs_rev = ovs_rv; cl->ovs_play = ovs_pl; cl->ovs_atk = ovs_a; cl->ovs_dec = ovs_dc;
    rui_mark(inst, t, c == AU_SLC ? (int)inst->tracks[t].active_clip : c);
    inst->state_dirty = 1;
}

/* A Slicer's slot into an undo / redo snapshot, as au_undo_snap takes an
 * Audio clip's. */
static void au_slc_snap(seq8_instance_t *inst, au_clip_t *dst, int8_t *slot_t, int t) {
    *dst = *au_slot(inst, t, AU_SLC);
    dst->smp = NULL;
    dst->gen = 0;
    dst->state = dst->err = 0;
    dst->ov = dst->ovs = 0;
    *slot_t = (int8_t)t;
}

/* SPI thread: track t's region copies (its owned hidden rows) into side
 * `side`'s block, beside a Slicer step's slot: a chop edit renumbers their
 * notes as it does the Session clips'. 0 = the block cannot hold them yet
 * (the feeder sizes it): no step. */
static int shu_snap(seq8_instance_t *inst, int side, int t) {
    const uint64_t m = song_hid_mask(&inst->song);
    const uint32_t cap = __atomic_load_n(&inst->shu_cap[side], __ATOMIC_ACQUIRE);
    note_t *b = shu_notes(__atomic_load_n(&inst->shu_blk[side], __ATOMIC_ACQUIRE));
    uint32_t off = 0;
    int n = 0;
    inst->shu_n[side] = 0;
    for (int h = 0; h < CLIP_SLOTS - CLIP_HID0; h++) {
        if (!((m >> h) & 1u)) continue;
        const clip_t *cl = &inst->tracks[t].clips[CLIP_HID0 + h];
        const uint32_t k = cl->note_count;
        if (off + k > cap) return 0;
        if (k) memcpy(b + off, cl->notes, (size_t)k * sizeof(note_t));
        inst->shu_c[side][n] = (uint8_t)(CLIP_HID0 + h);
        inst->shu_off[side][n] = off;
        inst->shu_cnt[side][n] = (uint16_t)k;
        n++;
        off += k;
    }
    inst->shu_n[side] = (uint8_t)n;
    return 1;
}
/* ...can side `side` go back onto track t? Every row it names is still a
 * region copy with room for its notes, and no copy made since holds notes
 * (numbered by the chops the restore takes away). Checked before anything
 * is restored: never half. */
static int shu_ok(const seq8_instance_t *inst, int side, int t) {
    const uint64_t m = song_hid_mask(&inst->song);
    uint64_t named = 0;
    for (int k = 0; k < (int)inst->shu_n[side]; k++) {
        const int c = inst->shu_c[side][k];
        if (!clip_row_live(c, m) || inst->shu_cnt[side][k] > inst->tracks[t].clips[c].note_cap) return 0;
        named |= 1ull << (c - CLIP_HID0);
    }
    for (int h = 0; h < CLIP_SLOTS - CLIP_HID0; h++)
        if ((((m & ~named) >> h) & 1u) && inst->tracks[t].clips[CLIP_HID0 + h].note_count) return 0;
    return 1;
}
/* ...and back: each row's notes as the step took them, its steps rebuilt. */
static void shu_restore(seq8_instance_t *inst, int side, int t) {
    seq8_track_t *tr = &inst->tracks[t];
    const note_t *b = shu_notes(inst->shu_blk[side]);
    for (int k = 0; k < (int)inst->shu_n[side]; k++) {
        const int c = inst->shu_c[side][k];
        const uint32_t cnt = inst->shu_cnt[side][k];
        clip_t *cl = &tr->clips[c];
        const uint32_t had = cl->note_count;
        if (c == (int)tr->active_clip) silence_track_notes_v2(inst, tr);
        if (cnt) memcpy(cl->notes, b + inst->shu_off[side][k], (size_t)cnt * sizeof(note_t));
        for (uint32_t i = cnt; i < had; i++) cl->notes[i].active = 0;
        cl->note_count = (uint16_t)cnt;
        clip_note_finalize(inst, cl, t, c);
    }
}

/* A sample file about to be overwritten: an undo or redo step holding a
 * clip on it goes whole (half a step restored is worse than none). */
static void au_undo_forget(seq8_instance_t *inst, const char *name) {
    int i;
    if (!name[0]) return;
    for (i = 0; i < (int)inst->undo_clip_count; i++)
        if (inst->undo_au_on[i] && !strcmp(inst->undo_au[i].name, name)) {
            inst->undo_valid = 0;
            inst->drum_row_undo_valid = 0;
        }
    for (i = 0; i < (int)inst->redo_clip_count; i++)
        if (inst->redo_au_on[i] && !strcmp(inst->redo_au[i].name, name)) {
            inst->redo_valid = 0;
            inst->drum_row_redo_valid = 0;
        }
    if (inst->undo_slc_t >= 0 && !strcmp(inst->undo_slc.name, name)) inst->undo_valid = 0;
    if (inst->redo_slc_t >= 0 && !strcmp(inst->redo_slc.name, name)) inst->redo_valid = 0;
}

/* ---- a clip undo step opening: the same three moves in every undo_begin_* ----
 * fresh snapshots, each clip taken into its slot, then the step opened (it is
 * the one Undo restores; Flatten's step, a Slicer's slot unless this step
 * takes it, the Redo and the drum-clip step go). The song is told first
 * (song_undo_opened), where each opening always told it. */
static void undo_clip_step_fresh(seq8_instance_t *inst) {
    inst->undo_bad = 0;                /* this step's snapshots, fresh */
    inst->undo_pa_long = 0; inst->undo_pa_seq = 0;
}
/* Clip c of track t into the step's slot i: the clip, its automation, its
 * pad pressure and its Audio clip. */
static void undo_take_clip(seq8_instance_t *inst, int i, int t, int c) {
    inst->undo_clip_tracks[i]  = (uint8_t)t;
    inst->undo_clip_indices[i] = (uint8_t)c;
    undo_snap(inst, &inst->undo_clips[i], &inst->tracks[t].clips[c]);
    pa_undo_capture(inst, inst->undo_pa[i], &inst->undo_pa_count[i],
                    &inst->undo_pa_partial[i], t, c);
    memcpy(&inst->undo_auto_at[i], at_r(&inst->tracks[t], c), sizeof(at_auto_t));
    au_undo_snap(inst, &inst->undo_au[i], &inst->undo_au_on[i], t, c);
}
static void undo_clip_step_open(seq8_instance_t *inst, int clear_stopped) {
    inst->undo_valid = 1;
    if (clear_stopped) memset(inst->undo_stopped, 0, sizeof inst->undo_stopped);
    flat_drop(inst);                 /* a new step: Flatten's goes */
    inst->undo_slc_t = -1;           /* ...and a Slicer's slot, unless this step takes it */
    inst->redo_valid = 0;
    inst->drum_undo_valid = 0;
    inst->drum_row_undo_valid = 0;   /* an earlier step's drum rows are not this one's */
    inst->drum_row_redo_valid = 0;
    inst->drum_redo_valid = 0;       /* (Redo takes a drum clip's first: an older step's would go on over this one) */
}

static void undo_begin_single(seq8_instance_t *inst, int t, int c) {
    song_undo_opened(inst);          /* (a cut's moved links: not this step's) */
    if (inst->undo_locked) return;
    undo_clip_step_fresh(inst);
    inst->undo_clip_count    = 1;
    undo_take_clip(inst, 0, t, c);
    undo_clip_step_open(inst, 1);
}

static void drum_snap_from_lane(drum_rec_snap_lane_t *d, const drum_lane_t *lane) {
    const clip_t *src = &lane->clip;
    memcpy(d->steps,            src->steps,            SEQ_STEPS);
    memcpy(d->step_notes,       src->step_notes,       SEQ_STEPS * 8);
    memcpy(d->step_note_count,  src->step_note_count,  SEQ_STEPS);
    memcpy(d->step_vel,         src->step_vel,         SEQ_STEPS);
    memcpy(d->step_gate,        src->step_gate,        SEQ_STEPS * sizeof(uint16_t));
    memcpy(d->note_tick_offset, src->note_tick_offset, SEQ_STEPS * 8 * sizeof(int16_t));
    memcpy(d->step_iter,    src->step_iter,    SEQ_STEPS);
    memcpy(d->step_random,  src->step_random,  SEQ_STEPS);
    memcpy(d->step_ratchet, src->step_ratchet, SEQ_STEPS);
    d->length     = src->length;
    d->ticks_per_step = src->ticks_per_step;
    d->loop_start = src->loop_start;
    d->active     = src->active;
    d->playback_dir = src->playback_dir;
    d->playback_audio_reverse = src->playback_audio_reverse;
    d->pfx_params = lane->pfx_params;
    d->note_count = src->note_count;
    if (!src->ext) memcpy(d->notes, src->notes, (size_t)src->note_count * sizeof(note_t));
}

/* A restored clip's notes as its image held them — n of them, from src (NULL:
 * already in place). They are the image's own, never rebuilt from the step
 * grid: that holds one velocity and one length a step, 8 notes of it, and no
 * mark of a written-in copy's note. (What a recording held back till the
 * wrap — suppress_until_wrap — belonged to that pass.) */
static void clip_notes_restored(clip_t *cl, const note_t *src, uint32_t n) {
    if (n > cl->note_cap) n = cl->note_cap;
    if (src && n) memcpy(cl->notes, src, (size_t)n * sizeof(note_t));
    for (uint32_t i = 0; i < n; i++) cl->notes[i].suppress_until_wrap = 0;
    if (n < cl->note_cap) memset(cl->notes + n, 0, (size_t)(cl->note_cap - n) * sizeof(note_t));
    cl->note_count = (uint16_t)n;
    cl->occ_dirty  = 1;
}

static int drum_snap_lane_is_empty(const drum_rec_snap_lane_t *s, int l);

/* A grown lane's step arrays and notes, whole, into or out of an Undo block
 * (laid out as a clip's storage; `cap` steps; its note count in the image). */
static void dsnap_blk_put(void *blk, const clip_t *src) {
    char *b = (char *)blk;
    const size_t n = src->cap;
    memcpy(b + g_cb_off[CB_NOTES], src->notes, (size_t)src->note_count * sizeof(note_t));
    memcpy(b + g_cb_off[CB_STEPS], src->steps, n);
    memcpy(b + g_cb_off[CB_SNOTES], src->step_notes, n * 8);
    memcpy(b + g_cb_off[CB_NC], src->step_note_count, n);
    memcpy(b + g_cb_off[CB_VEL], src->step_vel, n);
    memcpy(b + g_cb_off[CB_GATE], src->step_gate, n * sizeof(uint16_t));
    memcpy(b + g_cb_off[CB_TOFF], src->note_tick_offset, n * 8 * sizeof(int16_t));
    memcpy(b + g_cb_off[CB_ITER], src->step_iter, n);
    memcpy(b + g_cb_off[CB_RAND], src->step_random, n);
    memcpy(b + g_cb_off[CB_RATCH], src->step_ratchet, n);
}
static void dsnap_blk_get(clip_t *dst, const void *blk, uint32_t n) {
    const char *b = (const char *)blk;
    memcpy(dst->steps, b + g_cb_off[CB_STEPS], n);
    memcpy(dst->step_notes, b + g_cb_off[CB_SNOTES], n * 8);
    memcpy(dst->step_note_count, b + g_cb_off[CB_NC], n);
    memcpy(dst->step_vel, b + g_cb_off[CB_VEL], n);
    memcpy(dst->step_gate, b + g_cb_off[CB_GATE], n * sizeof(uint16_t));
    memcpy(dst->note_tick_offset, b + g_cb_off[CB_TOFF], n * 8 * sizeof(int16_t));
    memcpy(dst->step_iter, b + g_cb_off[CB_ITER], n);
    memcpy(dst->step_random, b + g_cb_off[CB_RAND], n);
    memcpy(dst->step_ratchet, b + g_cb_off[CB_RATCH], n);
}

/* SPI thread: drum clip dc into its Undo (side 0) or Redo (side 1) image —
 * every lane's first 256 steps and settings in its snapshot, and a grown
 * lane whole in a block of that side, which the feeder keeps committed. A
 * grown lane with no block marks the side bad: that step is refused whole,
 * never half restored. */
static void drum_image_capture(seq8_instance_t *inst, int side, const drum_clip_t *dc) {
    drum_rec_snap_lane_t *snap = side ? inst->drum_redo_lanes : inst->drum_undo_lanes;
    const int drop = __atomic_load_n(&inst->ub_drop, __ATOMIC_ACQUIRE);
    int k = 0;
    inst->dsnap_bad[side] = 0;
    for (int l = 0; l < DRUM_LANES; l++) {
        const drum_lane_t *lane = dl_r(dc, l);
        drum_snap_from_lane(&snap[l], lane);
        inst->dsnap_cap[side][l] = lane->clip.cap;
        inst->dsnap_blk[side][l] = 0;
        if (!lane->clip.ext) continue;
        void *b = !drop && k < DRUM_LANES ? __atomic_load_n(&inst->dub_blk[side][k], __ATOMIC_ACQUIRE) : NULL;
        if (!b || __atomic_load_n(&inst->dub_cap[side][k], __ATOMIC_ACQUIRE) < lane->clip.cap) { inst->dsnap_bad[side] = 1; continue; }
        dsnap_blk_put(b, &lane->clip);
        inst->dsnap_blk[side][l] = (int8_t)(++k);
    }
}

/* Can image `side` go back onto dc whole? Not if a grown lane found no
 * block, or a lane it holds grown is no longer that long. */
static int drum_image_ok(const seq8_instance_t *inst, int side, const drum_clip_t *dc) {
    if (inst->dsnap_bad[side]) return 0;
    for (int l = 0; l < DRUM_LANES; l++) {
        if (!inst->dsnap_blk[side][l]) continue;
        const clip_t *live = &dl_r(dc, l)->clip;
        if (!live->ext || live->cap < inst->dsnap_cap[side][l]) return 0;
    }
    return 1;
}

/* Image `side` back onto dc (drum_image_ok first). */
static void drum_image_restore(seq8_instance_t *inst, int side, drum_clip_t *dc) {
    const drum_rec_snap_lane_t *snap = side ? inst->drum_redo_lanes : inst->drum_undo_lanes;
    for (int l = 0; l < DRUM_LANES; l++) {
        const drum_rec_snap_lane_t *src = &snap[l];
        /* a lane on the shared defaults stays there when the snapshot holds
         * exactly those defaults */
        if (!dl_owned(dc, l) && drum_snap_lane_is_empty(src, l)) continue;
        drum_lane_t *lane = dl_w(inst, dc, l);
        if (!lane) continue;
        clip_t *dst = &lane->clip;
        const note_t *notes = src->notes;
        memcpy(dst->steps,            src->steps,            SEQ_STEPS);
        memcpy(dst->step_notes,       src->step_notes,       SEQ_STEPS * 8);
        memcpy(dst->step_note_count,  src->step_note_count,  SEQ_STEPS);
        memcpy(dst->step_vel,         src->step_vel,         SEQ_STEPS);
        memcpy(dst->step_gate,        src->step_gate,        SEQ_STEPS * sizeof(uint16_t));
        memcpy(dst->note_tick_offset, src->note_tick_offset, SEQ_STEPS * 8 * sizeof(int16_t));
        memcpy(dst->step_iter,    src->step_iter,    SEQ_STEPS);
        memcpy(dst->step_random,  src->step_random,  SEQ_STEPS);
        memcpy(dst->step_ratchet, src->step_ratchet, SEQ_STEPS);
        {   /* a grown lane: the rest of it; storage past what the image
             * held (the lane grew since) is cleared */
            uint32_t had = SEQ_STEPS;
            const int k = inst->dsnap_blk[side][l] - 1;
            if (k >= 0) notes = (const note_t *)((const char *)inst->dub_blk[side][k] + g_cb_off[CB_NOTES]);
            if (k >= 0) { had = inst->dsnap_cap[side][l]; dsnap_blk_get(dst, inst->dub_blk[side][k], had); }
            if (dst->cap > had) {
                const size_t n = dst->cap - had;
                memset(dst->steps + had, 0, n);
                memset(dst->step_notes + had, 0, n * 8);
                memset(dst->step_note_count + had, 0, n);
                memset(dst->step_vel + had, 0, n);
                memset(dst->step_gate + had, 0, n * sizeof(uint16_t));
                memset(dst->note_tick_offset + had, 0, n * 8 * sizeof(int16_t));
                memset(dst->step_iter + had, 0, n);
                memset(dst->step_random + had, 0, n);
                memset(dst->step_ratchet + had, 0, n);
            }
        }
        /* the window inside the lane's storage, always (the recorder and
         * the step edits index inside it) */
        dst->loop_start    = src->loop_start < dst->cap ? src->loop_start : (uint16_t)(dst->cap - 1);
        dst->length        = dst->loop_start + src->length <= dst->cap ? src->length : (uint16_t)(dst->cap - dst->loop_start);
        if (src->ticks_per_step) dst->ticks_per_step = src->ticks_per_step;   /* 0 = a snapshot from before tps was kept */
        dst->active        = src->active;
        dst->playback_dir  = src->playback_dir;
        dst->playback_audio_reverse = src->playback_audio_reverse;
        dst->pp_dir_state  = initial_pp_dir(dst->playback_dir);
        lane->pfx_params   = src->pfx_params;
        clip_notes_restored(dst, notes, src->note_count);
    }
}

/* Row `row`'s drum clips on the tracks in `only` (bit t) into dst. A track
 * left out is marked failed, so a restore leaves it alone. */
/* Which side (0 Undo, 1 Redo) a row image is, and the first rub block of
 * that side it takes (after the step's image 0). */
static int rub_where(const seq8_instance_t *inst, const drum_row_snap_t *r, uint32_t *first) {
    const int side = r == &inst->drum_row_redo_lanes[0] || r == &inst->drum_row_redo_lanes[1];
    const drum_row_snap_t *base = side ? inst->drum_row_redo_lanes : inst->drum_row_undo_lanes;
    *first = r == &base[1] ? base[0].ng : 0;
    return side;
}
static void drum_row_snap_tracks(seq8_instance_t *inst, int row, drum_row_snap_t *dst, uint8_t only) {
    int t, l;
    uint32_t k0;
    const int side = rub_where(inst, dst, &k0);
    const int drop = __atomic_load_n(&inst->ub_drop, __ATOMIC_ACQUIRE);
    snap_row_release(inst, dst);
    dst->only = only;
    for (t = 0; t < NUM_TRACKS; t++) {
        drum_clip_t *dc = inst->tracks[t].drum_clips[row];
        if (!((only >> t) & 1u)) { dst->failed |= (uint8_t)(1u << t); continue; }
        if (!dc) continue;
        dst->has_clip |= (uint8_t)(1u << t);
        for (l = 0; l < DRUM_LANES; l++) {
            if (!dl_owned(dc, l)) continue;      /* NULL = the shared empty lane */
            drum_snap_blk_t *b = snap_take(inst);
            if (!b) { dst->failed |= (uint8_t)(1u << t); break; }
            const drum_lane_t *lane = dl_r(dc, l);
            drum_snap_from_lane(&b->s, lane);
            dst->lane[t][l] = b;
            if (!lane->clip.ext) continue;
            {   /* a grown lane: whole, in the side's next rub block */
                const uint32_t k = k0 + dst->ng;
                void *g = !drop && k < RUB_MAX ? __atomic_load_n(&inst->rub_blk[side][k], __ATOMIC_ACQUIRE) : NULL;
                if (!g || __atomic_load_n(&inst->rub_cap[side][k], __ATOMIC_ACQUIRE) < lane->clip.cap) { dst->bad = 1; continue; }
                dsnap_blk_put(g, &lane->clip);
                dst->gk[t][l] = (uint16_t)(k + 1);
                dst->gcap[t][l] = lane->clip.cap;
                dst->ng++;
            }
        }
    }
}

/* Can row image r go back whole? Not if a grown lane found no block, or a
 * lane it holds grown is no longer grown as far (the clip let it go). */
static int drum_row_ok(const seq8_instance_t *inst, int row, const drum_row_snap_t *r) {
    if (r->bad) return 0;
    for (int t = 0; t < NUM_TRACKS; t++) {
        if ((r->failed >> t) & 1u) continue;
        const drum_clip_t *dc = inst->tracks[t].drum_clips[row];
        for (int l = 0; l < DRUM_LANES; l++) {
            if (!r->gk[t][l]) continue;
            if (!dc || !dl_owned(dc, l)) return 0;
            const clip_t *live = &dc->lane_p[l]->clip;
            if (!live->ext || live->cap < r->gcap[t][l]) return 0;
        }
    }
    return 1;
}
/* ...every row image of an Undo (side 0) or Redo (1) step. */
static int drum_rows_ok(const seq8_instance_t *inst, int side) {
    const int n = side ? inst->drum_row_redo_valid : inst->drum_row_undo_valid;
    const drum_row_snap_t *im = side ? inst->drum_row_redo_lanes : inst->drum_row_undo_lanes;
    const uint8_t *rows = side ? inst->drum_row_redo_clips : inst->drum_row_undo_clips;
    for (int s = 0; s < n && s < 2; s++) if (!drum_row_ok(inst, rows[s], &im[s])) return 0;
    return 1;
}

static void drum_row_snap(seq8_instance_t *inst, int row, drum_row_snap_t *dst) {
    drum_row_snap_tracks(inst, row, dst, 0xFF);
}

/* Does snapshot lane s hold exactly what the shared empty lane l holds, in
 * every field a restore writes? (ticks_per_step 0 = "keep": matches.) */
static int drum_snap_lane_is_empty(const drum_rec_snap_lane_t *s, int l) {
    const drum_lane_t *e = &g_drum_empty[l];
    const clip_t *c = &e->clip;
    return !memcmp(s->steps, c->steps, SEQ_STEPS)
        && !memcmp(s->step_notes, c->step_notes, SEQ_STEPS * 8)
        && !memcmp(s->step_note_count, c->step_note_count, SEQ_STEPS)
        && !memcmp(s->step_vel, c->step_vel, SEQ_STEPS)
        && !memcmp(s->step_gate, c->step_gate, SEQ_STEPS * sizeof(uint16_t))
        && !memcmp(s->note_tick_offset, c->note_tick_offset, SEQ_STEPS * 8 * sizeof(int16_t))
        && !memcmp(s->step_iter, c->step_iter, SEQ_STEPS)
        && !memcmp(s->step_random, c->step_random, SEQ_STEPS)
        && !memcmp(s->step_ratchet, c->step_ratchet, SEQ_STEPS)
        && s->length == c->length && s->loop_start == c->loop_start
        && (s->ticks_per_step == 0 || s->ticks_per_step == c->ticks_per_step)
        && s->active == c->active && s->playback_dir == c->playback_dir
        && s->playback_audio_reverse == c->playback_audio_reverse
        && !memcmp(&s->pfx_params, &e->pfx_params, sizeof e->pfx_params);
}

static void drum_row_restore(seq8_instance_t *inst, int row, const drum_row_snap_t *src) {
    int t, l;
    drum_rec_snap_lane_t empty;
    /* a restore never lets a grown lane's block go: the other side of the
     * step (Redo of this Undo, or Undo of this Redo) puts a grown lane back
     * into it */
    const uint8_t keep = inst->lane_keep;
    inst->lane_keep = 1;
    for (t = 0; t < NUM_TRACKS; t++) {
        drum_clip_t *dc = inst->tracks[t].drum_clips[row];
        if ((src->failed >> t) & 1u) continue;   /* no image of this track: leave it */
        /* Check if snapshot has any data for this track */
        int has_data = 0;
        if ((src->has_clip >> t) & 1u)
            for (l = 0; l < DRUM_LANES; l++)
                if (src->lane[t][l] ? src->lane[t][l]->s.active : g_drum_empty[l].clip.active) {
                    has_data = 1;
                    break;
                }
        if (!dc && !has_data) continue;
        if (!dc && has_data) {   /* from the ring (never allocated here) */
            if (!drum_clip_ensure(inst, &inst->tracks[t], row)) continue;
            dc = inst->tracks[t].drum_clips[row];
        }
        if (dc && !has_data) {
            /* Empty snapshot: keep the clip allocated and clear its lanes —
             * both for the active_clip crash invariant the live/render drum
             * paths rely on, AND because drum-clip allocation is monotonic
             * (never freed mid-life; see drum_clips_free): the remote-UI
             * snapshot may be reading this memory on a host worker thread. */
            drum_clip_clips_init(inst, dc);
            continue;
        }
        for (l = 0; l < DRUM_LANES; l++) {
            const drum_rec_snap_lane_t *s;
            if (src->lane[t][l]) s = &src->lane[t][l]->s;
            else { drum_snap_from_lane(&empty, &g_drum_empty[l]); s = &empty; }
            /* A lane still on the shared defaults stays there when the
             * snapshot holds exactly those defaults (the restore would
             * write nothing a reader can tell apart). */
            if (!dl_owned(dc, l) && drum_snap_lane_is_empty(s, l)) continue;
            drum_lane_t *lane = dl_w(inst, dc, l);
            if (!lane) continue;
            clip_t *dst = &lane->clip;
            const note_t *notes = s->notes;
            memcpy(dst->steps,            s->steps,            SEQ_STEPS);
            memcpy(dst->step_notes,       s->step_notes,       SEQ_STEPS * 8);
            memcpy(dst->step_note_count,  s->step_note_count,  SEQ_STEPS);
            memcpy(dst->step_vel,         s->step_vel,         SEQ_STEPS);
            memcpy(dst->step_gate,        s->step_gate,        SEQ_STEPS * sizeof(uint16_t));
            memcpy(dst->note_tick_offset, s->note_tick_offset, SEQ_STEPS * 8 * sizeof(int16_t));
            memcpy(dst->step_iter,    s->step_iter,    SEQ_STEPS);
            memcpy(dst->step_random,  s->step_random,  SEQ_STEPS);
            memcpy(dst->step_ratchet, s->step_ratchet, SEQ_STEPS);
            {   /* a grown lane: the rest of it (drum_rows_ok checked it fits);
                 * storage past what the image held is cleared */
                uint32_t had = SEQ_STEPS;
                if (src->gk[t][l]) {
                    uint32_t k0;
                    const int side = rub_where(inst, src, &k0);
                    had = src->gcap[t][l];
                    if (had > dst->cap) had = dst->cap;
                    const void *g = inst->rub_blk[side][src->gk[t][l] - 1];
                    dsnap_blk_get(dst, g, had);
                    notes = (const note_t *)((const char *)g + g_cb_off[CB_NOTES]);
                }
                if (dst->cap > had) clip_steps_reset(dst, (int)had, (int)dst->cap);
            }
            dst->length       = s->length;
            if (s->ticks_per_step) dst->ticks_per_step = s->ticks_per_step;   /* 0 = a snapshot from before tps was kept */
            dst->loop_start   = s->loop_start;
            dst->active       = s->active;
            dst->playback_dir = s->playback_dir;
            dst->playback_audio_reverse = s->playback_audio_reverse;
            dst->pp_dir_state = initial_pp_dir(dst->playback_dir);
            lane->pfx_params  = s->pfx_params;
            clip_notes_restored(dst, notes, s->note_count);
        }
    }
    inst->lane_keep = keep;
}

static void undo_begin_row(seq8_instance_t *inst, int row_c) {
    song_undo_opened(inst);          /* (a cut's moved links: not this step's) */
    undo_clip_step_fresh(inst);
    int t;
    inst->undo_clip_count = NUM_TRACKS;
    for (t = 0; t < NUM_TRACKS; t++) {
        undo_take_clip(inst, t, t, row_c);
    }
    undo_clip_step_open(inst, 1);
    drum_row_snap(inst, row_c, &inst->drum_row_undo_lanes[0]);
    inst->drum_row_undo_clips[0] = (uint8_t)row_c;
    inst->drum_row_undo_valid = 1;
    inst->drum_row_redo_valid = 0;
}

/* Snapshot two clips (src + dst) for cut operations — restores both on undo. */
static void undo_begin_clip_pair(seq8_instance_t *inst, int srcT, int srcC, int dstT, int dstC) {
    song_undo_opened(inst);          /* (a cut's moved links: not this step's) */
    undo_clip_step_fresh(inst);
    inst->undo_clip_count      = 2;
    undo_take_clip(inst, 0, srcT, srcC);
    undo_take_clip(inst, 1, dstT, dstC);
    undo_clip_step_open(inst, 1);
}

/* A drum clip cut: both clips as one step — the clip_t pair (program,
 * automation) and the two drum clips, as row images of only those tracks. */
static void undo_begin_drum_clip_pair(seq8_instance_t *inst, int srcT, int srcC, int dstT, int dstC) {
    if (inst->undo_locked) return;
    undo_begin_clip_pair(inst, srcT, srcC, dstT, dstC);
    if (srcC == dstC) {
        drum_row_snap_tracks(inst, srcC, &inst->drum_row_undo_lanes[0], (uint8_t)((1u << srcT) | (1u << dstT)));
        inst->drum_row_undo_clips[0] = (uint8_t)srcC;
        inst->drum_row_undo_valid = 1;
    } else {
        drum_row_snap_tracks(inst, dstC, &inst->drum_row_undo_lanes[0], (uint8_t)(1u << dstT));
        inst->drum_row_undo_clips[0] = (uint8_t)dstC;
        drum_row_snap_tracks(inst, srcC, &inst->drum_row_undo_lanes[1], (uint8_t)(1u << srcT));
        inst->drum_row_undo_clips[1] = (uint8_t)srcC;
        inst->drum_row_undo_valid = 2;
    }
}

/* Snapshot clips cs[0..n) of track t as one undo step (Flatten's takes in
 * place: every clip it replaces comes back with one Undo). */
static void undo_begin_track_clips(seq8_instance_t *inst, int t, const uint8_t *cs, int n) {
    song_undo_opened(inst);          /* (a cut's moved links: not this step's) */
    int i;
    if (inst->undo_locked || n < 1) return;
    undo_clip_step_fresh(inst);        /* (only once a step is taken) */
    if (n > UNDO_MAX_CLIPS) n = UNDO_MAX_CLIPS;
    inst->undo_clip_count = (uint8_t)n;
    for (i = 0; i < n; i++) {
        int c = cs[i];
        undo_take_clip(inst, i, t, c);
    }
    undo_clip_step_open(inst, 1);
}

/* Snapshot clips (ts[k], cs[k]) of any tracks as one undo step: a knob that
 * drives several tracks writes automation in each one's clip. */
static void undo_begin_clips(seq8_instance_t *inst, const uint8_t *ts, const uint8_t *cs, int n) {
    if (inst->undo_locked || n < 1) return;
    song_undo_opened(inst);          /* (a cut's moved links: not this step's) */
    undo_clip_step_fresh(inst);
    if (n > UNDO_MAX_CLIPS) n = UNDO_MAX_CLIPS;
    inst->undo_clip_count = (uint8_t)n;
    for (int i = 0; i < n; i++) undo_take_clip(inst, i, ts[i], cs[i]);
    undo_clip_step_open(inst, 1);
}

/* A Slicer's step: every clip of track t (their steps play its chops, which
 * an edit renumbers) — the Session rows and the song's region copies — and
 * its slot, as one undo step: a chop-editor visit, a sample picked / removed
 * / trimmed, leaving the Slicer. Taken whatever the song holds. */
static void undo_begin_slicer(seq8_instance_t *inst, int t) {
    uint8_t cs[NUM_CLIPS];
    int c;
    if (inst->undo_locked) return;
    /* A chop edit renumbers the region copies too: the step holds their
     * notes (shu_snap). No room for them yet: no step, never half of one. */
    if (!shu_snap(inst, 0, t)) { inst->undo_valid = 0; inst->undo_slc_t = -1; return; }
    for (c = 0; c < NUM_CLIPS; c++) cs[c] = (uint8_t)c;
    undo_begin_track_clips(inst, t, cs, NUM_CLIPS);
    au_slc_snap(inst, &inst->undo_slc, &inst->undo_slc_t, t);
}

/* Snapshot two full rows (src + dst, 16 clips) for row cut operations. */
static void undo_begin_row_pair(seq8_instance_t *inst, int srcRow, int dstRow) {
    song_undo_opened(inst);          /* (a cut's moved links: not this step's) */
    undo_clip_step_fresh(inst);
    int t;
    inst->undo_clip_count = NUM_TRACKS * 2;
    for (t = 0; t < NUM_TRACKS; t++) {
        undo_take_clip(inst, t, t, srcRow);
        undo_take_clip(inst, t + NUM_TRACKS, t, dstRow);
    }
    undo_clip_step_open(inst, 1);
    drum_row_snap(inst, dstRow, &inst->drum_row_undo_lanes[0]);
    inst->drum_row_undo_clips[0] = (uint8_t)dstRow;
    drum_row_snap(inst, srcRow, &inst->drum_row_undo_lanes[1]);
    inst->drum_row_undo_clips[1] = (uint8_t)srcRow;
    inst->drum_row_undo_valid = 2;
    inst->drum_row_redo_valid = 0;
}

/* Snapshot all 8 tracks at a given clip for scene bake undo.
 * Melodic clips go into undo_clips[]; drum clips via drum_row_snap — and into
 * undo_clips[] too where the bake takes automation of its Direction out of
 * one (the row image holds no automation). */
static int undo_scene_takes(const seq8_instance_t *inst, int t, int c);   /* seq8_bake_auto.c */
static void undo_begin_scene_bake(seq8_instance_t *inst, int clip) {
    song_undo_opened(inst);          /* (a cut's moved links: not this step's) */
    undo_clip_step_fresh(inst);
    int t, mc = 0;
    for (t = 0; t < NUM_TRACKS; t++) {
        if (undo_scene_takes(inst, t, clip)) {
            undo_take_clip(inst, mc, t, clip);
            mc++;
        }
    }
    inst->undo_clip_count    = (uint8_t)mc;
    /* its own step: no stopped-clip marks carried over from the step before
     * (Undo would re-arm whatever clip now sits in a marked slot). A bake
     * never stops a clip it bakes, so it has no marks of its own to keep —
     * also when a bake job opens this step for a Slicer's REMIX first and
     * takes the clips again into it later (seq8_bake.c). */
    undo_clip_step_open(inst, 1);
    drum_row_snap(inst, clip, &inst->drum_row_undo_lanes[0]);
    inst->drum_row_undo_clips[0] = (uint8_t)clip;
    inst->drum_row_undo_valid    = 1;
    inst->drum_row_redo_valid    = 0;
}

static void undo_begin_drum_clip(seq8_instance_t *inst, int t, int c) {
    song_undo_opened(inst);          /* (a cut's moved links: not this step's) */
    if (inst->undo_locked) return;
    inst->dundo_pa_long = 0; inst->dundo_pa_seq = 0;           /* this step's automation snapshot, fresh */
    drum_clip_t *dc = inst->tracks[t].drum_clips[c];
    if (!dc) return;
    drum_image_capture(inst, 0, dc);
    pa_undo_capture(inst, inst->drum_undo_pa, &inst->drum_undo_pa_count,
                    &inst->drum_undo_pa_partial, t, c);
    inst->drum_undo_stopped = 0;
    inst->drum_undo_valid = 1;
    flat_drop(inst);                 /* a new step: Flatten's goes */
    inst->undo_slc_t = -1;           /* ...and a Slicer's slot, unless this step takes it */
    inst->drum_undo_track = (uint8_t)t;
    inst->drum_undo_clip  = (uint8_t)c;
    inst->drum_redo_valid = 0;
    inst->undo_valid = 0;
    inst->redo_valid = 0;
}

static void apply_clip_restore(seq8_instance_t *inst,
                                clip_t *clips,
                                uint8_t *tracks, uint8_t *indices, uint8_t count) {
    int i;
    /* A grown clip's snapshot cannot be held yet (undo has only 256-step
     * clips until the song pool): what the snapshot holds is not that clip,
     * so restore nothing rather than write an older clip over it. */
    if (undo_step_unrestorable(inst, 0, clips, tracks, indices, count)) return;
    for (i = 0; i < (int)count; i++) {
        int t = (int)tracks[i], c = (int)indices[i];
        seq8_track_t *tr = &inst->tracks[t];
        int is_active_clip = ((int)tr->active_clip == c);
        int is_queued_clip = (tr->queued_clip == (int8_t)c);
        if ((tr->recording || tr->record_armed) && (is_active_clip || is_queued_clip)) {
            finalize_pending_notes(&tr->clips[c], tr);
            silence_track_notes_v2(inst, tr);
            tr->recording         = 0;
            tr->record_armed      = 0;
            tr->rec_pending_count = 0;
        }
        if ((int)inst->count_in_track == t && inst->count_in_ticks > 0)
            inst->count_in_ticks = 0;
        {   /* The pass counter is playback, not content: a clip playing on
             * pass 3 stays on pass 3 (ruled 2026-11-21 — restoring the
             * snapshot's value made its Iter conditions jump phase). */
            uint16_t live_cycle = tr->clips[c].loop_cycle;
            clip_copy(&tr->clips[c], &clips[i]);
            tr->clips[c].loop_cycle = live_cycle;   /* undo keeps the live pass count */
        }
        clip_notes_restored(&tr->clips[c], NULL, tr->clips[c].note_count);
        if (is_active_clip)
            pfx_sync_from_clip(tr);
    }
}

/* An edit is about to stop clip c of track t because it emptied it. Undo puts
 * back what the edit took, so it has to know the clip was playing; a clip the
 * user stopped or started separately is never touched by an undo. */
static void undo_note_stopped(seq8_instance_t *inst, int t, int c) {
    const seq8_track_t *tr = &inst->tracks[t];
    int i;
    if ((int)tr->active_clip != c || !(tr->clip_playing || tr->will_relaunch)) return;
    if (inst->drum_undo_valid && inst->drum_undo_track == t && inst->drum_undo_clip == c)
        inst->drum_undo_stopped = 1;
    if (!inst->undo_valid) return;
    for (i = 0; i < (int)inst->undo_clip_count; i++)
        if (inst->undo_clip_tracks[i] == t && inst->undo_clip_indices[i] == c)
            inst->undo_stopped[i] = 1;
}

/* Undo of that edit: the clip plays again (next launch point when running, on
 * the next Play when stopped). 1 = it was re-armed, so Redo may stop it. */
static int clip_rearm(seq8_instance_t *inst, int t, int c) {
    seq8_track_t *tr = &inst->tracks[t];
    if ((int)tr->active_clip != c || tr->clip_playing || tr->will_relaunch) return 0;
    if (inst->playing) { if (tr->queued_clip < 0) tr->queued_clip = (int8_t)c; }
    else tr->will_relaunch = 1;
    return 1;
}

/* Redo of that edit: stopped again. */
static int clip_restop(seq8_instance_t *inst, int t, int c) {
    seq8_track_t *tr = &inst->tracks[t];
    if ((int)tr->active_clip != c) return 0;
    silence_track_notes_v2(inst, tr);
    tr->clip_playing = 0;
    tr->will_relaunch = 0;
    if (tr->queued_clip == c) tr->queued_clip = -1;
    return 1;
}

/* ---- Pad-pressure aftertouch automation (at_auto_t) ---- */

/* Reset: drop all lanes (free slots = AT_LANE_FREE, counts 0). */
static void at_auto_reset(at_auto_t *a) {
    memset(a, 0, sizeof(at_auto_t));
    memset(a->pitch, AT_LANE_FREE, AT_MAX_LANES);
}

/* True if the clip has any recorded AT data. */
static int at_auto_has_data(const at_auto_t *a) {
    int i;
    for (i = 0; i < AT_MAX_LANES; i++)
        if (a->pitch[i] != AT_LANE_FREE && a->count[i] > 0) return 1;
    return 0;
}

/* Find the lane for a pitch key (0-127 poly, 255 channel), or -1. */
static int at_auto_find_lane(const at_auto_t *a, uint8_t key) {
    int i;
    for (i = 0; i < AT_MAX_LANES; i++) if (a->pitch[i] == key) return i;
    return -1;
}

/* Find-or-allocate the lane for a pitch key; -1 if all lanes are in use. */
static int at_auto_alloc_lane(at_auto_t *a, uint8_t key) {
    int i = at_auto_find_lane(a, key);
    if (i >= 0) return i;
    for (i = 0; i < AT_MAX_LANES; i++)
        if (a->pitch[i] == AT_LANE_FREE) { a->pitch[i] = key; a->count[i] = 0; return i; }
    return -1;
}

/* Insert/update a sorted breakpoint in a lane. Drops silently when full. */
static void at_auto_set_point(at_auto_t *a, int lane, uint32_t tick, uint8_t val) {
    int i, n = (int)a->count[lane];
    if (a->loop_len) tick %= a->loop_len;
    for (i = 0; i < n; i++)
        if (a->ticks[lane][i] == tick) { a->vals[lane][i] = val; return; }
    if (n >= AT_MAX_POINTS) return;
    int ins = n;
    for (i = 0; i < n; i++) if (a->ticks[lane][i] > tick) { ins = i; break; }
    for (i = n; i > ins; i--) {
        a->ticks[lane][i] = a->ticks[lane][i - 1];
        a->vals[lane][i]  = a->vals[lane][i - 1];
    }
    a->ticks[lane][ins] = tick;
    a->vals[lane][ins]  = val;
    a->count[lane]++;
}

/* Evaluate lane output at clip tick t: linear interpolation inside the recorded
 * span, hold the last value after it, undefined before the first point (so no
 * pressure is asserted ahead of the gesture). *defined=0 → send nothing. */
static int at_auto_eval(const at_auto_t *a, int lane, uint32_t t, int *defined) {
    int n = (int)a->count[lane];
    if (defined) *defined = 1;
    if (n == 0 || t < a->ticks[lane][0]) { if (defined) *defined = 0; return -1; }
    int lo = -1, hi = -1, i;
    for (i = 0; i < n; i++) {
        if (a->ticks[lane][i] <= t) lo = i;
        else { hi = i; break; }
    }
    if (hi == -1) return (int)a->vals[lane][lo];   /* tail: hold last value */
    int64_t t0 = a->ticks[lane][lo], t1 = a->ticks[lane][hi];
    int v0 = a->vals[lane][lo],  v1 = a->vals[lane][hi];
    int64_t sp = t1 - t0;
    if (sp <= 0) return v1;
    int fr = (int)(((int64_t)t - t0) * 127 / sp);
    return clamp_i(v0 + (v1 - v0) * fr / 127, 0, 127);
}

/* The emit side of per-parameter automation's MIDI targets ("cc:<n>" and
 * "at"): an automation entry names its CC directly, and aftertouch arrives as
 * cc = -1. */
/* `v` is the store's 14-bit value (0..PA_VAL_MAX): pitch bend goes out whole
 * (LSB, MSB), CC and channel pressure as its top 7 bits. */
static void pa_emit_midi(seq8_track_t *tr, int cc, uint16_t v) {
    uint8_t ch = tr->channel & 0x0F;
    if (v > 16383) v = 16383;
    if (cc == -2) {
        pfx_send(&tr->pfx, (uint8_t)(0xE0 | ch), (uint8_t)(v & 0x7F), (uint8_t)(v >> 7));
        return;
    }
    uint8_t v7 = (uint8_t)((v * 127u) / 16383u);
    if (cc < 0)
        pfx_send(&tr->pfx, (uint8_t)(0xD0 | ch), v7, 0);       /* channel pressure */
    else if (cc <= 127)
        pfx_send(&tr->pfx, (uint8_t)(0xB0 | ch), (uint8_t)cc, v7);
}
/* Recorded pad-pressure aftertouch gives its pressure back: every lane of the
 * clip it last played that left a non-zero value gets a 0, then the cache is
 * cleared. On Stop and on a clip switch (ruled 2026-11-21: aftertouch returns
 * to 0, as pitch bend recentres). */
static void at_auto_release(seq8_track_t *tr) {
    if (tr->at_last_clip < CLIP_SLOTS) {
        const at_auto_t *a = at_r(tr, tr->at_last_clip);
        uint8_t ch = tr->channel & 0x0F;
        for (int l = 0; l < AT_MAX_LANES; l++) {
            uint8_t k = a->pitch[l];
            if (k == AT_LANE_FREE || tr->at_last_sent[l] == 0xFF || tr->at_last_sent[l] == 0) continue;
            if (k == AT_LANE_CHAN) pfx_send(&tr->pfx, (uint8_t)(0xD0 | ch), 0, 0);   /* B5-padat */
            else                   pfx_send(&tr->pfx, (uint8_t)(0xA0 | ch), k, 0);
        }
    }
    memset(tr->at_last_sent, 0xFF, AT_MAX_LANES);
}

/* A clip's Program / Bank (per clip, 2026-09-03): sent when the clip launches
 * and when set. -1 = unset = nothing sent. Bank before program, MSB then LSB. */
static void clip_send_program(seq8_track_t *tr, const clip_t *cl) {
    uint8_t ch = tr->channel & 0x0F;
    if (cl->bank_msb >= 0) pfx_send(&tr->pfx, (uint8_t)(0xB0 | ch), 0,  (uint8_t)cl->bank_msb);
    if (cl->bank_lsb >= 0) pfx_send(&tr->pfx, (uint8_t)(0xB0 | ch), 32, (uint8_t)cl->bank_lsb);
    if (cl->program  >= 0) pfx_send(&tr->pfx, (uint8_t)(0xC0 | ch), (uint8_t)cl->program, 0);
}

/* LOAD-BEARING SPACING: the blank-line layout around these cold-path includes
 * is part of the phase-2 re-runnable gate — the split is proven correct by the
 * preprocessed TU being byte-identical pre/post split (`clang -E -P` per
 * dsp/CLAUDE.md). Adding/removing a blank line here (e.g. between the bake and
 * convert includes, or before the reset_all_loop_cycles decl) shifts that output
 * and silently breaks the gate. Do NOT "tidy" the spacing. */
#include "seq8_bake.c"
#include "seq8_bake_post.c"
#include "seq8_print_live.c"
#include "seq8_convert.c"
#include "seq8_param_auto.c"
#include "seq8_bake_region.c"
#include "seq8_bake_auto.c"
#include "seq8_resample.c"
#include "seq8_merge_audio.c"
#include "seq8_audio_rec.c"
#include "seq8_song.c"
#include "seq8_unroll.c"
#include "seq8_flatten.c"
#include "seq8_record.c"
#include "seq8_remote.c"
static void reset_all_loop_cycles(seq8_instance_t *inst);

#include "seq8_set_param.c"

/* ------------------------------------------------------------------ */
/* get_param helpers                                                    */
/* ------------------------------------------------------------------ */

static int pfx_get(seq8_track_t *tr, const char *key, char *out, int out_len) {
    play_fx_t *fx = &tr->pfx;

    if (!strcmp(key, "channel"))
        return snprintf(out, out_len, "%d", (int)tr->channel + 1);

    if (!strcmp(key, "slot"))
        return snprintf(out, out_len, "%d", (int)fx->slot);

    if (!strcmp(key, "route"))
        return snprintf(out, out_len, "%s",
                        fx->route == ROUTE_NONE     ? "none"     :
                        fx->route == ROUTE_EXTERNAL ? "external" :
                        fx->route == ROUTE_MOVE     ? "move"     : "schwung");

    /* 0 = plays its own instrument; 1..NUM_TRACKS = plays that track's. */
    if (!strcmp(key, "midi_to"))
        return snprintf(out, out_len, "%d", (int)fx->midi_to);
    /* 1 = this Move / MIDI track plays through its own slot's MIDI FX. */
    if (!strcmp(key, "fxpost"))
        return snprintf(out, out_len, "%d", (int)tr->fx_post);
    /* "sent back captured": note-ons into the POST module, out of it, and
     * captured by a merge / print on this track (post_raw_t counters). */
    if (!strcmp(key, "post_diag"))
        return snprintf(out, out_len, "%u %u %u", (unsigned)tr->post.n_sent,
                        (unsigned)tr->post.n_back, (unsigned)tr->post.n_captured);
    /* 1 = the track's MIDI FX module is PRE (what is played goes through it). */
    if (!strcmp(key, "fxpre"))
        return snprintf(out, out_len, "%d", (int)tr->fx_pre);

    if (!strcmp(key, "track_looper"))
        return snprintf(out, out_len, "%d", (int)fx->looper_on);
    /* 1 = Audio mute mode (mute_is_audio) */
    if (!strcmp(key, "mute_mode"))
        return g_inst && tr >= g_inst->tracks && tr < g_inst->tracks + NUM_TRACKS
             ? snprintf(out, out_len, "%d", (int)g_inst->mute_audio[tr - g_inst->tracks]) : -1;
    /* The track's own groove amounts: -1 = follows the global one. */
    if (!strcmp(key, "groove_amt"))      return snprintf(out, out_len, "%d", (int)fx->g_amt);
    if (!strcmp(key, "groove_timing"))   return snprintf(out, out_len, "%d", (int)fx->g_timing);
    if (!strcmp(key, "groove_velocity")) return snprintf(out, out_len, "%d", (int)fx->g_velocity);
    if (!strcmp(key, "groove_random"))   return snprintf(out, out_len, "%d", (int)fx->g_random);
    /* all four in one read: "amt timing velocity random" */
    if (!strcmp(key, "groove_ovr"))
        return snprintf(out, out_len, "%d %d %d %d", (int)fx->g_amt, (int)fx->g_timing,
                        (int)fx->g_velocity, (int)fx->g_random);
    /* the old switch: off = the track's own amount is 0 */
    if (!strcmp(key, "groove_on"))
        return snprintf(out, out_len, "%d", fx->g_amt == 0 ? 0 : 1);

    /* Batch read: per-clip pfx params. Fields 0-16: NOTE FX K0-K4, HARMZ K0-K3,
     * MIDI DLY K0-K7 (legacy 17). Fields 17-23: SEQ ARP K1-K7 (style/rate/
     * octaves/gate/steps_mode/retrigger/sync). Fields 24-31: SEQ ARP step_vel[0..7]. */
    if (!strcmp(key, "pfx_snapshot"))
        return snprintf(out, out_len,
            "%d %d %d %d %d %d %d %d %d %d %d %d %d %d %d %d %d %d %d %d %d %d %d %d "
            "%d %d %d %d %d %d %d %d %d %d %d",
            fx->octave_shift, fx->note_offset, fx->gate_time, fx->velocity_offset, fx->quantize,
            fx->octaver, fx->harmonize_1, fx->harmonize_2, fx->harmonize_3,
            fx->delay_time_idx, fx->delay_level, fx->repeat_times,
            fx->fb_velocity, fx->fb_note, fx->fb_gate_time, fx->fb_clock, fx->fb_note_random,
            (int)fx->arp.style, (int)fx->arp.rate_idx,
            (int)fx->arp.octaves, (int)fx->arp.gate_pct,
            (int)fx->arp.steps_mode, (int)fx->arp.retrigger, (int)fx->seq_arp_sync,
            (int)fx->arp.step_vel[0], (int)fx->arp.step_vel[1], (int)fx->arp.step_vel[2],
            (int)fx->arp.step_vel[3], (int)fx->arp.step_vel[4], (int)fx->arp.step_vel[5],
            (int)fx->arp.step_vel[6], (int)fx->arp.step_vel[7],
            fx->note_random, fx->note_random_mode, fx->fb_note_random_mode);

    if (!strcmp(key, "noteFX_octave"))    return snprintf(out, out_len, "%d", fx->octave_shift);
    if (!strcmp(key, "noteFX_offset"))    return snprintf(out, out_len, "%d", fx->note_offset);
    if (!strcmp(key, "noteFX_random"))      return snprintf(out, out_len, "%d", fx->note_random);
    if (!strcmp(key, "noteFX_random_mode")) return snprintf(out, out_len, "%d", fx->note_random_mode);
    /* Len mode lives only on clip_pfx_params (no play_fx_t mirror); read directly. */
    if (!strcmp(key, "noteFX_length_mode"))
        return snprintf(out, out_len, "%d",
                        (int)tr->clips[tr->active_clip].pfx_params.note_length_mode);
    if (!strcmp(key, "noteFX_gate"))      return snprintf(out, out_len, "%d", fx->gate_time);
    if (!strcmp(key, "noteFX_velocity"))  return snprintf(out, out_len, "%d", fx->velocity_offset);
    if (!strcmp(key, "quantize"))         return snprintf(out, out_len, "%d", fx->quantize);

    if (!strcmp(key, "harm_octaver"))     return snprintf(out, out_len, "%d", fx->octaver);
    if (!strcmp(key, "harm_interval1"))   return snprintf(out, out_len, "%d", fx->harmonize_1);
    if (!strcmp(key, "harm_interval2"))   return snprintf(out, out_len, "%d", fx->harmonize_2);
    if (!strcmp(key, "harm_interval3"))   return snprintf(out, out_len, "%d", fx->harmonize_3);

    if (!strcmp(key, "delay_time"))         return snprintf(out, out_len, "%d", fx->delay_time_idx);
    if (!strcmp(key, "delay_level"))        return snprintf(out, out_len, "%d", fx->delay_level);
    if (!strcmp(key, "delay_repeats"))      return snprintf(out, out_len, "%d", fx->repeat_times);
    if (!strcmp(key, "delay_vel_fb"))       return snprintf(out, out_len, "%d", fx->fb_velocity);
    if (!strcmp(key, "delay_pitch_fb"))     return snprintf(out, out_len, "%d", fx->fb_note);
    if (!strcmp(key, "delay_pitch_random"))      return snprintf(out, out_len, "%d", fx->fb_note_random);
    if (!strcmp(key, "delay_pitch_random_mode")) return snprintf(out, out_len, "%d", fx->fb_note_random_mode);
    if (!strcmp(key, "delay_gate_fb"))      return snprintf(out, out_len, "%d", fx->fb_gate_time);
    if (!strcmp(key, "delay_clock_fb"))     return snprintf(out, out_len, "%d", fx->fb_clock);
    if (!strcmp(key, "delay_retrig"))       return snprintf(out, out_len, "%d", fx->delay_retrig);

    /* TRACK ARP — per-track params read individually by readBankParams(t, 6) */
    if (!strcmp(key, "tarp_on"))         return snprintf(out, out_len, "%d", (int)tr->tarp_on);
    if (!strcmp(key, "tarp_style"))      return snprintf(out, out_len, "%d", (int)tr->tarp.style);
    if (!strcmp(key, "tarp_rate"))       return snprintf(out, out_len, "%d", (int)tr->tarp.rate_idx);
    if (!strcmp(key, "tarp_octaves"))    return snprintf(out, out_len, "%d", (int)tr->tarp.octaves);
    if (!strcmp(key, "tarp_gate"))       return snprintf(out, out_len, "%d", (int)tr->tarp.gate_pct);
    if (!strcmp(key, "tarp_steps_mode")) return snprintf(out, out_len, "%d", (int)tr->tarp.steps_mode);
    if (!strcmp(key, "tarp_latch"))         return snprintf(out, out_len, "%d", (int)tr->tarp_latch);
    if (!strcmp(key, "tarp_sync"))          return snprintf(out, out_len, "%d", (int)tr->tarp_sync);
    if (!strcmp(key, "tarp_retrigger"))     return snprintf(out, out_len, "%d", (int)tr->tarp.retrigger);
    if (!strcmp(key, "track_vel_override")) return snprintf(out, out_len, "%d", (int)tr->track_vel_override);
    /* Batch read: TRACK ARP step_vel[0..7] */
    if (!strcmp(key, "tarp_sv"))
        return snprintf(out, out_len, "%d %d %d %d %d %d %d %d",
            (int)tr->tarp.step_vel[0], (int)tr->tarp.step_vel[1],
            (int)tr->tarp.step_vel[2], (int)tr->tarp.step_vel[3],
            (int)tr->tarp.step_vel[4], (int)tr->tarp.step_vel[5],
            (int)tr->tarp.step_vel[6], (int)tr->tarp.step_vel[7]);
    /* Batch read: TRACK ARP step_int[0..7] (scale-degree offsets) */
    if (!strcmp(key, "tarp_si"))
        return snprintf(out, out_len, "%d %d %d %d %d %d %d %d",
            (int)tr->tarp.step_int[0], (int)tr->tarp.step_int[1],
            (int)tr->tarp.step_int[2], (int)tr->tarp.step_int[3],
            (int)tr->tarp.step_int[4], (int)tr->tarp.step_int[5],
            (int)tr->tarp.step_int[6], (int)tr->tarp.step_int[7]);
    /* Single read: TRACK ARP step_loop_len (1..8) */
    if (!strcmp(key, "tarp_sll"))
        return snprintf(out, out_len, "%d", (int)tr->tarp.step_loop_len);

    /* Rpt1 last-selected rate (single per-track) */
    if (!strcmp(key, "drrt"))
        return snprintf(out, out_len, "%d", (int)tr->drum_repeat_rate_idx);

    /* Batch read: Rpt2 per-lane rate idx[0..31] — JS init pulls this once
     * after state_load so S.drumRepeat2RatePerLane matches persisted DSP
     * state for LED highlight + onscreen rate display. */
    if (!strcmp(key, "drum_r2rt")) {
        int wpos = 0, l;
        for (l = 0; l < DRUM_LANES; l++) {
            int w = snprintf(out + wpos, out_len - wpos, l ? " %d" : "%d",
                             (int)tr->drum_repeat2_rate_idx[l]);
            if (w < 0 || wpos + w >= out_len) break;
            wpos += w;
        }
        return wpos;
    }

    return -1;
}

/* ------------------------------------------------------------------ */
/* Remote-UI snapshot: a FLAT JSON object of string values for the      */
/* browser piano roll. It MUST be flat-with-string-values because the   */
/* schwung-manager explodes get_param("state") into top-level keys and  */
/* drops any array/object/null field (remote_ui.go fetchAllParams) — so  */
/* structured data is packed into delimited strings, not nested JSON.    */
/* Selected-clip-scoped to stay well under 64KB. Native ints only.       */
/* Read-only + side-effect free (does NOT touch state_dirty; davebox     */
/* persistence uses the separate state_full path).                       */
/*                                                                       */
/* Field schema (each value is a string; the browser parses on ':' / ';'):*/
/*   rui_rev   = "<rev>"                                                  */
/*   rui_play  = "on:tick:bpm"                                           */
/*   rui_sel   = "track:clip:lane"   (lane=-1 melodic)                   */
/*   rui_clip  = "len:tps:loop_start:dir"   (selected clip)             */
/*   rui_glob  = "key:scale:swing_amt:swing_res:launch_quant:scale_aware:  */
/*                groove_kind:groove_amt"                                 */
/*   rui_scale = 12 pitch-class in-scale bits (pc0..11 absolute)          */
/*   rui_index = per-track "pm:ac:qc:pl:<16 has-bits>", joined by ';'     */
/*   rui_notes = "tick:pitch:vel:gate;" list for the selected clip       */
/* ------------------------------------------------------------------ */
/* Emit sparse per-step trig conditions for one clip: "s:iter:rand:ratch:nudge;"
 * for each step (within the loop length) that has any non-default value. nudge =
 * the step's primary-note within-step tick offset. Returns the new cursor. */
static int rui_emit_steps(char *out, int n, int out_len, int lim, int *trunc, const clip_t *cl) {
    #define APP2(...) do { if (n < out_len) n += snprintf(out + n, out_len - n, __VA_ARGS__); } while (0)
    /* every step the clip plays, a grown clip's past 256 too: up to its
     * loop's end, never past its storage */
    int L = (int)cl->loop_start + (int)cl->length; if (L > (int)cl->cap) L = (int)cl->cap;
    for (int s = 0; s < L; s++) {
        if (n >= lim) { *trunc = 1; break; }   /* the snapshot's budget (RUI_TAIL_RESERVE) */
        int it = cl->step_iter[s], rd = cl->step_random[s], rt = cl->step_ratchet[s];
        int nudge = (cl->step_note_count[s] > 0) ? (int)cl->note_tick_offset[s][0] : 0;
        if (it || rd || rt || nudge) APP2("%d:%d:%d:%d:%d;", s, it, rd, rt, nudge);
    }
    #undef APP2
    return n;
}

/* Track-level playhead tick for the remote UI (rui_poll digest + rui_play).
 * Melodic tracks refresh tr->current_clip_tick every render tick, but the DRUM
 * advance branch only steps the per-lane clocks and never writes it — so for a
 * drum track that field is frozen at a stale melodic value, and the browser
 * (which interpolates from the last anchor, then re-anchors on every push)
 * visibly snaps back to the same spot ~10×/s. Derive the drum tick from the
 * DISPLAYED lane's own clock instead (rui_sel_lane when set, else lane 0 —
 * matching the snapshot's lane-0 grid reference), audible-mapped like the
 * melodic path so playback direction is honored. Read-side only: render-state
 * consumers of current_clip_tick (recording snapshots etc.) are untouched. */
static uint32_t rui_playhead_tick(seq8_instance_t *inst) {
    int t = inst->rui_sel_track; if (t < 0 || t >= NUM_TRACKS) t = 0;
    seq8_track_t *tr = &inst->tracks[t];
    if (tr->pad_mode == PAD_MODE_DRUM && tr->drum_clips[tr->active_clip]) {
        int l = (inst->rui_sel_lane >= 0 && inst->rui_sel_lane < DRUM_LANES)
                ? (int)inst->rui_sel_lane : 0;
        const clip_t *dlc = &dl_r(tr->drum_clips[tr->active_clip], l)->clip;
        return playback_audible_cct(dlc, tr->drum_current_step[l],
                                    tr->drum_tick_in_step[l]);
    }
    return tr->current_clip_tick;
}

static int seq8_remote_snapshot(seq8_instance_t *inst, char *out, int out_len) {
    if (!inst || !out || out_len <= 0) return -1;
    int t = inst->rui_sel_track; if (t < 0 || t >= NUM_TRACKS) t = 0;
    int c = inst->rui_sel_clip;  if (!clip_idx_ok(c))  c = 0;
    seq8_track_t *tr = &inst->tracks[t];
    int drum = (tr->pad_mode == PAD_MODE_DRUM);
    /* The drum clip shown is the SELECTED one, as a melodic clip is: its lanes
     * are edited by tN_cC_lL_*, whatever the track plays. */
    drum_clip_t *dclip = drum ? tr->drum_clips[c] : NULL;
    /* grid-reference clip: drum -> its lane 0; melodic -> the clip itself */
    const clip_t *gcl = dclip ? &dl_r(dclip, 0)->clip : &tr->clips[c];

    int n = 0;  /* cursor; snprintf returns intended length, so guard each append */
    #define APP(...) do { if (n < out_len) n += snprintf(out + n, out_len - n, __VA_ARGS__); } while (0)

    /* Tail headroom (bytes). The variable-length fields (rui_dnotes, rui_notes)
     * can in a pathological session exceed the buffer (64 KB when this was
     * written; 128 KB since the #444 port); if they
     * truncate mid-token the closing quote+brace never get written, the JSON is
     * invalid, and the manager drops the whole snapshot silently — bricking the
     * remote editor for that clip until it is thinned on-device. Every unbounded
     * loop below stops once the cursor reaches out_len - RUI_TAIL_RESERVE, so the
     * remaining fixed field-wrappers and the closing "} always fit and the
     * snapshot is ALWAYS valid JSON (it degrades to fewer notes, never garbage). */
    const int RUI_TAIL_RESERVE = 96;
    int trunc = 0;  /* set when any reserve-guarded loop stops early on the budget */

    double bpm = (inst->tracks[0].pfx.cached_bpm > 0)
                 ? inst->tracks[0].pfx.cached_bpm : (double)BPM_DEFAULT;
    /* Browser-facing content rev (superset of rui_rev — see rui_content). */
    APP("{\"rui_rev\":\"%u\"", (unsigned)inst->rui_content_rev);
    /* 4th field = device-clock ms (free-running rendered-frame counter).
     * Playing: the browser time-bases playhead corrections on it so WiFi
     * delivery delay can't masquerade as playhead position error. Stopped: the
     * stop's ORDER key (rui_play_ms + 1, frozen while stopped, so the stopped
     * snapshot stays byte-stable); absent until the transport has ever run. */
    if (inst->playing)
        APP(",\"rui_play\":\"1:%u:%d:%llu\"",
            (unsigned)rui_playhead_tick(inst), (int)bpm,
            (unsigned long long)(inst->rui_frames * 1000ULL / 44100ULL));
    else if (inst->rui_play_ms)
        APP(",\"rui_play\":\"0:%u:%d:%llu\"",
            (unsigned)rui_playhead_tick(inst), (int)bpm,
            (unsigned long long)(inst->rui_play_ms + 1));
    else
        APP(",\"rui_play\":\"0:%u:%d\"",
            (unsigned)rui_playhead_tick(inst), (int)bpm);
    APP(",\"rui_sel\":\"%d:%d:%d\"", t, c, (int)inst->rui_sel_lane);
    /* ...:au_mode:au_chops — an Audio track's clip: its Mode (AU_MODE_*) and
     * how many chops it plays (the Even count, else the hand set); -1:0 on any
     * other track. Always written: the browser's per-key cache is sticky. */
    {
        int aum = -1, aun = 0;
        if (pad_mode_sampled(tr->pad_mode)) {
            const au_clip_t *ac = au_cl(inst, t, c);   /* a Slicer's: the slot */
            aum = ac->mode;
            aun = ac->even ? ac->even : ac->nslices;
        }
        APP(",\"rui_clip\":\"%d:%d:%d:%d:%d:%d\"",
            (int)gcl->length, (int)gcl->ticks_per_step, (int)gcl->loop_start,
            (int)gcl->playback_dir, aum, aun);
    }
    /* global params: key:scale:swing_amt:swing_res:launch_quant:scale_aware:
     * groove_kind:groove_amt (bpm in rui_play). New fields are appended. */
    APP(",\"rui_glob\":\"%d:%d:%d:%d:%d:%d:%d:%d\"",
        (int)inst->pad_key, (int)inst->pad_scale,
        groove_is_swing(&inst->groove) ? (int)inst->groove.amt : 0,
        (int)(inst->groove.kind == GROOVE_SWING_8),
        (int)inst->launch_quant, (int)inst->scale_aware,
        (int)inst->groove.kind, (int)inst->groove.amt);
    /* rui_scale: 12 pitch-class bits (pc 0..11 absolute, key applied) — which
     * notes are in the current key+scale, so the piano roll can shade rows. */
    APP(",\"rui_scale\":\"");
    {
        int sc = inst->pad_scale; if (sc < 0 || sc >= 14) sc = 0;
        int kk = ((int)inst->pad_key) % 12; if (kk < 0) kk += 12;
        int smask[12] = {0};
        for (int d = 0; d < SCALE_SIZES[sc]; d++)
            smask[(kk + SCALE_IVLS[sc][d]) % 12] = 1;
        for (int pc = 0; pc < 12; pc++) APP("%d", smask[pc]);
    }
    APP("\"");

    /* per-clip FX, MELODIC ONLY: 29 values in a fixed order the browser mirrors —
     * NOTE FX (8) | HARMZ (4) | MIDI DLY (10) | SEQ ARP (7). Edited via
     * tN_cC_pfx_set "key value".
     *
     * ⚠⚠ Drum lanes are NOT emitted here, and must not be. A drum lane's pfx is a
     * DIFFERENT, SMALLER struct: drum_pfx_params_t is 44 bytes and starts
     * gate_time/velocity_offset/quantize, while clip_pfx_params_t is 132 bytes and
     * starts octave_shift/note_offset/gate_time — and carries harmonize_1..3, the
     * seq_arp_* block and two 8-element arrays that the drum struct simply does not
     * have. This branch used to do
     *
     *     pf = &dl_r(dclip, inst->rui_sel_lane)->pfx_params;   // drum_pfx_params_t*
     *
     * through a clip_pfx_params_t*, which the compiler warned about (incompatible
     * pointer types) and which read 88 bytes PAST the end of the 44-byte struct
     * while mislabelling every field it did reach — pf->octave_shift was really the
     * lane's gate_time. The browser then displayed those values against melodic
     * descriptors and could write them back via tN_lL_pfx_set, so the corruption
     * was round-trippable.
     *
     * An empty rui_pfx is already an expected state on the browser side (it also
     * happens for a melodic clip with nothing selected), so drum tracks simply get
     * "". A real per-lane drum FX panel needs its OWN key with the drum field order
     * — it cannot borrow this one. */
    const clip_pfx_params_t *pf = NULL;
    if (!drum) pf = &gcl->pfx_params;
    if (pf) {
        APP(",\"rui_pfx\":\"%d:%d:%d:%d:%d:%d:%d:%d:%d:%d:%d:%d:%d:%d:%d:%d:%d:%d:%d:%d:%d:%d:%d:%d:%d:%d:%d:%d:%d\"",
            pf->octave_shift, pf->note_offset, pf->gate_time, pf->velocity_offset, pf->quantize,
            pf->note_random, pf->note_random_mode, (int)pf->note_length_mode,
            pf->octaver, pf->harmonize_1, pf->harmonize_2, pf->harmonize_3,
            pf->delay_time_idx, pf->delay_level, pf->repeat_times, pf->fb_velocity, pf->fb_note,
            pf->fb_note_random, pf->fb_note_random_mode, pf->fb_gate_time, pf->fb_clock, pf->delay_retrig,
            pf->seq_arp_style, pf->seq_arp_rate, pf->seq_arp_octaves, pf->seq_arp_gate,
            pf->seq_arp_steps_mode, pf->seq_arp_retrigger, pf->seq_arp_sync);
    } else {
        APP(",\"rui_pfx\":\"\"");
    }
    /* rui_lane = selected drum lane's "len:tps:loop_start:dir" (per-lane settings) */
    if (drum && dclip && inst->rui_sel_lane >= 0 && inst->rui_sel_lane < DRUM_LANES) {
        const clip_t *lc = &dl_r(dclip, inst->rui_sel_lane)->clip;
        APP(",\"rui_lane\":\"%d:%d:%d:%d\"",
            (int)lc->length, (int)lc->ticks_per_step, (int)lc->loop_start, (int)lc->playback_dir);
    } else {
        APP(",\"rui_lane\":\"\"");
    }

    /* per-track index: "pm:ac:qc:pl:<16 has-bits>:route:chan:mute:solo:slot:follows", tracks joined by ';'
     * (pm=pad_mode, ac=active clip, qc=queued clip or -1, pl=clip playing,
     * route=0 Schwung/1 Move/2 External, chan=1-based MIDI channel,
     * mute/solo=0|1 live per-track state, follows=1 + the track a MIDI track plays, 0 none) — drives the session grid's
     * playing/queued indicators + routing labels + mute/solo in track headers. */
    APP(",\"rui_index\":\"");
    for (int ti = 0; ti < NUM_TRACKS; ti++) {
        seq8_track_t *trk = &inst->tracks[ti];
        APP("%s%d:%d:%d:%d:", ti ? ";" : "", (int)trk->pad_mode, (int)trk->active_clip,
            (int)trk->queued_clip, trk->clip_playing ? 1 : 0);
        for (int ci = 0; ci < NUM_CLIPS; ci++) {
            int has = 0;
            if (trk->pad_mode == PAD_MODE_DRUM) {
                /* drum: scan all lanes of the drum clip (NULL until first used) */
                drum_clip_t *dc = trk->drum_clips[ci];
                if (dc) {
                    for (int l = 0; l < DRUM_LANES && !has; l++) {
                        const clip_t *lc = &dl_r(dc, l)->clip;
                        clip_view_t hv; clip_view(lc, &hv);   /* one read (a grown lane may let go) */
                        uint16_t hn = __atomic_load_n(&lc->note_count, __ATOMIC_ACQUIRE);
                        if (hn > hv.ncap) hn = hv.ncap;
                        for (uint16_t k = 0; k < hn; k++)
                            if (hv.notes[k].active) { has = 1; break; }
                    }
                }
            } else if (trk->pad_mode == PAD_MODE_AUDIO) {
                /* an Audio clip IS its sample: no steps, so content is a sample
                 * name, as the device grid reads it (ui_pure clipHasContent) —
                 * counting notes showed every Audio clip empty in the browser */
                const au_clip_t *ac = au_cl(inst, ti, ci);
                has = ac && ac->name[0] ? 1 : 0;
            } else {
                clip_t *cc = &trk->clips[ci];
                for (uint16_t k = 0; k < cc->note_count; k++)
                    if (cc->notes[k].active) { has = 1; break; }
            }
            APP("%d", has);
        }
        APP(":%d:%d:%d:%d:%d:%d", (int)trk->pfx.route, (int)trk->channel + 1,
            (int)inst->mute[ti], (int)inst->solo[ti], (int)trk->pfx.slot, (int)trk->pfx.midi_to);
    }
    APP("\"");

    /* rui_cond: conductor state — "condTrk:clip:lock;resp0,oct0,when0;...;respN,octN,whenN"
     * Short form "-1:-1:0" when no conductor. Lets the remote badge responder
     * tracks and expose the per-track responder/oct/when editor. */
    APP(",\"rui_cond\":\"");
    {
        int ct = (int)inst->conductor_track;
        if (ct >= 0 && ct < NUM_TRACKS) {
            seq8_track_t *ctr = &inst->tracks[ct];
            int cc_idx = (int)ctr->active_clip;
            clip_t *ccl = &ctr->clips[cc_idx];
            APP("%d:%d:%d", ct, cc_idx, (int)ccl->cond_lock);
            for (int ti = 0; ti < NUM_TRACKS; ti++)
                APP(";%d,%d,%d", (int)ccl->cond_resp[ti], (int)ccl->cond_oct[ti], (int)ccl->cond_when[ti]);
        } else {
            APP("-1:-1:0");
        }
    }
    APP("\"");

    n = remote_snapshot(inst, out, n, out_len);      /* asks, answers and the song */

    if (dclip) {
        /* drum: 32 lanes "note,has,mute,solo" for the active drum clip */
        APP(",\"rui_dlanes\":\"");
        for (int l = 0; l < DRUM_LANES; l++) {
            const clip_t *lc = &dl_r(dclip, l)->clip;
            int has = 0;
            {
                clip_view_t hv; clip_view(lc, &hv);   /* one read (a grown lane may let go) */
                uint16_t hn = __atomic_load_n(&lc->note_count, __ATOMIC_ACQUIRE);
                if (hn > hv.ncap) hn = hv.ncap;
                for (uint16_t k = 0; k < hn; k++)
                    if (hv.notes[k].active) { has = 1; break; }
            }
            int mu = (tr->drum_lane_mute >> l) & 1, so = (tr->drum_lane_solo >> l) & 1;
            /* note,has,mute,solo,length,loop_start,tps — the loop fields let the remote
             * UI draw each lane's [ls, ls+len) window for a per-lane overview. */
            APP("%s%d,%d,%d,%d,%d,%d,%d", l ? ";" : "", (int)tr->drum_lane_note[l], has, mu, so,
                (int)lc->length, (int)lc->loop_start,
                (int)(lc->ticks_per_step ? lc->ticks_per_step : TICKS_PER_STEP));
        }
        APP("\"");
        /* per-lane hits: "L|tick:vel:gate,tick:vel:gate;L|..." (non-empty lanes) */
        APP(",\"rui_dnotes\":\"");
        int firstlane = 1;
        for (int l = 0; l < DRUM_LANES; l++) {
            if (n >= out_len - RUI_TAIL_RESERVE) { trunc = 1; break; }   /* keep JSON closable */
            const clip_t *lc = &dl_r(dclip, l)->clip;
            clip_view_t lv;                  /* one read: a grown lane may let its block go meanwhile */
            clip_view(lc, &lv);
            uint16_t lnc = __atomic_load_n(&lc->note_count, __ATOMIC_ACQUIRE);
            if (lnc > lv.ncap) lnc = lv.ncap;
            int wrote = 0;
            for (uint16_t k = 0; k < lnc; k++) {
                const note_t *nt = &lv.notes[k];
                if (!nt->active) continue;
                if (n >= out_len - RUI_TAIL_RESERVE) { trunc = 1; break; }
                if (!wrote) { APP("%s%d|%u:%d:%d", firstlane ? "" : ";", l,
                                  (unsigned)nt->tick, (int)nt->vel, (int)nt->gate);
                              firstlane = 0; wrote = 1; }
                else APP(",%u:%d:%d", (unsigned)nt->tick, (int)nt->vel, (int)nt->gate);
            }
        }
        APP("\"");
        APP(",\"rui_notes\":\"\"");
    } else {
        /* melodic: selected clip notes */
        APP(",\"rui_notes\":\"");
        clip_view_t gv;                      /* one read, as the save worker's */
        clip_view(gcl, &gv);
        uint16_t gnc = __atomic_load_n(&gcl->note_count, __ATOMIC_ACQUIRE);
        if (gnc > gv.ncap) gnc = gv.ncap;
        for (uint16_t k = 0; k < gnc; k++) {
            const note_t *nt = &gv.notes[k];
            if (!nt->active) continue;
            if (n >= out_len - RUI_TAIL_RESERVE) { trunc = 1; break; }
            APP("%u:%d:%d:%d;", (unsigned)nt->tick, (int)nt->pitch, (int)nt->vel, (int)nt->gate);
        }
        APP("\"");
    }

    /* per-step trig conditions (sparse "s:iter:rand:ratch:nudge;") for the step
     * strip. rui_steps = selected MELODIC clip; rui_dsteps = selected drum LANE
     * (drum step params are per-lane). Both always present (one empty per mode).
     * After the notes: a grown clip's can be long, and like them it stops on
     * the budget guard (trunc), so the snapshot always closes. */
    APP(",\"rui_steps\":\"");
    if (!drum) n = rui_emit_steps(out, n, out_len, out_len - RUI_TAIL_RESERVE, &trunc, gcl);
    APP("\"");
    APP(",\"rui_dsteps\":\"");
    if (drum && dclip && inst->rui_sel_lane >= 0 && inst->rui_sel_lane < DRUM_LANES)
        n = rui_emit_steps(out, n, out_len, out_len - RUI_TAIL_RESERVE, &trunc, &dl_r(dclip, inst->rui_sel_lane)->clip);
    APP("\"");

    /* Truncation indicator: 1 if ANY variable-length loop (rui_dnotes /
     * rui_notes / the step digests) stopped early on its budget guard, so the browser can
     * badge "some notes hidden". Emitted UNCONDITIONALLY (0 when clean): the
     * browser merges snapshot fields into a sticky per-key cache, so an
     * absent-when-clean key would leave a stale 1 behind after the clip is
     * thinned. ~15 B — fits inside RUI_TAIL_RESERVE (96), and it sits before
     * the closing brace, after the last guarded loop, so it can never itself
     * be starved. */
    APP(",\"rui_trunc\":%d", trunc);

    APP("}");
    #undef APP
    if (n >= out_len) n = out_len - 1;
    out[n] = '\0';
    return n;
}

/* The window a lane plays in, for the export: the clip's loop (a drum clip's
 * drum clock) or the lane's own Loop/Rate window. 0 when there is no owning
 * track to take it from. */
static int pa_export_window(const seq8_track_t *tr, const pa_entry_t *e,
                            uint32_t *ws, uint32_t *wl, uint32_t *step_ticks) {
    if (!tr || !clip_idx_ok(e->clip)) return 0;   /* a song row's clip too */
    uint32_t clip_start, clip_ticks;
    if (tr->pad_mode == PAD_MODE_DRUM && tr->drum_clips[e->clip]) {
        pa_drum_window(tr, e->clip, &clip_start, &clip_ticks, step_ticks);
    } else {
        const clip_t *pcl = &tr->clips[e->clip];
        *step_ticks = pcl->ticks_per_step ? pcl->ticks_per_step : (uint32_t)TICKS_PER_STEP;
        clip_start = (uint32_t)pcl->loop_start * *step_ticks;
        clip_ticks = (uint32_t)pcl->length * *step_ticks;
    }
    pa_lane_window(tr, e, clip_start, clip_ticks, ws, wl);
    *step_ticks = pa_lane_step(tr, e, *step_ticks);   /* a drum lane's own step */
    return 1;
}

/* The lane's CLOCK against the export's timeline, so the UI can lay the lane's
 * cycle end to end across the exported clip (a 13-step drum cycle under a
 * 4-bar clip, a melodic lane with its own Loop: exported once, Live held the
 * last value for the rest). Both renders start at the clip's (a drum lane's)
 * loop start, so export tick 0 is: a drum cycle's own start (it runs on the
 * master clock from 0), else the lane tick playback computes at the clip's
 * first tick. `p0` = that lane tick; the lane then advances mul/div lane ticks
 * per export tick, wrapping inside [ws, ws + wl). */
static int pa_export_clock(const seq8_track_t *tr, const pa_entry_t *e,
                           uint32_t *ws, uint32_t *wl, uint32_t *p0, uint32_t *mul, uint32_t *div) {
    uint32_t st;
    if (!pa_export_window(tr, e, ws, wl, &st) || !*wl) return 0;
    *mul = *div = 1;
    if (e->resolution) pa_rate(e->resolution, mul, div);
    if (pa_lane_cycled(tr, e)) { *p0 = e->loop_off; return 1; }
    uint32_t cs = 0, ct_len = 0;
    if (tr->pad_mode == PAD_MODE_DRUM && tr->drum_clips[e->clip]) {
        pa_drum_window(tr, e->clip, &cs, &ct_len, &st);
    } else {
        const clip_t *pcl = &tr->clips[e->clip];
        const uint32_t t = pcl->ticks_per_step ? pcl->ticks_per_step : (uint32_t)TICKS_PER_STEP;
        cs = (uint32_t)pcl->loop_start * t; ct_len = (uint32_t)pcl->length * t;
    }
    *p0 = pa_entry_tick(e, cs, ct_len, 0);
    return 1;
}

/* pa_export_points: the exact breakpoint sequence pa_export writes for one
 * lane (its own scale already applied) — factored out of pa_export so it is
 * white-box testable without the device-only EXPORT_PA_PATH file write.
 *
 * A lane is an envelope of points Live can draw almost as it is: Live joins
 * breakpoints with straight lines (the glide) and two breakpoints on one time
 * are a jump (paBreakpoints offsets the first of a pair a hair earlier). What
 * Live does NOT do is wrap: before its first breakpoint it holds the first
 * value, after its last the last. So:
 *   - a LEAD point at the window start carrying what plays there, when the
 *     lane's first point is later (its start point was deleted);
 *   - a TRAIL point at the window end carrying what plays just before the loop
 *     comes round (Wrap: Carry glides into the next pass's start; Reset holds
 *     the last value), so a tiled export joins pass to pass as dAVEBOx plays;
 *   - a STEPPED target (a choice or a switch) holds each value until the next
 *     point, so the held value is written again at the next point's tick —
 *     a jump pair Live will not slide across.
 * Only the points INSIDE the window play (and paTile drops the rest); no window,
 * or none inside it: every point.
 *
 * `tr` is the lane's owning track (or NULL, e.g. an orphaned entry after a
 * track was cleared) — with no track the lane's window is unknown and the
 * lead/trail are skipped. Returns the point count written into `pts` (capped
 * at `cap`). */
static int pa_export_points(const seq8_track_t *tr, const pa_entry_t *e, int stepped,
                            pa_point_t *pts, int cap) {
    int n = 0;
    uint32_t ws = 0, wl = 0, step_ticks = TICKS_PER_STEP;
    const int have_window = pa_export_window(tr, e, &ws, &wl, &step_ticks) && wl;
    int lo = 0, hi = (int)e->count - 1;
    if (have_window && e->count) {
        const int fi = pa_lower_bound(e, ws), li = pa_lower_bound(e, ws + wl) - 1;
        if (fi < (int)e->count && li >= fi) { lo = fi; hi = li; }
    }
    uint16_t v;
    if (have_window && e->count && e->points[lo].tick > ws && n < cap
        && pa_eval_from(e, ws, ws, wl, stepped, &v)) {
        pts[n].tick = ws;
        pts[n].val  = pa_scaled(e, v);
        n++;
    }
    for (int k = lo; k <= hi && k < (int)e->pcap && n < cap; k++) {
        const uint16_t sv = pa_scaled(e, e->points[k].val);
        if (stepped && n > 0 && pts[n - 1].tick < e->points[k].tick && pts[n - 1].val != sv) {
            pts[n].tick = e->points[k].tick;
            pts[n].val  = pts[n - 1].val;
            if (++n >= cap) break;
        }
        pts[n].tick = e->points[k].tick;
        pts[n].val  = sv;
        n++;
    }
    if (have_window && n > 0 && n < cap) {
        const uint32_t we = ws + wl;
        if (we <= PA_TICK_MAX && pts[n - 1].tick < we && pa_eval_before(e, ws, ws, wl, stepped, &v)) {
            pts[n].tick = we;
            pts[n].val  = pa_scaled(e, v);
            n++;
        }
    }
    return n;
}

/* ------------------------------------------------------------------ */
/* get_param                                                            */
/* ------------------------------------------------------------------ */

static int get_param(void *instance, const char *key, char *out, int out_len) {
    seq8_instance_t *inst = (seq8_instance_t *)instance;
    if (!key || !out || out_len <= 0) return -1;

    /* au_used: every sample a clip or a Slicer holds — and every one an undo
     * or redo step would bring back — one name per line (Purge). */
    if (!strcmp(key, "au_used")) {
        int t, c, i, n = 0;
        const char *nm;
        out[0] = '\0';
#define AU_USED_ADD(x) do { nm = (x); if (nm[0] && n + (int)strlen(nm) + 2 < out_len) \
                                n += snprintf(out + n, (size_t)(out_len - n), "%s\n", nm); } while (0)
        for (t = 0; t < NUM_TRACKS; t++)
            FOR_AU_SLOTS(inst, c) AU_USED_ADD(au_slot(inst, t, c)->name);
        if (inst->undo_valid)
            for (i = 0; i < (int)inst->undo_clip_count; i++) if (inst->undo_au_on[i]) AU_USED_ADD(inst->undo_au[i].name);
        if (inst->redo_valid)
            for (i = 0; i < (int)inst->redo_clip_count; i++) if (inst->redo_au_on[i]) AU_USED_ADD(inst->redo_au[i].name);
        if (inst->undo_valid && inst->undo_slc_t >= 0) AU_USED_ADD(inst->undo_slc.name);
        if (inst->redo_valid && inst->redo_slc_t >= 0) AU_USED_ADD(inst->redo_slc.name);
#undef AU_USED_ADD
        return n;
    }
    /* tN_au_*: Audio (setparam/sp_track_audio.c). */
    if (key[0] == 't' && key[2] == '_' && key[3] == 'a' && key[4] == 'u' && key[5] == '_') {
        int r = au_get_param(inst, key, out, out_len);
        if (r >= 0) return r;
    }

    /* One-shot: Clock-Follow start fell back to the solo clock (Move never
     * started). JS polls this and pops a brief warning; reading clears it. */
    if (!strcmp(key, "clock_follow_fallback")) {
        int v = inst->solo_fallback_pending ? 1 : 0;
        inst->solo_fallback_pending = 0;
        return snprintf(out, out_len, "%d", v);
    }

    if (!strcmp(key, "state")) {
        /* Remote-UI snapshot for the browser piano roll. This is the key the
         * schwung-manager reads on subscribe (comp+":state"); davebox's own
         * persistence uses state_full, so claiming "state" here is free. */
        return seq8_remote_snapshot(inst, out, out_len);
    }

    if (!strcmp(key, "rui_rev")) {
        /* Cheap monotonic edit counter, bumped by rui_mark()/rui_touch() on every
         * remote content edit (note/lane/length/dir/pfx) — NOT on mere clip
         * selection. The on-device JS polls this each pollDSP cycle and, when it
         * changes, reads rui_dirty (below) to re-sync only the changed clips. */
        return snprintf(out, out_len, "%u", (unsigned)inst->rui_rev);
    }

    if (!strcmp(key, "rui_dirty")) {
        /* Read-and-clear targeted-resync digest. Meaningful only when rui_rev
         * changed (the JS gates on that). Emits a syncClipsTargeted infoStr:
         * "m t c ..." (all-melodic), "d t c ..." (all-drum), or "FULL" (scope
         * unknown / overflow / mixed drum+melodic → JS does a full re-sync).
         * Clearing the accumulator makes each edit re-sync exactly once; a rare
         * poll/edit race that reads it empty degrades to a safe full sync. */
        int len;
        if (inst->rui_dirty_full || inst->rui_dirty_n == 0) {
            len = snprintf(out, out_len, "FULL");
        } else {
            int drum = 0, mel = 0;
            for (uint8_t i = 0; i < inst->rui_dirty_n; i++) {
                int dt = inst->rui_dirty_t[i];
                if (dt >= 0 && dt < NUM_TRACKS &&
                    inst->tracks[dt].pad_mode == PAD_MODE_DRUM) drum++;
                else mel++;
            }
            if (drum && mel) {
                len = snprintf(out, out_len, "FULL");
            } else {
                int n = snprintf(out, out_len, "%c", drum ? 'd' : 'm');
                for (uint8_t i = 0; i < inst->rui_dirty_n && n > 0 && n < (int)out_len; i++)
                    n += snprintf(out + n, (size_t)((int)out_len - n), " %u %u",
                                  (unsigned)inst->rui_dirty_t[i],
                                  (unsigned)inst->rui_dirty_c[i]);
                len = n;
            }
        }
        inst->rui_dirty_full = 0;
        inst->rui_dirty_n    = 0;
        return len;
    }

    if (!strcmp(key, "rui_poll")) {
        /* Cheap poll digest "rev:on:tick:bpm" — same values as the snapshot's
         * rui_rev + rui_play, but with NO note/step serialization. The manager
         * reads this every browser poll and only does the full get_param("state")
         * read when rev changes (content edit); while playing it pushes just the
         * playhead. Keeps idle/playing polls off the heavy snapshot path. */
        double pbpm = (inst->tracks[0].pfx.cached_bpm > 0)
                      ? inst->tracks[0].pfx.cached_bpm : (double)BPM_DEFAULT;
        /* 5th field = device-clock ms while playing; see snapshot rui_play.
         * Never a ticking value when stopped, so the digest is byte-stable at
         * idle (the shim pushes on digest CHANGE — a always-ticking field
         * would push forever). */
        if (inst->playing)
            return snprintf(out, out_len, "%u:1:%u:%d:%llu",
                            (unsigned)inst->rui_content_rev,
                            (unsigned)rui_playhead_tick(inst), (int)pbpm,
                            (unsigned long long)(inst->rui_frames * 1000ULL / 44100ULL));
        /* Stopped: the stop's order key (see rui_play_ms) once the transport
         * has run — frozen while stopped, so the idle digest stays stable. */
        if (inst->rui_play_ms)
            return snprintf(out, out_len, "%u:0:%u:%d:%llu",
                            (unsigned)inst->rui_content_rev,
                            (unsigned)rui_playhead_tick(inst), (int)pbpm,
                            (unsigned long long)(inst->rui_play_ms + 1));
        return snprintf(out, out_len, "%u:0:%u:%d",
                        (unsigned)inst->rui_content_rev,
                        (unsigned)rui_playhead_tick(inst), (int)pbpm);
    }

    if (!strcmp(key, "module_id")) {
        /* Remote-UI discovery probe. davebox runs as an overtake tool (no chain
         * slot), so the schwung-manager can't find it via the per-slot
         * "synth_module" key. Instead it probes "overtake_dsp:module_id" on the
         * active overtake DSP; answering here opts davebox in to having its
         * web_ui.html served. Any overtake tool that ships a web_ui.html and
         * answers this key gets a remote UI — generic, no host C change.
         *
         * ⚠ This MUST be the build's own module id, because the manager uses it
         * as a DIRECTORY NAME: modules/<category>/<module_id>/web_ui.html. It
         * was hardcoded "davebox", so under SA — which installs as
         * `davebox-sound` — the manager looked in a directory that does not
         * exist and the remote UI simply never appeared. Same defect class as
         * EXPORT_MODULE_DIR in ui_export.mjs; the build now injects the id into
         * both halves, as it already did for SEQ8_STATE_PREFIX. */
        return snprintf(out, out_len, "%s", DAVEBOX_MODULE_ID);
    }

    /* state_chunk_<n>: the project state in transport-sized pieces.
     *
     * The whole blob cannot be handed over in one get_param — under SA the
     * value crosses the shadow parameter transport, whose buffer is 128 KB
     * since the #444 port (64 KB when this was written), and a full project of
     * notes alone approached that before automation is
     * counted. Truncating there is silent data loss (the reader parses with
     * strstr and a cut blob loads as a smaller project), so instead the caller
     * asks for chunk 0, 1, 2 … until it gets an empty one, and concatenates.
     *
     * Chunk 0 takes ONE snapshot and later chunks are served from it, so an
     * edit arriving mid-fetch cannot splice two versions of the project
     * together. The snapshot is made OFF this thread (state_chunk_prepare in
     * seq8_state.c), so chunk 0 can answer SEQ8_STATE_PENDING: ask again.
     * `state_chunk_0@<uuid>` names the project the caller will write the blob
     * to, and is refused if that is not the project this instance holds. */
    if (!strncmp(key, "state_chunk_", 12)) {
        int idx = 0;
        const char *d = key + 12;
        for (; *d >= '0' && *d <= '9'; d++) idx = idx * 10 + (*d - '0');
        if (out_len > 0) out[0] = '\0';
        if (!inst) return 0;

        if (idx == 0) {
            /* Same refusals as state_full: nothing loaded, or a state we must
             * not overwrite the file with. */
            if (!inst->state_dirty || inst->state_version_mismatch || inst->awaiting_select || inst->load_short) {
                inst->state_snap_len = 0;
                save_drop_finished(inst);
                save_unpark(inst);
                return 0;
            }
            if (*d == '@' && strcmp(d + 1, inst->state_uuid)) {
                inst->state_snap_len = 0;
                save_unpark(inst);
                return 0;
            }
            int r = state_chunk_prepare(inst);
            if (r == SAVE_CK_PENDING) return snprintf(out, out_len, "%s", SEQ8_STATE_PENDING);
            if (r != SAVE_CK_SERVE) return 0;
            /* NOT marked clean here: that happens when the LAST chunk is
             * served (below). Clearing at chunk 0 meant a fetch that failed
             * part-way lost the save until the next edit — the caller's retry
             * would find nothing dirty and get an empty chunk 0. */
        }

        uint32_t chunk = (uint32_t)(out_len > 0 ? out_len - 1 : 0);
        if (chunk > SEQ8_STATE_CHUNK_MAX) chunk = SEQ8_STATE_CHUNK_MAX;
        uint32_t off = (uint32_t)idx * chunk;
        if (!chunk || off >= inst->state_snap_len) return 0;   /* past the end: done */
        uint32_t n = inst->state_snap_len - off;
        if (n > chunk) n = chunk;
        memcpy(out, inst->state_buf + off, n);
        out[n] = '\0';
        /* The caller has now read to the end. Clean only if the flag is still
         * parked: an edit since the snapshot was asked for wrote 1, is not (or
         * may not be) in it, and so stays dirty and rides the next save. */
        if (off + n >= inst->state_snap_len && inst->state_dirty == SAVE_DIRTY_PARKED)
            inst->state_dirty = 0;
        return (int)n;
    }

    /* state_snap_len: the length of the snapshot chunk 0 produced, so a caller
     * can check it reassembled all of it rather than trusting the loop. */
    if (!strcmp(key, "state_snap_len"))
        return snprintf(out, out_len, "%u", inst ? inst->state_snap_len : 0u);

    if (!strcmp(key, "state_full")) {
        /* Only return a payload when state is dirty. Returning the cached
         * state_buf when clean made JS pollDSP unconditionally overwrite the
         * on-disk file with stale state — defeating Clear Session and the
         * deferred clear path. */
        /* awaiting_select: nothing is loaded, so a payload here would be an
         * empty instance that JS then writes over the boot project's file.
         * JS gates its own fetch on the same flag; this is the second belt. */
        if (!inst->state_dirty || inst->state_version_mismatch ||
                inst->awaiting_select || inst->load_short) {
            out[0] = '\0';
            return 0;
        }
        /* state_buf is the save worker's while it is preparing a blob: say
         * nothing rather than write over it. The state stays dirty. */
        if (save_worker_owns_buf(inst)) {
            out[0] = '\0';
            return 0;
        }
        save_drop_finished(inst);
        inst->state_snap_len = 0;
        FILE *_fp = fmemopen(inst->state_buf, SEQ8_STATE_MAX - 1, "w");
        if (_fp) {
            seq8_do_serialize(inst, _fp);
            long _pos = ftell(_fp);
            fclose(_fp);
            if (_pos >= 0 && _pos < (long)(SEQ8_STATE_MAX - 1)) {
                inst->state_buf[_pos] = '\0';
            } else {
                /* overflow — fall back to synchronous file write */
                seq8_ilog(inst, "state_full: overflow, falling back to file write");
                seq8_save_state(inst);
                inst->state_buf[0] = '\0';
            }
        }
        inst->state_dirty = 0;
        size_t _len = strlen(inst->state_buf);
        if (_len >= (size_t)out_len) {
            /* The blob does not fit the CALLER's buffer. Truncating here is
             * silent data loss: JS writes whatever it receives straight to the
             * project file, and readers parse with strstr, so a cut blob loads
             * as a smaller project with no error anywhere. Under SA,
             * host_module_get_param routes through shadow_get_param, whose
             * value field is SHADOW_PARAM_VALUE_LEN.
             * ⚠ That WAS 65536 against a state_buf of 131072, so the transport
             * was the binding limit and a project between those two sizes
             * serialized fine and arrived cut. The v1.3.0 port of upstream #444
             * raised the transport to 131072, so the two are now EQUAL and that
             * particular gap is closed. The check stays regardless: it is
             * written against the CALLER's out_len at runtime, never against
             * either constant, which is why it survived the constant changing
             * underneath it. Do not "simplify" it away on today's numbers.
             * Take the same escape the >state_buf overflow above takes: write
             * the file synchronously ourselves and hand JS an empty string,
             * which it treats as "nothing to save". */
            seq8_ilog(inst, "state_full: exceeds caller buffer, falling back to file write");
            seq8_save_state(inst);
            out[0] = '\0';
            return 0;
        }
        memcpy(out, inst->state_buf, _len);
        out[_len] = '\0';
        return (int)_len;
    }
    if (!strcmp(key, "state_dirty"))
        return snprintf(out, out_len, "%d", inst->state_dirty ? 1 : 0);   /* parked still reads dirty */
    /* save_refused: 1 while the project is too big for state_buf (the last
     * chunk-0 attempt was refused on size). Reading it changes nothing. */
    if (!strcmp(key, "save_why"))
        return snprintf(out, out_len, "%d", inst ? (int)__atomic_load_n(&inst->save_over_keys, __ATOMIC_RELAXED) : 0);
    if (!strcmp(key, "save_refused"))
        return snprintf(out, out_len, "%d", inst ? (int)inst->save_refused : 0);
    if (!strcmp(key, "pad_dispatch_muted"))
        return snprintf(out, out_len, "%d", inst ? (int)inst->pad_dispatch_muted : 0);
    if (!strcmp(key, "padmap_sig")) {
        /* A checksum of the active track's 32 pad tokens as the engine holds
         * them — a Chord-layout pad counts every note. JS computes the same
         * over the payload it last pushed (padmapSig in ui_drummodel.mjs) and
         * re-pushes on a mismatch: a lost push leaves the strum row stale. */
        uint32_t h = 0;
        int t = inst ? inst->active_track : 0;
        if (!inst || t >= NUM_TRACKS) return snprintf(out, out_len, "-1");
        for (int i = 0; i < 32; i++) {
            int n = inst->pad_chord_n[t][i];
            if (n < 1) h = (h * 31u + (uint32_t)inst->pad_note_map[t][i] + 1u) & 0x7fffffffu;
            else for (int k = 0; k < n; k++)
                h = (h * 31u + (uint32_t)inst->pad_chord[t][i][k] + 1u) & 0x7fffffffu;
            h = (h * 31u + 1000u) & 0x7fffffffu;
        }
        return snprintf(out, out_len, "%u", (unsigned)h);
    }
    if (!strcmp(key, "pad_note_map_0"))
        return snprintf(out, out_len, "%d", inst ? (int)inst->pad_note_map[inst->active_track][0] : 255);
    if (!strcmp(key, "last_restore"))
        return snprintf(out, out_len, "%s", inst->last_restore_info);
    /* "seq kept": scene bakes done, and the last one's Audio tracks whose
     * Conductor shift changed — not folded, still following (bit t) */
    if (!strcmp(key, "bake_au_kept"))
        return snprintf(out, out_len, "%u %d", (unsigned)inst->bake_seq, (int)inst->bake_au_kept);
    /* "<seq> <state>": the last bake sent — 1 done, 0 working, -1 refused
     * (memory), -2 busy (its clip kept changing) */
    /* "<seq> <state>": the last export render asked (export_render) — 0
     * working, 1 done, -1 no room, -2 busy (its clips kept changing) */
    if (!strcmp(key, "export_ready"))
        return snprintf(out, out_len, "%u %d", (unsigned)inst->ex_seq, (int)inst->ex_ans);
    if (!strcmp(key, "bake_ready")) {
        const int st = __atomic_load_n(&inst->bk_state, __ATOMIC_ACQUIRE);
        return snprintf(out, out_len, "%u %d", (unsigned)inst->bk_seq,
                        st < 0 ? st : (st == BK_ROOM || st == BK_COMPUTE) ? 0 : 1);
    }

    /* The lead, for measuring it: "active held full lead_ticks dl0..dl7"
     * (dlN: frames of sound still in track N's Audio delay line). */
    if (!strcmp(key, "lead_stat")) {
        int n = snprintf(out, out_len, "%d %u %u %u", lead_active(inst),
                         (unsigned)(inst->lead_head - inst->lead_tail), (unsigned)inst->lead_full,
                         (unsigned)lead_ticks(inst));
        for (int t = 0; t < NUM_TRACKS && n < out_len; t++)
            n += snprintf(out + n, (size_t)(out_len - n), " %u", (unsigned)inst->au_trk[t].dl_tail);
        return n;
    }
    if (!strcmp(key, "lead_off")) return snprintf(out, out_len, "%d", (int)inst->lead_off);

    if (!strcmp(key, "clock_follow_on"))
        return snprintf(out, out_len, "%d", inst ? (int)inst->clock_follow_on : 0);
    if (!strcmp(key, "clock_send_on"))
        return snprintf(out, out_len, "%d", inst ? (int)inst->clock_send_on : 0);
    /* Following-and-running indicator for the UI (EXT vs idle). */
    if (!strcmp(key, "clock_follow_running"))
        return snprintf(out, out_len, "%d",
                        (inst && inst->clock_follow_on && inst->ext_transport_running) ? 1 : 0);
    /* Bring-up confirm: incoming realtime counters. "f8 fa fb fc last run pend". */
    if (!strcmp(key, "clock_dbg"))
        return snprintf(out, out_len, "%u %u %u %u %02X %d %d",
                        inst ? inst->dbg_f8_count : 0,
                        inst ? (unsigned)inst->dbg_fa_count : 0,
                        inst ? (unsigned)inst->dbg_fb_count : 0,
                        inst ? (unsigned)inst->dbg_fc_count : 0,
                        inst ? (unsigned)inst->dbg_last_rt : 0,
                        (inst && inst->ext_transport_running) ? 1 : 0,
                        inst ? (int)inst->ext_tick_pending : 0);

    /* PRINT state, for the UI's progress and its finish (see print_track). */
    /* OFFLINE print: why the last one did not run or failed (0 = it ran). */
    if (!strcmp(key, "resample_err"))
        return snprintf(out, out_len, "%d", (int)inst->resample_err);
    /* why the take records in real time (RS_RT_*, 0 = offline or no take) */
    if (!strcmp(key, "resample_rt_why"))
        return snprintf(out, out_len, "%d", (int)inst->resample_rt_why);
    /* RS_*: the host's offline take reads its copy's (offline_take.c) */
    if (!strcmp(key, "resample_state"))
        return snprintf(out, out_len, "%d", (int)inst->resample_state);
    if (!strncmp(key, "resample_bars_t", 15)) {        /* resample_bars_tT_cC: one clip */
        const char *cp = strstr(key + 15, "_c");
        if (!cp) return -1;
        return snprintf(out, out_len, "%d", resample_clip_bars(inst, my_atoi(key + 15), my_atoi(cp + 2)));
    }
    if (!strncmp(key, "resample_span_t", 15)) {        /* resample_span_tT_cC: a region's own copy, "a b" song steps */
        const char *cp = strstr(key + 15, "_c");
        uint32_t a, b;
        if (!cp) return -1;
        resample_region_span(inst, my_atoi(key + 15), my_atoi(cp + 2), &a, &b);
        return snprintf(out, out_len, "%u %u", (unsigned)a, (unsigned)b);
    }
    if (!strncmp(key, "export_take_ticks_t", 19)) {  /* export_take_ticks_tT_cC_kK */
        const char *cp = strstr(key + 19, "_c"), *kp = cp ? strstr(cp + 2, "_k") : NULL;
        if (!cp || !kp) return -1;
        return snprintf(out, out_len, "%ld", export_take_ticks(inst, my_atoi(key + 19), my_atoi(cp + 2), my_atoi(kp + 2)));
    }
    if (!strncmp(key, "resample_bars_", 14))
        return snprintf(out, out_len, "%d", resample_scene_bars(inst, my_atoi(key + 14)));
    if (!strcmp(key, "print_err"))
        return snprintf(out, out_len, "%d", (int)inst->print_err);
    /* Live Merge: the tracks whose POST module the last placement took in. */
    if (!strcmp(key, "merge_post_mask"))
        return snprintf(out, out_len, "%d", (int)inst->merge_post_mask);
    /* Live Merge's audio: "phase stem_mask audio_mask row" (seq8_merge_audio.c). */
    if (!strcmp(key, "merge_audio"))
        return snprintf(out, out_len, "%d %d %d %d", (int)inst->merge_stem_phase,
                        (int)inst->merge_stem_mask, (int)inst->merge_audio_mask,
                        (int)inst->merge_audio_row);
    if (!strcmp(key, "print_state"))
        return snprintf(out, out_len, "%d", (int)inst->print_state);
    if (!strcmp(key, "playing"))
        return snprintf(out, out_len, "%d", inst ? (int)inst->playing : 0);
    if (!strcmp(key, "active_track"))
        return snprintf(out, out_len, "%d", inst ? (int)inst->active_track : 0);
    if (!strcmp(key, "key"))
        return snprintf(out, out_len, "%d", inst ? (int)inst->pad_key : 9);
    if (!strcmp(key, "scale"))
        return snprintf(out, out_len, "%d", inst ? (int)inst->pad_scale : 0);
    if (!strcmp(key, "conductor_track"))
        return snprintf(out, out_len, "%d", inst ? (int)inst->conductor_track : -1);
    if (!strcmp(key, "scale_aware"))
        return snprintf(out, out_len, "%d", inst ? (int)inst->scale_aware : 0);
    if (!strcmp(key, "inp_quant"))
        return snprintf(out, out_len, "%d", inst ? (int)inst->inp_quant : 0);
    if (!strcmp(key, "midi_in_channel"))
        return snprintf(out, out_len, "%d", inst ? (int)inst->midi_in_channel : 0);
    if (!strcmp(key, "metro_on"))
        return snprintf(out, out_len, "%d", inst ? (int)inst->metro_on : 1);
    if (!strcmp(key, "metro_vol"))
        return snprintf(out, out_len, "%d", inst ? (int)inst->metro_vol : 80);
    if (!strcmp(key, "metro_beat_count"))
        return snprintf(out, out_len, "%d", inst ? (int)inst->metro_beat_count : 0);
    if (!strcmp(key, "launch_quant"))
        return snprintf(out, out_len, "%d", inst ? (int)inst->launch_quant : 0);
    /* swing_amt / swing_res: the two swing grooves under their old names. */
    if (!strcmp(key, "swing_amt"))
        return snprintf(out, out_len, "%d",
                        (inst && groove_is_swing(&inst->groove)) ? (int)inst->groove.amt : 0);
    if (!strcmp(key, "swing_res"))
        return snprintf(out, out_len, "%d",
                        (inst && inst->groove.kind == GROOVE_SWING_8) ? 1 : 0);
    if (!strcmp(key, "groove_kind"))
        return snprintf(out, out_len, "%d", inst ? (int)inst->groove.kind : 0);
    if (!strcmp(key, "groove_name"))
        return snprintf(out, out_len, "%s", inst ? inst->groove.name : "");
    /* the loaded table, "base n o0 v0 ..." (empty when there is none) */
    if (!strcmp(key, "groove_table")) {
        if (!inst || !groove_has_table(&inst->groove) || out_len < 16) { if (out_len > 0) out[0] = '\0'; return 0; }
        return groove_table_print(&inst->groove, out, out_len);
    }
    if (!strcmp(key, "groove_amt"))
        return snprintf(out, out_len, "%d", inst ? (int)inst->groove.amt : 0);
    if (!strcmp(key, "groove_timing"))
        return snprintf(out, out_len, "%d", inst ? (int)inst->groove.timing : 0);
    if (!strcmp(key, "groove_quantize"))
        return snprintf(out, out_len, "%d", inst ? (int)inst->groove.quantize : 0);
    if (!strcmp(key, "groove_random"))
        return snprintf(out, out_len, "%d", inst ? (int)inst->groove.random : 0);
    if (!strcmp(key, "groove_velocity"))
        return snprintf(out, out_len, "%d", inst ? (int)inst->groove.velocity : 0);
    if (!strcmp(key, "version"))
        return snprintf(out, out_len, "6");
    /* Host capability: the remote-UI "state" snapshot is read-only and ALL
     * instance memory it can reach is never freed/realloc'd for the lifetime
     * of the instance (drum clips are monotonic — see drum_clips_free), so the
     * host may serialize it on a worker thread concurrently with render_block
     * AND set_param. Worst case is a torn/stale snapshot (self-corrected by
     * the next rev-gated pull), never a use-after-free. */
    if (!strcmp(key, "remote_snapshot_rt_safe"))
        return snprintf(out, out_len, "1");
    if (!strcmp(key, "instance_id"))
        return snprintf(out, out_len, "%u", inst ? inst->instance_nonce : 0);
    if (!strcmp(key, "state_version_mismatch"))
        return snprintf(out, out_len, "%d", inst ? (int)inst->state_version_mismatch : 0);

    /* SELECT-BEFORE-LOAD: 1 = no project is loaded, the user has yet to choose.
     * The DSP is the authority here (it decided at create_instance), so JS asks
     * rather than re-deriving from the marker file and risking a split brain. */
    if (!strcmp(key, "load_short"))       /* a load was cut short: saving is off */
        return snprintf(out, out_len, "%d", inst ? (int)inst->load_short : 0);
    if (!strcmp(key, "copy_ready"))      /* "<seq> <state>" of the copy asked ahead (copy_prep) */
        return inst ? snprintf(out, out_len, "%u %d", (unsigned)inst->cp.seq, inst->cp.busy ? inst->cp.state : 1) : -1;
    if (!strncmp(key, "copy_need_", 10))   /* copy_need_<op>_<cut>_<a>_<b>[_<c>_<d>]: 1 = ask ahead (copy_prep) */
        return inst ? snprintf(out, out_len, "%d", cp_need_key(inst, key + 10)) : -1;
    if (!strcmp(key, "load_short_t"))     /* the first track it cut short, or -1 */
        return snprintf(out, out_len, "%d", inst && inst->load_short ? (int)inst->load_short_t : -1);
    if (!strcmp(key, "awaiting_select"))
        return snprintf(out, out_len, "%d", inst ? (int)inst->awaiting_select : 0);
    /* ---- Per-parameter automation readback (Front 3) ----------------- */

    /* pa_store_full: a write was refused because the store is full. JS reads
     * this to tell the user, because the alternative — a recording that is
     * quietly not being kept — is the worst outcome available. Reading it
     * clears it. */
    if (!strcmp(key, "pa_store_full")) {
        int v = inst ? (int)inst->pa_store_full : 0;
        if (inst) inst->pa_store_full = 0;
        return snprintf(out, out_len, "%d", v);
    }

    /* pa_pending: the automation values JS must push, drained in one read.
     *
     * ONE global key, not one per track: a round-trip measured 2852 us on
     * device against a ~10.6 ms tick, so eight per-track reads would cost more
     * than two ticks before a single parameter moved.
     *
     * Format, one per line: "<target> <value>" with the value 14-bit
     * normalized — JS maps it to the parameter's wire units, since only JS has
     * the metadata that defines them. Draining is destructive: what is read
     * here is gone from the ring. */
    if (!strcmp(key, "pa_pending")) {
        int n = 0;
        if (out_len > 0) out[0] = '\0';
        if (!inst) return 0;
        pa_change_t ch;
        while (pa_ring_peek(inst, &ch)) {
            if (ch.target >= PA_MAX_TARGETS) { pa_ring_pop(inst); continue; }
            int w = snprintf(out + n, (size_t)(out_len - n), "%s %u\n",
                             inst->pa_targets[ch.target], (unsigned)ch.val);
            if (w < 0 || n + w >= out_len) {
                /* Out of room: leave it in the ring, IN PLACE, for the next
                 * poll. (Pushing it back would queue this older value behind
                 * the newer ones for the same target, and the reader keeps the
                 * last it sees.) Trimming the partial line keeps the reader's
                 * string honest. */
                out[n] = '\0';
                break;
            }
            n += w;
            pa_ring_pop(inst);
        }
        return n;
    }

    /* pa_ring_dropped: the staged-change ring overflowed, so some automation
     * value was retired before JS could push it. Visible rather than guessed
     * at; cleared on read. */
    /* pa_host_writes: chain parameters the engine has written itself since
     * create (pa_emit_chain) — 0 on a host without the extension. */
    if (!strcmp(key, "pa_host_writes"))
        return snprintf(out, out_len, "%u", inst ? (unsigned)inst->pa_host_write_total : 0u);
    /* pa_ring_any: 1 while a staged value is waiting for JS. On the poll's
     * cadence, so JS can stop draining every tick when the engine writes
     * everything itself and still notice the day it does not. */
    if (!strcmp(key, "pa_ring_any")) {
        int any = inst && (__atomic_load_n(&inst->pa_ring_head, __ATOMIC_ACQUIRE) !=
                           __atomic_load_n(&inst->pa_ring_tail, __ATOMIC_ACQUIRE));
        return snprintf(out, out_len, "%d", any);
    }
    /* pa_seq_vals: what each driving sequencer lane has its bank knob at now
     * — the engine applies those itself, so this is how the screen follows.
     * pa_seq_keys: the table it applies them from. */
    if (!strcmp(key, "pa_seq_vals")) {
        if (!inst) { if (out_len > 0) out[0] = '\0'; return 0; }
        return pa_seq_vals(inst, out, out_len);
    }
    if (!strcmp(key, "pa_seq_keys")) return pa_seq_keys(out, out_len);
    if (!strcmp(key, "pa_ring_dropped")) {
        int v = inst ? (int)inst->pa_ring_dropped : 0;
        if (inst) inst->pa_ring_dropped = 0;
        return snprintf(out, out_len, "%d", v);
    }

    /* pa_dirty: automation changed since the last auto-file write. JS polls it
     * and asks for a save, the same shape as state_dirty. */
    if (!strcmp(key, "pa_dirty"))
        return snprintf(out, out_len, "%d", inst ? (int)inst->pa_dirty : 0);

    /* pa_list: every automated (track, clip, target) with its flags and point
     * count — one round trip for the whole project, because a per-entry read
     * would cost an SPI frame each. Format, one entry per line:
     *   "<track> <clip> <flags> <count> <target> <loop_len> <resolution> <scale%>
     *    [<loop_off> <step_ticks>]"
     * (loop_len and the rate code appended 2026-09-03 for the AUTOMATION bank,
     * the scale percent 2026-09-05; a
     * target never contains a space, so a reader that stops at the target is
     * unaffected). */
    /* pa_owner <target>: the track that owns this target (has automation on
     * it in any clip), or -1. The UI asks before a track's first write to a
     * target; the store refuses anyway (pa_owner_conflict). */
    if (!strncmp(key, "pa_owner ", 9)) {
        int o = -1;
        if (inst) {
            const char *t = key + 9;
            for (int i = 0; i < PA_MAX_TARGETS && o < 0; i++)
                if (inst->pa_targets[i][0] && !strcmp(inst->pa_targets[i], t))
                    o = pa_owner_of(inst, i);
        }
        return snprintf(out, out_len, "%d", o);
    }

    /* pa_owner_conflict: a write was refused because another track owns the
     * target — that track's index + 1, or 0. Clears on read. */
    if (!strcmp(key, "pa_owner_conflict")) {
        int v = inst ? (int)inst->pa_owner_conflict : 0;
        if (inst) inst->pa_owner_conflict = 0;
        return snprintf(out, out_len, "%d", v);
    }

    /* pa_export: EVERY automation lane's POINTS, for the Ableton export.
     *
     * pa_list gives each lane's point COUNT but never the points, so the curves
     * were unreachable from JS entirely — the export could see that a parameter
     * was automated and not what it did. This is the read that fixes that.
     *
     * ⚠ It writes a FILE rather than answering into `out`, for the same reason
     * the note render does (EXPORT_RENDER_DIR): the get_param buffer is 16 KB
     * and the worst case here is 160 entries x 512 points, on the order of a
     * megabyte. `out` gets only the lane count, so a caller can tell "no
     * automation" from "the file is stale".
     *
     * ONE call for the whole project, matching pa_list's rationale: a round
     * trip measured 2852 us on device, so a per-lane read would cost more than
     * the export's whole note render.
     *
     * Format — one lane per line, points space-separated after a `|`:
     *   "<track> <clip> <target> <flags> <loop_len> <resolution> <scale%>|<tick>:<val> ..."
     * `val` has the lane's SCALE already applied (2026-09-05), as playback does.
     * `tick` is a CLIP TICK (96 per beat, as the note render uses) and `val` is
     * 14-bit normalized 0..PA_VAL_MAX for every target kind — JS maps it to
     * wire units, since only JS has the metadata that defines them. A target
     * never contains a space or a `|`. */
    if (!strcmp(key, "pa_export")) {
        int lanes = 0;
        if (out_len > 0) out[0] = '\0';
        if (!inst) return 0;
        FILE *pf = fopen(EXPORT_PA_PATH, "w");
        if (!pf) return snprintf(out, out_len, "-1");   /* JS treats <0 as "could not read" */
        pa_lock(inst);                      /* the latch may be writing */
        for (int i = 0; i < PA_MAX_ENTRIES; i++) {
            pa_entry_t *e = &inst->pa_entries[i];
            if (!e->used || !e->count) continue;
            const seq8_track_t *etr = (e->track < NUM_TRACKS) ? &inst->tracks[e->track] : 0;
            fprintf(pf, "%d %d %s %d %d %d %d",
                    (int)e->track, (int)e->clip, inst->pa_targets[e->target],
                    (int)e->flags, (int)e->loop_len, (int)e->resolution, pa_scale_pct(e));
            /* The lane's clock on the export timeline — "<ws> <wl> <p0> <mul>
             * <div>" (pa_export_clock) — so the UI tiles the cycle across the
             * clip. Absent when there is no window to tile in. */
            {
                uint32_t ws, wl, p0, mul, div;
                if (etr && pa_export_clock(etr, e, &ws, &wl, &p0, &mul, &div))
                    fprintf(pf, " %u %u %u %u %u", ws, wl, p0, mul, div);
            }
            fputc('|', pf);
            /* The SCALE is applied here, as it is at playback: what leaves in
             * the export is what the lane plays, not the raw points. */
            /* + lead + trail, and a held value before every point of a
             * stepped target. Static: the handler is serialized, and 4 KB is too much
             * for the realtime thread's stack. */
            static pa_point_t xpts[2 * PA_POINTS_MAX + 2];   /* a grown lane whole */
            int xn = pa_export_points(etr, e, pa_target_stepped(inst, e->target), xpts, 2 * PA_POINTS_MAX + 2);
            for (int k = 0; k < xn; k++)
                fprintf(pf, "%u:%u ", (unsigned)xpts[k].tick, (unsigned)xpts[k].val);
            fputc('\n', pf);
            lanes++;
        }
        pa_unlock(inst);
        fclose(pf);
        return snprintf(out, out_len, "%d", lanes);
    }

    if (!strcmp(key, "pa_list")) {
        int n = 0;
        /* Terminate up front: a project with no automation must hand back an
         * empty STRING, not leave the caller's buffer holding whatever was in
         * it. A reader that trusts the return length is fine either way, but
         * one that treats out as a C string would otherwise see the previous
         * answer and conclude nothing had changed. */
        if (out_len > 0) out[0] = '\0';
        if (!inst) return 0;
        pa_lock(inst);                      /* the latch may be writing */
        for (int i = 0; i < PA_MAX_ENTRIES; i++) {
            pa_entry_t *e = &inst->pa_entries[i];
            if (!pa_entry_live(e)) continue;          /* a cleared, kept lane lists with count 0 */
            /* Fields 9-10, the lane's loop START and STEP (a drum lane's
             * cycle), only when either is set: a melodic project's list is
             * byte-identical to before, and the answer never grows for it. */
            int w = (e->loop_off || e->step_ticks)
                  ? snprintf(out + n, (size_t)(out_len - n), "%d %d %d %d %s %d %d %d %d %d\n",
                             (int)e->track, (int)e->clip, (int)e->flags,
                             (int)e->count, inst->pa_targets[e->target],
                             (int)e->loop_len, (int)e->resolution, pa_scale_pct(e),
                             (int)e->loop_off, (int)e->step_ticks)
                  : snprintf(out + n, (size_t)(out_len - n), "%d %d %d %d %s %d %d %d\n",
                             (int)e->track, (int)e->clip, (int)e->flags,
                             (int)e->count, inst->pa_targets[e->target],
                             (int)e->loop_len, (int)e->resolution, pa_scale_pct(e));
            if (w < 0 || n + w >= out_len) {
                /* snprintf has already written a truncated line; cut it back
                 * off, or a C-string reader sees a torn entry past the length
                 * we return. */
                out[n] = '\0';
                break;
            }
            n += w;
        }
        pa_unlock(inst);
        return n;
    }

    if (!strncmp(key, "ui_", 3)) {
        int ui_n = remote_get_param(inst, key, out, out_len);
        if (ui_n != -2) return ui_n;
    }

    if (!strncmp(key, "song_", 5)) {
        int song_n = song_get_param(inst, key, out, out_len);
        if (song_n != -2) return song_n;
    }

    if (!strcmp(key, "lane_rt_allocs")) {
        /* Lazy drum lanes: how many times a writer found no spare lane (free
         * stack and feeder ring both empty) and callocd one inline. */
        return snprintf(out, out_len, "%u", inst ? (unsigned)inst->lane_rt_allocs : 0u);
    }

    if (!strcmp(key, "at_rt_allocs")) {
        /* Aftertouch blocks an edit or a load had to calloc inline. */
        return snprintf(out, out_len, "%u", inst ? (unsigned)inst->at_rt_allocs : 0u);
    }
    if (!strcmp(key, "snap_rt_allocs")) {
        return snprintf(out, out_len, "%u", inst ? (unsigned)inst->snap_rt_allocs : 0u);
    }
    if (!strcmp(key, "state_buf_locked")) {
        return snprintf(out, out_len, "%zu", inst ? inst->state_buf_locked : (size_t)0);
    }
    if (!strcmp(key, "at_owned")) {
        return snprintf(out, out_len, "%u", inst ? (unsigned)inst->at_owned : 0u);
    }

    if (!strcmp(key, "state_uuid")) {
        /* The stored field, set wherever state_path is set. ⚠ Never parse the
         * uuid back out of state_path — the old strstr("/set_state/") getter
         * silently returned "" when the path shape changed underneath it. */
        return snprintf(out, out_len, "%s", inst ? inst->state_uuid : "");
    }
    if (!strcmp(key, "bpm")) {
        double b = (inst && inst->tracks[0].pfx.cached_bpm > 0)
                   ? inst->tracks[0].pfx.cached_bpm : (double)BPM_DEFAULT;
        return snprintf(out, out_len, "%.0f", b);
    }
    /* Retrospective Capture: buffered event count for the active track
     * (drives the Capture-button LED + the tap-context decision in JS).
     * Second token = captured PARAMETER sweeps awaiting the same tap (plan
     * 6e), carried here rather than on a key of its own because every
     * get_param costs a full SPI frame and this one is already polled every
     * tick. Third = the pa commit sequence, for the toast edge. */
    if (!strcmp(key, "capture_pending"))
        return snprintf(out, out_len, "%d %d %d",
                        inst ? capture_pending_for_track(inst, (int)inst->active_track) : 0,
                        inst ? pa_cap_pending(inst, (int)inst->active_track) : 0,
                        inst ? (int)inst->pa_cap_seq : 0);
    /* Last commit + selector state:
     * "seq stopped len select_active select_idx count warp v0 v1 ... vN | cseq ckind"
     * warp: 0 = tempo chooser (v = BPM), 1 = warp chooser (v = bar count).
     * seq increments per successful commit (JS toast fires on the edge). */
    if (!strcmp(key, "capture_info")) {
        if (!inst) return snprintf(out, out_len, "0 0 0 0 0 1 0 120.0");
        int pos = snprintf(out, out_len, "%u %d %d %d %d %d %d",
                           inst->cap_commit_seq,
                           (int)inst->cap_last_was_stopped,
                           (int)inst->cap_last_len_steps,
                           (int)inst->cap_select_active,
                           (int)inst->cap_select_idx,
                           (int)inst->cap_bpm_count,
                           (int)inst->cap_select_warp);
        int c;
        for (c = 0; c < (int)inst->cap_bpm_count && c < CAP_MAX_CAND; c++) {
            if (inst->cap_select_warp)
                pos += snprintf(out + pos, (size_t)(out_len - pos),
                                " %d", (int)inst->cap_bar_cand[c]);
            else
                pos += snprintf(out + pos, (size_t)(out_len - pos),
                                " %.1f", inst->cap_bpm_est[c]);
        }
        /* " | cancel_seq cancel_kind": what the last cancel did, so the UI says
         * Cancelled or Kept by the engine's answer, not its own guess */
        if (pos < out_len)
            pos += snprintf(out + pos, (size_t)(out_len - pos), " | %u %d",
                            inst->cap_cancel_seq, (int)inst->cap_cancel_kind);
        return pos;
    }

    /* state_snapshot: single call returning all poll-loop values.
     * Format: "playing cs0..cs7 ac0..ac7 qc0..qc7 count_in cp0..cp7 wr0..wr7 ps0..ps7 flash_eighth flash_sixteenth metro_beat_count master_pos looper_state merge_state merge_solo_track"
     * 57 values total (idx 0..56). Replaces individual get_param calls in pollDSP(). */
    if (!strcmp(key, "state_snapshot")) {
        if (!inst) return snprintf(out, out_len,
            "0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 -1 -1 -1 -1 -1 -1 -1 -1 0"
            " 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 255");
        int t;
        int pos = 0;
        pos += snprintf(out + pos, (size_t)(out_len - pos), "%d", (int)inst->playing);
        for (t = 0; t < NUM_TRACKS; t++)
            pos += snprintf(out + pos, (size_t)(out_len - pos), " %d", (int)inst->tracks[t].current_step);
        for (t = 0; t < NUM_TRACKS; t++)
            pos += snprintf(out + pos, (size_t)(out_len - pos), " %d", (int)inst->tracks[t].active_clip);
        for (t = 0; t < NUM_TRACKS; t++)
            pos += snprintf(out + pos, (size_t)(out_len - pos), " %d", (int)inst->tracks[t].queued_clip);
        pos += snprintf(out + pos, (size_t)(out_len - pos), " %d",
                        (int)(inst->count_in_ticks > 0 ? 1 : 0));
        for (t = 0; t < NUM_TRACKS; t++)
            pos += snprintf(out + pos, (size_t)(out_len - pos), " %d", (int)inst->tracks[t].clip_playing);
        for (t = 0; t < NUM_TRACKS; t++)
            pos += snprintf(out + pos, (size_t)(out_len - pos), " %d", (int)inst->tracks[t].will_relaunch);
        for (t = 0; t < NUM_TRACKS; t++)
            pos += snprintf(out + pos, (size_t)(out_len - pos), " %d", (int)inst->tracks[t].pending_page_stop);
        pos += snprintf(out + pos, (size_t)(out_len - pos), " %d", (int)((inst->global_tick / 2) % 2));
        pos += snprintf(out + pos, (size_t)(out_len - pos), " %d", (int)(inst->global_tick % 2));
        pos += snprintf(out + pos, (size_t)(out_len - pos), " %d", (int)inst->metro_beat_count);
        pos += snprintf(out + pos, (size_t)(out_len - pos), " %u", (unsigned)inst->arp_master_tick);
        pos += snprintf(out + pos, (size_t)(out_len - pos), " %d", (int)inst->looper_state);
        pos += snprintf(out + pos, (size_t)(out_len - pos), " %d", (int)inst->merge_state);
        pos += snprintf(out + pos, (size_t)(out_len - pos), " %d", (int)inst->merge_solo_track);
        /* [57..64] per track: the AUTOMATION bank's selected lane's current
         * tick in its own lane ticks (tN_pa_view), -1 when there is none or
         * it is not playing. */
        for (t = 0; t < NUM_TRACKS; t++) {
            const seq8_track_t *vt = &inst->tracks[t];
            const int on = inst->playing && vt->clip_playing && vt->pa_view_slot;
            pos += snprintf(out + pos, (size_t)(out_len - pos), " %d", on ? (int)vt->pa_view_lt : -1);
        }
        /* [65..68] scene resample: state (RS_*), frames captured, take frames,
         * why it records in real time (RS_RT_*, 0 = offline or none) */
        pos += snprintf(out + pos, (size_t)(out_len - pos), " %d %u %u %d",
                        (int)inst->resample_state, (unsigned)inst->resample_done,
                        (unsigned)inst->resample_frames, (int)inst->resample_rt_why);
        /* [69] asks from the browser so far (ui_ask, seq8_remote.c) */
        pos += snprintf(out + pos, (size_t)(out_len - pos), " %u", (unsigned)inst->rask_n);
        return pos;
    }

    if (!inst) return -1;

    /* Track-prefixed params: tN_<subkey> */
    if (key[0] == 't' && key[1] >= '0' && key[1] <= '7' && key[2] == '_') {
        int tidx = key[1] - '0';
        const char *sub = key + 3;
        seq8_track_t *tr = &inst->tracks[tidx];

        /* tN_digest — the whole track's readback in ONE request.
         *
         * A param request is a single-slot mailbox served once per SPI frame,
         * so every get_param costs a full audio frame (~2.9 ms measured)
         * REGARDLESS of how little work it does. Re-reading a project after a
         * load took ~1,468 of them: a 4.3 s tick during which the module draws
         * nothing and answers no input. The values were never the problem —
         * the round trips were.
         *
         * So this serves the same values through the same getters, batched:
         * one line of `<full key>=<value>` per field, whole key included so the
         * caller can look up exactly the string it would otherwise have asked
         * for. The getters below are called recursively, which keeps ONE
         * implementation per value — a digest that re-derived them would be a
         * second source of truth, and the two would drift.
         *
         * ⚠ A key absent from this list (or one whose getter fails) is simply
         * not in the digest, and the caller falls back to asking for it
         * individually. That makes drift between this list and what the UI
         * reads cost a frame, never a wrong value — which is the only reason it
         * is safe for the two to be maintained separately.
         *
         * RT: stack buffers only, no allocation. */
        if (!strcmp(sub, "digest")) {
            static const char *TRACK_KEYS[] = {
                "active_clip", "pad_octave", "transpose", "channel", "diq", "midi_to", "fxpost", "fxpre",
                "pad_mode", "route", "track_looper", "mute_mode", "groove_ovr", "track_vel_override",
                "tarp_si", "tarp_sll", "tarp_sv", "drum_r2rt",
                "delay_clock_fb", "drum_meta",
                /* The knob banks. These are the bulk of a track's readback —
                 * 28 keys x 8 tracks = 224 requests, which was 0.65 s of the
                 * frozen tick on its own. */
                "lgto_apply_factor",
                "noteFX_octave",
                "noteFX_offset",
                "noteFX_velocity",
                "quantize",
                "noteFX_length_mode",
                "noteFX_gate",
                "noteFX_random",
                "harm_octaver",
                "harm_interval1",
                "harm_interval2",
                "harm_interval3",
                "delay_time",
                "delay_level",
                "delay_repeats",
                "delay_vel_fb",
                "delay_pitch_fb",
                "delay_gate_fb",
                "delay_retrig",
                "delay_pitch_random",
                "tarp_style",
                "tarp_rate",
                "tarp_octaves",
                "tarp_gate",
                "tarp_steps_mode",
                "tarp_retrigger",
                "tarp_sync",
                "tarp_latch",
            };
            static const char *CLIP_KEYS[] = {
                "steps", "length", "loop_start", "tps",
                "pfx_snapshot", "at_has",
                "drum_has_content",
            };
            char fkey[64];
            char val[1024];
            int pos = 0;
            size_t i;
            int c;

            for (i = 0; i < sizeof(TRACK_KEYS) / sizeof(TRACK_KEYS[0]); i++) {
                snprintf(fkey, sizeof(fkey), "t%d_%s", tidx, TRACK_KEYS[i]);
                int n = get_param(instance, fkey, val, (int)sizeof(val));
                if (n <= 0) continue;   /* absent or failed — caller re-asks */
                int need = (int)strlen(fkey) + 1 + n + 1;
                if (pos + need >= out_len) break;
                pos += snprintf(out + pos, (size_t)(out_len - pos), "%s=%s\n", fkey, val);
            }
            for (c = 0; c < NUM_CLIPS; c++) {
                for (i = 0; i < sizeof(CLIP_KEYS) / sizeof(CLIP_KEYS[0]); i++) {
                    snprintf(fkey, sizeof(fkey), "t%d_c%d_%s", tidx, c, CLIP_KEYS[i]);
                    int n = get_param(instance, fkey, val, (int)sizeof(val));
                    if (n <= 0) continue;
                    int need = (int)strlen(fkey) + 1 + n + 1;
                    if (pos + need >= out_len) return pos;
                    pos += snprintf(out + pos, (size_t)(out_len - pos), "%s=%s\n", fkey, val);
                }
            }
            /* an Audio track: every clip's sample info; a Slicer: its slot's
             * and the pad Layout (17 requests before — review, 2026-10-31) */
            if (pad_mode_sampled(tr->pad_mode)) {
                int c0 = tr->pad_mode == PAD_MODE_SLICER ? AU_SLC : 0;
                for (c = -1; c <= AU_SLC; c++) {
                    if (c >= 0 && c < c0) continue;
                    if (c == AU_SLC && !c0) break;
                    if (c < 0) snprintf(fkey, sizeof(fkey), "t%d_au_layout", tidx);
                    else snprintf(fkey, sizeof(fkey), "t%d_au_info_%d", tidx, c);
                    int n = get_param(instance, fkey, val, (int)sizeof(val));
                    if (n <= 0) continue;
                    int need = (int)strlen(fkey) + 1 + n + 1;
                    if (pos + need >= out_len) return pos;
                    pos += snprintf(out + pos, (size_t)(out_len - pos), "%s=%s\n", fkey, val);
                }
            }
            return pos;
        }

        if (!strcmp(sub, "current_step"))
            return snprintf(out, out_len, "%d", (int)tr->current_step);
        if (!strcmp(sub, "recording_pending_page"))
            return snprintf(out, out_len, "%d", (int)tr->recording_pending_page);
        if (!strcmp(sub, "active_clip"))
            return snprintf(out, out_len, "%d", (int)tr->active_clip);
        if (!strcmp(sub, "queued_clip"))
            return snprintf(out, out_len, "%d", (int)tr->queued_clip);
        if (!strcmp(sub, "pad_octave"))
            return snprintf(out, out_len, "%d", (int)tr->pad_octave);
        if (!strcmp(sub, "transpose"))
            return snprintf(out, out_len, "%d", (int)tr->transpose);
        if (!strcmp(sub, "pad_mode"))
            return snprintf(out, out_len, "%d", (int)tr->pad_mode);
        /* a conversion asked ahead (tN_convert_prep), waiting or running: 1
         * ready / done, 0 its memory still coming, 2 converting (a clip a
         * block), -1 refused (the song's memory), -2 refused (playing) */
        if (!strcmp(sub, "convert_ready"))
            return snprintf(out, out_len, "%d", (int)inst->cv[tidx].state);
        /* the last conversion asked to be undoable ("u"): 1 it took the undo
         * step, 0 it could not (a grown clip, a unique song region) */
        if (!strcmp(sub, "convert_undo"))
            return snprintf(out, out_len, "%d", (int)inst->cv[tidx].undo);
        if (!strcmp(sub, "drum_active_lanes")) {
            /* Bitmask of lanes whose current step has an active hit (bit l = lane l). */
            uint32_t mask = 0;
            int l;
            if (!tr->drum_clips[tr->active_clip])
                return snprintf(out, out_len, "0");
            for (l = 0; l < DRUM_LANES; l++) {
                const clip_t *dlc = &dl_r(tr->drum_clips[tr->active_clip], l)->clip;
                uint16_t cs = tr->drum_current_step[l];
                if (dlc->note_count > 0 && cs < SEQ_STEPS && dlc->steps[cs])
                    mask |= (1u << l);
            }
            return snprintf(out, out_len, "%u", mask);
        }
        if (!strcmp(sub, "drum_lane_mute"))
            return snprintf(out, out_len, "%u", tr->drum_lane_mute);
        if (!strcmp(sub, "drum_lane_solo"))
            return snprintf(out, out_len, "%u", tr->drum_lane_solo);
        if (!strcmp(sub, "drum_meta")) {
            /* Batched lane metadata for the active clip: one call replaces the
             * per-lane note/note_count get_param burst (JS syncDrumLanesMeta).
             * Format: "note0 nc0 note1 nc1 ... note31 nc31 mute solo" — 66 ints.
             * Each get_param round-trips the SPI RT thread, so collapsing 66→1
             * removes the drum-clip-switch playback hitch. nc = 1/0 (has notes). */
            drum_clip_t *dc = tr->drum_clips[tr->active_clip];
            int l, pos = 0;
            for (l = 0; l < DRUM_LANES; l++) {
                int note = (int)tr->drum_lane_note[l];
                int has  = (dc && dl_r(dc, l)->clip.note_count > 0) ? 1 : 0;
                pos += snprintf(out + pos, (size_t)(out_len - pos),
                                l == 0 ? "%d %d" : " %d %d", note, has);
            }
            pos += snprintf(out + pos, (size_t)(out_len - pos), " %u %u",
                            tr->drum_lane_mute, tr->drum_lane_solo);
            return pos;
        }
        if (!strcmp(sub, "diq"))
            return snprintf(out, out_len, "%d", (int)tr->drum_inp_quant);
        if (!strcmp(sub, "drum_repeat_sync"))
            return snprintf(out, out_len, "%u", (unsigned)tr->drum_repeat_sync);
        /* Playback direction for the active melodic clip (0=Fwd, 1=Bwd,
         * 2=PPFwd, 3=PPBwd). */
        if (!strcmp(sub, "clip_playback_dir"))
            return snprintf(out, out_len, "%d",
                            (int)tr->clips[tr->active_clip].playback_dir);
        /* Playback style (0=Step, 1=Audio) for active melodic clip. */
        if (!strcmp(sub, "clip_playback_audio_reverse"))
            return snprintf(out, out_len, "%d",
                            (int)tr->clips[tr->active_clip].playback_audio_reverse);
        /* tarp_held: space-separated MIDI pitches currently in TARP input buffer
         * (held physical + latched). Empty when buffer is empty. Polled by JS to
         * light source pads while TARP is latched. */
        /* tarp_fc: monotonic count of TARP step-fire events. JS reads this
         * each tick to drive the Loop button's TARP-rate blink while latched.
         * Only parity is consumed; uint16 wrap is harmless. */
        if (!strcmp(sub, "tarp_fc"))
            return snprintf(out, out_len, "%u", (unsigned)tr->tarp.fire_count);
        if (!strcmp(sub, "tarp_held")) {
            int n = (int)tr->tarp.held_count;
            if (n <= 0) { out[0] = '\0'; return 0; }
            int pos = 0, i;
            for (i = 0; i < n; i++) {
                if (i > 0 && pos < out_len - 1) out[pos++] = ' ';
                pos += snprintf(out + pos, (size_t)(out_len - pos),
                                "%d", (int)tr->tarp.held_pitch[i]);
                if (pos >= out_len - 1) break;
            }
            return pos;
        }
        /* tN_lL_* — drum lane getters (lane_note, note_count, steps, step_S_*) */
        if (sub[0] == 'l' && sub[1] >= '0' && sub[1] <= '9') {
            int lidx = 0;
            const char *p2 = sub + 1;
            while (*p2 >= '0' && *p2 <= '9') { lidx = lidx * 10 + (*p2 - '0'); p2++; }
            if (lidx < 0 || lidx >= DRUM_LANES) return -1;
            if (!tr->drum_clips[tr->active_clip]) return snprintf(out, out_len, "0");
            const drum_lane_t *dlane = dl_r(tr->drum_clips[tr->active_clip], lidx);
            const clip_t      *dlc   = &dlane->clip;
            if (!strcmp(p2, "_lane_note"))
                return snprintf(out, out_len, "%d", (int)tr->drum_lane_note[lidx]);
            if (!strcmp(p2, "_note_count"))
                return snprintf(out, out_len, "%d", (int)dlc->note_count);
            if (!strcmp(p2, "_length"))
                return snprintf(out, out_len, "%d", (int)dlc->length);
            if (!strcmp(p2, "_playback_dir"))
                return snprintf(out, out_len, "%d", (int)dlc->playback_dir);
            if (!strcmp(p2, "_playback_audio_reverse"))
                return snprintf(out, out_len, "%d", (int)dlc->playback_audio_reverse);
            if (!strcmp(p2, "_loop_start"))
                return snprintf(out, out_len, "%d", (int)dlc->loop_start);
            if (!strcmp(p2, "_current_step"))
                return snprintf(out, out_len, "%d", (int)tr->drum_current_step[lidx]);
            if (!strcmp(p2, "_tps"))
                return snprintf(out, out_len, "%d", (int)dlc->ticks_per_step);
            if (!strcmp(p2, "_steps")) {
                if (out_len < SEQ_STEPS + 1) return -1;
                int s;
                for (s = 0; s < SEQ_STEPS; s++) {
                    if (dlc->step_note_count[s] == 0)
                        out[s] = '0';
                    else if (dlc->steps[s])
                        out[s] = '1';
                    else
                        out[s] = '2';
                }
                out[SEQ_STEPS] = '\0';
                return SEQ_STEPS;
            }
            if (!strncmp(p2, "_step_", 6)) {
                const char *q = p2 + 6;
                int sidx = 0;
                while (*q >= '0' && *q <= '9') { sidx = sidx * 10 + (*q++ - '0'); }
                if (sidx < 0 || sidx >= SEQ_STEPS) return -1;
                if (*q == '\0')
                    return snprintf(out, out_len, "%d", (int)dlc->steps[sidx]);
                if (!strcmp(q, "_notes")) {
                    int cnt = (int)dlc->step_note_count[sidx];
                    if (cnt == 0) { out[0] = '\0'; return 0; }
                    int pos = 0, n;
                    for (n = 0; n < cnt; n++) {
                        if (n > 0 && pos < out_len - 1) out[pos++] = ' ';
                        pos += snprintf(out + pos, (size_t)(out_len - pos),
                                        "%d", (int)dlc->step_notes[sidx][n]);
                    }
                    return pos;
                }
                if (!strcmp(q, "_vel"))
                    return snprintf(out, out_len, "%d", (int)dlc->step_vel[sidx]);
                if (!strcmp(q, "_gate"))
                    return snprintf(out, out_len, "%d", (int)dlc->step_gate[sidx]);
                if (!strcmp(q, "_nudge"))
                    return snprintf(out, out_len, "%d",
                        dlc->step_note_count[sidx] > 0 ? (int)dlc->note_tick_offset[sidx][0] : 0);
                if (!strcmp(q, "_iter"))
                    return snprintf(out, out_len, "%d", (int)dlc->step_iter[sidx]);
                if (!strcmp(q, "_rand"))
                    return snprintf(out, out_len, "%d", (int)dlc->step_random[sidx]);
                if (!strcmp(q, "_ratch"))
                    return snprintf(out, out_len, "%d", (int)dlc->step_ratchet[sidx]);
                return -1;
            }
            if (!strcmp(p2, "_pfx_snapshot")) {
                const drum_pfx_params_t *dp = &dlane->pfx_params;
                /* Slot 9 (10th value) is delay_retrig — K6 in the drum bank
                 * layout after K7=Retrg was unblocked. JS reader at
                 * refreshDrumLaneBankParams maps slot 9 → bankParams[3][6].
                 * Slot 10 (11th value) = note_length_mode (NOTE FX K5 Len). */
                return snprintf(out, out_len,
                    "%d %d %d %d %d %d %d %d %d %d %d",
                    dp->gate_time, dp->velocity_offset, dp->quantize,
                    dp->delay_time_idx, dp->delay_level, dp->repeat_times,
                    dp->fb_velocity, dp->fb_gate_time, dp->fb_clock, dp->delay_retrig,
                    (int)dp->note_length_mode);
            }
            /* _repeat_state: gate vs0..vs7 n0..n7 (18 space-separated values) */
            if (!strcmp(p2, "_repeat_state")) {
                int s;
                int pos = snprintf(out, out_len, "%d", (int)tr->drum_repeat_gate[lidx]);
                for (s = 0; s < 8 && pos < out_len - 4; s++)
                    pos += snprintf(out + pos, out_len - pos, " %d", (int)tr->drum_repeat_vel_scale[lidx][s]);
                for (s = 0; s < 8 && pos < out_len - 4; s++)
                    pos += snprintf(out + pos, out_len - pos, " %d", (int)(int8_t)tr->drum_repeat_nudge[lidx][s]);
                if (pos < out_len - 4)
                    pos += snprintf(out + pos, out_len - pos, " %d", (int)tr->drum_repeat_gate_len[lidx]);
                return pos;
            }
            /* _repeat_debug: live engine state + nudge for all 8 steps */
            if (!strcmp(p2, "_repeat_debug")) {
                int s;
                uint8_t rl = tr->drum_repeat_lane;
                int pos = snprintf(out, out_len, "%d %d %d %d %d %d",
                    (int)tr->drum_repeat_active,
                    (int)rl,
                    (int)tr->drum_repeat_gate[rl],
                    (int)tr->drum_repeat_step,
                    (int)tr->drum_repeat_phase,
                    (int)tr->drum_repeat_rate_idx);
                for (s = 0; s < 8 && pos < out_len - 6; s++)
                    pos += snprintf(out + pos, out_len - pos, " %d",
                        (int)(int8_t)tr->drum_repeat_nudge[rl][s]);
                return pos;
            }
            return -1;
        }
        if (!strcmp(sub, "clock_shift_pos"))
            return snprintf(out, out_len, "%d",
                            (int)tr->clips[tr->active_clip].clock_shift_pos);
        if (!strcmp(sub, "nudge_pos"))
            return snprintf(out, out_len, "%d",
                            (int)tr->clips[tr->active_clip].nudge_pos);
        if (!strcmp(sub, "beat_stretch_factor")) {
            int exp = (int)tr->clips[tr->active_clip].stretch_exp;
            if (exp == 0) return snprintf(out, out_len, "1x");
            if (exp > 0)  return snprintf(out, out_len, "x%d", 1 << exp);
            return snprintf(out, out_len, "/%d", 1 << (-exp));
        }
        if (!strcmp(sub, "beat_stretch_blocked"))
            return snprintf(out, out_len, "%d", (int)tr->stretch_blocked);
        if (!strcmp(sub, "recording"))
            return snprintf(out, out_len, "%d", (int)tr->recording);
        if (!strcmp(sub, "clip_length"))
            return snprintf(out, out_len, "%d",
                            (int)tr->clips[tr->active_clip].length);
        if (!strcmp(sub, "note_count"))
            return snprintf(out, out_len, "%d",
                            (int)tr->clips[tr->active_clip].note_count);
        if (!strcmp(sub, "current_clip_tick"))
            return snprintf(out, out_len, "%u", (unsigned)tr->current_clip_tick);

        /* tN_cM_step_S / tN_cM_length / tN_cM_active */
        if (sub[0] == 'c' && sub[1] >= '0' && sub[1] <= '9') {
            int cidx = 0;
            const char *p = sub + 1;
            while (*p >= '0' && *p <= '9') { cidx = cidx * 10 + (*p - '0'); p++; }
            if (!clip_idx_ok(cidx)) return -1;
            if (!hid_row_inited(inst, cidx)) return -1;    /* an unused song row: no clip there yet */
            clip_t *cl = &tr->clips[cidx];

            if (!strncmp(p, "_step_", 6)) {
                const char *q = p + 6;
                int sidx = 0;
                while (*q >= '0' && *q <= '9') { sidx = sidx * 10 + (*q++ - '0'); }
                if (sidx < 0 || sidx >= (int)cl->cap) return -1;

                if (*q == '\0')
                    return snprintf(out, out_len, "%d", (int)cl->steps[sidx]);

                if (!strcmp(q, "_notes")) {
                    /* tN_cC_step_S_notes — space-separated MIDI note numbers */
                    int cnt = (int)cl->step_note_count[sidx];
                    if (cnt == 0) { out[0] = '\0'; return 0; }
                    int pos = 0, n;
                    for (n = 0; n < cnt; n++) {
                        if (n > 0 && pos < out_len - 1) out[pos++] = ' ';
                        pos += snprintf(out + pos, (size_t)(out_len - pos),
                                        "%d", (int)cl->step_notes[sidx][n]);
                    }
                    return pos;
                }
                if (!strcmp(q, "_vel"))
                    return snprintf(out, out_len, "%d", (int)cl->step_vel[sidx]);
                if (!strcmp(q, "_gate"))
                    return snprintf(out, out_len, "%d", (int)cl->step_gate[sidx]);
                if (!strcmp(q, "_nudge"))
                    return snprintf(out, out_len, "%d",
                        cl->step_note_count[sidx] > 0 ? (int)cl->note_tick_offset[sidx][0] : 0);
                if (!strcmp(q, "_iter"))
                    return snprintf(out, out_len, "%d", (int)cl->step_iter[sidx]);
                if (!strcmp(q, "_rand"))
                    return snprintf(out, out_len, "%d", (int)cl->step_random[sidx]);
                if (!strcmp(q, "_ratch"))
                    return snprintf(out, out_len, "%d", (int)cl->step_ratchet[sidx]);
                if (!strcmp(q, "_xrev"))
                    return snprintf(out, out_len, "%d", (int)cl->step_xrev[sidx]);
                if (!strcmp(q, "_xsemi"))
                    return snprintf(out, out_len, "%d", (int)(int8_t)cl->step_xsemi[sidx]);
                if (!strcmp(q, "_xstart"))
                    return snprintf(out, out_len, "%d", (int)cl->step_xstart[sidx]);
                if (!strcmp(q, "_xlen"))
                    return snprintf(out, out_len, "%d", cl->step_xlen[sidx] ? (int)cl->step_xlen[sidx] : 100);
                return -1;
            }
            if (!strncmp(p, "_steps", 6) && p[6] == '\0') {
                if (out_len < SEQ_STEPS + 1) return -1;
                int s;
                for (s = 0; s < SEQ_STEPS; s++) out[s] = '0';
                uint16_t ni3;
                for (ni3 = 0; ni3 < cl->note_count; ni3++) {
                    note_t *n = &cl->notes[ni3];
                    if (!n->active) continue;
                    uint16_t sn = note_step(n->tick, cl->cap, cl->ticks_per_step);
                    if (sn < SEQ_STEPS) out[sn] = '1';
                }
                out[SEQ_STEPS] = '\0';
                return SEQ_STEPS;
            }
            /* tN_cC_pa_steps: which STEPS of this clip hold automation points,
             * per lane — the AUTOMATION bank lights them on the step row while
             * its cursor sits on that lane (Josh, 2026-09-10: "have any p-locks
             * related to the lane light up on the step sequencer").
             *
             * One line per automated target of this clip:
             *   "<target> <mask>\n"   mask[s] == '1' iff a point lies in step s
             * The mask stops after the last occupied step. ONE read for the
             * whole clip, so scrolling the list costs nothing more.
             *
             * A step is the clip's own ticks_per_step — the unit a p-lock is
             * written in (a held step writes its point at step * tps). A
             * recorded sweep lays a point every half step, so it lights every
             * step it covers: the store does not tell a lock from a sweep.
             * A punch lights its step and the step after it (that one starts
             * with the jump back out — a real point). */
            if (!strcmp(p, "_pa_steps")) {
                int n = 0;
                if (out_len > 0) out[0] = '\0';           /* an empty clip is an empty STRING */
                uint32_t tps = cl->ticks_per_step ? cl->ticks_per_step : (uint32_t)TICKS_PER_STEP;
                /* A DRUM track's step row is the ACTIVE LANE's (its steps are
                 * what the buttons show, and what a held step locks — Josh,
                 * 2026-09-11), not the track's own clip, which drum edits
                 * never touch. */
                if (tr->pad_mode == PAD_MODE_DRUM && tr->drum_clips[cidx]) {
                    const clip_t *alc = &dl_r(tr->drum_clips[cidx], tr->active_drum_lane % DRUM_LANES)->clip;
                    if (alc->ticks_per_step) tps = alc->ticks_per_step;
                }
                char mask[SEQ_STEPS + 1];
                pa_lock(inst);                            /* the latch may be writing */
                for (int i = 0; i < PA_MAX_ENTRIES; i++) {
                    pa_entry_t *e = &inst->pa_entries[i];
                    if (!e->used || !e->count || e->track != tidx || e->clip != cidx) continue;
                    int top = 0;
                    /* A drum lane with a cycle counts in ITS step, the grid
                     * the AUTOMATION bank shows it on. */
                    const uint32_t etps = pa_lane_step(tr, e, tps);
                    memset(mask, '0', SEQ_STEPS);
                    for (int k = 0; k < (int)e->count && k < (int)e->pcap; k++) {
                        uint32_t s = (uint32_t)e->points[k].tick / etps;
                        if (s >= SEQ_STEPS) continue;
                        mask[s] = '1';
                        if ((int)s + 1 > top) top = (int)s + 1;
                    }
                    mask[top] = '\0';
                    int w = snprintf(out + n, (size_t)(out_len - n), "%s %s\n",
                                     inst->pa_targets[e->target], mask);
                    if (w < 0 || n + w >= out_len) { out[n] = '\0'; break; }   /* see pa_list */
                    n += w;
                }
                pa_unlock(inst);
                return n;
            }
            /* tN_cC_pa_vals_<base>_<tps>: what every automated lane of this
             * clip PLAYS at each of 16 steps, base .. base+15, a step being
             * <tps> ticks — the AUTOMATION bank paints them as an intensity
             * gradient on the step row (Josh, 2026-09-24, from Legacy).
             *
             * One line per lane: "<target> <64 hex chars>\n" — 16 values,
             * four digits each, the full 14-bit value 0000..3fff, "ffff" where
             * the lane has no value (outside its window). Full resolution
             * because the jump destinations SHOW a held step's value in the
             * parameter's own units (Josh, 2026-09-25); the step-row gradient
             * derives its 7 bits from it. Evaluated
             * by the SAME function playback calls (the value FROM the step's
             * first tick on: a punched step shows its punch, the step after a
             * run what it jumps back to), Wrap and Scale applied — so the
             * colours are what you hear, not the raw points. ONE read per page for the
             * whole clip (a target name can outgrow a param key, so it is not
             * in the key). */
            if (!strncmp(p, "_pa_vals_", 9)) {
                const char *q = p + 9;
                uint32_t base = 0, vtps = 0;
                while (*q >= '0' && *q <= '9') base = base * 10 + (uint32_t)(*q++ - '0');
                if (*q++ != '_') return -1;
                while (*q >= '0' && *q <= '9') vtps = vtps * 10 + (uint32_t)(*q++ - '0');
                if (*q || !vtps || base >= SEQ_STEPS) return -1;
                int n = 0;
                if (out_len > 0) out[0] = '\0';
                pa_lock(inst);
                for (int i = 0; i < PA_MAX_ENTRIES; i++) {
                    pa_entry_t *e = &inst->pa_entries[i];
                    if (!e->used || !e->count || e->track != tidx || e->clip != cidx) continue;
                    char hex[65];
                    uint32_t ws = 0, wl = 0, st = TICKS_PER_STEP;
                    const int have = pa_export_window(tr, e, &ws, &wl, &st);
                    const int stepped = pa_target_stepped(inst, e->target);
                    for (int s = 0; s < 16; s++) {
                        const uint32_t tk = (base + (uint32_t)s) * vtps;
                        int v14 = -1;
                        if (have && wl && tk >= ws && tk < ws + wl) {
                            uint16_t v;
                            if (pa_eval_from(e, tk, ws, wl, stepped, &v)) v14 = (int)pa_scaled(e, v);
                        }
                        snprintf(hex + s * 4, 5, "%04x", v14 < 0 ? 0xffff : v14);
                    }
                    int w = snprintf(out + n, (size_t)(out_len - n), "%s %s\n",
                                     inst->pa_targets[e->target], hex);
                    if (w < 0 || n + w >= out_len) { out[n] = '\0'; break; }   /* see pa_list */
                    n += w;
                }
                pa_unlock(inst);
                return n;
            }
            /* tN_cC_pa_shape_<n>: every automated lane of this clip as a
             * SHAPE — <n> samples spread evenly across the lane's whole
             * window, for the AUTOMATION bank's lane graph (the ops pop-up
             * draws one column a sample).
             *
             * One line per lane: "<target> <2n hex chars>\n" — sample c is
             * the value FROM lane tick ws + c*wl/n on, through the SAME
             * evaluator playback calls (pa_eval_from, a stepped target held,
             * Wrap applied) and the lane's Scale (pa_scaled), reduced to
             * 0..254 (v14 * 254 / 16383, rounded); "ff" where the lane has no
             * window. Lane ticks are the lane's own, so its Rate is already
             * in them — the playhead (tN_pa_view) reports the same ticks.
             * ONE read for the whole clip; the UI asks on a change and on a
             * slow cadence, never per tick.
             *
             * tN_cC_pa_shape_<n>_<t0>_<len>: the same, but the <n> samples
             * spread across lane ticks t0..t0+len-1 instead of the window —
             * ONE step page at pixel resolution, for the page graph a hold or
             * a pin draws ("ff" outside the window). */
            /* tN_cC_pa_pos: where EVERY lane of this clip is right now, for the
             * Screen view's lane playheads — the viewed lane's tick
             * (tN_pa_view, state_snapshot) for all of them. One line per lane:
             * "<target> <lane tick> <window start> <window length>\n", in the
             * lane's own ticks, from the same pa_lane_tick playback evaluates
             * at and the same window the shape is drawn over (so the fraction
             * (tick - start) / length places it on the shape). Empty while the
             * transport is stopped, the clip is not the one playing, or the
             * track is not playing. Display only: the clock is read as the
             * audio thread last left it. */
            if (!strcmp(p, "_pa_pos")) {
                int n = 0;
                if (out_len > 0) out[0] = '\0';
                if (!inst->playing || !tr->clip_playing || (int)tr->active_clip != cidx) return 0;
                const uint32_t ct = tr->pa_last_ct, cl = tr->pa_last_clip_ticks, cyc = tr->pa_cycle;
                pa_lock(inst);
                for (int i = 0; i < PA_MAX_ENTRIES; i++) {
                    const pa_entry_t *e = &inst->pa_entries[i];
                    if (!e->used || e->track != tidx || e->clip != cidx) continue;
                    uint32_t ws = 0, wl = 0, st = TICKS_PER_STEP;
                    if (!pa_export_window(tr, e, &ws, &wl, &st) || !wl) continue;
                    const uint32_t lt = pa_lane_tick_at(tr, e, ct, cl, cyc, tr->pa_last_abs);
                    int w = snprintf(out + n, (size_t)(out_len - n), "%s %u %u %u\n",
                                     inst->pa_targets[e->target], (unsigned)lt, (unsigned)ws, (unsigned)wl);
                    if (w < 0 || n + w >= out_len) { out[n] = '\0'; break; }   /* see pa_list */
                    n += w;
                }
                pa_unlock(inst);
                return n;
            }
            if (!strncmp(p, "_pa_shape_", 10)) {
                static const char hexd[] = "0123456789abcdef";
                const char *q = p + 10;
                uint32_t ns = 0;
                int any = 0;
                while (*q >= '0' && *q <= '9' && ns < 100000u) { ns = ns * 10 + (uint32_t)(*q++ - '0'); any = 1; }
                uint32_t r0 = 0, rl = 0;
                int ranged = 0;
                if (any && *q == '_') {
                    int a0 = 0, a1 = 0;
                    q++;
                    while (*q >= '0' && *q <= '9' && r0 < 100000000u) { r0 = r0 * 10 + (uint32_t)(*q++ - '0'); a0 = 1; }
                    if (*q++ != '_') return -1;
                    while (*q >= '0' && *q <= '9' && rl < 100000000u) { rl = rl * 10 + (uint32_t)(*q++ - '0'); a1 = 1; }
                    if (!a0 || !a1 || rl < 1) return -1;
                    ranged = 1;
                }
                if (!any || *q || ns < 1 || ns > PA_SHAPE_MAX_SAMPLES) return -1;
                int n = 0;
                if (out_len > 0) out[0] = '\0';
                pa_lock(inst);
                for (int i = 0; i < PA_MAX_ENTRIES; i++) {
                    pa_entry_t *e = &inst->pa_entries[i];
                    if (!e->used || !e->count || e->track != tidx || e->clip != cidx) continue;
                    const char *tname = inst->pa_targets[e->target];
                    const int tl = (int)strlen(tname);
                    /* target, space, 2n digits, newline, and the NUL */
                    if (n + tl + 1 + 2 * (int)ns + 2 > out_len) break;   /* see pa_list */
                    uint32_t ws = 0, wl = 0, st = TICKS_PER_STEP;
                    const int have = pa_export_window(tr, e, &ws, &wl, &st) && wl;
                    const int stepped = pa_target_stepped(inst, e->target);
                    memcpy(out + n, tname, (size_t)tl);
                    n += tl;
                    out[n++] = ' ';
                    for (uint32_t c = 0; c < ns; c++) {
                        int v8 = -1;
                        if (have) {
                            const uint32_t tk = ranged ? r0 + (uint32_t)((uint64_t)c * rl / ns)
                                                       : ws + (uint32_t)((uint64_t)c * wl / ns);
                            if (tk < ws || tk - ws >= wl) goto shape_put;
                            uint16_t v;
                            if (pa_eval_from(e, tk, ws, wl, stepped, &v))
                                v8 = (int)(((uint32_t)pa_scaled(e, v) * 254u + PA_VAL_MAX / 2) / PA_VAL_MAX);
                        }
                    shape_put:;
                        const int b = v8 < 0 ? 0xff : v8;
                        out[n++] = hexd[(b >> 4) & 15];
                        out[n++] = hexd[b & 15];
                    }
                    out[n++] = '\n';
                    out[n] = '\0';
                }
                pa_unlock(inst);
                return n;
            }
            if (!strncmp(p, "_length", 7))
                return snprintf(out, out_len, "%d", (int)cl->length);
            if (!strncmp(p, "_loop_start", 11))
                return snprintf(out, out_len, "%d", (int)cl->loop_start);
            if (!strncmp(p, "_active", 7))
                return snprintf(out, out_len, "%d", (int)cl->active);
            /* tN_cC_lane_notes — the pitch each of clip C's 32 drum lanes plays,
             * space-separated. Lane notes are the TRACK's (every clip plays
             * the same), so this reads the same for every C; kept per clip for
             * Import MIDI, which plans against its destination. */
            if (!strcmp(p, "_lane_notes")) {
                int ln, n = 0;
                for (ln = 0; ln < DRUM_LANES && n < out_len - 5; ln++)
                    n += snprintf(out + n, (size_t)(out_len - n), ln ? " %d" : "%d",
                                  (int)tr->drum_lane_note[ln]);
                return n;
            }
            if (!strncmp(p, "_drum_has_content", 17)) {
                int dl, any = 0;
                if (tr->drum_clips[cidx])
                    for (dl = 0; dl < DRUM_LANES && !any; dl++)
                        if (dl_r(tr->drum_clips[cidx], dl)->clip.note_count > 0) any = 1;
                return snprintf(out, out_len, "%d", any);
            }
            if (!strncmp(p, "_tps", 4))
                return snprintf(out, out_len, "%d", (int)cl->ticks_per_step);
            /* Conductor per-clip control banks (8-wide). Phase 2 storage readback. */
            if (!strcmp(p, "_cond_resp")) {
                int ci;
                if (out_len < NUM_TRACKS + 1) return -1;
                for (ci = 0; ci < NUM_TRACKS; ci++) out[ci] = cl->cond_resp[ci] ? '1' : '0';
                out[NUM_TRACKS] = '\0';
                return NUM_TRACKS;
            }
            if (!strcmp(p, "_cond_when")) {
                int ci;
                if (out_len < NUM_TRACKS + 1) return -1;
                for (ci = 0; ci < NUM_TRACKS; ci++) out[ci] = cl->cond_when[ci] ? '1' : '0';
                out[NUM_TRACKS] = '\0';
                return NUM_TRACKS;
            }
            if (!strcmp(p, "_cond_lock")) {
                return snprintf(out, out_len, "%d", cl->cond_lock ? 1 : 0);
            }
            if (!strcmp(p, "_cond_oct")) {
                int ci, pos = 0;
                if (out_len < 1) return -1;
                out[0] = '\0';
                for (ci = 0; ci < NUM_TRACKS; ci++) {
                    int n = snprintf(out + pos, (size_t)(out_len - pos),
                                     "%s%d", (ci ? " " : ""), (int)cl->cond_oct[ci]);
                    if (n < 0 || pos + n >= out_len) break;
                    pos += n;
                }
                return pos;
            }
            if (!strcmp(p, "_export_hdr")) {
                /* the export's render of this clip (export_render, done by
                 * the feeder; seq8_bake.c "The export render"): "<span>
                 * <notes> <span>" — the notes in EXPORT_RENDER_DIR/t<T>c<C>.txt;
                 * 0 notes: empty or not asked; -1: not written. The loop
                 * brace is the whole render (8 cycles for a random clip). */
                const int ti = (int)(tr - inst->tracks);
                return snprintf(out, out_len, "%u %d %u", (unsigned)inst->ex_hdr[ti][cidx].span,
                                (int)inst->ex_hdr[ti][cidx].n, (unsigned)inst->ex_hdr[ti][cidx].span);
            }
            if (!strcmp(p, "_at_has")) {
                /* 1 if this clip has any recorded pad-pressure aftertouch, else 0. */
                return snprintf(out, out_len, "%d",
                    at_auto_has_data(at_r(tr, cidx)) ? 1 : 0);
            }
            if (!strncmp(p, "_pfx_snapshot", 13)) {
                clip_pfx_params_t *cp = &cl->pfx_params;
                /* MIDI DLY slot 15 is K6 in the JS bank layout. K6 was
                 * fb_clock pre-rebind; it is delay_retrig now (clock_fb
                 * folded onto Shift+K1, read via tN_delay_clock_fb).
                 * Slot layout (v[i]):
                 *   0..16  NOTE FX / HARMZ / DELAY base
                 *   17..22 SEQ ARP scalar params
                 *   23..30 SEQ ARP step_vel[0..7]
                 *   31..33 NOTE FX random + modes (filled in for JS parser)
                 *   34..41 SEQ ARP step_int[0..7] (Arp Steps interval mode)
                 *   42     SEQ ARP step_loop_len (1..8)
                 *   43     NOTE FX note_length_mode (Len knob 0..8)
                 *   44..47 REMIX on, TYPE, setting, ROLL velocity
                 *   48..53 REMIX dials: shuffle reverse roll break pitch rate */
                return snprintf(out, out_len,
                    "%d %d %d %d %d %d %d %d %d %d %d %d %d %d %d %d %d %d %d %d %d %d %d "
                    "%d %d %d %d %d %d %d %d "
                    "%d %d %d "
                    "%d %d %d %d %d %d %d %d "
                    "%d %d %d %d %d %d %d %d %d %d %d %d %d",
                    cp->octave_shift, cp->note_offset, cp->gate_time,
                    cp->velocity_offset, cp->quantize,
                    cp->octaver, cp->harmonize_1, cp->harmonize_2, cp->harmonize_3,
                    cp->delay_time_idx, cp->delay_level, cp->repeat_times,
                    cp->fb_velocity, cp->fb_note, cp->fb_gate_time,
                    cp->delay_retrig, cp->fb_note_random,
                    cp->seq_arp_style, cp->seq_arp_rate,
                    cp->seq_arp_octaves, cp->seq_arp_gate,
                    cp->seq_arp_steps_mode, cp->seq_arp_retrigger,
                    (int)cp->seq_arp_step_vel[0], (int)cp->seq_arp_step_vel[1],
                    (int)cp->seq_arp_step_vel[2], (int)cp->seq_arp_step_vel[3],
                    (int)cp->seq_arp_step_vel[4], (int)cp->seq_arp_step_vel[5],
                    (int)cp->seq_arp_step_vel[6], (int)cp->seq_arp_step_vel[7],
                    cp->note_random, cp->note_random_mode, cp->fb_note_random_mode,
                    (int)cp->seq_arp_step_int[0], (int)cp->seq_arp_step_int[1],
                    (int)cp->seq_arp_step_int[2], (int)cp->seq_arp_step_int[3],
                    (int)cp->seq_arp_step_int[4], (int)cp->seq_arp_step_int[5],
                    (int)cp->seq_arp_step_int[6], (int)cp->seq_arp_step_int[7],
                    (int)cp->seq_arp_step_loop_len,
                    (int)cp->note_length_mode,
                    (int)cp->rmx_on, (int)cp->rmx_type, (int)cp->rmx_var, (int)cp->rmx_rvel,
                    (int)cp->rmx_shuf, (int)cp->rmx_rev, (int)cp->rmx_roll, (int)cp->rmx_brk, (int)cp->rmx_pit, (int)cp->rmx_rate, (int)cp->rmx_bdep);
            }
            return -1;
        }

        /* tN_remix_orders: the Order list for the active clip's Chop —
         * "cur n s.moved.rev ..." (cur: where the clip's arrangement sits in
         * it, -1 = the bar as written), subtle -> wild. Read when the REMIX
         * bank shows and after a Chop change. */
        if (!strcmp(sub, "remix_orders")) {
            const clip_pfx_params_t *pp = &tr->clips[tr->active_clip].pfx_params;
            static rmx_order_t ol[RMX_SETTINGS];
            int on = rmx_orders(pp->rmx_type, ol), k, len;
            len = snprintf(out, out_len, "%d %d", rmx_order_of(pp->rmx_type, pp->rmx_var, ol, on), on);
            for (k = 0; k < on && len < out_len - 16; k++)
                len += snprintf(out + len, out_len - len, " %d.%d.%d", ol[k].setting, ol[k].moved, ol[k].rev);
            return len;
        }

        /* tN_remix_map: the active clip's REMIX as a picture of one bar — the
         * Loop phrase (a note on each 1/16) through its Type, preset and dials:
         * per 1/16, "src.flags.pitch" — src the slot heard (-1 none), flags 1
         * reversed, 2 rolled, 4 cut short, 8 silent, 16 a piece starts here;
         * pitch in semitones. Read while a REMIX knob is in hand. */
        if (!strcmp(sub, "remix_map")) {
            const clip_pfx_params_t *pp = &tr->clips[tr->active_clip].pfx_params;
            static rmx_ev_t rin[16], rout[RMX_MAX];
            rmx_dials_t d;
            int k, i, n, len = 0, st[16], ln[16], np;
            d.shuffle = pp->rmx_shuf; d.reverse = pp->rmx_rev; d.roll = pp->rmx_roll;
            d.brk = pp->rmx_brk; d.bdepth = pp->rmx_bdep; d.pitch = pp->rmx_pit; d.rate = pp->rmx_rate; d.vel = pp->rmx_rvel;
            memset(rin, 0, sizeof rin);
            for (k = 0; k < 16; k++) { rin[k].tick = k * 24; rin[k].gate = 24; rin[k].vel = 100; rin[k].key = (uint8_t)k; }
            n = rmx_bar_ex(&inst->rmx_w, pp->rmx_type, pp->rmx_var, &d, 384, rin, 16, rout, RMX_MAX);
            np = rmx_pieces(pp->rmx_type, st, ln);
            for (k = 0; k < 16 && len < out_len - 16; k++) {
                int src = -1, fl = 0, pit = 0, cnt = 0;
                for (i = 0; i < n; i++) {
                    const rmx_ev_t *e = &rout[i];
                    if ((e->tick + 2) / 24 != k) continue;
                    if (src < 0) { src = e->key; pit = e->pitch; }
                    if (e->rev) fl |= 1;
                    if (e->vel != 100) fl |= 2;
                    if (e->gate < (e->rev ? 48 : 24)) fl |= 4;
                    cnt++;
                }
                if (cnt > 1) fl |= 2;
                if (!cnt) fl |= 8;
                for (i = 0; i < np; i++) if (st[i] == k) fl |= 16;
                len += snprintf(out + len, (size_t)(out_len - len), "%s%d.%d.%d", k ? " " : "", src, fl, pit);
            }
            return len;
        }
        if (!strcmp(sub, "all_lanes_stretch_result")) {
            return snprintf(out, out_len, "%d", inst->all_lanes_stretch_result);
        }
        /* How many lanes of the active drum clip loop from past step 1 — ALL
         * LANES Shift / Nudge / Stretch are refused while any does. "0" on a
         * melodic track (or an unallocated clip). */
        if (!strcmp(sub, "lanes_off_grid")) {
            int n = 0;
            const drum_clip_t *dc = tr->pad_mode == PAD_MODE_DRUM
                                    ? tr->drum_clips[tr->active_clip] : NULL;
            if (dc) {
                int l;
                for (l = 0; l < DRUM_LANES; l++) if (dl_r(dc, l)->clip.loop_start) n++;
            }
            return snprintf(out, out_len, "%d", n);
        }

        return pfx_get(tr, sub, out, out_len);
    }

    /* mute_state / solo_state: 8-char binary strings */
    if (!strcmp(key, "mute_state")) {
        int t;
        for (t = 0; t < NUM_TRACKS && t < out_len - 1; t++)
            out[t] = inst->mute[t] ? '1' : '0';
        out[NUM_TRACKS] = '\0';
        return NUM_TRACKS;
    }
    if (!strcmp(key, "solo_state")) {
        int t;
        for (t = 0; t < NUM_TRACKS && t < out_len - 1; t++)
            out[t] = inst->solo[t] ? '1' : '0';
        out[NUM_TRACKS] = '\0';
        return NUM_TRACKS;
    }
    /* snap_N: "m0..m7 s0..s7" (17 chars) if valid, else "" */
    if (!strncmp(key, "snap_", 5)) {
        int n = my_atoi(key + 5), t, pos = 0;
        if (n >= 0 && n < 16) {
            if (!inst->snap_valid[n]) { out[0] = '\0'; return 0; }
            for (t = 0; t < NUM_TRACKS && pos < out_len - 1; t++)
                out[pos++] = inst->snap_mute[n][t] ? '1' : '0';
            if (pos < out_len - 1) out[pos++] = ' ';
            for (t = 0; t < NUM_TRACKS && pos < out_len - 1; t++)
                out[pos++] = inst->snap_solo[n][t] ? '1' : '0';
            out[pos] = '\0';
            return pos;
        }
    }

    return -1;
}

/* ------------------------------------------------------------------ */
/* get_error                                                            */
/* ------------------------------------------------------------------ */

static int get_error(void *instance, char *out, int out_len) {
    (void)instance; (void)out; (void)out_len;
    return 0;
}

/* ------------------------------------------------------------------ */
/* render_block helpers                                                 */
/* ------------------------------------------------------------------ */

/* Apply per-track quantize to a per-note raw tick_offset.
 * quantize=100 → always 0 (fully snapped); quantize=0 → raw offset unchanged. */
static int effective_note_offset(clip_t *cl, seq8_track_t *tr, uint16_t s, int ni) {
    int raw = (int)cl->note_tick_offset[s][ni];
    if (raw == 0 || tr->pfx.quantize >= 100) return 0;
    if (tr->pfx.quantize <= 0) return raw;
    return raw * (100 - tr->pfx.quantize) / 100;
}

static uint32_t effective_note_tick(const note_t *n, const clip_t *cl, int quantize) {
    uint16_t sn = note_step(n->tick, cl->cap, cl->ticks_per_step);
    int32_t step_grid = (int32_t)sn * cl->ticks_per_step;
    int32_t delta = (int32_t)n->tick - step_grid;
    int32_t eff_delta = (quantize >= 100) ? 0 : delta * (100 - quantize) / 100;
    int32_t eff_tick = step_grid + eff_delta;
    /* A note in the loop window's last half step rounds to the window's end,
     * which the playhead never reaches (it wraps to the start): it plays at
     * the window's start, as the next pass's first step — as Bake writes it.
     * It used to point past the window and never play. */
    {
        const int32_t ws = (int32_t)cl->loop_start * cl->ticks_per_step;
        const int32_t wl = (int32_t)cl->length * cl->ticks_per_step;
        if (wl > 0 && (int32_t)n->tick >= ws && (int32_t)n->tick < ws + wl && eff_tick >= ws + wl)
            eff_tick -= wl;
    }
    /* Wrap against storage extent, not window: n->tick is absolute within
     * [0, cap*tps), and cct (the comparison value at fire time) is
     * also absolute. A length-bound wrap maps in-window notes at high
     * absolute ticks to low ticks that never match cct. */
    int32_t clip_ticks = (int32_t)cl->cap * cl->ticks_per_step;
    if (eff_tick < 0) eff_tick += clip_ticks;
    if (eff_tick >= clip_ticks) eff_tick -= clip_ticks;
    return (uint32_t)eff_tick;
}

/* Per-step trig-condition gate (v=34 Iter + Random). Returns 1 if the note
 * should fire, 0 to skip. Always advances *rng once so chord-mate notes get
 * independent rolls regardless of which one short-circuits first.
 *   cycle  loop-cycle counter (clip->loop_cycle for live render, the local
 *          bake loop index for bake/export render).
 *   Iter   gates the entire step on (cycle % cycle_len == cycle_idx-1).
 *   Random rolls per-note: skip if roll >= pct. */
static int step_trig_pass(const clip_t *cl, uint16_t sidx, uint32_t cycle, uint32_t *rng) {
    /* Always advance the rng so per-note rolls don't sync */
    *rng = (*rng) * 1664525u + 1013904223u;
    uint8_t iter = cl->step_iter[sidx];
    if (iter) {
        int len = (iter >> 4) & 0xF, idx = iter & 0xF;
        if (len < 1 || idx < 1) return 1;   /* malformed -> treat as default */
        if ((cycle % (uint32_t)len) != (uint32_t)(idx - 1))
            return 0;
    }
    uint8_t rand = cl->step_random[sidx];
    if (rand && rand < 100) {
        unsigned roll = ((*rng) >> 8) % 100u;
        if (roll >= (unsigned)rand) return 0;
    }
    return 1;
}

/* Reset loop_cycle on every clip (melodic + drum lanes) — called on
 * transport-start edge so the Iter cycle counter starts from cycle 1. */
static void reset_all_loop_cycles(seq8_instance_t *inst) {
    int t, c, l;
    const uint64_t hm = song_hid_mask(&inst->song);
    for (t = 0; t < NUM_TRACKS; t++) {
        inst->au_trk[t].shot_cut = 0;
        FOR_CLIPS_IN(c, hm) {
            inst->tracks[t].clips[c].loop_cycle = 0;
            if (inst->tracks[t].drum_clips[c]) {
                drum_clip_t *rdc = inst->tracks[t].drum_clips[c];
                for (l = 0; l < DRUM_LANES; l++) {
                    drum_lane_t *rl = dl_rt(rdc, l);
                    if (rl) rl->clip.loop_cycle = 0;
                }
                rdc->empty_loop_cycle = 0;   /* the unowned lanes' shared count */
            }
        }
    }
}

/* Cut off all sounding notes and reset note state (legacy step-based path). */
static void silence_track_notes(seq8_instance_t *inst, seq8_track_t *tr) {
    if (tr->note_active) {
        int n;
        for (n = 0; n < (int)tr->pending_note_count; n++)
            pfx_note_off(inst, tr, tr->pending_notes[n]);
        tr->note_active        = 0;
        tr->pending_note_count = 0;
    }
}

/* ---- a note held across a song section -----------------------------------
 *
 * A note is one note, stored in the section it started in. At a boundary the
 * song crosses by itself the track's sounding notes move from play_pending to
 * this list with their remaining gate, and their note-off goes out on time.
 * pfx_note_off could not simply be called there: it queues the off for the end
 * of the gate, and the next note-on on the track drains that queue (delay
 * retrigger), so the note ended at the boundary whenever the next section
 * played on its first step.
 *
 * Whatever silences the track (silence_track_notes_v2) silences this list. */

/* End one carried note NOW. From outside the tick loop a Move voice is only
 * released by a note-off render sends, so it goes through the queue, due at
 * once (see silence_track_from_set_param). */
static void song_carry_end(seq8_instance_t *inst, seq8_track_t *tr, uint8_t pitch, uint8_t lane) {
    play_fx_t *fx = &tr->pfx;
    pfx_active_t *an = &fx->active_notes[pitch & 0x7F];
    if (lane != 0xFF) {
        drum_pfx_note_off_imm(inst, tr, &tr->drum_lane_pfx[lane], pitch);
    } else if (!inst->in_tick && !post_takes(inst, tr) && an->active
               && fx->event_count + (int)an->gen_count * (1 + (int)an->stored_repeat_count) < MAX_PFX_EVENTS
               && midi_dest_resolve(fx->route, fx->slot, fx->midi_to).route == ROUTE_MOVE) {
        an->gate_override_smp = (fx->sample_counter > an->on_time ? fx->sample_counter - an->on_time : 0) + 1;
        pfx_note_off(inst, tr, pitch);
    } else {
        pfx_note_off_imm(inst, tr, pitch);
    }
}

/* (a note of a BAKED region, or one ringing out of one, is not keyed by the
 * clip note it came from: song_carry_end_out matches those by what sounds) */
static void song_carry_end_pitch(seq8_instance_t *inst, seq8_track_t *tr, uint8_t pitch) {
    int c;
    for (c = 0; c < (int)tr->carry_count; c++) {
        if (tr->carry[c].lane_idx != 0xFF || tr->carry[c].pitch != pitch) continue;
        if (!tr->pfx.active_notes[pitch & 0x7F].skey) continue;   /* (keyed on its sound: song_carry_end_out) */
        tr->carry[c] = tr->carry[--tr->carry_count];
        song_carry_end(inst, tr, pitch, 0xFF);
        return;
    }
}

/* A carried note and a new one where either's key is not known (a baked
 * copy's note keyed on what it sounds: pfx_active_t.skey 0). Between notes
 * whose keys are known, a carried note ends when its key strikes again
 * (song_carry_end_pitch), as live; here the key is gone, so the carried note
 * ends when the new one sounds a pitch it is sounding (the same clip on both
 * sides of an edge, the case that ends a carry). */
static void song_carry_end_out(seq8_instance_t *inst, seq8_track_t *tr, const uint8_t *gen, int gc, uint16_t skey) {
    const int baked = song_track_baked(inst, (int)(tr - inst->tracks));
    for (int c = 0; c < (int)tr->carry_count; c++) {
        if (tr->carry[c].lane_idx != 0xFF || !(baked || tr->carry[c].baked)) continue;
        const uint8_t key = tr->carry[c].pitch;
        const pfx_active_t *an = &tr->pfx.active_notes[key & 0x7F];
        int hit = 0;
        if (an->active && an->skey && skey) continue;   /* (both keyed: song_carry_end_pitch, as live) */
        for (int i = 0; an->active && i < an->gen_count && !hit; i++)
            for (int k = 0; k < gc && !hit; k++) hit = an->gen_notes[i] == gen[k];
        if (!hit) continue;
        tr->carry[c] = tr->carry[--tr->carry_count];
        song_carry_end(inst, tr, key, 0xFF);
        c--;
    }
}
/* ...and one carried across such an edge that the new note did not end by
 * its sound, but whose KEY the new note shares (a baked note's key is what it
 * sounds, a live one's is before NOTE FX: the same number, two different
 * notes): its record moves to a free key — its own sounding pitch, else the
 * highest free — and it rings on, as it did. Playback's retrigger guard is
 * keyed on the new note's key and would cut it. */
static void song_carry_rekey(seq8_instance_t *inst, seq8_track_t *tr, uint8_t key) {
    const int baked = song_track_baked(inst, (int)(tr - inst->tracks));
    play_fx_t *fx = &tr->pfx;
    pfx_active_t *an = &fx->active_notes[key & 0x7F];
    for (int c = 0; c < (int)tr->carry_count; c++) {
        if (tr->carry[c].lane_idx != 0xFF || tr->carry[c].pitch != key || !(baked || tr->carry[c].baked)) continue;
        if (!an->active) return;
        int k = an->gen_count > 0 ? an->gen_notes[0] & 0x7F : -1;
        if (k < 0 || k == (key & 0x7F) || fx->active_notes[k].active)
            for (k = 127; k >= 0 && (k == (key & 0x7F) || fx->active_notes[k].active); k--) {}
        if (k < 0) return;                         /* (every key sounding: the guard decides, as before) */
        fx->active_notes[k] = *an;
        an->active = 0;
        tr->carry[c].pitch = (uint8_t)k;
        return;
    }
}
/* ...a drum lane's whose lane is not known (a baked copy's note without its
 * pad: one loaded from an older file): by its note */
static void song_carry_end_note(seq8_instance_t *inst, seq8_track_t *tr, uint8_t pitch) {
    const int baked = song_track_baked(inst, (int)(tr - inst->tracks));
    for (int c = 0; c < (int)tr->carry_count; c++) {
        if (tr->carry[c].lane_idx == 0xFF || !(baked || tr->carry[c].baked) || tr->carry[c].pitch != pitch) continue;
        if (tr->drum_lane_pfx[tr->carry[c].lane_idx].active_note.skey) continue;   /* (its lane known: song_drum_lane_ends) */
        const uint8_t lane = tr->carry[c].lane_idx;
        tr->carry[c] = tr->carry[--tr->carry_count];
        song_carry_end(inst, tr, pitch, lane);
        c--;
    }
}

/* A drum hit on the lane keyed `skey` (0x100 | the lane it plays on, live:
 * its own lane; on a written-in copy, the lane its regions played it on,
 * FL_PAD_KEY) on the track's lane pfx px: as live, every note that lane
 * still has sounding — carried from a section before, or on another of the
 * copy's lanes (the same lane, another note) — ends now; and a note of
 * another lane's in px's own record (carried into a copy whose lane for
 * another note sits there) moves to a free record and rings on. */
static void song_drum_lane_ends(seq8_instance_t *inst, seq8_track_t *tr, drum_pfx_t *px, uint16_t skey, uint8_t pitch) {
    const int me = (int)(px - tr->drum_lane_pfx);
    for (int l = 0; l < DRUM_LANES; l++) {
        drum_pfx_t *q = &tr->drum_lane_pfx[l];
        if (l != me && !q->active_note.active && q->active_note.skey == skey && q->event_count) {
            /* its note already let go, a note-off of this hit's pitch still
             * queued (the lane's Gate is longer): it comes now, as the lane's
             * own next hit brings it forward (drum_pfx_note_on) */
            const uint64_t now = q->sample_counter;
            const uint64_t sounds = now + ((inst->emit_bypass_swing || inst->in_queue_drain) ? 0 : groove_park_now(inst, (int)px->track_idx));
            pfx_offs_before(q->events, &q->event_count, tr->channel, pitch, sounds);
            if (sounds <= now && !inst->in_queue_drain) drum_pfx_q_fire(q, now);
            continue;
        }
        if (l == me || !q->active_note.active || q->active_note.skey != skey) continue;
        for (int c = 0; c < (int)tr->carry_count; c++)
            if (tr->carry[c].lane_idx == l) { tr->carry[c] = tr->carry[--tr->carry_count]; c--; }
        for (int pp = 0; pp < (int)tr->play_pending_count; pp++)
            if (tr->play_pending[pp].lane_idx == l) { tr->play_pending[pp] = tr->play_pending[--tr->play_pending_count]; pp--; }
        drum_pfx_note_off_imm(inst, tr, q, q->active_note.gen_notes[0]);
    }
    pfx_active_t *an = &px->active_note;
    if (an->active && an->skey == skey) {          /* its own lane's carried note: the hit ends it (its guard) */
        for (int c = 0; c < (int)tr->carry_count; c++)
            if (tr->carry[c].lane_idx == me) { tr->carry[c] = tr->carry[--tr->carry_count]; c--; }
        return;
    }
    if (!an->active || !an->skey) return;
    const drum_clip_t *dc = tr->drum_clips[tr->active_clip];
    for (int m = DRUM_LANES - 1; m >= 0; m--) {
        if (m == me || tr->drum_lane_pfx[m].active_note.active || (dc && dl_owned(dc, m))) continue;
        int busy = 0;
        for (int c = 0; c < (int)tr->carry_count; c++) busy |= tr->carry[c].lane_idx == m;
        for (int pp = 0; pp < (int)tr->play_pending_count; pp++) busy |= tr->play_pending[pp].lane_idx == m;
        if (busy) continue;
        tr->drum_lane_pfx[m].active_note = *an;
        an->active = 0;
        for (int c = 0; c < (int)tr->carry_count; c++) if (tr->carry[c].lane_idx == me) tr->carry[c].lane_idx = (uint8_t)m;
        for (int pp = 0; pp < (int)tr->play_pending_count; pp++) if (tr->play_pending[pp].lane_idx == me) tr->play_pending[pp].lane_idx = (uint8_t)m;
        return;
    }
}

/* A lane sounds one note at a time, so a new hit on it ends the carried one,
 * whatever its pitch. */
static void song_carry_end_lane(seq8_instance_t *inst, seq8_track_t *tr, uint8_t lane) {
    int c;
    if (song_track_baked(inst, (int)(tr - inst->tracks))) return;   /* (song_carry_end_note) */
    for (c = 0; c < (int)tr->carry_count; c++) {
        if (tr->carry[c].lane_idx != lane || tr->carry[c].baked) continue;
        {
            uint8_t pitch = tr->carry[c].pitch;
            tr->carry[c] = tr->carry[--tr->carry_count];
            song_carry_end(inst, tr, pitch, lane);
        }
        return;
    }
}

static void song_carry_silence(seq8_instance_t *inst, seq8_track_t *tr) {
    while (tr->carry_count) {
        uint8_t i = --tr->carry_count;
        song_carry_end(inst, tr, tr->carry[i].pitch, tr->carry[i].lane_idx);
    }
}

/* Once per tick, where play_pending counts down: the gate's own end. */
static void song_carry_tick(seq8_instance_t *inst, seq8_track_t *tr) {
    int c;
    for (c = 0; c < (int)tr->carry_count; ) {
        if (tr->carry[c].ticks_remaining > 0) tr->carry[c].ticks_remaining--;
        if (tr->carry[c].ticks_remaining == 0) {
            uint8_t pitch = tr->carry[c].pitch, lane = tr->carry[c].lane_idx;
            tr->carry[c] = tr->carry[--tr->carry_count];
            if (lane != 0xFF) drum_pfx_note_off(inst, tr, &tr->drum_lane_pfx[lane], pitch);
            else              pfx_note_off(inst, tr, pitch);
        } else {
            c++;
        }
    }
}

/* Cut off what the track's clip has sounding (not what it carries). */
static void silence_track_sounding(seq8_instance_t *inst, seq8_track_t *tr) {
    int pp;
    for (pp = 0; pp < (int)tr->play_pending_count; pp++) {
        if (tr->pad_mode == PAD_MODE_DRUM && tr->play_pending[pp].lane_idx != 0xFF)
            drum_pfx_note_off(inst, tr, &tr->drum_lane_pfx[tr->play_pending[pp].lane_idx], tr->play_pending[pp].pitch);
        else
            pfx_note_off(inst, tr, tr->play_pending[pp].pitch);
    }
    tr->play_pending_count = 0;
    /* v=34 Ratchet: drop any sub-hits scheduled for the future so they
     * don't ghost-fire after silence (transport stop, clip switch, etc.) */
    tr->ratchet_pending_count = 0;
    tr->note_active = 0;
    tr->pending_note_count = 0;
    /* TRACK ARP: drop held buffer + silence sounding. */
    tarp_silence(inst, tr);
    /* SEQ ARP: drop held buffer + silence any sounding emitted note. */
    arp_silence(inst, tr);
}

/* A note the track ends at its gate: into play_pending. A full list ends the
 * note nearest its own end now to make room — a note played with no entry
 * never got its note-off. */
static void pp_push(seq8_instance_t *inst, seq8_track_t *tr, uint8_t pitch, uint8_t src_pitch, uint16_t ticks, uint8_t lane) {
    if (tr->play_pending_count >= PLAY_PENDING_MAX) {
        int pp, v = 0;
        for (pp = 1; pp < (int)tr->play_pending_count; pp++)
            if (tr->play_pending[pp].ticks_remaining < tr->play_pending[v].ticks_remaining) v = pp;
        if (tr->pad_mode == PAD_MODE_DRUM && tr->play_pending[v].lane_idx != 0xFF)
            drum_pfx_note_off(inst, tr, &tr->drum_lane_pfx[tr->play_pending[v].lane_idx], tr->play_pending[v].pitch);
        else
            pfx_note_off(inst, tr, tr->play_pending[v].pitch);
        tr->play_pending[v] = tr->play_pending[--tr->play_pending_count];
    }
    const int i = (int)tr->play_pending_count++;
    tr->play_pending[i].pitch           = pitch;
    tr->play_pending[i].src_pitch       = src_pitch;
    tr->play_pending[i].ticks_remaining = ticks;
    tr->play_pending[i].lane_idx        = lane;
    tr->note_active = 1;
}

/* A written-in copy's note of no strike (FL_PAD_OWN): out as the queue or
 * the arpeggiator sent it live — past the arpeggiator (it is what one
 * played, or an echo it never took) and every strike rule — its off when its
 * `ticks` run out (own_tick). */
static void own_send(seq8_track_t *tr, uint8_t status, uint8_t pitch, uint8_t vel) {
    const uint8_t ae = tr->pfx.arp_emitting;
    tr->pfx.arp_emitting = 1;
    pfx_send(&tr->pfx, (uint8_t)(status | tr->channel), pitch, vel);
    tr->pfx.arp_emitting = ae;
}
/* `when` (note_t.pad[0] of the copy's note, seq8_record.c): bit 7 its on was
 * queued at a block's start, (bits 5-6) + 1 blocks after its tick's — bit 4
 * its off so, (bits 2-3) + 1 blocks after its own tick's; an off sent on its
 * tick goes after (bits 0-3) of the copy's notes struck there (own_due). */
#define OWN_ONQ   0x80
#define OWN_OFFQ  0x10
static void own_queue(seq8_track_t *tr, uint8_t status, uint8_t pitch, uint8_t vel, int k) {
    pfx_q_insert(&tr->pfx, tr->pfx.sample_counter + (uint64_t)k * MOVE_FRAMES_PER_BLOCK,
                 (uint8_t)(status | tr->channel), pitch, vel, PFX_EV_BYPASS_SWING);
}
static void own_push(seq8_track_t *tr, uint8_t pitch, uint8_t vel, uint16_t ticks, uint8_t when) {
    if (tr->own_pending_count >= OWN_PENDING_MAX) {    /* (full: the one nearest its end ends now) */
        int v = 0;
        for (int i = 1; i < (int)tr->own_pending_count; i++) if (tr->own_pending[i].ticks < tr->own_pending[v].ticks) v = i;
        own_send(tr, 0x80, tr->own_pending[v].pitch, 0);
        tr->own_pending[v] = tr->own_pending[--tr->own_pending_count];
    }
    if (when & OWN_ONQ) own_queue(tr, 0x90, pitch, vel, ((when >> 5) & 3) + 1);
    else own_send(tr, 0x90, pitch, vel);
    tr->own_pending[tr->own_pending_count].pitch = pitch;
    tr->own_pending[tr->own_pending_count].ticks = ticks;
    tr->own_pending[tr->own_pending_count].when = when;
    tr->own_pending_count++;
}
/* Each tick: the counts run down. Those run out go when as many of the
 * copy's notes on the tick have been played as went out before them live
 * (own_due): before any, here. */
static void own_due(seq8_track_t *tr, int played);
static void own_tick(seq8_track_t *tr) {
    for (int i = 0; i < (int)tr->own_pending_count; i++)
        if (tr->own_pending[i].ticks > 0) tr->own_pending[i].ticks--;
    own_due(tr, 0);
}
static void own_due(seq8_track_t *tr, int played) {
    for (int i = 0; i < (int)tr->own_pending_count; ) {
        const uint8_t w = tr->own_pending[i].when;
        if (tr->own_pending[i].ticks == 0 && ((w & OWN_OFFQ) || played < 0 || (w & 15) <= played)) {
            if (w & OWN_OFFQ) own_queue(tr, 0x80, tr->own_pending[i].pitch, 0, ((w >> 2) & 3) + 1);
            else own_send(tr, 0x80, tr->own_pending[i].pitch, 0);
            tr->own_pending[i] = tr->own_pending[--tr->own_pending_count];
        } else i++;
    }
}
static void own_silence(seq8_track_t *tr) {
    while (tr->own_pending_count) own_send(tr, 0x80, tr->own_pending[--tr->own_pending_count].pitch, 0);
}

/* Cut off all sounding notes via note-centric play_pending. */
static void silence_track_notes_v2(seq8_instance_t *inst, seq8_track_t *tr) {
    if (tr->own_pending_count) own_silence(tr);
    if (tr->carry_count) song_carry_silence(inst, tr);
    silence_track_sounding(inst, tr);
}

/* A boundary the song crossed by itself: the track's notes go on sounding.
 * Under SEQ ARP they do not: the arp owns what it holds and restarts with the
 * section, so its notes end here as they always have. A list already full ends
 * the note that does not fit, at the boundary, with its note-off. */
static void song_carry_hand_off(seq8_instance_t *inst, seq8_track_t *tr) {
    int pp;
    const uint8_t baked = (uint8_t)song_track_baked(inst, (int)(tr - inst->tracks));
    if (tr->pfx.arp.style != 0 && tr->pad_mode != PAD_MODE_DRUM && !pad_mode_sampled(tr->pad_mode) && !arp_absorbs(&tr->pfx)) {
        silence_track_sounding(inst, tr);
        return;
    }
    for (pp = 0; pp < (int)tr->play_pending_count; pp++) {
        const uint8_t pitch = tr->play_pending[pp].pitch, lane = tr->play_pending[pp].lane_idx;
        if (tr->carry_count < SONG_CARRY_MAX) {
            int c = (int)tr->carry_count++;
            tr->carry[c].pitch           = pitch;
            tr->carry[c].ticks_remaining = tr->play_pending[pp].ticks_remaining;
            tr->carry[c].lane_idx        = tr->pad_mode == PAD_MODE_DRUM ? lane : 0xFF;
            tr->carry[c].baked           = baked;
        } else {
            song_carry_end(inst, tr, pitch, tr->pad_mode == PAD_MODE_DRUM ? lane : 0xFF);
        }
    }
    tr->play_pending_count = 0;
    tr->ratchet_pending_count = 0;
    tr->note_active = 0;
    tr->pending_note_count = 0;
    tarp_silence(inst, tr);
    arp_silence(inst, tr);
}

/* Start gate for step s and fire a single note ni immediately.
 * Assumes previous notes already silenced if needed.
 * Gate starts from when the FIRST note of the step fires (early-fired notes
 * carry their gate forward; later notes in the same step share the running gate).
 * This means early-fired notes sound from their fire tick through the full gate
 * duration, while positive-offset notes are slightly shorter. */
static void begin_step_note(seq8_instance_t *inst, seq8_track_t *tr,
                            clip_t *cl, uint16_t s, int ni) {
    if (!tr->note_active) {
        int eff = (int)cl->step_gate[s] * tr->pfx.gate_time / 100;
        if (eff < 1) eff = 1;
        tr->pending_gate         = (uint16_t)eff;
        tr->gate_ticks_remaining = tr->pending_gate;
        tr->note_active          = 1;
    }
    if (tr->pending_note_count < 8) {
        int pi = (int)tr->pending_note_count;
        tr->pending_notes[pi] = cl->step_notes[s][ni];
        tr->pending_note_count++;
        pfx_note_on(inst, tr, tr->pending_notes[pi], cl->step_vel[s]);
    }
}

/* LOAD-BEARING SPACING: the blank lines flanking this include are part of the
 * phase-3 re-runnable gate — the split is proven by the preprocessed TU being
 * byte-identical pre/post (`clang -E -P`). render_block must stay defined ahead
 * of the API table below (which takes its address). Do not tidy. */
/* ------------------------------------------------------------------ */
/* Groove: the note scan's passes                                       */
/* ------------------------------------------------------------------ */
/* Pass 0 is the tick itself. Each further pass is one early slot whose turn
 * it is (groove_scan_early): the scan looks `k` ticks down the clip and plays
 * what it finds there now. */
typedef struct {
    uint32_t cct;       /* the clip tick this pass plays */
    uint32_t cycle;     /* the loop cycle that tick belongs to (trig conditions) */
    uint32_t due;       /* early pass: the master tick the notes belong to */
    uint64_t park;      /* how long this pass's notes are parked */
    uint64_t saved;     /* the tick's own park, put back after the pass */
    uint8_t  saved_x;   /* ...and whether it was a note's own */
    uint8_t  early;
    uint8_t  ahead;     /* early pass: ticks between now and the notes' own tick */
    uint8_t  crossed;   /* early pass: the tick is past the loop wrap */
} groove_pass_t;

static int groove_pass(seq8_instance_t *inst, const seq8_track_t *tr, const clip_t *cl,
                       uint16_t step, uint16_t tick_in_step, int pass, groove_pass_t *p) {
    int t = (int)(tr - inst->tracks);
    const groove_t *tg = &inst->tgroove[t];
    p->saved   = inst->swing_step_delay;
    p->saved_x = inst->park_explicit;
    p->park    = groove_park_now(inst, t);
    p->cycle = (uint32_t)cl->loop_cycle;
    p->due = 0; p->early = 0; p->crossed = 0; p->ahead = 0;
    if (pass == 0) {
        p->cct = playback_audible_cct(cl, step, tick_in_step);
        /* A sequenced note's own park, not the slot's (which arps and echoes
         * use): it may be later than half a slot, and Random reaches back as
         * far as forward, so it starts that much sooner. */
        if (tg->kind == GROOVE_TABLE && inst->tick_delta > 0) {
            double spt = (double)MOVE_FRAMES_PER_BLOCK
                         * (double)inst->tick_threshold / (double)inst->tick_delta;
            p->park = (uint64_t)((double)groove_table_seq_late_fine(tg,
                                     (uint64_t)groove_master_tick(inst))
                                 * spt / (double)GROOVE_FINE + 0.5);
        }
        return 1;
    }

    /* Only a clip playing Forward can be read ahead. Every other direction
     * plays its early slots on time. */
    const groove_early_t *e = &inst->grt[t].early[pass - 1];
    uint32_t tps = cl->ticks_per_step;
    if (cl->playback_dir != 0 || tps == 0 || cl->length == 0) return 0;
    uint32_t win = (uint32_t)cl->length * tps;
    if ((uint32_t)e->k >= win) return 0;
    uint32_t pos = (uint32_t)step * tps + (uint32_t)tick_in_step + (uint32_t)e->k;
    if (pos >= (uint32_t)(cl->loop_start + cl->length) * tps) {
        /* Past the wrap: the note belongs to the NEXT pass of the loop. */
        pos -= win;
        p->crossed = 1;
        p->cycle   = (uint32_t)(uint16_t)(cl->loop_cycle + 1);
    }
    p->cct   = pos;
    p->early = 1;
    p->park  = e->delay;
    p->ahead = e->k;
    p->due   = groove_master_tick(inst) + (uint32_t)e->k;
    return 1;
}

/* What the groove does to ONE sequenced note as it is fired: how long it is
 * parked (the pass's park plus Random's roll) and what velocity it plays at.
 * A table slot with a velocity pulls the note towards it by the Velocity
 * amount; a slot with none leaves it alone. Nothing for a track whose Groove
 * is off, or for the swings. */
static uint8_t groove_note(seq8_instance_t *inst, const seq8_track_t *tr,
                           const groove_pass_t *p, uint8_t vel, uint64_t *park) {
    const groove_t *g = &inst->tgroove[tr - inst->tracks];   /* the track's own amounts */
    *park = p->park;
    if (g->kind != GROOVE_TABLE) return vel;
    uint32_t reach = groove_rand_fine(g);
    if (reach && inst->tick_delta > 0) {
        uint32_t x = inst->groove_rng;
        x ^= x << 13; x ^= x >> 17; x ^= x << 5;
        inst->groove_rng = x ? x : 1;
        double spt = (double)MOVE_FRAMES_PER_BLOCK
                     * (double)inst->tick_threshold / (double)inst->tick_delta;
        /* A note fired on its own tick although its slot reaches back before
         * it (the clip launched on top of it) has only the forward half left. */
        uint32_t span = 2u * reach;
        if (!p->early && groove_table_early_fine(g, (uint64_t)groove_master_tick(inst)) > 0)
            span = reach;
        *park += (uint64_t)((double)(x % (span + 1u)) * spt / (double)GROOVE_FINE + 0.5);
    }
    if (g->velocity && g->base && g->n_slots) {
        uint64_t tick = (uint64_t)groove_master_tick(inst) + p->ahead;
        int gv = (int)g->vel[(tick / g->base) % g->n_slots];
        if (gv > 0) {
            /* v x (1 + k x (gv/127 - 1)), k = Velocity x Amount */
            int k = (int)g->velocity * (int)g->amt;                 /* 0..10000 */
            int v = (int)vel + (int)vel * (gv - 127) * k / (127 * 10000);
            vel = (uint8_t)(v < 1 ? 1 : v > 127 ? 127 : v);
        }
    }
    return vel;
}

/* Does this pass play note `ni` of `lane` (0xFF = melodic)? An early pass
 * claims the note for the tick it belongs to; the tick itself then finds the
 * claim and stands down. A note nobody claimed — the clip launched on top of
 * it, the track was muted, the list was full — plays on its tick, on time. */
static int groove_pass_claims(seq8_instance_t *inst, seq8_track_t *tr,
                              const groove_pass_t *p, uint8_t lane, uint16_t ni) {
    if (inst->groove.kind != GROOVE_TABLE) return 1;
    uint32_t now = groove_master_tick(inst);
    int i, k = 0, found = 0;
    uint32_t want = p->early ? p->due : now;
    for (i = 0; i < (int)tr->early_tok_n; i++) {
        uint32_t ahead = tr->early_tok[i].due - now;          /* wraps for the past */
        if (ahead > (uint32_t)GROOVE_MAX_EARLY_TICKS) continue;   /* stale: drop */
        /* the clip too: a claim made in the clip that was playing says
         * nothing about the one launched over it */
        if (tr->early_tok[i].due == want && tr->early_tok[i].ni == ni
                && tr->early_tok[i].lane == lane && tr->early_tok[i].clip == tr->active_clip) {
            found = 1;
            if (!p->early) continue;                          /* the tick takes its claim */
        }
        tr->early_tok[k++] = tr->early_tok[i];
    }
    tr->early_tok_n = (uint8_t)k;
    if (!p->early) return !found;
    if (found || k >= GROOVE_TOK_MAX) return 0;
    tr->early_tok[k].due  = p->due;
    tr->early_tok[k].ni   = ni;
    tr->early_tok[k].lane = lane;
    tr->early_tok[k].clip = tr->active_clip;
    tr->early_tok_n = (uint8_t)(k + 1);
    return 1;
}

#include "seq8_render.c"

/* render_block, then the Audio tracks' sound for this block — after the
 * sequencer, so a slice hit this block starts at its frame 0, and on every one
 * of render_block's exits (stopped, count-in, ...): pads play slices stopped. */
static void render_block_audio(void *instance, int16_t *out_lr, int frames) {
    /* A save in flight watches this block (see save_render_begin). */
    const int save_watch = instance ? save_render_begin((seq8_instance_t *)instance) : -1;
    if (instance) ((seq8_instance_t *)instance)->au_tick0 = (uint64_t)((seq8_instance_t *)instance)->arp_master_tick;
    if (instance) ((seq8_instance_t *)instance)->lead_rendering = 1;
    if (instance && ((seq8_instance_t *)instance)->offline) au_offline_pump((seq8_instance_t *)instance);
    if (instance) lane_pool_pump((seq8_instance_t *)instance);   /* offline / tests only: no feeder */
    if (instance) clip_grow_apply((seq8_instance_t *)instance);   /* blocks the feeder made */
    if (instance) pa_grow_apply((seq8_instance_t *)instance);     /* ...for automation lanes */
    if (instance) song_job_step((seq8_instance_t *)instance);
    if (instance) conv_step((seq8_instance_t *)instance);   /* conversions waiting for memory */
    if (instance) cp_step((seq8_instance_t *)instance);     /* ...and Session copies */
    if (instance) bk_step((seq8_instance_t *)instance);     /* ...and a grown clip's bake */
    if (instance) ex_step((seq8_instance_t *)instance);     /* ...and the export's render */
    render_block(instance, out_lr, frames);
    if (instance) au_render((seq8_instance_t *)instance, frames);
    /* the input heard straight (Monitor On, no take: seq8_audio_rec.c) */
    if (instance && out_lr && frames > 0 && frames <= 128 && ((seq8_instance_t *)instance)->ar_dir_on) {
        const int16_t *d = ((seq8_instance_t *)instance)->ar_dir;
        int i;
        for (i = 0; i < frames * 2; i++) {
            int32_t v = (int32_t)out_lr[i] + d[i];
            out_lr[i] = (int16_t)(v > 32767 ? 32767 : v < -32768 ? -32768 : v);
        }
    }
    if (instance) ((seq8_instance_t *)instance)->lead_rendering = 0;
#ifdef SEQ8_TESTING
    if (instance && g_save_test_render_dirty) ((seq8_instance_t *)instance)->state_dirty = 1;
#endif
    if (save_watch >= 0) save_render_end((seq8_instance_t *)instance, save_watch);
}

/* The entry points that edit: each moves the save generation around the whole
 * call, so a serialization overlapping any of them is discarded. */
static void save_api_set_param(void *instance, const char *key, const char *val) {
    seq8_instance_t *inst = (seq8_instance_t *)instance;
    if (inst) save_mut_begin(inst);
    set_param(instance, key, val);
    if (inst) save_mut_end(inst);
}

static void save_api_on_midi(void *instance, const uint8_t *msg, int len, int source) {
    seq8_instance_t *inst = (seq8_instance_t *)instance;
    if (inst) save_mut_begin(inst);
    on_midi(instance, msg, len, source);
    if (inst) save_mut_end(inst);
}

void move_plugin_slot_midi_v1(void *instance, int slot, const uint8_t *msg, int len) {
    seq8_instance_t *inst = (seq8_instance_t *)instance;
    if (inst) save_mut_begin(inst);
    slot_midi_body(instance, slot, msg, len);
    if (inst) save_mut_end(inst);
}

/* ------------------------------------------------------------------ */
/* API table                                                            */
/* ------------------------------------------------------------------ */

static plugin_api_v2_t g_api = {
    .api_version      = MOVE_PLUGIN_API_VERSION_2,
    .create_instance  = create_instance,
    .destroy_instance = destroy_instance,
    .on_midi          = save_api_on_midi,
    .set_param        = save_api_set_param,
    .get_param        = get_param,
    .get_error        = get_error,
    .render_block     = render_block_audio,
};

plugin_api_v2_t *move_plugin_init_v2(const host_api_v1_t *host) {
    g_host = host;
    return &g_api;
}
