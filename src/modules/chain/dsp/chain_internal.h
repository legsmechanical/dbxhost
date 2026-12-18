/*
 * chain_internal.h — shared types and cross-TU declarations for the Signal
 * Chain DSP plugin (split out of chain_host.c, 2026-06 cleanup step 10).
 *
 * Everything marked CHAIN_INTERNAL is hidden-visibility: dsp.so's exported
 * symbol surface must stay exactly the 5 public entry points (see
 * chain_host.c) plus unified_log* — sub-plugins are dlopen'd and must never
 * be able to bind against these internals.
 */
#ifndef CHAIN_INTERNAL_H
#define CHAIN_INTERNAL_H

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <ctype.h>
#include <dlfcn.h>
#include "host/module_dlopen.h"   /* MODULE_DLOPEN_FLAGS: module code is never unmapped */
#include <dirent.h>
#include <limits.h>
#include <time.h>
#include <pthread.h>
#include <semaphore.h>
#include <sys/stat.h>
#include <unistd.h>
#include <pwd.h>
#include <malloc.h>

#include "chain_idle_tick.h"

/* Sentinel for "channel field not present in patch file".
 * Distinguishes genuine absence from the legal 0 values used by
 * receive_channel (0=All) and forward_channel (0=ch 1 internal). */
#define PATCH_CHANNEL_UNSET INT_MIN

#include "host/plugin_api_v1.h"
#include "host/audio_fx_api_v2.h"
#include "host/midi_fx_api_v1.h"
#include "host/lfo_common.h"
/* The bus trio. bus_mix.h is included for the render path AND because the
 * SLOT_BUSES / SPLIT_VOICES_MAX asserts below are stated against its ceilings
 * by name rather than as a repeated 32. */
#include "host/bus_mix.h"
#include "host/voice_send_source.h"
#include "host/bus_route.h"
#include "host/chain_key_index.h"
#include "host/json_compact.h"
#include "../../../host/unified_log.h"
#include "../../../host/shadow_constants.h"

/* Limits */
/* The patch LIBRARY an instance lists: a name and a path per file
 * (patch_entry_t), and the whole patch is parsed from its file only when it
 * is loaded, into the instance's one patch_scratch. It used to embed a full
 * patch_info_t (~250 KB of state buffers) per entry, so it was capped at 32 —
 * and a library past 32 files was cut SILENTLY to whichever 32 readdir
 * returned first, while the UI's list (shadow_ui_patches.mjs, every file)
 * kept counting them all: a pick loaded a different patch, or nothing
 * ("patch index out of range"). Raise freely; each entry is ~320 bytes. */
#define MAX_PATCHES 1024    /* Max patches in the library */
#define MAX_AUDIO_FX 4      /* Max FX loaded per active chain */

/* ⚠⚠ FORK DIVERGENCE — A BUS CHAIN HAS ITS OWN CAP, AND IT IS NOT MAX_AUDIO_FX.
 *
 * Upstream sizes a bus's insert chain with MAX_AUDIO_FX, which is 8 there and 4
 * here. Josh ruled a module may ship a bus of up to 8 effects ("give them more
 * room") — a fork truncating at 4 would silently drop what a module declared.
 *
 * Raising MAX_AUDIO_FX 4 -> 8 to get that would ALSO widen every SLOT chain,
 * and 60 sites across 8 files (davebox included) spell out `fx4` by hand, plus
 * 14 static arrays x 8 slots of memory. That is exactly the trap CLAUDE.md
 * warns about ("any change to FX-block handling must be checked at fx3/fx4
 * too"). Buses do not exist here yet, so the NEW chains get their own cap and
 * none of those 60 sites move.
 *
 * So: BUS_FX_SLOTS sizes anything belonging to a BUS; MAX_AUDIO_FX keeps
 * sizing the slot's own chain. Do not collapse them back into one name without
 * deciding the separate, undecided question of whether a slot chain goes to 8.
 * src/shared/bus_model.mjs carries the JS copy as BUS_FX_SLOTS and
 * test_bus_model.sh fails on drift between the two. */
#define BUS_FX_SLOTS 8

/* Buses a slot can hold, BESIDE Main. Main is bus 0 and is implicit: it is
 * never created or deleted, holds every voice not assigned elsewhere, and its
 * insert chain IS the slot's existing main chain. So a slot holds up to
 * SLOT_BUSES + 1 mixing destinations.
 *
 * Raising this is a one-line change HERE and a matching one in
 * src/shared/bus_model.mjs; test_bus_model.sh fails on drift between the two.
 * All "bus<N>:" key routing goes through bus_route.h with this passed in as
 * bus_count, and every loop over buses is bounded by this name. Read out of
 * this line by tests/host/test_bus_route.sh and by tests/host/Makefile. The
 * bitmask in bus_mix_active_mask is a uint32_t, so 32 is the hard ceiling.
 *
 * ⚠ IT IS NOT FREE, and the cost is not the audio buffers (512 bytes each, on
 * demand). It is bus_config_t, embedded SLOT_BUSES times in patch_info_t, which
 * is embedded MAX_PATCHES times in chain_instance_t — see the MAX_PATCHES
 * warning above, which this compounds.
 *
 * MEASURED for this fork, aarch64, -O3, via sizes emitted as linker symbols by
 * the cross-compiler (so these are the TARGET ABI's numbers, not the host's):
 *
 *     bus_config_t          9,844 B
 *     patch_info_t        168,504 -> 247,264 B   (+76.9 KB)
 *     chain_instance_t     12.85  ->  15.36 MB   (+2.50 MB, x4 slots = +10.0 MB)
 *
 * ⭑ IT COSTS NO STACK AT ALL HERE, and that is a real difference from upstream
 * rather than luck. Upstream's copy of this warning says the SPI callback's
 * frame grows with it, because THERE v2_set_param's load_file route holds a
 * patch_info_t local. THIS FORK ALREADY MOVED THAT TO THE HEAP, deliberately —
 * see the "Heap, not stack" comment at chain_host.c's load_file route. Verified
 * with -fstack-usage across every chain TU: no frame moved by a single byte
 * between the pre-bus tree and this one, and chain_bus.c's own largest frame is
 * 832 B.
 *
 * So re-measure the HEAP before raising this again; the stack is not the
 * constraint in this tree. (⚠ Unrelated and pre-existing: the largest frame in
 * the chain DSP is chain_mod_refresh_target_param_cache at ~1.11 MB — see the
 * worklog.) */
#define SLOT_BUSES 8
_Static_assert(SLOT_BUSES > 0 && SLOT_BUSES <= BUS_MIX_MAX_BUSES,
               "SLOT_BUSES must fit bus_mix_active_mask's uint32_t");

/* Voices a module can declare, and how long an id may be. Hoisted this far up
 * because BOTH bus_config_t (the patch-file form) and slot_bus_t (the runtime
 * form) store the ids of the voices assigned to a bus. They describe
 * chain_instance_t::synth_split_voice_ids, where the meaning of the index is
 * documented — the index IS the render-buffer index, which is why a rejected
 * id keeps its slot as a hole rather than being compacted away. */
#define SPLIT_VOICES_MAX 32
#define SPLIT_VOICE_ID_LEN 32
_Static_assert(SPLIT_VOICES_MAX <= BUS_MIX_MAX_VOICES,
               "SPLIT_VOICES_MAX must fit bus_mix_solo_mask's uint32_t");

#define MAX_MIDI_FX 2       /* Max native MIDI FX modules per chain */
#define CHAIN_PRE_DELAY_MAX 32  /* Pre-mode inject-delay buffer: one clock's output */
#define MAX_PATH_LEN 256
#define MAX_NAME_LEN 64

/* Optional file-based debug tracing for chain parsing/preset save diagnostics. */
#define CHAIN_DEBUG_FLAG_PATH SCHWUNG_INSTALL_DIR "/chain_debug_on"
#define CHAIN_DEBUG_LOG_PATH SCHWUNG_INSTALL_DIR "/chain_debug.log"
/* MOVE_SETTINGS_JSON_PATH / CLOCK_SETTINGS_MAX_BYTES moved to host/move_clock_setting.h
 * (2026-09-05): the chain no longer reads the file — the host worker does. */
#define CLOCK_SETTINGS_REFRESH_MS 1000
#define CLOCK_TICK_STALE_MS 750

/* MIDI input filter */
typedef enum {
    MIDI_INPUT_ANY = 0,
    MIDI_INPUT_PADS,
    MIDI_INPUT_EXTERNAL
} midi_input_t;

#define SAMPLE_RATE 44100
#define FRAMES_PER_BLOCK 128
#define MOVE_STEP_NOTE_MIN 16
#define MOVE_STEP_NOTE_MAX 31
#define MOVE_PAD_NOTE_MIN 68

/* Knob mapping constants */
#define MAX_KNOB_MAPPINGS 8
#define KNOB_CC_START 71
#define KNOB_CC_END 78
#define KNOB_ABS_CC_START 102
#define KNOB_ABS_CC_END 109
#define KNOB_STEP_FLOAT 0.0015f /* Base step for floats (~600 clicks for 0-1 at min speed) */
#define KNOB_STEP_INT 1        /* Base step for int params */

/* Knob acceleration settings */
#define KNOB_ACCEL_MIN_MULT 1    /* Multiplier for slow turns */
#define KNOB_ACCEL_MAX_MULT 4    /* Multiplier for fast turns (floats) */
#define KNOB_ACCEL_MAX_MULT_INT 2 /* Multiplier for fast turns (ints) */
#define KNOB_ACCEL_ENUM_MULT 1   /* Enums: always step by 1 (no acceleration) */
#define KNOB_ACCEL_SLOW_MS 250   /* Slower than this = min multiplier */
#define KNOB_ACCEL_FAST_MS 50    /* Faster than this = max multiplier */

