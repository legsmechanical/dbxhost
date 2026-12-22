/*
 * shadow_constants.h - Shared constants for Shadow Instrument
 *
 * This header defines constants and structures shared between:
 * - schwung_shim.c (the LD_PRELOAD shim)
 * - shadow_ui.c (the shadow UI host)
 *
 * Single source of truth to prevent drift between components.
 */

#ifndef SHADOW_CONSTANTS_H
#define SHADOW_CONSTANTS_H

#include <stdint.h>

#include "schwung_paths.h"

/* ============================================================================
 * Shared Memory Segment Names
 * ============================================================================ */

#define SHM_SHADOW_AUDIO SCHWUNG_SHM_PREFIX "audio"    /* Shadow's mixed output */
#define SHM_SHADOW_MIDI SCHWUNG_SHM_PREFIX "midi"     /* MIDI to shadow DSP */
#define SHM_SHADOW_UI_MIDI SCHWUNG_SHM_PREFIX "ui-midi"  /* MIDI to shadow UI */
#define SHM_SHADOW_DISPLAY SCHWUNG_SHM_PREFIX "display"  /* Shadow display buffer */
#define SHM_SHADOW_CONTROL SCHWUNG_SHM_PREFIX "control"  /* Control flags/state */
#define SHM_MOVE_INFO SCHWUNG_SHM_PREFIX "move-info"   /* What schwung_move_info() answers (move_info_store.h) */
#define SHM_SHADOW_MOVEIN SCHWUNG_SHM_PREFIX "movein"   /* Move's audio for shadow */
#define SHM_SHADOW_UI SCHWUNG_SHM_PREFIX "ui"       /* Shadow UI state */
#define SHM_SHADOW_PARAM SCHWUNG_SHM_PREFIX "param"        /* Shadow param requests */
#define SHM_SHADOW_MIDI_OUT SCHWUNG_SHM_PREFIX "midi-out"   /* MIDI output from shadow UI */
#define SHM_SHADOW_MIDI_DSP SCHWUNG_SHM_PREFIX "midi-dsp"   /* MIDI from shadow UI to DSP slots */
#define SHM_SHADOW_MIDI_INJECT SCHWUNG_SHM_PREFIX "midi-inject" /* MIDI inject into Move's MIDI_IN */
#define SHM_SHADOW_EXT_MIDI_REMAP SCHWUNG_SHM_PREFIX "ext-midi-remap" /* Cable-2 channel remap table */
#define SHM_SHADOW_SCREENREADER SCHWUNG_SHM_PREFIX "screenreader" /* Screen reader announcements */
#define SHM_SHADOW_OVERLAY SCHWUNG_SHM_PREFIX "overlay"  /* Overlay state (sampler/skipback) */
#define SHM_TEST_STREAM_MIDI_OUT SCHWUNG_SHM_PREFIX "test-stream-midi-out" /* Shim → schwung-testd MIDI_OUT events (E2E test bus, dev-only) */
/* schwung-testd → shim SURFACE input (E2E test bus, dev-only). The opposite
 * direction to the stream above, and a SEPARATE ring from SHM_SHADOW_MIDI_INJECT
 * on purpose — see the drain in schwung_shim.c's overtake scan. */
#define SHM_TEST_INJECT_UI SCHWUNG_SHM_PREFIX "test-inject-ui"
/* schwung-testd's OWN param mailbox (a shadow_param_t, dev-only). The test bus
 * used to share SHM_SHADOW_PARAM with shadow_ui and the manager; with several
 * producers on one mailbox a request could be overwritten before the shim read
 * it (a 5 s timeout) or its answer replaced before it was copied (another
 * client's value). One producer per mailbox makes the protocol correct as
 * written. The DAEMON creates it (and unlinks it on exit); the shim maps it
 * only while shadow_control->testd_param_pid names a live daemon. Move locks
 * all its memory, so anything the shim maps is resident — without the daemon
 * the segment does not exist and costs nothing. */
#define SHM_TESTD_PARAM SCHWUNG_SHM_PREFIX "testd-param"
/* schwung-manager's OWN param mailbox (a shadow_param_t), for the same reason.
 * The MANAGER creates it on its first read or write and removes it after ~30 s
 * unused (schwung-manager/shmparams.go); the shim worker maps it while the
 * file exists, keyed on its inode so a removed-and-recreated file is remapped.
 * With no remote page open the manager reads nothing, so it does not exist. */
#define SHM_WEB_PARAM SCHWUNG_SHM_PREFIX "web-param"
/* Sidecar → shim external MIDI input (ext_midi_in.h). Cable-2 packets that
 * did not arrive on USB-A, e.g. from a Bluetooth LE MIDI device. */
#define SHM_EXT_MIDI_IN SCHWUNG_SHM_PREFIX "ext-midi-in"
/* Manager → shim SURFACE input from the browser's Screen view (remote_surface.h):
 * the hardware gesture a click stands for, replayed as the test bus's ring is,
 * but validated at the drain because its producer faces the network. */
#define SHM_REMOTE_SURFACE SCHWUNG_SHM_PREFIX "remote-surface"
#define SHM_DISPLAY_LIVE SCHWUNG_SHM_PREFIX "display-live"    /* Live display for remote viewer */
#define SHM_SHADOW_PARAM_LANE SCHWUNG_SHM_PREFIX "param-lane"  /* shadow_ui → shim fire-and-forget SET lane (shadow_param_lane.h) */
#define SHM_WEB_PARAM_SET SCHWUNG_SHM_PREFIX "web-param-set"   /* Web UI → shim param set ring */
#define SHM_WEB_PARAM_NOTIFY SCHWUNG_SHM_PREFIX "web-param-notify" /* Shim → web UI param change ring */
#define SHM_WEB_WRITE_DIRTY SCHWUNG_SHM_PREFIX "web-write-dirty" /* Shim → shadow_ui autosave dirty hints */

/* ============================================================================
 * Audio Constants
 * ============================================================================ */

#define FRAMES_PER_BLOCK 128    /* Audio frames per ioctl block */

/* ============================================================================
 * Buffer Sizes
 * ============================================================================ */

#define MIDI_BUFFER_SIZE    256   /* Hardware mailbox MIDI area: 64 USB-MIDI packets */
/* Hardware MIDI_OUT region is 20 × 4-byte USB-MIDI packets = 80 bytes.
 * The display buffer starts immediately after at offset 80. Writes to
 * MIDI_OUT must be bounded by this to avoid corrupting the display. */
#define HW_MIDI_OUT_SIZE    80
#define DISPLAY_BUFFER_SIZE 1024  /* 128x64 @ 1bpp = 1024 bytes */
/*
 * The control segment. 256 bytes for a struct that currently uses 88.
 *
 * It was 88 — not a designed size, just wherever the struct happened to end
 * after the last field was added, with an `==` assert that had to be bumped
 * by hand each time. That made it read as FULL: adding a byte failed the
 * assert, which looked like a hard limit (upstream squeezed a setting into
 * two spare bits of ui_flags_ext for exactly that reason).
 *
 * IT COSTS NOTHING. /dev/shm is tmpfs and allocates by page: a segment
 * declaring 88 bytes occupies 4096. Anything up to a page is free.
 *
 * RESIZING IS A LAYOUT CHANGE: the segment outlives the processes, so a new
 * consumer can meet a stale short one. shadow_shm_map() fstats on attach and
 * REFUSES rather than handing back a mapping whose tail is SIGBUS — the
 * feature goes quiet and logs why. Deploy the shim and shadow_ui together, as
 * install-sa.sh does. Growing is the safe direction for the other order: an
 * old consumer asking for 88 attaches to a 256-byte segment quite happily.
 * (Taken from upstream #385, 2026-09-05, ahead of the snapshot host port.)
 */
#define CONTROL_BUFFER_SIZE 256
/* Sized against shadow_ui_state_t, which grows with the slot count: 280 B at 4
 * slots, 552 B at 8. This is the ONE seam in the whole slot-count change that
 * fails LOUDLY — the static assert below — which is exactly why every other
 * site had to be found by reading rather than by building. 1024 leaves headroom
 * for another doubling and costs nothing: the segment is page-granular anyway. */
#define SHADOW_UI_BUFFER_SIZE     1024
/* The param segment: SHADOW_PARAM_VALUE_LEN plus shadow_param_t's header,
 * rounded up to a page with room to spare. A container with headroom, like
 * CONTROL_BUFFER_SIZE above -- the `<=` assert below means growing the struct
 * is free and only SHRINKING this fails the build. */
#define SHADOW_PARAM_BUFFER_SIZE  133120
#define SHADOW_MIDI_OUT_BUFFER_SIZE 512  /* MIDI out buffer from shadow UI (128 packets) */
#define SHADOW_MIDI_DSP_BUFFER_SIZE 512  /* MIDI to DSP buffer from shadow UI (128 packets) */
/* MIDI inject ring capacity is SHADOW_MIDI_INJECT_SLOTS (defined with the
 * struct below) — the old flat byte-buffer size is gone. */
