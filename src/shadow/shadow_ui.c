/*
 * Shadow UI Host
 *
 * Minimal QuickJS runtime that renders a shadow UI into shared memory
 * while stock Move continues running. Input arrives via shadow MIDI shm.
 */

#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <stdbool.h>
#include <unistd.h>
#include <fcntl.h>
#include <errno.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <sched.h>
#include <limits.h>
#include <time.h>
#include <dirent.h>
#include <ifaddrs.h>
#include <net/if.h>
#include <arpa/inet.h>
#include <netinet/in.h>

#include "quickjs.h"
#include "quickjs-libc.h"

#include "host/js_display.h"
#include "host/shadow_constants.h"
#include "host/shadow_param_queue.h"
#include "host/shadow_param_lane.h"
#include "host/shadow_param_lane_policy.h"
#include "host/shadow_dirty_policy.h"
#include "host/fx_bus_key.h"
#include "host/shadow_shm_util.h"
#include "host/ui_publish_shm.h"
#define MOVE_INFO_NO_READER
#include "host/move_info.h"
#include "host/js_host_common.h"
#include "host/shadow_midi_inject_writer.h"
#include "host/ui_midi_ring.h"
#include "host/ui_midi_out_ring.h"
#include "host/ui_midi_dsp_ring.h"
#include "../host/unified_log.h"
#include "host/schwung_trace.h"
#include "host/surface_trace.h"   /* Phase 2: JS-side OTLP spans (js.tick, param.get) */

#define SAMPLER_CMD_PATH SCHWUNG_INSTALL_DIR "/sampler_cmd_path.txt"

static uint8_t *shadow_ui_midi_shm = NULL;
static uint8_t *shadow_display_shm = NULL;
static shadow_control_t *shadow_control = NULL;
static shadow_ui_state_t *shadow_ui_state = NULL;
static shadow_param_t *shadow_param = NULL;
static shadow_midi_out_t *shadow_midi_out = NULL;
static shadow_midi_dsp_t *shadow_midi_dsp = NULL;
static shadow_midi_inject_t *shadow_midi_inject = NULL;
static schwung_ext_midi_remap_t *ext_midi_remap = NULL;
static shadow_screenreader_t *shadow_screenreader = NULL;
static shadow_overlay_state_t *shadow_overlay = NULL;
static web_write_dirty_t *web_write_dirty = NULL; /* shim's autosave hints for web-originated writes */
/* The param LANE to the shim (host/shadow_param_lane.h). This process is the
 * PRODUCER and never writes `version` — the shim stamps it once, at creation,
 * and until we observe that stamp spl_push refuses and every write takes the
 * mailbox. NULL (segment absent) reads the same way. */
static shadow_param_lane_t *shadow_param_lane = NULL;

static int global_exit_flag = 0;
static uint8_t last_midi_ready = 0;
static const char *shadow_ui_pid_path = SCHWUNG_INSTALL_DIR "/shadow_ui.pid";

/* Checksum helper for debug logging - unused in production */
static uint32_t shadow_ui_checksum(const unsigned char *buf, size_t len) {
    uint32_t sum = 0;
    for (size_t i = 0; i < len; i++) {
        sum = (sum * 33u) ^ buf[i];
    }
    return sum;
}

/* Display state - use shared buffer for packing */
static unsigned char packed_buffer[DISPLAY_BUFFER_SIZE];

/* =========================================================================
 * Param-lane trace: the "instrumented session" for a fresh-project boot
 * =========================================================================
 * shadow_ui is NOT the realtime process — it is an ordinary SCHED_OTHER
 * child — so a file-gated trace here is allowed where the same thing in the
 * shim's SPI callback would not be. Gated the way otlp_trace_on gates span
 * export (schwung_trace.c) and debug_log_on gates the unified logger: a touch
 * file under the install dir, checked ONCE at startup, so touching it
 * mid-session does nothing until the next launch.
 *
 * It logs the first 3 SECONDS after the FIRST push and then goes silent by
 * itself. That window is deliberately the boot burst — the routes, defaults
 * and picker writes a fresh project emits — which is the thing worth reading
 * and also the thing that would drown the log if it never stopped.
 */
#define PARAM_LANE_TRACE_FILE   SCHWUNG_INSTALL_DIR "/param_lane_trace_on"
#define PARAM_LANE_TRACE_MS     3000
#define PARAM_LANE_TRACE_VALUE  40      /* value bytes echoed per line */

static int      g_lane_trace_on = 0;    /* touch file present at startup */
static uint64_t g_lane_trace_t0_ms = 0; /* first push; 0 = not started */

static void param_lane_trace_init(void) {
    g_lane_trace_on = (access(PARAM_LANE_TRACE_FILE, F_OK) == 0);
    if (g_lane_trace_on)
        unified_log("param_lane", LOG_LEVEL_DEBUG,
                    "trace armed (%s present); logging the first %d ms after the first push",
                    PARAM_LANE_TRACE_FILE, PARAM_LANE_TRACE_MS);
}

static uint64_t param_lane_now_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000ull + (uint64_t)(ts.tv_nsec / 1000000L);
}

/* True while the trace window is open. Starts the window on the first call
 * that reports a PUSH (started=1), so a session that never pushes never opens
 * one and the fallback lines cannot fill the log on their own. */
static int param_lane_trace_open(int starting) {
    if (!g_lane_trace_on) return 0;
    if (!g_lane_trace_t0_ms) {
        if (!starting) return 0;
        g_lane_trace_t0_ms = param_lane_now_ms();
        return 1;
    }
    return (param_lane_now_ms() - g_lane_trace_t0_ms) < PARAM_LANE_TRACE_MS;
}

/* One push. `used` is spl_used AFTER the push, i.e. how deep the ring now is. */
static void param_lane_trace_push(int slot, const char *key, const char *value,
                                  uint32_t used, const char *what) {
    if (!param_lane_trace_open(1)) return;
    unified_log("param_lane", LOG_LEVEL_DEBUG,
                "%s slot=%d key=%s value=%.*s%s used=%u",
                what, slot, key, PARAM_LANE_TRACE_VALUE, value,
                strlen(value) > (size_t)PARAM_LANE_TRACE_VALUE ? "..." : "", used);
}

/* One write that did NOT take the lane, and the reason it did not. */
static void param_lane_trace_fallback(int slot, const char *key, const char *why) {
    if (!param_lane_trace_open(0)) return;
    unified_log("param_lane", LOG_LEVEL_DEBUG,
                "fallback slot=%d key=%s why=%s", slot, key, why);
}

static int open_shadow_shm(void) {
    /* Attach to segments created by the shim (create=0). The first three
     * are required; the rest are optional. */
    shadow_display_shm = (uint8_t *)shadow_shm_map(SHM_SHADOW_DISPLAY, DISPLAY_BUFFER_SIZE, 0, 0);
    if (!shadow_display_shm) return -1;

    shadow_ui_midi_shm = (uint8_t *)shadow_shm_map(SHM_SHADOW_UI_MIDI, MIDI_BUFFER_SIZE, 0, 0);
    if (!shadow_ui_midi_shm) return -1;

    shadow_control = (shadow_control_t *)shadow_shm_map(SHM_SHADOW_CONTROL, CONTROL_BUFFER_SIZE, 0, 0);
    if (!shadow_control) return -1;

    shadow_ui_state = (shadow_ui_state_t *)shadow_shm_map(SHM_SHADOW_UI, SHADOW_UI_BUFFER_SIZE, 0, 0);

    shadow_param = (shadow_param_t *)shadow_shm_map(SHM_SHADOW_PARAM, SHADOW_PARAM_BUFFER_SIZE, 0, 0);

    shadow_midi_out = (shadow_midi_out_t *)shadow_shm_map(SHM_SHADOW_MIDI_OUT, sizeof(shadow_midi_out_t), 0, 0);

    shadow_midi_dsp = (shadow_midi_dsp_t *)shadow_shm_map(SHM_SHADOW_MIDI_DSP, sizeof(shadow_midi_dsp_t), 0, 0);

    shadow_midi_inject = (shadow_midi_inject_t *)shadow_shm_map(SHM_SHADOW_MIDI_INJECT, sizeof(shadow_midi_inject_t), 0, 0);

    ext_midi_remap = (schwung_ext_midi_remap_t *)shadow_shm_map(SHM_SHADOW_EXT_MIDI_REMAP, sizeof(schwung_ext_midi_remap_t), 0, 0);

    shadow_screenreader = (shadow_screenreader_t *)shadow_shm_map(SHM_SHADOW_SCREENREADER, sizeof(shadow_screenreader_t), 0, 0);
    if (shadow_screenreader) {
        unified_log("shadow_ui", LOG_LEVEL_DEBUG, "Shadow screen reader shm mapped: %p", shadow_screenreader);
    }

    shadow_overlay = (shadow_overlay_state_t *)shadow_shm_map(SHM_SHADOW_OVERLAY, SHADOW_OVERLAY_BUFFER_SIZE, 0, 0);

    /* Attach (create=0) to the param lane. Producer side: we map it and never
     * stamp it. If the shim has not created it yet the map returns NULL and
     * every write keeps taking the mailbox — no probe, no degraded mode, just
     * the path that has always worked. */
    shadow_param_lane = (shadow_param_lane_t *)shadow_shm_map(SHM_SHADOW_PARAM_LANE, sizeof(shadow_param_lane_t), 0, 0);
    param_lane_trace_init();

    web_write_dirty = (web_write_dirty_t *)shadow_shm_map(SHM_WEB_WRITE_DIRTY, sizeof(web_write_dirty_t), 0, 0);
    if (shadow_overlay) {
        unified_log("shadow_ui", LOG_LEVEL_DEBUG, "Shadow overlay shm mapped: %p", shadow_overlay);
    }

    return 0;
}

static void shadow_ui_log_line(const char *msg) {
    /* Use unified log instead of separate shadow_ui.log */
    unified_log("shadow_ui", LOG_LEVEL_DEBUG, "%s", msg);
}

static void shadow_ui_remove_pid(void) {
    unlink(shadow_ui_pid_path);
}

static void shadow_ui_write_pid(void) {
    FILE *pid_file = fopen(shadow_ui_pid_path, "w");
    if (!pid_file) {
        return;
    }
    fprintf(pid_file, "%d\n", (int)getpid());
    fclose(pid_file);
    atexit(shadow_ui_remove_pid);
}

/* QuickJS scaffolding (JS_NewCustomContext, eval_buf, eval_file,
 * getGlobalFunction, callGlobalFunction) lives in host/js_host_common.c. */

static JSValue js_shadow_get_slots(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    (void)this_val; (void)argc; (void)argv;
    if (!shadow_ui_state) return JS_NULL;
    JSValue arr = JS_NewArray(ctx);
    int count = shadow_ui_state->slot_count;
    if (count <= 0 || count > SHADOW_UI_SLOTS) count = SHADOW_UI_SLOTS;
    for (int i = 0; i < count; i++) {
        JSValue obj = JS_NewObject(ctx);
        JS_SetPropertyStr(ctx, obj, "channel", JS_NewInt32(ctx, shadow_ui_state->slot_channels[i]));
        JS_SetPropertyStr(ctx, obj, "name", JS_NewString(ctx, shadow_ui_state->slot_names[i]));
        JS_SetPropertyUint32(ctx, arr, i, obj);
    }
    return arr;
}

static JSValue js_shadow_request_patch(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    (void)this_val;
    if (!shadow_control || argc < 2) return JS_FALSE;
    int slot = 0;
    int patch = 0;
    if (JS_ToInt32(ctx, &slot, argv[0])) return JS_FALSE;
    if (JS_ToInt32(ctx, &patch, argv[1])) return JS_FALSE;
    if (slot < 0 || slot >= SHADOW_UI_SLOTS) return JS_FALSE;
    if (patch < 0) return JS_FALSE;
    shadow_control->ui_slot = (uint8_t)slot;
    shadow_control->ui_patch_index = (uint16_t)patch;
    shadow_control->ui_request_id++;
    return JS_TRUE;
}

/* shadow_set_focused_slot(slot) -> void
 * Updates the focused slot for knob CC routing without loading a patch.
 * Call this when navigating between slots in the UI.
 */
static JSValue js_shadow_set_focused_slot(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    (void)this_val;
    if (!shadow_control || argc < 1) return JS_UNDEFINED;
    int slot = 0;
    if (JS_ToInt32(ctx, &slot, argv[0])) return JS_UNDEFINED;
    if (slot < 0 || slot >= SHADOW_UI_SLOTS) return JS_UNDEFINED;
    shadow_control->ui_slot = (uint8_t)slot;
    return JS_UNDEFINED;
}

/* shadow_get_ui_flags() -> int
 * Returns the UI flags from shared memory.
 */
static JSValue js_shadow_get_ui_flags(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    (void)this_val; (void)argc; (void)argv;
    if (!shadow_control) return JS_NewInt32(ctx, 0);
    return JS_NewInt32(ctx, shadow_control->ui_flags);
}

/* shadow_get_power_button() -> int, for a module that claimed the button:
 * 0x20000 = Move raised its power prompt, i.e. the press (the host already
 * closed Move's prompt); 0x10000 | flags << 8 | value = a power SysEx passed to
 * Move, for the log; 0 = none. One per call, the press first. Read and
 * cleared, like shadow_get_open_tool_cmd. */
static JSValue js_shadow_get_power_button(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    (void)this_val; (void)argc; (void)argv;
    if (!shadow_control) return JS_NewInt32(ctx, 0);
    /* Move's prompt first: that is the press. Then the logged SysEx. */
    if (shadow_control->power_prompt) {
        shadow_control->power_prompt = 0;
        return JS_NewInt32(ctx, 0x20000);
    }
    if (!shadow_control->power_seen) return JS_NewInt32(ctx, 0);
    int v = 0x10000 | (shadow_control->power_button << 8) | shadow_control->power_value;
    shadow_control->power_seen = 0;
    return JS_NewInt32(ctx, v);
}

/* shadow_get_open_tool_cmd() -> int (0=none, 1=open_tool; auto-clears) */
static JSValue js_shadow_get_open_tool_cmd(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    (void)this_val; (void)argc; (void)argv;
    if (!shadow_control) return JS_NewInt32(ctx, 0);
    uint8_t cmd = shadow_control->open_tool_cmd;
    if (cmd) shadow_control->open_tool_cmd = 0;  /* auto-clear */
    return JS_NewInt32(ctx, cmd);
}

/* shadow_clear_ui_flags(mask) -> void
 * Clears the specified flags from ui_flags.
 */
static JSValue js_shadow_clear_ui_flags(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    (void)this_val;
    if (!shadow_control || argc < 1) return JS_UNDEFINED;
    int mask = 0;
    if (JS_ToInt32(ctx, &mask, argv[0])) return JS_UNDEFINED;
    shadow_control->ui_flags &= ~(uint8_t)mask;
    return JS_UNDEFINED;
}

/* shadow_inbound_pad_midi_active() -> int
 * Returns 1 if this build of the shim delivers internal pad MIDI to the
 * overtake tool's DSP on_midi on the audio thread. Capability sentinel
 * for tools that want audio-thread input: check
 * `typeof shadow_inbound_pad_midi_active === 'function'` to gate the
 * DSP-owned input path. The function's mere existence is the signal;
 * the return value is reserved for future use. */
static JSValue js_shadow_inbound_pad_midi_active(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    (void)this_val; (void)argc; (void)argv;
    return JS_NewInt32(ctx, 1);
}

/* shadow_overtake_send_external_async_active() -> int
 * Returns 1 if this build of the shim performs the ROUTE_EXTERNAL SPI
 * ioctl off the audio thread (Phase 2 worker). Capability sentinel for
 * tools that want to call overtake_host_api.midi_send_external directly
 * from their audio thread without the kernel-ioctl deadlock risk:
 * `typeof shadow_overtake_send_external_async_active === 'function'`.
 * The function's mere existence is the signal; return value reserved. */
static JSValue js_shadow_overtake_send_external_async_active(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    (void)this_val; (void)argc; (void)argv;
    return JS_NewInt32(ctx, 1);
}

/* shadow_corun_begin(target, id, keep_mask) -> void
 * Generalized co-run entry for any overtake tool. The framework yields the
 * surfaces the tool cedes (via keep_mask) to the named peer UI, and reserves
 * Back as the exit gesture for the duration of the session.
 *   target   : CORUN_TARGET_CHAIN_EDIT  (id = chain slot 0-3)
 *              CORUN_TARGET_MOVE_NATIVE (id = tool track 0-7)
 *   id       : the target's identity (chain slot or tool track).
 *   keep_mask: bitfield of CORUN_GRP_* the tool KEEPS; the rest cede to the
 *              peer. Omit or 0 = CORUN_KEEP_DEFAULT (default split).
 *              CORUN_GRP_OLED in a MOVE_NATIVE mask keeps the SCREEN too: the
 *              tool's frame is shown instead of Move's for as long as the
 *              bit is set (a re-begin of the same session with a new mask
 *              takes or returns it without ending the session).
 * Atomicity: keep_mask is written before target so the shim never sees an
 * active target paired with a stale mask. */
static JSValue js_shadow_corun_begin(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    (void)this_val;
    if (!shadow_control || argc < 2) return JS_UNDEFINED;
    int target = -1, id = -1, keep = 0;
    if (JS_ToInt32(ctx, &target, argv[0])) return JS_UNDEFINED;
    if (JS_ToInt32(ctx, &id, argv[1])) return JS_UNDEFINED;
    if (argc >= 3 && JS_ToInt32(ctx, &keep, argv[2])) return JS_UNDEFINED;
    if (keep < 0 || keep > 0x7FFFFFFF) return JS_UNDEFINED;
    /* Reset LED-keep to "follow keep_mask"; a tool opts into the lights/input
     * split by calling shadow_corun_set_led_keep_mask() after begin. flags=0 =
     * legacy keep-list model (this is the legacy entry point). */
    shadow_control->corun.flags = 0;
    shadow_control->corun.led_keep_mask = 0;
    if (target == CORUN_TARGET_CHAIN_EDIT) {
        if (id < 0 || id >= SHADOW_UI_SLOTS) return JS_UNDEFINED;
        shadow_control->corun.keep_mask = (uint32_t)keep;
        shadow_control->corun.id = (int8_t)id;
        shadow_control->ui_slot = (uint8_t)id;
        shadow_control->corun.target = CORUN_TARGET_CHAIN_EDIT;
        /* chain-edit renders via shadow_ui; OLED owner stays SCHWUNG_UI. */
        shadow_control->shadow_display_owner = DISPLAY_OWNER_SCHWUNG_UI;
    } else if (target == CORUN_TARGET_MOVE_NATIVE) {
        if (id < 0 || id > 7) return JS_UNDEFINED;
        shadow_control->corun.keep_mask = (uint32_t)keep;
        shadow_control->corun.id = (int8_t)id;
        shadow_control->corun.target = CORUN_TARGET_MOVE_NATIVE;
        /* move_native cedes the OLED to Move firmware unless the tool keeps
         * it (CORUN_GRP_OLED). shadow_display_mode stays armed so MIDI filters
         * remain active. */
        shadow_control->shadow_display_owner = ((uint32_t)keep & CORUN_GRP_OLED)
            ? DISPLAY_OWNER_SCHWUNG_UI : DISPLAY_OWNER_MOVE_FIRMWARE;
    } else {
        return JS_UNDEFINED;
    }
    return JS_UNDEFINED;
}

/* shadow_corun_end() -> void
 * Exit co-run; restore full overtake ownership to the tool. The shim's Back
 * handler also calls this when the user presses Back during a session.
 * Target is cleared before keep_mask so the shim sees co-run off first. */
static JSValue js_shadow_corun_end(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    (void)this_val; (void)argc; (void)argv;
    if (!shadow_control) return JS_UNDEFINED;
    shadow_control->corun.target = CORUN_TARGET_NONE;
    shadow_control->corun.id = -1;
    shadow_control->corun.flags = 0;
    shadow_control->corun.keep_mask = 0;
    shadow_control->corun.led_keep_mask = 0;
    /* Returning to the tool's shadow session — shadow_ui resumes rendering. */
    shadow_control->shadow_display_owner = DISPLAY_OWNER_SCHWUNG_UI;
    return JS_UNDEFINED;
}

/* shadow_corun_set_led_keep_mask(mask) -> void
 * Co-run lights/input split: declare which CORUN_GRP_* groups the tool owns for
 * LED stripping, independent of the input keep_mask. Call after shadow_corun_begin.
 * 0 = follow keep_mask (the default). Lets a tool paint a surface (e.g. the
 * track-button clip indicator) while still ceding its presses to the peer. */
static JSValue js_shadow_corun_set_led_keep_mask(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    (void)this_val;
    if (!shadow_control || argc < 1) return JS_UNDEFINED;
    int32_t mask = 0;
    JS_ToInt32(ctx, &mask, argv[0]);
    if (mask < 0 || mask > 0x7FFFFFFF) return JS_UNDEFINED;
    shadow_control->corun.led_keep_mask = (uint32_t)mask;
    return JS_UNDEFINED;
}

/* shadow_corun_overlay(active, keep_mask) -> void
 * Present (active=1) or dismiss (active=0) a registered shadow_ui view as a
 * temporary overlay over the active co-run target. Sets keep_mask and flips OLED
 * ownership WITHOUT touching corun.target, so the consumer tool's corun_state()
 * view and its state machine stay put (no teardown). On dismiss the OLED returns
 * to the underlay: Move firmware for a move_native underlay, shadow_ui otherwise. */
static JSValue js_shadow_corun_overlay(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    (void)this_val;
    if (!shadow_control || argc < 2) return JS_UNDEFINED;
    int active = 0, keep = 0;
    if (JS_ToInt32(ctx, &active, argv[0])) return JS_UNDEFINED;
    if (JS_ToInt32(ctx, &keep, argv[1])) return JS_UNDEFINED;
    if (keep < 0 || keep > 0x7FFFFFFF) return JS_UNDEFINED;
    shadow_control->corun.keep_mask = (uint32_t)keep;
    if (active) {
        shadow_control->shadow_display_owner = DISPLAY_OWNER_SCHWUNG_UI;
    } else {
        shadow_control->shadow_display_owner =
            (shadow_control->corun.target == CORUN_TARGET_MOVE_NATIVE)
                ? DISPLAY_OWNER_MOVE_FIRMWARE
                : DISPLAY_OWNER_SCHWUNG_UI;
    }
    return JS_UNDEFINED;
}

/* shadow_corun_begin_cede(target, id, cede_mask, flags) -> void
 * Cede-model entry point: the tool KEEPS the whole control surface and cedes only
 * the CORUN_GRP_* groups in cede_mask to the peer (keep-by-default). Optional
 * flags may set CORUN_F_OWN_BACK (tool handles Back itself instead of the
 * framework exit gesture). Mirrors shadow_corun_begin's target/id validation and
 * atomicity (mask + flags before target). Stored internally as the keep-mask
 * complement so every routing site keeps one representation. */
static JSValue js_shadow_corun_begin_cede(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    (void)this_val;
    if (!shadow_control || argc < 2) return JS_UNDEFINED;
    int target = -1, id = -1, cede = 0, flags = 0;
    if (JS_ToInt32(ctx, &target, argv[0])) return JS_UNDEFINED;
    if (JS_ToInt32(ctx, &id, argv[1])) return JS_UNDEFINED;
    if (argc >= 3 && JS_ToInt32(ctx, &cede, argv[2])) return JS_UNDEFINED;
    if (argc >= 4 && JS_ToInt32(ctx, &flags, argv[3])) return JS_UNDEFINED;
    if (cede < 0 || cede > 0x7FFFFFFF) return JS_UNDEFINED;
    uint8_t f = (uint8_t)(CORUN_F_CEDE_MODEL | ((uint32_t)flags & CORUN_F_OWN_BACK));
    /* LED follows input unless the tool later calls set_led_cede_mask. */
    shadow_control->corun.led_keep_mask = 0;
    if (target == CORUN_TARGET_CHAIN_EDIT) {
        if (id < 0 || id >= SHADOW_UI_SLOTS) return JS_UNDEFINED;
        shadow_control->corun.flags = f;
        shadow_control->corun.keep_mask = corun_cede_to_keep((uint32_t)cede);
        shadow_control->corun.id = (int8_t)id;
        shadow_control->ui_slot = (uint8_t)id;
        shadow_control->corun.target = CORUN_TARGET_CHAIN_EDIT;
        shadow_control->shadow_display_owner = DISPLAY_OWNER_SCHWUNG_UI;
    } else if (target == CORUN_TARGET_MOVE_NATIVE) {
        if (id < 0 || id > 7) return JS_UNDEFINED;
        shadow_control->corun.flags = f;
        shadow_control->corun.keep_mask = corun_cede_to_keep((uint32_t)cede);
        shadow_control->corun.id = (int8_t)id;
        shadow_control->corun.target = CORUN_TARGET_MOVE_NATIVE;
        shadow_control->shadow_display_owner = DISPLAY_OWNER_MOVE_FIRMWARE;
    } else {
        return JS_UNDEFINED;
    }
    return JS_UNDEFINED;
}

