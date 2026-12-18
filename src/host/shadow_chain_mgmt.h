/* shadow_chain_mgmt.h - Chain management, master FX, param handling, boot init
 * Extracted from schwung_shim.c for maintainability. */

#ifndef SHADOW_CHAIN_MGMT_H
#define SHADOW_CHAIN_MGMT_H

#include <stdint.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdio.h>
#include "shadow_constants.h"
#include "shadow_chain_types.h"
#include "plugin_api_v1.h"
#include "audio_fx_api_v2.h"
#include "lfo_common.h"

/* ============================================================================
 * Constants
 * ============================================================================ */

#define MASTER_FX_SLOTS 4
#define SEND_BUS_COUNT 2
#define SEND_FX_SLOTS  4
#define MOVE_FX_SLOTS  4   /* one Move FX mini-bus per Move track / channel */
#define MOVE_FX_BLOCKS 4   /* up to 4 insert FX per Move FX slot (fork daily-driver build) */
#define SHADOW_CHAIN_MODULE_DIR SCHWUNG_INSTALL_DIR "/modules/chain"
#define SHADOW_CHAIN_DSP_PATH SCHWUNG_INSTALL_DIR "/modules/chain/dsp.so"

/* Capture group alias definitions */
#define CAPTURE_PADS_NOTE_MIN     68
#define CAPTURE_PADS_NOTE_MAX     99
#define CAPTURE_STEPS_NOTE_MIN    16
#define CAPTURE_STEPS_NOTE_MAX    31
#define CAPTURE_TRACKS_CC_MIN     40
#define CAPTURE_TRACKS_CC_MAX     43
#define CAPTURE_KNOBS_CC_MIN      71
#define CAPTURE_KNOBS_CC_MAX      78
#define CAPTURE_JOG_CC            14

/* ============================================================================
 * Types
 * ============================================================================ */

#define MFX_CHAIN_PARAMS_CACHE_LEN 65536

/* Master FX chain slot */
typedef struct {
    void *handle;                    /* dlopen handle */
    audio_fx_api_v2_t *api;          /* FX API pointer */
    void *instance;                  /* FX instance */
    char module_path[256];           /* Full DSP path */
    char module_id[64];              /* Module ID for display */
    shadow_capture_rules_t capture;  /* Capture rules for this FX */
    /* Cached chain_params to avoid file I/O in the audio thread. OUT OF LINE
     * (MFX_CHAIN_PARAMS_CACHE_LEN, allocated once per bus position at init and
     * never NULL — shadow_bus_slot_storage_init) so a whole slot is ~400 B and
     * a bus REORDER rotates slots instead of copying 64 KB each on the SPI
     * callback. ⚠ sizeof() on it is a POINTER. */
    char *chain_params_cache;
    int chain_params_cached;         /* 1 if cache is valid */
    void (*on_midi)(void *instance, const uint8_t *msg, int len, int source);  /* Optional MIDI handler */
    int bypassed;                    /* 1 = skip this MFX slot (dry passthrough), 0 = active */
} master_fx_slot_t;

/* ============================================================================
 * Callback struct - shim functions chain mgmt needs
 * ============================================================================ */