#define SHADOW_SCREENREADER_BUFFER_SIZE 8448  /* Screen reader message buffer */
/* Overlay state. 512 for a struct that uses 256 — same reasoning as
 * CONTROL_BUFFER_SIZE above, and the same zero cost. It was exactly 256 with
 * an `==` assert, so it read as full for the same wrong reason. */
#define SHADOW_OVERLAY_BUFFER_SIZE 512

/* Web UI ring buffer sizes */
#define WEB_PARAM_KEY_LEN     64
#define WEB_PARAM_VALUE_LEN   256    /* Most values are short; hierarchy uses the old channel */
#define WEB_PARAM_SET_ENTRIES 32     /* Max pending set requests */
#define WEB_PARAM_NOTIFY_ENTRIES 64  /* Max pending change notifications */

/* ============================================================================
 * Slot Configuration
 * ============================================================================ */

#define SHADOW_CHAIN_INSTANCES 8
#define SHADOW_UI_SLOTS 8
#define SHADOW_UI_NAME_LEN 64
#define SHADOW_PARAM_KEY_LEN 64
/* 128KB. A module's chain_params and ui_hierarchy each travel through one of
 * these, and the chain host REJECTS a module whose answer does not fit
 * (chain_host.c, "UI buffer overflow") -- so this is the ceiling on how much
 * of an instrument a module may publish. 64KB was not enough for a real
 * synth: a Waldorf microQ reaches 79% of it with 286 of its 449 parameters,
 * having already dropped half of both modulation matrices, because every
 * matrix slot repeats its own 58-entry destination list.
 *
 * The cost is one page-aligned SHM segment growing by 64KB, plus the handful
 * of STATIC buffers sized from this. Before raising it again, check that none
 * of those buffers has become a local: chain_mod_refresh_target_param_cache
 * used to put this and a 1.05MB chain_param_info_t array on the stack of a
 * function called from the SPI callback.
 *
 * RESIZING IS A LAYOUT CHANGE, handled like SHADOW_UI_MIDI_BYTES (#358) and
 * SHADOW_MIDI_OUT_BUFFER_SIZE (#361) above: shadow_shm_map() fstats on attach
 * and refuses a stale short segment rather than handing back a mapping whose
 * tail is SIGBUS. Deploy the shim and shadow_ui together, as install-sa.sh
 * does. Growing is the safe direction for the other order too.
 *
 * ⚠ FORK NOTE: this also raises davebox's state-blob ceiling, which is the
 * PARAM TRANSPORT and not `state_buf` -- the limit that once truncated a
 * project mid-note and reloaded it smaller. The chunked writer stays; this
 * just moves the wall. */
#define SHADOW_PARAM_VALUE_LEN 131072
#define SHADOW_SCREENREADER_TEXT_LEN 8192  /* Max text length for screen reader messages */

/* ============================================================================
 * UI Flags (set in shadow_control_t.ui_flags)
 * ============================================================================ */

#define SHADOW_UI_FLAG_JUMP_TO_SLOT 0x01      /* Jump to slot settings on open */
#define SHADOW_UI_FLAG_JUMP_TO_MASTER_FX 0x02 /* Jump to Master FX on open */
#define SHADOW_UI_FLAG_JUMP_TO_OVERTAKE 0x04  /* Jump to overtake module menu */
#define SHADOW_UI_FLAG_SAVE_STATE 0x08        /* Save all state (shutdown imminent) */
#define SHADOW_UI_FLAG_JUMP_TO_SCREENREADER 0x10 /* Jump to screen reader settings */
#define SHADOW_UI_FLAG_SET_CHANGED 0x20           /* Set changed - reload slot state */
#define SHADOW_UI_FLAG_JUMP_TO_SETTINGS 0x40     /* Jump to Global Settings */
#define SHADOW_UI_FLAG_JUMP_TO_TOOLS 0x80        /* Jump to Tools menu */

/* ============================================================================
 * Special Values
 * ============================================================================ */

#define SHADOW_PATCH_INDEX_NONE 65535

/* ============================================================================
 * Shared Structures
 * ============================================================================ */

/*
 * Control structure for communication between shim and shadow UI.
 * Must be exactly SHADOW_CONTROL_BUFFER_SIZE bytes.
 */