/* Knob mapping types */
typedef enum {
    KNOB_TYPE_FLOAT = 0,
    KNOB_TYPE_INT = 1,
    KNOB_TYPE_ENUM = 2
} knob_type_t;

/* Knob mapping structure */
typedef struct {
    int cc;              /* CC number (71-78 for knobs 1-8) */
    char target[16];     /* Component: "synth", "fx1", "fx2", "midi_fx" */
    char param[32];      /* Parameter key (lookup metadata in chain_params) */
    float current_value; /* Current value only */
} knob_mapping_t;

/* A CHILD LEVEL'S KEY TEMPLATE -- how a module that declares a rack of
 * instances once (32 pads, `pad{index}_{key}`) names each instance's
 * parameters. The same rule src/shared/param_pages/child_key.mjs resolves on
 * the UI side, so a key the editor writes is a key the chain can type.
 * (Ported from upstream #553.) */
#define CHAIN_CHILD_TMPL_MAX 4
typedef struct {
    char tmpl[48];          /* child_key_template, or "<child_prefix>{index}_{key}" */
    int  base;              /* child_index_base */
    int  count;             /* child_count */
    int  digits;            /* child_index_digits, 0 = unpadded */
} chain_child_tmpl_t;
#define CHAIN_PARAM_ALIAS_MAX 32   /* instance keys remembered per position */
/* One position's templates, plus the instance keys already resolved through
 * them. An alias remembers its BASE key and is re-checked on every hit, so a
 * parameter table replaced underneath it (a reload, the runtime chain_params
 * refresh, an fx:move) can only cost a re-resolve, never a wrong answer. A
 * VALUE type -- no pointers -- so the fx copies permute with their positions
 * like fx_param_counts does, and so it must stay within CHAIN_PERM_MAX_ELEM
 * (asserted in chain_reorder.c): a bigger element makes the permute REFUSE,
 * i.e. every fx:move silently does nothing. */
typedef struct {
    chain_child_tmpl_t tmpl[CHAIN_CHILD_TMPL_MAX];
    int ntmpl;
    struct { char key[40]; uint32_t base_hash; int idx; } alias[CHAIN_PARAM_ALIAS_MAX];
    int nalias, next_evict;   /* full: a ring, oldest out */
} chain_child_keys_t;

/* Chain parameter info from module.json */
#define MAX_CHAIN_PARAMS 256
/* The ui_hierarchy JSON cache size. Upstream's name for the 65536 this file
 * already spells as a literal at the two slot-chain caches; named here because
 * a bus allocates its copies PER OCCUPIED POSITION and must size them from one
 * place. Do not re-spell it. */
#define CHAIN_UI_HIERARCHY_LEN 65536

#define MAX_ENUM_OPTIONS 128
typedef struct {
    char key[32];           /* Parameter key (e.g., "preset", "decay") */
    char name[64];          /* Display name */
    knob_type_t type;       /* Parameter type: FLOAT, INT, or ENUM */
    float min_val;          /* Minimum value */
    float max_val;          /* Maximum value (or -1 if dynamic via max_param) */
    float default_val;      /* Default value */
    char max_param[32];     /* Dynamic max param key (e.g., "preset_count") */
    char unit[16];          /* Unit suffix (e.g., "Hz", "dB", "%") */
    char display_format[16]; /* Display format hint (e.g., "%.2f", "%d") */
    float step;             /* Step size for UI increments */
    char options[MAX_ENUM_OPTIONS][32];  /* Enum options (if type is ENUM) */
    int option_count;       /* Number of enum options */
} chain_param_info_t;

#define MAX_MOD_TARGETS 32
#define MAX_MOD_SOURCES_PER_TARGET 8
#define MOD_PARAM_CACHE_REFRESH_MS 250
#define MOD_FLOAT_CHANGE_EPSILON 0.000001f
#define MOD_INT_ENUM_MIN_INTERVAL_MS 50

typedef struct mod_source_contribution {
    int active;
    char source_id[32];
    float contribution;
} mod_source_contribution_t;

/* Runtime modulation target state (non-destructive overlay). */
typedef struct mod_target_state {
    int active;
    int enabled;
    char target[16];
    char param[32];
    float base_value;
    mod_source_contribution_t sources[MAX_MOD_SOURCES_PER_TARGET];
    float effective_value;
    float last_applied_value;
    uint64_t last_applied_ms;
    int has_last_applied;
    float min_val;
    float max_val;
    knob_type_t type;
} mod_target_state_t;

#define MOVE_PAD_NOTE_MAX 99

/* MIDI FX parameter storage (key-value pairs for flexible configuration) */
#define MAX_MIDI_FX_PARAMS 8
typedef struct {
    char key[32];
    char val[32];
} midi_fx_param_t;

/* State storage size for FX plugins */
/* State-blob capacity. ⚠ The parser DROPS a state object wholesale when it
 * exceeds the cap — it never truncates (a truncated JSON blob would be worse:
 * the module would parse a prefix and restore half a config). So the cap must
 * comfortably exceed the largest state a module actually emits AS WRITTEN in
 * the file: the host's autosave pretty-prints, which inflates a state object
 * by ~1.6x over its compact form. A 32-voice module's ~11.5 KB compact state
 * arrived here as 18.7 KB on disk and was silently dropped by the old 16 KB
 * synth cap — the module then booted at defaults and the next autosave
 * overwrote the good file, destroying the evidence (hardware, 2026-08-06).
 *
 * The synth cap matches the 64 KB param-value transport (shadow_param_t
 * value[65536]) — nothing larger can round-trip through get_param("state")
 * anyway. Memory cost is bounded by patches[MAX_PATCHES] per instance and was
 * accepted deliberately; see the comment at MAX_PATCHES. Every drop is logged
 * unconditionally — see chain_patch.c. */
#define MAX_FX_STATE_LEN 16384


/* MIDI FX configuration (module + params + state) */
typedef struct {
    char module[MAX_NAME_LEN];
    midi_fx_param_t params[MAX_MIDI_FX_PARAMS];
    int param_count;
    char state[MAX_FX_STATE_LEN];  /* JSON state for MIDI FX plugin */
} midi_fx_config_t;

/* Audio FX configuration (module + params + state) */
typedef struct {
    char module[MAX_NAME_LEN];
    midi_fx_param_t params[MAX_MIDI_FX_PARAMS];  /* Reuse param struct */
    int param_count;
    char state[MAX_FX_STATE_LEN];  /* JSON state for audio FX plugin */
    int slot;                      /* the position it was saved from (0-based), or -1 when the
                                    * file names none: then it takes the next position, as files
                                    * written before positions were saved always did */
} audio_fx_config_t;

/*
 * How much opaque state ONE BUS FX POSITION may carry in a patch file, and why
 * it is a thousandth of MAX_FX_STATE_LEN rather than the same number.
 *
 * ⚠ Upstream's version of this note says a patch_info_t is a STACK local in
 * v2_set_param's "load_file" route. It is NOT in this fork — that allocation is
 * on the heap on purpose (see chain_host.c's load_file route), so the stack
 * argument for a small cap does not apply here. The HEAP argument does, and it
 * is the larger one anyway.
 *
 * chain_instance_t embeds
 * patch_info_t patches[MAX_PATCHES], so every byte bus_config_t grows is
 * multiplied by 32 and lives on the heap for the life of the slot: a MEASURED
 * +76.9 KB of bus config per patch is +2.50 MB per chain instance and ~10 MB
 * across four slots, on top of what patches[] already costs (see the
 * MAX_PATCHES warning at the top of this file). At MAX_FX_STATE_LEN it would
 * have been ~16 MB per slot. Anyone raising this number must re-check that
 * multiplier.
 *
 * It is not a truncation: v2_parse_patch_file drops a state that does not fit
 * and the field is left empty, so an over-long bus FX state comes back at the
 * plugin's defaults rather than as a half-parsed string. The whole patch file
 * is capped anyway, so a full-size state per bus position could never have
 * been stored.
 */
#define MAX_BUS_FX_STATE_LEN 1024

/* One bus FX position as it is stored in a patch file. */
typedef struct {
    char module[MAX_NAME_LEN];
    int  bypassed;
    char state[MAX_BUS_FX_STATE_LEN];
} bus_fx_config_t;

/*
 * One bus as it is stored in a patch file.
 *
 * `present` is not redundant with a name or an FX count: an EMPTY bus that the
 * user created is a different thing from a bus the file never mentioned, and
 * only the first should be re-created (and re-allocated) on load.
 *
 * Voices are stored as IDS. See bus_voice_apply.h for why, and for what
 * happens to one that no longer resolves.
 */
typedef struct {
    int  present;
    char name[MAX_NAME_LEN];
    char voice_ids[SPLIT_VOICES_MAX][SPLIT_VOICE_ID_LEN];
    int  voice_id_count;
    int  sends[BUS_MIX_SENDS];
    /* BUS_FX_SLOTS, not MAX_AUDIO_FX — a bus chain has its own cap here; see
     * the divergence note at BUS_FX_SLOTS. */
    bus_fx_config_t fx[BUS_FX_SLOTS];
    int  fx_count;
} bus_config_t;

/* Synth state storage size - Surge XT needs ~8KB+ when pretty-printed with indent */
#define MAX_SYNTH_STATE_LEN 65536

/* LFO types, shapes, divisions, and waveform computation from lfo_common.h */