typedef struct {
    /* Shared state pointers (owned by shim) */
    shadow_control_t **shadow_control_ptr;
    shadow_param_t **shadow_param_ptr;
    shadow_ui_state_t **shadow_ui_state_ptr;
    uint8_t **global_mmap_addr_ptr;

    /* Boot callbacks */
    void (*overlay_sync)(void);
    int (*run_command)(const char *const argv[]);
    void (*launch_shadow_ui)(void);

    /* Boot state */
    bool *shadow_ui_enabled;
    int *startup_modwheel_countdown;
    int startup_modwheel_reset_frames;

    /* Param request: delegate shim-specific param prefixes (overtake_dsp, etc.)
     * The shim callback reads/writes shadow_param->key/value/error/result_len directly.
     * Returns 1 if handled, 0 if not. Caller publishes response if handled. */
    int (*handle_param_special)(uint8_t req_type, uint32_t req_id);

    /* SET-only twin of the above, addressed BY VALUE instead of through the
     * shadow_param mailbox: overtake_dsp: (incl. load / unload), jack:*,
     * passthrough, suspend_overtake and the master_fx: shim specials
     * (resample_bridge, link_audio_*, latency_comp_enabled,
     * system_link_enabled). This is what lets shadow_param_apply_set be the
     * ONE dispatcher — the web set-ring drain has no mailbox to write into.
     * Returns 1 when the key belongs to the shim, 0 when it does not.
     * *io_error / *io_result_len arrive holding what the caller would publish
     * and are overwritten only where the mailbox arm would have written them
     * (a couple of branches deliberately leave them alone). */
    int (*apply_set_special)(int slot, const char *key, const char *value,
                             int *io_error, int *io_result_len);

    /* Tempo query — returns current BPM via sampler_get_bpm() fallback chain. */
    float (*get_bpm)(void);

    /* Transport beat position for LFO phase-lock (see host_api_v1). < 0 when
     * no transport is running; may be NULL. */
    double (*get_beat_position)(void);

    /* Web UI notification: called after any param set completes successfully.
     * Pushes the changed value to the web param notify ring for real-time
     * browser updates. May be NULL if web ring is not available. */
    void (*on_param_changed)(uint8_t slot, const char *key, const char *value);

    /* Is a render-pool lane still inside this slot's chain? Normally never
     * while params are applied (same SPI thread, after the render), but a lane
     * can outlive a BAILED round. A chain edit that permutes positions
     * ("fx:move") must not run under it. May be NULL (then: never busy). */
    int (*slot_render_in_flight)(int slot);

    /* Wake a slot from the render idle gate. Called after a param SET reaches
     * the slot's plugin, so a write that starts sound (Play/Pause) is heard on
     * the next frame rather than the next idle probe (~0.5 s). RT-safe: plain
     * stores. May be NULL. */
    void (*wake_slot)(int slot);
} chain_mgmt_host_t;

/* ============================================================================
 * Extern globals - chain state readable/writable by the shim
 * ============================================================================ */

/* Chain slot state */
extern shadow_chain_slot_t shadow_chain_slots[SHADOW_CHAIN_INSTANCES];
extern volatile int shadow_solo_count;
extern const char *shadow_chain_default_patches[SHADOW_CHAIN_INSTANCES];

/* Chain DSP plugin state */
extern void *shadow_dsp_handle;
extern const plugin_api_v2_t *shadow_plugin_v2;
extern void (*shadow_chain_set_inject_audio)(void *instance, int16_t *buf, int frames);
extern void (*shadow_chain_set_external_fx_mode)(void *instance, int mode);
extern void (*shadow_chain_process_fx)(void *instance, int16_t *buf, int frames);
/* Optional: returns 1 if any audio FX in this chain instance opted out of
 * silence-skip via capabilities.requires_continuous_processing. NULL when the
 * loaded chain DSP is older than v0.3.12 — caller must null-check. */
extern int (*shadow_chain_fx_requires_continuous)(void *instance);
/* Optional: returns 1 if the SOUND GENERATOR in this chain instance must keep
 * rendering through silence -- it declared
 * capabilities.requires_continuous_processing, or it consumes line input and so
 * has no wake signal the shim can see. NULL when the loaded chain DSP predates
 * the export -- caller must null-check; NULL reads as "may be parked", the
 * pre-existing behaviour. */