/* shadow_corun_set_cede_mask(cede_mask) -> void
 * Update the cede-list mid-session (e.g. opening an overlay). Ensures cede model. */
static JSValue js_shadow_corun_set_cede_mask(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    (void)this_val;
    if (!shadow_control || argc < 1) return JS_UNDEFINED;
    int32_t cede = 0;
    JS_ToInt32(ctx, &cede, argv[0]);
    if (cede < 0 || cede > 0x7FFFFFFF) return JS_UNDEFINED;
    shadow_control->corun.flags |= CORUN_F_CEDE_MODEL;
    shadow_control->corun.keep_mask = corun_cede_to_keep((uint32_t)cede);
    return JS_UNDEFINED;
}

/* shadow_corun_set_led_cede_mask(led_cede_mask) -> void
 * Cede-model LED split: cede these groups' LEDs to the peer, paint the rest. Sets
 * CORUN_F_LED_DISTINCT so led_keep_mask is authoritative even at 0 (= cede no
 * LEDs), rather than the legacy "0 follows input" sentinel. */
static JSValue js_shadow_corun_set_led_cede_mask(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    (void)this_val;
    if (!shadow_control || argc < 1) return JS_UNDEFINED;
    int32_t cede = 0;
    JS_ToInt32(ctx, &cede, argv[0]);
    if (cede < 0 || cede > 0x7FFFFFFF) return JS_UNDEFINED;
    shadow_control->corun.flags |= CORUN_F_LED_DISTINCT;
    shadow_control->corun.led_keep_mask = corun_cede_to_keep((uint32_t)cede);
    return JS_UNDEFINED;
}

/* shadow_corun_state() -> { target, id, keep_mask, flags } | null
 * Returns null when no co-run is active, else the current state. Tools poll
 * this each frame to detect framework-driven exit (Back press) and to
 * reconcile their own mirror. */
static JSValue js_shadow_corun_state(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    (void)this_val; (void)argc; (void)argv;
    if (!shadow_control || !corun_active(shadow_control)) return JS_NULL;
    JSValue obj = JS_NewObject(ctx);
    JS_SetPropertyStr(ctx, obj, "target", JS_NewInt32(ctx, (int)corun_target(shadow_control)));
    JS_SetPropertyStr(ctx, obj, "id", JS_NewInt32(ctx, corun_id(shadow_control)));
    JS_SetPropertyStr(ctx, obj, "keep_mask", JS_NewInt32(ctx, (int)corun_keep_mask(shadow_control)));
    JS_SetPropertyStr(ctx, obj, "flags", JS_NewInt32(ctx, (int)shadow_control->corun.flags));
    return obj;
}

/* shadow_corun_event_owner(status, d1) -> CORUN_OWNER_*
 * Single source of truth for "who owns this control-surface event right now",
 * exposed for JS dispatch decisions (e.g. a canvas overlay deciding whether to
 * consume an event or let it fall through to the tool). Wraps the C
 * corun_event_owner so the keep/cede spec, legacy carve-out, and Back handling
 * never drift between C and JS. `status` is the MIDI status byte (the low nibble
 * is ignored — only the type matters). Returns CORUN_OWNER_TOOL when no co-run. */
static JSValue js_shadow_corun_event_owner(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    (void)this_val;
    if (!shadow_control || argc < 2) return JS_NewInt32(ctx, CORUN_OWNER_TOOL);
    int status = 0, d1 = 0;
    if (JS_ToInt32(ctx, &status, argv[0])) return JS_NewInt32(ctx, CORUN_OWNER_TOOL);
    if (JS_ToInt32(ctx, &d1, argv[1])) return JS_NewInt32(ctx, CORUN_OWNER_TOOL);
    corun_owner_t owner = corun_event_owner(shadow_control, (uint8_t)(status & 0xF0), (uint8_t)d1);
    return JS_NewInt32(ctx, (int)owner);
}

/* shadow_get_selected_slot() -> int
 * Returns the track-selected slot (0-3) for playback/knobs.
 */
static JSValue js_shadow_get_selected_slot(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    (void)this_val; (void)argc; (void)argv;
    if (!shadow_control) return JS_NewInt32(ctx, 0);
    return JS_NewInt32(ctx, shadow_control->selected_slot);
}

/* shadow_get_ui_slot() -> int
 * Returns the UI-highlighted slot (0-3) set by shim for jump target.
 */
static JSValue js_shadow_get_ui_slot(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    (void)this_val; (void)argc; (void)argv;
    if (!shadow_control) return JS_NewInt32(ctx, 0);
    return JS_NewInt32(ctx, shadow_control->ui_slot);
}

/* shadow_get_shift_held() -> int
 * Returns 1 if shift button is currently held, 0 otherwise.
 */
static JSValue js_shadow_get_shift_held(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    (void)this_val; (void)argc; (void)argv;
    if (!shadow_control) return JS_NewInt32(ctx, 0);
    return JS_NewInt32(ctx, shadow_control->shift_held);
}

/* shadow_get_display_mode() -> int
 * Returns 0 if Move's UI is visible, 1 if Shadow UI is visible
 */
static JSValue js_shadow_get_display_mode(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    (void)this_val; (void)argc; (void)argv;
    if (!shadow_control) return JS_NewInt32(ctx, 0);
    return JS_NewInt32(ctx, shadow_control->display_mode);
}

/* shadow_get_move_ui_mode() -> int
 * Returns Move's UI mode from shared control struct:
 * 0=unknown, 1=session, 2=note, 3=set_overview
 */
static JSValue js_shadow_get_move_ui_mode(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    (void)this_val; (void)argc; (void)argv;
    if (!shadow_control) return JS_NewInt32(ctx, 0);
    return JS_NewInt32(ctx, shadow_control->move_ui_mode);
}

/* shadow_set_overtake_mode(mode) -> void
 * Set overtake mode: 1=block all MIDI from reaching Move, 0=normal.
 */
static JSValue js_shadow_set_overtake_mode(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    (void)this_val;
    if (!shadow_control || argc < 1) return JS_UNDEFINED;
    int32_t mode = 0;
    JS_ToInt32(ctx, &mode, argv[0]);
    shadow_control->overtake_mode = (uint8_t)mode;  /* 0=normal, 1=menu, 2=module */
    /* ⚠⚠ TAKING THE SURFACE IMPLIES THE SHADOW SESSION IS ARMED.
     *
     * overtake_mode != 0 with display_mode == 0 is an INCOHERENT pair, and the
     * cause of the intermittent half-wired launch (2026-08-15): the OLED and
     * ALL INPUT sit on Move firmware — shadow_display_mode gates the shim's MIDI
     * filters as well as the display — while the module, still running, still
     * ticking, keeps painting the LEDs. A co-run does NOT look like this; it
     * cedes via shadow_display_owner and leaves display_mode alone.
     *
     * How the launch got there: the shim arms display_mode=1 for the splash and
     * re-arms it for a boot tool at `open_tool_cmd && !shadow_display_mode`. But
     * shadow_get_open_tool_cmd() AUTO-CLEARS on read, so if the JS consumes the
     * flag before the splash dismiss lowers display_mode, the re-arm can never
     * fire and nothing else ever sets it. Whether it breaks is pure timing —
     * which is why it was intermittent, and why turning the jog during load
     * (Josh's repro) tips it reliably.
     *
     * Fixing the race at its source would mean reordering a boot sequence with
     * several claimants. Asserting the invariant at the ONE call that can
     * violate it is smaller and cannot be raced: whoever ends up taking the
     * surface arms the session by doing so.
     *
     * ⚠ Only on TAKE. mode==0 is a module LEAVING, and the paths that leave
     * manage the display themselves — arming here would strand a module that is
     * trying to hand the screen back. */
    if (mode != 0 && !shadow_control->display_mode) {
        shadow_control->display_mode = 1;
        unified_log("shadow_ui", LOG_LEVEL_DEBUG,
                    "overtake take (mode=%d): display_mode was 0 — arming shadow session", mode);
    }
    /* Reset MIDI sync and clear buffer when enabling overtake mode */
    if (mode != 0) {
        last_midi_ready = shadow_control->midi_ready;
        /* Clear MIDI buffer to start fresh */
        if (shadow_ui_midi_shm) {
            memset(shadow_ui_midi_shm, 0, MIDI_BUFFER_SIZE);
        }
    } else {
        /* Clear the full-overtake sysex-suppression opt-in here, the one point
         * every exit path (exit/hide/complete/suspend) funnels through, so the
         * next overtake tool can't inherit a stale suppress flag. Mirrors the
         * shim's init-time reset. (led_keep_mask is already reset on the
         * co-run begin/end + Back-exit paths.) */
        shadow_control->overtake_suppress_sysex = 0;
    }
    /* NOTE: Shift-off and volume-touch-off injection on overtake exit is
     * handled by the shim's ioctl handler (transition detection), not here.
     * This covers all cases including D-Bus shutdown prompt direct writes. */
    return JS_UNDEFINED;
}

/* shadow_set_suspend_overtake(flag) -> void
 * Set suspend_overtake flag so the shim skips the exit hook on overtake exit.
 * Must be called BEFORE shadow_set_overtake_mode(0).
 */
static JSValue js_shadow_set_suspend_overtake(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    (void)this_val;
    if (!shadow_control || argc < 1) return JS_UNDEFINED;
    int32_t flag = 0;
    JS_ToInt32(ctx, &flag, argv[0]);
    shadow_control->suspend_overtake = (uint8_t)(flag ? 1 : 0);
    return JS_UNDEFINED;
}

/* shadow_get_suspend_overtake() -> int
 * Read the suspend_overtake flag (set by shim for Shift+Vol+Back).
 */
static JSValue js_shadow_get_suspend_overtake(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    (void)this_val; (void)argc; (void)argv;
    if (!shadow_control) return JS_NewInt32(ctx, 0);
    return JS_NewInt32(ctx, shadow_control->suspend_overtake);
}

/* shadow_consume_resume_last_tool() -> int
 * Read-and-clear the resume_last_tool hint set by the shim on Shift+Step13 long-press.
 */
static JSValue js_shadow_consume_resume_last_tool(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    (void)this_val; (void)argc; (void)argv;
    if (!shadow_control) return JS_NewInt32(ctx, 0);
    int v = shadow_control->resume_last_tool ? 1 : 0;
    shadow_control->resume_last_tool = 0;
    return JS_NewInt32(ctx, v);
}

/* shadow_set_skip_led_clear(flag) -> void
 * Set skip_led_clear so the LED queue preserves native LEDs on overtake entry:
 * Move's own LED writes pass through live instead of being cleared. A standing
 * CLAIM — set it while you want pass-through, clear it when you are done. It
 * is not consumed by the C side.
 *
 * ⚠ It is NOT an exit-time "let Move repaint" request either. Overloading it
 * with that meaning carried a hardware regression, and the separate one-shot
 * that replaced it has since been removed outright — nothing repaints the pads
 * after a suspend, so skipping the restore just left stale colours on the
 * hardware. See shadow_constants.h.
 */
static JSValue js_shadow_set_skip_led_clear(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    (void)this_val;
    if (!shadow_control || argc < 1) return JS_UNDEFINED;
    int32_t flag = 0;
    JS_ToInt32(ctx, &flag, argv[0]);
    shadow_control->skip_led_clear = flag ? 1 : 0;
    return JS_UNDEFINED;
}

/* shadow_restore_knob_leds() -> void
 * Hand the eight encoder-ring LEDs (CC 71-78) back to Move.
 *
 * The knob grid paints those rings; turning them off on the way out is not the
 * same as giving them back, because Move writes an LED only when its value
 * changes. The shim replays Move's own last colour and clears the flag, so
 * this is an edge -- call it once on leaving the grid. */
static JSValue js_shadow_restore_knob_leds(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    (void)ctx; (void)this_val; (void)argc; (void)argv;
    if (!shadow_control) return JS_UNDEFINED;
    shadow_control->restore_knob_leds = 1;
    return JS_UNDEFINED;
}

/* shadow_set_overtake_suppress_sysex(flag) -> void
 * Opt a full-overtake tool into stripping Move's cable-0 sysex (RGB pad/clip/
 * grid LEDs) so Move's running-sequencer repaints don't fight the tool's LEDs.
 * Set on tool init; cleared automatically on overtake exit (and below). */
static JSValue js_shadow_set_overtake_suppress_sysex(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    (void)this_val;
    if (!shadow_control || argc < 1) return JS_UNDEFINED;
    int32_t flag = 0;
    JS_ToInt32(ctx, &flag, argv[0]);
    shadow_control->overtake_suppress_sysex = flag ? 1 : 0;
    return JS_UNDEFINED;
}

/* host_mute_move_audio(flag) -> void
 * Mute/unmute Move's audio output. Used for silent clip switching. */
static JSValue js_host_mute_move_audio(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    (void)this_val;
    if (!shadow_control || argc < 1) return JS_UNDEFINED;
    int32_t flag = 0;
    JS_ToInt32(ctx, &flag, argv[0]);
    shadow_control->mute_move_audio = flag ? 1 : 0;
    return JS_UNDEFINED;
}

/* shadow_get_pad_led_snapshot() -> object { "68": color, "69": color, ... }
 * Read cached LED colors for pads (notes 68-99) from overlay SHM.
 * The shim continuously writes Move's MIDI_OUT LED state here. */
static JSValue js_shadow_get_pad_led_snapshot(JSContext *ctx, JSValueConst this_val,
                                               int argc, JSValueConst *argv) {
    (void)this_val; (void)argc; (void)argv;
    JSValue obj = JS_NewObject(ctx);
    for (int i = 0; i < 32; i++) {
        int note = 68 + i;
        int color = shadow_overlay ? (int)shadow_overlay->pad_led_colors[i] : 0;
        char key[4];
        snprintf(key, sizeof(key), "%d", note);
        JS_SetPropertyStr(ctx, obj, key, JS_NewInt32(ctx, color));
    }
    return obj;
}

/* shadow_request_exit() -> void
 * Request to exit shadow display mode and return to regular Move.
 */
static JSValue js_shadow_request_exit(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    (void)ctx;
    (void)this_val;
    (void)argc;
    (void)argv;
    if (shadow_control) {
        shadow_control->display_mode = 0;
    }
    return JS_UNDEFINED;
}

/* shadow_control_restart() -> void
 * Signal the shim to restart Move (e.g. after a core update) */
static JSValue js_shadow_control_restart(JSContext *ctx, JSValueConst this_val,
                                          int argc, JSValueConst *argv) {
    (void)ctx;
    (void)this_val;
    (void)argc;
    (void)argv;
    if (shadow_control) {
        shadow_control->restart_move = 1;
    }
    return JS_UNDEFINED;
}

/* shadow_load_ui_module(path) -> bool
 * Loads and evaluates a JS file (typically ui_chain.js) in the current context.
 * The loaded module can set globalThis.chain_ui to provide init/tick/onMidi functions.
 * Returns true on success, false on error.
 *
 * Uses a unique module name (path#N) for each load to bypass QuickJS's module
 * cache. This ensures overtake modules get fresh code on every launch and
 * picks up on-disk changes without restarting shadow_ui.
 * Relative imports still resolve correctly since QuickJS uses the dirname.
 */
static int shadow_ui_module_load_counter = 0;

static JSValue js_shadow_load_ui_module(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    (void)this_val;
    if (argc < 1) return JS_FALSE;

    const char *path = JS_ToCString(ctx, argv[0]);
    if (!path) return JS_FALSE;

    shadow_ui_log_line("Loading UI module:");
    shadow_ui_log_line(path);

    /* Read the file from disk */
    size_t buf_len;
    uint8_t *buf = js_load_file(ctx, &buf_len, path);
    if (!buf) {
        perror(path);
        JS_FreeCString(ctx, path);
        return JS_FALSE;
    }

    /* Create a unique module name to bypass QuickJS module cache */
    char module_name[512];
    snprintf(module_name, sizeof(module_name), "%s#%d", path, ++shadow_ui_module_load_counter);
    JS_FreeCString(ctx, path);

    int eval_flags = JS_EVAL_FLAG_STRICT | JS_EVAL_TYPE_MODULE;
    int ret = eval_buf(ctx, buf, buf_len, module_name, eval_flags);
    js_free(ctx, buf);

    return ret == 0 ? JS_TRUE : JS_FALSE;
}

#define SHADOW_PARAM_POLL_US 200
#define SHADOW_PARAM_DEFAULT_TIMEOUT_MS 100

static uint32_t shadow_param_request_seq = 0;

static int shadow_param_timeout_to_polls(int timeout_ms) {
    if (timeout_ms <= 0) timeout_ms = SHADOW_PARAM_DEFAULT_TIMEOUT_MS;
    long total_us = (long)timeout_ms * 1000L;
    int polls = (int)(total_us / SHADOW_PARAM_POLL_US);
    if (polls < 1) polls = 1;
    return polls;
}

static uint32_t shadow_param_next_request_id(void) {
    shadow_param_request_seq++;
    if (shadow_param_request_seq == 0) {
        shadow_param_request_seq = 1;
    }
    return shadow_param_request_seq;
}

/* The pending queue behind the mailbox — see host/shadow_param_queue.h for
 * the bug it closes (a second fire-and-forget SET used to STOMP an unconsumed
 * one after 8 ms). Main-thread only. */
static spq_t g_param_pending;

static inline int shadow_param_mailbox_idle(void) {
    return __atomic_load_n(&shadow_param->request_type, __ATOMIC_ACQUIRE) == 0;
}

/* Write ONE set request into the (idle) mailbox. Shared by the direct path,
 * the drain, and the fallback so there is exactly one place that knows the
 * mailbox's commit protocol. */
static uint32_t shadow_param_commit_set(int slot, const char *key, const char *value) {
    uint32_t req_id = shadow_param_next_request_id();
    strncpy(shadow_param->key, key, SHADOW_PARAM_KEY_LEN - 1);
    shadow_param->key[SHADOW_PARAM_KEY_LEN - 1] = '\0';
    strncpy(shadow_param->value, value, SHADOW_PARAM_VALUE_LEN - 1);
    shadow_param->value[SHADOW_PARAM_VALUE_LEN - 1] = '\0';
    shadow_param->slot = (uint8_t)slot;
    shadow_param->response_ready = 0;
    shadow_param->error = 0;
    shadow_param->response_id = 0;
    shadow_param->request_id = req_id;
    /* Release-store the commit flag so the shim's acquire-load sees all the
     * request fields written above (incl. trace context) before it acts. */
    __atomic_store_n(&shadow_param->request_type, (uint8_t)1, __ATOMIC_RELEASE);  /* SET */
    return req_id;
}

/* Commit the head of the pending queue if the mailbox is idle. At most ONE
 * per call — the mailbox holds one request and the shim services it once per
 * SPI frame, so draining is naturally paced by the frame. Returns how many
 * are still pending. Cheap when empty: one acquire-load, one compare. */
static uint32_t shadow_param_drain_pending(void) {
    if (spq_count(&g_param_pending) && shadow_param_mailbox_idle()) {
        const spq_entry_t *ent = spq_peek(&g_param_pending);
        shadow_param_commit_set(ent->slot, ent->key, ent->value);
        spq_pop(&g_param_pending);
    }
    return spq_count(&g_param_pending);
}

/* Wait for the mailbox to be free FOR THE CALLER — which means the pending
 * queue must be empty too: a blocking GET or SET that took the mailbox ahead
 * of queued writes would reorder them, and a read could overtake a write to
 * its own key. So the wait drains as it goes. */
static int shadow_param_wait_idle(int timeout_ms) {
    int timeout = shadow_param_timeout_to_polls(timeout_ms);
    /* ⚠ THE DRAIN IS BOUNDED (device, 2026-09-05). Draining "as it goes" with
     * no limit made a READ wait behind every queued write — a burst of
     * fire-and-forget SETs could eat a GET's whole 100 ms budget, and a GET
     * that times out answers null, which the module then read as "nothing
     * there" (the automation list wiped itself that way). So a caller spends
     * at most HALF its patience clearing the backlog, then takes the mailbox
     * as soon as it is free; what is still queued stays queued and goes
     * afterwards — nothing is lost, only an old unrelated write may land
     * after a newer read, which is exactly the fire-and-forget contract. */
    int drain_budget = timeout / 2;
    for (;;) {
        if (shadow_param_mailbox_idle()) {
            if (spq_count(&g_param_pending) == 0 || drain_budget <= 0) return 1;
            shadow_param_drain_pending();          /* one entry; the mailbox is busy now */
        }
        if (timeout <= 0) break;
        usleep(SHADOW_PARAM_POLL_US);
        timeout--; if (drain_budget > 0) drain_budget--;
    }
    return shadow_param_mailbox_idle();
}

/* How this process's mailbox READS end. The mailbox has two producers (this
 * UI and schwung-manager) and nothing makes their claims atomic, so a read
 * can find it busy, time out (its request overwritten before the shim read
 * it), or have its answer overwritten while it is copied: raced = another
 * request was posted before the copy finished (the value may be someone
 * else's), clobbered = another response was published (it is). Logged every
 * 10 s while they change (pget_stats_maybe_log). Main thread only. */
static unsigned long g_pget_total, g_pget_busy, g_pget_timeout, g_pget_raced, g_pget_clobbered;

static void pget_note_copied(uint32_t req_id) {
    g_pget_total++;
    if (shadow_param->response_id != req_id) g_pget_clobbered++;
    else if (shadow_param->request_id != req_id) g_pget_raced++;
}

/* Main loop, every pass: one line per 10 s while the counters move, only
 * with the unified log on. */
static void pget_stats_maybe_log(void) {
    static uint64_t last_ms;
    static unsigned long last_total = (unsigned long)-1;
    uint64_t now = param_lane_now_ms();
    if (now - last_ms < 10000) return;
    last_ms = now;
    if (g_pget_total == last_total || !unified_log_enabled()) return;
    last_total = g_pget_total;
    unified_log("shadow_ui", LOG_LEVEL_INFO,
                "param mailbox reads: total=%lu busy=%lu timeout=%lu raced=%lu clobbered=%lu",
                g_pget_total, g_pget_busy, g_pget_timeout, g_pget_raced, g_pget_clobbered);
}

static int shadow_param_wait_response(uint32_t req_id, int timeout_ms) {
    int timeout = shadow_param_timeout_to_polls(timeout_ms);
    while (timeout > 0) {
        /* Acquire-load pairs with the writer's release-store of response_ready
         * (shadow_param_publish_response + the shim sites). It guarantees the
         * response fields (response_id, error, value) written before the flag
         * are visible once we observe response_ready == 1. A plain volatile
         * load is NOT an acquire on weakly-ordered ARMv8, so without this the
         * reader could match the flag yet read stale fields. */
        if (__atomic_load_n(&shadow_param->response_ready, __ATOMIC_ACQUIRE)
            && shadow_param->response_id == req_id) {
            return shadow_param->error ? -1 : 1;
        }
        usleep(SHADOW_PARAM_POLL_US);
        timeout--;
    }
    return 0;
}

/* Bitmask of slots whose parameters have been written since JS last collected
 * it. Detection here is FREE — every param SET already funnels through
 * shadow_set_param_common — which is the whole point: asking the DSP whether a
 * slot is dirty costs a get_param round-trip (~2.6 ms) per slot, and that cost
 * is precisely why the shadow UI's periodic autosave is gated off while an
 * overtake module owns the device. A tool that runs as a long-lived overtake
 * therefore had no way to get its host-side state persisted mid-session.
 *
 * Deliberately marks on EVERY slot-targeted set, including keys that are not
 * persistent state. Over-marking costs one redundant save; under-marking loses
 * a user's edit, so the asymmetry decides it.
 *
 * Two masks, one per FILE the slot's state lives in (host/shadow_dirty_policy.h
 * decides which a key dirties): g_slot_param_dirty_mask is the CHAIN
 * (slot_N.json, per slot), g_slot_config_dirty_mask the SLOT SETTINGS
 * (shadow_chain_config.json, one file for all slots). A mixer edit then no
 * longer pays for re-serializing a chain, nor a synth knob for the config. */
static uint32_t g_slot_param_dirty_mask = 0;
static uint32_t g_slot_config_dirty_mask = 0;

/* The FX buses cannot be told apart by slot: master, both sends and every Move
 * bus are all addressed at slot 0 and distinguished only by their key
 * namespace. So they need their own mask, keyed off the prefix.
 *
 * Granularity is per-bus rather than one "some bus changed" bit because saving
 * a bus costs a get_param per block (and a Move save walks 16 blocks) — far too
 * much to spend in one frame. One bus per pass keeps it bounded.
 *
 *   bit 0      master        bit 1  send A       bit 2  send B
 *   bit 8 + n  Move bus n (0-based)                                          */
/* FXBUS_DIRTY_* moved to shadow_constants.h (2026-08-16): the shim now marks
 * the same encoding for web-originated writes (web_write_dirty_t), and two
 * local copies of a bit layout is how they drift apart. */