typedef struct shadow_control_t {
    volatile uint8_t display_mode;    /* 0=normal, 1=shadow */
    volatile uint8_t shadow_ready;    /* Shadow UI is ready */
    volatile uint8_t should_exit;     /* Signal shadow UI to exit */
    volatile uint8_t midi_ready;      /* New MIDI available (toggle) */
    volatile uint8_t write_idx;       /* MIDI write index */
    volatile uint8_t read_idx;        /* MIDI read index */
    volatile uint8_t ui_slot;         /* UI-highlighted slot for knob routing */
    volatile uint8_t ui_flags;        /* UI flags (SHADOW_UI_FLAG_*) */
    volatile uint16_t ui_patch_index; /* Requested patch index */
    /* Runtime master-knob claim. 1 = suppress the volume knob (CC 79) and its
     * capacitive touch (note 8) from reaching Move firmware, so a tool can use
     * the knob for its own purpose without Move also moving master volume and
     * popping its overlay over the tool's screen. Exact twin of pad_block, and
     * the runtime complement to the STATIC capabilities.claims_master_knob.
     * Carved from the former reserved16 padding so the struct size and every
     * existing field offset are unchanged — a mismatched shim/shadow_ui pair
     * cannot arise from this field. */
    volatile uint8_t vol_block;
    /* Runtime edit-CC claim. 1 = suppress Undo (CC 56), Copy (CC 60) and Delete
     * (CC 119) from reaching Move firmware and forward them to the shadow UI
     * instead, so a module can use them for its own gestures without a press
     * ALSO firing Move's clip undo / copy / delete in the background.
     *
     * Opt-in on purpose. An earlier attempt (PR #154) blocked these three
     * unconditionally whenever the shadow display was up and was reverted
     * (PR #175) because it stole Move's native Undo during ordinary chain use —
     * you could not undo a note edit while any Schwung module was on screen.
     * This flag is the runtime complement to the STATIC
     * capabilities.claims_edit_ccs, and shadow_ui reconciles it from whichever
     * module's UI is actually on screen, so Move keeps its own buttons
     * everywhere else. Same shape as pad_block.
     *
     * Carved from the former reserved8 padding so the struct size and every
     * existing field offset are unchanged — a mismatched shim/shadow_ui pair
     * cannot arise from this field. */
    volatile uint8_t edit_cc_block;
    volatile uint32_t ui_request_id;  /* Incremented on patch request */
    volatile uint32_t shim_counter;   /* Debug: shim tick counter */
    volatile uint8_t selected_slot;   /* Track-selected slot (0-3) for playback/knobs */
    volatile uint8_t shift_held;      /* Is shift button currently held? */
    volatile uint8_t overtake_mode;   /* 0=normal, 1=menu (UI events only), 2=module (all events) */
    volatile uint8_t restart_move;    /* Signal shim to restart Move (0=no, 1=restart) */
    volatile uint8_t tts_enabled;     /* Screen Reader on/off (1=on, 0=off) */
    volatile uint8_t tts_volume;      /* TTS volume (0-100) */
    volatile uint16_t tts_pitch;      /* TTS pitch in Hz (80-180) */
    volatile float tts_speed;         /* TTS speed multiplier (0.5-6.0) */
    volatile uint8_t overlay_knobs_mode; /* 0=shift, 1=jog_touch, 2=off, 3=native */
    volatile uint8_t display_mirror;     /* 0=off, 1=on (stream display to browser) */
    volatile uint8_t tts_engine;         /* always 1 = Flite (0 was eSpeak, no longer built) */
    volatile uint8_t pin_challenge_active; /* 0=none, 1=challenge detected, 2=submitted */
    volatile uint8_t display_overlay;     /* 0=off, 1=rect overlay on native, 2=fullscreen */
    volatile uint8_t overlay_rect_x;      /* Overlay rect left edge (pixels, 0-127) */
    volatile uint8_t overlay_rect_y;      /* Overlay rect top edge (pixels, 0-63) */
    volatile uint8_t overlay_rect_w;      /* Overlay rect width (pixels) */
    volatile uint8_t overlay_rect_h;      /* Overlay rect height (pixels) */
    volatile uint16_t tts_debounce_ms;   /* Screen reader debounce in ms (0-1000, default 300) */
    volatile uint8_t set_pages_enabled;  /* RESERVED (set pages died in P3) — keep for SHM layout */
    /* 1 = preserve native LEDs on overtake ENTRY: Move's own LED writes pass
     * through live instead of being cleared, and the entry snapshot is not
     * replayed on the way out because the hardware already shows the truth.
     *
     * A PERSISTENT CLAIM, held for as long as the surface wants pass-through
     * (davebox's move_native co-run holds it for the whole session). It is
     * never consumed by the C side. Overloading it with an exit-time "let Move
     * repaint" meaning was a hardware regression (25f73f81); that request has
     * since been removed entirely -- see the reserved byte below. */
    volatile uint8_t skip_led_clear;
    volatile uint8_t move_ui_mode;       /* Move's UI mode: 0=unknown, 1=session, 2=note, 3=set_overview, 4=settings (Move's own Settings menu, move_settings_text.h) */
    volatile uint8_t sampler_cmd;        /* 0=none, 1=start (path in file), 2=stop */
    volatile uint8_t sampler_state_val;  /* Mirrors sampler_state_t: 0=idle,1=armed,2=recording,3=preroll */
    volatile uint8_t mute_move_audio;   /* 1=zero Move's audio output (for silent clip switching) */
    volatile uint8_t sampler_ext_stop;  /* 1=sampler ignores MIDI Stop, only explicit stop works */
    volatile uint8_t wake_slots;       /* 1=clear all slot idle flags (auto-clears after read) */
    /* RESERVED. Was native_repaint_on_exit (backport 25f73f81), itself reusing
     * the retired skipback_require_volume byte. That request told the audio
     * side to DISCARD its LED snapshot on the overtake->0 transition, on
     * upstream's premise that Move repaints the surface itself.
     *
     * ⭑ THE PREMISE DOES NOT HOLD HERE. Device-confirmed 2026-08-30: after a
     * hold-Back suspend the OLED went native correctly and THE PADS STILL SHOWED
     * DAVEBOX, because the discard is exactly "do not repaint" and Move never
     * does on this path. The request was removed, which left the byte, the C
     * branch and the JS binding with no caller, and Josh called the revert.
     *
     * Kept as a reserved byte so CONTROL_BUFFER_SIZE and the SHM layout are
     * untouched -- the shim creates that SHM and shadow_ui maps it through the
     * same macro, and shadow_control_size_check below is what proves it. */
    volatile uint8_t reserved_was_native_repaint_on_exit;
    volatile uint8_t preview_cmd;          /* 0=none, 1=play (path in file), 2=stop */
    volatile uint8_t pad_block;            /* 1=suppress pad notes (68-99) from reaching Move */
    volatile uint8_t suspend_overtake;  /* 1=suspend (skip exit hook), 0=normal exit */
    volatile uint8_t open_tool_cmd;     /* 0=none, 1=open tool (path in /data/UserData/schwung/open_tool_cmd.json) */
    /* 1 = hand the eight encoder-ring LEDs (CC 71-78) back to Move.
     *
     * The knob grid paints those rings to say which physical encoder drives
     * which drawn cell. Leaving the grid used to turn them OFF, which is not
     * the same as giving them back: come out of the grid into a Schwung track
     * and Move's own eight rings stayed dark, because Move only writes an LED
     * when its value changes and nothing had changed.
     *
     * Set by JS on leaving the grid (shadow_restore_knob_leds); the shim
     * consumes it and clears it, so it is an EDGE and not a state.
     *
     * ⚠ THE COLOUR IS NOT IN move_cc_led_state. Upstream's comment on this
     * field says the restore is "replay Move's own last value for those
     * eight, which shadow_led_queue.c has been accumulating in
     * move_cc_led_state all along" — that sentence is STALE, and the
     * implementation comment above service_knob_led_restore() in
     * shadow_led_queue.c is upstream refuting it in its own words: the CC
     * packets are latch triggers and the colour lives in the sysex cache, so
     * the first version of the fix restored a latch and every ring came back
     * blank. The working restore is led_queue_restore_move_sysex_leds(), the
     * same whole-surface replay overtake exit already uses. The stale
     * sentence is not carried here.
     *
     * REUSES the retired shadow_ui_trigger byte (jump-gesture families,
     * deleted 2026-08-09) rather than growing the struct, so CONTROL_BUFFER_SIZE
     * and the SHM layout are untouched — the shim creates that SHM and
     * shadow_ui maps it through the same macro, and this change cannot be
     * tested on hardware from here. Same trick overtake_suppress_sysex used
     * with the former reserved[1]. Verified no reader of the retired name
     * remained anywhere in src/ or davebox/. */
    volatile uint8_t restore_knob_leds;
    volatile uint8_t speaker_active;    /* 1=built-in speaker active (from CC 115 line-out detect) */
    volatile uint8_t line_in_connected; /* 1=line-in cable plugged (from CC 114 mic-in detect); 0=internal mic */
    volatile uint8_t sampler_source_request; /* 0=no request, 1=set Resample, 2=set Move Input. Shim resets to 0 after applying. */
    volatile uint8_t sampler_silent;     /* 1=suppress sampler screen-reader announcements (e.g. "Sample saved") for tool-driven recordings */
    volatile uint16_t skipback_seconds; /* Skipback rolling buffer length: 30/60/120/180/240/300 */
    volatile uint8_t resume_last_tool;  /* 1=JUMP_TO_TOOLS should resume the most-recently-suspended tool instead of opening the menu */
    volatile uint8_t midi_indicator_enabled; /* 1=draw "ccN" MIDI channel indicator while a note is held */
    /* Co-run state: one struct, accessed via helpers below. `target` selects
     * which peer co-runs (chain editor or Move firmware), `id` is its identity
     * (chain slot 0-3 or tool track 0-7; -1 unused when target=NONE), and
     * `keep_mask` is the tool's CORUN_GRP_* input manifest (0 = default split).
     * Never read these directly outside the helpers — `target` may be 0 (NONE)
     * with stale `id` / `keep_mask` from a prior session. */
    volatile struct {
        int8_t target;       /* corun_target_t */
        int8_t id;
        uint8_t flags;       /* CORUN_F_* — model selector + per-session toggles (see below) */
        uint8_t _pad;
        /* INPUT ownership. Stored ALWAYS as a keep-mask internally (CORUN_GRP_*
         * the tool owns; the rest cede to the peer) so every routing site uses
         * one representation. New cede-model tools express intent as a cede-list
         * and the host stores the complement via corun_cede_to_keep() — see
         * CORUN_F_CEDE_MODEL. Legacy tools write keep bits directly. */
        uint32_t keep_mask;
        /* LED ownership; 0 = follow keep_mask (the common "own both" case) UNLESS
         * CORUN_F_LED_DISTINCT is set, in which case this mask is authoritative
         * even when 0. Lets a tool paint a surface while ceding its presses (e.g.
         * dAVEBOx draws the track-button clip indicator but cedes the press). */
        uint32_t led_keep_mask;
    } corun;
    volatile uint8_t shadow_display_owner; /* display_owner_t: who currently owns the OLED. Independent of shadow_display_mode (which only says "shadow session active"). */
    /* 1=also strip Move's cable-0 sysex (RGB pad/clip/grid LEDs) during FULL
     * overtake, so a tool that forces Move's sequencer to keep running (e.g.
     * dAVEBOx Clock Follow) gets true full LED control instead of fighting
     * Move's repaints. Opt-in per tool (shadow_set_overtake_suppress_sysex);
     * default 0 leaves the existing sysex passthrough unchanged. This byte
     * reuses the former reserved[1] slot, but the struct still grew 72->76
     * because of corun.led_keep_mask above; CONTROL_BUFFER_SIZE was bumped to
     * match (shim creates the SHM and shadow_ui maps it via the same macro). */
    volatile uint8_t overtake_suppress_sysex;
    /* 1 = a canvas overlay is the active view (set by shadow_ui on canvas
     * open/close). While set, the shim ALSO forwards the master/jog capacitive
     * touch notes (8-9) to the shadow UI so canvas overlays can react to jog
     * touch (e.g. show a nav overlay while the wheel is touched). Knob touches
     * (0-7) are forwarded unconditionally as before; nothing else changes. */
    volatile uint8_t canvas_input;
    /* Set-select ACTUATOR (standalone sessions). Armed mid-session only, by a
     * tool calling shadow_select_arm(pad): the shim walks Move into its native
     * Set Overview, replays the pre-queued pad so Move loads that set, and the
     * selection resumes the parked tool. There is NO user surface — the shadow
     * UI owns the OLED with a "Loading <project>" screen and every physical
     * control is a no-op behind it. 1 = a run is in progress. Cleared by the
     * shadow UI (shadow_select_phase_end) when the selection lands; the shim
     * treats 0 as "fully inert", so an ordinary install never enters any of
     * these code paths.
     * (Historical: this was once a BOOT gate that held the session at Move's
     * native picker as a user surface, armed by a select_phase marker file.
     * Retired 2026-08-07 — selection is the module's own pad picker now.) */
    volatile uint8_t select_phase;
    /* Launch trigger. Written by the shim once the replayed pad's load has
     * settled, consumed (auto-clear) by the shadow UI via
     * shadow_select_get_launch():
     *   -1    none pending
     *   0-31  pad index (== the set's user.song-index; pad note 68+k ↔ index k) */
    volatile int8_t select_launch;
    /* 1 = the entry machine has finished walking Move into its overview, so
     * the queued pad can be replayed. The loading screen shows an "opening"
     * state while 0. */
    volatile uint8_t select_ready;
    /* The pad index (0-31) to select, written by shadow_select_arm(pad) BEFORE
     * it raises select_phase. A MAILBOX: the shim consumes it at arm time and
     * must not clear it on phase-down frames, or the gap between the armer's
     * two writes loses the pad and the run hangs (observed). shadow_select_arm
     * refuses a pad outside 0-31, so a run always has one. */
    volatile int8_t select_queue;
    /*
     * Runtime button claim: one bit per CC number (bit cc&7 of byte cc>>3).
     * A set bit withholds that CC from Move firmware and forwards it to the
     * shadow UI instead, so a module can build its own gestures on a button
     * without a press ALSO firing Move's action behind the screen.
     *
     * Opt-in on purpose. #154 blocked Undo/Copy/Delete unconditionally whenever
     * the shadow display was up and was reverted in #175 because it stole
     * Move's native Undo during ordinary chain use. This is the runtime
     * complement to the STATIC capabilities.claims_ccs / claims_edit_ccs:
     * shadow_ui reconciles it from whichever module's UI is actually on
     * screen, so Move keeps its own buttons everywhere else. The shim refuses
     * bits for the controls the host itself owns (Shift, Menu, Back, jog,
     * knobs, Mute, tracks) whatever is set here. Same shape as pad_block.
     *
     * APPENDED, like save_stems above: sizeof is a contract between two
     * binaries. Appending is free; inserting is not.
     */
    volatile uint8_t claim_cc_bits[16];
    /*
     * 1 = the shim ALSO forwards hardware pad notes (68-99) to the shadow UI,
     * passively: nothing is blocked, the pad still plays. The knob grid sets it
     * while the component on screen declared child_press_param /
     * focus_press_param (upstream #426) and clears it when it leaves; the shim
     * drops it when the display closes. APPENDED, like claim_cc_bits.
     */
    volatile uint8_t pad_observe;
    /*
     * The POWER button, for an overtake module that answers it itself.
     * power_claim: 1 = the module on screen (overtake mode 2) handles power.
     * Move still gets every power SysEx (src/host/shim_power_gate.h says
     * why); when Move announces its prompt, the host closes it with Back and
     * the press goes to the module instead. Set and cleared by the module
     * (host_power_claim), cleared by the host when the module stops owning
     * the screen.
     * power_button / power_value: the first byte (flags) and value byte of
     * each power SysEx seen while claimed, for shadow_ui's log only.
     * power_seen: 1 = such a message is waiting; stored LAST by the shim (SPI
     * thread), read and cleared by shadow_ui (shadow_get_power_button).
     * APPENDED.
     */
    volatile uint8_t power_claim;
    volatile uint8_t power_button;
    volatile uint8_t power_value;
    volatile uint8_t power_seen;
    /*
     * power_prompt: 1 = Move raised its power prompt while claimed — the
     * press for the module. Set by the D-Bus handler
     * (shim_power_prompt_claimed), read and cleared by shadow_ui
     * (shadow_get_power_button). APPENDED.
     */
    volatile uint8_t power_prompt;
    /*
     * testd_param_pid: the pid of the schwung-testd that owns SHM_TESTD_PARAM,
     * 0 = none. Written by the daemon (after creating the segment; cleared on
     * exit). Read only by the shim WORKER (~5 Hz), which maps the mailbox while
     * this names a live process and unmaps it otherwise — so a SIGKILLed daemon
     * is noticed too. The SPI thread never reads it. A pid rather than a flag
     * so a restarted daemon (a new segment) is told apart from the old one.
     * APPENDED.
     */
    volatile uint32_t testd_param_pid;
    /*
     * native_session: 1 = this session runs without Move (host/native_host.h).
     * Written by the shim at init, every time (the segment outlives us); read
     * by shadow_ui (host_native_session). APPENDED.
     */
    volatile uint8_t native_session;
} shadow_control_t;