extern int (*shadow_chain_synth_requires_continuous)(void *instance);
/* Optional: one-shot, asked EXACTLY ONCE per silent frame and immediately
 * after the "mod:tick" that advances the timers. Returns 1 if a MIDI FX
 * delivered a generated message to the synth, meaning this block must render
 * rather than stay parked. Asking twice loses the wake, and asking before the
 * tick answers about the previous frame.
 * ⚠ NULL-CHECK IT, and that is NOT capability probing against our own module:
 * dlsym can fail, and an install predating the symbol has a chain DSP without it.
 * ⚠⚠ CORRECTED 2026-09-13 — this comment used to say "the chain dsp.so is NOT
 * deployed by install-sa, so this host can be running against STOCK's chain DSP".
 * That was true in August and is FALSE now: `modules/` stopped being a shared
 * symlink when the payload and its mirror became one script (2026-09-05), and
 * `DBX_OWNED_MODULE_DIRS="chain tools/davebox-sound"` (standalone/config.sh) is
 * rsynced by install-host.sh. Measured: after one install-sa run the device's
 * daveboxSA chain dsp.so md5-matched the local build and carried a symbol added
 * minutes earlier, with stock's copy untouched. The stale claim mattered because
 * its documented workaround was to scp into /data/UserData/schwung/ — the STOCK
 * TREE, a red line. Just run install-sa.
 * [[schwung-chain-dsp-not-deployed-by-install-sa]] (now marked obsolete) */
extern int (*shadow_chain_take_midi_tick_wake)(void *instance);
/* Run a message through a slot's MIDI FX and hand the result back, sent nowhere
 * — so a sequencer can place a slot's MIDI FX at a chosen point in its own
 * chain. Returns the message count; copies the input through when the slot has
 * no MIDI FX loaded. The CALLER owns the destination.
 * ⚠ NULL-CHECK IT: dlsym can fail, and an install predating the symbol has a
 * chain DSP without it.
 * ⚠⚠ NOT for the reason the comment above gives. Re-measured 2026-09-13:
 * install-sa DOES deploy the chain dsp.so — `DBX_OWNED_MODULE_DIRS="chain
 * tools/davebox-sound"` (standalone/config.sh) and install-host.sh rsyncs each
 * owned dir, verified by md5 against the local build with stock's copy left
 * alone. `modules/` stopped being a shared symlink when the payload and mirror
 * became one script (2026-09-05). The older note is stale in a way that reads as
 * reassurance, and its documented workaround — scp into /data/UserData/schwung/
 * — would modify the STOCK TREE, which is a red line. Just run install-sa. */
#include "midi_fx_clone.h"
/* The chain's slot MIDI FX settings for an offline copy (midi_fx_clone.h). */
extern chain_midi_fx_clone_source_fn shadow_chain_midi_fx_clone_source;
#include "slot_clone.h"
/* The chain slot's instrument + FX settings for an offline take (slot_clone.h). */
extern chain_slot_clone_source_fn shadow_chain_slot_clone_source;
extern int (*shadow_chain_midi_fx_apply)(void *instance, const uint8_t *msg, int len,
                                         uint8_t out_msgs[][3], int *out_lens,
                                         int max_out);

/* Generated MIDI FX output, on its way from the slots to the overtake DSP
 * (chain key `midi_fx_to_host`; see shadow_chain_mgmt.c).
 *
 * shadow_chain_fx_out_drain: hand every queued message to `deliver`, oldest
 * first, and return how many. SPI thread only (it is the ring's one consumer).
 * A NULL `deliver` discards — which is what keeps the ring from filling when
 * nothing wants the notes.
 * shadow_chain_fx_out_reset: empty the ring. Only when no producer can be
 * running (the caller's rule, as for the other rings reset at unload). */
typedef void (*shadow_fx_out_deliver_fn)(int slot, const uint8_t *msg, int len);
int  shadow_chain_fx_out_drain(shadow_fx_out_deliver_fn deliver);
void shadow_chain_fx_out_reset(void);
extern host_api_v1_t shadow_host_api;
extern int shadow_inprocess_ready;
/* 1 when the booted set had its own slot config; see shadow_chain_mgmt.c. */
extern int shadow_per_set_config_loaded;

/* Master FX slots */
extern master_fx_slot_t shadow_master_fx_slots[MASTER_FX_SLOTS];

/* Send FX slots — 2 buses (A, B) × 3 FX slots each */
extern master_fx_slot_t shadow_send_fx_slots[SEND_BUS_COUNT][SEND_FX_SLOTS];

/* Per-bus send return level (0..1+, default 1.0) applied to the bus's
 * FX-processed return before it is summed into the mix. */