static uint32_t g_fx_bus_dirty_mask = 0;

static void shadow_mark_fx_bus_dirty(const char *key) {
    if (!key) return;
    if (strncmp(key, "master_fx:", 10) == 0) {
        g_fx_bus_dirty_mask |= FXBUS_DIRTY_MASTER;
    } else if (strncmp(key, "send_fx:", 8) == 0) {
        /* send_fx:<a|b>:... */
        if (key[8] == 'a') g_fx_bus_dirty_mask |= FXBUS_DIRTY_SEND_A;
        else if (key[8] == 'b') g_fx_bus_dirty_mask |= FXBUS_DIRTY_SEND_B;
    } else if (strncmp(key, "move_fx:", 8) == 0) {
        /* move_fx:<1-based slot>:... — mark only the bus actually written. */
        int n = key[8] - '0';
        if (n >= 1 && n <= 16) {
            g_fx_bus_dirty_mask |= (1u << (FXBUS_DIRTY_MOVE_SHIFT + (n - 1)));
        }
    }
}

/* Every bus a bulk SET's payload writes to. */
static void shadow_mark_fx_buses_in_bulk(const char *payload) {
    char pfx[] = "move_fx:1:";
    if (fx_bus_in_bulk(payload, "master_fx:"))  shadow_mark_fx_bus_dirty("master_fx:");
    if (fx_bus_in_bulk(payload, "send_fx:a:"))  shadow_mark_fx_bus_dirty("send_fx:a:");
    if (fx_bus_in_bulk(payload, "send_fx:b:"))  shadow_mark_fx_bus_dirty("send_fx:b:");
    for (char c = '1'; c <= '4'; c++) {
        pfx[8] = c;
        if (fx_bus_in_bulk(payload, pfx)) shadow_mark_fx_bus_dirty(pfx);
    }
}

/* Mark the slot's dirty bits for a write to `key`. The overtake DSP is the
 * tool's own instrument, persisted by the tool: its "overtake_dsp:" keys are
 * addressed at slot 0 only because the mailbox needs a slot, and marking slot
 * 0 dirty for them autosaves a chain that did not change — once per deferral
 * cap for as long as the tool keeps writing, each save a full serialization
 * of the slot on the SPI thread. The policy classes them 0. */
static void shadow_mark_slot_dirty(int slot, const char *key) {
    if (slot < 0 || slot >= 32) return;
    unsigned cls = shadow_slot_key_dirty_class(key);
    if (cls & SHADOW_DIRTY_CHAIN)  g_slot_param_dirty_mask  |= (1u << slot);
    if (cls & SHADOW_DIRTY_CONFIG) g_slot_config_dirty_mask |= (1u << slot);
}

static int shadow_set_param_common(int slot, const char *key, const char *value, int timeout_ms, int force_blocking) {
    shadow_mark_slot_dirty(slot, key);
    shadow_mark_fx_bus_dirty(key);

    const int overtake_fire_and_forget = !force_blocking && (shadow_control && shadow_control->overtake_mode >= 2);

    if (overtake_fire_and_forget) {
        /* Fire-and-forget: the UI thread must not block on a rapid encoder
         * stream — and it must not STOMP either. This used to wait 8 ms for
         * the mailbox and then overwrite whatever was still in it: a second
         * SET in the same tick lost the first whenever the SPI thread was
         * late (device-diagnosed 2026-08-23), and the other producer's
         * request (schwung-manager) died to a 500 ms timeout. Now the write
         * is QUEUED, in order, and committed by the next drain — the main
         * loop's, or any blocking caller's. Only an oversize value or a full
         * queue takes the old path, and that is counted. */

        /* ⭐ THE LANE, tried FIRST. Three conditions, and all three are load-
         * bearing:
         *   - spl_key_eligible(key): fire-and-forget throws away the response,
         *     so a key whose SET has a consequence the caller reads (a
         *     lifecycle load/unload, a jack: special) must not take it. See
         *     host/shadow_param_lane_policy.h for each exclusion and why.
         *   - spq_count(&g_param_pending) == 0 AND shadow_param_mailbox_idle():
         *     THESE preserve order. The lane and the mailbox are two wires and
         *     the shim drains the lane FIRST, so a write that takes the lane
         *     while an earlier write is still queued for — or already SITTING
         *     IN — the mailbox would overtake it. The queue check alone missed
         *     the second case: SPQ_COMMIT_NOW and the pending drain both leave
         *     the queue empty with a request unserviced in the mailbox
         *     (adversarial review, 2026-09-14 — an `overtake_dsp:load` in the
         *     mailbox with the module's init writes overtaking it on the lane
         *     is the 09-05 fresh-project failure by another road). Once
         *     anything is queued or in flight, everything queues until both
         *     are clear, and the two wires never interleave.
         *   - spl_push(...): it refuses a lane the shim has not stamped, an
         *     oversize key/value and a full ring — every one of which simply
         *     falls through to the queue below. A refusal costs nothing and
         *     loses nothing.
         * The dirty marking above stays where it is: it runs for EVERY write
         * whichever wire it takes, which is why it is not repeated here. */
        if (spl_key_eligible(key) && spq_count(&g_param_pending) == 0 &&
                shadow_param_mailbox_idle() &&
                spl_push(shadow_param_lane, (uint8_t)slot, 0, key, value)) {
            param_lane_trace_push(slot, key, value,
                                  spl_used(shadow_param_lane,
                                           __atomic_load_n(&shadow_param_lane->tail_published,
                                                           __ATOMIC_ACQUIRE)),
                                  "push");
            return 1;
        }
        param_lane_trace_fallback(slot, key,
                                  !spl_key_eligible(key)                ? "ineligible-key"
                                  : spq_count(&g_param_pending) != 0    ? "queue-not-empty"
                                  : !shadow_param_mailbox_idle()        ? "mailbox-busy"
                                  : !spl_ready(shadow_param_lane)       ? "lane-not-ready"
                                                                        : "push-refused");

        spq_action_t act = spq_offer(&g_param_pending, shadow_param_mailbox_idle(),
                                     (uint8_t)slot, key, value);
        if (act == SPQ_COMMIT_NOW) {
            shadow_param_commit_set(slot, key, value);
            return 1;
        }
        if (act == SPQ_QUEUED) {
            shadow_param_drain_pending();   /* the head goes now if it can */
            return 1;
        }
        /* SPQ_FALLBACK: the bounded wait, then claim — never block the UI. */
        shadow_param_wait_idle(8);
        shadow_param_commit_set(slot, key, value);
        return 1;
    }

    if (!shadow_param_wait_idle(timeout_ms)) {
        return 0;
    }
    /* wait_idle drained the pending queue, so this write lands in order. */
    uint32_t req_id = shadow_param_commit_set(slot, key, value);
    return shadow_param_wait_response(req_id, timeout_ms) > 0;
}

/* shadow_set_param(slot, key, value) -> bool
 * Sets a parameter on the chain instance for the given slot.
 * Returns true on success, false on error.
 */
static JSValue js_shadow_set_param(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    (void)this_val;
    if (!shadow_param || argc < 3) return JS_FALSE;

    int slot = 0;
    if (JS_ToInt32(ctx, &slot, argv[0])) return JS_FALSE;
    if (slot < 0 || slot >= SHADOW_UI_SLOTS) return JS_FALSE;

    const char *key = JS_ToCString(ctx, argv[1]);
    if (!key) return JS_FALSE;
    const char *value = JS_ToCString(ctx, argv[2]);
    if (!value) {
        JS_FreeCString(ctx, key);
        return JS_FALSE;
    }

    int ok = shadow_set_param_common(slot, key, value, SHADOW_PARAM_DEFAULT_TIMEOUT_MS, 0);

    JS_FreeCString(ctx, key);
    JS_FreeCString(ctx, value);

    return ok ? JS_TRUE : JS_FALSE;
}

/* shadow_set_param_timeout(slot, key, value, timeout_ms) -> bool
 * Timeout-aware variant that always blocks (bypasses overtake fire-and-forget).
 * Use for critical params that must be delivered before a subsequent get_param.
 */
static JSValue js_shadow_set_param_timeout(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    (void)this_val;
    if (!shadow_param || argc < 4) return JS_FALSE;

    int slot = 0;
    if (JS_ToInt32(ctx, &slot, argv[0])) return JS_FALSE;
    if (slot < 0 || slot >= SHADOW_UI_SLOTS) return JS_FALSE;

    int32_t timeout_ms = SHADOW_PARAM_DEFAULT_TIMEOUT_MS;
    if (JS_ToInt32(ctx, &timeout_ms, argv[3])) return JS_FALSE;
    if (timeout_ms <= 0) timeout_ms = SHADOW_PARAM_DEFAULT_TIMEOUT_MS;

    const char *key = JS_ToCString(ctx, argv[1]);
    if (!key) return JS_FALSE;
    const char *value = JS_ToCString(ctx, argv[2]);
    if (!value) {
        JS_FreeCString(ctx, key);
        return JS_FALSE;
    }

    int ok = shadow_set_param_common(slot, key, value, (int)timeout_ms, 1);

    JS_FreeCString(ctx, key);
    JS_FreeCString(ctx, value);

    return ok ? JS_TRUE : JS_FALSE;
}

/* See the note at the param.get span. Keyed names are capped so the trace
 * name table (TRACE_MAX_NAMES) is never exhausted by parameter keys; beyond the
 * cap every read is the plain name. The cap is shared by every verb.
 *
 * `verb` is "param.get" for a single read and "param.get_bulk" for a bulk
 * one (named by its routing marker, "param.get_bulk chain:"): a bulk read
 * is one round-trip carrying many keys, and a trace that did not show it at
 * all would under-count exactly the reads a tick-cost fix moves onto it. */
#define PARAM_GET_SPAN_NAMES_MAX 160
static trace_handle_t js_param_span_begin(const char *verb, uint32_t *plain,
                                          const char *key) {
    if (!atomic_load_explicit(&schwung_trace_on, memory_order_relaxed)) return (trace_handle_t){0};
    static int s_named = 0;                  /* DISTINCT keyed names so far */
    static uint32_t s_max_id = 0;            /* ids are handed out in order: a new one is > all before */
    if (!*plain) *plain = schwung_trace_intern(verb);
    if (!key || s_named >= PARAM_GET_SPAN_NAMES_MAX) return schwung_trace_begin(*plain);
    char nm[96];
    int n = snprintf(nm, sizeof nm, "%s ", verb);
    for (const char *p = key; *p && n < (int)sizeof nm - 1; p++) {
        if (*p >= '0' && *p <= '9') { if (nm[n - 1] != '#') nm[n++] = '#'; }
        else nm[n++] = *p;
    }
    nm[n] = '\0';
    /* intern_copy dedups; count only what it may have added. */
    uint32_t id = schwung_trace_intern_copy(nm);
    if (id <= 1) return schwung_trace_begin(*plain);         /* table full */
    if (id > s_max_id) { s_max_id = id; s_named++; }         /* a NEW name, not a repeat */
    return schwung_trace_begin(id);
}

static trace_handle_t js_param_get_span_begin(const char *key) {
    static uint32_t s_plain = 0;
    return js_param_span_begin("param.get", &s_plain, key);
}

static trace_handle_t js_param_get_bulk_span_begin(const char *marker) {
    static uint32_t s_plain = 0;
    return js_param_span_begin("param.get_bulk", &s_plain, marker);
}

/* Bulk param request (request_type 3 = BULK_GET, 4 = BULK_SET).
 * argv: (slot, key, valueBlob). key is the routing marker ("overtake_dsp:");
 * valueBlob is the length-prefixed payload (see shim_handle_param_bulk):
 * keys for GET, key/value pairs for SET. Collapses N param round-trips into
 * one. Returns the response blob string (GET), JS_TRUE (SET), or null on
 * failure. Uses ToCStringLen / NewStringLen so binary-ish blobs survive. */
static JSValue shadow_param_bulk_js(JSContext *ctx, int argc, JSValueConst *argv,
                                    uint8_t req_type) {
    if (!shadow_param || argc < 3) return JS_NULL;
    int slot = 0;
    if (JS_ToInt32(ctx, &slot, argv[0])) return JS_NULL;
    if (slot < 0 || slot >= SHADOW_UI_SLOTS) return JS_NULL;
    /* Optional 4th arg: transient. A transient SET is a value the caller
     * does not want persisted — playback (automation, a modulation ramp),
     * not an edit — so it leaves the autosave dirty bits alone. Default
     * false: an ordinary bulk SET, a `<prefix>:state` restore included,
     * marks dirty exactly as before. */
    int transient = (argc >= 4) ? JS_ToBool(ctx, argv[3]) : 0;
    const char *key = JS_ToCString(ctx, argv[1]);
    if (!key) return JS_NULL;
    /* A bulk GET is a synchronous round-trip like a single one, so it gets
     * the same span (see js_param_get_span_begin), named by its marker.
     * Closes on every return below via cleanup; nothing when tracing is off.
     * SETs are not spanned — the question is where READ time goes. No
     * context is propagated: the shim parents param.serve only for a single
     * GET (req_type 2), so a bulk span stands on its own under js.tick. */
    trace_handle_t _pgb_span __attribute__((cleanup(schwung_trace__cleanup))) =
        (req_type == 3) ? js_param_get_bulk_span_begin(key) : (trace_handle_t){0};
    size_t vlen = 0;
    const char *value = JS_ToCStringLen(ctx, &vlen, argv[2]);
    if (!value) { JS_FreeCString(ctx, key); return JS_NULL; }
    if (vlen >= SHADOW_PARAM_VALUE_LEN) vlen = SHADOW_PARAM_VALUE_LEN - 1;

    /* ⭐ THE LANE, for `chain:` bulk SETs only.
     *
     * ⚠ BULK IS ALWAYS BLOCKING TODAY — checked, not assumed: this function
     * has no fire-and-forget arm at all. It wait_idle()s, writes the mailbox,
     * and wait_response()s, and its JS callers read the boolean/string it
     * returns. So the lane branch cannot simply mirror the single-SET one; it
     * is added ONLY for the `chain:` marker, whose pairs are automation writes
     * (a macro, a scene recall) that land through shadow_direct_set_param with
     * no response to read — exactly the shape the lane is for. `overtake_dsp:`
     * bulk STAYS on the mailbox: it reaches the module's own set_param and its
     * callers sequence reads against it.
     *
     * The conditions are the single path's, verbatim (eligible key, pending
     * queue empty, mailbox idle, push succeeded), plus the overtake
     * fire-and-forget mode the single path gates on, plus two this path needs:
     *   - TRANSIENT ONLY. A transient bulk is one whose caller has declared
     *     "nobody reads the result and nothing dirties" — automation playback
     *     and a SnapMorph turn. A NON-transient bulk is an EDIT or a RECALL:
     *     the host's snapshot recall (`snapshotRecallTick`) counts its
     *     `restored` from this boolean and refreshes caches on the strength of
     *     it, and davebox's automation flush re-pends a refused batch. Those
     *     callers were written against a bulk that had LANDED on return, so
     *     they keep the blocking wire (adversarial review, 2026-09-14).
     *   - the payload must survive a NUL-terminated round trip: the wire
     *     carries explicit lengths and the lane does not, so a payload with
     *     an embedded NUL takes the mailbox rather than being truncated.
     *
     * We return true only when the push SUCCEEDED; every refusal falls
     * through to the blocking path below, so the caller's boolean never
     * claims a write that did not happen (only one that has not landed YET,
     * which is exactly what `transient` promised). Transient means no dirty
     * marking, so none is repeated here. */
    if (req_type == 4 && transient && strcmp(key, "chain:") == 0 &&
            shadow_control && shadow_control->overtake_mode >= 2 &&
            strlen(value) == vlen &&
            spl_key_eligible(key) && spq_count(&g_param_pending) == 0 &&
            shadow_param_mailbox_idle() &&
            spl_push(shadow_param_lane, (uint8_t)slot, SPL_FLAG_BULK, key, value)) {
        param_lane_trace_push(slot, key, value,
                              spl_used(shadow_param_lane,
                                       __atomic_load_n(&shadow_param_lane->tail_published,
                                                       __ATOMIC_ACQUIRE)),
                              "push-bulk");
        JS_FreeCString(ctx, key);
        JS_FreeCString(ctx, value);
        return JS_TRUE;
    }

    if (!shadow_param_wait_idle(SHADOW_PARAM_DEFAULT_TIMEOUT_MS)) {
        if (req_type == 3) { g_pget_total++; g_pget_busy++; }
        JS_FreeCString(ctx, key); JS_FreeCString(ctx, value); return JS_NULL;
    }
    uint32_t req_id = shadow_param_next_request_id();
    strncpy(shadow_param->key, key, SHADOW_PARAM_KEY_LEN - 1);
    shadow_param->key[SHADOW_PARAM_KEY_LEN - 1] = '\0';
    memcpy(shadow_param->value, value, vlen);
    shadow_param->value[vlen] = '\0';
    JS_FreeCString(ctx, key);
    JS_FreeCString(ctx, value);

    /* Bulk SET writes the mailbox directly rather than going through
     * shadow_set_param_common, so it must mark dirty itself — missing this
     * would silently drop whole-blob writes (a `<prefix>:state` restore is a
     * bulk SET) from the autosave signal. req_type 4 = SET, 3 = GET.
     *
     * Reads the key back out of shared memory, NOT the JS string: `key` was
     * released above and using it here would be a use-after-free. */
    if (req_type == 4 && !transient) {
        /* The key here is the routing MARKER ("chain:"), not the keys the
         * blob carries — which may be `slot:*`, chain params or both — so the
         * policy cannot class it: mark BOTH files. `overtake_dsp:` still
         * classes 0 (its pairs all land on the tool's DSP). */
        if (slot < 32 && shadow_slot_key_dirty_class(shadow_param->key)) {
            g_slot_param_dirty_mask  |= (1u << slot);
            g_slot_config_dirty_mask |= (1u << slot);
        }
        shadow_mark_fx_bus_dirty(shadow_param->key);
        /* ...and the marker names no bus either: a `chain:` bulk may carry bus
         * effects and bus levels, whose file is the bus's own. */
        if (strcmp(shadow_param->key, "chain:") == 0)
            shadow_mark_fx_buses_in_bulk(shadow_param->value);
    }

    shadow_param->slot = (uint8_t)slot;
    shadow_param->response_ready = 0;
    shadow_param->error = 0;
    shadow_param->response_id = 0;
    shadow_param->request_id = req_id;
    /* Release-store the commit flag so the shim's acquire-load sees the key /
     * value payload and request_id written above before it acts on them. */
    __atomic_store_n(&shadow_param->request_type, req_type, __ATOMIC_RELEASE);

    int wr = shadow_param_wait_response(req_id, SHADOW_PARAM_DEFAULT_TIMEOUT_MS);
    if (wr == 0 && req_type == 3) { g_pget_total++; g_pget_timeout++; }
    if (wr <= 0)
        return JS_NULL;
    if (req_type == 4) return JS_TRUE;          /* BULK_SET — no payload back */
    if (shadow_param->error) return JS_NULL;
    int rlen = shadow_param->result_len;
    if (rlen < 0) return JS_NULL;
    if (rlen >= SHADOW_PARAM_VALUE_LEN) rlen = SHADOW_PARAM_VALUE_LEN - 1;
    JSValue bulk_out = JS_NewStringLen(ctx, shadow_param->value, (size_t)rlen);
    pget_note_copied(req_id);
    return bulk_out;
}

/* shadow_param_lane_used() -> int
 * Bytes of fire-and-forget writes the shim has not applied yet. A caller that
 * streams many values (a morph) waits while this is high and then sends the
 * LATEST ones: a slow module's writes would otherwise queue up behind the hand. */
static JSValue js_shadow_param_lane_used(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    (void)this_val; (void)argc; (void)argv;
    if (!spl_ready(shadow_param_lane)) return JS_NewInt32(ctx, 0);
    return JS_NewInt32(ctx, (int32_t)spl_used(shadow_param_lane,
        __atomic_load_n(&shadow_param_lane->tail_published, __ATOMIC_ACQUIRE)));
}

static JSValue js_shadow_get_params(JSContext *ctx, JSValueConst this_val,
                                    int argc, JSValueConst *argv) {
    (void)this_val; return shadow_param_bulk_js(ctx, argc, argv, 3);
}

static JSValue js_shadow_set_params(JSContext *ctx, JSValueConst this_val,
                                    int argc, JSValueConst *argv) {
    (void)this_val; return shadow_param_bulk_js(ctx, argc, argv, 4);
}

/* shadow_take_dirty_slots() -> int
 * Bitmask of slots written since the last call; auto-clears (take semantics).
 *
 * Exists so a caller can persist slot state WITHOUT polling: asking each slot
 * whether it is dirty costs a get_param round-trip, so a poll-based autosave is
 * too expensive to run while an overtake module owns the device — which is why
 * the shadow UI gates its periodic autosave off in that case, leaving a
 * long-lived overtake tool's host state unsaved for the whole session.
 *
 * Take-semantics deliberately: the caller owns the bits once read, so a write
 * landing during the save is not lost — it simply re-marks and is picked up by
 * the next pass. Callers must therefore act on the returned mask (or re-set it),
 * never discard it.
 */
/* Fold in the shim's hints for WEB-originated writes (browser edits ride the
 * web-set ring into shadow_direct_set_param, which never enters this process —
 * without this they were only persisted by transition flushes). Exchange, not
 * read+store: a shim OR landing between the two would be lost forever. */
static void web_write_dirty_fold(void) {
    if (!web_write_dirty) return;
    /* The shim's hint carries no key class, so a web write dirties BOTH files. */
    uint32_t web_slots = __atomic_exchange_n(&web_write_dirty->slot_mask, 0, __ATOMIC_ACQ_REL);
    g_slot_param_dirty_mask  |= web_slots;
    g_slot_config_dirty_mask |= web_slots;
    g_fx_bus_dirty_mask |= __atomic_exchange_n(&web_write_dirty->fxbus_mask, 0, __ATOMIC_ACQ_REL);
}

static JSValue js_shadow_take_dirty_slots(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    (void)ctx; (void)this_val; (void)argc; (void)argv;
    web_write_dirty_fold();
    uint32_t mask = g_slot_param_dirty_mask;
    g_slot_param_dirty_mask = 0;
    return JS_NewInt32(ctx, (int32_t)mask);
}

/* shadow_take_dirty_slot_config() -> int
 * Companion to shadow_take_dirty_slots for the SLOT SETTINGS file
 * (shadow_chain_config.json): bitmask of slots whose volume/pan/channel/
 * mute/solo/sends/transpose were written since the last call. Same take
 * semantics — act on the mask or re-set it, never discard it. The slots mask
 * now covers the chain (slot_N.json) only; a key in both files marks both. */
static JSValue js_shadow_take_dirty_slot_config(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    (void)ctx; (void)this_val; (void)argc; (void)argv;
    web_write_dirty_fold();
    uint32_t mask = g_slot_config_dirty_mask;
    g_slot_config_dirty_mask = 0;
    return JS_NewInt32(ctx, (int32_t)mask);
}

/* shadow_take_dirty_fx_buses() -> int
 * Companion to shadow_take_dirty_slots for the FX buses, which share slot 0 and
 * are identified only by key namespace. Same take semantics.
 *   bit 0      master        bit 1  send A       bit 2  send B
 *   bit 8 + n  Move bus n (0-based)
 */
static JSValue js_shadow_take_dirty_fx_buses(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    (void)ctx; (void)this_val; (void)argc; (void)argv;
    web_write_dirty_fold();
    uint32_t mask = g_fx_bus_dirty_mask;
    g_fx_bus_dirty_mask = 0;
    return JS_NewInt32(ctx, (int32_t)mask);
}

/* shadow_get_param(slot, key) -> string or null
 * Gets a parameter from the chain instance for the given slot.
 * Returns the value as a string, or null on error.
 */