/* select_launch sentinel: no trigger pending. */
#define SELECT_LAUNCH_NONE   (-1)

/* Co-run control-surface groups. A co-running overtake tool declares which
 * groups it KEEPS (corun_keep_mask); every other group's input cedes to the
 * co-run UI (Schwung's chain editor, or Move firmware). One canonical
 * event->group map (corun_group_for_event) is shared by every routing site so
 * the let-through and suppress-from-tool decisions can never drift apart. */
/* Single discrete buttons each get their own bit; continuous/multi-key surfaces
 * (pads, steps, knobs, touch, the track-button row, jog) are one group each
 * (per-key co-run ownership isn't meaningful). Bit 15 is reserved for the legacy
 * CORUN_KEEP_BACK flag and bit 26 is CORUN_KEEP_BACK_TOP_EXIT; new groups skip
 * both and stay <= 30 so the JS-side signed `| 0` coercion never sees a
 * negative mask. */
#define CORUN_GRP_OLED          (1u << 0)
#define CORUN_GRP_PADS          (1u << 1)
#define CORUN_GRP_STEPS         (1u << 2)
/* Bit 3 retired: TRANSPORT is now the composite of the real transport buttons
 * (defined below). The old single-bit value is reserved/unused — it was never
 * returned by corun_group_for_event, so nothing routed on it. */
/* The jog is TWO groups: a tool may keep the click and cede the turn (a click
 * it wants to time — hold for one thing, tap for another — while the peer keeps
 * scrolling), or the reverse. CORUN_GRP_JOG is both, and is what every mask
 * written before the split means: keep it and both stay, omit it and both cede. */
#define CORUN_GRP_JOG_TURN      (1u << 4)  /* jog turn (CC 14) */
#define CORUN_GRP_JOG_CLICK     (1u << 27) /* jog click (CC 3) */
#define CORUN_GRP_JOG           (CORUN_GRP_JOG_TURN | CORUN_GRP_JOG_CLICK)
#define CORUN_GRP_TRACK_BUTTONS (1u << 5)  /* CC 40-43 */
#define CORUN_GRP_KNOBS         (1u << 6)  /* CC 71-78 */
#define CORUN_GRP_MASTER        (1u << 7)  /* CC 79 */
#define CORUN_GRP_SHIFT         (1u << 8)  /* CC 49 */
#define CORUN_GRP_BACK          (1u << 9)  /* CC 51 */
#define CORUN_GRP_MENU          (1u << 10) /* CC 50 */
#define CORUN_GRP_TOUCH         (1u << 11) /* capacitive-touch notes 0-9 */
#define CORUN_GRP_MUTE          (1u << 12) /* CC 88 */
/* Discrete transport + edit + nav buttons — each independently keep/cede-able. */
#define CORUN_GRP_PLAY          (1u << 13) /* CC 85 */
#define CORUN_GRP_REC           (1u << 14) /* CC 86 */
#define CORUN_GRP_SAMPLE        (1u << 16) /* CC 118 (Record/Sample) */
#define CORUN_GRP_LOOP          (1u << 17) /* CC 58 */
#define CORUN_GRP_COPY          (1u << 18) /* CC 60 */
#define CORUN_GRP_DELETE        (1u << 19) /* CC 119 */
#define CORUN_GRP_UNDO          (1u << 20) /* CC 56 */
#define CORUN_GRP_CAPTURE       (1u << 21) /* CC 52 */
#define CORUN_GRP_NAV_UP        (1u << 22) /* CC 55 */
#define CORUN_GRP_NAV_DOWN      (1u << 23) /* CC 54 */
#define CORUN_GRP_NAV_LEFT      (1u << 24) /* CC 62 */
#define CORUN_GRP_NAV_RIGHT     (1u << 25) /* CC 63 */

/* Convenience composites — keep/cede a cluster in one bit-op (optional). */
#define CORUN_GRP_TRANSPORT (CORUN_GRP_PLAY | CORUN_GRP_REC | CORUN_GRP_SAMPLE | CORUN_GRP_LOOP)
#define CORUN_GRP_NAV       (CORUN_GRP_NAV_UP | CORUN_GRP_NAV_DOWN | CORUN_GRP_NAV_LEFT | CORUN_GRP_NAV_RIGHT)
#define CORUN_GRP_EDIT      (CORUN_GRP_COPY | CORUN_GRP_DELETE | CORUN_GRP_UNDO | CORUN_GRP_CAPTURE)

/* The buttons that were UNCLASSIFIED before the cede model. A legacy keep-list
 * tool (CORUN_F_CEDE_MODEL clear) never named these, so they stay with the tool
 * regardless of its keep_mask — the byte-for-byte legacy carve-out. */
#define CORUN_GRP_EXTENDED_ALL (CORUN_GRP_TRANSPORT | CORUN_GRP_EDIT | CORUN_GRP_NAV)