extern float shadow_send_return_level[SEND_BUS_COUNT];
extern float shadow_send_a_to_b_level;

/* Move FX slots — one mini FX bus per Move track (channel), each with up to
 * MOVE_FX_BLOCKS insert FX in series. Fed by the channel's Move track when the
 * channel unconditionally (the per-slot Move>Slot switch is retired — a slot
 * is a Move bus or a Schwung chain, never both). Output mixes at the strip's
 * volume; Send A/B tap the same global send buses as the synth slots. */
extern master_fx_slot_t shadow_move_fx_slots[MOVE_FX_SLOTS][MOVE_FX_BLOCKS];

typedef struct {
    float volume;     /* 0..4, default 1.0 (unity) */
    float pan;        /* 0.0 = full left, 0.5 = center, 1.0 = full right */
    float send_a;     /* 0..1 post-volume send to bus A */
    float send_b;     /* 0..1 post-volume send to bus B */
    /* Mute / solo, same meaning and the same exclusive solo group as a chain
     * slot's — the two families are alternative occupants of one mixer
     * position, so soloing either must silence everything else. Counted in
     * shadow_solo_count alongside the chain slots. */
    uint8_t muted;
    uint8_t soloed;
    /* The gain the mixer ACTUALLY applies for this bus — see mix_glide.h. */
    mix_glide_t mix;
    /* The channel strip (mix_strip.h), keys `move_fx:<N>:eq_low` ... `comp`.
     * Zero-filled by the initializer below, which mix_strip.h reads as flat. */
    mix_strip_t strip;
} move_fx_strip_t;
extern move_fx_strip_t shadow_move_fx_strip[MOVE_FX_SLOTS];

/* Mute / solo for an FX bus. Solo is one group across BOTH families, and
 * additive in this fork: a solo never clears another strip's. */
void shadow_move_fx_apply_mute(int bus, int is_muted);
void shadow_move_fx_set_solo(int bus, int is_soloed);
/* Worker: log the mix state if a mute/solo changed since the last call. The
 * mutators only count -- they run on the SPI callback. */
void shadow_mix_log_service(void);

/* Master FX LFOs */
#define MASTER_FX_LFO_COUNT 2
extern lfo_state_t shadow_master_fx_lfos[MASTER_FX_LFO_COUNT];

/* PER-MOVE-BUS LFOs. A Move bus is a `master_fx_slot_t` rack exactly like the
 * master one (shadow_move_fx_slots, above), so it gets the LFOs that rack type
 * already supports — two per bus, targeting that bus's own fx1..fxN blocks, or
 * the other LFO on the same bus.
 *
 * ⭐ Why here and not in the chain: a chain-slot LFO writes through
 * chain_mod_set_param_string (modules/chain/dsp/chain_mod.c), which resolves
 * only synth / fx<N> / midi_fx<N> against its own chain_instance_t. Move-bus
 * state is host-layer and a chain instance has no reach into it, so a chain LFO
 * cannot address a Move bus at any price. The rack-side LFO is the design, not
 * a preference. Keys: move_fx:<1..MOVE_FX_SLOTS>:lfo<1..2>:<field>. */
#define MOVE_FX_LFO_COUNT 2
extern lfo_state_t shadow_move_fx_lfos[MOVE_FX_SLOTS][MOVE_FX_LFO_COUNT];
void shadow_move_fx_lfo_tick(int frames);
void shadow_master_fx_lfo_tick(int frames);

/* ⭐ THE parameter SET dispatcher. Apply one parameter SET exactly as the
 * shadow_param mailbox would: every prefix family (the shim specials,
 * master_fx: incl. lfoN:, send_fx:, move_fx: incl. its bus LFOs, overtake_dsp:,
 * slot-level keys, the chain plugin), every side effect (module loads, LFO base
 * re-snapshots, slot activation, patch capture). Returns 0 on success, else the
 * same error code the mailbox arm would have published.
 *
 * Both wires call this — the mailbox arm and the web set-ring drain — because
 * two dispatchers for one wire means the second is always missing a case; the
 * one that shipped had no `overtake_dsp:load`, so a module's DSP never loaded.
 * Add a prefix family HERE and both wires get it.
 *
 * ⚠ Runs on the SPI callback. No logging, no allocation, no file I/O.
 */