static JSValue js_shadow_get_param(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    (void)this_val;
    if (!shadow_param || argc < 2) return JS_NULL;

    int slot = 0;
    if (JS_ToInt32(ctx, &slot, argv[0])) return JS_NULL;
    if (slot < 0 || slot >= SHADOW_UI_SLOTS) return JS_NULL;

    const char *key = JS_ToCString(ctx, argv[1]);
    if (!key) return JS_NULL;

    /* Span the synchronous round-trip (busy-wait to the shim, serviced once per
     * SPI frame). Correlates on the timeline with the shim's param.serve span —
     * this is the "where does the tick time go" measurement. Closes on every
     * return below via cleanup.
     *
     * Named by the KEY'S SHAPE ("param.get overtake_dsp:t#_c#_steps"): a
     * trace says how many round-trips a tick made, and without the key it
     * cannot say which — the question every tick-cost investigation ends on.
     * Digits collapse so a per-track key is one name; the name table is
     * bounded, so past a budget the span falls back to the plain name. Costs
     * nothing when tracing is off. */
    trace_handle_t _pg_span __attribute__((cleanup(schwung_trace__cleanup))) =
        js_param_get_span_begin(key);

    if (!shadow_param_wait_idle(SHADOW_PARAM_DEFAULT_TIMEOUT_MS)) {
        g_pget_total++; g_pget_busy++;
        JS_FreeCString(ctx, key);
        return JS_NULL;
    }

    uint32_t req_id = shadow_param_next_request_id();

    /* Copy key to shared memory */
    strncpy(shadow_param->key, key, SHADOW_PARAM_KEY_LEN - 1);
    shadow_param->key[SHADOW_PARAM_KEY_LEN - 1] = '\0';
    /* Clear entire value buffer to prevent any stale data */
    memset(shadow_param->value, 0, SHADOW_PARAM_VALUE_LEN);

    JS_FreeCString(ctx, key);

    /* Propagate the open param.get span as trace context so the shim emits its
     * param.serve as our child (0/0 when tracing is off). */
    uint64_t _tr = 0, _sp = 0;
    schwung_trace_current(&_tr, &_sp);
    shadow_param->trace_id = _tr;
    shadow_param->parent_span_id = _sp;

    /* Set up request */
    shadow_param->slot = (uint8_t)slot;
    shadow_param->response_ready = 0;
    shadow_param->error = 0;
    shadow_param->response_id = 0;
    shadow_param->request_id = req_id;
    /* Release-store the commit flag so the shim's acquire-load sees trace_id /
     * parent_span_id / key (written above) before it services this GET. */
    __atomic_store_n(&shadow_param->request_type, (uint8_t)2, __ATOMIC_RELEASE);  /* GET */

    int wr = shadow_param_wait_response(req_id, SHADOW_PARAM_DEFAULT_TIMEOUT_MS);
    if (wr == 0) { g_pget_total++; g_pget_timeout++; }
    if (wr <= 0) {
        return JS_NULL;
    }

    JSValue out = JS_NewString(ctx, shadow_param->value);
    pget_note_copied(req_id);
    return out;
}

/* === MIDI output functions for overtake modules === */

/* Packets discarded because the shadow-UI MIDI-out SHM buffer was full when
 * the caller wrote. Was silently zero-information before: the write returned
 * success either way. See js_shadow_midi_send. */
static long shadow_midi_out_drops = 0;


/* Packets discarded because the shadow-UI MIDI-to-DSP SHM buffer was full
 * when the caller wrote. Was silently zero-information before: the write
 * returned success either way. See js_shadow_send_midi_to_dsp. */
static long shadow_midi_dsp_drops = 0;

/* Common implementation for sending MIDI via shared memory */
static JSValue js_shadow_midi_send(int cable, JSContext *ctx, JSValueConst this_val,
                                   int argc, JSValueConst *argv) {
    (void)this_val;
    if (!shadow_midi_out) return JS_FALSE;
    if (argc < 1) return JS_FALSE;

    JSValueConst arr = argv[0];
    if (!JS_IsArray(ctx, arr)) return JS_FALSE;

    JSValue len_val = JS_GetPropertyStr(ctx, arr, "length");
    int32_t len = 0;
    JS_ToInt32(ctx, &len, len_val);
    JS_FreeValue(ctx, len_val);

    /* WHOLE PACKETS ONLY (upstream 839e0f5c). The ring's indices advance by
     * `len`, and every reader walks it four bytes at a time: a 3- or 7-byte
     * push would shift both indices off the packet grid for good, and every
     * later packet would decode shifted. Refused, never padded. (Every sender
     * in this tree already sends whole packets.) */
    if (len <= 0 || (len & 3) != 0) return JS_FALSE;

    /* A message too large to EVER fit is not a transient refusal: "false means
     * retry" would livelock on it. Say so distinctly (upstream 6eea5aee). */
    if (len > (int)UI_MIDI_OUT_CAPACITY) {
        static time_t last_oversize = 0;
        time_t now_os = time(NULL);
        if (now_os != last_oversize) {
            last_oversize = now_os;
            unified_log("shadow_ui", LOG_LEVEL_DEBUG,
                        "shadow MIDI out: message of %d bytes exceeds the %d-byte "
                        "ring capacity and can never be sent -- refusing rather "
                        "than truncating", len, (int)UI_MIDI_OUT_CAPACITY);
        }
        return JS_FALSE;
    }

    /* ALL OR NOTHING (upstream bb0b2a6e). The old loop wrote packet by packet
     * until the buffer filled and counted the rest dropped — a prefix landing
     * and a tail vanishing, which for a SysEx is a CORRUPT message, not a late
     * one. Refusing the whole message returns false, which callers already
     * treat as "not sent" (input_filter declines to cache the LED).
     *
     * Cable 0 (the Move's LEDs, palette SysEx) may not take the last
     * SHADOW_MIDI_OUT_EXT_HEADROOM bytes, so an LED flood never crowds out
     * external MIDI on cable 2 — this fork's rule, now measured against the
     * ring's FREE space rather than a flat offset. */
    {
        int room = ui_midi_out_free(shadow_midi_out);
        if (!shadow_midi_out_admits(room, cable, len)) {
            shadow_midi_out_drops += len / 4;
            static time_t last_partial_report = 0;
            time_t now = time(NULL);
            if (now != last_partial_report) {
                last_partial_report = now;
                unified_log("shadow_ui", LOG_LEVEL_DEBUG,
                            "shadow MIDI out: refusing a %d-byte cable-%d message "
                            "with %d bytes free (%ld total dropped) -- a partial "
                            "write would truncate it on the wire",
                            len, cable, room, shadow_midi_out_drops);
            }
            return JS_FALSE;
        }
    }

    /* ASSEMBLE LOCALLY, THEN PUBLISH ONCE: write_idx moves exactly once per
     * message, so the shim sees the whole run or none of it. */
    uint8_t staged[SHADOW_MIDI_OUT_BUFFER_SIZE];
    for (int i = 0; i < len; i += 4) {
        uint8_t packet[4] = {0, 0, 0, 0};

        for (int j = 0; j < 4 && (i + j) < len; j++) {
            JSValue elem = JS_GetPropertyUint32(ctx, arr, i + j);
            int32_t val = 0;
            JS_ToInt32(ctx, &val, elem);
            JS_FreeValue(ctx, elem);
            packet[j] = (uint8_t)(val & 0xFF);
        }

        /* Override cable number in CIN byte */
        packet[0] = (packet[0] & 0x0F) | (cable << 4);
        memcpy(&staged[i], packet, 4);
    }

    /* Cannot fail: the room check above reserved the space, and this process
     * is the only producer. Checked anyway — a silent success on a discarded
     * write is the defect class this path exists to end. */
    if (!ui_midi_out_push(shadow_midi_out, staged, (uint16_t)len)) {
        shadow_midi_out_drops += len / 4;
        static time_t last_report = 0;
        time_t now = time(NULL);
        if (now != last_report) {
            last_report = now;
            unified_log("shadow_ui", LOG_LEVEL_DEBUG,
                        "shadow MIDI out: push of %d bytes refused after the "
                        "room check passed (%ld total dropped) -- two producers, "
                        "or the ring indices are corrupt",
                        len, shadow_midi_out_drops);
        }
        return JS_FALSE;
    }

    return JS_TRUE;
}

/* move_midi_external_send([cin, status, data1, data2, ...]) -> bool
 * Queues MIDI to be sent to USB-A (cable 2).
 */
static JSValue js_move_midi_external_send(JSContext *ctx, JSValueConst this_val,
                                          int argc, JSValueConst *argv) {
    return js_shadow_midi_send(2, ctx, this_val, argc, argv);
}

/* move_midi_internal_send([cin, status, data1, data2]) -> bool
 * Queues MIDI to be sent to Move LEDs (cable 0).
 */
static JSValue js_move_midi_internal_send(JSContext *ctx, JSValueConst this_val,
                                          int argc, JSValueConst *argv) {
    return js_shadow_midi_send(0, ctx, this_val, argc, argv);
}

/* shadow_send_midi_to_dsp([status, d1, d2]) -> bool
 * shadow_send_midi_to_dsp(slot, [status, d1, d2]) -> bool
 * Routes raw 3-byte MIDI to shadow chain DSP slots via shared memory.
 * Array-only form: the channel in the status byte determines which slot(s)
 * receive the message (recv-channel match, All included).
 * (slot, array) form: delivers directly to that slot (0-based), bypassing
 * channel matching; pass slot -1 for the channel-matched behaviour.
 */
static JSValue js_shadow_send_midi_to_dsp(JSContext *ctx, JSValueConst this_val,
                                          int argc, JSValueConst *argv) {
    (void)this_val;
    if (!shadow_midi_dsp) return JS_FALSE;
    if (argc < 1) return JS_FALSE;

    int32_t slot = -1;
    JSValueConst arr = argv[0];
    if (argc >= 2 && !JS_IsArray(ctx, arr)) {
        /* (slot, msg) form */
        if (JS_ToInt32(ctx, &slot, argv[0])) return JS_FALSE;
        arr = argv[1];
    }
    if (!JS_IsArray(ctx, arr)) return JS_FALSE;

    JSValue len_val = JS_GetPropertyStr(ctx, arr, "length");
    int32_t len = 0;
    JS_ToInt32(ctx, &len, len_val);
    JS_FreeValue(ctx, len_val);

    if (len < 3) return JS_FALSE;

    uint8_t msg[3];
    for (int j = 0; j < 3; j++) {
        JSValue elem = JS_GetPropertyUint32(ctx, arr, j);
        int32_t val = 0;
        JS_ToInt32(ctx, &val, elem);
        JS_FreeValue(ctx, elem);
        msg[j] = (uint8_t)(val & 0xFF);
    }

    /* Write 4-byte aligned: [status, d1, d2, slot tag].
     * Tag 0 = channel-matched dispatch (legacy), 1..N = slot tag-1 direct. */
    uint8_t slot_tag = 0;
    if (slot >= 0 && slot < SHADOW_CHAIN_INSTANCES)
        slot_tag = (uint8_t)(slot + 1);
    /* One frame, pushed whole through the ring (ui_midi_dsp_ring.h): never a
     * write to read_idx, never an in-place write the shim could see half-done. */
    uint8_t frame[4] = { msg[0], msg[1], msg[2], slot_tag };
    int dropped = ui_midi_dsp_push(shadow_midi_dsp, frame, 4) ? 0 : 1;

    /* Same "silent success" trap as js_shadow_midi_send: a caller that treats
     * this return as fire-and-forget will retry on JS_FALSE (or at least know
     * a note was lost) rather than believe a message reached the DSP that
     * never did. Rate-limited for the same reason — shadow_ui is a separate
     * SCHED_OTHER process, not the SPI callback, but a flood must not become
     * a log storm. */
    if (dropped) {
        shadow_midi_dsp_drops += dropped;
        static time_t last_report = 0;
        time_t now = time(NULL);
        if (now != last_report) {
            last_report = now;
            unified_log("shadow_ui", LOG_LEVEL_DEBUG,
                        "shadow MIDI to DSP: buffer full, dropped %d packet(s) "
                        "(%ld total) - more than %d bytes queued between drains",
                        dropped, shadow_midi_dsp_drops,
                        UI_MIDI_DSP_CAPACITY);
        }
        return JS_FALSE;
    }

    return JS_TRUE;
}

/* host_ext_midi_remap_set(in_ch, out_ch) -> bool
 * Set cable-2 channel remap entry. in_ch and out_ch are 0-indexed (0-15).
 * out_ch >= 16 (or 0xFF) means passthrough for that input channel.
 * Returns true on success, false if SHM unavailable or args invalid.
 */
static JSValue js_host_ext_midi_remap_set(JSContext *ctx, JSValueConst this_val,
                                          int argc, JSValueConst *argv) {
    (void)this_val;
    if (!ext_midi_remap || argc < 2) return JS_FALSE;
    int32_t in_ch = 0, out_ch = 0;
    if (JS_ToInt32(ctx, &in_ch, argv[0]) < 0) return JS_FALSE;
    if (JS_ToInt32(ctx, &out_ch, argv[1]) < 0) return JS_FALSE;
    if (in_ch < 0 || in_ch > 15) return JS_FALSE;
    uint8_t mapped = (out_ch == (int32_t)EXT_MIDI_REMAP_BLOCK) ? EXT_MIDI_REMAP_BLOCK :
                     (out_ch >= (int32_t)EXT_MIDI_REMAP_HOLD_NOTES &&
                      out_ch <= (int32_t)(EXT_MIDI_REMAP_HOLD_NOTES | 0x0F)) ? (uint8_t)out_ch :
                     (out_ch < 0 || out_ch > 15) ? EXT_MIDI_REMAP_PASSTHROUGH :
                     (uint8_t)out_ch;
    ext_midi_remap->remap[in_ch] = mapped;
    __sync_synchronize();
    return JS_TRUE;
}

/* host_ext_midi_remap_clear() -> bool
 * Clear all remap entries (full passthrough). Does not change enabled flag.
 */
static JSValue js_host_ext_midi_remap_clear(JSContext *ctx, JSValueConst this_val,
                                            int argc, JSValueConst *argv) {
    (void)ctx; (void)this_val; (void)argc; (void)argv;
    if (!ext_midi_remap) return JS_FALSE;
    memset((void *)ext_midi_remap->remap, EXT_MIDI_REMAP_PASSTHROUGH, 16);
    __sync_synchronize();
    return JS_TRUE;
}

/* host_ext_midi_remap_enable(on) -> bool
 * Enable or disable the remap feature. Disabled = bypass entire codepath in shim.
 */
static JSValue js_host_ext_midi_remap_enable(JSContext *ctx, JSValueConst this_val,
                                             int argc, JSValueConst *argv) {
    (void)this_val;
    if (!ext_midi_remap || argc < 1) return JS_FALSE;
    int on = JS_ToBool(ctx, argv[0]);
    if (on < 0) return JS_FALSE;
    ext_midi_remap->enabled = on ? 1 : 0;
    __sync_synchronize();
    return JS_TRUE;
}

/* move_midi_inject_to_move([cin, status, d1, d2, ...]) -> bool
 * Injects USB-MIDI packets into Move's MIDI_IN buffer via shared memory.
 * Move processes these as if they came from a hardware MIDI source.
 *
 * Cable bits in packet[0] are preserved as-is. The caller chooses how
 * Move firmware routes the event:
 *
 *   cable 0 (CIN nibble 0x0X) — internal hardware. Move treats the
 *     event as a physical pad / button / knob press. Use this to
 *     simulate the surface (song-mode auto-playback triggers pads
 *     this way: pkt[0] = 0x09 for note-on, 0x08 for note-off).
 *
 *   cable 2 (CIN nibble 0x2X) — external USB MIDI input. Move treats
 *     the event as if it arrived from a USB-A MIDI device. Routes
 *     through Move's track-input dispatcher and reaches the
 *     internal track synths. Use this when JS wants to play a Move
 *     track instrument as MIDI.
 */
static JSValue js_move_midi_inject_to_move(JSContext *ctx, JSValueConst this_val,
                                           int argc, JSValueConst *argv) {
    (void)this_val;
    if (!shadow_midi_inject) return JS_FALSE;
    if (argc < 1) return JS_FALSE;

    JSValueConst arr = argv[0];
    if (!JS_IsArray(ctx, arr)) return JS_FALSE;

    JSValue len_val = JS_GetPropertyStr(ctx, arr, "length");
    int32_t len = 0;
    JS_ToInt32(ctx, &len, len_val);
    JS_FreeValue(ctx, len_val);

    /* Process 4 bytes at a time (USB-MIDI packet format).
     * Each packet goes through the MPSC helper (shadow_midi_inject_push),
     * which CAS-reserves a slot and publishes it with a release-store on
     * the slot's seq. The helper handles the cross-process race with the
     * other producers (the shim's own writers, the test daemon) — see
     * shadow_midi_inject_writer.h. */
    for (int i = 0; i < len; i += 4) {
        uint8_t packet[4] = {0, 0, 0, 0};

        for (int j = 0; j < 4 && (i + j) < len; j++) {
            JSValue elem = JS_GetPropertyUint32(ctx, arr, i + j);
            int32_t val = 0;
            JS_ToInt32(ctx, &val, elem);
            JS_FreeValue(ctx, elem);
            packet[j] = (uint8_t)(val & 0xFF);
        }

        /* Cable bits in packet[0] preserved as-is — caller picks the
         * route (cable 0 = pad simulation, cable 2 = external MIDI in
         * to the track synth). See function docblock. */

        /* surface.push — the reply enters the inject ring. Everything after
         * this instant is the shim's to answer for (the hardware-quiet gate and
         * frame quantisation); everything before it is ours. */
        if (atomic_load_explicit(&schwung_trace_on, memory_order_relaxed) &&
            surface_is_pad_note(packet))
            surface_mark("surface.push");

        if (shadow_midi_inject_push(shadow_midi_inject, packet) != 0) {
            /* Ring full (drain starved) — drop this packet and stop the
             * batch (subsequent packets would just back up). */
            break;
        }
    }

    return JS_TRUE;
}

/* shadow_log(message) - Log to shadow_ui.log from JS */
static JSValue js_shadow_log(JSContext *ctx, JSValueConst this_val,
                             int argc, JSValueConst *argv) {
    (void)this_val;
    if (argc < 1) return JS_UNDEFINED;
    const char *msg = JS_ToCString(ctx, argv[0]);
    if (msg) {
        shadow_ui_log_line(msg);
        JS_FreeCString(ctx, msg);
    }
    return JS_UNDEFINED;
}

/* Unified logging from JS - logs to debug.log */
static JSValue js_unified_log(JSContext *ctx, JSValueConst this_val,
                              int argc, JSValueConst *argv) {
    (void)this_val;
    if (argc < 2) return JS_UNDEFINED;

    const char *source = JS_ToCString(ctx, argv[0]);
    const char *msg = JS_ToCString(ctx, argv[1]);

    if (source && msg) {
        unified_log(source, LOG_LEVEL_DEBUG, "%s", msg);
    }

    if (source) JS_FreeCString(ctx, source);
    if (msg) JS_FreeCString(ctx, msg);
    return JS_UNDEFINED;
}

/* Check if unified logging is enabled */
static JSValue js_unified_log_enabled(JSContext *ctx, JSValueConst this_val,
                                       int argc, JSValueConst *argv) {
    (void)this_val;
    (void)argc;
    (void)argv;
    return JS_NewBool(ctx, unified_log_enabled());
}

/* === Host functions for store operations === */

#define MODULES_DIR SCHWUNG_INSTALL_DIR "/modules"

/* run_command / validate_path and the shared file/store/http bindings
 * (host_file_exists, host_read_file(_base64), host_write_file,
 * host_http_download(_background), host_http_request_background,
 * host_extract_tar(_strip), host_ensure_dir, host_remove_dir) live in
 * host/js_host_common.c and are registered via js_host_register_common(). */

/* host_system_cmd(cmd) -> int (exit code, -1 on error)
 * Run a shell command with allowlist validation.
 * Commands must start with an allowed prefix for safety. */
static JSValue js_host_system_cmd(JSContext *ctx, JSValueConst this_val,
                                   int argc, JSValueConst *argv) {
    (void)this_val;
    if (argc < 1) {
        return JS_NewInt32(ctx, -1);
    }

    const char *cmd = JS_ToCString(ctx, argv[0]);
    if (!cmd) {
        return JS_NewInt32(ctx, -1);
    }

    /* Validate command starts with an allowed prefix */
    static const char *allowed_prefixes[] = {
        "tar ", "cp ", "mv ", "mkdir ", "rm ", "ls ", "test ", "chmod ", "sh ",
        NULL
    };

    int allowed = 0;
    for (int i = 0; allowed_prefixes[i]; i++) {
        if (strncmp(cmd, allowed_prefixes[i], strlen(allowed_prefixes[i])) == 0) {
            allowed = 1;
            break;
        }
    }

    if (!allowed) {
        /* ⚠⚠ SAY THIS WHERE SOMEONE WILL SEE IT. stderr goes nowhere any
         * caller reads, so a REFUSED command and a command that ran and did
         * nothing were indistinguishable from JS — which is how two project
         * calls sat broken: a rename that reported FAILED, and a delete that
         * left the picker frozen waiting for a restart nobody had requested
         * (2026-09-20). Log the whole command, not a prefix: the first word is
         * the thing that was wrong, and truncating at 40 chars can hide it. */
        char refused[512];
        snprintf(refused, sizeof(refused),
                 "host_system_cmd REFUSED (first word must be an allowed verb): %s", cmd);
        shadow_ui_log_line(refused);
        fprintf(stderr, "host_system_cmd: command not allowed: %.40s...\n", cmd);
        JS_FreeCString(ctx, cmd);
        return JS_NewInt32(ctx, -1);
    }

    /* Use fork/exec instead of system() to drop inherited FIFO scheduling.
     * shadow_ui runs at SCHED_FIFO 70 (inherited from MoveOriginal's audio
     * thread via LD_PRELOAD shim). system() preserves this, so every child
     * process (RNBO, jack_midi_connect, taskset, etc.) also runs at FIFO 70,
     * competing with the SPI driver and causing audio glitches. */
    pid_t pid = fork();
    if (pid == -1) {
        JS_FreeCString(ctx, cmd);
        return JS_NewInt32(ctx, -1);
    }
    if (pid == 0) {
        /* Child: drop to SCHED_OTHER before exec */
        struct sched_param sp = { .sched_priority = 0 };
        sched_setscheduler(0, SCHED_OTHER, &sp);
        execl("/bin/sh", "sh", "-c", cmd, (char *)NULL);
        _exit(127);
    }

    JS_FreeCString(ctx, cmd);

    /* Wait for child (matches system() behavior) */
    int status = 0;
    waitpid(pid, &status, 0);
    if (WIFEXITED(status)) {
        return JS_NewInt32(ctx, WEXITSTATUS(status));
    }
    return JS_NewInt32(ctx, -1);
}

/* Helper: read a simple JSON string value from a file */
static int read_json_string(const char *filepath, const char *key, char *out, size_t out_len) {
    FILE *f = fopen(filepath, "r");
    if (!f) return 0;

    char buf[4096];
    size_t n = fread(buf, 1, sizeof(buf) - 1, f);
    fclose(f);
    buf[n] = '\0';

    /* Simple key search: "key": "value" */
    char search[128];
    snprintf(search, sizeof(search), "\"%s\"", key);
    char *pos = strstr(buf, search);
    if (!pos) return 0;

    pos += strlen(search);
    /* Skip whitespace and colon */
    while (*pos && (*pos == ' ' || *pos == ':' || *pos == '\t')) pos++;
    if (*pos != '"') return 0;
    pos++;  /* Skip opening quote */

    /* Copy until closing quote */
    size_t i = 0;
    while (*pos && *pos != '"' && i < out_len - 1) {
        out[i++] = *pos++;
    }
    out[i] = '\0';
    return 1;
}