/* Every routable group bit — the universe over which a cede-mask is complemented
 * into an internal keep-mask (corun_cede_to_keep). Excludes bit 3 (retired) and
 * bit 15 (the CORUN_KEEP_BACK legacy flag). */
#define CORUN_GRP_ALL (CORUN_GRP_OLED | CORUN_GRP_PADS | CORUN_GRP_STEPS | CORUN_GRP_JOG \
    | CORUN_GRP_TRACK_BUTTONS | CORUN_GRP_KNOBS | CORUN_GRP_MASTER | CORUN_GRP_SHIFT \
    | CORUN_GRP_BACK | CORUN_GRP_MENU | CORUN_GRP_TOUCH | CORUN_GRP_MUTE | CORUN_GRP_EXTENDED_ALL)

/* corun.flags bits. */
#define CORUN_F_CEDE_MODEL  (1u << 0) /* keep_mask is a complemented cede-mask; extended buttons participate */
#define CORUN_F_OWN_BACK    (1u << 1) /* tool handles Back itself (no framework auto-exit); cede model */
#define CORUN_F_LED_DISTINCT (1u << 2) /* led_keep_mask is authoritative even when 0 (don't follow keep_mask) */

/* Legacy default keep-set: the canonical sequencer-style co-run split — tool
 * keeps pads, step buttons, transport, Menu, and Mute; cedes the nav surface +
 * screen. Used whenever a LEGACY tool leaves keep_mask == 0. */
#define CORUN_KEEP_DEFAULT (CORUN_GRP_PADS | CORUN_GRP_STEPS | CORUN_GRP_TRANSPORT | CORUN_GRP_MENU | CORUN_GRP_MUTE)

/* Legacy opt-out flag (bit 15, lives in a legacy tool's keep_mask): when set the
 * framework does NOT auto-exit on Back — Back routes per the keep_mask. Cede-model
 * tools use CORUN_F_OWN_BACK instead. Kept for byte-identical legacy behavior. */
#define CORUN_KEEP_BACK (1u << 15)

/* Opt-in flag (bit 26, lives in keep_mask like CORUN_KEEP_BACK): in a
 * Move-native co-run, Back pressed at the TOP of Move's own editor ends the
 * co-run. Move answers every Back that climbs a level with a screen
 * announcement and a Back at the top with silence, so a silent Back is the
 * top (corun_back_top.h). No routing group ever returns this bit. */
#define CORUN_KEEP_BACK_TOP_EXIT (1u << 26)

/* Map a raw cable-0 MIDI event to its control-surface group, or 0 if it isn't a
 * routable surface control (sensor CCs like the mic/speaker plug-detect 114/115
 * — those can't be ceded and always stay with the tool). type is the status
 * nibble (0xB0 CC, 0x90/0x80 note); d1 the data byte. Every routable input is
 * now classified; whether an extended button actually participates in keep/cede
 * depends on the model (legacy carve-out, see corun_event_owner). */
static inline uint32_t corun_group_for_event(uint8_t type, uint8_t d1) {
    if (type == 0xB0) {
        switch (d1) {
            case 3:  return CORUN_GRP_JOG_CLICK;
            case 14: return CORUN_GRP_JOG_TURN;
            case 40: case 41: case 42: case 43: return CORUN_GRP_TRACK_BUTTONS;
            case 49: return CORUN_GRP_SHIFT;
            case 50: return CORUN_GRP_MENU;
            case 51: return CORUN_GRP_BACK;
            case 79: return CORUN_GRP_MASTER;
            case 88: return CORUN_GRP_MUTE;
            case 85: return CORUN_GRP_PLAY;
            case 86: return CORUN_GRP_REC;
            case 118: return CORUN_GRP_SAMPLE;
            case 58: return CORUN_GRP_LOOP;
            case 60: return CORUN_GRP_COPY;
            case 119: return CORUN_GRP_DELETE;
            case 56: return CORUN_GRP_UNDO;
            case 52: return CORUN_GRP_CAPTURE;
            case 55: return CORUN_GRP_NAV_UP;
            case 54: return CORUN_GRP_NAV_DOWN;
            case 62: return CORUN_GRP_NAV_LEFT;
            case 63: return CORUN_GRP_NAV_RIGHT;
            default: if (d1 >= 71 && d1 <= 78) return CORUN_GRP_KNOBS;
                     return 0;
        }
    }
    if (type == 0x90 || type == 0x80) {
        if (d1 <= 9) return CORUN_GRP_TOUCH;
        if (d1 >= 16 && d1 <= 31) return CORUN_GRP_STEPS; /* step-button row */
        if (d1 >= 68 && d1 <= 99) return CORUN_GRP_PADS;
    }
    return 0;
}

/* Translate a module's cede-list into the internal keep-mask: it keeps the whole
 * routable surface except what it cedes. Used by the host's cede-model API. */
static inline uint32_t corun_cede_to_keep(uint32_t cede_mask) {
    return (~cede_mask) & CORUN_GRP_ALL;
}

/* Effective input keep-mask. Cede-model tools store a complete complemented mask
 * (keep_mask==0 legitimately means "keep nothing / cede everything"), so it is
 * returned verbatim. Legacy tools leave keep_mask==0 to mean "default split". */
static inline uint32_t corun_keep_mask_eff(const volatile shadow_control_t *ctrl) {
    if (!ctrl) return CORUN_KEEP_DEFAULT;
    if (ctrl->corun.flags & CORUN_F_CEDE_MODEL) return ctrl->corun.keep_mask;
    return ctrl->corun.keep_mask ? ctrl->corun.keep_mask : CORUN_KEEP_DEFAULT;
}

/* Effective LED keep-mask: which groups the tool owns for LED stripping. A tool
 * that paints a surface but cedes its input sets led_keep_mask separately. When
 * unset (0) and not flagged distinct, LED ownership follows the input mask, so
 * the common case (own both) needs no extra call. CORUN_F_LED_DISTINCT makes the
 * led mask authoritative even at 0 (needed by cede-model tools, where 0 is a
 * meaningful "cede all LEDs" value rather than the follow sentinel). */
static inline uint32_t corun_led_keep_mask_eff(const volatile shadow_control_t *ctrl) {
    if (!ctrl) return CORUN_KEEP_DEFAULT;
    uint32_t led = ctrl->corun.led_keep_mask;
    if ((ctrl->corun.flags & CORUN_F_LED_DISTINCT) || led) return led;
    return corun_keep_mask_eff(ctrl);
}

/* Co-run target. Stored in shadow_control->corun.target as int8_t. */
typedef enum {
    CORUN_TARGET_NONE        = 0,
    CORUN_TARGET_CHAIN_EDIT  = 1, /* Schwung chain editor co-runs (id = chain slot 0-3) */
    CORUN_TARGET_MOVE_NATIVE = 2, /* Move firmware co-runs (id = tool track 0-7) */
} corun_target_t;

/* OLED ownership during a co-run / shadow session. Stored as uint8_t. */
typedef enum {
    DISPLAY_OWNER_TOOL          = 0, /* the active tool (default, including non-shadow Move mode) */
    DISPLAY_OWNER_SCHWUNG_UI    = 1, /* the schwung shadow UI (overtake menu, chain editor, …) */
    DISPLAY_OWNER_MOVE_FIRMWARE = 2, /* Move firmware (during move_native co-run) */
} display_owner_t;

/* Result of corun_event_owner: which side a given control-surface event belongs
 * to right now. Each call site switches on this once instead of mirroring the
 * `grp && !(keep_mask & grp)` check. */
typedef enum {
    CORUN_OWNER_TOOL = 0, /* event goes to the active tool */
    CORUN_OWNER_PEER,     /* event goes to the co-run UI (chain editor or Move firmware) */
    CORUN_OWNER_BOTH,     /* event reaches both (currently unused; reserved for future shared gestures) */
    CORUN_OWNER_NONE,     /* event is consumed by the framework, reaches neither (e.g. Back exit gesture during co-run) */
} corun_owner_t;

/* Accessors — never touch the corun struct directly. */
static inline int corun_active(const volatile shadow_control_t *ctrl) {
    return ctrl && ctrl->corun.target != CORUN_TARGET_NONE;
}
static inline corun_target_t corun_target(const volatile shadow_control_t *ctrl) {
    return ctrl ? (corun_target_t)ctrl->corun.target : CORUN_TARGET_NONE;
}
static inline int corun_id(const volatile shadow_control_t *ctrl) {
    return ctrl ? (int)(int8_t)ctrl->corun.id : -1;
}
static inline uint32_t corun_keep_mask(const volatile shadow_control_t *ctrl) {
    return ctrl ? ctrl->corun.keep_mask : 0;
}


/* Single source of truth for "who owns this event right now?". Both the sh_midi
 * let-through filter and the forward-to-shadow_ui suppress filter call this and
 * switch on the result. Adding a new corun target = extend this function; no
 * mirror checks anywhere else can drift. */