int shadow_param_apply_set(int slot, const char *key, const char *value);

/* Same, but reporting result_len too, and leaving both fields untouched on the
 * branches where the mailbox arm did (jack:display with no JACK shm,
 * suspend_overtake with no control block). Pass in the values the caller would
 * otherwise publish. Either pointer may be NULL. */
int shadow_param_apply_set_ex(int slot, const char *key, const char *value,
                              int *io_error, int *io_result_len);

/* Direct param set — NARROWER than shadow_param_apply_set above (no shim
 * specials, no slot-activation side effects, and the chain plugin forward
 * requires an ACTIVE slot). Retained for the `chain:` bulk SET, whose pairs are
 * automation writes that must NOT trip module loads or slot activation.
 * ⚠ Not the place to add a new prefix family — that belongs in
 * shadow_param_apply_set, which is the one both single-SET wires use. */
void shadow_direct_set_param(uint8_t slot, const char *key, const char *value);
/* Direct get_param for a chain slot, no shared-memory mailbox: slot-level keys
 * (slot:volume …) then the slot's plugin (synth:cutoff …). Returns the value
 * length, or -1. The `chain:` BULK_GET loops this — one SPI frame for a whole
 * parameter list instead of one per key (a snapshot's param capture, 2026-09-05). */
int shadow_direct_get_param(uint8_t slot, const char *key, char *out, int cap);

/* Legacy single-slot macros */
#define shadow_master_fx_handle (shadow_master_fx_slots[0].handle)
#define shadow_master_fx (shadow_master_fx_slots[0].api)
#define shadow_master_fx_instance (shadow_master_fx_slots[0].instance)
#define shadow_master_fx_module (shadow_master_fx_slots[0].module_path)
/* There is deliberately no `shadow_master_fx_capture` here any more. It named
 * position 0's capture rules, and shadow_midi.c cached a pointer to it at init
 * — so a Master FX module that declared `capture` was heard only if it sat
 * first. The fork loads a Master FX module into any of its 4 slots via
 * shadow_master_fx_slot_load(), so this is live, not theoretical. Use
 * shadow_master_fx_captures_note / _cc, which ask every loaded position, per
 * event, from the live array. */

/* MIDI out log file (for log_enabled check in shim) */
extern FILE *shadow_midi_out_log;

/* ============================================================================
 * Inline functions - used by both shim and chain_mgmt
 * ============================================================================ */

/* Effective volume: combines volume, mute, and solo.
 * Solo wins over mute (matching Ableton/Move behavior). */
static inline float shadow_effective_volume(int slot) {
    if (shadow_solo_count > 0) {
        return shadow_chain_slots[slot].soloed ? shadow_chain_slots[slot].volume : 0.0f;
    }
    if (shadow_chain_slots[slot].muted) return 0.0f;
    return shadow_chain_slots[slot].volume;
}

/* The same rule for an FX bus. Deliberately a separate function reading its own
 * strip: a bus and the chain slot at the same index are alternative occupants
 * of one mixer position, so the bus follows ITS OWN mute — never the chain
 * slot's. Solo is the exception and is shared on purpose: shadow_solo_count is
 * raised by either family, and "solo" is only meaningful if it silences
 * everything that is not soloed. */
static inline float shadow_move_fx_effective_volume(int bus) {
    if (shadow_solo_count > 0) {
        return shadow_move_fx_strip[bus].soloed ? shadow_move_fx_strip[bus].volume : 0.0f;
    }
    if (shadow_move_fx_strip[bus].muted) return 0.0f;
    return shadow_move_fx_strip[bus].volume;
}

/* Balance-style pan gains for stereo signals.
 * pan 0.0 = full left (R silent), 0.5 = center (both unity), 1.0 = full right (L silent). */