/* host_list_modules() -> [{id, name, version}, ...] */
static JSValue js_host_list_modules(JSContext *ctx, JSValueConst this_val,
                                    int argc, JSValueConst *argv) {
    (void)this_val; (void)argc; (void)argv;

    JSValue arr = JS_NewArray(ctx);
    int idx = 0;

    /* Subdirectories to scan */
    const char *subdirs[] = { "", "sound_generators", "audio_fx", "midi_fx", "utilities", "overtake", "tools", "other", NULL };

    for (int s = 0; subdirs[s] != NULL; s++) {
        char dir_path[512];
        if (subdirs[s][0] == '\0') {
            snprintf(dir_path, sizeof(dir_path), "%s", MODULES_DIR);
        } else {
            snprintf(dir_path, sizeof(dir_path), "%s/%s", MODULES_DIR, subdirs[s]);
        }

        DIR *dir = opendir(dir_path);
        if (!dir) continue;

        struct dirent *ent;
        while ((ent = readdir(dir)) != NULL) {
            if (ent->d_name[0] == '.') continue;

            /* Check if it's a directory with module.json */
            char module_json_path[1024];
            snprintf(module_json_path, sizeof(module_json_path), "%s/%s/module.json",
                     dir_path, ent->d_name);

            struct stat st;
            if (stat(module_json_path, &st) != 0) continue;

            /* Read module.json */
            char id[128] = "", name[256] = "", version[64] = "";
            char scan_packs[128] = "", component_type[32] = "";
            read_json_string(module_json_path, "id", id, sizeof(id));
            read_json_string(module_json_path, "name", name, sizeof(name));
            read_json_string(module_json_path, "version", version, sizeof(version));
            read_json_string(module_json_path, "scan_packs", scan_packs, sizeof(scan_packs));
            read_json_string(module_json_path, "component_type", component_type, sizeof(component_type));

            if (id[0] == '\0') continue;  /* Skip if no id */

            if (scan_packs[0]) {
                /* Expand packs: scan subdirectory for extracted pack directories
                 * with info.json. Each pack becomes a separate module entry.
                 * The base module is hidden. */
                char packs_dir[1024];
                snprintf(packs_dir, sizeof(packs_dir), "%s/%s/%s",
                         dir_path, ent->d_name, scan_packs);

                /* Auto-extract any .rnbopack tarballs */
                DIR *rpdir = opendir(packs_dir);
                if (rpdir) {
                    struct dirent *rpent;
                    while ((rpent = readdir(rpdir)) != NULL) {
                        const char *ext = strstr(rpent->d_name, ".rnbopack");
                        if (!ext || ext[9] != '\0') continue;
                        char stem[128];
                        strncpy(stem, rpent->d_name, sizeof(stem) - 1);
                        stem[sizeof(stem) - 1] = '\0';
                        char *dot = strstr(stem, ".rnbopack");
                        if (dot) *dot = '\0';
                        char check_info[1024];
                        snprintf(check_info, sizeof(check_info), "%s/%s/info.json", packs_dir, stem);
                        if (stat(check_info, &st) == 0) continue; /* already extracted */
                        char cmd[2048];
                        snprintf(cmd, sizeof(cmd), "mkdir -p '%s/%s' && tar -xf '%s/%s' -C '%s/%s' --strip-components=1 2>/dev/null",
                                 packs_dir, stem, packs_dir, rpent->d_name, packs_dir, stem);
                        system(cmd);
                    }
                    closedir(rpdir);
                }

                DIR *pdir = opendir(packs_dir);
                if (pdir) {
                    struct dirent *pent;
                    while ((pent = readdir(pdir)) != NULL) {
                        if (pent->d_name[0] == '.') continue;
                        char pack_info[1024];
                        snprintf(pack_info, sizeof(pack_info), "%s/%s/info.json",
                                 packs_dir, pent->d_name);
                        if (stat(pack_info, &st) != 0) continue;

                        char pack_name[256] = "";
                        read_json_string(pack_info, "name", pack_name, sizeof(pack_name));
                        if (pack_name[0] == '\0')
                            strncpy(pack_name, pent->d_name, sizeof(pack_name) - 1);

                        char pack_id[128];
                        snprintf(pack_id, sizeof(pack_id), "%s-%s", id, pent->d_name);

                        JSValue obj = JS_NewObject(ctx);
                        JS_SetPropertyStr(ctx, obj, "id", JS_NewString(ctx, pack_id));
                        JS_SetPropertyStr(ctx, obj, "name", JS_NewString(ctx, pack_name));
                        JS_SetPropertyStr(ctx, obj, "version", JS_NewString(ctx, version[0] ? version : "0.0.0"));
                        if (component_type[0])
                            JS_SetPropertyStr(ctx, obj, "component_type", JS_NewString(ctx, component_type));
                        JS_SetPropertyUint32(ctx, arr, idx++, obj);
                    }
                    closedir(pdir);
                }
                continue;  /* Don't add the base module */
            }

            JSValue obj = JS_NewObject(ctx);
            JS_SetPropertyStr(ctx, obj, "id", JS_NewString(ctx, id));
            JS_SetPropertyStr(ctx, obj, "name", JS_NewString(ctx, name[0] ? name : id));
            JS_SetPropertyStr(ctx, obj, "version", JS_NewString(ctx, version[0] ? version : "0.0.0"));
            if (component_type[0])
                JS_SetPropertyStr(ctx, obj, "component_type", JS_NewString(ctx, component_type));
            JS_SetPropertyUint32(ctx, arr, idx++, obj);
        }
        closedir(dir);
    }

    return arr;
}

/* host_rescan_modules() -> void
 * In shadow UI context, this is a no-op since the host manages module loading.
 * After installing, the shadow UI just needs to rescan its own list.
 */
static JSValue js_host_rescan_modules(JSContext *ctx, JSValueConst this_val,
                                      int argc, JSValueConst *argv) {
    (void)ctx; (void)this_val; (void)argc; (void)argv;
    /* No-op - shadow UI doesn't manage the host's module list */
    return JS_UNDEFINED;
}

/* host_flush_display() -> void
 * Immediately pack and copy display to shared memory.
 * This is critical for showing progress during blocking operations
 * (e.g. catalog fetch) where the main loop can't run.
 */
static JSValue js_host_flush_display(JSContext *ctx, JSValueConst this_val,
                                     int argc, JSValueConst *argv) {
    (void)ctx; (void)this_val; (void)argc; (void)argv;
    if (shadow_display_shm) {
        js_display_pack(packed_buffer);
        memcpy(shadow_display_shm, packed_buffer, DISPLAY_BUFFER_SIZE);
    }
    js_display_screen_dirty = 0;
    return JS_UNDEFINED;
}

static JSValue js_host_send_screenreader(JSContext *ctx, JSValueConst this_val,
                                          int argc, JSValueConst *argv) {
    (void)this_val;
    if (argc < 1 || !shadow_screenreader) {
        return JS_UNDEFINED;
    }

    const char *text = JS_ToCString(ctx, argv[0]);
    if (!text) {
        return JS_UNDEFINED;
    }

    /* Write message to shared memory */
    strncpy(shadow_screenreader->text, text, SHADOW_SCREENREADER_TEXT_LEN - 1);
    shadow_screenreader->text[SHADOW_SCREENREADER_TEXT_LEN - 1] = '\0';

    /* Get current time in milliseconds */
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    shadow_screenreader->timestamp_ms = (uint32_t)((ts.tv_sec * 1000) + (ts.tv_nsec / 1000000));

    /* Increment sequence to signal new message */
    shadow_screenreader->sequence++;

    JS_FreeCString(ctx, text);
    return JS_UNDEFINED;
}

/* tts_set_enabled(enabled) - Write to shared memory */
static JSValue js_tts_set_enabled(JSContext *ctx, JSValueConst this_val,
                                    int argc, JSValueConst *argv) {
    (void)this_val;
    if (argc < 1 || !shadow_control) return JS_UNDEFINED;

    int enabled = 0;
    JS_ToInt32(ctx, &enabled, argv[0]);
    shadow_control->tts_enabled = enabled ? 1 : 0;

    return JS_UNDEFINED;
}

/* tts_get_enabled() -> bool - Read from shared memory */
static JSValue js_tts_get_enabled(JSContext *ctx, JSValueConst this_val,
                                    int argc, JSValueConst *argv) {
    (void)this_val; (void)argc; (void)argv;
    if (!shadow_control) return JS_NewBool(ctx, true);
    return JS_NewBool(ctx, shadow_control->tts_enabled != 0);
}

/* Read-modify-write one key in features.json. Reads the whole file — the
 * old per-setter fixed 512-byte buffers truncated a grown config, so any
 * settings toggle destroyed every key past the cut on rewrite. value_json
 * is raw JSON ("true", "30", "\"both\""). Creates a minimal config if the
 * file is missing or empty. */
static void features_json_set(const char *key, const char *value_json) {
    const char *config_path = SCHWUNG_INSTALL_DIR "/config/features.json";
    char *buf = NULL;
    size_t len = 0;
    FILE *f = fopen(config_path, "r");
    if (f) {
        fseek(f, 0, SEEK_END);
        long sz = ftell(f);
        fseek(f, 0, SEEK_SET);
        if (sz > 0 && sz <= 65536) {
            buf = malloc((size_t)sz + 1);
            if (buf) {
                len = fread(buf, 1, (size_t)sz, f);
                buf[len] = '\0';
            }
        }
        fclose(f);
    }

    if (!buf || len == 0) {
        free(buf);
        f = fopen(config_path, "w");
        if (f) {
            fprintf(f, "{\n  \"%s\": %s\n}\n", key, value_json);
            fclose(f);
        }
        return;
    }

    size_t out_cap = len + strlen(key) + strlen(value_json) + 16;
    char *out = malloc(out_cap);
    if (!out) {
        free(buf);
        return;
    }

    char quoted_key[128];
    snprintf(quoted_key, sizeof(quoted_key), "\"%s\"", key);
    char *kpos = strstr(buf, quoted_key);
    int built = 0;
    if (kpos) {
        char *colon = strchr(kpos, ':');
        if (colon) {
            colon++;
            while (*colon == ' ') colon++;
            char *val_end = colon;
            while (*val_end && *val_end != ',' && *val_end != '\n' && *val_end != '}') val_end++;
            snprintf(out, out_cap, "%.*s%s%s",
                     (int)(colon - buf), buf, value_json, val_end);
            built = 1;
        }
    }
    if (!built) {
        char *brace = strrchr(buf, '}');
        if (brace) {
            snprintf(out, out_cap, "%.*s,\n  \"%s\": %s\n}",
                     (int)(brace - buf), buf, key, value_json);
            built = 1;
        }
    }
    if (built) {
        f = fopen(config_path, "w");
        if (f) {
            fputs(out, f);
            fclose(f);
        }
    }
    free(out);
    free(buf);
}

/* display_mirror_set(enabled) - Write to shared memory + persist to features.json */
static JSValue js_display_mirror_set(JSContext *ctx, JSValueConst this_val,
                                      int argc, JSValueConst *argv) {
    (void)this_val;
    if (argc < 1 || !shadow_control) return JS_UNDEFINED;

    int enabled = 0;
    JS_ToInt32(ctx, &enabled, argv[0]);
    shadow_control->display_mirror = enabled ? 1 : 0;

    features_json_set("display_mirror_enabled", enabled ? "true" : "false");

    return JS_UNDEFINED;
}

/* display_mirror_set_shm(enabled) - Write to shared memory ONLY (no file I/O).
 * Safe to call from tick() for web→device config sync. */
static JSValue js_display_mirror_set_shm(JSContext *ctx, JSValueConst this_val,
                                          int argc, JSValueConst *argv) {
    (void)this_val;
    if (argc < 1 || !shadow_control) return JS_UNDEFINED;
    int enabled = 0;
    JS_ToInt32(ctx, &enabled, argv[0]);
    shadow_control->display_mirror = enabled ? 1 : 0;
    return JS_UNDEFINED;
}

/* display_mirror_get() -> bool - Read from shared memory */
static JSValue js_display_mirror_get(JSContext *ctx, JSValueConst this_val,
                                      int argc, JSValueConst *argv) {
    (void)this_val; (void)argc; (void)argv;
    if (!shadow_control) return JS_NewBool(ctx, 0);
    return JS_NewBool(ctx, shadow_control->display_mirror != 0);
}

/* midi_indicator_set(enabled) - Write to shared memory + persist to features.json.
 * The shim reads the SHM byte from the SPI callback path, so updates take effect
 * on the next frame without any file I/O on the realtime path. */
static JSValue js_midi_indicator_set(JSContext *ctx, JSValueConst this_val,
                                     int argc, JSValueConst *argv) {
    (void)this_val;
    if (argc < 1 || !shadow_control) return JS_UNDEFINED;

    int enabled = 0;
    JS_ToInt32(ctx, &enabled, argv[0]);
    shadow_control->midi_indicator_enabled = enabled ? 1 : 0;

    /* Persist to features.json (off the SPI callback path - safe). */
    features_json_set("midi_indicator_enabled", enabled ? "true" : "false");

    return JS_UNDEFINED;
}

/* midi_indicator_get() -> bool - Read from shared memory */
static JSValue js_midi_indicator_get(JSContext *ctx, JSValueConst this_val,
                                     int argc, JSValueConst *argv) {
    (void)this_val; (void)argc; (void)argv;
    if (!shadow_control) return JS_NewBool(ctx, 0);
    return JS_NewBool(ctx, shadow_control->midi_indicator_enabled != 0);
}

/* (shadow_ui_trigger_* and skipback_shortcut_* bindings RETIRED 2026-08-09:
 * the jump-gesture families the trigger mode selected are deleted, and
 * skipback is fixed on Shift+Vol+Capture.) */

/* skipback_seconds_set(seconds) - Persist to features.json + write SHM.
 * Valid values: 30, 60, 120, 180, 240, 300. The shim watches SHM and
 * dispatches the buffer resize off the audio path. */
static JSValue js_skipback_seconds_set(JSContext *ctx, JSValueConst this_val,
                                       int argc, JSValueConst *argv) {
    (void)this_val;
    if (argc < 1 || !shadow_control) return JS_UNDEFINED;

    int seconds = 0;
    JS_ToInt32(ctx, &seconds, argv[0]);
    if (seconds < 30) seconds = 30;
    if (seconds > 300) seconds = 300;

    shadow_control->skipback_seconds = (uint16_t)seconds;

    char value_str[16];
    snprintf(value_str, sizeof(value_str), "%d", seconds);
    features_json_set("skipback_seconds", value_str);

    return JS_UNDEFINED;
}

/* skipback_seconds_get() -> int - Read currently configured length from SHM */
static JSValue js_skipback_seconds_get(JSContext *ctx, JSValueConst this_val,
                                       int argc, JSValueConst *argv) {
    (void)this_val; (void)argc; (void)argv;
    if (!shadow_control) return JS_NewInt32(ctx, 30);
    int v = (int)shadow_control->skipback_seconds;
    if (v <= 0) v = 30;
    return JS_NewInt32(ctx, v);
}


/* tts_set_speed(speed) - Write to shared memory */
static JSValue js_tts_set_speed(JSContext *ctx, JSValueConst this_val,
                                  int argc, JSValueConst *argv) {
    (void)this_val;
    if (argc < 1 || !shadow_control) return JS_UNDEFINED;

    double speed = 0;
    JS_ToFloat64(ctx, &speed, argv[0]);

    /* Clamp to valid range */
    if (speed < 0.5) speed = 0.5;
    if (speed > 6.0) speed = 6.0;

    shadow_control->tts_speed = (float)speed;

    return JS_UNDEFINED;
}

/* tts_get_speed() -> float - Read from shared memory */
static JSValue js_tts_get_speed(JSContext *ctx, JSValueConst this_val,
                                  int argc, JSValueConst *argv) {
    (void)this_val; (void)argc; (void)argv;
    if (!shadow_control) return JS_NewFloat64(ctx, 1.0);
    return JS_NewFloat64(ctx, (double)shadow_control->tts_speed);
}

/* tts_set_pitch(pitch_hz) - Write to shared memory */
static JSValue js_tts_set_pitch(JSContext *ctx, JSValueConst this_val,
                                  int argc, JSValueConst *argv) {
    (void)this_val;
    if (argc < 1 || !shadow_control) return JS_UNDEFINED;

    double pitch = 0;
    JS_ToFloat64(ctx, &pitch, argv[0]);

    /* Clamp to valid range */
    if (pitch < 80.0) pitch = 80.0;
    if (pitch > 180.0) pitch = 180.0;

    shadow_control->tts_pitch = (uint16_t)pitch;

    return JS_UNDEFINED;
}

/* tts_get_pitch() -> float - Read from shared memory */
static JSValue js_tts_get_pitch(JSContext *ctx, JSValueConst this_val,
                                  int argc, JSValueConst *argv) {
    (void)this_val; (void)argc; (void)argv;
    if (!shadow_control) return JS_NewFloat64(ctx, 110.0);
    return JS_NewFloat64(ctx, (double)shadow_control->tts_pitch);
}

/* tts_set_volume(volume) - Write to shared memory */
static JSValue js_tts_set_volume(JSContext *ctx, JSValueConst this_val,
                                   int argc, JSValueConst *argv) {
    (void)this_val;
    if (argc < 1 || !shadow_control) return JS_UNDEFINED;

    int volume = 0;
    JS_ToInt32(ctx, &volume, argv[0]);

    /* Clamp to valid range */
    if (volume < 0) volume = 0;
    if (volume > 100) volume = 100;

    shadow_control->tts_volume = (uint8_t)volume;

    return JS_UNDEFINED;
}

/* tts_get_volume() -> int - Read from shared memory */
static JSValue js_tts_get_volume(JSContext *ctx, JSValueConst this_val,
                                   int argc, JSValueConst *argv) {
    (void)this_val; (void)argc; (void)argv;
    if (!shadow_control) return JS_NewInt32(ctx, 70);
    return JS_NewInt32(ctx, shadow_control->tts_volume);
}

/* tts_set_engine(name) - Write engine choice to shared memory (0=espeak, 1=flite) */
static JSValue js_tts_set_engine(JSContext *ctx, JSValueConst this_val,
                                   int argc, JSValueConst *argv) {
    (void)this_val;
    if (argc < 1 || !shadow_control) return JS_UNDEFINED;

    const char *name = JS_ToCString(ctx, argv[0]);
    if (!name) return JS_UNDEFINED;

    if (strcmp(name, "flite") == 0) {
        shadow_control->tts_engine = 1;
    } else {
        shadow_control->tts_engine = 0;  /* default: espeak */
    }

    JS_FreeCString(ctx, name);
    return JS_UNDEFINED;
}

/* tts_get_engine() -> string - Read engine choice from shared memory */
static JSValue js_tts_get_engine(JSContext *ctx, JSValueConst this_val,
                                   int argc, JSValueConst *argv) {
    (void)this_val; (void)argc; (void)argv;
    if (!shadow_control) return JS_NewString(ctx, "espeak");
    return JS_NewString(ctx, shadow_control->tts_engine == 1 ? "flite" : "espeak");
}

/* tts_set_debounce(ms) - Write debounce time to shared memory */
static JSValue js_tts_set_debounce(JSContext *ctx, JSValueConst this_val,
                                    int argc, JSValueConst *argv) {
    (void)this_val;
    if (argc < 1 || !shadow_control) return JS_UNDEFINED;

    int ms = 0;
    JS_ToInt32(ctx, &ms, argv[0]);
    if (ms < 0) ms = 0;
    if (ms > 1000) ms = 1000;

    shadow_control->tts_debounce_ms = (uint16_t)ms;

    return JS_UNDEFINED;
}

/* tts_get_debounce() -> int - Read debounce time from shared memory */
static JSValue js_tts_get_debounce(JSContext *ctx, JSValueConst this_val,
                                    int argc, JSValueConst *argv) {
    (void)this_val; (void)argc; (void)argv;
    if (!shadow_control) return JS_NewInt32(ctx, 300);
    return JS_NewInt32(ctx, shadow_control->tts_debounce_ms);
}

/* overlay_knobs_set_mode(mode) - Write to shared memory (0=shift, 1=jog_touch, 2=off, 3=native) */
static JSValue js_overlay_knobs_set_mode(JSContext *ctx, JSValueConst this_val,
                                          int argc, JSValueConst *argv) {
    (void)this_val;
    if (argc < 1 || !shadow_control) return JS_UNDEFINED;

    int mode = 0;
    JS_ToInt32(ctx, &mode, argv[0]);
    if (mode < 0) mode = 0;
    if (mode > 3) mode = 3;
    shadow_control->overlay_knobs_mode = (uint8_t)mode;

    return JS_UNDEFINED;
}

/* overlay_knobs_get_mode() -> int - Read from shared memory */
static JSValue js_overlay_knobs_get_mode(JSContext *ctx, JSValueConst this_val,
                                          int argc, JSValueConst *argv) {
    (void)this_val; (void)argc; (void)argv;
    if (!shadow_control) return JS_NewInt32(ctx, 0);
    return JS_NewInt32(ctx, shadow_control->overlay_knobs_mode);
}

/* === Overlay state bridge functions === */

static JSValue js_shadow_get_overlay_sequence(JSContext *ctx, JSValueConst this_val,
                                               int argc, JSValueConst *argv) {
    (void)this_val; (void)argc; (void)argv;
    if (!shadow_overlay) return JS_NewUint32(ctx, 0);
    return JS_NewUint32(ctx, shadow_overlay->sequence);
}

static JSValue js_shadow_get_overlay_state(JSContext *ctx, JSValueConst this_val,
                                            int argc, JSValueConst *argv) {
    (void)this_val; (void)argc; (void)argv;
    JSValue obj = JS_NewObject(ctx);
    if (!shadow_overlay) {
        JS_SetPropertyStr(ctx, obj, "type", JS_NewInt32(ctx, 0));
        return obj;
    }

    JS_SetPropertyStr(ctx, obj, "type", JS_NewInt32(ctx, shadow_overlay->overlay_type));
    JS_SetPropertyStr(ctx, obj, "samplerState", JS_NewInt32(ctx, shadow_overlay->sampler_state));
    JS_SetPropertyStr(ctx, obj, "samplerSource", JS_NewInt32(ctx, shadow_overlay->sampler_source));
    JS_SetPropertyStr(ctx, obj, "samplerCursor", JS_NewInt32(ctx, shadow_overlay->sampler_cursor));
    JS_SetPropertyStr(ctx, obj, "samplerFullscreen", JS_NewInt32(ctx, shadow_overlay->sampler_fullscreen));
    JS_SetPropertyStr(ctx, obj, "skipbackActive", JS_NewInt32(ctx, shadow_overlay->skipback_active));
    JS_SetPropertyStr(ctx, obj, "samplerDurationBars", JS_NewInt32(ctx, shadow_overlay->sampler_duration_bars));
    JS_SetPropertyStr(ctx, obj, "samplerVuPeak", JS_NewInt32(ctx, shadow_overlay->sampler_vu_peak));
    JS_SetPropertyStr(ctx, obj, "samplerBarsCompleted", JS_NewInt32(ctx, shadow_overlay->sampler_bars_completed));
    JS_SetPropertyStr(ctx, obj, "samplerTargetBars", JS_NewInt32(ctx, shadow_overlay->sampler_target_bars));
    JS_SetPropertyStr(ctx, obj, "samplerOverlayTimeout", JS_NewInt32(ctx, shadow_overlay->sampler_overlay_timeout));
    JS_SetPropertyStr(ctx, obj, "skipbackOverlayTimeout", JS_NewInt32(ctx, shadow_overlay->skipback_overlay_timeout));
    JS_SetPropertyStr(ctx, obj, "samplerSamplesWritten", JS_NewUint32(ctx, shadow_overlay->sampler_samples_written));
    JS_SetPropertyStr(ctx, obj, "samplerClockCount", JS_NewUint32(ctx, shadow_overlay->sampler_clock_count));
    JS_SetPropertyStr(ctx, obj, "samplerTargetPulses", JS_NewUint32(ctx, shadow_overlay->sampler_target_pulses));
    JS_SetPropertyStr(ctx, obj, "samplerFallbackBlocks", JS_NewUint32(ctx, shadow_overlay->sampler_fallback_blocks));
    JS_SetPropertyStr(ctx, obj, "samplerFallbackTarget", JS_NewUint32(ctx, shadow_overlay->sampler_fallback_target));
    JS_SetPropertyStr(ctx, obj, "samplerClockReceived", JS_NewInt32(ctx, shadow_overlay->sampler_clock_received));
    JS_SetPropertyStr(ctx, obj, "transportPlaying", JS_NewInt32(ctx, shadow_overlay->transport_playing));
    JS_SetPropertyStr(ctx, obj, "samplerBpm", JS_NewFloat64(ctx, shadow_overlay->sampler_bpm));

    /* Shift+knob overlay */
    JS_SetPropertyStr(ctx, obj, "shiftKnobActive", JS_NewInt32(ctx, shadow_overlay->shift_knob_active));
    JS_SetPropertyStr(ctx, obj, "shiftKnobTimeout", JS_NewInt32(ctx, shadow_overlay->shift_knob_timeout));
    JS_SetPropertyStr(ctx, obj, "shiftKnobPatch", JS_NewString(ctx, (const char *)shadow_overlay->shift_knob_patch));
    JS_SetPropertyStr(ctx, obj, "shiftKnobParam", JS_NewString(ctx, (const char *)shadow_overlay->shift_knob_param));
    JS_SetPropertyStr(ctx, obj, "shiftKnobValue", JS_NewString(ctx, (const char *)shadow_overlay->shift_knob_value));

    /* Set page overlay */

    /* Preroll state */
    JS_SetPropertyStr(ctx, obj, "samplerPrerollEnabled", JS_NewInt32(ctx, shadow_overlay->sampler_preroll_enabled));
    JS_SetPropertyStr(ctx, obj, "samplerPrerollActive", JS_NewInt32(ctx, shadow_overlay->sampler_preroll_active));
    JS_SetPropertyStr(ctx, obj, "samplerPrerollBarsDone", JS_NewInt32(ctx, shadow_overlay->sampler_preroll_bars_done));

    return obj;
}

static JSValue js_shadow_set_display_overlay(JSContext *ctx, JSValueConst this_val,
                                              int argc, JSValueConst *argv) {
    (void)this_val;
    if (!shadow_control) return JS_UNDEFINED;
    int mode = 0, x = 0, y = 0, w = 0, h = 0;
    if (argc >= 1) JS_ToInt32(ctx, &mode, argv[0]);
    if (argc >= 2) JS_ToInt32(ctx, &x, argv[1]);
    if (argc >= 3) JS_ToInt32(ctx, &y, argv[2]);
    if (argc >= 4) JS_ToInt32(ctx, &w, argv[3]);
    if (argc >= 5) JS_ToInt32(ctx, &h, argv[4]);
    shadow_control->display_overlay = (uint8_t)mode;
    shadow_control->overlay_rect_x = (uint8_t)x;
    shadow_control->overlay_rect_y = (uint8_t)y;
    shadow_control->overlay_rect_w = (uint8_t)w;
    shadow_control->overlay_rect_h = (uint8_t)h;
    return JS_UNDEFINED;
}