/* Patch info */
typedef struct {
    char name[MAX_NAME_LEN];
    char path[MAX_PATH_LEN];
    char synth_module[MAX_NAME_LEN];
    int synth_preset;
    char synth_state[MAX_SYNTH_STATE_LEN];  /* JSON state for synth plugin */
    char midi_source_module[MAX_NAME_LEN];
    audio_fx_config_t audio_fx[MAX_AUDIO_FX];  /* Now includes params */
    int audio_fx_count;
    midi_fx_config_t midi_fx[MAX_MIDI_FX];      /* Native MIDI FX with params */
    int midi_fx_count;
    midi_input_t midi_input;
    knob_mapping_t knob_mappings[MAX_KNOB_MAPPINGS];
    int knob_mapping_count;
    int receive_channel;   /* PATCH_CHANNEL_UNSET=absent, 0=All, 1-16=specific channel */
    int forward_channel;   /* PATCH_CHANNEL_UNSET=absent, -2=passthrough, -1=auto, 0-15=channel */
    int midi_fx_pre_mode;  /* 0 = Post (default), 1 = Pre (additive inject to Move MIDI_IN) */
    int midi_fx_to_host;   /* 0 = off (default), 1 = generated MIDI FX output also goes to the host's sink */
    int midi_fx_host_route; /* 0 = off (default), 1 = ALL MIDI FX output goes to the host's sink, none to the synth */
    lfo_state_t lfos[LFO_COUNT];  /* LFO configuration */
    bus_config_t buses[SLOT_BUSES];
    int main_sends[BUS_MIX_SENDS];
    /*
     * NO PER-VOICE SENDS HERE. They were a `voice_sends` array in this document
     * for as long as the HOST owned them; the MODULE owns them now (its own
     * pages, its own params — voice_send_source.h) and they are saved inside
     * the synth's opaque `state` blob, which this document already carries. A
     * second copy would be a second source of truth, and the loser of that race
     * is whichever one the user last touched.
     */
} patch_info_t;

/* One library patch, as listed (see MAX_PATCHES). */
typedef struct {
    char name[MAX_NAME_LEN];
    char path[MAX_PATH_LEN];
} patch_entry_t;

/* ============================================================================
 * Parameter Smoothing (to avoid zipper noise on knob changes)
 * ============================================================================ */

#define MAX_SMOOTH_PARAMS 16
#define SMOOTH_COEFF 0.15f  /* Smoothing coefficient per block (~5ms at 128 frames/44100Hz) */

typedef struct {
    char key[MAX_NAME_LEN];
    float target;
    float current;
    int active;
} smooth_param_t;

typedef struct {
    smooth_param_t params[MAX_SMOOTH_PARAMS];
    int count;
} param_smoother_t;

/* LFO engine: shapes, divisions, and waveform computation now in lfo_common.h */

/* ============================================================================
 * V2 Instance-Based API
 * ============================================================================ */

/* Capacity of a bus buffer, in int16_t samples (stereo interleaved). This is
 * the ONE name both sides of the allocation gap must read: the render path
 * below sizes every memset/memcpy through bus buffers off this macro, and
 * Task 5's allocator (not yet written — see the TODO on `buf` below) MUST
 * allocate exactly this many samples per bus. Changing FRAMES_PER_BLOCK
 * changes this too, automatically, so the two can never drift apart the way
 * a repeated comment could. */
#define BUS_BUF_SAMPLES (FRAMES_PER_BLOCK * 2)

/*
 * One of a slot's SLOT_BUSES sub-mixes: a buffer the synth renders a subset of
 * its voices into, plus that bus's own insert chain.
 *
 * `buf` is allocated ON DEMAND (off the RT thread) and is NULL until then, so
 * a NULL buffer is the normal resting state and not an error — bus_mix_target
 * routes the bus's voices to the main buffer while it is NULL, which is why a
 * bus can be configured before it is allocated without ever dropping audio.
 */
typedef struct {
    /* Written by the RT thread ONLY. The render path's "does this bus exist"
     * test is `buf != NULL`, not this — buf is the one that fails safe, since
     * a bus awaiting its buffer routes through Main. Do not start branching on
     * in_use in the render path: it is written without a release and would
     * become a second, unsynchronised cross-thread signal.
     *
     * THE WORKER DOES READ IT, in exactly two places, and both are the
     * allocation decision rather than an audio one: chain_bus_worker_reconcile
     * allocates `buf` only while in_use, and bus_post_work asks it whether a
     * bus that has never existed is worth starting a thread for. A stale read
     * there costs one wasted (idempotent) pass or one deferred allocation the
     * next request retries — never a pointer the render path can follow. */
    int   in_use;
    char  name[MAX_NAME_LEN];
    /* BUS_BUF_SAMPLES int16_t's (stereo interleaved) when non-NULL. The
     * allocator (Task 5, not yet written) MUST size this buffer with the
     * BUS_BUF_SAMPLES macro above, not a repeated literal or a voice-count-
     * derived size — the render path in v2_render_block sizes every
     * memset/memcpy through it against that same name, on the SPI callback,
     * with no bounds check of its own. A mismatch is a silent heap overflow
     * on the realtime thread.
     *
     * Allocated by chain_bus_worker_fn (chain_host.c) and published here with
     * an __ATOMIC_RELEASE store; v2_render_block's snapshot loop reads it with
     * a matching __ATOMIC_ACQUIRE load. Freed in chain_bus_release_all, after
     * the worker has been joined. */
    int16_t *buf;
    void *fx_handles[BUS_FX_SLOTS];
    audio_fx_api_v2_t *fx_plugins_v2[BUS_FX_SLOTS];
    void *fx_instances[BUS_FX_SLOTS];
    /* RT-OWNED. The worker never writes these, so the render path and
     * get_param read them with no gate at all. */
    int   fx_bypassed[BUS_FX_SLOTS];

    /* WORKER-OWNED, PUBLISHED UNDER fx_ready. Everything from here to
     * current_fx_modules is written by chain_bus_worker_fn and must only be
     * read after an ACQUIRE load of fx_ready returns non-zero — see the gate's
     * own comment below. */
    int   fx_count;
    char  current_fx_modules[BUS_FX_SLOTS][MAX_NAME_LEN];
    /*
     * Per-position metadata, allocated PER OCCUPIED POSITION and only by the
     * worker.
     *
     * Not eagerly for all BUS_FX_SLOTS positions the way the main chain's are
     * (chain_alloc_position_storage): one chain_param_info_t table is ~1.1 MB
     * and one ui_hierarchy cache 64 KB, so eager allocation would cost
     * ~9.1 MB per bus, ~36 MB per slot and ~145 MB across four slots — for
     * positions that are almost always empty. A bus therefore costs metadata
     * only for the FX it actually holds.
     */
    chain_param_info_t *fx_params[BUS_FX_SLOTS];
    int   fx_param_counts[BUS_FX_SLOTS];
    char *fx_ui_hierarchy[BUS_FX_SLOTS];          /* CHAIN_UI_HIERARCHY_LEN each */
    /*
     * THE SECOND GATE, and it is not optional.
     *
     * `buf`'s RELEASE/ACQUIRE pair covers `buf` AND NOTHING ELSE: the fields
     * above are written by the worker AFTER buf is published, so buf's acquire
     * cannot order them. This one covers them, and it is READ THROUGH
     * bus_fx_ready() — never as a boolean.
     *
     * IT HOLDS A SEQUENCE NUMBER, NOT A FLAG: the value the worker publishes is
     * the fx_req_seq it started that pass from, and the gate is open only while
     * that equals the seq the RT thread is currently asking for. 0 is "nothing
     * has ever been published" and is never a valid seq (see bus_request_work).
     *
     * A BOOLEAN WAS WRONG, and not subtly. It made the RT side's "close the
     * gate" a store to THIS field and the worker's "open it" a store to it
     * guarded by a separate load of fx_req_seq — a check-then-act across two
     * atomics, on a SCHED_OTHER thread that can be preempted between them for a
     * full quantum. A worker that had passed the check, then lost the CPU while
     * the RT thread cleared the flag and bumped the seq, resurrected the
     * cleared gate on resume. The render path then read "ready" for a chain the
     * worker was about to rebuild, and called process_block() on an instance
     * bus_unload_fx was destroy_instance()-ing and dlclose()-ing: a
     * use-after-free plus a call into an unmapped text segment, on the SPI
     * callback.
     *
     * Publishing the SEQUENCE removes the two-step. A stale publish writes an
     * OLD number, which cannot equal the outstanding one, so the gate stays
     * shut without the two threads having to agree about a boolean — and the RT
     * side closes it by bumping fx_req_seq alone, writing nothing here at all.
     */
    unsigned fx_ready;
    /*
     * Bumped by the RT thread before every post; read by the worker at the
     * start of a pass and published back into fx_ready at the end of it.
     *
     * The RT thread is its only writer, and it is the same thread as the render
     * path, so between a bump and a read of the gate no bump can have been
     * lost. Skips 0 on wrap so that value keeps meaning "never published".
     */
    unsigned fx_req_seq;

    /* --- RT-OWNED REQUEST SIDE. The SHAPE the user asked for, which is also
     * what get_param and serialization answer from: it is never written by the
     * worker, so reading it needs no gate and cannot tear. --- */
    char  fx_request[BUS_FX_SLOTS][MAX_NAME_LEN];
    /*
     * Opaque plugin state staged for the worker to apply after it creates an
     * instance. Set only by a patch load; a live edit goes straight to the
     * plugin. Consumed (and cleared) by the worker.
     *
     * WHAT KEEPS A TORN READ FROM BEING A CRASH is not the seq bump — that only
     * stops a torn value being PUBLISHED READY, it does not stop the worker
     * being handed one. It is that fx_state_request[k][MAX_BUS_FX_STATE_LEN-1]
     * is zero at construction and is NEVER WRITTEN NON-ZERO: every strncpy into
     * this array is bounded to N-1 and every path re-writes that last byte to
     * '\0'. So a read racing a write is always NUL-terminated within bounds.
     * The plugin gets garbage JSON and falls back to its defaults; it cannot
     * over-read. Any future writer here must preserve that invariant.
     */
    char  fx_state_request[BUS_FX_SLOTS][MAX_BUS_FX_STATE_LEN];
    int   fx_state_pending[BUS_FX_SLOTS];
    /* Buffer the RT thread has unpublished (stored NULL over `buf`) and handed
     * to the worker to free. Freeing on the RT thread is the alternative and it
     * is a free() on the SPI callback. */
    int16_t *buf_retired;

    /* --- Voice assignment, RT-owned. --- *
     *
     * The IDS are the configuration; chain_instance_t::voice_bus is a derived
     * cache rebuilt from them. An id that does not resolve STAYS HERE — it is
     * counted in orphan_count and left out of the map, never dropped and never
     * re-pointed, so it comes back if the module that declares it does.
     */
    char  voice_ids[SPLIT_VOICES_MAX][SPLIT_VOICE_ID_LEN];
    int   voice_id_count;
    int   orphan_count;

    int   send_level[BUS_MIX_SENDS];              /* 0..BUS_MIX_SEND_LEVEL_MAX */
} slot_bus_t;