static inline corun_owner_t corun_event_owner(const volatile shadow_control_t *ctrl, uint8_t type, uint8_t d1) {
    if (!corun_active(ctrl)) return CORUN_OWNER_TOOL;
    uint32_t grp = corun_group_for_event(type, d1);
    int cede_model = (ctrl->corun.flags & CORUN_F_CEDE_MODEL) != 0;
    /* Back: framework-reserved as the exit gesture by default — the shim's own
     * handler ends the session on press, neither side sees the event. A tool that
     * prefers its own exit gesture signals it (cede model: CORUN_F_OWN_BACK;
     * legacy: CORUN_KEEP_BACK in keep_mask); Back then routes per the normal
     * keep/cede rule below (to the peer for sub-view nav unless the tool also
     * keeps CORUN_GRP_BACK). (Menu remains tool-owned by default.) */
    int own_back = cede_model ? (ctrl->corun.flags & CORUN_F_OWN_BACK)
                              : (ctrl->corun.keep_mask & CORUN_KEEP_BACK);
    if (grp == CORUN_GRP_BACK && !own_back) {
        return CORUN_OWNER_NONE;
    }
    if (!grp) return CORUN_OWNER_TOOL; /* unclassified (sensor) events stay with tool */
    /* A RUNTIME master-knob claim beats the cede, exactly as it beats the static
     * button_passthrough list in the shim filter. vol_block is raised and dropped
     * as a tool changes mode — dAVEBOx raises it only while Shift is held — so
     * this is not "the tool keeps the knob in co-run": a plain turn still reaches
     * Move and moves its master, and only the claimed gesture is the tool's.
     * Without it, Shift+volume in co-run moved MOVE's master instead of the
     * track's own level (Josh, 2026-08-25), which is the one thing the claim
     * exists to prevent.
     *
     * ⚠ The capacitive touch (note 8) travels WITH the CC, for the reason the
     * vol_block field comment gives: passing the touch alone still pops Move's
     * volume overlay — over Move's own screen here — showing a master that is
     * not the thing being moved. Note 8 ONLY: the other knob touches are
     * ordinary co-run knob events and must keep ceding. */
    if (ctrl->vol_block &&
        ((type == 0xB0 && d1 == 79) ||
         ((type == 0x90 || type == 0x80) && d1 == 8))) {
        return CORUN_OWNER_TOOL;
    }
    /* Legacy carve-out: a pre-cede tool never named the extended buttons, so they
     * stay with it regardless of its keep_mask — byte-identical to pre-cede
     * behavior. Cede-model tools govern the full surface uniformly (no carve-out). */
    if (!cede_model && (grp & CORUN_GRP_EXTENDED_ALL)) return CORUN_OWNER_TOOL;
    uint32_t keep = corun_keep_mask_eff(ctrl);
    return (keep & grp) ? CORUN_OWNER_TOOL : CORUN_OWNER_PEER;
}

/*
 * UI state structure for slot information.
 * Must fit within SHADOW_UI_BUFFER_SIZE bytes.
 */
typedef struct shadow_ui_state_t {
    uint32_t version;
    uint8_t slot_count;
    uint8_t reserved[3];
    uint8_t slot_channels[SHADOW_UI_SLOTS];      /* 0=all, 1-16=specific channel */
    uint16_t slot_volumes[SHADOW_UI_SLOTS];      /* 0-400 percentage */
    int8_t slot_forward_ch[SHADOW_UI_SLOTS];     /* -2=passthrough, -1=auto, 0-15=channel */
    char slot_names[SHADOW_UI_SLOTS][SHADOW_UI_NAME_LEN];
} shadow_ui_state_t;

/*
 * Parameter request structure for get/set operations.
 * Must fit within SHADOW_PARAM_BUFFER_SIZE bytes.
 */
typedef struct shadow_param_t {
    volatile uint8_t request_type;   /* 0=none, 1=set, 2=get */
    volatile uint8_t slot;           /* Which chain slot (0-3) */
    volatile uint8_t response_ready; /* Set by shim when response is ready */
    volatile uint8_t error;          /* Non-zero on error */
    volatile uint32_t request_id;    /* Monotonic request ID assigned by shadow UI */
    volatile uint32_t response_id;   /* Request ID this response corresponds to */
    volatile int32_t result_len;     /* Length of result, -1 on error */
    /* OTLP trace context (Phase 2b): shadow_ui stamps the open param.get span so
     * the shim can emit param.serve as its child. 0 = untraced. */
    volatile uint64_t trace_id;
    volatile uint64_t parent_span_id;
    char key[SHADOW_PARAM_KEY_LEN];
    char value[SHADOW_PARAM_VALUE_LEN];
} shadow_param_t;

/*
 * MIDI output structure for shadow UI to send MIDI to hardware.
 * Used by overtake modules (M8, MIDI Controller, etc.) to send MIDI
 * to external USB devices (cable 2) or control Move LEDs (cable 0).
 */
typedef struct shadow_midi_out_t {
    /* uint16_t, and it MUST be: the buffer is 512 bytes and this is a BYTE
     * offset into it. As a uint8_t it saturated at 255, so
     *   - only the first 63 packets of a 128-packet buffer were addressable,
     *     and the back half was never read at all;
     *   - `write_idx = write_offset + 4` wrapped 252 -> 0, silently rewinding
     *     the buffer so later packets overwrote earlier ones mid-flush;
     *   - the `write_offset + 4 <= SHADOW_MIDI_OUT_BUFFER_SIZE` bounds check
     *     in js_shadow_midi_send could never fire, because a uint8_t cannot
     *     reach 512. The guard read as a working overflow check and was dead.
     * This is the "~64 packets, >60/frame overflows" limit CLAUDE.md recorded
     * as a property of the buffer; it was a property of THIS FIELD. Widening it
     * costs nothing — it takes one of the reserved bytes, so sizeof is
     * unchanged and both mappers (shadow_ui.c:83, schwung_shim.c:3417) use
     * sizeof. */
    /* A single-producer single-consumer RING since upstream 988ed244: both
     * indices are free-running byte counts, the producer (shadow_ui) owns
     * write_idx and the bytes, the consumer (the shim) owns read_idx alone and
     * never writes the buffer. read_idx took the old `ready` + reserved byte,
     * so sizeof is unchanged. See ui_midi_out_ring.h. */
    volatile uint16_t write_idx;     /* producer: bytes ever written (mod 2^16) */
    volatile uint16_t read_idx;      /* consumer: bytes ever taken (mod 2^16) */
    uint8_t buffer[SHADOW_MIDI_OUT_BUFFER_SIZE];  /* USB-MIDI packets (4 bytes each) */
} shadow_midi_out_t;

/* The field above is load-bearing and its width is not obvious from its uses.
 * A byte offset into the buffer must be able to reach the end of it. */
_Static_assert((1ull << (8 * sizeof(((shadow_midi_out_t *)0)->write_idx))) >
                   SHADOW_MIDI_OUT_BUFFER_SIZE,
               "shadow_midi_out_t.write_idx cannot address its own buffer");

/* Room kept for everything that is NOT cable 0 (the Move's own LEDs, palette
 * SysEx): external USB MIDI on cable 2 above all. LED traffic is bulky and
 * self-healing — a refused LED write is reported, the caller does not cache it,
 * and the next repaint resends it — while a dropped external packet is lost for
 * good: a sustain-pedal release or a pitch bend returning to centre, left
 * hanging on the connected instrument. So cable 0 may fill the buffer only up
 * to this margin, and an LED flood can never crowd out external MIDI. */
#define SHADOW_MIDI_OUT_EXT_HEADROOM 64   /* bytes = 16 packets */

/* Does a `len`-byte message for `cable` fit, with `free_bytes` of ring room
 * left? The one admission rule, shared by the writer (shadow_ui.c
 * js_shadow_midi_send) and its test: cable 0 may not take the last
 * SHADOW_MIDI_OUT_EXT_HEADROOM bytes. Whole message or nothing — the writer
 * never lands a prefix (a truncated SysEx is a corrupt one). */
static inline int shadow_midi_out_admits(int free_bytes, int cable, int len) {
    int room = free_bytes - (cable == 0 ? SHADOW_MIDI_OUT_EXT_HEADROOM : 0);
    return len > 0 && len <= room;
}

/*
 * MIDI-to-DSP structure for shadow UI to send MIDI to chain DSP slots.
 * Used by overtake modules to route MIDI to sound generators/effects.
 * Messages are raw 3-byte MIDI (status, data1, data2), stored 4-byte aligned.
 * Byte 3 of each frame is the slot tag: 0 = dispatch by channel match
 * (legacy zero-pad), 1..N = deliver directly to slot tag-1.
 */