/* host_power_claim(enable) - the overtake module on screen answers the POWER
 * button itself: when Move raises "Press wheel to shut down", the host closes
 * it with Back and hands the press to shadow_ui, which calls the module's
 * onPowerButton. Idempotent; logs only on a transition. */
static JSValue js_host_power_claim(JSContext *ctx, JSValueConst this_val,
                                   int argc, JSValueConst *argv) {
    (void)this_val;
    if (argc < 1 || !shadow_control) return JS_FALSE;
    int val = 0;
    JS_ToInt32(ctx, &val, argv[0]);
    uint8_t next = val ? 1 : 0;
    if (shadow_control->power_claim != next) {
        shadow_control->power_claim = next;
        if (!next) shadow_control->power_button = 0;
        shadow_ui_log_line(next ? "shadow_ui: power_claim ON" : "shadow_ui: power_claim OFF");
    }
    return JS_TRUE;
}

#define PREVIEW_CMD_PATH SCHWUNG_INSTALL_DIR "/preview_cmd_path.txt"

/* host_pad_observe(enable) - ask the shim to ALSO forward hardware pad notes
 * (68-99) to the shadow UI, passively: nothing is blocked, the pad still plays.
 * The knob grid sets it while the component on screen declared
 * child_press_param / focus_press_param, and clears it when it leaves.
 * Idempotent and logs only on a transition (upstream #426). */
static JSValue js_host_pad_observe(JSContext *ctx, JSValueConst this_val,
                                   int argc, JSValueConst *argv) {
    (void)this_val;
    if (argc < 1 || !shadow_control) return JS_FALSE;
    int val = 0;
    JS_ToInt32(ctx, &val, argv[0]);
    uint8_t next = val ? 1 : 0;
    if (shadow_control->pad_observe != next) {
        shadow_control->pad_observe = next;
        shadow_ui_log_line(next ? "shadow_ui: pad_observe ON" : "shadow_ui: pad_observe OFF");
    }
    return JS_TRUE;
}

/* host_claim_ccs([cc, ...]) - claim buttons at runtime. Every listed CC is
 * withheld from Move firmware and forwarded to the shadow UI (the runtime
 * complement to the static capabilities.claims_ccs / claims_edit_ccs), so a
 * module can build gestures on them without a press ALSO firing Move's own
 * action behind the screen. An empty array releases everything.
 *
 * Replaces the whole claim each call and logs only on a TRANSITION, so the
 * caller reconciles it from whatever is on screen rather than tracking the
 * claim at each write site. Callers MUST drive it to [] when they stop wanting
 * the buttons -- nothing clears it on their behalf except the shim's own drop
 * when the shadow display closes. The shim refuses the host-owned controls
 * (Shift, Menu, Back, jog, knobs, Mute, tracks) whatever is listed. */
static JSValue js_host_claim_ccs(JSContext *ctx, JSValueConst this_val,
                                 int argc, JSValueConst *argv) {
    (void)this_val;
    if (argc < 1 || !shadow_control) return JS_FALSE;
    uint8_t bits[16];
    memset(bits, 0, sizeof(bits));
    int n = 0;
    if (JS_IsArray(ctx, argv[0])) {
        JSValue lenv = JS_GetPropertyStr(ctx, argv[0], "length");
        int len = 0;
        JS_ToInt32(ctx, &len, lenv);
        JS_FreeValue(ctx, lenv);
        for (int i = 0; i < len && i < 128; i++) {
            JSValue e = JS_GetPropertyUint32(ctx, argv[0], (uint32_t)i);
            int cc = -1;
            JS_ToInt32(ctx, &cc, e);
            JS_FreeValue(ctx, e);
            if (cc >= 0 && cc < 128) { bits[cc >> 3] |= (uint8_t)(1u << (cc & 7)); n++; }
        }
    }
    if (memcmp((const void *)shadow_control->claim_cc_bits, bits, sizeof(bits)) != 0) {
        memcpy((void *)shadow_control->claim_cc_bits, bits, sizeof(bits));
        char line[64];
        snprintf(line, sizeof(line), "shadow_ui: claim_ccs %s (%d)", n ? "ON" : "OFF", n);
        shadow_ui_log_line(line);
    }
    return JS_TRUE;
}

static JSValue js_host_pad_block(JSContext *ctx, JSValueConst this_val,
                                  int argc, JSValueConst *argv) {
    (void)this_val;
    if (argc < 1 || !shadow_control) return JS_FALSE;
    int val = 0;
    JS_ToInt32(ctx, &val, argv[0]);
    shadow_control->pad_block = val ? 1 : 0;
    shadow_ui_log_line(val ? "shadow_ui: pad_block ON" : "shadow_ui: pad_block OFF");
    return JS_TRUE;
}

/* host_vol_block(enable) - claim the master volume knob at runtime.
 * Suppresses CC 79 and its touch note (8) from reaching Move firmware, so a
 * tool can repurpose the knob without Move also moving master volume and
 * covering the tool's screen with its volume overlay. Twin of host_pad_block;
 * the runtime complement to the static capabilities.claims_master_knob.
 * Tools MUST clear it when they stop wanting the knob — it is not scoped to a
 * co-run session and nothing clears it on their behalf. */
/* host_get_device_ip() -> "192.168.1.42", or "" when the device has no usable
 * LAN address (upstream's binding, verbatim). Skips loopback, down interfaces,
 * 169.254/16 link-local and the USB-C gadget, which only the computer holding
 * the cable can reach; prefers wlan*. */
static JSValue js_host_get_device_ip(JSContext *ctx, JSValueConst this_val,
                                      int argc, JSValueConst *argv) {
    (void)this_val; (void)argc; (void)argv;

    struct ifaddrs *ifs = NULL;
    if (getifaddrs(&ifs) != 0) return JS_NewString(ctx, "");

    char best[INET_ADDRSTRLEN] = "";
    int best_rank = -1;

    for (struct ifaddrs *ifa = ifs; ifa; ifa = ifa->ifa_next) {
        if (!ifa->ifa_addr || ifa->ifa_addr->sa_family != AF_INET) continue;
        if (ifa->ifa_flags & IFF_LOOPBACK) continue;
        if (!(ifa->ifa_flags & IFF_UP) || !(ifa->ifa_flags & IFF_RUNNING)) continue;

        const struct sockaddr_in *sin = (const struct sockaddr_in *)ifa->ifa_addr;
        uint32_t host_order = ntohl(sin->sin_addr.s_addr);
        if ((host_order & 0xffff0000u) == 0xa9fe0000u) continue;   /* 169.254/16 */

        const char *name = ifa->ifa_name ? ifa->ifa_name : "";
        if (strncmp(name, "usb", 3) == 0) continue;                /* USB-C gadget */

        int rank = (strncmp(name, "wlan", 4) == 0) ? 2 : 1;
        if (rank <= best_rank) continue;

        char buf[INET_ADDRSTRLEN];
        if (!inet_ntop(AF_INET, &sin->sin_addr, buf, sizeof(buf))) continue;
        snprintf(best, sizeof(best), "%s", buf);
        best_rank = rank;
    }

    freeifaddrs(ifs);
    return JS_NewString(ctx, best);
}

/* shadow_overtake_move_inject_active() -> 1. Upstream's capability sentinel
 * (#293): an overtake DSP's midi_inject_to_move reaches Move while the
 * takeover is active. True here: the shared inject ring this host gives an
 * overtake DSP is never diverted during a takeover (shadow_drain_midi_inject). */
static JSValue js_shadow_overtake_move_inject_active(JSContext *ctx, JSValueConst this_val,
                                                     int argc, JSValueConst *argv) {
    (void)this_val; (void)argc; (void)argv;
    return JS_NewInt32(ctx, 1);
}

static JSValue js_host_vol_block(JSContext *ctx, JSValueConst this_val,
                                  int argc, JSValueConst *argv) {
    (void)this_val;
    if (argc < 1 || !shadow_control) return JS_FALSE;
    int val = 0;
    JS_ToInt32(ctx, &val, argv[0]);
    shadow_control->vol_block = val ? 1 : 0;
    shadow_ui_log_line(val ? "shadow_ui: vol_block ON" : "shadow_ui: vol_block OFF");
    return JS_TRUE;
}

/* host_canvas_input(enable) - canvas overlay active: shim also forwards the
 * master/jog capacitive touch notes (8-9) to the shadow UI while set */
static JSValue js_host_canvas_input(JSContext *ctx, JSValueConst this_val,
                                    int argc, JSValueConst *argv) {
    (void)this_val;
    if (argc < 1 || !shadow_control) return JS_FALSE;
    int val = 0;
    JS_ToInt32(ctx, &val, argv[0]);
    shadow_control->canvas_input = val ? 1 : 0;
    return JS_TRUE;
}

/* === Boot set-select gate (standalone sessions) ===
 * The shim holds the session at Move's native set picker while
 * shadow_control->select_phase is set (see schwung_shim.c, "Boot set-select
 * gate"). The shadow UI's side of the contract:
 *   - shadow_select_phase_active(): render the select screen instead of
 *     dismissing the display at splash end
 *   - shadow_select_get_launch(): poll the shim's chosen launch trigger
 *     (-1 none, 0-31 pad/set index, 127 resume current). Auto-clears.
 *   - shadow_select_phase_end(): selection is being acted on — clear the
 *     phase flag AND the launcher's marker file, so neither a mid-launch
 *     relaunch nor the next shim frame re-enters the gate. */

static JSValue js_shadow_select_phase_active(JSContext *ctx, JSValueConst this_val,
                                             int argc, JSValueConst *argv) {
    (void)this_val; (void)argc; (void)argv;
    if (!shadow_control) return JS_NewInt32(ctx, 0);
    return JS_NewInt32(ctx, shadow_control->select_phase);
}

static JSValue js_shadow_select_get_launch(JSContext *ctx, JSValueConst this_val,
                                           int argc, JSValueConst *argv) {
    (void)this_val; (void)argc; (void)argv;
    if (!shadow_control) return JS_NewInt32(ctx, SELECT_LAUNCH_NONE);
    int8_t v = shadow_control->select_launch;
    if (v != SELECT_LAUNCH_NONE) shadow_control->select_launch = SELECT_LAUNCH_NONE;
    return JS_NewInt32(ctx, v);
}

/* Process-local headless marker: the JS side (same process) needs to know an
 * arming is an ACTUATOR run (no picker screen, just "Loading...") — and
 * WHICH pad — without racing the shim's consumption of ctrl->select_queue.
 * -1 = not a headless arming. */
static int select_armed_headless = -1;

static JSValue js_shadow_select_phase_end(JSContext *ctx, JSValueConst this_val,
                                          int argc, JSValueConst *argv) {
    (void)ctx; (void)this_val; (void)argc; (void)argv;
    if (shadow_control) {
        shadow_control->select_phase = 0;
        shadow_control->select_launch = SELECT_LAUNCH_NONE;
        shadow_control->select_queue = -1;
    }
    select_armed_headless = -1;
    shadow_ui_log_line("shadow_ui: select phase ended");
    return JS_UNDEFINED;
}

/* shadow_select_arm(pad) — run the set-select ACTUATOR for `pad` (0-31).
 * Session-scoped by construction. Intended call order for a tool that wants
 * to switch sets: arm with the chosen pad, then suspend itself — the shim's
 * entry machine waits for overtake to drop, walks Move into its Set Overview
 * (injected Shift+Step1, Move's own gesture), claims the OLED, replays the
 * pad, and the selection resumes the suspended tool.
 *
 * `pad` is REQUIRED. There is no interactive flavour: the phase presents no
 * user surface at all (every physical control is a no-op behind our screen),
 * so arming without a pad would walk Move into the overview and then wait
 * forever for a selection nobody can make. Rejected with a log instead. */
/* shadow_select_ready() -> 1 once the overview is actually up (the entry
 * machine finished). The loading screen shows an "opening" state while 0. */
static JSValue js_shadow_select_ready(JSContext *ctx, JSValueConst this_val,
                                      int argc, JSValueConst *argv) {
    (void)this_val; (void)argc; (void)argv;
    if (!shadow_control) return JS_NewInt32(ctx, 0);
    return JS_NewInt32(ctx, shadow_control->select_ready);
}

static JSValue js_shadow_select_arm(JSContext *ctx, JSValueConst this_val,
                                    int argc, JSValueConst *argv) {
    (void)this_val;
    int pad = -1;
    if (argc >= 1) JS_ToInt32(ctx, &pad, argv[0]);
    if (pad < 0 || pad > 31) {
        shadow_ui_log_line("shadow_ui: select arm REFUSED (pad out of range 0-31)");
        return JS_UNDEFINED;
    }
    if (shadow_control) {
        shadow_control->select_launch = SELECT_LAUNCH_NONE;
        shadow_control->select_ready = 0;   /* entry machine raises it */
        shadow_control->select_queue = (int8_t)pad;
        select_armed_headless = pad;
        shadow_control->select_phase = 1;
    }
    shadow_ui_log_line("shadow_ui: select actuator armed");
    return JS_UNDEFINED;
}

/* shadow_select_headless() -> the armed pad (0-31) while the current arming
 * is an actuator run, else -1. The pad lets the loading screen name the
 * TARGET project from the first frame. */
static JSValue js_shadow_select_headless(JSContext *ctx, JSValueConst this_val,
                                         int argc, JSValueConst *argv) {
    (void)this_val; (void)argc; (void)argv;
    return JS_NewInt32(ctx, select_armed_headless);
}

/* host_preview_play(path) - play WAV file for browser preview via shim IPC */
static JSValue js_host_preview_play(JSContext *ctx, JSValueConst this_val,
                                     int argc, JSValueConst *argv) {
    (void)this_val;
    if (argc < 1 || !shadow_control) return JS_FALSE;

    const char *path = JS_ToCString(ctx, argv[0]);
    if (!path) return JS_FALSE;

    FILE *f = fopen(PREVIEW_CMD_PATH, "w");
    if (f) {
        fputs(path, f);
        fclose(f);
    }
    JS_FreeCString(ctx, path);

    shadow_control->preview_cmd = 1;
    return JS_TRUE;
}

/* host_preview_stop() - stop preview playback via shim IPC */
static JSValue js_host_preview_stop(JSContext *ctx, JSValueConst this_val,
                                     int argc, JSValueConst *argv) {
    (void)ctx; (void)this_val; (void)argc; (void)argv;
    if (!shadow_control) return JS_FALSE;
    shadow_control->preview_cmd = 2;
    return JS_TRUE;
}

/* host_sampler_start(path) - start recording to custom path via shim IPC */
static JSValue js_host_sampler_start(JSContext *ctx, JSValueConst this_val,
                                      int argc, JSValueConst *argv) {
    (void)this_val;
    if (argc < 1 || !shadow_control) return JS_FALSE;

    const char *path = JS_ToCString(ctx, argv[0]);
    if (!path) return JS_FALSE;

    /* Write path to file for shim to read */
    FILE *f = fopen(SAMPLER_CMD_PATH, "w");
    if (f) {
        fputs(path, f);
        fclose(f);
    }
    JS_FreeCString(ctx, path);

    /* Signal shim to start recording */
    shadow_control->sampler_cmd = 1;
    return JS_TRUE;
}

/* host_sampler_stop() - stop recording via shim IPC */
static JSValue js_host_sampler_stop(JSContext *ctx, JSValueConst this_val,
                                     int argc, JSValueConst *argv) {
    (void)ctx; (void)this_val; (void)argc; (void)argv;
    if (!shadow_control) return JS_FALSE;
    shadow_control->sampler_cmd = 2;
    return JS_TRUE;
}

/* host_sampler_pause() - pause recording via shim IPC */
static JSValue js_host_sampler_pause(JSContext *ctx, JSValueConst this_val,
                                      int argc, JSValueConst *argv) {
    (void)ctx; (void)this_val; (void)argc; (void)argv;
    if (!shadow_control) return JS_FALSE;
    shadow_control->sampler_cmd = 3;
    return JS_TRUE;
}

/* host_sampler_resume() - resume recording via shim IPC */
static JSValue js_host_sampler_resume(JSContext *ctx, JSValueConst this_val,
                                       int argc, JSValueConst *argv) {
    (void)ctx; (void)this_val; (void)argc; (void)argv;
    if (!shadow_control) return JS_FALSE;
    shadow_control->sampler_cmd = 4;
    return JS_TRUE;
}

/* host_sampler_is_paused() - query if sampler is paused */
static JSValue js_host_sampler_is_paused(JSContext *ctx, JSValueConst this_val,
                                          int argc, JSValueConst *argv) {
    (void)ctx; (void)this_val; (void)argc; (void)argv;
    if (!shadow_control) return JS_FALSE;
    return (shadow_control->sampler_state_val == 4) ? JS_TRUE : JS_FALSE;  /* 4 = SAMPLER_PAUSED */
}

/* host_sampler_is_recording() - query sampler state from shim */
static JSValue js_host_sampler_is_recording(JSContext *ctx, JSValueConst this_val,
                                             int argc, JSValueConst *argv) {
    (void)ctx; (void)this_val; (void)argc; (void)argv;
    if (!shadow_control) return JS_FALSE;
    return (shadow_control->sampler_state_val == 2) ? JS_TRUE : JS_FALSE;  /* 2 = SAMPLER_RECORDING */
}

/* host_speaker_active() -> bool. True when built-in speakers active (no headphones plugged). */
static JSValue js_host_speaker_active(JSContext *ctx, JSValueConst this_val,
                                      int argc, JSValueConst *argv) {
    (void)this_val; (void)argc; (void)argv;
    if (!shadow_control) return JS_FALSE;
    return shadow_control->speaker_active ? JS_TRUE : JS_FALSE;
}

/* host_line_in_connected() -> bool. True when a cable is plugged into the line-in jack. */
static JSValue js_host_line_in_connected(JSContext *ctx, JSValueConst this_val,
                                         int argc, JSValueConst *argv) {
    (void)this_val; (void)argc; (void)argv;
    if (!shadow_control) return JS_FALSE;
    return shadow_control->line_in_connected ? JS_TRUE : JS_FALSE;
}

/* host_get_module_metadata(id) -> object | null
 * Returns the parsed module.json contents for the given module id, or null
 * if not found. Used by feedback_gate to inspect capabilities/component_type. */
static JSValue js_host_get_module_metadata(JSContext *ctx, JSValueConst this_val,
                                            int argc, JSValueConst *argv) {
    (void)this_val;
    if (argc < 1) return JS_NULL;
    const char *id = JS_ToCString(ctx, argv[0]);
    if (!id) return JS_NULL;

    /* Defense in depth: reject ids that could escape the modules tree. */
    if (strchr(id, '/') || strstr(id, "..")) {
        JS_FreeCString(ctx, id);
        return JS_NULL;
    }

    /* NOTE: parse_module_json in module_manager.c does similar file I/O but
     * parses into a module_info_t struct; this binding needs the raw JSValue
     * for JS-side inspection, so the read path is duplicated here. */
    /* Try each category dir until module.json found. */
    static const char *bases[] = {
        SCHWUNG_INSTALL_DIR "/modules",
        SCHWUNG_INSTALL_DIR "/modules/sound_generators",
        SCHWUNG_INSTALL_DIR "/modules/audio_fx",
        SCHWUNG_INSTALL_DIR "/modules/midi_fx",
        SCHWUNG_INSTALL_DIR "/modules/tools",
    };
    char path[512];
    FILE *f = NULL;
    for (size_t i = 0; i < sizeof(bases) / sizeof(bases[0]); i++) {
        snprintf(path, sizeof(path), "%s/%s/module.json", bases[i], id);
        f = fopen(path, "r");
        if (f) break;
    }
    JS_FreeCString(ctx, id);
    if (!f) return JS_NULL;

    fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (sz <= 0 || sz > 65536) { fclose(f); return JS_NULL; }
    char *buf = malloc((size_t)sz + 1);
    if (!buf) { fclose(f); return JS_NULL; }
    size_t n = fread(buf, 1, (size_t)sz, f);
    fclose(f);
    buf[n] = '\0';

    JSValue parsed = JS_ParseJSON(ctx, buf, n, "module.json");
    free(buf);
    if (JS_IsException(parsed)) {
        JS_FreeValue(ctx, parsed);
        return JS_NULL;
    }
    return parsed;
}

/* host_sampler_set_source(source) - request sampler source change.
 * source: 0 = Resample (Schwung mix), 1 = Move Input (mic / line-in).
 * Applied by shim on next idle tick. Returns true if request submitted. */
static JSValue js_host_sampler_set_source(JSContext *ctx, JSValueConst this_val,
                                           int argc, JSValueConst *argv) {
    (void)this_val;
    if (argc < 1 || !shadow_control) return JS_FALSE;
    int src = 0;
    JS_ToInt32(ctx, &src, argv[0]);
    /* shim encoding: 1 = Resample, 2 = Move Input (0 = "no request") */
    shadow_control->sampler_source_request = (src == 1) ? 2 : 1;
    return JS_TRUE;
}

/* host_sampler_set_silent(enabled) - suppress sampler screen-reader chatter.
 * Tools that record audio behind the user's back call set_silent(true) on
 * entry so the system "Sample saved" voice prompt stays out of the way of
 * their own replies. Reset to false on exit. */
static JSValue js_host_sampler_set_silent(JSContext *ctx, JSValueConst this_val,
                                           int argc, JSValueConst *argv) {
    (void)this_val;
    if (argc < 1 || !shadow_control) return JS_FALSE;
    int enabled = 0;
    JS_ToInt32(ctx, &enabled, argv[0]);
    shadow_control->sampler_silent = enabled ? 1 : 0;
    return JS_TRUE;
}

/* host_sampler_get_samples_written() - return number of samples written so far */
static JSValue js_host_sampler_get_samples_written(JSContext *ctx, JSValueConst this_val,
                                                    int argc, JSValueConst *argv) {
    (void)this_val; (void)argc; (void)argv;
    if (!shadow_overlay) return JS_NewInt32(ctx, 0);
    return JS_NewUint32(ctx, shadow_overlay->sampler_samples_written);
}

/* host_sampler_set_external_stop(flag) - set/clear external-stop-only mode */
static JSValue js_host_sampler_set_external_stop(JSContext *ctx, JSValueConst this_val,
                                                  int argc, JSValueConst *argv) {
    (void)this_val;
    if (argc < 1 || !shadow_control) return JS_FALSE;
    int val = 0;
    JS_ToInt32(ctx, &val, argv[0]);
    shadow_control->sampler_ext_stop = val ? 1 : 0;
    return JS_TRUE;
}

/*
 * host_ui_publish(json) -- publish a JSON description of what this module's UI
 * shows, for remote viewers (see ui_publish_shm.h; display_server streams it as
 * `event: ui`). host_ui_publish(null) publishes nothing and only asks.
 *
 * Returns true while a viewer is connected, so a module can skip describing
 * its screen when nobody is watching -- the normal case, which then costs one
 * call per second. Every call also says the writer is alive (a still screen
 * and a stopped module look alike otherwise). A document longer than UI_PUBLISH_MAX is refused (a
 * truncated document is worse than the previous one).
 *
 * The segment is made on first call, and made again if its name has gone:
 * something unlinks /dev/shm segments shortly after stack start, and a mapping
 * whose name was unlinked can still be written but never opened by a reader.
 */
static ui_publish_shm_t *ui_publish_shm = NULL;
static uint64_t ui_publish_checked_ms = 0;
static uint64_t ui_publish_now_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000u + (uint64_t)ts.tv_nsec / 1000000u;
}
static int ui_publish_attach(uint64_t now) {
    if (ui_publish_shm && now - ui_publish_checked_ms < 1000) return 1;
    ui_publish_checked_ms = now;
    if (ui_publish_shm) {
        struct stat st;
        if (stat(UI_PUBLISH_SHM_PATH, &st) == 0) return 1;
        munmap(ui_publish_shm, sizeof(ui_publish_shm_t));
        ui_publish_shm = NULL;
        unified_log("shadow_ui", LOG_LEVEL_INFO, "ui publish segment was unlinked; making it again");
    }
    ui_publish_shm = (ui_publish_shm_t *)shadow_shm_map(UI_PUBLISH_SHM_NAME,
                                                        sizeof(ui_publish_shm_t), 1, 1);
    if (!ui_publish_shm) return 0;
    ui_publish_shm_init(ui_publish_shm);
    return 1;
}
static JSValue js_host_ui_publish(JSContext *ctx, JSValueConst this_val,
                                  int argc, JSValueConst *argv) {
    (void)this_val;
    uint64_t now = ui_publish_now_ms();
    if (!ui_publish_attach(now)) return JS_FALSE;
    ui_publish_shm_t *m = ui_publish_shm;
    if (argc >= 1 && JS_IsString(argv[0])) {
        size_t len = 0;
        const char *json = JS_ToCStringLen(ctx, &len, argv[0]);
        if (json && len <= UI_PUBLISH_MAX) {
            __atomic_store_n(&m->seq, m->seq | 1u, __ATOMIC_RELEASE);   /* odd: writing */
            __sync_synchronize();
            memcpy(m->json, json, len);
            m->len = (uint32_t)len;
            m->last_update_ms = now;
            __sync_synchronize();
            __atomic_store_n(&m->seq, (m->seq | 1u) + 1u, __ATOMIC_RELEASE);  /* even: done */
        }
        if (json) JS_FreeCString(ctx, json);
    }
    m->last_update_ms = now;   /* alive, whether or not a document changed */
    uint64_t seen = __atomic_load_n(&m->viewer_ms, __ATOMIC_RELAXED);
    return JS_NewBool(ctx, seen != 0 && now - seen < UI_PUBLISH_VIEWER_MS);
}