/*
 * THE FX GATE. The only sanctioned way to read slot_bus_t::fx_ready.
 *
 * Open means: the worker finished a reconcile of exactly the request that is
 * outstanding now, so fx_count, fx_plugins_v2[], fx_instances[], fx_params[]
 * and fx_ui_hierarchy[] are stable and ours to read. The ACQUIRE on fx_ready is
 * what orders those; the fx_req_seq load only decides whether the published
 * number is the current one, and a mismatch in EITHER direction fails closed.
 *
 * Do not open-code this as `if (bus->fx_ready)`. A boolean gate is what let a
 * preempted worker resurrect a gate the RT thread had just cleared — see
 * slot_bus_t::fx_ready for the use-after-free that produced.
 */
static inline int bus_fx_ready(const slot_bus_t *bus)
{
    unsigned ready = __atomic_load_n(&bus->fx_ready, __ATOMIC_ACQUIRE);
    return ready != 0u &&
           ready == __atomic_load_n(&bus->fx_req_seq, __ATOMIC_RELAXED);
}


/* Chain instance state - contains all per-instance data for v2 API */
typedef struct chain_instance {
    /* Module directory */
    char module_dir[MAX_PATH_LEN];

    /* Sub-plugin state - Synth */
    void *synth_handle;
    plugin_api_v2_t *synth_plugin_v2;
    void *synth_instance;
    char current_synth_module[MAX_NAME_LEN];
    char synth_dir[MAX_PATH_LEN];       /* its module directory, as loaded (a pack's parent) */
    char synth_config[1024];            /* the config it was created with: a pack's, or "" */
    int synth_default_forward_channel;  /* -1 = no default, 0-15 = channel */
    int synth_consumes_line_input;      /* 1 = pulls line-in/mic (feedback risk on boot) */

    /* Audio FX state */
    void *fx_handles[MAX_AUDIO_FX];
    audio_fx_api_v2_t *fx_plugins_v2[MAX_AUDIO_FX];
    void *fx_instances[MAX_AUDIO_FX];
    int fx_is_v2[MAX_AUDIO_FX];
    int fx_count;
    char current_fx_modules[MAX_AUDIO_FX][MAX_NAME_LEN];  /* Track loaded FX names */

    /* Optional MIDI handler for audio FX (discovered via dlsym) */
    void (*fx_on_midi[MAX_AUDIO_FX])(void *instance, const uint8_t *msg, int len, int source);

    /* Module parameter info */
    chain_param_info_t synth_params[MAX_CHAIN_PARAMS];
    int synth_param_count;
    /* A rack's per-instance keys (`pad7_transpose` -> `transpose`), per
     * position: see chain_child_keys_t. Set at every module load. */
    chain_child_keys_t synth_child_keys;
    chain_child_keys_t fx_child_keys[MAX_AUDIO_FX];
    chain_child_keys_t midi_fx_child_keys[MAX_MIDI_FX];
    /* ⭑ OUT OF LINE, one block per POSITION, allocated at create and never
     * NULL (chain_alloc_position_storage). Inline they were ~1.1 MB + 64 KB
     * per position inside this struct, so reordering the FX chain would have
     * copied megabytes on the SPI callback; as pointers a move rotates them.
     * ⚠ sizeof() on either is now a POINTER — size with MAX_CHAIN_PARAMS /
     * CHAIN_UI_HIERARCHY_LEN. */
    chain_param_info_t *fx_params[MAX_AUDIO_FX];    /* MAX_CHAIN_PARAMS each */
    int fx_param_counts[MAX_AUDIO_FX];
    char *fx_ui_hierarchy[MAX_AUDIO_FX];            /* CHAIN_UI_HIERARCHY_LEN each; cached ui_hierarchy JSON */

    /* Patch state */
    patch_entry_t patches[MAX_PATCHES];
    int patch_count;
    int current_patch;
    patch_info_t *patch_scratch;      /* a scan's or a load's parse; position storage owns it */
    long long patches_dir_stamp;      /* the library dir's mtime at the last scan (ns), -1 never */

    /* MIDI FX module state */
    void *midi_fx_handles[MAX_MIDI_FX];
    midi_fx_api_v1_t *midi_fx_plugins[MAX_MIDI_FX];
    void *midi_fx_instances[MAX_MIDI_FX];
    int midi_fx_count;
    char current_midi_fx_modules[MAX_MIDI_FX][MAX_NAME_LEN];
    chain_param_info_t midi_fx_params[MAX_MIDI_FX][MAX_CHAIN_PARAMS];
    int midi_fx_param_counts[MAX_MIDI_FX];
    char midi_fx_ui_hierarchy[MAX_MIDI_FX][65536];  /* Cached ui_hierarchy JSON */

    /* Knob mapping state */
    knob_mapping_t knob_mappings[MAX_KNOB_MAPPINGS];
    int knob_mapping_count;
    uint64_t knob_last_time_ms[MAX_KNOB_MAPPINGS];  /* For acceleration */

    /* Runtime modulation bus state */
    mod_target_state_t mod_targets[MAX_MOD_TARGETS];
    int mod_target_count;
    uint64_t mod_param_refresh_ms_synth;
    uint64_t mod_param_refresh_ms_fx[MAX_AUDIO_FX];
    uint64_t mod_param_refresh_ms_midi_fx[MAX_MIDI_FX];

    /* Per-slot LFO state */
    lfo_state_t lfos[LFO_COUNT];
    float lfo_base_values[LFO_COUNT];  /* Base value snapshot for LFO-to-LFO modulation */
    int lfo_base_valid[LFO_COUNT];     /* Whether base has been snapshotted */

    /* MIDI input filter */
    midi_input_t midi_input;

    /* Host APIs for sub-plugins */
    host_api_v1_t subplugin_host_api;

    /* Reference to host API (shared) */
    const host_api_v1_t *host;

    /* Parameter smoothing for synth and FX */
    param_smoother_t synth_smoother;
    param_smoother_t fx_smoothers[MAX_AUDIO_FX];

    /* Dirty flag: 1 = modified since last load/save */
    int dirty;

    /* External audio injection (e.g. Move track audio from Link Audio).
     * Set by host before render_block; mixed after synth, before FX. */
    int16_t *inject_audio;
    int inject_audio_frames;

    /* When set, render_block outputs raw synth only (no inject mix, no FX).
     * The shim calls chain_process_fx() separately for same-frame FX. */
    int external_fx_mode;

    /* Channel settings from last load_file (autosave restore).
     * Used as fallback when current_patch == -1 (file-based load, not library). */
    int loaded_receive_channel;   /* PATCH_CHANNEL_UNSET=absent, 0=All, 1-16=specific */
    int loaded_forward_channel;   /* PATCH_CHANNEL_UNSET=absent, -2=passthrough, -1=auto, 0-15=channel */

    /* MIDI FX placement: 0 = Post (default, output goes to slot synth only),
     * 1 = Pre (output also injected into Move's MIDI_IN cable 0 so Move's
     * native instrument on the slot's forward_channel plays it additively).
     * Only meaningful when a MIDI FX is loaded. */
    int midi_fx_pre_mode;

    /* Hand the MIDI FX's GENERATED output to the host as well: 0 = off
     * (default), 1 = every note the FX emits on its own — from the clock or
     * from its per-block tick, never a transform of a note it was sent — is
     * also passed to the sink the host registered (chain_set_midi_fx_sink),
     * for a host-side sequencer to record. A different axis from
     * midi_fx_pre_mode (which injects into Move's MIDI_IN): the two do not
     * interact. Reset when the MIDI FX is unloaded — it is a statement about
     * that effect. Inert with no sink registered. */
    int midi_fx_to_host;

    /* Route the MIDI FX's ENTIRE output to the host instead of the synth:
     * 0 = off (default), 1 = every message the FX emits -- the transform of
     * each note the slot is sent AND what it generates from the clock or its
     * tick -- goes to the sink (chain_set_midi_fx_sink) and NOTHING reaches
     * this slot's synth. For a host-side sequencer whose track plays an
     * instrument that is not this slot's (another device's, an external
     * port): it sends its notes here only to borrow the slot's MIDI FX, and
     * takes the result back to send on. Independent of midi_fx_to_host and
     * midi_fx_pre_mode. Reset when the MIDI FX is unloaded. Inert with no
     * sink registered. */
    int midi_fx_host_route;

    /* Cached "pre_capable" hint from the loaded MIDI FX module.json.
     * Informs the Shadow UI default on first placement; does not gate the
     * per-slot toggle (legacy FX can still be switched to Pre manually). */
    int midi_fx_pre_capable[MAX_MIDI_FX];

    /* Pre-mode echo refcount: per-note counter tracking notes we injected
     * into Move's MIDI_IN cable 2. Move plays the injection and echoes it
     * back on MIDI_OUT cable 2, which the shim routes to slot chains — we
     * must drop those echoes before they re-enter MIDI FX processing or
     * the chain would transform and re-inject them (feedback loop). The
     * per-note refcount survives chord overlaps; note-off echoes decrement
     * so later note-ons on the same pitch aren't falsely filtered. */
    uint8_t pre_injected_notes[128];

    /* Pre-mode pad-held tracker: counts how many times each note is
     * currently held by a pad via cable-2 MIDI_OUT from Move. Tick-path
     * MIDI FX (arp) must NOT inject a note that's held by a pad, because
     * that would leave our refcount > 0 for the pad's pitch and the real
     * pad-release note-off would get mistaken for an injection echo and
     * eaten (symptom: arp keeps running after pad release). The set is
     * maintained in v2_on_midi after the echo filter so only real pad
     * events — not our own injection echoes — affect it. */
    uint8_t pre_pad_held[128];

    /* The shim advances LFO/MIDI timers through "mod:tick" while an idle
     * synth render is skipped. If a MIDI FX delivers to the synth, it must
     * wake that same block without render_block ticking a second time. The
     * transitions are pure and live in chain_idle_tick.h so tests/host can
     * run them; this is only where the state is kept. */
    chain_idle_tick_t idle_tick;

    /* Pre-mode inject-only record-align. Clock-driven generator output
     * (Beat Bank etc.) must reach Move's track AFTER the 0xF8 that advances
     * its step, or Move records it one 16th early. We can't delay the note
     * stream itself (the slot synth needs it immediately for tight local
     * timing), so we delay ONLY the inject: this holds one clock's worth of
     * injected messages and flushes them on the next clock/transport message
     * (1-clock delay). Stop (0xFC) flushes immediately so note-offs never
     * strand on Move's track. Only used for 1-byte clock-driven output. */
    uint8_t pre_delay_msg[CHAIN_PRE_DELAY_MAX][3];
    int     pre_delay_len[CHAIN_PRE_DELAY_MAX];
    int     pre_delay_count;
    int     pre_delay_recv_ch;

    /* Per-component bypass flags. 1 = bypassed (skip processing), 0 = active. */
    int synth_bypassed;
    int midi_fx_bypassed[MAX_MIDI_FX];
    int fx_bypassed[MAX_AUDIO_FX];

    /* 1 = audio FX declared capabilities.requires_continuous_processing in
     * module.json; shim must never park the slot as fx_idle so stateful FX
     * (loopers, modulated delays) keep advancing internal time during silence. */
    int fx_requires_continuous[MAX_AUDIO_FX];

    /* 1 = the SYNTH must never be parked by the shim's silence-skip either.
     * Set when the sound generator's module.json declares
     * capabilities.requires_continuous_processing, and IMPLIED for any synth
     * that consumes line input (synth_consumes_line_input): such a module's
     * output follows a jack the host never inspects and it receives no MIDI,
     * so once the shim parks it on silence nothing exists to wake it inside
     * the ~0.5 s probe interval -- which reads to the user as the input being
     * gated (upstream #515). */
    int synth_requires_continuous;
    /* 1 = the sound generator declared capabilities.touch_observe: knob 0-7
     * and jog 9 touch edges (MOVE_MIDI_SOURCE_TOUCH) go to it and nothing else
     * in the slot (v2_on_midi). The shim asks for it as get_param "touch_observe". */
    int synth_touch_observe;
    
    /*
     * Scratch for chain_mod_refresh_target_param_cache's parse.
     *
     * ⚠⚠ ON THE INSTANCE BECAUSE IT WAS A 1.11 MB STACK FRAME. That function
     * held `chain_param_info_t parsed[MAX_CHAIN_PARAMS]` as a LOCAL — 256
     * entries, each carrying options[MAX_ENUM_OPTIONS][32] — and it is reached
     * from the SPI callback (knob_find_param, from chain_midi.c's CC path and
     * chain_host.c's set_param) on a cache miss. It was by far the largest
     * frame in the chain DSP: the next is ~4.4 KB, so this was 250x anything
     * else, on a thread whose stack size we do not own.
     *
     * The buffer cannot simply go away: the parse writes as it goes, so parsing
     * straight into the destination would leave PARTIAL entries behind a stale
     * count if it failed midway. It is staged and committed only on success —
     * that is load-bearing, and this field is where it stages.
     *
     * Not `static`: one instance per slot, all on the same thread today, but a
     * shared buffer would be a latent aliasing bug the moment anything reaches
     * it from anywhere else.
     */
    chain_param_info_t param_refresh_scratch[MAX_CHAIN_PARAMS];
    /* The read target that goes with it — a whole param-channel value, and the
     * other half of that frame. Same single-writer reasoning.
     * ⚠ 128 KB since the v1.3.0 port of upstream #444, not 64 KB. It is sized
     * from SHADOW_PARAM_VALUE_LEN, so it grows with the param contract: +64 KB
     * per instance, and this fork calloc's one per slot with SHADOW_UI_SLOTS=8
     * (upstream has 4), i.e. +512 KiB of HEAP. Heap, not stack — that is the
     * whole point of the field, and why raising the contract was safe here
     * while it would not have been before b96b5d0f. */
    char param_refresh_buf[SHADOW_PARAM_VALUE_LEN];

    /* Synth load error message */
    char synth_load_error[256];

    /* ===================== BUSES + SPLIT VOICES ======================= */
    /* Voices this synth can render into separate buffers, in the module's own
     * declared order — the index here IS the voice_out[] index handed to
     * move_plugin_render_split.
     *
     * FLAT AND ORDERED ON PURPOSE. The bus->voice map has to be resolved in C on
     * the SPI callback, and chain_json.c's helpers are flat key scans that cannot
     * walk ui_hierarchy's `levels` in order — the same constraint that makes
     * synth:last_note report a note rather than a voice index. So the module
     * publishes a flat array and we never try to walk its hierarchy here.
     *
     * Reset on create and on every synth load: an id left over from the previous
     * module must not name a voice in a list that no longer exists. */
    char synth_split_voice_ids[SPLIT_VOICES_MAX][SPLIT_VOICE_ID_LEN];
    int  synth_split_voice_count;

    /* Optional per-voice render, discovered by dlsym on the synth handle.
     *
     * A SEPARATE EXPORTED SYMBOL, NOT A FIELD ON plugin_api_v2_t. Appending to
     * that struct is what boot-looped a device via breakbeat's header drift: a
     * module cannot extend the ABI from its side, and a guarded read of a field
     * we do not have tests memory belonging to somebody else. A dlsym'd symbol
     * is absent-or-present with no offset to get wrong.
     *
     * It ACCUMULATES — the chain clears the buffers first — which is the
     * opposite of render_block, and is what makes two voices sharing one bus
     * cost no mixing pass at all.
     *
     * main_out is the slot's main output buffer, for audio belonging to no
     * voice (a drum bus, a mix compressor, an internal send return). It is the
     * same pointer an unassigned voice is handed, so it is only UNREACHABLE
     * through voice_out[] when every voice is on a bus — which is exactly the
     * case it exists for. `frames` is last, as in every other audio call
     * here. */
    void (*synth_render_split)(void *instance, int16_t *const *voice_out,
                               int n_voices, int16_t *main_out, int frames);

    /* voice index -> bus index, or BUS_MIX_MAIN. Indexed by the SAME index as
     * synth_split_voice_ids, holes included: a hole never matches a bus
     * assignment and so resolves to main like any unassigned voice.
     *
     * Initialised to BUS_MIX_MAIN, never left at calloc's 0 — 0 is a real bus
     * index and would put every voice on bus 1 the moment buses allocate. */
    int8_t voice_bus[SPLIT_VOICES_MAX];

    /*
     * ============ PER-VOICE SENDS ==========================================
     *
     * A SUPERSET over the per-bus send, not a replacement: a bus's send is
     * post-insert and post-fader and is unchanged, a voice's is taken from the
     * voice's OWN audio before any bus insert, and the two SUM into the same
     * accumulators. It exists because the aliasing that makes buses free also
     * makes them coarse — two voices in one bus are handed one pointer and are
     * already summed by the time the chain sees the buffer — and a 32-pad drum
     * rack wants 32 send levels, not one.
     *
     * THE MODULE OWNS THE LEVELS. Nothing here is configuration and nothing
     * here is saved: `voice_send` is a CACHE of what the module answers for the
     * keys it declared in `voice_send_params` (voice_send_source.h), refreshed
     * by chain_voice_sends_poll on the render path and indexed by the RENDER
     * index — the same index as voice_bus[] and voice_out[]. The host used to
     * own these, as an id-keyed config with its own faders on the Send Mixer
     * and its own `voice_sends` array in the slot document; dr32 published the
     * same knobs on its own pages, so the concept existed twice and meant two
     * things. It exists once now, where the voice lives.
     */
    char  voice_send_tmpl[BUS_MIX_SENDS][VOICE_SEND_TMPL_LEN];
    /* Metadata for template s, resolved ONCE at synth load out of the module's
     * own chain_params. `meta_ok` 0 means the host could not find the range and
     * therefore REFUSES to map that send at all — see voice_send_source.h on
     * why a refusal beats a guessed scale. */
    float voice_send_min[BUS_MIX_SENDS];
    float voice_send_max[BUS_MIX_SENDS];
    int   voice_send_is_db[BUS_MIX_SENDS];
    int   voice_send_meta_ok[BUS_MIX_SENDS];
    int   voice_send_tmpl_count;   /* 0 = this module declares no voice sends */
    /* The background sweep's cursor over the flat [voice][send] key space, and
     * the flag a write to one of those keys sets so the NEXT frame reads the
     * whole table instead of waiting for the cursor to come round. */
    int   voice_send_poll_cursor;
    int   voice_send_resweep;
    int8_t voice_send[SPLIT_VOICES_MAX][BUS_MIX_SENDS];       /* derived */

    /*
     * The solo-buffer pool: one 128-frame stereo block per voice, 16 KB.
     *
     * INLINE ON THE INSTANCE, AND DELIBERATELY NOT THROUGH THE BUS WORKER.
     * Every other buffer in this feature goes through chain_bus_worker_fn
     * because it has to be allocated, and an allocation on the SPI callback is
     * the one thing that cannot happen — which is what the `buf` publish gate
     * and its release/acquire pairing exist for. There is no allocation here:
     * the array is part of the instance, so it is live for exactly as long as
     * the instance is, there is nothing to publish, nothing to retire and no
     * lifetime question to get wrong. 16 KB against an instance that already
     * costs ~19 MB is not worth a second thread's worth of protocol.
     *
     * It is NOT on the callback's stack — that frame already grew 304 bytes for
     * the bus work and 16 KB more would be reckless. Indexed by VOICE INDEX and
     * never compacted; see bus_mix_build_table_split.
     *
     * Only the slots named by voice_send_mask are cleared or read in a frame,
     * so a slot with no per-voice send costs nothing at all.
     */
    int16_t voice_send_buf[SPLIT_VOICES_MAX][BUS_BUF_SAMPLES];

    /* Which voices were solo-buffered on the LAST frame — the exact set whose
     * voice_send_buf[] slot holds this frame's audio. Written by the render,
     * read by chain_drain_sends, both on the SPI callback, so no
     * synchronisation is involved. Same reason bus_rendered_mask exists: "has a
     * level" is not "was rendered this frame", and draining on the level alone
     * would go on sending a voice's final 128 frames forever. */
    uint32_t voice_send_mask;

    /* Per-bus sub-mixes and their insert chains. Main is bus 0 and implicit:
     * it is this instance's own out buffer and its existing fx[] chain. */
    slot_bus_t buses[SLOT_BUSES];
    int main_send_level[BUS_MIX_SENDS];  /* Main sends like any bus */
    /*
     * THE LFO's CONTRIBUTION, kept OUT of main_send_level on purpose.
     *
     * The LFO-to-LFO path writes its target field directly and snapshots a base
     * to put back. Doing that here would be a data-loss bug rather than a style
     * difference: `buses:main_send<N>` is READ BACK by saveSendLevels(), which
     * writes what it reads to send_levels.json, so an autosave landing while
     * the LFO was at the top of its cycle would persist the modulated number as
     * the user's level -- permanently, and with the LFO still running over it.
     *
     * As an offset applied at the drain, the base is never touched: reads and
     * autosave see what the user set, the audio hears base+mod, and stopping
     * the LFO needs no restore because zeroing this IS the restore.
     */
    int main_send_mod[BUS_MIX_SENDS];

    /* Which buses v2_render_block actually rendered into on the LAST frame.
     * Written by the render, read by chain_drain_sends, both on the SPI
     * callback, so no synchronisation is involved.
     *
     * It exists because "has a buffer" is not "was rendered this frame": a bus
     * whose last voice was reassigned to Main keeps its allocated buffer, and
     * the render clears only the buses the mask names. Draining on buf != NULL
     * would therefore go on sending that bus's final 128 frames forever — a
     * drone with no note behind it. */
    uint32_t bus_rendered_mask;

    /*
     * Bus allocation is a REQUEST, not an action.
     *
     * create_instance, set_param and every other module entry point run on the
     * SPI callback (SCHED_FIFO, core 3, ~2370 us for the whole device), so the
     * allocation a bus needs cannot happen where it is asked for. Today that is
     * only the 512-byte mix buffer, but the shape is chosen for what a bus will
     * cost once it carries its own per-position metadata: 8 positions of
     * chain_param_info_t (~1.07 MB) plus 8 x 64 KB of cached ui_hierarchy,
     * ~9.1 MB — a multi-megabyte calloc inside the audio thread.
     *
     * So the RT side sets bus_alloc_pending[b], posts the semaphore and
     * returns; the worker (SCHED_OTHER, cores 0-2) allocates and publishes buf
     * by pointer; the RT side sees it appear on a later frame. Until it does,
     * bus_mix_target resolves the bus to NULL and its voices are heard through
     * Main, so nothing is ever dropped waiting for memory.
     */
    /* Accessed with __atomic_* from both threads, so the qualifier buys
     * nothing — volatile orders nothing and implies plain access would do.
     * Written RELEASE / read ACQUIRE at every site instead.
     *
     * bus_worker_started is stored RELEASE but read PLAIN on the RT side:
     * sound only because the RT thread is its sole writer and reads its own
     * stores. That single-writer rule is the whole justification; if a second
     * writer ever appears, both reads need ACQUIRE. */
    int bus_alloc_pending[SLOT_BUSES];
    pthread_t bus_worker;
    /* 1 between pthread_create and the join in chain_bus_worker_stop. Doubles
     * as the worker's run flag: clearing it and posting the semaphore is the
     * whole shutdown protocol. */
    int bus_worker_started;
    /*
     * A SEMAPHORE, not a condvar, and not a poll.
     *
     * The signaller is the SPI callback. A condvar needs its mutex held to
     * signal safely, and that mutex is also held by a SCHED_OTHER worker — a
     * FIFO 70 thread blocking on a lock owned by a SCHED_OTHER one is textbook
     * priority inversion on the audio thread. sem_post takes no lock: an
     * atomic increment and, only when someone is actually parked, a FUTEX_WAKE.
     * It is also what makes the join at teardown prompt (see
     * chain_bus_worker_stop) — a usleep poll loop would make every destroy wait
     * out its period on the callback.
     */
    sem_t bus_worker_sem;
    int bus_worker_sem_ok;   /* sem_init succeeded; guards sem_destroy */
} chain_instance_t;