static inline float shadow_pan_gain_l(float pan) { return mix_pan_gain_l(pan); }   /* mix_glide.h */
static inline float shadow_pan_gain_r(float pan) { return mix_pan_gain_r(pan); }

/* Once per block, before a slot's (or a Move FX bus's) mix loop: the level and
 * balance its gain glides toward. Mute and solo are inside the effective
 * volume, so they become short fades. See mix_glide.h. */
static inline mix_glide_t *shadow_mix_targets(int slot) {
    shadow_chain_slot_t *s = &shadow_chain_slots[slot];
    mix_glide_target(&s->mix, shadow_effective_volume(slot),
                     shadow_pan_gain_l(s->pan), shadow_pan_gain_r(s->pan));
    return &s->mix;
}
static inline mix_glide_t *shadow_move_fx_mix_targets(int bus) {
    move_fx_strip_t *b = &shadow_move_fx_strip[bus];
    mix_glide_target(&b->mix, shadow_move_fx_effective_volume(bus),
                     shadow_pan_gain_l(b->pan), shadow_pan_gain_r(b->pan));
    return &b->mix;
}

/* Advance the fade envelope by one sample. Call once per stereo frame in mix loop. */
static inline void shadow_fade_advance(int slot) {
    slot_fade_t *f = &shadow_chain_slots[slot].fade;
    if (f->gain < f->target) {
        f->gain += f->step;
        if (f->gain > f->target) f->gain = f->target;
    } else if (f->gain > f->target) {
        f->gain -= f->step;
        if (f->gain < f->target) f->gain = f->target;
    }
}

/* Check if any master FX slot is active */
static inline int shadow_master_fx_chain_active(void) {
    for (int fx = 0; fx < MASTER_FX_SLOTS; fx++) {
        master_fx_slot_t *s = &shadow_master_fx_slots[fx];
        if (s->instance && s->api && s->api->process_block) {
            return 1;
        }
    }
    return 0;
}

/* Check if any send FX slot is active on a bus */
static inline int shadow_send_fx_bus_active(int bus) {
    if (bus < 0 || bus >= SEND_BUS_COUNT) return 0;
    for (int fx = 0; fx < SEND_FX_SLOTS; fx++) {
        master_fx_slot_t *s = &shadow_send_fx_slots[bus][fx];
        if (s->instance && s->api && s->api->process_block) {
            return 1;
        }
    }
    return 0;
}

/* Check if any FX block on a Move FX slot has a loaded instance. When false the
 * Move track still routes through the slot (volume + sends) but skips FX. */
static inline int shadow_move_fx_has_fx(int slot) {
    if (slot < 0 || slot >= MOVE_FX_SLOTS) return 0;
    for (int b = 0; b < MOVE_FX_BLOCKS; b++) {
        master_fx_slot_t *s = &shadow_move_fx_slots[slot][b];
        if (s->instance && s->api && s->api->process_block) {
            return 1;
        }
    }
    return 0;
}

/* ============================================================================
 * Public functions
 * ============================================================================ */

/* Initialize chain management with callbacks to shim functions.
 * Must be called before any other chain_mgmt function. */
void chain_mgmt_init(const chain_mgmt_host_t *host);
/* Allocate every bus slot's chain_params_cache (idempotent). Called by
 * chain_mgmt_init; exposed for tests that use the bus arrays directly. */
int shadow_bus_slot_storage_init(void);

/* --- Logging --- */
void shadow_log(const char *msg);
int shadow_inprocess_log_enabled(void);
int shadow_midi_out_log_enabled(void);
void shadow_midi_out_logf(const char *fmt, ...);

/* --- Capture rules --- */
void capture_set_bit(uint8_t *bitmap, int index);
void capture_set_range(uint8_t *bitmap, int min, int max);
int capture_has_bit(const uint8_t *bitmap, int index);
int capture_has_note(const shadow_capture_rules_t *rules, uint8_t note);
int capture_has_cc(const shadow_capture_rules_t *rules, uint8_t cc);
void capture_clear(shadow_capture_rules_t *rules);
void capture_apply_group(shadow_capture_rules_t *rules, const char *group);
void capture_parse_json(shadow_capture_rules_t *rules, const char *json);