/* host_get_move_info() -> the session's key, scale, tempo and transport
 * (host/move_info.h), as upstream's binding answers them, or null while
 * nothing is published. Upstream fills it from a live model of Move's set;
 * here it is what the overtake DSP that owns the session publishes
 * (set_move_info), the same store schwung_move_info() answers native modules
 * from, shared with this process through SHM_MOVE_INFO. Every field keeps the
 * header's UNKNOWN convention. Mapped on first use; a seqlock copy. */
static const volatile move_info_shm_t *g_move_info_shm;
static JSValue js_host_get_move_info(JSContext *ctx, JSValueConst this_val,
                                     int argc, JSValueConst *argv) {
    (void)this_val; (void)argc; (void)argv;
    if (!g_move_info_shm) {
        static int tries;
        if (tries++ % 64) return JS_NULL;          /* not there yet: retry now and then */
        g_move_info_shm = (const volatile move_info_shm_t *)shadow_shm_map(SHM_MOVE_INFO,
                                                        sizeof(move_info_shm_t), 0, 0);
        if (!g_move_info_shm) return JS_NULL;
    }
    move_info_t mi;
    if (!move_info_copy(g_move_info_shm, &mi, sizeof mi)) return JS_NULL;
    JSValue o = JS_NewObject(ctx);
    JS_SetPropertyStr(ctx, o, "valid", JS_NewBool(ctx, mi.valid));
    JS_SetPropertyStr(ctx, o, "changes", JS_NewInt64(ctx, mi.changes));
    JS_SetPropertyStr(ctx, o, "playing", JS_NewInt32(ctx, mi.playing));
    JS_SetPropertyStr(ctx, o, "metronomeOn", JS_NewInt32(ctx, mi.metronome_on));
    JS_SetPropertyStr(ctx, o, "midiClockSync", JS_NewInt32(ctx, mi.midi_clock_sync));
    JS_SetPropertyStr(ctx, o, "inputMonitoring", JS_NewInt32(ctx, mi.input_monitoring));
    JS_SetPropertyStr(ctx, o, "rootNote", JS_NewInt32(ctx, mi.root_note));
    JS_SetPropertyStr(ctx, o, "selectedTrack", JS_NewInt32(ctx, mi.selected_track));
    JS_SetPropertyStr(ctx, o, "globalQuant", JS_NewInt32(ctx, mi.global_quant));
    JS_SetPropertyStr(ctx, o, "globalQuantName", JS_NewStringLen(ctx, mi.global_quant_name, strnlen(mi.global_quant_name, sizeof mi.global_quant_name)));
    JS_SetPropertyStr(ctx, o, "tsUpper", JS_NewInt32(ctx, mi.ts_upper));
    JS_SetPropertyStr(ctx, o, "tsLower", JS_NewInt32(ctx, mi.ts_lower));
    JS_SetPropertyStr(ctx, o, "tempo", JS_NewFloat64(ctx, mi.tempo));
    JS_SetPropertyStr(ctx, o, "groove", JS_NewFloat64(ctx, mi.groove));
    JS_SetPropertyStr(ctx, o, "masterDb", JS_NewFloat64(ctx, mi.master_db));
    JS_SetPropertyStr(ctx, o, "songBeats", JS_NewFloat64(ctx, mi.song_beats));
    JS_SetPropertyStr(ctx, o, "scale", JS_NewStringLen(ctx, mi.scale, strnlen(mi.scale, sizeof mi.scale)));
    JSValue tracks = JS_NewArray(ctx);
    for (int t = 0; t < MOVE_INFO_TRACKS; t++) {
        const move_info_track_t *T = &mi.track[t];
        JSValue to = JS_NewObject(ctx);
        JS_SetPropertyStr(ctx, to, "name", JS_NewStringLen(ctx, T->name, strnlen(T->name, sizeof T->name)));
        JS_SetPropertyStr(ctx, to, "colorId", JS_NewInt32(ctx, T->color_id));
        JS_SetPropertyStr(ctx, to, "type", JS_NewInt32(ctx, T->type));
        JS_SetPropertyStr(ctx, to, "muted", JS_NewInt32(ctx, T->muted));
        JS_SetPropertyStr(ctx, to, "soloed", JS_NewInt32(ctx, T->soloed));
        JS_SetPropertyStr(ctx, to, "selected", JS_NewInt32(ctx, T->selected));
        JS_SetPropertyStr(ctx, to, "volumeDb", JS_NewFloat64(ctx, T->volume_db));
        JS_SetPropertyUint32(ctx, tracks, (uint32_t)t, to);
    }
    JS_SetPropertyStr(ctx, o, "tracks", tracks);
    return o;
}


/* host_wake_all_slots() - clear idle flags on all shadow slots */
static JSValue js_host_wake_all_slots(JSContext *ctx, JSValueConst this_val,
                                       int argc, JSValueConst *argv) {
    (void)ctx; (void)this_val; (void)argc; (void)argv;
    if (!shadow_control) return JS_FALSE;
    shadow_control->wake_slots = 1;
    return JS_TRUE;
}

/* === End host functions === */

static JSValue js_exit(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    (void)ctx; (void)this_val; (void)argc; (void)argv;
    global_exit_flag = 1;
    return JS_UNDEFINED;
}

/* === OTLP tracing bindings (Phase 2) ===
 * host_trace_begin(name) -> handle (small int; 0 when tracing is off / no slot)
 * host_trace_end(handle)  -> closes the span opened by host_trace_begin.
 * Single-threaded shadow_ui → the per-thread span stack nests correctly, so
 * spans opened inside the C js.tick scope become its children. A forgotten
 * end() can't corrupt the stack (schwung_trace_end unwinds to the matching id);
 * the only cost is the leaked handle-table slot, which is reclaimed at the end
 * of each js.tick (the table is per-tick — see the main loop). span_ids are
 * 64-bit (process-salted) and don't fit a JS double, so handles are small
 * indices into a table that holds the real span_id. Off by default. */
#define JS_TRACE_MAX_OPEN 16
static uint64_t js_trace_open[JS_TRACE_MAX_OPEN];   /* full span_id per slot; 0 = free */

static JSValue js_host_trace_begin(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    (void)this_val;
    if (argc < 1 || !atomic_load_explicit(&schwung_trace_on, memory_order_relaxed))
        return JS_NewInt32(ctx, 0);
    const char *name = JS_ToCString(ctx, argv[0]);
    if (!name) return JS_NewInt32(ctx, 0);
    trace_handle_t h = schwung_trace_begin(schwung_trace_intern_copy(name));
    JS_FreeCString(ctx, name);
    if (h.span_id == 0) return JS_NewInt32(ctx, 0);
    for (int i = 0; i < JS_TRACE_MAX_OPEN; i++) {
        if (js_trace_open[i] == 0) { js_trace_open[i] = h.span_id; return JS_NewInt32(ctx, i + 1); }
    }
    /* table full: span is open on the stack but unaddressable; an enclosing
     * end() will unwind (drop) it. Return 0 so JS doesn't try to close it.
     * Warn once so the silent drop is diagnosable. */
    static int warned_full = 0;
    if (!warned_full) {
        warned_full = 1;
        unified_log("trace", LOG_LEVEL_WARN,
                    "js_trace_open full (%d open) — JS span dropped; "
                    "raise JS_TRACE_MAX_OPEN or check for missing host_trace_end",
                    JS_TRACE_MAX_OPEN);
    }
    return JS_NewInt32(ctx, 0);
}

static JSValue js_host_trace_end(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    (void)this_val;
    if (argc < 1) return JS_UNDEFINED;
    int32_t idx = 0;
    if (JS_ToInt32(ctx, &idx, argv[0]) || idx <= 0 || idx > JS_TRACE_MAX_OPEN) return JS_UNDEFINED;
    uint64_t sid = js_trace_open[idx - 1];
    if (sid == 0) return JS_UNDEFINED;
    js_trace_open[idx - 1] = 0;
    trace_handle_t h = { sid };
    schwung_trace_end(&h);
    return JS_UNDEFINED;
}

/* SCHWUNG_INSTALL_DIR — where THIS build keeps its own copy of shared/ — comes
 * from host/schwung_paths.h (via shadow_constants.h). Defaults to the stock
 * location, which makes the rewrite below a no-op for every ordinary build.
 *
 * The import prefix every shipped module hardcodes, e.g.
 *   import { PADS } from '/data/UserData/schwung/shared/constants.mjs';
 * It is part of the module contract: the same string in every module,
 * regardless of which install is running. Deliberately a literal and NOT
 * derived from SCHWUNG_INSTALL_DIR — it names the contract, not this build. */
/* ⚠ MUST stay a literal — do NOT rewrite it to SCHWUNG_INSTALL_DIR, however
 * much it looks like every other path in this file. It names the MODULE
 * CONTRACT (the string modules actually hardcode), not where this build is
 * installed. Derive it and the two become equal under an override build, the
 * rewrite below never fires, and shared modules break silently. */
#define SHARED_IMPORT_CANONICAL "/data/UserData/schwung/shared/"
#define SHARED_IMPORT_LOCAL     SCHWUNG_INSTALL_DIR "/shared/"

/* The resolver (normalizer + loader) lives in host/shared_import_resolve.h so a
 * host test can compile the REAL code against QuickJS with temp prefixes. */
#include "host/shared_import_resolve.h"