/* Per-position storage for the audio-FX positions (fx_params, fx_ui_hierarchy):
 * allocated once per instance, freed with it. alloc returns 0, or -1 with
 * nothing left allocated. Inline so a test that links only chain_mod.c or
 * chain_midi.c gets it too. Anything that builds a chain_instance_t by hand (tests) must
 * call it too — the fields are never NULL after it. */
static inline void chain_free_position_storage(chain_instance_t *inst) {
    for (int i = 0; i < MAX_AUDIO_FX; i++) {
        free(inst->fx_params[i]);       inst->fx_params[i] = NULL;
        free(inst->fx_ui_hierarchy[i]); inst->fx_ui_hierarchy[i] = NULL;
    }
    free(inst->patch_scratch); inst->patch_scratch = NULL;
}
static inline int chain_alloc_position_storage(chain_instance_t *inst) {
    for (int i = 0; i < MAX_AUDIO_FX; i++) {
        inst->fx_params[i] = (chain_param_info_t *)calloc(MAX_CHAIN_PARAMS, sizeof(chain_param_info_t));
        inst->fx_ui_hierarchy[i] = (char *)calloc(1, CHAIN_UI_HIERARCHY_LEN);
        if (!inst->fx_params[i] || !inst->fx_ui_hierarchy[i]) {
            chain_free_position_storage(inst);
            return -1;
        }
    }
    inst->patch_scratch = (patch_info_t *)calloc(1, sizeof(patch_info_t));
    if (!inst->patch_scratch) { chain_free_position_storage(inst); return -1; }
    inst->patches_dir_stamp = -1;
    return 0;
}

