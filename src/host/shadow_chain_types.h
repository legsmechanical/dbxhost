/* shadow_chain_types.h - Shared chain slot and capture rule types
 * Extracted from schwung_shim.c so multiple modules can use them. */

#ifndef SHADOW_CHAIN_TYPES_H
#define SHADOW_CHAIN_TYPES_H

#include <stdint.h>
#include "mix_glide.h"
#include "mix_strip.h"

/* Capture rules: bitmaps for which notes/CCs a slot captures */
typedef struct shadow_capture_rules_t {
    uint8_t notes[16];   /* bitmap: 128 notes, 16 bytes */
    uint8_t ccs[16];     /* bitmap: 128 CCs, 16 bytes */
} shadow_capture_rules_t;

/* Fade envelope for seamless patch transitions */
typedef struct slot_fade_t {
    float gain;            /* current gain 0.0-1.0 */
    float target;          /* target gain: 0.0 (fading out) or 1.0 (fading in) */
    float step;            /* per-sample gain change (1.0/FADE_SAMPLES) */
    int pending_patch;     /* patch index to load after fade-out (-1 = none) */
    uint8_t pending_clear; /* tear down DSP after fade-out completes */
} slot_fade_t;

/* 50ms fade at 44100Hz */
#define SLOT_FADE_SAMPLES 2205
#define SLOT_FADE_STEP (1.0f / SLOT_FADE_SAMPLES)

/* forward_channel sentinel values */
#define SHADOW_FORWARD_THRU (-2)  /* passthrough: preserve original MIDI channel */
#define SHADOW_FORWARD_AUTO (-1)  /* auto: ask the module, else the receive channel */

typedef struct shadow_chain_slot_t {
    void *instance;
    int channel;
    int patch_index;
    int active;
    float volume;           /* 0.0 to 4.0, user-set level (never modified by mute/solo) */
    /* Sound-generator level, distinct from `volume` above. `volume` is the
     * slot's OUTPUT BUS fader, applied after the slot's FX — so it scales
     * everything on the channel, including a Move track routed into this slot's
     * synth, and cannot balance the two sources against each other. This one is
     * applied to the synth signal alone, BEFORE anything is summed in, which is
     * the only place that separation is possible (post-FX the two are one
     * signal). Unity by default; nothing changes until a UI drives it. */
    float synth_volume;
    float pan;              /* 0.0 = full left, 0.5 = center, 1.0 = full right */
    /* The gain the mixer ACTUALLY applies for this slot, gliding per frame
     * toward the block's target — see mix_glide.h. */
    mix_glide_t mix;
    /* The channel strip — comp, then 3-band EQ — after the slot's FX and before
     * its fader (mix_strip.h). Keys `slot:eq_low` ... `slot:comp`. */
    mix_strip_t strip;
    float send_a;           /* 0.0 to 1.0, post-fader send level to Send A bus */
    float send_b;           /* 0.0 to 1.0, post-fader send level to Send B bus */
    int muted;              /* 1 = muted (Mute+Track or Move speakerOn sync) */
    int soloed;             /* 1 = soloed (Shift+Mute+Track or Move solo-cue sync) */
    int feedback_hold;      /* 1 = booted muted as a line-input feedback guard; JS clears once jack state is safe */
    int forward_channel;    /* -2 = passthrough, -1 = auto, 0-15 = forward MIDI to this channel */
    /* What the loaded synth declared as capabilities.default_forward_channel,
     * cached at load: -2 = THRU, 0-15 = channel, -1 = the module said nothing.
     * AUTO consults this before falling back to the receive channel, so "Auto"
     * keeps meaning Auto instead of being silently rewritten to a fixed channel
     * the first time a load path happens to run. Cached, never queried from
     * shadow_chain_remap_channel -- that runs per MIDI event. */
    int default_forward_channel;
    int transpose;          /* semitone offset applied to incoming note-on/off/poly-AT, range -12..+12 */
    /* 1 = this slot renders on the SPI thread, serially with every other
     * pinned slot, and never on a render-pool helper. 0 (the default, so a
     * zeroed struct is parallel) = the pool may place it on any lane. Set by
     * `slot:parallel` (0 pins, 1 frees) — the UI's per-module "Parallel"
     * switch, which the module's own thread-safety decides. */
    int render_pinned;
    /* 1 = the loaded sound generator declared capabilities.touch_observe:
     * it is sent the knob 0-7 / jog 9 touch edges straight from the hardware
     * mailbox (shadow_chain_dispatch_touch_to_slots). Refreshed one slot per
     * frame by shadow_chain_refresh_touch_observe_tick. */
    int touch_observe;
    char patch_name[64];
    shadow_capture_rules_t capture;  /* MIDI controls this slot captures when focused */
    slot_fade_t fade;                /* fade envelope for seamless transitions */
} shadow_chain_slot_t;

#endif /* SHADOW_CHAIN_TYPES_H */