static void init_javascript(JSRuntime **prt, JSContext **pctx) {
    JSRuntime *rt = JS_NewRuntime();
    if (!rt) exit(2);
    js_std_set_worker_new_context_func(JS_NewCustomContext);
    js_std_init_handlers(rt);
    JSContext *ctx = JS_NewCustomContext(rt);
    if (!ctx) exit(2);
    js_std_add_helpers(ctx, -1, 0);

    /* Enable ES module imports (e.g., import { ... } from '../shared/constants.mjs') */
    schwung_install_module_resolver(rt);

    JSValue global_obj = JS_GetGlobalObject(ctx);

    /* Register shared display bindings (set_pixel, draw_rect, fill_rect, clear_screen, print) */
    js_display_register_bindings(ctx, global_obj);

    /* Register shadow-specific bindings */
    JS_SetPropertyStr(ctx, global_obj, "shadow_get_slots", JS_NewCFunction(ctx, js_shadow_get_slots, "shadow_get_slots", 0));
    JS_SetPropertyStr(ctx, global_obj, "shadow_request_patch", JS_NewCFunction(ctx, js_shadow_request_patch, "shadow_request_patch", 2));
    JS_SetPropertyStr(ctx, global_obj, "shadow_set_focused_slot", JS_NewCFunction(ctx, js_shadow_set_focused_slot, "shadow_set_focused_slot", 1));
    JS_SetPropertyStr(ctx, global_obj, "shadow_get_ui_flags", JS_NewCFunction(ctx, js_shadow_get_ui_flags, "shadow_get_ui_flags", 0));
    JS_SetPropertyStr(ctx, global_obj, "shadow_get_power_button", JS_NewCFunction(ctx, js_shadow_get_power_button, "shadow_get_power_button", 0));
    JS_SetPropertyStr(ctx, global_obj, "shadow_clear_ui_flags", JS_NewCFunction(ctx, js_shadow_clear_ui_flags, "shadow_clear_ui_flags", 1));
    JS_SetPropertyStr(ctx, global_obj, "shadow_inbound_pad_midi_active", JS_NewCFunction(ctx, js_shadow_inbound_pad_midi_active, "shadow_inbound_pad_midi_active", 0));
    JS_SetPropertyStr(ctx, global_obj, "shadow_overtake_send_external_async_active", JS_NewCFunction(ctx, js_shadow_overtake_send_external_async_active, "shadow_overtake_send_external_async_active", 0));
    JS_SetPropertyStr(ctx, global_obj, "shadow_corun_begin", JS_NewCFunction(ctx, js_shadow_corun_begin, "shadow_corun_begin", 3));
    JS_SetPropertyStr(ctx, global_obj, "shadow_corun_end", JS_NewCFunction(ctx, js_shadow_corun_end, "shadow_corun_end", 0));
    JS_SetPropertyStr(ctx, global_obj, "shadow_corun_set_led_keep_mask", JS_NewCFunction(ctx, js_shadow_corun_set_led_keep_mask, "shadow_corun_set_led_keep_mask", 1));
    JS_SetPropertyStr(ctx, global_obj, "shadow_corun_state", JS_NewCFunction(ctx, js_shadow_corun_state, "shadow_corun_state", 0));
    JS_SetPropertyStr(ctx, global_obj, "shadow_corun_overlay", JS_NewCFunction(ctx, js_shadow_corun_overlay, "shadow_corun_overlay", 2));
    /* Cede-default model API (keep-by-default; tool lists only what it cedes). */
    JS_SetPropertyStr(ctx, global_obj, "shadow_corun_begin_cede", JS_NewCFunction(ctx, js_shadow_corun_begin_cede, "shadow_corun_begin_cede", 4));
    JS_SetPropertyStr(ctx, global_obj, "shadow_corun_set_cede_mask", JS_NewCFunction(ctx, js_shadow_corun_set_cede_mask, "shadow_corun_set_cede_mask", 1));
    JS_SetPropertyStr(ctx, global_obj, "shadow_corun_set_led_cede_mask", JS_NewCFunction(ctx, js_shadow_corun_set_led_cede_mask, "shadow_corun_set_led_cede_mask", 1));
    JS_SetPropertyStr(ctx, global_obj, "shadow_corun_event_owner", JS_NewCFunction(ctx, js_shadow_corun_event_owner, "shadow_corun_event_owner", 2));
    /* Owner enum (matches corun_owner_t) — for JS dispatch decisions. */
    JS_SetPropertyStr(ctx, global_obj, "CORUN_OWNER_TOOL", JS_NewInt32(ctx, CORUN_OWNER_TOOL));
    JS_SetPropertyStr(ctx, global_obj, "CORUN_OWNER_PEER", JS_NewInt32(ctx, CORUN_OWNER_PEER));
    JS_SetPropertyStr(ctx, global_obj, "CORUN_OWNER_BOTH", JS_NewInt32(ctx, CORUN_OWNER_BOTH));
    JS_SetPropertyStr(ctx, global_obj, "CORUN_OWNER_NONE", JS_NewInt32(ctx, CORUN_OWNER_NONE));
    /* Co-run target enum (matches corun_target_t in shadow_constants.h). */
    JS_SetPropertyStr(ctx, global_obj, "CORUN_TARGET_NONE",        JS_NewInt32(ctx, CORUN_TARGET_NONE));
    JS_SetPropertyStr(ctx, global_obj, "CORUN_TARGET_CHAIN_EDIT",  JS_NewInt32(ctx, CORUN_TARGET_CHAIN_EDIT));
    JS_SetPropertyStr(ctx, global_obj, "CORUN_TARGET_MOVE_NATIVE", JS_NewInt32(ctx, CORUN_TARGET_MOVE_NATIVE));
    /* Control-surface group bitfield (matches CORUN_GRP_* in shadow_constants.h). */
    JS_SetPropertyStr(ctx, global_obj, "CORUN_GRP_OLED",          JS_NewInt32(ctx, CORUN_GRP_OLED));
    JS_SetPropertyStr(ctx, global_obj, "CORUN_GRP_PADS",          JS_NewInt32(ctx, CORUN_GRP_PADS));
    JS_SetPropertyStr(ctx, global_obj, "CORUN_GRP_STEPS",         JS_NewInt32(ctx, CORUN_GRP_STEPS));
    JS_SetPropertyStr(ctx, global_obj, "CORUN_GRP_TRANSPORT",     JS_NewInt32(ctx, CORUN_GRP_TRANSPORT));
    JS_SetPropertyStr(ctx, global_obj, "CORUN_GRP_JOG",           JS_NewInt32(ctx, CORUN_GRP_JOG));
    JS_SetPropertyStr(ctx, global_obj, "CORUN_GRP_JOG_TURN",      JS_NewInt32(ctx, CORUN_GRP_JOG_TURN));
    JS_SetPropertyStr(ctx, global_obj, "CORUN_GRP_JOG_CLICK",     JS_NewInt32(ctx, CORUN_GRP_JOG_CLICK));
    JS_SetPropertyStr(ctx, global_obj, "CORUN_GRP_TRACK_BUTTONS", JS_NewInt32(ctx, CORUN_GRP_TRACK_BUTTONS));
    JS_SetPropertyStr(ctx, global_obj, "CORUN_GRP_KNOBS",         JS_NewInt32(ctx, CORUN_GRP_KNOBS));
    JS_SetPropertyStr(ctx, global_obj, "CORUN_GRP_MASTER",        JS_NewInt32(ctx, CORUN_GRP_MASTER));
    JS_SetPropertyStr(ctx, global_obj, "CORUN_GRP_SHIFT",         JS_NewInt32(ctx, CORUN_GRP_SHIFT));
    JS_SetPropertyStr(ctx, global_obj, "CORUN_GRP_BACK",          JS_NewInt32(ctx, CORUN_GRP_BACK));
    JS_SetPropertyStr(ctx, global_obj, "CORUN_GRP_MENU",          JS_NewInt32(ctx, CORUN_GRP_MENU));
    JS_SetPropertyStr(ctx, global_obj, "CORUN_GRP_TOUCH",         JS_NewInt32(ctx, CORUN_GRP_TOUCH));
    JS_SetPropertyStr(ctx, global_obj, "CORUN_GRP_MUTE",          JS_NewInt32(ctx, CORUN_GRP_MUTE));
    /* Extended buttons — now first-class, published so modules stop hand-copying. */
    JS_SetPropertyStr(ctx, global_obj, "CORUN_GRP_PLAY",          JS_NewInt32(ctx, CORUN_GRP_PLAY));
    JS_SetPropertyStr(ctx, global_obj, "CORUN_GRP_REC",           JS_NewInt32(ctx, CORUN_GRP_REC));
    JS_SetPropertyStr(ctx, global_obj, "CORUN_GRP_SAMPLE",        JS_NewInt32(ctx, CORUN_GRP_SAMPLE));
    JS_SetPropertyStr(ctx, global_obj, "CORUN_GRP_LOOP",          JS_NewInt32(ctx, CORUN_GRP_LOOP));
    JS_SetPropertyStr(ctx, global_obj, "CORUN_GRP_COPY",          JS_NewInt32(ctx, CORUN_GRP_COPY));
    JS_SetPropertyStr(ctx, global_obj, "CORUN_GRP_DELETE",        JS_NewInt32(ctx, CORUN_GRP_DELETE));
    JS_SetPropertyStr(ctx, global_obj, "CORUN_GRP_UNDO",          JS_NewInt32(ctx, CORUN_GRP_UNDO));
    JS_SetPropertyStr(ctx, global_obj, "CORUN_GRP_CAPTURE",       JS_NewInt32(ctx, CORUN_GRP_CAPTURE));
    JS_SetPropertyStr(ctx, global_obj, "CORUN_GRP_NAV_UP",        JS_NewInt32(ctx, CORUN_GRP_NAV_UP));
    JS_SetPropertyStr(ctx, global_obj, "CORUN_GRP_NAV_DOWN",      JS_NewInt32(ctx, CORUN_GRP_NAV_DOWN));
    JS_SetPropertyStr(ctx, global_obj, "CORUN_GRP_NAV_LEFT",      JS_NewInt32(ctx, CORUN_GRP_NAV_LEFT));
    JS_SetPropertyStr(ctx, global_obj, "CORUN_GRP_NAV_RIGHT",     JS_NewInt32(ctx, CORUN_GRP_NAV_RIGHT));
    JS_SetPropertyStr(ctx, global_obj, "CORUN_GRP_NAV",           JS_NewInt32(ctx, CORUN_GRP_NAV));
    JS_SetPropertyStr(ctx, global_obj, "CORUN_GRP_EDIT",          JS_NewInt32(ctx, CORUN_GRP_EDIT));
    JS_SetPropertyStr(ctx, global_obj, "CORUN_KEEP_DEFAULT",      JS_NewInt32(ctx, CORUN_KEEP_DEFAULT));
    JS_SetPropertyStr(ctx, global_obj, "CORUN_KEEP_BACK",         JS_NewInt32(ctx, CORUN_KEEP_BACK));
    JS_SetPropertyStr(ctx, global_obj, "CORUN_F_OWN_BACK",        JS_NewInt32(ctx, CORUN_F_OWN_BACK));
    JS_SetPropertyStr(ctx, global_obj, "shadow_get_open_tool_cmd",
        JS_NewCFunction(ctx, js_shadow_get_open_tool_cmd, "shadow_get_open_tool_cmd", 0));
    JS_SetPropertyStr(ctx, global_obj, "shadow_get_selected_slot", JS_NewCFunction(ctx, js_shadow_get_selected_slot, "shadow_get_selected_slot", 0));
    JS_SetPropertyStr(ctx, global_obj, "shadow_get_ui_slot", JS_NewCFunction(ctx, js_shadow_get_ui_slot, "shadow_get_ui_slot", 0));
    JS_SetPropertyStr(ctx, global_obj, "shadow_get_shift_held", JS_NewCFunction(ctx, js_shadow_get_shift_held, "shadow_get_shift_held", 0));
    JS_SetPropertyStr(ctx, global_obj, "shadow_get_display_mode", JS_NewCFunction(ctx, js_shadow_get_display_mode, "shadow_get_display_mode", 0));
    JS_SetPropertyStr(ctx, global_obj, "shadow_get_move_ui_mode", JS_NewCFunction(ctx, js_shadow_get_move_ui_mode, "shadow_get_move_ui_mode", 0));
    JS_SetPropertyStr(ctx, global_obj, "shadow_set_overtake_mode", JS_NewCFunction(ctx, js_shadow_set_overtake_mode, "shadow_set_overtake_mode", 1));
    JS_SetPropertyStr(ctx, global_obj, "shadow_set_skip_led_clear", JS_NewCFunction(ctx, js_shadow_set_skip_led_clear, "shadow_set_skip_led_clear", 1));
    JS_SetPropertyStr(ctx, global_obj, "shadow_set_overtake_suppress_sysex", JS_NewCFunction(ctx, js_shadow_set_overtake_suppress_sysex, "shadow_set_overtake_suppress_sysex", 1));
    JS_SetPropertyStr(ctx, global_obj, "shadow_restore_knob_leds", JS_NewCFunction(ctx, js_shadow_restore_knob_leds, "shadow_restore_knob_leds", 0));
    JS_SetPropertyStr(ctx, global_obj, "shadow_set_suspend_overtake", JS_NewCFunction(ctx, js_shadow_set_suspend_overtake, "shadow_set_suspend_overtake", 1));
    JS_SetPropertyStr(ctx, global_obj, "shadow_get_suspend_overtake", JS_NewCFunction(ctx, js_shadow_get_suspend_overtake, "shadow_get_suspend_overtake", 0));
    JS_SetPropertyStr(ctx, global_obj, "shadow_consume_resume_last_tool", JS_NewCFunction(ctx, js_shadow_consume_resume_last_tool, "shadow_consume_resume_last_tool", 0));
    JS_SetPropertyStr(ctx, global_obj, "host_mute_move_audio", JS_NewCFunction(ctx, js_host_mute_move_audio, "host_mute_move_audio", 1));
    JS_SetPropertyStr(ctx, global_obj, "shadow_get_pad_led_snapshot", JS_NewCFunction(ctx, js_shadow_get_pad_led_snapshot, "shadow_get_pad_led_snapshot", 0));
    JS_SetPropertyStr(ctx, global_obj, "shadow_request_exit", JS_NewCFunction(ctx, js_shadow_request_exit, "shadow_request_exit", 0));
    JS_SetPropertyStr(ctx, global_obj, "shadow_control_restart", JS_NewCFunction(ctx, js_shadow_control_restart, "shadow_control_restart", 0));
    JS_SetPropertyStr(ctx, global_obj, "shadow_load_ui_module", JS_NewCFunction(ctx, js_shadow_load_ui_module, "shadow_load_ui_module", 1));
    JS_SetPropertyStr(ctx, global_obj, "shadow_set_param", JS_NewCFunction(ctx, js_shadow_set_param, "shadow_set_param", 3));
    JS_SetPropertyStr(ctx, global_obj, "shadow_set_param_timeout", JS_NewCFunction(ctx, js_shadow_set_param_timeout, "shadow_set_param_timeout", 4));
    JS_SetPropertyStr(ctx, global_obj, "shadow_get_param", JS_NewCFunction(ctx, js_shadow_get_param, "shadow_get_param", 2));
    JS_SetPropertyStr(ctx, global_obj, "shadow_get_params", JS_NewCFunction(ctx, js_shadow_get_params, "shadow_get_params", 3));
    JS_SetPropertyStr(ctx, global_obj, "shadow_set_params", JS_NewCFunction(ctx, js_shadow_set_params, "shadow_set_params", 4));
    JS_SetPropertyStr(ctx, global_obj, "shadow_param_lane_used", JS_NewCFunction(ctx, js_shadow_param_lane_used, "shadow_param_lane_used", 0));
    JS_SetPropertyStr(ctx, global_obj, "shadow_take_dirty_slots", JS_NewCFunction(ctx, js_shadow_take_dirty_slots, "shadow_take_dirty_slots", 0));
    JS_SetPropertyStr(ctx, global_obj, "shadow_take_dirty_slot_config", JS_NewCFunction(ctx, js_shadow_take_dirty_slot_config, "shadow_take_dirty_slot_config", 0));
    JS_SetPropertyStr(ctx, global_obj, "shadow_take_dirty_fx_buses", JS_NewCFunction(ctx, js_shadow_take_dirty_fx_buses, "shadow_take_dirty_fx_buses", 0));

    /* OTLP tracing (Phase 2) */
    JS_SetPropertyStr(ctx, global_obj, "host_trace_begin", JS_NewCFunction(ctx, js_host_trace_begin, "host_trace_begin", 1));
    JS_SetPropertyStr(ctx, global_obj, "host_trace_end", JS_NewCFunction(ctx, js_host_trace_end, "host_trace_end", 1));

    /* Register MIDI output functions for overtake modules */
    JS_SetPropertyStr(ctx, global_obj, "move_midi_external_send", JS_NewCFunction(ctx, js_move_midi_external_send, "move_midi_external_send", 1));
    JS_SetPropertyStr(ctx, global_obj, "move_midi_internal_send", JS_NewCFunction(ctx, js_move_midi_internal_send, "move_midi_internal_send", 1));
    JS_SetPropertyStr(ctx, global_obj, "shadow_send_midi_to_dsp", JS_NewCFunction(ctx, js_shadow_send_midi_to_dsp, "shadow_send_midi_to_dsp", 1));
    JS_SetPropertyStr(ctx, global_obj, "move_midi_inject_to_move", JS_NewCFunction(ctx, js_move_midi_inject_to_move, "move_midi_inject_to_move", 1));
    JS_SetPropertyStr(ctx, global_obj, "host_ext_midi_remap_set", JS_NewCFunction(ctx, js_host_ext_midi_remap_set, "host_ext_midi_remap_set", 2));
    JS_SetPropertyStr(ctx, global_obj, "host_ext_midi_remap_clear", JS_NewCFunction(ctx, js_host_ext_midi_remap_clear, "host_ext_midi_remap_clear", 0));
    JS_SetPropertyStr(ctx, global_obj, "host_ext_midi_remap_enable", JS_NewCFunction(ctx, js_host_ext_midi_remap_enable, "host_ext_midi_remap_enable", 1));

    /* Register logging function for JS modules */
    JS_SetPropertyStr(ctx, global_obj, "shadow_log", JS_NewCFunction(ctx, js_shadow_log, "shadow_log", 1));
    JS_SetPropertyStr(ctx, global_obj, "unified_log", JS_NewCFunction(ctx, js_unified_log, "unified_log", 2));
    JS_SetPropertyStr(ctx, global_obj, "unified_log_enabled", JS_NewCFunction(ctx, js_unified_log_enabled, "unified_log_enabled", 0));

    /* Register host functions for store operations.
     * Shared bindings (host_file_exists, host_read_file(_base64),
     * host_write_file, host_http_download(_background),
     * host_http_request_background, host_extract_tar(_strip),
     * host_ensure_dir, host_remove_dir) come from js_host_common.c. */
    js_host_register_common(ctx);
    JS_SetPropertyStr(ctx, global_obj, "host_system_cmd", JS_NewCFunction(ctx, js_host_system_cmd, "host_system_cmd", 1));
    JS_SetPropertyStr(ctx, global_obj, "host_list_modules", JS_NewCFunction(ctx, js_host_list_modules, "host_list_modules", 0));
    JS_SetPropertyStr(ctx, global_obj, "host_rescan_modules", JS_NewCFunction(ctx, js_host_rescan_modules, "host_rescan_modules", 0));
    JS_SetPropertyStr(ctx, global_obj, "host_flush_display", JS_NewCFunction(ctx, js_host_flush_display, "host_flush_display", 0));
    JS_SetPropertyStr(ctx, global_obj, "host_send_screenreader", JS_NewCFunction(ctx, js_host_send_screenreader, "host_send_screenreader", 1));

    /* Register TTS control functions */
    JS_SetPropertyStr(ctx, global_obj, "tts_set_enabled", JS_NewCFunction(ctx, js_tts_set_enabled, "tts_set_enabled", 1));
    JS_SetPropertyStr(ctx, global_obj, "tts_get_enabled", JS_NewCFunction(ctx, js_tts_get_enabled, "tts_get_enabled", 0));
    JS_SetPropertyStr(ctx, global_obj, "tts_set_speed", JS_NewCFunction(ctx, js_tts_set_speed, "tts_set_speed", 1));
    JS_SetPropertyStr(ctx, global_obj, "tts_get_speed", JS_NewCFunction(ctx, js_tts_get_speed, "tts_get_speed", 0));
    JS_SetPropertyStr(ctx, global_obj, "tts_set_pitch", JS_NewCFunction(ctx, js_tts_set_pitch, "tts_set_pitch", 1));
    JS_SetPropertyStr(ctx, global_obj, "tts_get_pitch", JS_NewCFunction(ctx, js_tts_get_pitch, "tts_get_pitch", 0));
    JS_SetPropertyStr(ctx, global_obj, "tts_set_volume", JS_NewCFunction(ctx, js_tts_set_volume, "tts_set_volume", 1));
    JS_SetPropertyStr(ctx, global_obj, "tts_get_volume", JS_NewCFunction(ctx, js_tts_get_volume, "tts_get_volume", 0));
    JS_SetPropertyStr(ctx, global_obj, "tts_set_engine", JS_NewCFunction(ctx, js_tts_set_engine, "tts_set_engine", 1));
    JS_SetPropertyStr(ctx, global_obj, "tts_get_engine", JS_NewCFunction(ctx, js_tts_get_engine, "tts_get_engine", 0));
    JS_SetPropertyStr(ctx, global_obj, "tts_set_debounce", JS_NewCFunction(ctx, js_tts_set_debounce, "tts_set_debounce", 1));
    JS_SetPropertyStr(ctx, global_obj, "tts_get_debounce", JS_NewCFunction(ctx, js_tts_get_debounce, "tts_get_debounce", 0));

    /* Register overlay knobs mode functions */
    JS_SetPropertyStr(ctx, global_obj, "overlay_knobs_set_mode", JS_NewCFunction(ctx, js_overlay_knobs_set_mode, "overlay_knobs_set_mode", 1));
    JS_SetPropertyStr(ctx, global_obj, "overlay_knobs_get_mode", JS_NewCFunction(ctx, js_overlay_knobs_get_mode, "overlay_knobs_get_mode", 0));

    /* Register display mirror functions */
    JS_SetPropertyStr(ctx, global_obj, "display_mirror_set", JS_NewCFunction(ctx, js_display_mirror_set, "display_mirror_set", 1));
    JS_SetPropertyStr(ctx, global_obj, "display_mirror_get", JS_NewCFunction(ctx, js_display_mirror_get, "display_mirror_get", 0));
    JS_SetPropertyStr(ctx, global_obj, "display_mirror_set_shm", JS_NewCFunction(ctx, js_display_mirror_set_shm, "display_mirror_set_shm", 1));

    /* Register set pages functions */

    /* Register MIDI channel indicator functions */
    JS_SetPropertyStr(ctx, global_obj, "midi_indicator_set", JS_NewCFunction(ctx, js_midi_indicator_set, "midi_indicator_set", 1));
    JS_SetPropertyStr(ctx, global_obj, "midi_indicator_get", JS_NewCFunction(ctx, js_midi_indicator_get, "midi_indicator_get", 0));

    /* Register long-press shadow shortcut functions */

    /* Register skipback shortcut functions */
    JS_SetPropertyStr(ctx, global_obj, "skipback_seconds_set", JS_NewCFunction(ctx, js_skipback_seconds_set, "skipback_seconds_set", 1));
    JS_SetPropertyStr(ctx, global_obj, "skipback_seconds_get", JS_NewCFunction(ctx, js_skipback_seconds_get, "skipback_seconds_get", 0));

    /* Register overlay state functions (sampler/skipback state from shim) */
    JS_SetPropertyStr(ctx, global_obj, "shadow_get_overlay_sequence", JS_NewCFunction(ctx, js_shadow_get_overlay_sequence, "shadow_get_overlay_sequence", 0));
    JS_SetPropertyStr(ctx, global_obj, "shadow_get_overlay_state", JS_NewCFunction(ctx, js_shadow_get_overlay_state, "shadow_get_overlay_state", 0));
    JS_SetPropertyStr(ctx, global_obj, "shadow_set_display_overlay", JS_NewCFunction(ctx, js_shadow_set_display_overlay, "shadow_set_display_overlay", 5));


    /* Register pad block function */
    JS_SetPropertyStr(ctx, global_obj, "host_pad_block", JS_NewCFunction(ctx, js_host_pad_block, "host_pad_block", 1));
    JS_SetPropertyStr(ctx, global_obj, "host_vol_block", JS_NewCFunction(ctx, js_host_vol_block, "host_vol_block", 1));
    /* Upstream's name for the same claim (#291): an overtake tool takes CC 79
     * and the master-touch note 8 from Move. One flag, two names. */
    JS_SetPropertyStr(ctx, global_obj, "shadow_set_overtake_suppress_master_volume", JS_NewCFunction(ctx, js_host_vol_block, "shadow_set_overtake_suppress_master_volume", 1));
    JS_SetPropertyStr(ctx, global_obj, "shadow_overtake_move_inject_active", JS_NewCFunction(ctx, js_shadow_overtake_move_inject_active, "shadow_overtake_move_inject_active", 0));
    JS_SetPropertyStr(ctx, global_obj, "host_get_device_ip", JS_NewCFunction(ctx, js_host_get_device_ip, "host_get_device_ip", 0));

    /* Build facts a module needs to run on more than one host (param namespaces
     * a typeof probe cannot see, plus which install this is) */

    /* Register canvas-input function (jog/master touch forwarding gate) */
    JS_SetPropertyStr(ctx, global_obj, "host_canvas_input", JS_NewCFunction(ctx, js_host_canvas_input, "host_canvas_input", 1));
    JS_SetPropertyStr(ctx, global_obj, "shadow_select_phase_active",
        JS_NewCFunction(ctx, js_shadow_select_phase_active, "shadow_select_phase_active", 0));
    JS_SetPropertyStr(ctx, global_obj, "shadow_select_get_launch",
        JS_NewCFunction(ctx, js_shadow_select_get_launch, "shadow_select_get_launch", 0));
    JS_SetPropertyStr(ctx, global_obj, "shadow_select_phase_end",
        JS_NewCFunction(ctx, js_shadow_select_phase_end, "shadow_select_phase_end", 0));
    JS_SetPropertyStr(ctx, global_obj, "shadow_select_arm",
        JS_NewCFunction(ctx, js_shadow_select_arm, "shadow_select_arm", 0));
    JS_SetPropertyStr(ctx, global_obj, "shadow_select_ready",
        JS_NewCFunction(ctx, js_shadow_select_ready, "shadow_select_ready", 0));
    JS_SetPropertyStr(ctx, global_obj, "shadow_select_headless",
        JS_NewCFunction(ctx, js_shadow_select_headless, "shadow_select_headless", 0));
    JS_SetPropertyStr(ctx, global_obj, "host_claim_ccs", JS_NewCFunction(ctx, js_host_claim_ccs, "host_claim_ccs", 1));
    JS_SetPropertyStr(ctx, global_obj, "host_pad_observe", JS_NewCFunction(ctx, js_host_pad_observe, "host_pad_observe", 1));
    JS_SetPropertyStr(ctx, global_obj, "host_power_claim", JS_NewCFunction(ctx, js_host_power_claim, "host_power_claim", 1));

    /* Register preview player functions */
    JS_SetPropertyStr(ctx, global_obj, "host_preview_play", JS_NewCFunction(ctx, js_host_preview_play, "host_preview_play", 1));
    JS_SetPropertyStr(ctx, global_obj, "host_preview_stop", JS_NewCFunction(ctx, js_host_preview_stop, "host_preview_stop", 0));

    /* Register host hardware-state query functions (feedback gate, etc.) */
    JS_SetPropertyStr(ctx, global_obj, "host_speaker_active", JS_NewCFunction(ctx, js_host_speaker_active, "host_speaker_active", 0));
    JS_SetPropertyStr(ctx, global_obj, "host_line_in_connected", JS_NewCFunction(ctx, js_host_line_in_connected, "host_line_in_connected", 0));
    JS_SetPropertyStr(ctx, global_obj, "host_get_module_metadata", JS_NewCFunction(ctx, js_host_get_module_metadata, "host_get_module_metadata", 1));

    /* Register sampler control functions */
    JS_SetPropertyStr(ctx, global_obj, "host_sampler_start", JS_NewCFunction(ctx, js_host_sampler_start, "host_sampler_start", 1));
    JS_SetPropertyStr(ctx, global_obj, "host_sampler_stop", JS_NewCFunction(ctx, js_host_sampler_stop, "host_sampler_stop", 0));
    JS_SetPropertyStr(ctx, global_obj, "host_sampler_is_recording", JS_NewCFunction(ctx, js_host_sampler_is_recording, "host_sampler_is_recording", 0));
    JS_SetPropertyStr(ctx, global_obj, "host_sampler_set_source", JS_NewCFunction(ctx, js_host_sampler_set_source, "host_sampler_set_source", 1));
    JS_SetPropertyStr(ctx, global_obj, "host_sampler_set_silent", JS_NewCFunction(ctx, js_host_sampler_set_silent, "host_sampler_set_silent", 1));
    JS_SetPropertyStr(ctx, global_obj, "host_sampler_get_samples_written", JS_NewCFunction(ctx, js_host_sampler_get_samples_written, "host_sampler_get_samples_written", 0));
    JS_SetPropertyStr(ctx, global_obj, "host_sampler_set_external_stop", JS_NewCFunction(ctx, js_host_sampler_set_external_stop, "host_sampler_set_external_stop", 1));
    JS_SetPropertyStr(ctx, global_obj, "host_sampler_pause", JS_NewCFunction(ctx, js_host_sampler_pause, "host_sampler_pause", 0));
    JS_SetPropertyStr(ctx, global_obj, "host_sampler_resume", JS_NewCFunction(ctx, js_host_sampler_resume, "host_sampler_resume", 0));
    JS_SetPropertyStr(ctx, global_obj, "host_sampler_is_paused", JS_NewCFunction(ctx, js_host_sampler_is_paused, "host_sampler_is_paused", 0));
    JS_SetPropertyStr(ctx, global_obj, "host_wake_all_slots", JS_NewCFunction(ctx, js_host_wake_all_slots, "host_wake_all_slots", 0));
    JS_SetPropertyStr(ctx, global_obj, "host_get_move_info", JS_NewCFunction(ctx, js_host_get_move_info, "host_get_move_info", 0));
    JS_SetPropertyStr(ctx, global_obj, "host_ui_publish", JS_NewCFunction(ctx, js_host_ui_publish, "host_ui_publish", 1));

    JS_SetPropertyStr(ctx, global_obj, "exit", JS_NewCFunction(ctx, js_exit, "exit", 0));

    JS_FreeValue(ctx, global_obj);

    *prt = rt;
    *pctx = ctx;
}

static int process_shadow_midi(JSContext *ctx, JSValue *onInternal, JSValue *onExternal) {
    if (!shadow_ui_midi_shm) return 0;
    int handled = 0;
    /* IN ARRIVAL ORDER (upstream 1dfd31f5): a ring cursor that persists across
     * calls, bounded to one ring's worth per call. Draining in INDEX order
     * reordered every burst that straddled a drain — see
     * src/host/ui_midi_ring.h. */
    static int ui_midi_rd = 0;
    for (int n = 0; n < MIDI_BUFFER_SIZE / 4; n++) {
        int i = ui_midi_ring_next(shadow_ui_midi_shm, MIDI_BUFFER_SIZE, &ui_midi_rd);
        if (i < 0) break;
        ui_midi_ring_advance(&ui_midi_rd, MIDI_BUFFER_SIZE);
        /* Acquire-load the gate byte: pairs with the producer's release-store
         * in shadow_ui_midi_publish() (schwung_shim.c). Ensures bytes 1-3 are
         * visible whenever byte 0 is nonzero. */
        uint8_t head = __atomic_load_n(&shadow_ui_midi_shm[i], __ATOMIC_ACQUIRE);
        uint8_t cin = head & 0x0F;
        uint8_t cable = (head >> 4) & 0x0F;

        /* CIN 0x04-0x07: SysEx, CIN 0x08-0x0E: Note/CC/etc. A slot we skip is
         * still CLEARED: with a ring cursor the producer comes back to it, and a
         * slot left full would read as "ring full" to it forever. */
        if (cin < 0x04 || cin > 0x0E) {
            __atomic_store_n(&shadow_ui_midi_shm[i], 0, __ATOMIC_RELEASE);
            continue;
        }
        uint8_t msg[3] = { shadow_ui_midi_shm[i + 1], shadow_ui_midi_shm[i + 2], shadow_ui_midi_shm[i + 3] };
        handled = 1;
        if (cable == 2) {
            /* The host router dispatches to the active tool, or the surface. */
            JSValue freshExternal;
            if (getGlobalFunction(ctx, "onMidiMessageExternal", &freshExternal)) {
                callGlobalFunction(ctx, &freshExternal, msg);
                JS_FreeValue(ctx, freshExternal);
            }
        } else {
            /* surface.rx — the instant a pad event reaches JS. The gap back to
             * surface.fwd is this process's pickup latency: the shim publish,
             * plus however long the main loop was still inside the PREVIOUS
             * tick(). That gap is the leg no existing span covers. */
            if (atomic_load_explicit(&schwung_trace_on, memory_order_relaxed)) {
                uint8_t probe[4] = { head, msg[0], msg[1], msg[2] };
                if (surface_is_pad_note(probe)) surface_mark("surface.rx");
            }
            callGlobalFunction(ctx, onInternal, msg);
        }
        /* Release the slot back to the producer. Producer overwrites bytes
         * 1-3 unconditionally on next claim, so we only need to clear byte 0. */
        __atomic_store_n(&shadow_ui_midi_shm[i], 0, __ATOMIC_RELEASE);
    }
    return handled;
}

int main(int argc, char *argv[]) {
    const char *script = SCHWUNG_INSTALL_DIR "/shadow/shadow_ui.js";
    if (argc > 1) {
        script = argv[1];
    }

    if (open_shadow_shm() != 0) {
        fprintf(stderr, "shadow_ui: failed to open shared memory\n");
        return 1;
    }
    unified_log_init();
    shadow_ui_log_line("shadow_ui: shared memory open");
    shadow_ui_write_pid();

    /* OTLP tracing (Phase 2): own process-local ring + exporter, off unless the
     * touch-file is present. Distinct service name → its own traces file; the
     * shim's spans share the system-wide CLOCK_MONOTONIC_RAW timebase, so both
     * align sub-ms on one Tempo timeline. */
    schwung_trace_init("schwung-shadow-ui");

    JSRuntime *rt = NULL;
    JSContext *ctx = NULL;
    init_javascript(&rt, &ctx);

    if (eval_file(ctx, script, 1) != 0) {
        fprintf(stderr, "shadow_ui: failed to load %s\n", script);
        shadow_ui_log_line("shadow_ui: failed to load script");
        return 1;
    }
    shadow_ui_log_line("shadow_ui: script loaded");

    JSValue JSonMidiMessageInternal = JS_UNDEFINED;
    JSValue JSonMidiMessageExternal = JS_UNDEFINED;
    JSValue JSinit = JS_UNDEFINED;
    JSValue JSTick = JS_UNDEFINED;
    JSValue JSSaveState = JS_UNDEFINED;

    if (!getGlobalFunction(ctx, "onMidiMessageInternal", &JSonMidiMessageInternal)) {
        shadow_ui_log_line("shadow_ui: onMidiMessageInternal missing");
    }
    if (!getGlobalFunction(ctx, "onMidiMessageExternal", &JSonMidiMessageExternal)) {
        shadow_ui_log_line("shadow_ui: onMidiMessageExternal missing");
    }
    int jsInitIsDefined = getGlobalFunction(ctx, "init", &JSinit);
    if (!jsInitIsDefined) {
        shadow_ui_log_line("shadow_ui: init missing");
    }
    int jsTickIsDefined = getGlobalFunction(ctx, "tick", &JSTick);
    if (!jsTickIsDefined) {
        shadow_ui_log_line("shadow_ui: tick missing");
    }
    int jsSaveStateIsDefined = getGlobalFunction(ctx, "shadow_save_state_now", &JSSaveState);
    if (!jsSaveStateIsDefined) {
        shadow_ui_log_line("shadow_ui: shadow_save_state_now missing");
    }

    if (jsInitIsDefined) callGlobalFunction(ctx, &JSinit, 0);
    shadow_ui_log_line("shadow_ui: init called");

    int refresh_counter = 0;
    while (!global_exit_flag) {
        if (shadow_control && shadow_control->should_exit) {
            if (jsSaveStateIsDefined) {
                callGlobalFunction(ctx, &JSSaveState, 0);
            }
            break;
        }

        /* Pending param writes go first: one per idle mailbox, paced by the
         * SPI frame. Free when the queue is empty (see shadow_param_queue.h). */
        if (shadow_param) shadow_param_drain_pending();
        pget_stats_maybe_log();

        /* Process incoming MIDI BEFORE tick() so that the current frame's
         * drawUI() reflects the latest input (knob CCs, button presses).
         * This eliminates one full loop iteration of display latency. */
        if (shadow_control && shadow_control->midi_ready != last_midi_ready) {
            last_midi_ready = shadow_control->midi_ready;
            /* process_shadow_midi releases each slot byte-0 individually after
             * dispatch — do NOT wholesale-memset here. Wiping the whole ring
             * after dispatch races with the shim writer and silently drops
             * events written between the shim's slot-empty check and our
             * clear (manifested as dropped pad note-offs under burst). */
            process_shadow_midi(ctx, &JSonMidiMessageInternal, &JSonMidiMessageExternal);
        }

        if (jsTickIsDefined) {
            TRACE_SCOPE("js.tick");   /* root span; param.get etc. nest under it */
            callGlobalFunction(ctx, &JSTick, 0);
        }
        /* The js.tick scope above unwound the per-thread span stack back to
         * depth 0, so any span a JS module opened via host_trace_begin and
         * forgot to host_trace_end() is already dropped from the stack — but its
         * handle-table slot would otherwise stay occupied forever. Reclaim the
         * whole table here (JS spans are per-tick by contract): a stale slot's
         * span_id is provably dead, and a late host_trace_end() against it is a
         * safe no-op. Without this, a module that consistently skips
         * host_trace_end fills all JS_TRACE_MAX_OPEN slots in ~16 ticks, after
         * which every host_trace_begin (from any module) silently returns 0. */
        for (int i = 0; i < JS_TRACE_MAX_OPEN; i++) js_trace_open[i] = 0;

        refresh_counter++;
        /* Poll the trace touch-file off the hot loop (~once/sec at 60 Hz). */
        if ((refresh_counter & 0x3F) == 0) schwung_trace_poll_enable();
        if ((js_display_screen_dirty || (refresh_counter % 30 == 0)) && shadow_display_shm) {
            js_display_pack(packed_buffer);
            memcpy(shadow_display_shm, packed_buffer, DISPLAY_BUFFER_SIZE);
            js_display_screen_dirty = 0;
        }

        /* Overtake modules need a faster tick rate for responsive display/LED
         * updates.  Normal shadow UI (slot management) is fine at ~60 Hz. */
        if (shadow_control && shadow_control->overtake_mode >= 2) {
            usleep(2000);   /* ~500 Hz effective (minus tick work) */
        } else {
            usleep(16000);  /* ~60 Hz for normal shadow UI */
        }
    }

    schwung_trace_shutdown();   /* flush + stop the trace exporter (drain last spans) */
    js_std_free_handlers(rt);
    JS_FreeContext(ctx);
    JS_FreeRuntime(rt);
    return 0;
}