/*
 * Is a plugin's chain_params answer worth serving, or should the module.json
 * fallback beneath it run?
 *
 * THE BUG THIS FIXES IS SILENT AND USER-VISIBLE. A module that reads its
 * chain_params from a JSON file at runtime answers the two characters "[]"
 * when that file is not installed — which it is not, in a shipped tarball.
 * Length 2 is > 0, so the host took it as an answer, discarded the parameter
 * declarations it had ALREADY parsed out of that module's own module.json, and
 * served "[]". The Shadow UI then had no type for any of those params and drove
 * every one as a float 0..1: an int wrote a fraction its atoi read as 0, an
 * enum took option 0. It presents as "i could see the values change, but when i
 * release, it reset to the default" — which sounds like an edit/commit bug and
 * is actually a metadata bug two layers away.
 *
 * An empty array is therefore treated as NO answer, and the fallback runs. A
 * plugin that genuinely has no parameters loses nothing: the fallback finds no
 * parsed params either and the caller returns -1, which the UI reads exactly as
 * it read "[]".
 *
 * Pure scan over a caller-owned buffer — no allocation, no I/O — because every
 * one of those routes is serviced from the SPI callback.
 */
static inline int chain_params_answer_is_useful(const char *buf, int result) {
    if (result <= 0 || !buf) return 0;
    for (int i = 0; i < result && buf[i]; i++) {
        char c = buf[i];
        if (c == '[' || c == ']' || c == ' ' || c == '\t' || c == '\n' || c == '\r') continue;
        return 1;
    }
    return 0;
}

/*
 * voice_bus[] must start at BUS_MIX_MAIN, not at calloc's 0, which is bus 1's
 * own index. A loop and not a memset: BUS_MIX_MAIN is -1, and a 0xFF byte-fill
 * only reads back as -1 by two's-complement luck.
 *
 * Called at create and on every synth load/unload, for the same reason
 * synth_split_voice_ids is cleared there — an assignment left over from the
 * previous module names a voice in a list that no longer exists.
 */