typedef struct shadow_midi_dsp_t {
    /* A single-producer single-consumer RING (ui_midi_dsp_ring.h), the same
     * discipline as shadow_midi_out_t: both indices are free-running byte
     * counts, the producer (shadow_ui) owns write_idx and the bytes, the
     * consumer (the shim) owns read_idx alone and never writes the buffer.
     * It replaced a write_idx + `ready` toggle whose drain reset write_idx to 0
     * and memset the buffer while shadow_ui could be appending — erasing a
     * frame the sender had been told was delivered. read_idx took `ready` and
     * the reserved byte, so sizeof is unchanged.
     *
     * uint16 and free-running: before that, write_idx was a uint8_t BYTE
     * OFFSET that could not reach 512, so the 65th frame of a flush wrapped
     * it to 0 and overwrote frame 1 (found 2026-09-15). */
    volatile uint16_t write_idx;     /* producer: bytes ever written (mod 2^16) */
    volatile uint16_t read_idx;      /* consumer: bytes ever taken (mod 2^16) */
    uint8_t buffer[SHADOW_MIDI_DSP_BUFFER_SIZE];  /* MIDI frames (4 bytes each: status, d1, d2, slot tag) */
} shadow_midi_dsp_t;

/* The field above is load-bearing and its width is not obvious from its uses.
 * A byte offset into the buffer must be able to reach the end of it. */
_Static_assert((1ull << (8 * sizeof(((shadow_midi_dsp_t *)0)->write_idx))) >
                   SHADOW_MIDI_DSP_BUFFER_SIZE,
               "shadow_midi_dsp_t.write_idx cannot address its own buffer");

/*
 * MIDI Inject ring — multi-producer, single-consumer SHM channel.
 * Lets multiple processes inject USB-MIDI packets into Move's MIDI_IN
 * buffer so Move firmware processes them as real hardware events.
 * Packets are 4-byte USB-MIDI format (CIN/cable, status, data1, data2).
 *
 * Producers (multiple, may run concurrently across processes):
 *   - JS host: shadow_ui.c:js_move_midi_inject_to_move (schwung_host)
 *   - Shim:    schwung_shim.c overtake-entry "shift off"
 *   - Shim:    schwung_shim.c overtake-exit 4× CC release
 *   - Shim:    shadow_midi.c:shadow_chain_midi_inject (cable-2 forwarder)
 *
 * Consumer (single, in shim's SPI thread, ~344 Hz):
 *   - shadow_midi.c:shadow_drain_midi_inject
 *
 * Design — bounded MPSC queue (Dmitry Vyukov's per-slot-sequence scheme):
 * an array of fixed slots, each carrying a `seq` number and one 4-byte
 * packet. Indices are monotonic and masked into the slot array; nothing
 * is ever reset or memset.
 *
 *   enqueue_pos — producers claim a slot by fetch/CAS-advancing this
 *                 monotonic counter; the slot is slots[pos & MASK].
 *   read_pos    — the single consumer's cursor; it advances only past
 *                 packets it has actually consumed.
 *   slot.seq    — publication state. Initialized to its index i. A
 *                 producer that claimed `pos` publishes by storing
 *                 seq = pos+1 (RELEASE); the consumer detects "ready"
 *                 when seq == read_pos+1 (ACQUIRE) and frees the slot for
 *                 a future lap by storing seq = pos + SLOTS (RELEASE).
 *
 * Why this and not a byte ring with alloc/commit cursors + a reset:
 *   - The consumer never resets cursors or memsets the buffer, so it
 *     cannot race a cross-process producer mid-write (the old reset path
 *     could satisfy a producer's commit-wait with reset-to-0 and let it
 *     write into wiped space → cable=0/CIN=0 packet → Move SIGABRT).
 *   - Producers never wait for each other to commit (no FIFO-commit spin),
 *     so a producer preempted between claim and publish cannot stall the
 *     SPI-thread producer on the realtime path. A preempted producer only
 *     delays the consumer past its one slot, and self-heals on resume.
 *   - All cursor/seq access is atomic — no volatile-store-vs-atomic-CAS
 *     data race.
 *
 * All producers MUST go through shadow_midi_inject_push() and the consumer
 * through shadow_midi_inject_peek()/_pop() in shadow_midi_inject_writer.h —
 * do not touch slots or cursors directly. Ad-hoc writers race the consumer
 * (a torn / zero packet reaches MIDI_IN, where cable=0/CIN=0 reads as "misc
 * function" and Move firmware aborts — see shadow_midi.c).
 *
 * The SHM must be initialized once by its creator (the shim) via
 * shadow_midi_inject_init() before any producer maps it — zero-fill alone
 * is NOT a valid initial state (it needs seq[i] = i). Layout/size changed
 * vs the prior byte-ring, so shim + schwung_host must be built together.
 */
#define SHADOW_MIDI_INJECT_SLOTS 64   /* power of two; ring capacity in packets */
#define SHADOW_MIDI_INJECT_MASK  (SHADOW_MIDI_INJECT_SLOTS - 1)

typedef struct shadow_midi_inject_slot_t {
    uint32_t seq;        /* publication sequence (accessed via __atomic_*) */
    uint8_t  pkt[4];     /* one 4-byte USB-MIDI packet (cable/CIN, status, d1, d2) */
} shadow_midi_inject_slot_t;   /* 8 bytes, naturally aligned */

typedef struct shadow_midi_inject_t {
    uint32_t enqueue_pos;   /* producer claim cursor (monotonic, __atomic_*) */
    uint32_t read_pos;      /* single-consumer cursor (monotonic, __atomic_*) */
    shadow_midi_inject_slot_t slots[SHADOW_MIDI_INJECT_SLOTS];
} shadow_midi_inject_t;

/*
 * Cable-2 (external USB) MIDI channel remap table.
 * Active overtake module writes; shim reads on every SPI frame and
 * rewrites the channel byte of cable-2 MIDI_IN events before Move
 * firmware processes them. Solves the cable-2 echo cascade by
 * remapping in-place rather than re-injecting from JS.
 *
 * Disabled globally whenever any chain slot is configured forward=THRU
 * (MPE passthrough). Reset to all-passthrough by the shim on overtake
 * exit (forced — never trusted to JS, since shadow_ui cleanup may not
 * run on crash).
 */
typedef struct schwung_ext_midi_remap_t {
    volatile uint8_t version;        /* 1 = current contract version */
    volatile uint8_t enabled;        /* 0 = bypass, 1 = active */
    volatile uint8_t remap[16];      /* remap[in_ch] = out_ch (0-indexed).
                                      * 0xFF = passthrough for that channel. */
    uint8_t _reserved[46];           /* reserved for v2 (per-source remap, etc) */
} schwung_ext_midi_remap_t;          /* 64 bytes total */

#define EXT_MIDI_REMAP_PASSTHROUGH 0xFF
#define EXT_MIDI_REMAP_BLOCK       0xFE  /* block note-ons from Move; shadow_ui still sees original */
/* 0x80 | out_ch (0x80..0x8F): remap to out_ch like a plain entry, AND keep the
 * channel's NOTE-ONS from Move -- the tool plays them itself (through effects
 * of its own) while everything else (CC, pressure, bend) still reaches Move on
 * out_ch. A tool using it maps every input channel it listens on, out_ch's own
 * included, since the hold is found from the remapped channel. */
#define EXT_MIDI_REMAP_HOLD_NOTES  0x80
#define EXT_MIDI_REMAP_VERSION     1

/*
 * Web UI param set ring — web server writes, shim drains each audio block.
 * Fire-and-forget: no response needed. ~3ms latency (one audio block).
 * Uses linear buffer with toggle-ready pattern (same as MIDI inject).
 */
typedef struct web_param_set_entry_t {
    uint8_t slot;
    uint8_t reserved[3];
    char key[WEB_PARAM_KEY_LEN];
    char value[WEB_PARAM_VALUE_LEN];
} web_param_set_entry_t;

typedef struct web_param_set_ring_t {
    volatile uint8_t write_idx;    /* Web server increments after writing */
    volatile uint8_t ready;        /* Toggle to signal new data */
    volatile uint8_t reserved[2];
    web_param_set_entry_t entries[WEB_PARAM_SET_ENTRIES];
} web_param_set_ring_t;

/*
 * Web UI param notify ring — shim writes when params change, web server reads.
 * Pushes changed values to browser via WebSocket without polling.
 */
typedef struct web_param_notify_entry_t {
    uint8_t slot;
    uint8_t reserved[3];
    char key[WEB_PARAM_KEY_LEN];
    char value[WEB_PARAM_VALUE_LEN];
} web_param_notify_entry_t;

typedef struct web_param_notify_ring_t {
    volatile uint8_t write_idx;    /* Shim increments after writing */
    volatile uint8_t ready;        /* Toggle to signal new data */
    volatile uint8_t reserved[2];
    web_param_notify_entry_t entries[WEB_PARAM_NOTIFY_ENTRIES];
} web_param_notify_ring_t;