/* --- Chain management --- */
int shadow_chain_parse_channel(int ch);
void shadow_chain_defaults(void);
void shadow_chain_load_config(void);
int shadow_chain_find_patch_index(void *instance, const char *name);

/* --- UI state --- */
void shadow_ui_state_update_slot(int slot);
void shadow_ui_state_refresh(void);

/* --- Mute/solo --- */
void shadow_apply_mute(int slot, int is_muted);
void shadow_toggle_solo(int slot);
/* The single writer for chain-slot solo — see the definition. Solo is
 * exclusive across chain slots AND FX buses, and stating that in one place is
 * the point of routing every caller through here. */
void shadow_chain_set_solo(int slot, int is_soloed);

/* --- Master FX --- */
void shadow_master_fx_slot_unload(int slot);
void shadow_master_fx_unload_all(void);
int shadow_master_fx_slot_load(int slot, const char *dsp_path);
int shadow_master_fx_slot_load_with_config(int slot, const char *dsp_path,
                                            const char *config_json);
int shadow_master_fx_load(const char *dsp_path);
void shadow_master_fx_unload(void);
void shadow_master_fx_forward_midi(const uint8_t *msg, int len, int source);

/* Does ANY loaded Master FX position capture this note / CC?
 *
 * A UNION over positions, deliberately: capture belongs to the MODULE, not to
 * the index it currently sits at. The predicate this replaced read position 0
 * only (shadow_midi.c cached, at init, a raw pointer to
 * shadow_master_fx_slots[0].capture), so a MIDI-triggered Master FX loaded
 * into slot 1-3 never received MIDI at all.
 *
 * Evaluated from the live array on every event; nothing caches a pointer into
 * it. Runs on the SPI callback: no allocation, no I/O, no locks — at most
 * MASTER_FX_SLOTS pointer tests and one bit test. */
int shadow_master_fx_captures_note(uint8_t note);
int shadow_master_fx_captures_cc(uint8_t cc);

/* --- Send FX --- */
void shadow_send_fx_slot_unload(int bus, int slot);
/*
 * Drain a chain slot's MODULE BUSES into the global send accumulators.
 *
 * NULL until a chain DSP exporting it is loaded — test before every call. The
 * bus buffers live inside the chain instance and never reach the shim any other
 * way: render_block hands back only the summed slot output.
 *
 * Called once per slot per frame, AFTER that slot's render and with its
 * post-fader gain, so a muted or soloed-out slot (gain 0) sends nothing.
 */
extern void (*shadow_chain_drain_sends)(void *instance, int32_t *const *accum,
                                        int n_sends, int frames, float slot_gain);

void shadow_send_fx_unload_all(void);
int shadow_send_fx_slot_load(int bus, int slot, const char *dsp_path);

/* --- Move FX --- */
void shadow_move_fx_slot_unload(int slot, int block);
void shadow_move_fx_unload_all(void);
int shadow_move_fx_slot_load(int slot, int block, const char *dsp_path);

/* --- Capture loading --- */
void shadow_slot_load_capture(int slot, int patch_index);

/* --- Boot --- */
int shadow_inprocess_load_chain(void);

/* --- UI requests --- */
void shadow_inprocess_handle_ui_request(void);

/* --- Fade completions --- */
void shadow_process_fade_completions(void);

/* --- Param handling --- */
int shadow_handle_slot_param_set(int slot, const char *key, const char *value);
int shadow_handle_slot_param_get(int slot, const char *key, char *buf, int buf_len);
int shadow_param_publish_response(uint32_t req_id);
void shadow_inprocess_handle_param_request(void);

/* One slot per frame: cache whether its generator declared
 * capabilities.touch_observe (shadow_chain_dispatch_touch_to_slots reads it). */
void shadow_chain_refresh_touch_observe_tick(void);

#endif /* SHADOW_CHAIN_MGMT_H */