static inline void chain_reset_voice_bus(chain_instance_t *inst) {
    if (!inst) return;
    for (int i = 0; i < SPLIT_VOICES_MAX; i++) inst->voice_bus[i] = BUS_MIX_MAIN;
}

#define CHAIN_INTERNAL __attribute__((visibility("hidden")))

/* chain_reorder.c: move audio-FX position `from` to `to` (0-based), permuting
 * every per-position field and re-aiming "fxN" targets. 1 = moved, 0 = refused. */
CHAIN_INTERNAL int chain_reorder_move(chain_instance_t *inst, int from, int to);
/* "fx:move" through set_param; 1 = the key was this verb. */
CHAIN_INTERNAL int chain_reorder_set_param(chain_instance_t *inst, const char *key, const char *val);

/* Get current time in milliseconds (for knob acceleration) */
static inline uint64_t get_time_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

/* Master preset registry — owned by chain_patch.c, read by v2_get_param. */
#define MAX_MASTER_PRESETS 64
CHAIN_INTERNAL extern char master_preset_names[MAX_MASTER_PRESETS][MAX_NAME_LEN];
CHAIN_INTERNAL extern char master_preset_paths[MAX_MASTER_PRESETS][MAX_PATH_LEN];
CHAIN_INTERNAL extern int master_preset_count;

/* Send FX preset registry (shared across both send buses) — owned by chain_patch.c. */
#define MAX_SEND_PRESETS 64
CHAIN_INTERNAL extern char send_preset_names[MAX_SEND_PRESETS][MAX_NAME_LEN];
CHAIN_INTERNAL extern char send_preset_paths[MAX_SEND_PRESETS][MAX_PATH_LEN];
CHAIN_INTERNAL extern int send_preset_count;

/* Move FX preset registry (shared across all 4 Move FX buses) — owned by chain_patch.c. */
#define MAX_MOVE_PRESETS 64
CHAIN_INTERNAL extern char move_preset_names[MAX_MOVE_PRESETS][MAX_NAME_LEN];
CHAIN_INTERNAL extern char move_preset_paths[MAX_MOVE_PRESETS][MAX_PATH_LEN];
CHAIN_INTERNAL extern int move_preset_count;

/* ---- cross-TU internals (grouped by defining file) ---- */

/* chain_host.c */
CHAIN_INTERNAL void chain_log(const char *msg);
CHAIN_INTERNAL void parse_debug_log(const char *msg);
CHAIN_INTERNAL void v2_chain_log(chain_instance_t *inst, const char *msg);
CHAIN_INTERNAL int v2_load_audio_fx(chain_instance_t *inst, const char *fx_name);
CHAIN_INTERNAL int v2_load_audio_fx_at(chain_instance_t *inst, int slot, const char *fx_name);
CHAIN_INTERNAL int v2_load_synth(chain_instance_t *inst, const char *module_name);
CHAIN_INTERNAL void v2_synth_panic(chain_instance_t *inst);
CHAIN_INTERNAL void v2_unload_all_audio_fx(chain_instance_t *inst);
CHAIN_INTERNAL void v2_unload_synth(chain_instance_t *inst);

/* Bus allocation (chain_host.c). chain_bus_request_alloc is the RT-side half:
 * it marks the bus in use, flags it pending and starts the worker on first
 * use — a slot with no buses starts no thread. It allocates nothing itself.
 * Task 8's "bus<N>:create" dispatch is its caller. */
CHAIN_INTERNAL void chain_bus_request_alloc(chain_instance_t *inst, int bus);
/* The half of the above that does NOT claim the bus: flag it pending, start the
 * worker if this is the first use, post the semaphore. chain_bus.c uses it for
 * every change that is not a creation — including a DELETE, which must reach
 * the worker without setting in_use back to 1. RT-safe. */
CHAIN_INTERNAL void chain_bus_post_work(chain_instance_t *inst, int bus);
/* Stops and JOINS the worker; must be called before chain_bus_release_all. */
CHAIN_INTERNAL void chain_bus_worker_stop(chain_instance_t *inst);
/* Frees every bus's buffer, destroys its FX instances and dlcloses their
 * handles. Only safe once the worker is joined. */
CHAIN_INTERNAL void chain_bus_release_all(chain_instance_t *inst);

/* chain_bus.c — the "bus<N>:" parameter surface, the voice map and the
 * worker's reconcile step. Split out of chain_host.c for the same reason
 * chain_patch.c and chain_reorder.c were. */

/* RT side. -1 means "not a key this file owns"; chain_bus_set_param returns 0
 * when it handled one.
 *
 * NOTE THAT NEITHER CALLER FALLS THROUGH ON -1. Both are reached only after
 * bus_route_param_key has already matched a "bus<N>:" prefix, so the whole
 * prefix belongs to this file: v2_set_param calls and returns, v2_get_param
 * returns the -1 straight to the param channel as "the read did not complete".
 * Adding a "bus"-prefixed key to one of chain_host.c's ladders will therefore
 * NOT work — put it here. */
CHAIN_INTERNAL int chain_bus_set_param(chain_instance_t *inst, int bus,
                                       const char *sub, const char *val);
CHAIN_INTERNAL int chain_bus_get_param(chain_instance_t *inst, int bus,
                                       const char *sub, char *buf, int buf_len);

/* Rebuild chain_instance_t::voice_bus from every bus's stored ids, refreshing
 * each bus's orphan_count. Call after any change to the assignments OR to the
 * synth's declared voice list — an id resolves against whatever module is
 * loaded NOW. RT-safe: a scan, no allocation. */
CHAIN_INTERNAL void chain_bus_rebuild_voice_map(chain_instance_t *inst);

/*
 * ============ THE MODULE-OWNED PER-VOICE SEND LEVELS ======================
 *
 * chain_voice_sends_load  — at synth load: read the module's
 *   `voice_send_params` declaration, resolve each template's range out of the
 *   module's own chain_params, and clear the cache. Clearing is right here and
 *   only here: the voice LIST has just changed, so a level cached against the
 *   previous module's index would be a send on whatever voice now holds it.
 *
 * chain_voice_sends_poll  — on the render path, before the solo mask: refresh
 *   a bounded slice of the cache from the module. Bounded because a module's
 *   get_param runs on the SPI callback (32 voices x 2 sends is 64 calls) and
 *   because nothing about a send level needs a whole table every frame.
 *
 * chain_voice_sends_touch — a `synth:` write went past whose key ends like one
 *   of the declared templates. Arms a full sweep on the next frame, so a knob
 *   turn is heard immediately rather than whenever the cursor comes round. It
 *   does not itself set a level: the module is asked, always.
 */
CHAIN_INTERNAL void chain_voice_sends_load(chain_instance_t *inst);
CHAIN_INTERNAL void chain_voice_sends_poll(chain_instance_t *inst, int n_voices);
CHAIN_INTERNAL void chain_voice_sends_touch(chain_instance_t *inst, const char *subkey);

/* Worker side: reconcile one bus's buffer and FX chain to the RT thread's
 * request. Runs on chain_bus_worker_fn (SCHED_OTHER) and is the ONLY place
 * bus FX are dlopen'd, instantiated and given their metadata.
 *
 * `stop` is polled between units of work — see chain_bus_worker_fn. It returns
 * as soon as it reads non-zero, leaving whatever it has already stored for
 * chain_bus_release_all to clean up. */
CHAIN_INTERNAL void chain_bus_worker_reconcile(chain_instance_t *inst, int bus,
                                               const int *stop);

/* Free a bus's per-position metadata. Called from chain_bus_release_all and
 * from the worker when a position empties. */
CHAIN_INTERNAL void chain_bus_free_fx_meta(slot_bus_t *bus, int pos);

/* Apply a parsed patch's bus section. RT side: shape and state are staged for
 * the worker, the voice map is rebuilt here. Answers the total number of
 * orphaned voice ids across every bus, which the caller reports. */
CHAIN_INTERNAL int chain_bus_apply_patch(chain_instance_t *inst, const patch_info_t *patch);

/* The slot-level bus keys ("buses:config", "buses:main_send<M>"), which name no
 * single bus and so cannot go through bus_route.h. Same return convention as
 * the indexed pair above. */
CHAIN_INTERNAL int chain_bus_slot_set_param(chain_instance_t *inst, const char *sub, const char *val);
CHAIN_INTERNAL int chain_bus_slot_get_param(chain_instance_t *inst, const char *sub, char *buf, int buf_len);

/* Drop every bus back to its resting state: no voices, no sends, no FX, buffer
 * retired. Used by "clear" and before a patch load, for the same reason the
 * LFOs and knob mappings are cleared there — bus config is per-SLOT state and
 * would otherwise outlive the set that defined it. */
CHAIN_INTERNAL void chain_bus_clear_all(chain_instance_t *inst);


/* Render a parsed chain_param_info_t table as the chain_params JSON array the
 * shadow UI reads. Extracted for chain_bus.c, which would otherwise be a FOURTH
 * hand-written copy of this loop; the three existing copies in chain_host.c's
 * synth / fx / midi_fx get_param routes are deliberately left alone. */
CHAIN_INTERNAL int chain_params_emit_json(const chain_param_info_t *params, int count,
                                          char *buf, int buf_len);