/*
 * Autosave dirty hints for web-originated writes (the direct-set path).
 *
 * The autosave dirty masks live in shadow_ui (the JS sidecar process), fed by
 * shadow_set_param_common — but a browser edit rides the web-set ring into the
 * SHIM's shadow_direct_set_param and never enters that process, so it was only
 * persisted by transition flushes. The shim ORs bits here after each
 * successful direct set; shadow_ui exchanges them to 0 each tick and folds
 * them into its own masks. Lock-free (fetch_or / exchange), one word each.
 *
 * fxbus_mask uses the same encoding as shadow_ui's autosave scheduler:
 *   bit 0 master · bit 1 send A · bit 2 send B · bit (8+n) Move bus n (0-based)
 * The FXBUS_DIRTY_* defines below are that encoding's single home — both
 * writers must use them, never a local copy.
 */
#define FXBUS_DIRTY_MASTER     (1u << 0)
#define FXBUS_DIRTY_SEND_A     (1u << 1)
#define FXBUS_DIRTY_SEND_B     (1u << 2)
#define FXBUS_DIRTY_MOVE_SHIFT 8

typedef struct web_write_dirty_t {
    volatile uint32_t slot_mask;  /* chain slots, bit per slot index */
    volatile uint32_t fxbus_mask; /* FXBUS_DIRTY_* encoding above */
    uint8_t reserved[56];         /* 64 bytes total, matching the launcher wipe glob */
} web_write_dirty_t;

/*
 * Screen reader message structure.
 * Supports both D-Bus announcements and on-device TTS.
 * Shadow UI writes text and updates fields, shim reads and processes.
 */
typedef struct shadow_screenreader_t {
    volatile uint32_t sequence;      /* Incremented for each new message (TTS) */
    volatile uint32_t timestamp_ms;  /* Timestamp of message (for rate limiting) */
    char text[SHADOW_SCREENREADER_TEXT_LEN];
} shadow_screenreader_t;

/* ============================================================================
 * Overlay State (sampler/skipback, shared from shim to shadow UI)
 * ============================================================================ */

#define SHADOW_OVERLAY_NONE       0
#define SHADOW_OVERLAY_SAMPLER    1
#define SHADOW_OVERLAY_SKIPBACK   2
#define SHADOW_OVERLAY_SHIFT_KNOB 3
#define SHADOW_OVERLAY_SET_PAGE   4

#define SHADOW_SAMPLER_IDLE       0
#define SHADOW_SAMPLER_ARMED      1
#define SHADOW_SAMPLER_RECORDING  2
#define SHADOW_SAMPLER_PREROLL    3
#define SHADOW_SAMPLER_PAUSED    4

/*
 * Overlay state structure for communication from shim to shadow UI.
 * The shim publishes sampler/skipback state here; JS reads it to render overlays.
 * Must fit within SHADOW_OVERLAY_BUFFER_SIZE bytes.
 */
typedef struct shadow_overlay_state_t {
    volatile uint32_t sequence;             /* Incremented on state change; JS polls cheaply */

    volatile uint8_t  overlay_type;         /* NONE / SAMPLER / SKIPBACK */
    volatile uint8_t  sampler_state;        /* IDLE / ARMED / RECORDING / PREROLL / PAUSED */
    volatile uint8_t  sampler_source;       /* 0=Resample, 1=Move Input */
    volatile uint8_t  sampler_cursor;       /* 0=Source menu, 1=Duration menu */

    volatile uint8_t  sampler_fullscreen;   /* 1 = fullscreen takeover */
    volatile uint8_t  skipback_active;      /* 1 = show toast */
    volatile uint16_t sampler_duration_bars; /* 0=until stop, 1/2/4/8/16 */

    volatile int16_t  sampler_vu_peak;      /* Raw peak (0-32767), updated at audio rate */
    volatile uint16_t sampler_bars_completed;
    volatile uint16_t sampler_target_bars;
    volatile uint16_t sampler_overlay_timeout;  /* Frames left for "saved" msg */
    volatile uint16_t skipback_overlay_timeout; /* Frames left for toast */

    volatile uint32_t sampler_samples_written;
    volatile uint32_t sampler_clock_count;
    volatile uint32_t sampler_target_pulses;
    volatile uint32_t sampler_fallback_blocks;
    volatile uint32_t sampler_fallback_target;
    volatile uint8_t  sampler_clock_received;
    volatile uint8_t  transport_playing;       /* 1 = MIDI Start seen, 0 = MIDI Stop seen */

    /* Shift+knob overlay */
    volatile uint8_t  shift_knob_active;        /* 1 = showing shift+knob overlay */
    volatile uint16_t shift_knob_timeout;       /* Frames remaining */
    char shift_knob_patch[64];                  /* Patch/slot name */
    char shift_knob_param[64];                  /* Parameter name */
    char shift_knob_value[32];                  /* Parameter value */

    /* RESERVED (set-page overlay died in P3) — keep for SHM layout */
    volatile uint8_t  set_page_active;
    volatile uint8_t  set_page_current;
    volatile uint8_t  set_page_total;
    volatile uint8_t  set_page_loading;
    volatile uint16_t set_page_timeout;

    /* Preroll state */
    volatile uint8_t  sampler_preroll_enabled;    /* 0=off, 1=on */
    volatile uint8_t  sampler_preroll_active;     /* 1 = currently in preroll countdown */
    volatile uint16_t sampler_preroll_bars_done;  /* Bars completed in preroll */

    volatile float    sampler_bpm;                /* Project BPM from MIDI clock or fallback */

    /* Pad LED colors (notes 68-99, written by shim from Move's MIDI_OUT cache).
     * Index 0 = note 68 (track 4 pad A), index 31 = note 99 (track 1 pad H). */
    volatile uint8_t  pad_led_colors[32];  /* velocity/color for each pad */
} shadow_overlay_state_t;

/* ============================================================================
 * Test-stream rings (Phase 2 of E2E test infra, flagist0/schwung#2)
 * ============================================================================
 *
 * SPSC channel: shim writes, schwung-testd reads. Used to expose
 * shim-internal events (currently: every MIDI_OUT packet observed in
 * Move's mailbox each SPI frame) to a subscribed test runner so it can
 * assert on the sequence of events emitted between two test actions.
 *
 * Capture is gated by `enabled` — daemon sets it on first SUBSCRIBE,
 * clears it on UNSUBSCRIBE. When disabled the shim's per-frame check is
 * one atomic load + a branch (~1 ns), so the cost is negligible when
 * tests aren't running.
 *
 * Ring uses a monotonic uint32 sequence cursor: writer keeps incrementing
 * `write_seq` and storing into `buffer[write_seq % CAPACITY]`. Reader tracks
 * its own `last_read`; if the writer ran more than CAPACITY events past the
 * reader, the oldest were overwritten — reader fast-forwards and increments
 * dropped. Single producer (shim SPI post-transfer) + single consumer
 * (schwung-testd); ACQUIRE/RELEASE on write_seq carries the buffer writes.
 */

#define TEST_STREAM_CAPACITY 1024  /* events per channel (8 KB / channel) */

typedef struct test_stream_event {
    uint32_t frame;     /* shim_counter at capture time */
    uint8_t  pkt[4];    /* USB-MIDI packet: cable+CIN, status, d1, d2 */
} test_stream_event_t;  /* 8 bytes — keep tight */

typedef struct test_stream_shm {
    volatile uint32_t enabled;     /* 0 = no capture, 1 = capturing */
    volatile uint32_t write_seq;   /* monotonic event count (mod CAPACITY = slot) */
    volatile uint32_t dropped;     /* total events dropped since enabled (informational) */
    volatile uint32_t reserved;
    test_stream_event_t buffer[TEST_STREAM_CAPACITY];
} test_stream_shm_t;

/* Compile-time size checks */
typedef char test_stream_size_check[(sizeof(test_stream_shm_t) == 16 + TEST_STREAM_CAPACITY * 8) ? 1 : -1];
typedef char shadow_control_size_check[(sizeof(shadow_control_t) <= CONTROL_BUFFER_SIZE) ? 1 : -1];
typedef char shadow_ui_state_size_check[(sizeof(shadow_ui_state_t) <= SHADOW_UI_BUFFER_SIZE) ? 1 : -1];
typedef char shadow_param_size_check[(sizeof(shadow_param_t) <= SHADOW_PARAM_BUFFER_SIZE) ? 1 : -1];
typedef char shadow_screenreader_size_check[(sizeof(shadow_screenreader_t) <= SHADOW_SCREENREADER_BUFFER_SIZE) ? 1 : -1];
typedef char shadow_overlay_size_check[(sizeof(shadow_overlay_state_t) <= SHADOW_OVERLAY_BUFFER_SIZE) ? 1 : -1];
typedef char schwung_ext_midi_remap_size_check[(sizeof(schwung_ext_midi_remap_t) == 64) ? 1 : -1];

#endif /* SHADOW_CONSTANTS_H */