/* chain_json.c */
CHAIN_INTERNAL const char *bounded_strstr(const char *start, const char *end, const char *needle);
CHAIN_INTERNAL int json_get_float(const char *json, const char *key, float *out);
CHAIN_INTERNAL int json_get_int(const char *json, const char *key, int *out);
CHAIN_INTERNAL int json_get_bool(const char *json, const char *key, int *out);
CHAIN_INTERNAL int json_get_int_in_section(const char *json, const char *section_key, const char *key, int *out);
CHAIN_INTERNAL int json_get_bool_in_section(const char *json, const char *section_key, const char *key, int *out);
CHAIN_INTERNAL int json_get_flag_in_section(const char *json, const char *section_key, const char *key);
CHAIN_INTERNAL int json_get_section_bounds(const char *json, const char *section_key, const char **out_start, const char **out_end);
CHAIN_INTERNAL int json_get_string(const char *json, const char *key, char *out, int out_len);
CHAIN_INTERNAL int json_get_string_in_section(const char *json, const char *section_key, const char *key, char *out, int out_len);
CHAIN_INTERNAL int json_decode_quoted_string(const char *quoted, const char *limit,
                                             char *out, int out_len);

/* chain_params.c */
CHAIN_INTERNAL float dsp_value_to_float(const char *val_str, chain_param_info_t *pinfo, float fallback);
CHAIN_INTERNAL chain_param_info_t* find_param_by_key(chain_instance_t *inst, const char *target, const char *key);
CHAIN_INTERNAL chain_param_info_t *find_param_info(chain_param_info_t *params, int count, const char *key);
CHAIN_INTERNAL int format_param_value(chain_param_info_t *param, float value, char *buf, int buf_len);
CHAIN_INTERNAL int is_smoothable_float(const char *val, float *out_value);
CHAIN_INTERNAL chain_param_info_t *knob_find_param(chain_instance_t *inst, const char *target, const char *param);
CHAIN_INTERNAL void knob_forward_value(chain_instance_t *inst, const char *target, const char *param, const char *val_str);
CHAIN_INTERNAL int parse_chain_params(const char *module_path, chain_param_info_t *params, int *count);
CHAIN_INTERNAL int parse_chain_params_array_json(const char *json_array, chain_param_info_t *params, int max_params);
CHAIN_INTERNAL int parse_ui_hierarchy_cache(const char *module_path, char *out, int out_len);
CHAIN_INTERNAL int parse_child_templates(const char *module_path, chain_child_tmpl_t *out, int max);
CHAIN_INTERNAL int parse_child_templates_json(const char *json, chain_child_tmpl_t *out, int max);
CHAIN_INTERNAL void chain_child_keys_load(chain_child_keys_t *ck, const char *module_path);
CHAIN_INTERNAL int parse_position_params(const char *module_path, chain_param_info_t *params,
                                         int *count, chain_child_keys_t *ck);
CHAIN_INTERNAL int chain_child_key_base(const chain_child_tmpl_t *t, int n, const char *key,
                                        char *base, int base_len);
CHAIN_INTERNAL void smoother_reset(param_smoother_t *smoother);
CHAIN_INTERNAL void smoother_set_target(param_smoother_t *smoother, const char *key, float value);
CHAIN_INTERNAL int smoother_update(param_smoother_t *smoother);

/* chain_mod.c */
CHAIN_INTERNAL void chain_mod_apply_effective_value(chain_instance_t *inst, mod_target_state_t *entry, int force_write);
CHAIN_INTERNAL void chain_mod_clear_source(void *ctx, const char *source_id);
CHAIN_INTERNAL void chain_mod_clear_target_entries(chain_instance_t *inst, const char *target, int restore_base);
CHAIN_INTERNAL int chain_mod_emit_value(void *ctx, const char *source_id, const char *target, const char *param, float signal, float depth, float offset, int bipolar, int enabled);
/* chain_mod.c: advance the slot's LFOs one block and emit their modulation
 * (render_block, and "mod:tick" for a slot the shim has parked). */
CHAIN_INTERNAL void chain_lfo_tick(chain_instance_t *inst, int frames);
CHAIN_INTERNAL mod_target_state_t *chain_mod_find_target_entry(chain_instance_t *inst, const char *target, const char *param);
CHAIN_INTERNAL int chain_mod_get_base_for_subkey(chain_instance_t *inst, const char *target, const char *subkey, char *buf, int buf_len);
CHAIN_INTERNAL int chain_mod_get_modulated_for_subkey(chain_instance_t *inst, const char *target, const char *subkey, char *buf, int buf_len);
CHAIN_INTERNAL int chain_mod_is_target_active(chain_instance_t *inst, const char *target, const char *param);
CHAIN_INTERNAL int chain_mod_refresh_target_param_cache(chain_instance_t *inst, const char *target);
/* A "<comp>:state" read saves the knob, not the modulation; a bulk write
 * re-captures the bases it replaced. See chain_mod.c. */
CHAIN_INTERNAL int chain_mod_state_swap_in(chain_instance_t *inst, const char *target);
CHAIN_INTERNAL void chain_mod_state_swap_out(chain_instance_t *inst, const char *target);
CHAIN_INTERNAL int chain_mod_state_read_begin(void *ctx, const char *key, char *target);
CHAIN_INTERNAL int chain_mod_any_active(const chain_instance_t *inst);
CHAIN_INTERNAL void chain_mod_after_set_param(void *ctx, const char *key);
CHAIN_INTERNAL void chain_mod_update_base_from_set_param(chain_instance_t *inst, const char *target, const char *param, const char *val);

/* chain_midi.c */
CHAIN_INTERNAL int chain_get_clock_status(void);
CHAIN_INTERNAL const host_api_v1_t *chain_host_api(void);   /* the host api handed to init (may be NULL in tests) */
CHAIN_INTERNAL int v2_load_midi_fx(chain_instance_t *inst, const char *fx_name);
CHAIN_INTERNAL int v2_load_midi_fx_slot(chain_instance_t *inst, int slot, const char *fx_name);
CHAIN_INTERNAL void v2_unload_midi_fx_slot(chain_instance_t *inst, int slot);
CHAIN_INTERNAL void v2_on_midi(void *instance, const uint8_t *msg, int len, int source);
CHAIN_INTERNAL int v2_tick_midi_fx(chain_instance_t *inst, int frames);
CHAIN_INTERNAL void v2_unload_all_midi_fx(chain_instance_t *inst);

/* chain_patch.c */
CHAIN_INTERNAL int delete_master_preset(int index);
CHAIN_INTERNAL int load_master_preset_json(int index, char *buf, int buf_len);
CHAIN_INTERNAL int save_master_preset(const char *json_str);
CHAIN_INTERNAL void scan_master_presets(void);
CHAIN_INTERNAL int update_master_preset(int index, const char *json_str);
CHAIN_INTERNAL int delete_send_preset(int index);
CHAIN_INTERNAL int load_send_preset_json(int index, char *buf, int buf_len);
CHAIN_INTERNAL int save_send_preset(const char *json_str);
CHAIN_INTERNAL void scan_send_presets(void);
CHAIN_INTERNAL int update_send_preset(int index, const char *json_str);
CHAIN_INTERNAL int delete_move_preset(int index);
CHAIN_INTERNAL int load_move_preset_json(int index, char *buf, int buf_len);
CHAIN_INTERNAL int save_move_preset(const char *json_str);
CHAIN_INTERNAL void scan_move_presets(void);
CHAIN_INTERNAL int update_move_preset(int index, const char *json_str);
CHAIN_INTERNAL int v2_delete_patch(chain_instance_t *inst, int index);
CHAIN_INTERNAL int v2_load_from_patch_info(chain_instance_t *inst, patch_info_t *patch);
CHAIN_INTERNAL int v2_load_patch(chain_instance_t *inst, int patch_idx);
CHAIN_INTERNAL int v2_parse_patch_file(chain_instance_t *inst, const char *path, patch_info_t *patch);
CHAIN_INTERNAL int v2_save_patch(chain_instance_t *inst, const char *json_data);
CHAIN_INTERNAL int v2_scan_patches(chain_instance_t *inst);
CHAIN_INTERNAL int v2_patches_fresh(chain_instance_t *inst);
CHAIN_INTERNAL int v2_update_patch(chain_instance_t *inst, int index, const char *json_data);


/* Exported for a sequencer module that places a slot's MIDI FX at a chosen point
 * in its OWN chain: runs the transform and hands the messages back, sending them
 * nowhere. Defined in chain_midi.c.
 * ⚠ DECLARED HERE ON PURPOSE. The shim resolves it by dlsym with a hand-written
 * cast, so without a prototype the definition and the caller's idea of the
 * signature are two independent pieces of prose — reorder a parameter and it
 * compiles clean on both sides and corrupts the stack at the first call. This
 * pins the definition half at compile time.
 * ⚠ At most 3 bytes in; returns the message count, 0 on refusal. */
int chain_midi_fx_apply(void *instance, const uint8_t *msg, int len,
                        uint8_t out_msgs[][3], int *out_lens, int max_out);

/* Exported: the host registers where a slot's GENERATED MIDI FX output goes
 * when that slot's `midi_fx_to_host` is on (see the field's comment). The sink
 * is called with the chain instance and one channel-voice message, on
 * whichever thread produced it — the SPI thread for clock-driven output, a
 * render-pool lane for tick output — so it must be realtime-safe and safe to
 * call from several threads at once. NULL = none (the default): nothing is
 * handed over. One sink for every instance; it identifies the slot by the
 * instance pointer. Defined in chain_midi.c.
 * ⚠ Declared here for the same reason as chain_midi_fx_apply: the shim
 * resolves it by dlsym with a hand-written cast. */
typedef void (*chain_midi_fx_sink_fn)(void *instance, const uint8_t *msg, int len);
void chain_set_midi_fx_sink(chain_midi_fx_sink_fn sink);

#endif /* CHAIN_INTERNAL_H */
