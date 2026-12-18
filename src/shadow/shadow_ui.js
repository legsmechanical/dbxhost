import * as os from 'os';
import * as std from 'std';

/* Import unified logger */
import { log as unifiedLog, installConsoleOverride } from '/data/UserData/schwung/shared/logger.mjs';

/* Install console.log override to route to unified debug.log */
installConsoleOverride('shadow');

/* Debug logging function - now uses unified logger */
function debugLog(msg) {
    unifiedLog('shadow', msg);
}

/* Log at startup */
debugLog("shadow_ui.js loaded");

/* Import shared utilities - single source of truth */
import {
    MoveMainKnob,      // CC 14 - jog wheel
    MoveMainButton,    // CC 3 - jog click
    MoveBack,          // CC 51 - back button
    MoveRow1, MoveRow2, MoveRow3, MoveRow4,  // Track buttons (CC 43, 42, 41, 40)
    MoveKnob1, MoveKnob2, MoveKnob3, MoveKnob4,
    MoveKnob5, MoveKnob6, MoveKnob7, MoveKnob8,
    MoveKnob1Touch, MoveKnob8Touch,  // Capacitive touch notes (0-7)
    MidiNoteOn, MidiNoteOff
} from '/data/UserData/schwung/shared/constants.mjs';

import {
    SCREEN_WIDTH, SCREEN_HEIGHT,
    TITLE_Y, TITLE_RULE_Y,
    LIST_TOP_Y, LIST_LINE_HEIGHT, LIST_HIGHLIGHT_HEIGHT,
    LIST_LABEL_X, LIST_VALUE_X,
    FOOTER_TEXT_Y, FOOTER_RULE_Y,
    truncateText
} from '/data/UserData/schwung/shared/chain_ui_views.mjs';

import { decodeDelta } from '/data/UserData/schwung/shared/input_filter.mjs';
import * as BusModel from '/data/UserData/schwung/shared/bus_model.mjs';
/* Snapshot / recall — the PURE half (parsers, the restore planner, the bulk
 * packing). The host bindings below drive it; dAVEBOx owns the gesture. */
import { parseSlotSnapshot, parseBusSnapshot, planRestore, planReorders, batchWrites, bulkEncodeItems, bulkDecode, scopeForWrites }
    from '/data/UserData/schwung/shared/snapshot.mjs';
/* The ONE definition of "this two-state control is a momentary button", shared
 * with the param-pages knob grid. See isTriggerParam below for why this file
 * cannot settle the question from `access` alone. */
import { inferMomentary } from '/data/UserData/schwung/shared/param_pages/param_meta.mjs';
import { knobInit, knobTick, knobConfigFromMeta } from '/data/UserData/schwung/shared/knob_engine.mjs';
import {
    formatParamValue as ufFormatParamValue,
    formatParamForSet as ufFormatParamForSet,
} from '/data/UserData/schwung/shared/param_format.mjs';

/* Volume touch note for Shift+Vol+Jog detection */
const VOLUME_TOUCH_NOTE = 8;

import {
    drawMenuHeader as drawHeader,
    drawLoadingScreen,
    drawMenuFooter as drawFooter,
    drawMenuList,
    drawStatusOverlay,
    drawMessageOverlay,
    showOverlay,
    hideOverlay,
    tickOverlay,
    drawOverlay,
    menuLayoutDefaults,
    LIST_BOTTOM_CLEARANCE,
    VALUE_RIGHT_CLEARANCE
} from '/data/UserData/schwung/shared/menu_layout.mjs';

import {
    wrapText,
    createScrollableText,
    handleScrollableTextJog,
    isActionSelected,
    drawScrollableText
} from '/data/UserData/schwung/shared/scrollable_text.mjs';

import {
    getHostVersion
} from '/data/UserData/schwung/shared/store_utils.mjs';

import {
    openTextEntry,
    isTextEntryActive,
    handleTextEntryMidi,
    drawTextEntry,
    tickTextEntry,
    padSelectGlobal,
    setPadSelectGlobal,
    textPreviewGlobal,
    setTextPreviewGlobal
} from '/data/UserData/schwung/shared/text_entry.mjs';

import {
    announce,
    announceMenuItem,
    announceParameter
} from '/data/UserData/schwung/shared/screen_reader.mjs';

import {
    fetchAndParseManual,
    refreshManualBackground,
    processDownloadedHtml
} from '/data/UserData/schwung/shared/parse_move_manual.mjs';

import {
    OVERLAY_NONE,
    OVERLAY_SAMPLER,
    OVERLAY_SKIPBACK,
    OVERLAY_SHIFT_KNOB,
    drawSamplerOverlay,
    drawSkipbackToast,
    drawShiftKnobOverlay,
    SHIFT_KNOB_BOX_X,
    SHIFT_KNOB_BOX_Y,
    SHIFT_KNOB_BOX_W,
    SHIFT_KNOB_BOX_H
} from '/data/UserData/schwung/shared/sampler_overlay.mjs';

import {
    maybeConfirmForModule,
    confirmLineInput,
    consumesLineInput,
    feedbackGateActive,
    feedbackGateCancel,
    feedbackGateDraw,
    feedbackGateInput,
} from '/data/UserData/schwung/shared/feedback_gate.mjs';

import {
    buildFilepathBrowserState,
    refreshFilepathBrowser,
    moveFilepathBrowserSelection,
    activateFilepathBrowserItem,
    /* The browser's BEHAVIOUR, moved down beside its state so a second consumer
     * inherits it instead of rediscovering the gap on hardware. See the live
     * preview section of filepath_browser.mjs for the two-member io contract. */
    initFilepathPreview,
    armFilepathPreview,
    tickFilepathPreview,
    syncFilepathPreviewToSelection,
    commitFilepathSelection,
    finishFilepathPreview
} from '/data/UserData/schwung/shared/filepath_browser.mjs';

import {
    standaloneSessionActive,
    setUuidIsProvisional
} from '/data/UserData/schwung/shared/session_state.mjs';

/* One definition of "which key does this component publish a load failure
 * under, and does it have one". The rule was only here, so the second consumer
 * (dAVEBOx, which draws its own screens) silently had no such check at all. The
 * rule is shared now; the overlay below stays the host's own. */
import { readComponentError }
    from '/data/UserData/schwung/shared/component_error.mjs';

/* Shared context for view modules */
import { ctx as _ctx } from './shadow_ui_ctx.mjs';

/* Extracted view modules */
import {
    SLOT_SETTINGS,
    getSlotSettingValue,
} from './shadow_ui_slots.mjs';
import {
    PATCH_INDEX_NONE,
    loadPatchList, findPatchIndexByName, findPatchByName,
    applyPatchSelection as _applyPatchSelection,
    drawPatches as _drawPatches,
    drawPatchDetail as _drawPatchDetail,
    drawComponentParams as _drawComponentParams,
    enterPatchBrowser as _enterPatchBrowser,
    enterPatchDetail as _enterPatchDetail,
    enterComponentParams as _enterComponentParams,
    handlePatchesJog, handlePatchDetailJog, handleComponentParamsJog,
    handlePatchesSelect, handlePatchDetailSelect, handleComponentParamsSelect,
    handlePatchesBack, handlePatchDetailBack, handleComponentParamsBack
} from './shadow_ui_patches.mjs';
import {
    drawPresets as _drawPresets,
    drawPresetDetail as _drawPresetDetail,
    enterPresetBrowser as _enterPresetBrowser,
    handlePresetsJog, handlePresetDetailJog,
    handlePresetsSelect, handlePresetDetailSelect,
    handlePresetsBack, handlePresetDetailBack,
    tickPresetPreview, isPresetPreviewActive
} from './shadow_ui_presets.mjs';
import {
    drawMasterFx as _drawMasterFx,
    getMasterFxDisplayName as _getMasterFxDisplayName,
    enterMasterFxSettings as _enterMasterFxSettings
} from './shadow_ui_master_fx.mjs';
import {
    scanForToolModules as _scanForToolModules,
    enterToolsMenu as _enterToolsMenu,
    drawToolsMenu as _drawToolsMenu,
    drawToolFileBrowser as _drawToolFileBrowser,
    drawToolEngineSelect as _drawToolEngineSelect,
    drawToolConfirm as _drawToolConfirm,
    drawToolProcessing as _drawToolProcessing,
    drawToolResult as _drawToolResult,
    drawToolStemReview as _drawToolStemReview,
    drawToolSetPicker as _drawToolSetPicker
} from './shadow_ui_tools.mjs';
import {
    drawStorePickerResult as _drawStorePickerResult
} from './shadow_ui_store.mjs';
import {
    drawChainSettings as _drawChainSettings,
    drawGlobalSettings as _drawGlobalSettings
} from './shadow_ui_settings.mjs';

/* ================= THE KNOB GRID (param pages) =========================
 *
 * The hosted-module parameter editor as eight knobs instead of a scrolling
 * list. Adopted from upstream Schwung v1.0.0; the engine is in
 * shared/param_pages/ and is pure, and shadow_ui_param_pages.mjs is the thin
 * binding to this file. See docs/PARAM_PAGES.md.
 *
 * Which one you get is the Param View global setting (Display -> Param View),
 * and the hierarchy editor below is still the other half of that answer --
 * this fork adopted the grid WITHOUT retiring the list, unlike upstream. */
import {
    paramPagesEnabled, enterParamPages, exitParamPages, paramPagesActive,
    paramPagesEntering,
    tickParamPages, drawParamPages, handleParamPagesMidi,
    paramPagesComponent, paramPagesSlot, clearParamPagesTouch, paramPagesRefreshTrailing,
    paramPagesChildIndex, paramPagesLevelNameOf, paramPagesCachedValue,
    PARAM_VIEW_LIST, PARAM_VIEW_KNOBS
} from './shadow_ui_param_pages.mjs';
/* Container + sample decoding for the fullscreen wave editor, shared with the
 * sample cell's peak reader so the two never disagree about a file. */
import { locateAudioData, sampleReader, sampleBytesFor } from '/data/UserData/schwung/shared/param_pages/wav_format.mjs';
/* One definition of the `visible_if` rule and its value helpers, shared with
 * every other consumer of the param-pages library — see visibility.mjs. */
import { evaluateVisibility, parseMetaBool, parseMetaNumber,
         compareConditionValue, normalizeVisibilityConditionKey }
    from '/data/UserData/schwung/shared/param_pages/visibility.mjs';
/* Registers the QuickJS file IO wav_peaks.mjs streams a sample through. It
 * names the `std`/`os` MODULES, which node has no idea about, so it is
 * imported HERE -- shadow_ui.js is the one shadow file node never imports --
 * and never from shadow_ui_param_pages.mjs, which the host tests do load. */
import { WAV_QJS_IO } from '/data/UserData/schwung/shared/param_pages/wav_io_qjs.mjs';

import {
    NEUTRAL_CLAIMS as PRIMARY_NEUTRAL_CLAIMS,
    deriveClaims as primaryDeriveClaims,
    computeOps as primaryComputeOps,
    applyOps as primaryApplyOps
} from './shadow_ui_primary.mjs';

/* Track buttons - derive from imported constants */
const TRACK_CC_START = MoveRow4;  // CC 40
const TRACK_CC_END = MoveRow1;    // CC 43
const SHADOW_UI_SLOTS = 8;

/* UI flags from shim (must match SHADOW_UI_FLAG_* in shim) */
const SHADOW_UI_FLAG_JUMP_TO_SLOT = 0x01;
const SHADOW_UI_FLAG_JUMP_TO_MASTER_FX = 0x02;
const SHADOW_UI_FLAG_JUMP_TO_OVERTAKE = 0x04;
const SHADOW_UI_FLAG_SAVE_STATE = 0x08;
const SHADOW_UI_FLAG_JUMP_TO_SCREENREADER = 0x10;
const SHADOW_UI_FLAG_SET_CHANGED = 0x20;
const SHADOW_UI_FLAG_JUMP_TO_SETTINGS = 0x40;
const SHADOW_UI_FLAG_JUMP_TO_TOOLS = 0x80;

/* Knob CC range for parameter control */
const KNOB_CC_START = MoveKnob1;  // CC 71
const KNOB_CC_END = MoveKnob8;    // CC 78
const NUM_KNOBS = 8;

/* Overtake encoder accumulation — batch knob/jog deltas and flush once per tick.
 * Without this, every encoder tick generates a separate IPC round-trip to the
 * module, causing sluggish response when turning fast. */
let overtakeKnobDelta = [0, 0, 0, 0, 0, 0, 0, 0];  // Accumulated delta per knob (CC 71-78)
let overtakeJogDelta = 0;                             // Accumulated delta for jog wheel (CC 14)

/* Overlay view tracking: coRunView holds an overlay service's own navigation
 * state so deeper views work without touching the outer `view`, which stays
 * at VIEWS.OVERTAKE_MODULE so the tool ticks. (The chain-edit co-run SESSION
 * this machinery originally served was deleted 2026-08-09 — sound mode owns
 * in-session chain editing; move-native co-run needs none of this because
 * Move firmware owns the OLED there.) */
let coRunView = -1;

/* Co-run control-surface groups — JS mirror of the canonical map in
 * shadow_constants.h (corun_group_for_event). The tool declares which groups it
 * KEEPS via shadow_corun_begin; the chain-edit intercept below routes a control
 * to the editor only when its group CEDES (not kept). The shim owns the same
 * decision for move_native; this mirror is just for the in-process chain editor. */
const CORUN_GRP_OLED = 1 << 0, CORUN_GRP_PADS = 1 << 1, CORUN_GRP_STEPS = 1 << 2,
      CORUN_GRP_TRANSPORT = 1 << 3, CORUN_GRP_JOG_TURN = 1 << 4, CORUN_GRP_TRACK_BUTTONS = 1 << 5,
      CORUN_GRP_KNOBS = 1 << 6, CORUN_GRP_MASTER = 1 << 7, CORUN_GRP_SHIFT = 1 << 8,
      CORUN_GRP_BACK = 1 << 9, CORUN_GRP_MENU = 1 << 10, CORUN_GRP_TOUCH = 1 << 11,
      CORUN_GRP_JOG_CLICK = 1 << 27;   /* the jog is two groups: turn and click */
const CORUN_KEEP_DEFAULT = CORUN_GRP_PADS | CORUN_GRP_STEPS | CORUN_GRP_TRANSPORT | CORUN_GRP_MENU;
let coRunKeepMask = 0;  // polled from shadow_control; 0 = default split
/* True when the tool CEDES this group to the co-run UI (so the editor handles it). */
function coRunCedes(grp) {
    const m = coRunKeepMask ? coRunKeepMask : CORUN_KEEP_DEFAULT;
    return grp !== 0 && (m & grp) === 0;
}

/* True while shadow_ui is drawing an addressed-view overlay over a
 * still-running tool. The outer `view` stays OVERTAKE_MODULE and coRunView
 * holds the drawn screen, so the dispatcher keeps delegating
 * pads/steps/transport + LEDs to the tool. */
function coRunUiActive() { return corunOverlayId != null; }

/* Should shadow_ui's overlay intercept handle this control group? ONE uniform
 * rule for every UI element: handle it when the tool KEEPS it — the tool keeps
 * exactly the UI elements it wants the overlay to drive (kept events reach
 * this process; ceded ones go to Move firmware). A tool thus enables, e.g.,
 * overlay knob editing simply by keeping CORUN_GRP_KNOBS — no view-specific
 * code in the dispatcher. */
function coRunWants(grp) {
    return corunOverlayId != null && !coRunCedes(grp);
}

/* Param-shim originals. When a chain module's UI is "loaded" (or when
 * enterHierarchyEditor / setupModuleParamShims fires), the shadow_ui
 * shims host_module_get_param / host_module_set_param so chain-editor
 * queries route to the slot's DSP. That's correct for native chain
 * editing — but during co-run, the active tool module ALSO calls those
 * globals expecting to talk to ITS OWN DSP. Without a swap, the tool
 * silently misroutes every IPC at the chain slot, which manifests as
 * pads not emitting MIDI, transport not working, and audio glitches.
 * setupModuleParamShims now caches the originals and we restore them
 * around every tool callback (tick + onMidiMessageInternal). */
let originalHostGetParam = null;
let originalHostSetParam = null;
let paramShimsInstalled = false;

/* Root for HOST STATE (set state, slot state, config files). Composed from
 * the build's install dir — registered by js_host_register_common — NOT a
 * literal: a secondary install (different SCHWUNG_INSTALL_DIR) is otherwise
 * split-brained, its C side reading install-dir paths while this file writes
 * the default install's tree, with no error either way (found on hardware
 * 2026-08-06 as "slot settings don't stick"). Each install is a SEPARATE
 * workspace: state never crosses installs. Deliberately shared across
 * installs and therefore NOT under this root: modules, patches, presets
 * (user content), and transient cross-host command files (open_tool_cmd). */
const HOST_STATE_ROOT = (typeof HOST_INSTALL_DIR === "string" && HOST_INSTALL_DIR)
    ? HOST_INSTALL_DIR : "/data/UserData/schwung";

const CONFIG_PATH = HOST_STATE_ROOT + "/shadow_chain_config.json";

/* Per-event MIDI tracing in overtake mode. OFF unless
 * <HOST_STATE_ROOT>/overtake_midi_log_on exists.
 *
 * The two debugLog sites it gates emit a line each for every MIDI event while
 * an overtake tool is up — under a knob sweep, hundreds of lines a second, as
 * file I/O on the loop that has to drain the input ring (which drops silently
 * when full). The fork already narrowed them to status >= 0x80; this turns
 * them off entirely unless someone is actually looking.
 *
 * Probed once and cached; touch the file and restart shadow_ui to enable. */
let overtakeMidiLogFlag;
function overtakeMidiLogEnabled() {
    if (overtakeMidiLogFlag === undefined) {
        overtakeMidiLogFlag = false;
        try {
            if (typeof host_file_exists === "function") {
                overtakeMidiLogFlag =
                    !!host_file_exists(HOST_STATE_ROOT + "/overtake_midi_log_on");
            }
        } catch (e) { overtakeMidiLogFlag = false; }
    }
    return overtakeMidiLogFlag;
}
/* ⭑ Per-set state lives INSIDE the set's own directory (state co-location,
 * 2026-08-12): Sets/<uuid>/<state dir>/host/. Must agree with the C side's
 * resolve in shadow_chain_mgmt.c (dbx_state_subdir.h) — the shim reads at boot what this
 * file writes on SET_CHANGED. Pinned by check-config.sh. Valid whenever a set
 * is loaded: the launcher binds the session library over Sets/ before Move
 * starts, so a uuid we are told about is a dir that exists there. */
const SETS_LIBRARY_DIR = "/data/UserData/UserLibrary/Sets";
/* The JS copy of dbx_project_path.h's rule. ⚠ ONE RULE, SEVERAL LANGUAGES —
 * read that header for WHY this resolves at all; check-config.sh pins the
 * copies together. Same contract: resolve the entry, and keep the literal
 * join when it cannot be resolved (ENOENT is the NORMAL case for a project
 * being created — returning nothing would file its first write nowhere). */
function dbxProjectDir(root, uuid) {
    const joined = root + "/" + uuid;
    try {
        const r = os.realpath(joined);
        if (r && r[1] === 0 && r[0]) return r[0];
    } catch (e) { /* fall through to the join */ }
    return joined;
}

function perSetStateDir(uuid, create) {
    /* ⚠⚠ Empty for a PROVISIONAL identity. `__pending-N-M` is this process's
     * OWN placeholder (shadow_set_pages.c publishes it when Move's song index
     * moves before the set folder exists) — building a state path from it
     * creates a fake project directory in the set library and files host slot
     * state where no real project will read it. Callers must treat "" as
     * "nowhere to save yet" and skip. */
    if (!uuid || setUuidIsProvisional(uuid)) return "";
    /* ⚠⚠ The state dir's NAME is resolved, never spelled (set-folder order
     * fix): `dAVEBOx` or `dAVEBOx~<n>`, whichever lists after Move's song
     * folder. `create` runs the chooser when the project has none yet. */
    const setDir = dbxProjectDir(SETS_LIBRARY_DIR, uuid);
    return setDir + "/" + host_state_subdir(setDir, !!create) + "/host";
}
const PATCH_DIR = "/data/UserData/schwung/patches";
const SLOT_STATE_DIR_DEFAULT = HOST_STATE_ROOT + "/slot_state";
let activeSlotStateDir = SLOT_STATE_DIR_DEFAULT;
/* Autosave timing is in MILLISECONDS, never ticks: the overtake loop runs
 * up to ~500 Hz against the classic UI's ~60, so a tick count is a different
 * duration in every mode — a "10 s" cap counted in ticks was ~2 s under an
 * overtake tool, and a per-tick writer then cost a full slot serialization
 * on the SPI thread every 2 s (a 300 ms UI stall, visible as the playhead
 * sticking on one step). */
const AUTOSAVE_MAX_DEFER_MS = 10000;  /* a dirty unit never waits longer than this */
/* Overtake autosave: ticks of quiet before a dirty slot is written. Long enough
 * that a continuous knob sweep collapses into one save (flash write
 * amplification is the risk here, not CPU), short enough that a user who edits
 * and then walks away loses nothing. */
/* Mid-session autosave is DIRTY-DRIVEN and unconditional (P4b, 2026-08-08):
 * the C layer sets a take-mask bit on every slot/bus param write, a quiet
 * period coalesces a knob sweep into one save, and one unit (slot or FX bus)
 * is written per tick. The old interval save (every ~10 s, every slot,
 * regardless of change) is gone — it was flash write amplification with no
 * added safety once the savers preserve files on a timed-out read and the
 * transition flushes (set change, suspend, exit) still walk everything. */
const AUTOSAVE_QUIET_MS = 3000;
/* Wait before re-attempting a save that could not read the DSP's state because
 * the param mailbox was busy. Short enough to catch the next lull, long enough
 * that a continuously-busy tool is not queried every single tick. */
const AUTOSAVE_RETRY_MS = 1000;
/* After a set change, leave the freshly-written slot files alone while the
 * DSP settles. */
const AUTOSAVE_SUPPRESS_MS = 5000;
const DEFAULT_SLOTS = [
    { channel: 1, name: "" },
    { channel: 2, name: "" },
    { channel: 3, name: "" },
    { channel: 4, name: "" }
];

/* View constants */
const VIEWS = {
    /* (SLOTS root view DELETED in P5 — sound mode + chain_editor_view cover
     * it; the parking/fallback view is now TOOLS.) */
    CHAIN_EDIT: "chainedit",  // Horizontal chain component editor
    CHAIN_SETTINGS: "chainsettings", // Chain settings (volume, channels, knob mapping)
    PATCHES: "patches",       // Patch list for selected slot
    PATCH_DETAIL: "detail",   // Show synth/fx info for selected patch
    COMPONENT_PARAMS: "params", // Edit component params (Phase 3)
    PRESETS: "modpresets",      // Module preset list (synth-only) for selected slot
    PRESET_DETAIL: "modpresetdetail", // Load/Delete a selected module preset
    COMPONENT_SELECT: "compselect", // Select module for a component
    COMPONENT_EDIT: "compedit",  // Edit component (presets, params) via Shift+Click
    MASTER_FX: "masterfx",    // Master FX selection
    HIERARCHY_EDITOR: "hierarch", // Hierarchy-based parameter editor
    PARAM_PAGES: "parampages", // Knob-grid parameter view (Param View setting)
    CANVAS: "canvas",         // Full-screen canvas overlay/editor
    FILEPATH_BROWSER: "filepathbrowser", // Generic filepath picker for filepath params
    KNOB_EDITOR: "knobedit",  // Edit knob assignments for a slot
    KNOB_PARAM_PICKER: "knobpick", // Pick parameter for a knob assignment
    DYNAMIC_PARAM_PICKER: "dynamicpick", // Dedicated picker UI for module_picker/parameter_picker
    STORE_PICKER_RESULT: "storepickerresult",  // Store: success/error message
    OVERTAKE_MODULE: "overtakemodule", // Running an overtake module
    GLOBAL_SETTINGS: "globalsettings",  // Global settings menu (display, audio, etc.)
    TOOLS: "tools",                     // Tools menu (Stem Separation, Timestretch)
    TOOL_FILE_BROWSER: "toolfilebrowser",   // Browse directories/files for tool input
    TOOL_CONFIRM: "toolconfirm",            // Confirm file selection before processing
    TOOL_PROCESSING: "toolprocessing",      // Progress/status while tool runs
    TOOL_RESULT: "toolresult",               // Success/failure result
    TOOL_ENGINE_SELECT: "toolengineselect",  // Pick engine (e.g. 3-stem vs 4-stem)
    TOOL_STEM_REVIEW: "toolstemreview",       // Review produced stems before saving
    TOOL_SET_PICKER: "toolsetpicker",         // Browse sets for render tool
    LFO_EDIT: "lfoedit",                      // LFO sub-menu editor
    LFO_TARGET_COMPONENT: "lfotargetcomp",    // LFO target picker step 1: component
    LFO_TARGET_PARAM: "lfotargetparam",       // LFO target picker step 2: parameter
    FX_BUS_PICKER: "fxbuspicker",             // Pick Master FX / Send A / Send B
    SELECT_PHASE: "selectphase"               // Boot set-select gate (standalone sessions)
};

/* Overlay bookkeeping for the service stack's overlay services (the draw /
 * Back-routing machinery reads these; pushes/pops in host_open_service /
 * host_close_service_impl own the writes). */
let corunOverlayId = null;        /* active overlay service id, or null */
let corunOverlayRootView = -1;    /* the entry's top-level view (e.g. FX_BUS_PICKER);
                                   * Back at this view closes the overlay. */

/* ==== PRIMARY SURFACE + SERVICE STACK (begin) =========================== *
 *
 * The ownership inversion (P4a additive, unconditional since P4b). A module
 * may register itself as the session's PRIMARY SURFACE; host screens are
 * then reached only through a SERVICE STACK, and every hardware-ownership
 * claim (input routing, co-run split, LED ownership, sysex suppression,
 * vol/edit-CC/pad blocks) is DERIVED from the stack each tick and
 * diff-applied — never asserted at enter/exit sites, never re-asserted on
 * return. Ownership desync retires on this path because there is no
 * handoff to forget. The classic imperative path (shadow_corun_begin from
 * module JS, re-assertion sites) was deleted in P4b.
 *
 * The pure engine (derive/diff/apply) lives in shadow_ui_primary.mjs and is
 * unit-tested off-device (tests/host/test_primary_claims.sh). This section
 * is only the stateful rim: the stack, the effector table over the existing
 * host bindings, and the per-tick reconcile. */

let primarySurface = null;   /* {id, claims, onServiceReturn} or null */
let primaryStack = [];       /* [{id, opts, claims, kind}] bottom→top */
let primaryPrevClaims = { ...PRIMARY_NEUTRAL_CLAIMS };

/* Service registry — the generalization of CORUN_ENTRIES. `kind` decides the
 * non-claim bookkeeping a push/pop performs:
 *   session — a co-run session (chain editor / Move-native). The existing
 *             SHM-state poll primes and tears down the editor UI, exactly as
 *             it does when a tool calls shadow_corun_begin directly.
 *   overlay — an addressable host screen drawn over the surface (the
 *             CORUN_ENTRIES set). Needs the coRunView capture dance.
 * Claims are a function of the open opts so callers can pass masks/ids. */
const PRIMARY_SERVICES = {
    move_native: {
        kind: "session",
        claims: (o) => ({
            corun_target: 2, corun_id: (o && o.track) | 0,
            keep_mask: (o && o.keep_mask) | 0,
            led_keep_mask: (o && o.led_keep_mask) | 0,
            skip_led_clear: 1,
            suppress_sysex: 0,
        }),
    },
    chain_editor_view: { kind: "overlay", enter: function(o) { enterChainEdit((o && o.slot) | 0); } },
    master_fx:       { kind: "overlay", enter: function() { enterMasterFxSettings(); } },
    global_settings: { kind: "overlay", enter: function() { enterGlobalSettings(); } },
    fx_picker:       { kind: "overlay", enter: function() { enterFxBusPicker(); } },
    /* (knob_editor / lfo_editor direct-entry services DELETED in P7: the
     * primary module absorbed both editors natively — it reads/writes the
     * same knob_N_* / lfoN:* chain params directly. The host's own editors
     * remain reachable through chain_editor_view's Chain Settings rows.) */
};

function primaryStackTopIsOverlay() {
    if (primaryStack.length === 0) return false;
    return primaryStack[primaryStack.length - 1].kind === "overlay";
}

/* The effector table: each op maps onto the host binding that already owns
 * the SHM write-ordering for that transition. */
const PRIMARY_EFFECTORS = {
    overtake_mode: (o) => { if (typeof shadow_set_overtake_mode === "function") shadow_set_overtake_mode(o.mode); },
    corun_begin:   (o) => { if (typeof shadow_corun_begin === "function") shadow_corun_begin(o.target, o.id, o.keep_mask); },
    corun_end:     ()  => { if (typeof shadow_corun_end === "function") shadow_corun_end(); },
    corun_overlay: (o) => { if (typeof shadow_corun_overlay === "function") shadow_corun_overlay(o.active, o.keep_mask | 0); },
    led_keep:      (o) => { if (typeof shadow_corun_set_led_keep_mask === "function") shadow_corun_set_led_keep_mask(o.mask); },
    skip_led_clear:(o) => { if (typeof shadow_set_skip_led_clear === "function") shadow_set_skip_led_clear(o.on); },
    suppress_sysex:(o) => { if (typeof shadow_set_overtake_suppress_sysex === "function") shadow_set_overtake_suppress_sysex(o.on); },
    vol_block:     (o) => { if (typeof host_vol_block === "function") host_vol_block(o.on); },
    edit_cc_block: (o) => setPrimaryEditCcClaim(o.on),
    pad_block:     (o) => { if (typeof host_pad_block === "function") host_pad_block(o.on); },
    canvas_input:  (o) => { if (typeof host_canvas_input === "function") host_canvas_input(o.on); },
    passthrough:   (o) => {
        if (typeof shadow_set_param_timeout === "function") shadow_set_param_timeout(0, "passthrough", o.csv, 100);
        else if (typeof shadow_set_param === "function") shadow_set_param(0, "passthrough", o.csv);
    },
};

/* Recompute effective claims and apply the difference. Cheap when nothing
 * changed (both pure calls return early shapes); called every tick while a
 * primary is registered, and directly from push/pop for immediacy. */
function reconcilePrimaryClaims() {
    if (!primarySurface) return;
    /* Only reconcile while the primary actually owns the surface. Parked
     * (suspended) or exited, the host's classic machinery owns the claims;
     * re-asserting the module's set from here would fight it. Services keep
     * view at OVERTAKE_MODULE, so this gate holds throughout the stack. */
    if (view !== VIEWS.OVERTAKE_MODULE) return;
    const next = primaryDeriveClaims(primarySurface.claims, primaryStack);
    const ops = primaryComputeOps(primaryPrevClaims, next);
    if (ops.length === 0) return;
    primaryApplyOps(ops, PRIMARY_EFFECTORS);
    primaryPrevClaims = next;
}

/* Framework-initiated closes: the shim's Back handler may end a co-run
 * session on its own (SHM target drops to NONE while our top-of-stack still
 * claims it). Detect and unwind so the stack, the derived claims, and the
 * module's onServiceReturn stay truthful. Runs from tick after the SHM poll. */
function reconcilePrimaryFrameworkClose() {
    if (!primarySurface || primaryStack.length === 0) return;
    const top = primaryStack[primaryStack.length - 1];
    if (top.kind !== "session") return;
    const st = (typeof shadow_corun_state === "function") ? shadow_corun_state() : null;
    if (st && st.target !== 0) return;    /* session still live */
    /* Pop WITHOUT emitting corun_end (the framework already did); resync
     * prevClaims to reality first so the diff doesn't re-end a dead session. */
    primaryStack.pop();
    primaryPrevClaims = { ...primaryPrevClaims, corun_target: 0, corun_id: 0, keep_mask: 0, led_keep_mask: 0 };
    reconcilePrimaryClaims();
    notifyServiceReturn(top.id, null);
}

function notifyServiceReturn(id, result) {
    if (primarySurface && typeof primarySurface.onServiceReturn === "function") {
        try { primarySurface.onServiceReturn(id, result); }
        catch (e) { debugLog("onServiceReturn(" + id + ") threw: " + e); }
    }
}

/* ---- module-facing API (plain globals; tool + shadow_ui share one context) */

/* Register the session's primary surface. Returns true when the
 * registration took (false only on a malformed call — there is no fallback
 * path). `surface` = {id, claims, onServiceReturn}. init/tick/onMidi/draw
 * stay with the existing module-callback machinery — the inversion is of
 * OWNERSHIP, not the dispatcher. */
globalThis.host_register_primary = function(surface) {
    if (!surface) return false;
    primarySurface = {
        id: String(surface.id || overtakeModuleId || "primary"),
        claims: surface.claims || {},
        onServiceReturn: surface.onServiceReturn || null,
    };
    primaryStack = [];
    /* A warm relaunch (Shift+Back + relaunch in the same boot) can leave a
     * stale co-run target in shadow_control — the derive/diff below starts
     * from a neutral snapshot with corun_target 0 on both sides, so it would
     * never emit the end. Neutralize it here, the one registration point. */
    const stale = (typeof shadow_corun_state === "function") ? shadow_corun_state() : null;
    if (stale && stale.target !== 0 && typeof shadow_corun_end === "function") {
        debugLog("host_register_primary: clearing stale co-run target " + stale.target);
        shadow_corun_end();
    }
    /* First reconcile re-derives everything from the declaration — including
     * whatever the load path already asserted imperatively. The ops are
     * idempotent SHM writes, so re-application is self-healing, not a
     * glitch. */
    reconcilePrimaryClaims();
    debugLog("host_register_primary: " + primarySurface.id + " (stack live)");
    return true;
};

/* Push a service. Returns true if the id is known and the push happened. */
globalThis.host_open_service = function(id, opts) {
    if (!primarySurface) return false;
    const entry = PRIMARY_SERVICES[id];
    if (!entry) return false;
    const claims = (typeof entry.claims === "function") ? entry.claims(opts) : {};
    if (entry.kind === "overlay") {
        /* Overlay claims: OLED to shadow_ui over the surface, with the
         * caller's keep mask. Uniform for every overlay service. */
        claims.overlay = 1;
        claims.overlay_keep_mask = (opts && opts.keep_mask) | 0;
    }
    primaryStack.push({ id: id, opts: opts || null, claims: claims, kind: entry.kind });
    reconcilePrimaryClaims();
    if (entry.kind === "overlay") {
        /* View-capture dance: keep the outer view at OVERTAKE_MODULE (so the
         * dispatcher keeps delegating pads/steps/transport + LEDs to the
         * tool) and let the entry's view change land in coRunView, which the
         * co-run draw path renders. The reconcile above owns the SHM writes. */
        corunOverlayId = id;
        coRunView = VIEWS.OVERTAKE_MODULE;
        runCoRunChainEdit(function() { if (entry.enter) entry.enter(opts); });
        corunOverlayRootView = coRunView;
    }
    needsRedraw = true;
    return true;
};

/* Change the TOP service's opts while it stays open — a session's input split
 * moving mid-session (a tool taking the screen back for a moment, or one more
 * control). Fails closed: only the service that is on top, named by id. The
 * reconcile re-begins the same session with the new masks; nothing is torn
 * down and onServiceReturn does not fire. */
globalThis.host_update_service = function(id, opts) {
    if (!primarySurface || primaryStack.length === 0) return false;
    const top = primaryStack[primaryStack.length - 1];
    if (top.id !== id || top.kind !== "session") return false;
    const entry = PRIMARY_SERVICES[id];
    top.opts = opts || null;
    top.claims = (typeof entry.claims === "function") ? entry.claims(opts) : {};
    reconcilePrimaryClaims();
    needsRedraw = true;
    return true;
};

function host_close_service_impl(result) {
    if (primaryStack.length === 0) return false;
    const top = primaryStack.pop();
    if (top.kind === "overlay") {
        corunOverlayId = null;
        corunOverlayRootView = -1;
        coRunView = VIEWS.OVERTAKE_MODULE;
    }
    reconcilePrimaryClaims();
    notifyServiceReturn(top.id, result);
    needsRedraw = true;
    return true;
}

globalThis.host_close_service = function(result) {
    return host_close_service_impl(result === undefined ? null : result);
};

/* ==== CHAIN PATCH API (P5 absorb) =======================================
 * Thin wrappers over the host's own whole-chain patch machinery so a module
 * UI can offer Save / Save As / Delete / browse without duplicating the
 * serializer (buildSlotPatchJson) or the index ordering the DSP's
 * save/update/delete verbs consume. Index space everywhere below: position
 * in the case-insensitive name-sorted list of patches/ files — exactly what
 * shadow_request_patch / update_patch / delete_patch expect. The
 * "[New Slot Preset]" pseudo-row of the host browser is NOT part of this
 * API; pass index -1 to host_patch_load to clear the slot. */

globalThis.host_patch_list = function() {
    loadPatchList();
    return patches.slice(1).map(function(p) { return p.name; });
};

/* Validate a caller-supplied slot index, returning -1 when out of range.
 * These are public host bindings, so the index comes from module code. The
 * old guard was `slot & 3`, which ALIASES rather than rejects: a module
 * asking for slot 4 silently addressed slot 0 — and for host_patch_save that
 * means overwriting another slot's patch. Refusing is the only safe answer,
 * and the mask was only ever correct while the count was a power of two
 * equal to 4. */
function validPatchSlot(slot) {
    const s = slot | 0;
    return (s >= 0 && s < SHADOW_UI_SLOTS) ? s : -1;
}

/* The slot's current patch name, "" when untitled. */
globalThis.host_patch_current = function(slot) {
    const s = slots[validPatchSlot(slot)];
    const n = s && s.name;
    return (n && n !== "Untitled") ? String(n) : "";
};

/* What patch `index` loads where, without loading it: component -> module id
 * (`synth`, `midi_fx1`.., `fx1`..`fx4`), an empty position absent. The FX
 * positions follow the loader's rule (chain_patch.c): the saved `slot`, else
 * the next one. Null when there is no such patch or its file cannot be read,
 * so a caller never takes "could not tell" for "loads nothing". */
globalThis.host_patch_modules = function(index) {
    loadPatchList();
    const entry = (index | 0) < 0 ? null : patches[(index | 0) + 1];
    if (!entry || !entry.file) return null;
    let p = null;
    try { p = JSON.parse(std.loadFile(PATCH_DIR + "/" + entry.file) || ""); } catch (e) { return null; }
    if (!p || typeof p !== "object") return null;
    if (p.chain && typeof p.chain === "object") p = p.chain;    /* the saved file's shape */
    const out = {};
    if (p.synth && p.synth.module) out.synth = String(p.synth.module);
    if (Array.isArray(p.midi_fx))
        p.midi_fx.forEach(function(f, i) { if (f && f.type) out["midi_fx" + (i + 1)] = String(f.type); });
    let n = 0;
    if (Array.isArray(p.audio_fx)) for (const f of p.audio_fx) {
        if (!f || !f.type) continue;
        const at = (Number.isInteger(f.slot) && f.slot >= 0 && f.slot < 4 && !out["fx" + (f.slot + 1)]) ? f.slot : n;
        if (at < 4) out["fx" + (at + 1)] = String(f.type);
        n++;
    }
    return out;
};

/* Load patch `index` into `slot`; -1 clears the slot. Carries the same
 * bookkeeping as the host browser's apply: slot name registry, knob-mapping
 * refresh, knob-context invalidation. */
globalThis.host_patch_load = function(slot, index) {
    slot = validPatchSlot(slot);
    if (slot < 0) return false;
    loadPatchList();
    const clearing = (index | 0) < 0;
    const entry = clearing ? null : patches[(index | 0) + 1];
    if (!clearing && !entry) return false;
    if (slots[slot]) {
        slots[slot].name = clearing ? "Untitled" : entry.name;
        saveSlotsToConfig(slots);
    }
    if (typeof shadow_request_patch === "function") {
        try { shadow_request_patch(slot, clearing ? PATCH_INDEX_NONE : (index | 0)); }
        catch (e) { return false; }
    }
    fetchKnobMappings(slot);
    invalidateKnobContextCache();
    return true;
};

/* Save the slot's live chain as a patch. overwriteIndex >= 0 replaces that
 * patch's file (update_patch); otherwise a new file is written (save_patch).
 * Returns false when the chain state cannot be read — nothing is written,
 * matching the host save flow's refusal to blank a patch on a bad read. */
globalThis.host_patch_save = function(slot, name, overwriteIndex) {
    slot = validPatchSlot(slot);
    if (slot < 0) return false;
    name = String(name || "").trim();
    if (!name) return false;
    const json = buildSlotPatchJson(slot, name);
    if (!json) return false;
    const oi = (overwriteIndex === undefined || overwriteIndex === null) ? -1 : (overwriteIndex | 0);
    if (oi >= 0) setSlotParam(slot, "update_patch", oi + ":" + json);
    else setSlotParam(slot, "save_patch", json);
    if (slots[slot]) {
        slots[slot].name = name;
        saveSlotsToConfig(slots);
    }
    return true;
};

/* Delete patch `index`. If the slot currently carries that patch, its name
 * reverts to Untitled but the live chain keeps playing — deletion removes
 * the FILE, not the sound. (Deliberately gentler than the host browser's
 * Delete, which also cleared the slot; a browser gesture should not be able
 * to silence the set.) */
globalThis.host_patch_delete = function(slot, index) {
    slot = validPatchSlot(slot);
    if (slot < 0) return false;
    loadPatchList();
    const entry = patches[(index | 0) + 1];
    if (!entry) return false;
    setSlotParam(slot, "delete_patch", String(index | 0));
    if (slots[slot] && slots[slot].name === entry.name) {
        slots[slot].name = "Untitled";
        saveSlotsToConfig(slots);
    }
    return true;
};

/* ==== PRIMARY SURFACE + SERVICE STACK (P4a, end) ======================== */


/* Special action key for swap module option */
const SWAP_MODULE_ACTION = "__swap_module__";

/* "Module Level" — the sound generator's own level, injected at the root of its
 * menu. It is NOT the slot's Volume: that one lives in slot settings and is the
 * output BUS fader, applied after the slot's FX, so it also scales a Move track
 * routed into the slot. This scales the generator alone, before anything is
 * summed in, which is the only point where the two can be balanced.
 *
 * The row carries its metadata inline and its key is already slot-namespaced —
 * the same shape as CHAIN_SETTINGS_ITEMS. That is what keeps this cheap:
 * getParamMetadata finds it by key in hierEditorAllParams, buildHierarchyParamKey
 * passes `slot:` keys through unprefixed, and from there every generic path
 * (render, announce, click-to-edit, jog-adjust) treats it as an ordinary
 * editable float with no special-casing. Step matches the slot Volume row so the
 * two faders move at the same rate. */
const MODULE_LEVEL_KEY = "slot:synth_volume";
const MODULE_LEVEL_PARAM = {
    key: MODULE_LEVEL_KEY,
    label: "Module Level",   /* announce path reads .label */
    name: "Module Level",    /* render path reads meta.name */
    /* 0..2, NOT the slot Volume row's 0..4. The gain is applied at the mix point
     * and clamps to int16 there, so boost above unity clips before the bus fader
     * can do anything about it — past ~200% the range mostly sells a footgun.
     * Some boost has to stay: attenuating is the only way to favour a routed
     * Move track, and raising the synth is the only way to favour the synth.
     * Halving the range also doubles the resolution around unity, which is where
     * balancing actually happens. The host's own clamp stays at 4 — it is the
     * wire bound, and narrowing it would reinterpret already-saved states. */
    type: "float", min: 0, max: 2, step: 0.02,
    /* Shown as a percentage, like the slot's own Volume row — that is the value
     * this one is meant to be compared against. `display_format` rather than
     * `unit: "%"`: the unit path only scales by 100 when max <= 1, and this
     * range is 0..2, so unity would have read as "1%". */
    display_format: ".0%"
};

/* Sound generators only. The gain scales the synth alone, so the row would be a
 * lie on an FX block, and giving every component its own gain is a much larger
 * change. Master FX has no slot generator at all. */
function moduleLevelRows() {
    if (hierEditorIsMasterFx || hierEditorComponent !== "synth") return [];
    /* A fresh copy per level load: this object is also what getParamMetadata
     * hands back as the row's metadata, and meta objects are passed around
     * freely enough that a shared singleton could be mutated for good. */
    return [{ ...MODULE_LEVEL_PARAM }];
}

/* Chain component types for horizontal editor */
const CHAIN_COMPONENTS = [
    { key: "midiFx", label: "MIDI FX", position: 0 },
    { key: "synth", label: "Synth", position: 1 },
    { key: "fx1", label: "FX 1", position: 2 },
    { key: "fx2", label: "FX 2", position: 3 },
    { key: "fx3", label: "FX 3", position: 4 },
    { key: "fx4", label: "FX 4", position: 5 },
    { key: "settings", label: "Settings", position: 6 }
];

/* Module abbreviations cache - populated from module.json "abbrev" field */
const moduleAbbrevCache = {
    /* Built-in fallbacks for special cases */
    "settings": "*",
    "empty": "--"
};

/* In-memory chain configuration (for future save/load) */
function createEmptyChainConfig() {
    return {
        midiFx: null,
        synth: null,
        fx1: null,
        fx2: null,
        fx3: null,
        fx4: null
    };
}

/* Master FX options - populated by scanning modules directory */
let MASTER_FX_OPTIONS = [{ id: "", name: "None" }];

let slots = [];
let patches = [];
let selectedSlot = 0;
let selectedPatch = 0;
/* selectedDetailItem moved to shadow_ui_patches.mjs */
let view = VIEWS.TOOLS;   /* parked; the SLOTS root view died in P5 */
let needsRedraw = true;
let refreshCounter = 0;
let autosaveSuppressUntil = 0;  /* Date.now() ms; suppress autosave after set change */
/* Dirty-driven autosave (see tick()). Pending slot/bus bitmasks + a
 * quiet-period countdown, so a knob sweep coalesces into ONE save instead of
 * hundreds. */
let autosaveDirtySlots = 0;   /* CHAIN (slot_N.json), per slot */
let autosaveDirtyConfig = 0;  /* SLOT SETTINGS (shadow_chain_config.json, one file) */
let autosaveDirtyBuses = 0;
/* Units that FAILED in the current pass, skipped until everything else pending
 * has had its turn — so one slot whose save cannot land (a busy mailbox, a
 * slot the shim reports empty while its file is preserved) never starves the
 * config and bus saves queued behind it. Cleared when a pass runs dry. */
let autosaveDeferredSlots = 0;
let autosaveConfigDeferred = false;
let autosaveNotBefore = 0;  /* Date.now() ms: the quiet period / retry back-off */
let autosaveDirtySince = 0; /* Date.now() ms the oldest unsaved edit landed; 0 = clean */
/* A module may HOLD the mid-session autosave (host_autosave_hold) — a
 * sequencer while its transport runs, for instance, so a save never lands
 * on the SPI thread mid-performance. Honoured absolutely while set: the
 * module owns the trade, and the transition flushes (set change, suspend,
 * exit) still walk everything. Cleared when the module unloads. */
let autosaveHold = false;
/* Mirrors the bus bit layout in shadow_ui.c (shadow_mark_fx_bus_dirty). The FX
 * buses all live at slot 0 and differ only by key namespace, so they need their
 * own mask rather than riding the slot one. */
const FXBUS_DIRTY_MASTER = 1 << 0;
const FXBUS_DIRTY_SEND_A = 1 << 1;
const FXBUS_DIRTY_SEND_B = 1 << 2;
const FXBUS_DIRTY_MOVE_SHIFT = 8;
let slotDirtyCache = [false, false, false, false];
/* Module signature ("synth|midiFx|fx1|fx2") from the last successful autosave.
 * Used to relax the "empty state → bail" guard when the user swaps to a module
 * that lacks state get/set — a module change makes the prior file stale anyway. */
let lastSavedSlotSignature = ["", "", "", ""];
/* Set when the user explicitly empties every component in a slot via the
 * picker. Lets autosave bypass the "shim reports empty but slot has a
 * preset name" guard (which protects against transient boot-load failures)
 * for genuine user removals. Reset when the user picks any module, when a
 * set is loaded, or after the empty marker has been written. */
let slotUserCleared = [false, false, false, false];
/* Whether THIS SET has been seen with a module in the slot, this session. The
 * empty-slot guard below protects a slot whose patch failed to load at boot —
 * such a slot is never seen loaded. One that WAS seen loaded and now reads
 * empty was emptied on purpose, whoever did it: the host's picker sets
 * slotUserCleared, but a module UI that clears a slot through the param API
 * (dAVEBOx's Instrument None / Remove) never reaches that picker, and its
 * removals were silently kept on disk. Not counted inside the quiet window
 * after a set change, when the outgoing set's modules can still answer. */
let slotSeenLoaded = new Array(SHADOW_UI_SLOTS).fill(false);
function noteSlotSeen(slotIndex, signature) {
    if (signature && signature.replace(/\|/g, "") !== "" && Date.now() >= autosaveSuppressUntil)
        slotSeenLoaded[slotIndex] = true;
}

/* Splash screen state */
let splashActive = true;
let splashTick = 0;

/* Launcher-provided boot splash (standalone sessions). A standalone install
 * may stage two files under HOST_STATE_ROOT so the whole session reads as
 * ITS product rather than Schwung's:
 *   splash.hex          128x64 1-bpp bitmap, 2048 hex chars (MSB-first,
 *                       row-major, 16 bytes/row)
 *   splash_caption.txt  one line drawn in a band at the bottom (e.g. the
 *                       Schwung base version, so provenance stays visible)
 * Honoured ONLY when a standalone session-boot signal is also present
 * (boot_tool.json) — a stray splash.hex on an ordinary install can never
 * rebrand stock Schwung's splash. */
let customSplash = undefined;   /* undefined = not probed; null = none */
let customSplashArt = null;     /* the rotating artwork shown BEFORE the text */

/* 128x64 1-bpp, 2048 hex chars, MSB-first. Returns null on anything unusable —
 * a short read, a truncated file, a stray byte — so a bad asset degrades to the
 * built-in splash instead of drawing garbage. */
function splashBitsFrom(path) {
    const hex = (host_read_file(path) || "").trim();
    if (hex.length < 2048) return null;
    const bits = new Uint8Array(1024);
    for (let i = 0; i < 1024; i++) {
        const b = parseInt(hex.substr(i * 2, 2), 16);
        if (isNaN(b)) return null;
        bits[i] = b;
    }
    return bits;
}
let customSplashCaption = "";
function ensureCustomSplash() {
    if (customSplash !== undefined) return;
    customSplash = null;
    try {
        if (typeof host_file_exists !== "function") return;
        const sessionBoot = host_file_exists(HOST_STATE_ROOT + "/boot_tool.json");
        if (!sessionBoot) return;
        /* splash2.hex is the TEXT screen — wordmark over "Schwung base: x.y.z",
         * pre-rendered at build time in the module's own fonts (the host half
         * has only its single 6px `print`, and porting two glyph tables across
         * the seam would be a second copy to keep in step forever). It replaces
         * the artwork here on purpose: the INSTANT splash painted into the
         * stock display is the artwork, and it rotates, so showing the same
         * picture again for another 3 s said nothing (Josh, 2026-08-24).
         * Falls back to splash.hex + caption when splash2 is absent, which is
         * what an older payload on the device looks like. */
        let file = "/splash2.hex", captioned = false;
        if (!host_file_exists(HOST_STATE_ROOT + file)) {
            file = "/splash.hex"; captioned = true;
            if (!host_file_exists(HOST_STATE_ROOT + file)) return;
        }
        const bits = splashBitsFrom(HOST_STATE_ROOT + file);
        if (!bits) return;
        customSplash = bits;

        /* ⭑ THE ARTWORK, restored to OUR splash 2026-08-30.
         *
         * The rotating splash-N.hex artwork used to be the INSTANT frame,
         * painted into the STOCK display by quiesce-stock.sh the moment the
         * tool was picked — which is why the text screen above deliberately
         * replaced it rather than repeating it.
         *
         * That only ever worked while stock's stack was ALIVE to composite the
         * frame. Stock v1.0.0 pre-kills it before we run, so there is nothing
         * left to draw with and the artwork simply stopped appearing (Josh:
         * "everything else on the load path works great except the davebox
         * splash is missing"). /dev/shm/schwung-display does not even exist by
         * then — our own sweep wipes the namespace.
         *
         * So the sequence is rebuilt HERE, where it depends on nothing outside
         * this host: artwork first, then the text screen, exactly the two
         * stages that were there before. Rotation still happens per launch.
         *
         * Probed by name rather than listed: this file has no readdir binding,
         * and a fixed small pool costs ten host_file_exists calls once.
         *
         * ⭑ STAGE-1 HANDOFF (2026-08-31; the pick went away 2026-09-15). On
         * the branch where the stock stack is ALIVE at entry, quiesce-
         * stock.sh used to paint artwork into the stock display the instant
         * the tool was picked — and this stage then rolled its OWN face on
         * top, so the user watched the artwork CHANGE mid-launch (Josh: "a
         * DIFFERENT splash shows"). quiesce left a timestamped marker naming
         * what it painted; a fresh one meant the artwork had already been on
         * screen for the whole entry gap, so this stage was SKIPPED and the
         * boot splash was the text screen alone — repeating the same picture
         * "said nothing" (Josh, 2026-08-24).
         *
         * 2026-09-15 (Josh: "get rid of the 'daves' splash on launch (b/c it
         * flickers for just a split second before 'move terminated' shows)"):
         * quiesce-stock.sh no longer paints ANY artwork into stock's display
         * — stock's own graceful Move exit repaints "Move terminated" over it
         * within a frame or two, so the Dave was a flicker, not a hold. It
         * still writes this marker, now carrying a "skip" pick instead of a
         * real splash-N.hex path: its mere presence (and freshness) says
         * "this was a cold Tools-menu/boot entry — show the text screen,
         * deal NOTHING", per the standing rule (a Dave is
         * dealt on PROJECT LOAD, never on a tools-menu launch). Since
         * quiesce-stock.sh runs ONLY on that cold-entry path (never during an
         * in-session project-load relaunch — see standalone/scripts/
         * launch.sh's "relaunch requested" branch, which restarts Move
         * directly and never calls back into quiesce-stock.sh), the marker's
         * mere existence already distinguishes the two cases: a relaunch
         * finds no marker here, falls through below, and deals its own Dave
         * exactly as before.
         * Consumed by overwriting empty (no delete binding here); a marker
         * older than 120 s is a crashed launch's leftover and is ignored. */
        let stage1Done = false;
        const handoff = HOST_STATE_ROOT + "/splash-stage1.txt";
        if (host_file_exists(handoff)) {
            const parts = (host_read_file(handoff) || "").trim().split(" ");
            const ts = parseInt(parts[0], 10);
            if (!isNaN(ts) && Math.abs(Date.now() / 1000 - ts) < 120) {
                stage1Done = true;
                debugLog("splash: stage-1 " +
                         (parts[1] === "skip"
                             ? "declined (tools-menu launch — no Dave)"
                             : "artwork already shown (" + (parts[1] || "?") + ")") +
                         " — text screen only");
            }
            host_write_file(handoff, "");   /* consume, one launch only */
        }
        /* The pool comes from splash-pool.tsv (index, dave_num, weight, name
         * per row — emitted by make-splashes.mjs), and the pick is WEIGHTED:
         * the Dave Box pack-opening (Josh, 2026-08-31) — totally random with
         * repeats, rare Daves marginally rarer. The dealt Dave's PERMANENT
         * number is recorded into daves-seen.txt, the device-global collection
         * the module's Dave Box album reads. Same law as pick-splash.py on the
         * quiesce branch — only one of the two ever deals per launch
         * (stage1Done gates this one).
         *
         * ⚠ The old scan here was `for i < 10`, a literal from the 10-frame
         * era — with a 31-frame pool it silently dealt only the first ten.
         * The tsv is the pool's own statement of its size; the fallback scans
         * until the first missing file instead of to a constant. */
        const pool = [];
        const poolTsv = host_file_exists(HOST_STATE_ROOT + "/splash-pool.tsv")
            ? (host_read_file(HOST_STATE_ROOT + "/splash-pool.tsv") || "") : "";
        if (poolTsv) {
            const lines = poolTsv.split("\n");
            for (let i = 0; i < lines.length; i++) {
                const f = lines[i].split("\t");
                if (f.length < 3) continue;
                const path = "/splash-" + f[0] + ".hex";
                const w = parseFloat(f[2]);
                if (isFinite(w) && w > 0 && host_file_exists(HOST_STATE_ROOT + path))
                    pool.push({ path: path, num: f[1], w: w });
            }
        } else {
            for (let i = 0; host_file_exists(HOST_STATE_ROOT + "/splash-" + i + ".hex"); i++)
                pool.push({ path: "/splash-" + i + ".hex", num: null, w: 1 });
        }
        if (!stage1Done && pool.length) {
            let total = 0;
            for (let i = 0; i < pool.length; i++) total += pool[i].w;
            let r = Math.random() * total;
            let pick = pool[pool.length - 1];
            for (let i = 0; i < pool.length; i++) {
                r -= pool[i].w;
                if (r < 0) { pick = pool[i]; break; }
            }
            customSplashArt = splashBitsFrom(HOST_STATE_ROOT + pick.path);
            if (customSplashArt && pick.num !== null) {
                /* Record the deal. Dedup on write; a failure never blocks the
                 * splash — worst case the album misses one until the next deal
                 * of the same Dave. */
                try {
                    const seenPath = HOST_STATE_ROOT + "/daves-seen.txt";
                    const seen = host_file_exists(seenPath)
                        ? (host_read_file(seenPath) || "") : "";
                    if (seen.split("\n").indexOf(pick.num) < 0)
                        host_write_file(seenPath, seen + pick.num + "\n");
                } catch (e) { /* collection is best-effort */ }
            }
            debugLog("splash: artwork " + pick.path + " (" + pool.length + " in pool)" +
                     (customSplashArt ? "" : " — UNREADABLE, text screen only"));
        } else {
            debugLog("splash: no splash-N.hex artwork found — text screen only");
        }
        /* The text screen already CONTAINS the version, so a caption band over
         * it would print it twice, in a different font, on top of itself. */
        customSplashCaption = captioned
            ? ((host_read_file(HOST_STATE_ROOT + "/splash_caption.txt") || "")
                .split("\n")[0] || "").trim()
            : "";
    } catch (e) { customSplash = null; }
}

/* Draw the launcher splash: run-length fill_rect blit (same approach as the
 * hosted module's own splash renderer — far fewer host calls than per-pixel
 * set_pixel) + the caption in a cleared band along the bottom. */
function drawCustomSplash(bitsOverride, captionOverride) {
    clear_screen();
    const bits = bitsOverride || customSplash;
    for (let y = 0; y < 64; y++) {
        let runStart = -1;
        const rowOff = y * 16;
        for (let x = 0; x < 128; x++) {
            const bit = (bits[rowOff + (x >> 3)] >> (7 - (x & 7))) & 1;
            if (bit) {
                if (runStart < 0) runStart = x;
            } else if (runStart >= 0) {
                fill_rect(runStart, y, x - runStart, 1, 1);
                runStart = -1;
            }
        }
        if (runStart >= 0) fill_rect(runStart, y, 128 - runStart, 1, 1);
    }
    const caption = captionOverride === undefined ? customSplashCaption : captionOverride;
    if (caption) {
        fill_rect(0, 55, 128, 9, 0);
        const t = truncateText(caption, 21);
        print(Math.max(0, Math.floor((128 - t.length * 6) / 2)), 56, t, 1);
    }
}

/* ============================================================================
 * Boot set-select gate (standalone sessions)
 *
 * The shim holds the session at Move's NATIVE set picker while
 * shadow_control->select_phase is armed (a standalone launcher's marker file;
 * see schwung_shim.c "Boot set-select gate"). Move owns the pads and set
 * management (copy, delete, load) exactly as stock; this side owns the OLED
 * with a select screen, names the tapped set, and — when the shim reports a
 * launch trigger — runs the launcher's optional post-selection hook and opens
 * the staged boot tool.
 *
 * Launcher-provided files, all under HOST_STATE_ROOT, all optional except the
 * marker:
 *   select_phase              marker; armed by the launcher, cleared here
 *   scripts/select-list.sh    refresh names: writes select_list.json
 *                             {"title": "...", "current": N,
 *                              "names": {"0": "...", ...}} (index = the set's
 *                             the project's own picker pad, which is no longer
 *                             Move's ordering index — see project_pad.py)
 *   scripts/select-hook.sh    post-selection hook, argv[1] = chosen index or
 *                             "current". Writes select_hook_result.json
 *                             {"status": "open"|"relaunch"}. "relaunch" means
 *                             the hook is restarting Move itself (e.g. after
 *                             rewriting the chosen set) and the session's
 *                             next iteration direct-boots the tool.
 * ============================================================================ */
const SELECT_LIST_SH    = HOST_STATE_ROOT + "/scripts/select-list.sh";
const SELECT_LIST_JSON  = HOST_STATE_ROOT + "/select_list.json";
const SELECT_HOOK_SH    = HOST_STATE_ROOT + "/scripts/select-hook.sh";
const SELECT_HOOK_JSON  = HOST_STATE_ROOT + "/select_hook_result.json";
const SELECT_HOOK_TIMEOUT_TICKS = 240;  /* ~8s @30fps — hook may dbus-save + patch */

let selectPhase = {
    active: false,
    title: "Choose a set",
    names: {},          /* index (string) -> set name */
    current: -1,        /* currentSongIndex at last list refresh */
    lastPad: -1,        /* last tapped pad index (== song index) */
    listPending: false, /* select-list.sh spawned, json not parsed yet */
    launching: false,   /* trigger consumed, hook running / tool opening */
    hookWaitTicks: 0,
    statusLine: "",     /* "preparing" feedback while launching */
    headless: false,    /* a tool's own switch: its loading frame stays up */
    /* Set-switch ordering (mid-session): when the selection targets a set
     * OTHER than the one loaded at phase entry, the resume must wait for the
     * host's SET_CHANGED reload (which also rewrites active_set.txt) —
     * otherwise the tool resumes against the OLD set view and keeps its
     * suspended data. setChangeSeen is raised by the SET_CHANGED handler. */
    awaitSetChange: false,
    setChangeSeen: false,
    setChangeSeenIndex: -1,  /* the set index that reload CONFIRMED open, else -1 */
    setWaitTicks: 0,
    setWaitHardTicks: 0
};

const SPLASH_BALL_Y = 26;
const SPLASH_RAISED_Y = 17;
const SPLASH_NUM_BALLS = 5;
const SPLASH_GROUP_X = [45, 56, 67, 78, 89];
const SPLASH_LEFT_RAISED  = { x: 40, y: 17 };
const SPLASH_RIGHT_RAISED = { x: 95, y: 17 };
const SPLASH_IMPACT_LINE_LEN = 1;
const SPLASH_IMPACT_GAP = 2;
const SPLASH_IMPACT_FLASH_TICKS = 20;
const SPLASH_PRE_HOLD_TICKS = 55;  /* ~1.25s — logo visible while Move boots */
const SPLASH_TENSION_TICKS = 10;
const SPLASH_RELEASE_TICKS = 5;
const SPLASH_HOLD_TICKS = 79;  /* ~1.8s hold after hit */
const SPLASH_TOTAL_TICKS = SPLASH_PRE_HOLD_TICKS + SPLASH_TENSION_TICKS +
    SPLASH_RELEASE_TICKS + SPLASH_HOLD_TICKS;

/* How long the rotating artwork holds before the text screen takes over. It
 * used to be shown by quiesce-stock.sh from the instant the tool was picked,
 * so it had the whole teardown to itself; here it shares the boot splash, and
 * roughly the first third reads the same way without delaying the session. */
/* ⚠ MILLISECONDS, not ticks (2026-09-05). This was SPLASH_TOTAL_TICKS / 3 —
 * "roughly the first third" — which was ~1.3 s and, being tick-counted, moved
 * with the tick rate. On the launch branch where stock PRE-KILLS the stack
 * (every launch since the v1.2.0 stock tree) quiesce never paints the artwork
 * for the whole teardown, so this stage is the ONLY time the Dave is on
 * screen — and Josh saw it as "the dave splash lingered longer before, now it's
 * short". The hold is a deadline on the wall clock; SPLASH_TOTAL_TICKS still
 * paces the animation underneath, and the splash cannot END before the art
 * deadline has passed. A button press still skips it. */
const SPLASH_ART_MS = 1500;
let splashArtUntilMs = 0;      /* Date.now() deadline; 0 = not yet armed */
/* The session boot's LED blank. On the pre-kill launch branch nothing has
 * blanked the pads since stock died: they hold the lit stock menu until the
 * overtake init's own clearLedBatch, seconds later, behind the splash (Josh,
 * 2026-09-05: "LEDs used to go unlit immediately when davebox was launched
 * from stock; they linger for a while now"). So the splash phase clears them
 * FIRST, in the same batches, gated on customSplash — i.e. on boot_tool.json,
 * a SESSION boot. A plain stock boot never enters this: Move owns those LEDs
 * and a blank there would wipe its menu. */
let bootLedsCleared = false;

const SPLASH_CIRCLE_PATH = "/data/UserData/schwung/host/logo-circle.png";
const SPLASH_LOGO_PATH = "/data/UserData/schwung/host/logo-text.png";

function splashEaseInHard(t) { return t * t * t * t * t; }
function splashEaseOutHard(t) { return 1 - Math.pow(1 - t, 4); }

function splashArcPos(raised, restX, restY, progress) {
    const x = raised.x + (restX - raised.x) * progress;
    const angle = progress * Math.PI / 2;
    const y = raised.y + (restY - raised.y) * Math.sin(angle);
    return { x: Math.round(x), y: Math.round(y) };
}

function drawSplashScreen() {
    clear_screen();

    let leftProgress = 0;
    let rightProgress = 0;
    const t = splashTick;

    const preHoldEnd = SPLASH_PRE_HOLD_TICKS;
    const tensionEnd = preHoldEnd + SPLASH_TENSION_TICKS;
    const releaseEnd = tensionEnd + SPLASH_RELEASE_TICKS;

    if (t < preHoldEnd) {
        leftProgress = 0;
    } else if (t < tensionEnd) {
        const p = (t - preHoldEnd) / SPLASH_TENSION_TICKS;
        leftProgress = splashEaseInHard(p);
    } else if (t < tensionEnd + 1) {
        leftProgress = 1;
        rightProgress = 0;
    } else if (t < releaseEnd) {
        const p = (t - tensionEnd) / SPLASH_RELEASE_TICKS;
        leftProgress = 1;
        rightProgress = splashEaseOutHard(p);
    } else {
        leftProgress = 1;
        rightProgress = 1;
    }

    for (let i = 0; i < SPLASH_NUM_BALLS; i++) {
        let x = SPLASH_GROUP_X[i];
        let y = SPLASH_BALL_Y;
        if (i === 0) {
            const pos = splashArcPos(SPLASH_LEFT_RAISED, SPLASH_GROUP_X[0], SPLASH_BALL_Y, leftProgress);
            x = pos.x; y = pos.y;
        } else if (i === SPLASH_NUM_BALLS - 1) {
            const pos = splashArcPos(SPLASH_RIGHT_RAISED, SPLASH_GROUP_X[4], SPLASH_BALL_Y, 1 - rightProgress);
            x = pos.x; y = pos.y;
        }
        draw_image(SPLASH_CIRCLE_PATH, x - 4, y - 4, 128, 0);
    }

    /* Impact flash lines on ball 4 */
    const impactStart = tensionEnd;
    const ticksSinceImpact = t - impactStart;
    if (ticksSinceImpact >= 0 && ticksSinceImpact < SPLASH_IMPACT_FLASH_TICKS) {
        const rx = SPLASH_GROUP_X[3] + 4 + SPLASH_IMPACT_GAP;
        const ry = SPLASH_BALL_Y;
        const d45 = Math.round(SPLASH_IMPACT_LINE_LEN * 0.707);
        draw_line(rx, ry, rx + SPLASH_IMPACT_LINE_LEN, ry, 1);
        draw_line(rx, ry - 5, rx + d45, ry - 5 - d45, 1);
        draw_line(rx, ry + 5, rx + d45, ry + 5 + d45, 1);
    }

    draw_image(SPLASH_LOGO_PATH, 9, 37, 128, 0);

    const ver = "v" + getHostVersion();
    const verW = text_width(ver);
    print(Math.round((128 - verW) / 2), 56, ver, 1);
}

/* Overlay state (sampler/skipback from shim via SHM) */
let lastOverlaySeq = 0;
let overlayState = null;

/* FX display_name cache for change-based announcements (e.g. key detection) */
let fxDisplayNameCache = {};  /* key: "slot:component" -> last display_name string */

/* Helper to change view and announce it */
function setView(newView, customLabel) {
    if (view === newView) return;  /* No change */
    view = newView;
    needsRedraw = true;

    /* Note: View announcements now happen in enter*() functions with full context */
}
let redrawCounter = 0;
const REDRAW_INTERVAL = 2; // ~30fps at 16ms tick

/* Overtake module state */
let overtakeModuleLoaded = false; // True if an overtake module is running
let overtakeModulePath = "";      // Path to loaded overtake module
let overtakeModuleId = "";         // ID of loaded overtake module (for per-module exit hooks)
let overtakeModuleCallbacks = null; // {init, tick, onMidiMessageInternal} for loaded module
let overtakeSuspendKeepsJs = false; // Current module opted in to JS-alive suspend
let overtakeSuspendSelfManaged = false; // Module owns Back; suspends via host_suspend_overtake()
let overtakePassthroughCCs = [];    // CCs declared in capabilities.button_passthrough — shim lets these
                                    // reach Move firmware directly, and we skip them during LED clear.
/* Map of suspended overtake modules keyed by moduleId. Each entry:
 *   { id, path, uiPath, basePath, capabilities, callbacks, suspendedAt }
 * Ticks are fired for every entry every frame until the module is resumed
 * (by re-selecting it in the overtake menu) or fully exited. */
let suspendedOvertakes = {};

/* Most-recently-suspended tool id. Shift+Vol+Step13 double-tap resumes it. */
let lastSuspendedToolId = "";
let lastToolsShortcutMs = 0;
const TOOLS_DOUBLE_TAP_MS = 500;


/* Auto-update state */

/* Bootstrap-needed banner state. The self-heal mechanism (schwung-heal
 * setuid + entrypoint that invokes it at boot) requires one-time root
 * setup that the on-device update path can't perform. Detect at startup
 * whether the live entrypoint at /opt/move/Move is the new version
 * (contains the 'schwung-heal' invocation); if not, flag for a one-shot
 * banner that points the user at the web manager / GUI installer. */
let shimBootstrapNeeded = false;
let shimBootstrapPromptShown = false;

/* Detect whether the live entrypoint at /opt/move/Move includes the
 * boot-time `schwung-heal` invocation. If not, the self-heal mechanism
 * isn't running on this device, /usr/lib/schwung-shim.so will silently
 * drift out of sync with /data after web-manager updates, and the user
 * needs the one-time bootstrap (web manager, GUI installer, or SSH).
 *
 * Reads the entrypoint via std.loadFile (it's a ~4KB shell script).
 * Returns true when the bootstrap is missing, false when it's present
 * or the file can't be read (in which case we don't want to nag). */
function detectShimBootstrapNeeded() {
    try {
        const entry = std.loadFile('/opt/move/Move');
        if (!entry) return false;
        return entry.indexOf('schwung-heal') < 0;
    } catch (_e) {
        return false;
    }
}

/* Host-side tracking for Shift+Vol+Jog escape (redundant with shim, but ensures escape always works) */
let hostVolumeKnobTouched = false;
let hostShiftHeld = false;  /* Local shift tracking - shim tracking doesn't work in overtake mode */
let hostMuteHeld = false;   /* Mute (CC 88) held — used as a modifier for Mute+JogClick bypass */

/* Deferred module init - clear LEDs and wait before calling init() */
let overtakeInitPending = false;
let overtakeInitTicks = 0;
const OVERTAKE_INIT_DELAY_TICKS = 30; // ~500ms at 16ms tick
/* Text on the tool-load screen. "Loading..." by default; a flow that knows
 * WHAT is loading (the select gate) sets a richer label, and init completion
 * resets it so the next plain tool load never inherits a stale project name. */
let overtakeLoadingLabel = "Loading...";

/* Progressive LED clearing - buffer only holds ~60 packets, so clear in batches */
const LEDS_PER_BATCH = 20;
let ledClearIndex = 0;

function clearLedBatch() {
    /* Clear LEDs in batches. Notes for pads/steps, CCs for buttons/knob indicators. */
    const noteLeds = [];
    /* Knob touch LEDs (0-7) */
    for (let i = 0; i <= 7; i++) noteLeds.push(i);
    /* Steps (16-31) */
    for (let i = 16; i <= 31; i++) noteLeds.push(i);
    /* Pads (68-99) */
    for (let i = 68; i <= 99; i++) noteLeds.push(i);

    /* All button/indicator CCs with LEDs. Full set candidates below; any CC
     * the module declared in capabilities.button_passthrough is filtered out
     * so Move firmware keeps owning its LED. */
    const passthrough = new Set(overtakePassthroughCCs);
    const candidates = [];
    for (let i = 16; i <= 31; i++) candidates.push(i);       // step icon LEDs
    candidates.push(40, 41, 42, 43);                         // tracks/rows
    candidates.push(49);                                     // shift
    candidates.push(50, 51, 52);                             // menu, back, capture
    candidates.push(54, 55);                                 // -, +
    candidates.push(56);                                     // undo
    candidates.push(58);                                     // loop
    candidates.push(60);                                     // copy
    candidates.push(62, 63);                                 // left, right
    candidates.push(71, 72, 73, 74, 75, 76, 77, 78);         // knob indicators
    candidates.push(85, 86);                                 // play, rec
    candidates.push(88);                                     // mute
    candidates.push(118, 119);                               // record, delete
    const ccLeds = candidates.filter((c) => !passthrough.has(c));

    const totalItems = noteLeds.length + ccLeds.length;
    const start = ledClearIndex;
    const end = Math.min(start + LEDS_PER_BATCH, totalItems);

    for (let i = start; i < end; i++) {
        if (i < noteLeds.length) {
            /* Note LED - send note on with velocity 0 */
            move_midi_internal_send([0x09, 0x90, noteLeds[i], 0]);
        } else {
            /* CC LED - send CC with value 0 */
            const ccIdx = i - noteLeds.length;
            move_midi_internal_send([0x0B, 0xB0, ccLeds[ccIdx], 0]);
        }
    }

    ledClearIndex = end;
    return ledClearIndex >= totalItems;
}

/* LED output queue for overtake modules - prevents SHM buffer flooding.
 * Intercepts move_midi_internal_send during overtake mode.
 * LED messages (note-on, CC on cable 0) are queued with last-writer-wins.
 * Non-LED messages pass through immediately.
 * Queue is flushed after each tick(), sending at most LED_QUEUE_MAX_PER_TICK. */
const LED_QUEUE_MAX_PER_TICK = 16;
let ledQueueNotes = {};      /* note -> [cin, status, note, color] */
let ledQueueCCs = {};        /* cc -> [cin, status, cc, color] */
/* An LED write on an ANIMATION channel (status low nibble 1-15: fade / pulse /
 * blink) must not cancel a still-pending PLAIN write for the same LED. The
 * controller animates from the colour the LED shows, so the plain write is the
 * animation's start colour and has to reach the hardware in an EARLIER frame.
 * Last-writer-wins would drop it, and the LED then animates from whatever it
 * happened to show — seen on the device as a pulse to the wrong colour, or no
 * pulse at all when it already showed the target. The animated write waits
 * here and takes the pending slot once the plain one has been flushed. */
let ledQueueNotesFollow = {};
let ledQueueCCsFollow = {};
/* Round-robin state, so no key starves: the flush resumes after the last key
 * it served and alternates which of the two maps goes first. Walking the keys
 * from the lowest every time let a surface that repaints low notes or CCs
 * each tick consume the whole budget while the high ones were never reached. */
let ledQueueCursor = 0;
let ledQueueCCsFirst = false;
let ledQueueActive = false;
let originalMidiInternalSend = null;

/* Queue one LED write into `map`, honouring the start-colour rule above. */
function queueLedWrite(map, follow, arr) {
    const key = arr[2];
    const pkt = [arr[0], arr[1], arr[2], arr[3]];
    const pending = map[key];
    if ((arr[1] & 0x0F) !== 0 && pending && (pending[1] & 0x0F) === 0) {
        follow[key] = pkt;          /* keep the start colour; the animation follows it */
        return;
    }
    map[key] = pkt;                 /* last writer wins among plain writes, and a plain
                                     * write cancels a held animation: it is what stops one */
    delete follow[key];
}

function activateLedQueue() {
    originalMidiInternalSend = globalThis.move_midi_internal_send;
    ledQueueNotes = {};
    ledQueueCCs = {};
    ledQueueNotesFollow = {};
    ledQueueCCsFollow = {};
    ledQueueActive = true;

    globalThis.move_midi_internal_send = function(arr) {
        if (!ledQueueActive || !originalMidiInternalSend) {
            return originalMidiInternalSend ? originalMidiInternalSend(arr) : undefined;
        }
        const type = arr[1] & 0xF0;
        if (type === 0x90) {
            queueLedWrite(ledQueueNotes, ledQueueNotesFollow, arr);
        } else if (type === 0xB0) {
            queueLedWrite(ledQueueCCs, ledQueueCCsFollow, arr);
        } else {
            /* Non-LED messages (sysex, etc.) pass through immediately */
            return originalMidiInternalSend(arr);
        }
        /* ACCEPTED. Callers treat the return value as "did this packet get
         * queued", and input_filter's setLED/setButtonLED record the colour
         * they just wrote ONLY when it did — a falsy answer makes them store
         * -1 so the next draw re-emits.
         *
         * Returning undefined here therefore told every caller that every LED
         * write had failed, which defeats that cache entirely: each painter
         * re-queues every LED it touches on every frame. With a flush budget
         * of LED_QUEUE_MAX_PER_TICK and an ascending key walk, a surface that
         * repaints low notes each frame consumes the whole budget and the
         * higher notes are never reached at all.
         *
         * Last-writer-wins queueing IS acceptance: the packet is held and will
         * be sent. Say so. */
        return true;
    };
}

function deactivateLedQueue() {
    if (originalMidiInternalSend) {
        globalThis.move_midi_internal_send = originalMidiInternalSend;
        originalMidiInternalSend = null;
    }
    ledQueueNotes = {};
    ledQueueCCs = {};
    ledQueueNotesFollow = {};
    ledQueueCCsFollow = {};
    ledQueueActive = false;
}

/* Send up to `budget` writes from one map, round-robin from the cursor. A sent
 * LED whose animated follow-up is held gets that follow-up as its pending
 * write — sent on a LATER flush, never this one, so the two land in
 * different frames. Returns how many were sent. */
function flushLedMap(map, follow, budget) {
    const keys = Object.keys(map);
    if (!keys.length || budget <= 0) return 0;
    const start = ledQueueCursor % keys.length;
    let sent = 0;
    for (let i = 0; i < keys.length && sent < budget; i++) {
        const key = keys[(start + i) % keys.length];
        originalMidiInternalSend(map[key]);
        if (follow[key]) { map[key] = follow[key]; delete follow[key]; }
        else delete map[key];
        sent++;
    }
    ledQueueCursor += sent;
    return sent;
}

function flushLedQueue() {
    if (!ledQueueActive || !originalMidiInternalSend) return;
    let count = 0;
    /* Alternate which map is served first, so neither starves the other. */
    ledQueueCCsFirst = !ledQueueCCsFirst;
    if (ledQueueCCsFirst) {
        count += flushLedMap(ledQueueCCs, ledQueueCCsFollow, LED_QUEUE_MAX_PER_TICK - count);
        count += flushLedMap(ledQueueNotes, ledQueueNotesFollow, LED_QUEUE_MAX_PER_TICK - count);
    } else {
        count += flushLedMap(ledQueueNotes, ledQueueNotesFollow, LED_QUEUE_MAX_PER_TICK - count);
        count += flushLedMap(ledQueueCCs, ledQueueCCsFollow, LED_QUEUE_MAX_PER_TICK - count);
    }
}

/* Knob mapping state (overlay uses shared menu_layout.mjs) */
let knobMappings = [];       // {cc, name, value} for each knob
let lastKnobSlot = -1;       // Track slot changes to refresh mappings

/* Throttled knob overlay - only refresh value once per frame to avoid display lag */
let pendingKnobRefresh = false;  // True if we need to refresh overlay value
let pendingKnobIndex = -1;       // Which knob to refresh (-1 = none)
let pendingKnobDelta = 0;        // Accumulated delta for global slot knob adjustment

/* Throttled hierarchy knob adjustment - accumulate deltas, apply once per frame */
let pendingHierKnobIndex = -1;   // Which knob is being turned (-1 = none)
let pendingHierKnobDelta = 0;    // Accumulated delta to apply

/* Local knob value cache - avoids blocking getSlotParam during active knob turning.
 * Value is read once on first touch/turn, then updated locally by JS math.
 * Only setSlotParam (fire-and-forget write) is done during turning. */
let knobValueCache = new Array(8).fill(null);  // null = not cached, number = cached value
let knobValueCacheKey = new Array(8).fill("");  // fullKey that was cached (auto-invalidates on key change)

/* Knob acceleration settings */
const KNOB_BASE_STEP_FLOAT = 0.002; // Base step for floats (acceleration multiplies this)
const KNOB_BASE_STEP_INT = 1;       // Base step for ints
const TRIGGER_ENUM_TURN_THRESHOLD = 1;  // Positive detents required before firing trigger action
const TRIGGER_ENUM_WINDOW_MS = 700;     // Pause longer than this to start a new trigger gesture

/* Time tracking for knob acceleration */
let triggerEnumAccum = [0, 0, 0, 0, 0, 0, 0, 0];
let triggerEnumLastMs = [0, 0, 0, 0, 0, 0, 0, 0];
let triggerEnumLatched = [false, false, false, false, false, false, false, false];

/*
 * `access`, on the knob surfaces that are not the param-pages grid.
 *
 * The axis was implemented on the grid (param_meta.mjs sets readOnly /
 * writeOnly, page_controller routes on them) and never reached this file, so
 * a trigger is an ordinary enum everywhere else -- and "everywhere else" is
 * wider than it looks. getKnobContext below serves the CHAIN EDITOR, MASTER
 * FX and the hierarchy list editor alike, so all three turned a trigger by
 * writing the value the turn walked onto: magneto's `clear` wipes the deck,
 * euclidrum's `rnd_preset` randomises all eight lanes, from a knob nudge with
 * no confirmation.
 *
 * ⚠ THIS IS NOT WHAT isTriggerEnumMeta BELOW ALREADY DOES, and the gap is the
 * whole bug. That predicate matches ONE naming convention -- options exactly
 * ["idle","trigger"] -- and the destructive params in the fleet do not use
 * it: euclidrum declares ["—","Rnd!"] and says so with `access: "write"`.
 * So the fork had a trigger guard that the actual triggers walked straight
 * past. Both predicates are kept: `access` is the declared contract and is
 * checked FIRST, the options-literal convention keeps working underneath it
 * for modules that use it without declaring access.
 *
 * These read the raw declaration rather than param_meta's normalised form,
 * which belongs to the grid and is not built here.
 */
function isTriggerParam(meta) {
    if (!meta) return false;
    const access = String(meta.access || "").toLowerCase();
    /*
     * An explicit declaration ALWAYS wins, in both directions -- including a
     * module saying "readwrite" to mean "this is NOT a trigger". Same
     * precedence param_meta.mjs applies; getting it backwards here would let
     * a guess override an author.
     */
    if (access) return access === "write";
    /*
     * ⚠ AND THIS IS THE HALF UPSTREAM DOES NOT HAVE, because measured on this
     * fork's own 100-module fixture the access-only guard would not have
     * caught the bug it was written for.
     *
     *   tablor  preset_rnd   access: "write"          <- caught by the line above
     *   magneto clear        ["Clear","Cleared"]      <- declares NOTHING
     *   euclidrum rnd_preset ["—","Rnd!"]             <- declares NOTHING
     *
     * The two the report names are exactly the two that declare nothing, so
     * stopping at `access` would have shipped a guard past the parameters it
     * exists to guard. The grid already knew better -- param_meta.mjs infers a
     * momentary from a VERB name plus two states, with the vetoes it learned
     * from real false positives -- but that rule lived inside buildMetaIndex's
     * closure and this file could not reach it. It is exported now, so the
     * list editor and the grid answer this question from ONE definition
     * instead of disagreeing about the same parameter.
     */
    return inferMomentary(meta);
}
function isReadoutParam(meta) {
    return !!(meta && String(meta.access || "").toLowerCase() === "read");
}

/*
 * The value that FIRES a trigger, in the format the module reports.
 *
 * Option 1, never a bare index unless the module is already speaking indices:
 * euclidrum declares ["\u2014","Rnd!"] and fires on anything that is not the
 * em-dash, so writing "1" as a number would be read as a name it does not
 * know -- and writing "0" MEANS the em-dash, i.e. "do nothing", which is the
 * write that destroys a kit.
 */
function triggerFireValue(meta, currentVal) {
    const opts = (meta && Array.isArray(meta.options)) ? meta.options : null;
    if (!opts || opts.length < 2) return null;
    const usesIndex = opts.indexOf(currentVal) < 0 && !isNaN(parseInt(currentVal, 10));
    return usesIndex ? "1" : opts[1];
}

/*
 * How long the knob must be STILL before a trigger will fire again. Must stay
 * equal to TRIGGER_KNOB_GESTURE_GAP_MS in page_controller.mjs -- the knob grid
 * and this surface drive the same physical knob against the same parameter,
 * and a user switching Param View must not find the encoder behaving
 * differently. test_knob_surfaces_access.sh pins the two EQUAL by number.
 *
 * A LATCH, not a rate limit. "At most once per N ms" still fires eight times
 * across a two-second spin. Every detent extends the gesture; only stillness
 * ends it.
 *
 * Deliberately NOT applied to the jog click: one press is one gesture, and
 * limiting that would be a bug.
 *
 * ⚠ NOT the same number as TRIGGER_ENUM_WINDOW_MS below, and deliberately so:
 * that one belongs to the older ["idle","trigger"] convention, whose gesture
 * is an ACCUMULATOR (turn far enough, in one direction, to arm) rather than a
 * latch. Two different gestures, two different clocks. This one is the one
 * shared with the grid.
 */
const TRIGGER_KNOB_GESTURE_GAP_MS = 270;

/* Per-knob gesture stamp for the above. Keyed by knob AND by the parameter
 * that knob was pointing at, so re-mapping a knob (a new component, a new
 * page) cannot leave a stale gesture suppressing the first detent on a
 * different trigger. */
let triggerKnobLastMs = [0, 0, 0, 0, 0, 0, 0, 0];
let triggerKnobLastKey = [null, null, null, null, null, null, null, null];

function isTriggerEnumMeta(meta) {
    return !!(meta &&
              meta.type === "enum" &&
              Array.isArray(meta.options) &&
              meta.options.length === 2 &&
              meta.options[0] === "idle" &&
              meta.options[1] === "trigger");
}

function updateTriggerEnumAccum(knobIndex, delta) {
    const now = Date.now();
    const last = triggerEnumLastMs[knobIndex] || 0;
    let accum = triggerEnumAccum[knobIndex] || 0;
    let latched = !!triggerEnumLatched[knobIndex];

    if (last === 0 || (now - last) > TRIGGER_ENUM_WINDOW_MS) {
        accum = 0;
        latched = false;
    }

    triggerEnumLastMs[knobIndex] = now;

    if (latched && delta < 0) {
        accum = 0;
        latched = false;
    }

    if (latched) {
        triggerEnumAccum[knobIndex] = TRIGGER_ENUM_TURN_THRESHOLD;
        triggerEnumLatched[knobIndex] = true;
        return false;
    }

    if (delta > 0) {
        accum += delta;
    } else if (delta < 0) {
        accum = Math.max(0, accum + delta);
    }

    triggerEnumAccum[knobIndex] = accum;

    if (accum >= TRIGGER_ENUM_TURN_THRESHOLD) {
        triggerEnumAccum[knobIndex] = TRIGGER_ENUM_TURN_THRESHOLD;
        triggerEnumLatched[knobIndex] = true;
        return true;
    }

    return false;
}

function getTriggerEnumOverlayValue(knobIndex) {
    const latched = !!triggerEnumLatched[knobIndex];
    const progress = triggerEnumAccum[knobIndex] || 0;
    if (latched) return "Triggered";
    if (progress > 0) return `Turn? ${progress}/${TRIGGER_ENUM_TURN_THRESHOLD}`;
    return "Turn?";
}

/* Cached knob contexts - avoid IPC calls on every CC message */
let cachedKnobContexts = [];     // Array of 8 contexts (one per knob)
let cachedKnobContextsView = ""; // View when cache was built
let cachedKnobContextsSlot = -1; // Slot when cache was built
let cachedKnobContextsComp = -1; // Component when cache was built
let cachedKnobContextsLevel = ""; // Hierarchy level when cache was built
let cachedKnobContextsChildIndex = -1; // Child index when cache was built

/* Knob editor state - for creating/editing knob assignments */
let knobEditorSlot = 0;          // Which slot we're editing knobs for
let knobEditorIndex = 0;         // Selected knob (0-7) in editor
let knobEditorAssignments = [];  // Array of 8 {target, param} for current slot
let knobParamPickerFolder = null; // null = main (targets), string = target name for params
let knobParamPickerIndex = 0;    // Selected index in param picker
let knobParamPickerParams = [];  // Available params in current folder
let knobParamPickerHierarchy = null; // Parsed ui_hierarchy for current target
let knobParamPickerLevel = null;     // Current level name in hierarchy (null = flat mode)
let knobParamPickerPath = [];        // Navigation path for back in hierarchy
let dynamicPickerMeta = null;
let dynamicPickerKey = "";
let dynamicPickerTargetKey = "";
let dynamicPickerMode = "target";  // target or param
let dynamicPickerIndex = 0;
let dynamicPickerTargets = [];
let dynamicPickerParams = [];
let dynamicPickerSelectedTarget = "";
let lastSlotModuleSignatures = [];  // Track per-slot module changes for knob cache refresh

/* Master FX state */
let currentMasterFxId = "";  // Currently loaded master FX module ID
let currentMasterFxPath = ""; // Full path to currently loaded DSP

/* Move FX dimensions. MOVE_FX_BLOCKS_JS must match the C #define MOVE_FX_BLOCKS;
 * the fork raises both together (e.g. to 4). Defined here (above FX_BUS) because
 * the Move FX bus descriptors are built from them just below. */
const MOVE_FX_SLOTS_JS = 4;
const MOVE_FX_BLOCKS_JS = 4;

/* Master FX chain components (4 FX slots + settings) */
const MASTER_FX_CHAIN_COMPONENTS = [
    { key: "fx1", label: "FX 1", position: 0, paramPrefix: "master_fx:fx1:" },
    { key: "fx2", label: "FX 2", position: 1, paramPrefix: "master_fx:fx2:" },
    { key: "fx3", label: "FX 3", position: 2, paramPrefix: "master_fx:fx3:" },
    { key: "fx4", label: "FX 4", position: 3, paramPrefix: "master_fx:fx4:" },
    { key: "settings", label: "Settings", position: 4, paramPrefix: "" }
];

/* ---- FX bus descriptors -------------------------------------------------- *
 * One editor (shadow_ui_master_fx.mjs + the helpers below) serves Master FX,
 * Send A, and Send B. The FX bus picker selects the active bus before entry.
 * Sends are identical to Master minus LFOs (hasLfo:false), with a different
 * param prefix and (Phase 2 checkpoint B) their own per-bus presets + return
 * level. Descriptors are plain object literals (QuickJS: no member-expression
 * keys). Only one editor is open at a time, so the editor's transient state
 * (selection, masterFxConfig, preset list) is shared and repopulated per bus
 * on entry — no per-bus copies needed. */
const SEND_FX_COMPONENTS_A = [
    { key: "fx1", label: "FX 1", position: 0, paramPrefix: "send_fx:a:fx1:" },
    { key: "fx2", label: "FX 2", position: 1, paramPrefix: "send_fx:a:fx2:" },
    { key: "fx3", label: "FX 3", position: 2, paramPrefix: "send_fx:a:fx3:" },
    { key: "fx4", label: "FX 4", position: 3, paramPrefix: "send_fx:a:fx4:" },
    { key: "settings", label: "Settings", position: 4, paramPrefix: "" }
];
const SEND_FX_COMPONENTS_B = [
    { key: "fx1", label: "FX 1", position: 0, paramPrefix: "send_fx:b:fx1:" },
    { key: "fx2", label: "FX 2", position: 1, paramPrefix: "send_fx:b:fx2:" },
    { key: "fx3", label: "FX 3", position: 2, paramPrefix: "send_fx:b:fx3:" },
    { key: "fx4", label: "FX 4", position: 3, paramPrefix: "send_fx:b:fx4:" },
    { key: "settings", label: "Settings", position: 4, paramPrefix: "" }
];
const FX_BUS = {
    master: {
        id: "master", title: "Master FX", paramPrefix: "master_fx:",
        slotCount: 4, hasLfo: true, persistConfig: true,
        volumeKey: "master_fx:volume", components: MASTER_FX_CHAIN_COMPONENTS,
        presetPickerTitle: "Master Presets",
        presetJsonRoot: "master_fx",
        presetCountKey: "master_preset_count",
        presetNamePrefix: "master_preset_name_",
        presetJsonPrefix: "master_preset_json_",
        presetSaveKey: "save_master_preset",
        presetUpdateKey: "update_master_preset",
        presetDeleteKey: "delete_master_preset"
    },
    sendA: {
        id: "sendA", title: "Send FX A", paramPrefix: "send_fx:a:",
        slotCount: 4, hasLfo: false, persistConfig: false,
        volumeKey: "send_fx:a:return_level", components: SEND_FX_COMPONENTS_A,
        presetPickerTitle: "Send Presets",
        presetJsonRoot: "send_fx",
        presetCountKey: "send_preset_count",
        presetNamePrefix: "send_preset_name_",
        presetJsonPrefix: "send_preset_json_",
        presetSaveKey: "save_send_preset",
        presetUpdateKey: "update_send_preset",
        presetDeleteKey: "delete_send_preset"
    },
    sendB: {
        id: "sendB", title: "Send FX B", paramPrefix: "send_fx:b:",
        slotCount: 4, hasLfo: false, persistConfig: false,
        volumeKey: "send_fx:b:return_level", components: SEND_FX_COMPONENTS_B,
        presetPickerTitle: "Send Presets",
        presetJsonRoot: "send_fx",
        presetCountKey: "send_preset_count",
        presetNamePrefix: "send_preset_name_",
        presetJsonPrefix: "send_preset_json_",
        presetSaveKey: "save_send_preset",
        presetUpdateKey: "update_send_preset",
        presetDeleteKey: "delete_send_preset"
    }
};
/* Move FX buses — one per Move track (channel). Audio-FX-only mini-buses with
 * MOVE_FX_BLOCKS_JS insert slots, surfaced in the FX bus picker beside the
 * sends. No LFO; the settings page exposes volume + Send A/B + the shared Move
 * FX preset actions. Built programmatically so raising MOVE_FX_BLOCKS_JS needs
 * no further edits here. */
for (let mvSlot = 1; mvSlot <= MOVE_FX_SLOTS_JS; mvSlot++) {
    const prefix = "move_fx:" + mvSlot + ":";
    const comps = [];
    for (let b = 1; b <= MOVE_FX_BLOCKS_JS; b++) {
        comps.push({ key: "fx" + b, label: "FX " + b, position: b - 1, paramPrefix: prefix + "fx" + b + ":" });
    }
    comps.push({ key: "settings", label: "Settings", position: MOVE_FX_BLOCKS_JS, paramPrefix: "" });
    FX_BUS["moveFx" + mvSlot] = {
        id: "moveFx" + mvSlot, title: "Move " + mvSlot + " FX", paramPrefix: prefix,
        slotCount: MOVE_FX_BLOCKS_JS, hasLfo: false, persistConfig: false,
        isMoveFx: true, moveSlot: mvSlot - 1,
        volumeKey: prefix + "volume", components: comps,
        /* Shared Move FX preset store — identical keys on all 4 buses, so one
         * list saved/loaded from any bus. Wraps the bus's MOVE_FX_BLOCKS insert
         * FX (not volume/sends). Mirrors the master/send descriptor preset config. */
        presetPickerTitle: "Move FX Presets",
        presetJsonRoot: "move_fx",
        presetCountKey: "move_preset_count",
        presetNamePrefix: "move_preset_name_",
        presetJsonPrefix: "move_preset_json_",
        presetSaveKey: "save_move_preset",
        presetUpdateKey: "update_move_preset",
        presetDeleteKey: "delete_move_preset",
        settingsItems: [
            /* 2x, not the 4x this clamps to on the wire: the gain hits int16
             * where it is applied, so the top half of a 0..4 control is
             * clipping dressed as travel on anything mixed near full scale.
             * Same ceiling as a chain slot's Volume — a mixer position must not
             * offer more range depending on which family occupies it. Loading a
             * state that already carries more still works; the clamp is 4. */
            { key: "move_volume", label: "Volume", type: "float", min: 0, max: 2, step: 0.05, param: prefix + "volume" },
            { key: "move_send_a", label: "Send A", type: "float", min: 0, max: 1, step: 0.05, param: prefix + "send_a" },
            { key: "move_send_b", label: "Send B", type: "float", min: 0, max: 1, step: 0.05, param: prefix + "send_b" },
        ]
    };
}

/* Active bus for the FX editor. Set by the FX bus picker; persists through the
 * editor's sub-views. Defaults to master. */
let activeFxBus = FX_BUS.master;
/* Per-bus loaded-preset name, so the preset name/overwrite target doesn't leak
 * across buses (e.g. a master "SPECTRA" preselecting overwrite on a send save).
 * Stashed/restored on bus switch in enterFxBusEditor. */
let fxBusPresetName = { master: "", sendA: "", sendB: "", moveFx1: "", moveFx2: "", moveFx3: "", moveFx4: "" };

/* Build a slot param key for the active bus, e.g.
 *   master: master_fx:fx2:bypassed   sendA: send_fx:a:fx2:bypassed */
function fxBusSlotKey(slotIdx, leaf) {
    return activeFxBus.paramPrefix + "fx" + (slotIdx + 1) + ":" + leaf;
}

/* Master FX chain editing state */
let masterFxConfig = {
    fx1: { module: "" },
    fx2: { module: "" },
    fx3: { module: "" },
    fx4: { module: "" }
};
let selectedMasterFxComponent = 0;    // -1=preset, 0-4: fx1, fx2, fx3, fx4, settings
let selectingMasterFxModule = false;  // True when selecting module for a component
let selectedMasterFxModuleIndex = 0;  // Index in MASTER_FX_OPTIONS during selection

/* Master FX settings (shown when Settings component is selected) */
const MASTER_FX_SETTINGS_ITEMS_BASE = [
    { key: "master_volume", label: "Volume", type: "float", min: 0, max: 1, step: 0.05 },
    { key: "mfx_lfo1", label: "LFO 1", type: "action" },
    { key: "mfx_lfo2", label: "LFO 2", type: "action" },
    { key: "save", label: "[Save Preset]", type: "action" },
    { key: "save_as", label: "[Save As]", type: "action" },
    { key: "delete", label: "[Delete]", type: "action" }
];

/* Global Settings — hierarchical sections for Shift+Vol+Step2 menu.
 * The canonical schema is also in shared/settings-schema.json for the
 * schwung-manager web UI. Keep both in sync when adding settings. */
const GLOBAL_SETTINGS_SECTIONS = [
    {
        id: "display", label: "Display",
        items: [
            { key: "display_mirror", label: "Mirror Display", type: "bool" },
            { key: "overlay_knobs", label: "Overlay Knobs", type: "enum",
              options: ["+Shift", "+Jog Touch", "Off", "Native"], values: [0, 1, 2, 3] },
            { key: "param_view", label: "Param View", type: "enum",
              options: ["List", "Knobs"], values: [0, 1] },
            { key: "pad_typing", label: "Pad Typing", type: "bool" },
            { key: "text_preview", label: "Text Preview", type: "bool" },
            { key: "midi_indicator_enabled", label: "MIDI Channel", type: "bool" }
        ]
    },
    {
        id: "audio", label: "Audio",
        items: [
            /* "Move->Schwung" retired: the Link Audio rebuild is DERIVED from
             * track routing by the primary module (a track routed to Move needs
             * its audio back through that Move FX bus), so it is a consequence,
             * not a question for the user. The internal flag survives and is
             * still driven via the master_fx:link_audio_routing param.
             * "Schwung->Link" moved too: it is a PER-PROJECT setting in the
             * primary module's own Project Settings, which pushes
             * master_fx:link_audio_publish on every project load. A row here
             * would be a second switch that the next load silently undoes. */
            { key: "latency_comp_enabled", label: "Latency Comp", type: "bool" },
            { key: "resample_bridge", label: "Sample Src", type: "enum",
              options: ["Native", "Schwung Mix"], values: [0, 2] },
            { key: "skipback_seconds", label: "Skipback Len", type: "enum",
              options: ["30s", "1m", "2m", "3m", "4m", "5m"], values: [30, 60, 120, 180, 240, 300] },
            { key: "browser_preview", label: "Browser Preview", type: "bool" }
        ]
    },
    {
        id: "accessibility", label: "Screen Reader",
        items: [
            { key: "screen_reader_enabled", label: "Screen Reader", type: "bool" },
            { key: "screen_reader_engine", label: "TTS Engine", type: "enum",
              options: ["eSpeak-NG", "Flite"], values: ["espeak", "flite"] },
            { key: "screen_reader_speed", label: "Voice Speed", type: "float", min: 0.5, max: 6.0, step: 0.1 },
            { key: "screen_reader_pitch", label: "Voice Pitch", type: "float", min: 80, max: 180, step: 5 },
            { key: "screen_reader_volume", label: "Voice Vol", type: "int", min: 0, max: 100, step: 5 },
            { key: "screen_reader_debounce", label: "Debounce", type: "int", min: 0, max: 1000, step: 50 }
        ]
    },
    /* ("Shortcuts" page RETIRED 2026-08-09: the shadow_ui_trigger mode died
     * with the jump-gesture families; skipback is fixed on Shift+Vol+Capture.) */
    {
        id: "services", label: "Services",
        items: [
            { key: "filebrowser_enabled", label: "File Browser", type: "bool" }
        ]
    },
    {
        id: "help", label: "[Help...]", isAction: true
    }
];

let globalSettingsSectionIndex = 0;
let globalSettingsInSection = false;
let globalSettingsItemIndex = 0;
let globalSettingsEditing = false;

/* Tools menu state */
let toolsMenuIndex = 0;
let toolModules = [];           // Populated by scanForToolModules()

/* Filebrowser state */
let filebrowserEnabled = false;    // Off by default, toggle in Settings > Services

/* MIDI channel indicator state. Backed by shadow_control->midi_indicator_enabled
 * (read by the SPI callback path) and persisted in features.json via the
 * midi_indicator_set host binding. */
let midiIndicatorEnabled = (typeof midi_indicator_get === "function") ? !!midi_indicator_get() : false;

/* Preview player state */
let previewEnabled = true;         // Global setting: auto-preview in file browser
let previewPendingPath = "";       // Path waiting for debounce
let previewPendingTime = 0;        // Date.now() when path was set
const PREVIEW_DEBOUNCE_MS = 300;
const PREVIEW_EXTENSIONS = [".wav", ".aif", ".aiff"];

function isPreviewableFile(path) {
    if (!path) return false;
    const lower = path.toLowerCase();
    return PREVIEW_EXTENSIONS.some(ext => lower.endsWith(ext));
}

function previewTick() {
    if (!previewEnabled || !previewPendingPath || !previewPendingTime) return;
    if (Date.now() - previewPendingTime >= PREVIEW_DEBOUNCE_MS) {
        if (typeof host_preview_play === "function") {
            host_preview_play(previewPendingPath);
        }
        previewPendingPath = "";
        previewPendingTime = 0;
    }
}

function previewStopIfPlaying() {
    previewPendingPath = "";
    previewPendingTime = 0;
    if (typeof host_preview_stop === "function") {
        host_preview_stop();
    }
}

/* Tool file browser state (shared filepath_browser) */
let toolBrowserState = null;
let toolSelectedFile = "";
let toolActiveTool = null;      // Currently active tool module descriptor
let toolProcessPid = -1;        // PID of background tool process
let toolOutputDir = "";          // Output directory for current tool run
let toolResultMessage = "";      // Result message to display
let toolResultSuccess = false;   // Whether the tool succeeded
let toolProcessingDots = 0;      // Animation counter for processing view
let toolProcessStartTime = 0;    // Date.now() when process started
let toolFileDurationSec = 0;     // Duration of input file in seconds
let toolStemsFound = 0;          // Number of stem WAV files found in output dir
let toolExpectedStems = 4;       // Expected number of stems
let toolOvertakeActive = false;  // True if an interactive tool is running as overtake
let toolHiddenFile = "";         // File path of hidden tool session (for reconnect detection)
let toolHiddenModulePath = "";   // Module path of hidden tool session (survives other tool loads)
let toolNonOvertake = false;     // True if the active tool runs without overtake (pads still work)
let toolSelectedEngine = null;   // Selected engine from engines array
let toolEngineIndex = 0;         // Jog position in engine list
let toolAvailableEngines = [];   // Engines filtered by installed commands
let toolStemFiles = [];          // Array of stem .wav filenames in output dir
let toolStemReviewIndex = 0;     // Selected index (0 = "Save All", 1+ = individual stems)
let toolStemKept = [];           // Parallel bool array — true if stem is marked to keep
let toolSetList = [];            // Array of {uuid, name} for set picker
let toolSetPickerIndex = 0;      // Selected index in set picker
let toolSelectedSetUuid = "";    // Chosen set UUID
let toolSelectedSetName = "";    // Chosen set display name

/* WAV Player preview state */
let wavPlayerLoaded = false;
let wavPlayerPendingFile = "";  /* deferred file_path after DSP load */
let wavPlayerLoadWait = 0;      /* ticks to wait after loading DSP */
const WAV_PLAYER_DSP = "/data/UserData/schwung/modules/tools/wav-player/dsp.so";

/* Slot 0 overtake-DSP slot is single-tenant. Tracking what's currently loaded
 * lets resumeOvertakeModule detect "another tool clobbered my DSP" and reload
 * (Bug C, captured 2026-05-04). All overtake_dsp:load/unload sites must go
 * through these helpers so the tracker stays accurate. */
let currentSlot0DspPath = "";
function loadOvertakeDsp(path) {
    if (typeof shadow_set_param !== "function") return;
    shadow_set_param(0, "overtake_dsp:load", path);
    currentSlot0DspPath = path || "";
}
function unloadOvertakeDsp() {
    if (typeof shadow_set_param !== "function") return;
    shadow_set_param(0, "overtake_dsp:unload", "1");
    currentSlot0DspPath = "";
}

function loadWavPlayerDsp() {
    if (wavPlayerLoaded) return;
    loadOvertakeDsp(WAV_PLAYER_DSP);
    wavPlayerLoaded = true;
    wavPlayerLoadWait = 2; /* wait 2 ticks for C-side to process load */
}

function unloadWavPlayerDsp() {
    if (!wavPlayerLoaded) return;
    unloadOvertakeDsp();
    wavPlayerLoaded = false;
    wavPlayerPendingFile = "";
    wavPlayerLoadWait = 0;
}

function wavPlayerPlay(filePath) {
    loadWavPlayerDsp();
    if (wavPlayerLoadWait > 0) {
        /* DSP just loaded — defer file_path to next tick */
        wavPlayerPendingFile = filePath;
        return;
    }
    if (typeof shadow_set_param !== "function") return;
    shadow_set_param(0, "overtake_dsp:file_path", filePath);
}

/* Call from tick() to flush deferred file_path after DSP load */
function wavPlayerTick() {
    if (wavPlayerLoadWait > 0) {
        wavPlayerLoadWait--;
        if (wavPlayerLoadWait === 0 && wavPlayerPendingFile) {
            if (typeof shadow_set_param === "function") {
                shadow_set_param(0, "overtake_dsp:file_path", wavPlayerPendingFile);
            }
            wavPlayerPendingFile = "";
        }
    }
}

function wavPlayerStop() {
    if (!wavPlayerLoaded) return;
    if (typeof shadow_set_param !== "function") return;
    wavPlayerPendingFile = "";
    shadow_set_param(0, "overtake_dsp:playing", "0");
}

const RESAMPLE_BRIDGE_LABEL_BY_MODE = { 0: "Native", 2: "Schwung Mix" };
const RESAMPLE_BRIDGE_VALUES = [0, 2];

/* Check Move's system Link setting via shim param (reads Settings.json) */
function checkSystemLinkEnabled() {
    try {
        const val = shadow_get_param(0, "master_fx:system_link_enabled");
        systemLinkEnabled = (val === "1");
    } catch (e) { /* keep previous value */ }
}

/* Show warning overlay if a Link Audio setting is on but system Link is off.
 * Optional settingName focuses the message on what was just toggled. */
function warnIfLinkDisabled(settingName) {
    checkSystemLinkEnabled();
    if (systemLinkEnabled === false) {
        const routingOn = shadow_get_param(0, "master_fx:link_audio_routing") === "1";
        const publishOn = shadow_get_param(0, "master_fx:link_audio_publish") === "1";
        if (routingOn || publishOn) {
            const name = settingName || (routingOn ? "Move->Schwung" : "Schwung->Link");
            warningTitle = name;
            warningLines = wrapText("requires Link enabled in Move System Settings", 18);
            warningActive = true;
        }
    }
}

function parseResampleBridgeMode(raw) {
    if (raw === null || raw === undefined) return 0;
    const text = String(raw).trim().toLowerCase();
    if (text === "0" || text === "off") return 0;
    if (text === "2" || text === "overwrite" || text === "replace") return 2;
    if (text === "1" || text === "mix") return 2;  // Backward compatibility
    return 0;
}

/* Get dynamic settings items based on whether preset is loaded */
function getMasterFxSettingsItems() {
    /* Move FX buses define their own settings (volume + Send A/B, no LFO). If the
     * bus has a shared preset store, append the preset actions (Save / Save As /
     * Delete), gating Save As + Delete on a loaded preset — same rule as the
     * master path. The action handlers are generic (keyed on activeFxBus.preset*Key). */
    if (activeFxBus.settingsItems) {
        if (!activeFxBus.presetCountKey) return activeFxBus.settingsItems;
        const items = activeFxBus.settingsItems.slice();
        items.push({ key: "save", label: "[Save Preset]", type: "action" });
        if (currentMasterPresetName) {
            items.push({ key: "save_as", label: "[Save As]", type: "action" });
            items.push({ key: "delete", label: "[Delete]", type: "action" });
        }
        return items;
    }
    /* Sends have no LFOs (hasLfo:false) — drop the dead LFO menu items so they
     * aren't presented as editable. Master (hasLfo:true) keeps them. */
    let base = MASTER_FX_SETTINGS_ITEMS_BASE;
    if (!activeFxBus.hasLfo) {
        base = base.filter(item => item.key !== "mfx_lfo1" && item.key !== "mfx_lfo2");
    }
    /* New/unsaved: hide Save As and Delete */
    if (!currentMasterPresetName) {
        base = base.filter(item => item.key !== "save_as" && item.key !== "delete");
    }
    /* Send A gets a "-> Send B" routing level, shown right after its return level
     * (the "Volume" item). param-backed → rendered as % and adjusted generically. */
    if (activeFxBus.id === "sendA") {
        base = base.slice();
        base.splice(1, 0, { key: "send_a_to_b", label: "-> Send B", type: "float",
                            min: 0, max: 1, step: 0.05, param: "send_fx:a:to_b" });
    }
    return base;
}

let selectedMasterFxSetting = 0;
let editingMasterFxSetting = false;
let inMasterFxSettingsMenu = false;  /* True when in settings submenu */

/* Help viewer state - stack-based for arbitrary depth */
let helpContent = null;
let helpNavStack = [];            /* [{ items, selectedIndex, title }] */
let helpDetailScrollState = null;


/* Return-view trackers for sub-flows */
let storeReturnView = null;   /* View to return to from store/update flows */
let helpReturnView = null;    /* View to return to from help viewer */

/* SLOT_SETTINGS imported from shadow_ui_slots.mjs */

/* patchDetail, editingComponent, componentParams, selectedParam,
 * editingValue moved to shadow_ui_patches.mjs */

/* Chain editing state */
let chainConfigs = [];         // In-memory chain configs per slot
let selectedChainComponent = 0; // -1=chain, 0-4 (midiFx, synth, fx1, fx2, settings)
let lastChainComponent = [0, 0, 0, 0]; // Remember last selected component per slot
let selectingModule = false;   // True when in module selection for a component
let availableModules = [];     // Modules available for selected component type
let selectedModuleIndex = 0;   // Index in availableModules

/* Store picker state */
let storePickerMessage = '';           // Result/error message
let storePickerResultTitle = '';       // Result screen header (empty = 'Module Store')


/* Chain settings (shown when Settings component is selected) */
const CHAIN_SETTINGS_ITEMS = [
    { key: "knobs", label: "Knobs", type: "action" },  // Opens knob assignment editor
    /* 2x — see the Move bus strip's Volume for the reasoning. The two are one
     * mixer position occupied by different families, so they share a ceiling. */
    { key: "slot:volume", label: "Volume", type: "float", min: 0, max: 2, step: 0.05 },
    { key: "slot:pan", label: "Pan", type: "float", min: 0, max: 1, step: 0.05 },
    { key: "slot:send_a", label: "Send A", type: "float", min: 0, max: 1, step: 0.05 },
    { key: "slot:send_b", label: "Send B", type: "float", min: 0, max: 1, step: 0.05 },
    { key: "slot:muted", label: "Muted", type: "int", min: 0, max: 1, step: 1 },
    { key: "slot:soloed", label: "Soloed", type: "int", min: 0, max: 1, step: 1 },
    { key: "slot:receive_channel", label: "Recv Ch", type: "int", min: 0, max: 16, step: 1 },
    { key: "slot:forward_channel", label: "Fwd Ch", type: "int", min: -2, max: 15, step: 1 },  // -2 = passthrough, -1 = auto, 0-15 = ch 1-16
    { key: "slot:transpose", label: "Transpose", type: "int", min: -12, max: 12, step: 1 },
    { key: "midi_fx_pre_mode", label: "MIDI FX", type: "int", min: 0, max: 1, step: 1 },  // 0 = Post (slot synth only), 1 = Pre (also inject to Move native)
    { key: "mpe_mode", label: "MPE Mode", type: "int", min: 0, max: 1, step: 1 },
    { key: "lfo1", label: "LFO 1", type: "action" },
    { key: "lfo2", label: "LFO 2", type: "action" },
    { key: "save", label: "[Save]", type: "action" },  // Save slot preset (overwrite for existing)
    { key: "save_as", label: "[Save As]", type: "action" },  // Save as new preset
    { key: "delete", label: "[Delete]", type: "action" }  // Delete slot preset
];
let selectedChainSetting = 0;
let editingChainSettingValue = false;
let hierEditorReturnView = null;

/* LFO editor state — generic context drives slot or MFX LFO */
let lfoCtx = null;  /* Active LFO context: { lfoIdx, getParam, setParam, getTargetComponents, getTargetParams, title, returnView, returnAnnounce } */
let selectedLfoItem = 0;
let editingLfoValue = false;

const LFO_SHAPES = ["Sine", "Tri", "Saw", "Square", "S&H", "Swishy"];
const LFO_DIVISIONS = [
    "16bar", "15bar", "14bar", "13bar", "12bar", "11bar", "10bar", "9bar",
    "8bar", "7bar", "6bar", "5bar", "4bar", "3bar", "2bar",
    "1/1", "1/1T", "1/2", "1/2T", "1/4", "1/4T", "1/8", "1/8T",
    "1/16", "1/16T", "1/32", "1/32T"
];

/* Migration: old 14-entry division table index -> new 27-entry index.
 * Dotted divisions (1/4D, 1/8D) were removed; map to straight equivalent. */
const LFO_MIGRATE_14_TO_27 = [8, 12, 14, 15, 17, 19, 21, 23, 25, 20, 22, 24, 19, 21];

function migrateLfoDivisionIndex(idx, lfoConfig) {
    if (lfoConfig.division_table_version) return idx; /* already new format */
    if (idx >= 0 && idx < 14) return LFO_MIGRATE_14_TO_27[idx];
    return idx;
}

/* Restore a master FX LFO from a saved config object.
 * lfoIndex: 1 or 2, lfoConfig: parsed JSON config for this LFO. */
function restoreMasterFxLfo(lfoIndex, lfoConfig) {
    const pfx = "master_fx:lfo" + lfoIndex + ":";
    if (lfoConfig.target) shadow_set_param(0, pfx + "target", lfoConfig.target);
    if (lfoConfig.target_param) shadow_set_param(0, pfx + "target_param", lfoConfig.target_param);
    shadow_set_param(0, pfx + "shape", String(lfoConfig.shape || 0));
    shadow_set_param(0, pfx + "polarity", String(lfoConfig.polarity || 0));
    shadow_set_param(0, pfx + "sync", String(lfoConfig.sync || 0));
    shadow_set_param(0, pfx + "rate_hz", String(lfoConfig.rate_hz || 1.0));
    let rateDiv = Number.isFinite(Number(lfoConfig.rate_div))
        ? Number(lfoConfig.rate_div)
        : 15;
    rateDiv = migrateLfoDivisionIndex(rateDiv, lfoConfig);
    shadow_set_param(0, pfx + "rate_div", String(rateDiv));
    shadow_set_param(0, pfx + "depth", String(lfoConfig.depth || 0));
    shadow_set_param(0, pfx + "phase_offset", String(lfoConfig.phase_offset || 0));
    shadow_set_param(0, pfx + "enabled", String(lfoConfig.enabled || 0));
}

/* LFO target picker state */
let lfoTargetComponents = [];  /* Available components [{key, label}] */
let selectedLfoTargetComp = 0;
let lfoTargetParams = [];      /* Params for selected component [{key, label}] */
let selectedLfoTargetParam = 0;

/* Slot preset save state */
let pendingSaveName = "";
let overwriteTargetIndex = -1;
let confirmingOverwrite = false;
let confirmingDelete = false;
let confirmIndex = 0;
let overwriteFromKeyboard = false;  /* true if overwrite came from keyboard entry, false if from direct Save */
let showingNamePreview = false;     /* true when showing name preview with Edit/OK */
let namePreviewIndex = 0;           /* 0 = Edit, 1 = OK */

/* Master preset state */
let masterPresets = [];              // List of {name, index} from /presets_master/
let selectedMasterPresetIndex = 0;   // Index in picker (0 = [New])
let currentMasterPresetName = "";    // Name of loaded preset ("" if new/unsaved)
let inMasterPresetPicker = false;    // True when showing preset picker

/* Cached settings — written during save instead of reading from shim,
 * to avoid a race where the periodic autosave reads shim defaults before
 * loadMasterFxChainFromConfig() has restored the correct values. */
let cachedResampleBridgeMode = 0;
let cachedLinkAudioRouting = false;
let cachedLinkAudioPublish = false;
let cachedLatencyCompEnabled = false;
let systemLinkEnabled = null; /* null = not checked yet */

/* Master preset CRUD state (reuse pattern from slot presets) */
let masterPendingSaveName = "";
let masterOverwriteTargetIndex = -1;
let masterConfirmingOverwrite = false;
let masterConfirmingDelete = false;
let masterConfirmIndex = 0;
let masterOverwriteFromKeyboard = false;
let masterShowingNamePreview = false;
let masterNamePreviewIndex = 0;

/* Shift state - read from shim via shadow_get_shift_held() */
function isShiftHeld() {
    if (typeof shadow_get_shift_held === "function") {
        return shadow_get_shift_held() !== 0;
    }
    return false;
}

/* Component edit state (for Shift+Click editing) */
let editingComponentKey = "";    // "synth", "fx1", "fx2", "midiFx"
let editComponentPresetCount = 0;
let editComponentPreset = 0;
let editComponentPresetName = "";

/* Hierarchy editor state */
let hierEditorSlot = -1;
let hierEditorComponent = "";
let hierEditorHierarchy = null;
let hierEditorLevel = "root";
let hierEditorPath = [];          // breadcrumb path
let hierEditorChildIndex = -1;    // selected child index for child_prefix levels
let hierEditorChildCount = 0;     // number of child entries for child_prefix levels
let hierEditorChildLabel = "";    // label for child entries (e.g., "Tone")
let hierEditorParams = [];        // current level's params
let hierEditorKnobs = [];         // current level's knob-mapped params
let hierEditorAllParams = [];     // unfiltered current level params
let hierEditorAllKnobs = [];      // unfiltered current level knobs
let hierEditorSelectedIdx = 0;
let hierEditorEditMode = false;   // true when editing a param value
let hierEditorEditKey = "";       // full key currently being edited
let hierEditorEditValue = null;   // stable value during edit mode
let hierEditorChainParams = [];   // metadata from chain_params

/* wav_position view-local zoom state.
 * Storage keyed by:
 *   - view_group: "group:<slot>::<view_group>"  → shared by all sibling markers
 *   - else fullKey
 * Range: zoom 0..8 = 1× .. 256× viewport width. Pan auto-tracks the
 * active marker value (no separate pan field needed).
 * Cleared on hierarchy editor exit. */
const wavPositionZoomStates = new Map();
function getWavZoomStorageKey(slot, meta, fullKey) {
    if (meta && meta.view_group) return `group:${slot}::${meta.view_group}`;
    return fullKey;
}
function getWavZoomLevel(slot, meta, fullKey) {
    const st = wavPositionZoomStates.get(getWavZoomStorageKey(slot, meta, fullKey));
    return st ? st.zoom : 0;
}
function setWavZoomLevel(slot, meta, fullKey, zoom) {
    const k = getWavZoomStorageKey(slot, meta, fullKey);
    let z = Number(zoom);
    if (!Number.isFinite(z) || z < 0) z = 0;
    if (z > 8) z = 8;
    if (z <= 0.0001) {
        wavPositionZoomStates.delete(k);
        return 0;
    }
    wavPositionZoomStates.set(k, { zoom: z });
    return z;
}
/* Knob-engine accumulator state for the multi-marker zoom override (knob 8). */
const wavZoomKnobStates = new Map();
function getWavZoomKnobState(groupKey, currentZoom) {
    let st = wavZoomKnobStates.get(groupKey);
    if (!st) {
        st = knobInit(currentZoom);
        wavZoomKnobStates.set(groupKey, st);
    } else {
        st.value = currentZoom;
    }
    return st;
}
function clearWavZoomStates() {
    wavPositionZoomStates.clear();
    wavZoomKnobStates.clear();
}

/* Collect wav_position params in the current hierarchy level that declare
 * the given view_group. Returns ordered list of {key, fullKey, meta},
 * ordered as they appear in hierEditorParams (declaration order). */
function getWavViewGroupMembers(viewGroup) {
    if (!viewGroup) return [];
    const out = [];
    const seen = new Set();
    for (const p of hierEditorParams) {
        const key = (typeof p === "string") ? p : (p && p.key ? p.key : null);
        if (!key || seen.has(key)) continue;
        const meta = getParamMetadata(key);
        if (!meta || meta.ui_type !== "wav_position") continue;
        if (meta.view_group !== viewGroup) continue;
        seen.add(key);
        out.push({ key, fullKey: buildHierarchyParamKey(key), meta });
    }
    return out;
}

/* True when the user is currently inside a wav_position fullscreen editor. */
function isInWavPositionEditor() {
    if (view !== VIEWS.HIERARCHY_EDITOR) return false;
    if (!hierEditorEditMode) return false;
    const sel = getSelectedHierarchyEditableKey();
    if (!sel) return false;
    const meta = getParamMetadata(sel);
    return !!(meta && meta.ui_type === "wav_position");
}

/* Per-knob role while inside a wav_position editor (single or multi marker).
 *   { type: "zoom",   ... }    knobIndex === 7  → always the zoom knob
 *   { type: "marker", member } knobIndex < N    → group member (multi only)
 *   { type: "silent" }         multi-marker, other knob → swallowed
 *   null                       → not in editor, or single-marker non-zoom knob
 *                                (let normal flow handle it, with enum silencing). */
function getMultiMarkerKnobRole(knobIndex) {
    if (!isInWavPositionEditor()) return null;
    const sel = getSelectedHierarchyEditableKey();
    const selMeta = getParamMetadata(sel);
    const selFullKey = buildHierarchyParamKey(sel);
    const group = selMeta.view_group ? getWavViewGroupMembers(selMeta.view_group) : [];
    const isMulti = group.length > 1;

    /* Knob 8 zoom override is opt-in via enable_zoom. Modules without it
     * (MrDrums pad_start, REX slice points, etc.) keep their declared
     * knob 8 mapping. */
    if (knobIndex === 7 && selMeta.enable_zoom) {
        const anchor = isMulti
            ? group[0]
            : { key: sel, fullKey: selFullKey, meta: selMeta };
        return { type: "zoom", group, anchor };
    }
    /* Multi-marker knob remap is opt-in via view_group. */
    if (isMulti) {
        if (knobIndex >= 0 && knobIndex < group.length) {
            return { type: "marker", member: group[knobIndex], group };
        }
        return { type: "silent", group };
    }
    return null;
}

/* Set the multi-marker view's active marker to the given group member by
 * retargeting hierEditor selection state. */
function selectActiveWavMarker(member) {
    if (!member || !member.key) return;
    const idx = hierEditorParams.findIndex((p) => {
        const k = (typeof p === "string") ? p : (p && p.key ? p.key : null);
        return k === member.key;
    });
    if (idx < 0) return;
    if (hierEditorSelectedIdx === idx) return;
    hierEditorSelectedIdx = idx;
    hierEditorEditKey = member.fullKey;
    hierEditorEditValue = null;  /* force renderer to re-read the new marker's value */
    needsRedraw = true;
}

/* Knob state per fullKey for acceleration continuity across consecutive jog turns. */
const hierKnobStates = new Map();
function clearHierKnobStates() { hierKnobStates.clear(); }

/* Knob state per fullKey for the PHYSICAL knobs 1-8 (separate from jog edit mode). */
const physKnobStates = new Map();
function getPhysKnobState(fullKey, currentValue) {
    let st = physKnobStates.get(fullKey);
    if (!st) {
        st = knobInit(currentValue);
        physKnobStates.set(fullKey, st);
    } else {
        st.value = currentValue;
    }
    return st;
}
/* Master FX flag - when true, exit returns to MASTER_FX view instead of CHAIN_EDIT */
let hierEditorIsMasterFx = false;
let hierEditorMasterFxSlot = -1;      // Which Master FX slot (0-3) we're editing

/* Preset browser state (for preset_browser type levels) */
let hierEditorIsPresetLevel = false;  // true when current level is a preset browser
let hierEditorPresetCount = 0;
let hierEditorPresetIndex = 0;
let hierEditorPresetName = "";
let hierEditorPresetEditMode = false; // true when editing params within a preset browser level

/* Dynamic items level state (for items_param type levels) */
let hierEditorIsDynamicItems = false; // true when current level uses items_param
let hierEditorSelectParam = "";       // param to set when item selected
let hierEditorNavigateTo = "";        // level to navigate to after item selection (optional)

/* Filepath browser state (for chain_params type: filepath) */
let filepathBrowserState = null;

/* Knob-scroll accumulator for the filepath browser. The JOG stays 1:1 because
 * a jog detent is a deliberate click, while a knob detent is a fraction of a
 * twist. Reset when the browser opens. */
let filepathBrowserKnobAccum = 0;
const FILEPATH_BROWSER_KNOB_PER_STEP = 4;

/* Move the browser's highlight by `delta` entries.
 *
 * Shared by the jog and the knob so the live-preview arm and the announcement
 * cannot drift apart between the two inputs — a browser that scrolled on the
 * knob but did not audition or speak would be a different bug in the same
 * place. */
function filepathBrowserJog(delta) {
    if (!filepathBrowserState) return;
    moveFilepathBrowserSelection(filepathBrowserState, delta);
    armFilepathPreview(filepathBrowserState);
    const selected = filepathBrowserState.items[filepathBrowserState.selectedIndex];
    if (selected) announceMenuItem(selected.label || "File", "");
}
let filepathBrowserParamKey = "";
let canvasParamKey = "";
let canvasParamMeta = null;
let canvasRuntime = null;
let canvasTickCounter = 0;
const FILEPATH_BROWSER_FS = {
    readdir(path) {
        const entries = os.readdir(path) || [];
        if (Array.isArray(entries[0])) return entries[0];
        return Array.isArray(entries) ? entries : [];
    },
    stat(path) {
        return os.stat(path);
    }
};

const NOTE_NAMES = ["C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"];
const RATE_BASE_DENOMS = [2, 4, 8, 16, 32, 64];
const RATE_TRIPLET_BASE_DENOMS = [1, 2, 4, 8, 16, 32];
const RATE_BARS_SIMPLE = [16, 8, 4, 2, 1];
const RATE_BARS_EVERY = [...Array(16)].map((_, i) => 16 - i);
const WAV_PREVIEW_W = 120;
const WAV_PREVIEW_H = 7;
let wavDurationCache = {};
let wavPositionWaveformCache = { signature: "", path: "", points: [], error: "" };
let wavPositionWaveformErrorSignature = "";



function getMetaOption(meta, key, fallback) {
    if (!meta || typeof meta !== "object") return fallback;
    if (meta[key] !== undefined) return meta[key];
    if (meta.options && !Array.isArray(meta.options) &&
        typeof meta.options === "object" && meta.options[key] !== undefined) {
        return meta.options[key];
    }
    return fallback;
}

function normalizeParamType(value) {
    return String(value || "").toLowerCase();
}

function buildNoteParamMeta(meta) {
    const mode = String(getMetaOption(meta, "mode", "multi")).toLowerCase() === "single" ? "single" : "multi";
    const defaultMin = mode === "single" ? 0 : 0;
    const defaultMax = mode === "single" ? 11 : 127;
    let minNote = Math.max(0, Math.floor(parseMetaNumber(getMetaOption(meta, "min_note", meta.min), defaultMin)));
    let maxNote = Math.min(127, Math.floor(parseMetaNumber(getMetaOption(meta, "max_note", meta.max), defaultMax)));
    if (maxNote < minNote) {
        const tmp = minNote;
        minNote = maxNote;
        maxNote = tmp;
    }

    const options = [];
    const optionLabels = {};
    for (let note = minNote; note <= maxNote; note++) {
        const noteName = NOTE_NAMES[((note % 12) + 12) % 12];
        const octave = Math.floor(note / 12) - 1;
        const raw = String(note);
        const label = mode === "single" ? noteName : `${noteName}${octave}`;
        options.push(raw);
        optionLabels[raw] = label;
    }

    return {
        ...meta,
        type: "enum",
        options: options.length > 0 ? options : ["0"],
        option_labels: optionLabels,
        expanded_type: "note",
        mode
    };
}

function buildRateParamMeta(meta) {
    const includeBars = parseMetaBool(getMetaOption(meta, "include_bars", true));
    const includeTriplets = parseMetaBool(getMetaOption(meta, "include_triplets", true));
    const rawBarsMode = String(getMetaOption(meta, "bars_mode", "bars-every")).toLowerCase();
    let barsMode = rawBarsMode;
    if (barsMode === "pow2") barsMode = "bars-simple";   /* legacy alias */
    if (barsMode === "all") barsMode = "bars-every";     /* legacy alias */
    if (barsMode !== "bars-simple" && barsMode !== "bars-every") {
        barsMode = "bars-every";
    }

    const options = [];
    const pushRate = (val) => {
        if (options.indexOf(val) < 0) options.push(val);
    };

    if (includeBars) {
        const bars = barsMode === "bars-every" ? RATE_BARS_EVERY : RATE_BARS_SIMPLE;
        for (const count of bars) {
            /* 1 bar only appears from bar options, not base rate divisions. */
            if (count <= 1) pushRate("1 bar");
            else pushRate(`${count} bars`);
        }
    }

    if (includeTriplets && RATE_TRIPLET_BASE_DENOMS.indexOf(1) >= 0) {
        pushRate("1/1T");
    }

    for (const denom of RATE_BASE_DENOMS) {
        pushRate(`1/${denom}`);
        if (includeTriplets && RATE_TRIPLET_BASE_DENOMS.indexOf(denom) >= 0) {
            pushRate(`1/${denom}T`);
        }
    }

    if (options.length === 0) {
        options.push("1/4");
    }

    return {
        ...meta,
        type: "enum",
        options,
        bars_mode: barsMode,
        expanded_type: "rate"
    };
}

function buildWavPositionParamMeta(meta) {
    const displayUnitRaw = String(getMetaOption(meta, "display_unit", "percent")).toLowerCase();
    const displayUnit = (displayUnitRaw === "ms" || displayUnitRaw === "sec" || displayUnitRaw === "s")
        ? displayUnitRaw : "percent";
    const modeRaw = String(getMetaOption(meta, "mode", "position")).toLowerCase();
    const mode = (modeRaw === "trim_front" || modeRaw === "start")
        ? "start"
        : ((modeRaw === "trim_end" || modeRaw === "end") ? "end" : "position");
    const defaultMax = 1;
    const min = parseMetaNumber(getMetaOption(meta, "min", 0), 0);
    const max = parseMetaNumber(getMetaOption(meta, "max", defaultMax), defaultMax);
    const defaultStep = displayUnit === "ms" ? 1 : 0.01;
    const step = parseMetaNumber(getMetaOption(meta, "step", defaultStep), defaultStep);
    const shiftMultiplierRaw = parseMetaNumber(
        getMetaOption(
            meta,
            "shift_increment_multiplier",
            getMetaOption(meta, "shift_step_multiplier", 0.1)
        ),
        0.1
    );
    const shiftMultiplier = (Number.isFinite(shiftMultiplierRaw) && shiftMultiplierRaw > 0)
        ? shiftMultiplierRaw
        : 0.1;
    const filepathParam = String(getMetaOption(meta, "filepath_param", "") || "");
    const enableZoom = parseMetaBool(getMetaOption(meta, "enable_zoom", false));
    const viewGroup = String(getMetaOption(meta, "view_group", "") || "");
    const markerLabel = String(getMetaOption(meta, "marker_label", "") || "");
    return {
        ...meta,
        type: "float",
        min,
        max,
        step,
        shift_increment_multiplier: shiftMultiplier,
        ui_type: "wav_position",
        display_unit: displayUnit,
        wav_mode: mode,
        filepath_param: filepathParam,
        enable_zoom: enableZoom,
        view_group: viewGroup,
        marker_label: markerLabel,
        expanded_type: "wav_position"
    };
}

function buildCanvasParamMeta(meta) {
    const displayTypeRaw = String(getMetaOption(meta, "display_value_type", "string")).toLowerCase();
    const displayValueType = (displayTypeRaw === "percent" || displayTypeRaw === "float" ||
        displayTypeRaw === "int") ? displayTypeRaw : "string";
    const showFooter = parseMetaBool(
        getMetaOption(meta, "show_footer", getMetaOption(meta, "showfooter", true))
    );
    const showValue = parseMetaBool(
        getMetaOption(meta, "show_value", getMetaOption(meta, "showvalue", true))
    );
    return {
        ...meta,
        type: "canvas",
        display_value_type: displayValueType,
        show_footer: showFooter,
        show_value: showValue,
        expanded_type: "canvas"
    };
}

function normalizeExpandedParamMeta(key, meta) {
    const resolved = getDynamicPickerMeta(key, meta);
    if (!resolved || typeof resolved !== "object") return resolved;
    const type = normalizeParamType(resolved.type);
    if (type === "note") return buildNoteParamMeta(resolved);
    if (type === "rate") return buildRateParamMeta(resolved);
    if (type === "wav_position") return buildWavPositionParamMeta(resolved);
    if (type === "canvas") return buildCanvasParamMeta(resolved);
    return resolved;
}

function formatMetaOptionValue(meta, rawValue) {
    if (!meta) return rawValue;
    const lookup = String(rawValue);
    /* Try option_labels map first (key → display label) */
    if (meta.option_labels && typeof meta.option_labels === "object") {
        if (Object.prototype.hasOwnProperty.call(meta.option_labels, lookup)) {
            return meta.option_labels[lookup];
        }
    }
    if (Array.isArray(meta.options)) {
        /* If the plugin returned an option label as-is (e.g. "1/8"), keep it.
         * parseInt would otherwise stop at the first non-digit and resolve
         * fraction strings like "1/4" / "1/8" / "1/16" all to index 1. */
        if (meta.options.indexOf(lookup) >= 0) {
            return lookup;
        }
        /* Plugin returned a numeric index like "7". Use Number() rather than
         * parseInt() so trailing non-numeric characters disqualify the value. */
        const num = Number(lookup);
        if (Number.isFinite(num)) {
            const idx = Math.round(num);
            if (idx >= 0 && idx < meta.options.length) {
                return meta.options[idx];
            }
        }
    }
    return rawValue;
}

function formatWavPositionDisplayValue(rawValue, meta) {
    const num = Number(rawValue);
    if (!Number.isFinite(num)) return rawValue;
    const unit = String(meta && meta.display_unit || "percent").toLowerCase();
    if (unit === "ms") return `${Math.round(num)} ms`;
    if (unit === "sec" || unit === "s") return `${num.toFixed(3)} s`;

    const min = parseMetaNumber(meta && meta.min, 0);
    const max = parseMetaNumber(meta && meta.max, 1);
    const span = max - min;
    if (span <= 0) return "0%";
    const pct = Math.max(0, Math.min(100, Math.round(((num - min) / span) * 100)));
    return `${pct}%`;
}

function formatCanvasDisplayValue(rawValue, meta) {
    const mode = String(meta && meta.display_value_type || "string").toLowerCase();
    if (mode === "string") return String(rawValue || "");
    const num = Number(rawValue);
    if (!Number.isFinite(num)) return String(rawValue || "");
    if (mode === "int") return String(Math.round(num));
    if (mode === "percent") {
        const min = parseMetaNumber(meta && meta.min, 0);
        const max = parseMetaNumber(meta && meta.max, 1);
        const span = max - min;
        if (span <= 0) return "0%";
        return `${Math.max(0, Math.min(100, Math.round(((num - min) / span) * 100)))}%`;
    }
    return num.toFixed(2);
}



/* ⭐ THE RULE MOVED TO shared/param_pages/visibility.mjs (2026-08-31), and this
 * is now the shadow UI binding its own reads to it. It was duplicated in
 * dAVEBOx for a session because a module cannot import from `shadow/`; the fix
 * was to move the decision somewhere both consumers reach, not to keep two
 * copies honest with a test.
 *
 * The four helpers this file still uses elsewhere (parseMetaBool and friends)
 * come from there too now, so there is exactly one definition of each. */
function evaluateVisibilityConditionForContext(slot, componentPrefix, condition, levelDef, childIndex, read) {
    return evaluateVisibility({
        prefix: componentPrefix,
        getParam: (fullKey) => (typeof read === "function") ? read(slot, fullKey) : getSlotParam(slot, fullKey),
        childIndexOf: () => childIndex,
    }, condition, levelDef);
}

/* A short-lived read cache for the grid's visibility conditions: a miss in the
 * controller's own values goes to ONE blocking read per key per window, not
 * one per re-plan (upstream #427's getSlotParamCached; a re-plan follows every
 * detent of a gating knob and a blocking read per condition froze the OLED). */
const VIS_CACHE_TTL_MS = 250;
const visReadCache = new Map();
/* The LISTED key behind a resolved visibility key: the level's param whose
 * normalised, per-instance form is `fullKey` (upstream #440's invert, in this
 * fork's shape -- the fork has no separate generic-key table, so the invert
 * walks the level's own list through the same normaliser the resolve used).
 * Falls back to the prefix-stripped key, which is right for a level with no
 * children. */
function gridListedKeyFor(levelDef, childIdx, prefix, fullKey) {
    const params = (levelDef && Array.isArray(levelDef.params)) ? levelDef.params : [];
    for (const p of params) {
        const k = extractHierarchyParamKey(p);
        if (k && normalizeVisibilityConditionKey(prefix, levelDef, childIdx, k) === fullKey) return k;
    }
    return (prefix && fullKey.startsWith(`${prefix}:`)) ? fullKey.slice(prefix.length + 1) : fullKey;
}
function getSlotParamCached(slot, key, tag) {
    const id = (tag || "") + "|" + slot + "|" + key;
    const now = Date.now();
    const hit = visReadCache.get(id);
    if (hit && (now - hit.at) < VIS_CACHE_TTL_MS) return hit.v;
    const v = getSlotParam(slot, key);
    visReadCache.set(id, { v, at: now });
    if (visReadCache.size > 512) visReadCache.clear();
    return v;
}
function evaluateVisibilityCondition(condition, levelDef) {
    /* ⚠ THE KNOB GRID IS A CALLER TOO (upstream #427, 2026-09-06): the
     * controller's `visible` hook lands here, and the grid keeps its OWN slot
     * and component — enterParamPages never sets hierEditor*. Read against
     * the list editor's identity, every condition on the grid resolved on a
     * stale or -1 slot, got null and FAILED OPEN: a level meant to collapse
     * to the armed type's cells showed all of them. On the grid, the grid's
     * identity is the context, per-instance keys through its child index by
     * level NAME, cache-first reads. */
    /* `paramPagesEntering()` covers the first plan, which happens inside
     * enterParamPages BEFORE the view flips -- without it the grid's very
     * first page set resolves every condition against the list editor's slot
     * and fails open. The view test still carries every later re-plan, and
     * still keeps the list editor out: a controller can outlive a hand-off to
     * the hierarchy editor, and that screen must keep its own context. */
    if ((view === VIEWS.PARAM_PAGES || paramPagesEntering()) && paramPagesActive()) {
        const comp = paramPagesComponent();
        const gslot = paramPagesSlot();
        const gridPrefix = getComponentParamPrefix(comp);
        const lvlName = paramPagesLevelNameOf(levelDef);
        const childIdx = lvlName ? paramPagesChildIndex(lvlName) : -1;
        const read = (s, k) => {
            /*
             * ...and the cache is asked with the LISTED key, never the one
             * that arrived (upstream #440).
             *
             * `k` has been through normalizeVisibilityConditionKey, so on a
             * child level it is CONCRETE ("pad3_type"), while the controller
             * keys its values by what the level LISTS ("type"). Asking with
             * the concrete key missed every single time, so a per-instance
             * condition never hit the cache and paid the blocking read this
             * branch is here to avoid -- silent, because a miss still answers
             * CORRECTLY, only slowly. The invert uses the same level and index
             * as the resolve did, so the value it finds belongs to the
             * instance the grid is showing. */
            const held = paramPagesCachedValue(gridListedKeyFor(levelDef, childIdx, gridPrefix, k));
            if (held !== undefined) return held;
            return getSlotParamCached(s, k, `grid:${s}:${comp}`);
        };
        return evaluateVisibilityConditionForContext(
            gslot, gridPrefix, condition, levelDef, childIdx, read);
    }
    const prefix = getComponentParamPrefix(hierEditorComponent);
    return evaluateVisibilityConditionForContext(
        hierEditorSlot,
        prefix,
        condition,
        levelDef,
        hierEditorChildIndex
    );
}

function extractHierarchyParamKey(param) {
    if (typeof param === "string") return param;
    if (param && typeof param === "object" && param.key) return param.key;
    return "";
}

function filterHierarchyParamsByVisibility(levelDef, params) {
    if (!Array.isArray(params)) return [];
    if (!levelDef || hierEditorSlot < 0) return [...params];

    const levels = hierEditorHierarchy && hierEditorHierarchy.levels ? hierEditorHierarchy.levels : {};
    return params.filter((param) => {
        if (!param || typeof param !== "object") return true;
        if (param.visible_if && !evaluateVisibilityCondition(param.visible_if, levelDef)) return false;
        if (param.level && levels && levels[param.level] && levels[param.level].visible_if) {
            return evaluateVisibilityCondition(levels[param.level].visible_if, levels[param.level]);
        }
        return true;
    });
}

function applyHierarchyVisibilityFilters(levelDef) {
    if (levelDef && levelDef.visible_if && !evaluateVisibilityCondition(levelDef.visible_if, levelDef)) {
        hierEditorParams = [];
        hierEditorKnobs = [];
        hierEditorSelectedIdx = 0;
        return;
    }

    if (Array.isArray(hierEditorAllParams) && hierEditorAllParams.length > 0 && levelDef) {
        hierEditorParams = filterHierarchyParamsByVisibility(levelDef, hierEditorAllParams);
    } else if (Array.isArray(hierEditorAllParams)) {
        hierEditorParams = [...hierEditorAllParams];
    } else {
        hierEditorParams = [];
    }

    if (Array.isArray(hierEditorAllKnobs) && hierEditorAllKnobs.length > 0) {
        /* ⭐ A knob is dropped ONLY when its OWN param is hidden by a
         * `visible_if` that currently evaluates false. A knob whose key this
         * level does not list at all is none of the list's business.
         *
         * ⚠ The rule used to be the other way round — keep only the knobs whose
         * key appears among the VISIBLE params, unless that set was empty, in
         * which case keep all of them. That is right for a level that lists
         * every one of its knobs, and wrong for every other shape: a menu-root
         * or page-select level declares the knobs for the page it fronts while
         * listing only nav links plus, very often, ONE ordinary param. That one
         * param was enough to make the set non-empty, so the "only nav links"
         * escape hatch never fired and all the other knobs were stripped —
         * the level's knobs went dead with nothing logged.
         *
         * Injected rows (the swap action, the module level) are not the level's
         * own params, so they can never hide a knob. */
        const shownKeys = new Set(
            hierEditorParams.map(extractHierarchyParamKey).filter(k => k)
        );
        const hiddenKeys = new Set();
        if (Array.isArray(hierEditorAllParams)) {
            for (const param of hierEditorAllParams) {
                const k = extractHierarchyParamKey(param);
                if (!k || k === SWAP_MODULE_ACTION || k === MODULE_LEVEL_KEY) continue;
                if (!shownKeys.has(k)) hiddenKeys.add(k);
            }
        }
        hierEditorKnobs = (hiddenKeys.size === 0)
            ? [...hierEditorAllKnobs]
            : hierEditorAllKnobs.filter(k => !hiddenKeys.has(k));
    } else {
        hierEditorKnobs = [];
    }

    if (hierEditorParams.length === 0) {
        hierEditorSelectedIdx = 0;
    } else if (hierEditorSelectedIdx >= hierEditorParams.length) {
        hierEditorSelectedIdx = hierEditorParams.length - 1;
    } else if (hierEditorSelectedIdx < 0) {
        hierEditorSelectedIdx = 0;
    }
}

function refreshHierarchyVisibility() {
    const levelDef = getHierarchyLevelDef();
    applyHierarchyVisibilityFilters(levelDef);
    invalidateKnobContextCache();
}

/* How the filepath browser reads and writes a parameter in the hierarchy
 * editor. The whole of the browser's behaviour — the live audition, the
 * module's browser_hooks, and putting back what a cancel borrowed — lives in
 * the shared library now; this object is the only part that is the host's own.
 *
 * ⚠ `hierEditorSlot` is read AT CALL TIME, never captured when the browser
 * opens: a browser can outlive the slot it was opened on, and a write that went
 * to the captured slot would land an edit on a chain the user never opened. */
const FILEPATH_BROWSER_PARAM_IO = {
    getParam(key) {
        return getSlotParam(hierEditorSlot, key);
    },
    setParam(key, value) {
        return setSlotParam(hierEditorSlot, key, value);
    }
};

/* Loaded module UI state */
let loadedModuleUi = null;       // The chain_ui object from loaded module
let loadedModuleSlot = -1;       // Which slot the module UI is for
let loadedModuleComponent = "";  // "synth", "fx1", "fx2"
let moduleUiLoadError = false;   // True if load failed

/* Asset warning overlay state */
let warningActive = false;  // True when showing warning overlay
let warningTitle = "";      // Warning overlay title
let warningLines = [];      // Wrapped warning message lines
let warningShownForSlots = new Set();  // Track which chain slots have shown warnings
let warningShownForMidiFxSlots = new Set();  // Track which slots have shown MIDI FX warnings
let warningShownForMasterFx = new Set();  // Track which Master FX slots have shown warnings

const MODULES_ROOT = "/data/UserData/schwung/modules";

/* Find UI path for a module - tries ui_chain.js first, then ui.js */
function getModuleUiPath(moduleId) {
    if (!moduleId) return null;

    /* Helper to check a directory for UI files */
    function checkDir(moduleDir) {
        /* First try ui_chain.js (preferred - uses chain_ui pattern) */
        let uiPath = `${moduleDir}/ui_chain.js`;

        /* Try to read module.json for custom ui_chain path */
        try {
            const moduleJsonStr = std.loadFile(`${moduleDir}/module.json`);
            if (moduleJsonStr) {
                const match = moduleJsonStr.match(/"ui_chain"\s*:\s*"([^"]+)"/);
                if (match && match[1]) {
                    uiPath = `${moduleDir}/${match[1]}`;
                }
            }
        } catch (e) {
            /* No module.json or can't read it */
        }

        /* Check if ui_chain.js exists */
        try {
            const stat = os.stat(uiPath);
            if (stat && stat[1] === 0) {
                return uiPath;
            }
        } catch (e) {
            /* File doesn't exist */
        }

        /* Fall back to ui.js (standard module UI) */
        uiPath = `${moduleDir}/ui.js`;
        try {
            const stat = os.stat(uiPath);
            if (stat && stat[1] === 0) {
                return uiPath;
            }
        } catch (e) {
            /* File doesn't exist */
        }

        return null;
    }

    /* Check locations in order */
    const searchDirs = [
        `${MODULES_ROOT}/${moduleId}`,                      /* Top-level modules */
        `${MODULES_ROOT}/sound_generators/${moduleId}`,     /* Sound generators */
        `${MODULES_ROOT}/audio_fx/${moduleId}`,             /* Audio FX */
        `${MODULES_ROOT}/midi_fx/${moduleId}`,              /* MIDI FX */
        `${MODULES_ROOT}/utilities/${moduleId}`,            /* Utilities */
        `${MODULES_ROOT}/other/${moduleId}`                 /* Other/unspecified */
    ];

    for (const dir of searchDirs) {
        const result = checkDir(dir);
        if (result) return result;
    }

    return null;
}

/* Convert component key to DSP param prefix (midiFx -> midi_fx1) */
function getComponentParamPrefix(componentKey) {
    return componentKey === "midiFx" ? "midi_fx1" : componentKey;
}

/* Set up shims for host_module_get_param and host_module_set_param
 * These route to the correct slot and component in shadow mode */
function setupModuleParamShims(slot, componentKey) {
    /* Cache the real host APIs on first install so co-run can swap them
     * back around active-tool callbacks. */
    if (!paramShimsInstalled) {
        originalHostGetParam = globalThis.host_module_get_param;
        originalHostSetParam = globalThis.host_module_set_param;
        paramShimsInstalled = true;
    }
    const prefix = getComponentParamPrefix(componentKey);

    globalThis.host_module_get_param = function(key) {
        return getSlotParam(slot, `${prefix}:${key}`);
    };

    globalThis.host_module_set_param = function(key, value) {
        return setSlotParam(slot, `${prefix}:${key}`, value);
    };

    globalThis.host_swap_module = function() {
        const compIndex = CHAIN_COMPONENTS.findIndex(c => c.key === componentKey);
        if (compIndex >= 0) {
            unloadModuleUi();
            enterComponentSelect(slot, compIndex);
        }
    };

    globalThis.host_open_file_in_tool = function(filePath, toolId) {
        if (!filePath || !toolId) return false;
        /* Hidden-inclusive, uncached — same reasoning as the open_tool_cmd
         * handler: an explicit tool_id is a direct request, not browsing. */
        const tool = scanForToolModules(true).find(t => t.id === toolId);
        if (!tool) {
            debugLog("host_open_file_in_tool: tool not found: " + toolId);
            return false;
        }
        debugLog("host_open_file_in_tool: opening " + filePath + " in " + toolId);
        unloadModuleUi();
        startInteractiveTool(tool, filePath);
        return true;
    };
}

/* Clear the param shims */
function clearModuleParamShims() {
    /* Restore the real host APIs we cached on first shim install. */
    if (paramShimsInstalled) {
        if (originalHostGetParam) globalThis.host_module_get_param = originalHostGetParam;
        else delete globalThis.host_module_get_param;
        if (originalHostSetParam) globalThis.host_module_set_param = originalHostSetParam;
        else delete globalThis.host_module_set_param;
        paramShimsInstalled = false;
    } else {
        delete globalThis.host_module_get_param;
        delete globalThis.host_module_set_param;
    }
    /* ONLY what setupModuleParamShims installed. This used to also delete
     * host_module_set_param_blocking, host_exit_module and
     * host_suspend_overtake — bindings the TOOL lifecycle owns
     * (loadOvertakeModule installs them; the exit paths delete them) — so
     * closing a chain-component editor mid-session killed the live tool's
     * suspend/exit API. Behind the old typeof gates that was a SILENT no-op
     * (Back-hold suspend "just flashed the LEDs", hardware 2026-08-09);
     * after the P4b de-gate it surfaced as the ReferenceError that led
     * here. A lifecycle binding must only ever be deleted by the lifecycle
     * that installed it. */
    delete globalThis.host_swap_module;
    delete globalThis.host_open_file_in_tool;
}

/* Run a tool callback (tick / onMidiMessageInternal) with the real host
 * APIs restored. While chain-editor shims are installed, every direct
 * reference to globalThis.host_module_get_param / _set_param goes to
 * the chain slot DSP — wrong for the active tool. This swap-and-restore
 * keeps the tool talking to its own DSP. */
function runToolCallback(fn) {
    if (!paramShimsInstalled) {
        return fn();
    }
    const shimGet = globalThis.host_module_get_param;
    const shimSet = globalThis.host_module_set_param;
    if (originalHostGetParam) globalThis.host_module_get_param = originalHostGetParam;
    if (originalHostSetParam) globalThis.host_module_set_param = originalHostSetParam;
    try {
        return fn();
    } finally {
        globalThis.host_module_get_param = shimGet;
        globalThis.host_module_set_param = shimSet;
    }
}

/* Load a module's UI for editing */
function loadModuleUi(slot, componentKey, moduleId) {
    /* CO-RUN refuse: loading a chain module's UI overwrites globalThis.tick
     * (and onMidiMessageInternal), which silences the active tool. The caller
     * (enterComponentEditFallback) falls back to the simple preset browser
     * when this returns false — that path doesn't touch globals. */
    if (coRunUiActive()) {
        moduleUiLoadError = true;
        return false;
    }
    const uiPath = getModuleUiPath(moduleId);
    if (!uiPath) {
        moduleUiLoadError = true;
        return false;
    }

    /* Clear any previous chain_ui */
    globalThis.chain_ui = null;

    /* Set up param shims before loading */
    setupModuleParamShims(slot, componentKey);

    /* Load the UI module */
    if (typeof shadow_load_ui_module !== "function") {
        moduleUiLoadError = true;
        clearModuleParamShims();
        return false;
    }

    /* Save current globals before loading - module may overwrite them */
    const savedInit = globalThis.init;
    const savedTick = globalThis.tick;
    const savedMidi = globalThis.onMidiMessageInternal;

    const ok = shadow_load_ui_module(uiPath);
    if (!ok) {
        moduleUiLoadError = true;
        clearModuleParamShims();
        /* Restore globals in case partial load modified them */
        globalThis.init = savedInit;
        globalThis.tick = savedTick;
        globalThis.onMidiMessageInternal = savedMidi;
        return false;
    }

    /* Check if module used chain_ui pattern (preferred) */
    if (globalThis.chain_ui) {
        loadedModuleUi = globalThis.chain_ui;
    } else {
        /* Module used standard globals - wrap them in chain_ui object */
        loadedModuleUi = {
            init: (globalThis.init !== savedInit) ? globalThis.init : null,
            tick: (globalThis.tick !== savedTick) ? globalThis.tick : null,
            onMidiMessageInternal: (globalThis.onMidiMessageInternal !== savedMidi) ? globalThis.onMidiMessageInternal : null
        };

        /* Restore shadow UI's globals */
        globalThis.init = savedInit;
        globalThis.tick = savedTick;
        globalThis.onMidiMessageInternal = savedMidi;
    }

    /* Verify we got something useful */
    if (!loadedModuleUi || (!loadedModuleUi.tick && !loadedModuleUi.init && !loadedModuleUi.onMidiMessageInternal)) {
        moduleUiLoadError = true;
        clearModuleParamShims();
        loadedModuleUi = null;
        return false;
    }

    loadedModuleSlot = slot;
    loadedModuleComponent = componentKey;
    moduleUiLoadError = false;

    /* Call init if available */
    if (loadedModuleUi.init) {
        loadedModuleUi.init();
    }

    return true;
}

/* Unload the current module UI */
function unloadModuleUi() {
    loadedModuleUi = null;
    loadedModuleSlot = -1;
    loadedModuleComponent = "";
    moduleUiLoadError = false;
    globalThis.chain_ui = null;
    clearModuleParamShims();
    /*
     * Lower the pad block the module may have raised.
     *
     * A module takes the pads with host_pad_block(1) and lowers them from its
     * own tick, which this host calls from ONE place -- inside the module-edit
     * view's draw. So every exit that stops that draw stops the only thing
     * that could lower the flag. The shim now covers the exits that close the
     * shadow display; this covers the ones that do NOT -- moving to another
     * slot, Tools, Global Settings -- where the display stays up and the shim
     * edge never fires.
     *
     * Unconditional, and cheap: the flag is a byte, the module that owned it
     * is being dropped on the line above, and whoever wants the pads next
     * raises it on the way in. Nothing is owed on the drop -- what was
     * withheld is a pad note, so the worst case is an unmatched note-off.
     */
    if (typeof host_pad_block === "function") host_pad_block(0);
}

/* Check for synth error in a slot and show warning if found */
function checkAndShowSynthError(slotIndex) {
    const synthError = readComponentError((k) => getSlotParam(slotIndex, k), "synth");
    if (synthError) {
        const synthName = getSlotParam(slotIndex, "synth:name") || "Synth";
        warningTitle = `${synthName} Warning`;
        warningLines = wrapText(synthError, 18);
        warningActive = true;
        /* Announce the error */
        announce(`${warningTitle}: ${synthError}`);
        needsRedraw = true;
        return true;
    }
    return false;
}

/* Check for MIDI FX warning in a slot and show warning if found */
function checkAndShowMidiFxError(slotIndex) {
    const midiFxError = readComponentError((k) => getSlotParam(slotIndex, k), "midi_fx1");
    if (midiFxError) {
        const midiFxName = getSlotParam(slotIndex, "midi_fx1:name") || "MIDI FX";
        warningTitle = `${midiFxName} Warning`;
        warningLines = wrapText(midiFxError, 18);
        warningActive = true;
        announce(`${warningTitle}: ${midiFxError}`);
        needsRedraw = true;
        return true;
    }
    return false;
}

/* Check for Master FX error in a slot and show warning if found */
function checkAndShowMasterFxError(fxSlot) {
    /* fxSlot is 0-3 for the 4 Master FX slots */
    const fxNum = fxSlot + 1;  /* fx1, fx2, fx3, fx4 */
    const fxError = getMasterFxParam(fxSlot, "error");
    if (fxError && fxError.length > 0) {
        const fxName = getMasterFxParam(fxSlot, "name") || `FX ${fxNum}`;
        warningTitle = `${fxName} Warning`;
        warningLines = wrapText(fxError, 18);
        warningActive = true;
        /* Announce the error */
        announce(`${warningTitle}: ${fxError}`);
        needsRedraw = true;
        return true;
    }
    return false;
}

/* Show the warning overlay with a title and wrapped message */
function showWarning(title, message) {
    warningTitle = title;
    warningLines = wrapText(message, 18);
    warningActive = true;
    announce(`${title}: ${message}`);
    needsRedraw = true;
}

/* Dismiss asset warning overlay */
function dismissWarning() {
    warningActive = false;
    warningTitle = "";
    warningLines = [];
    needsRedraw = true;
}

/* Initialize chain configs for all slots */
function initChainConfigs() {
    chainConfigs = [];
    chainConfigFresh = [];
    lastSlotModuleSignatures = [];
    for (let i = 0; i < SHADOW_UI_SLOTS; i++) {
        chainConfigs.push(createEmptyChainConfig());
        chainConfigFresh.push(false);
        lastSlotModuleSignatures.push("");
    }
}

/*
 * Whether a slot's cached chain config is known to still describe the DSP.
 *
 * drawChainEdit used to call loadChainConfigFromSlot on EVERY FRAME, which is
 * `3 + <chain length>` IPC round trips at ~2.8ms each — about 7 reads (~20ms)
 * on this fork's 4-FX chain, against a 16.67ms frame, on the screen you pass
 * through to reach every other one.
 *
 * A frame is the wrong cadence for a question whose answer only changes when
 * somebody edits the chain. Two mechanisms keep the cache honest, and they are
 * deliberately not the same one:
 *
 * - The user's own edits mark it stale HERE, at the point that writes the
 *   model (applyComponentSelection is the only place in this file that
 *   assigns chainConfigs[selectedSlot] outside the loader itself).
 * - Everything else — a patch restore, a set load, the shim loading a slot
 *   underneath us — is caught by the periodic refreshSlotModuleSignature,
 *   which already reloads on a changed signature. That is the pre-existing
 *   self-heal; this does not compete with it, it just stops asking the same
 *   question sixty times a second in between.
 *
 * A signature cannot be the invalidator for the first kind, and neither can
 * object identity: a picker swap mutates the config IN PLACE.
 */
let chainConfigFresh = [];

/** The cached chain config is no longer known to match the DSP. */
function invalidateChainConfig(slotIndex) {
    if (slotIndex === undefined) chainConfigFresh = [];
    else chainConfigFresh[slotIndex] = false;
}

/** The slot's chain config, reloading from the DSP only if it went stale. */
function ensureChainConfigFresh(slotIndex) {
    if (chainConfigFresh[slotIndex]) {
        return chainConfigs[slotIndex] || createEmptyChainConfig();
    }
    return loadChainConfigFromSlot(slotIndex);
}

/* Load chain config from current patch info */
/* `knownIds` (optional): the slot's module ids as readSlotModuleIds returned
 * them, when the caller has just read them — a reload then costs no reads. */
function loadChainConfigFromSlot(slotIndex, knownIds) {
    const cfg = chainConfigs[slotIndex] || createEmptyChainConfig();

    /* Read current patch configuration from DSP
     * Note: get_param uses underscores (synth_module), set_param uses colons (synth:module) */
    const ids = knownIds || readSlotModuleIds(slotIndex);
    const synthModule = ids.synth_module;
    const midiFxModule = ids.midi_fx1_module;
    const fx1Module = ids.fx1_module;
    const fx2Module = ids.fx2_module;
    const fx3Module = ids.fx3_module;
    const fx4Module = ids.fx4_module;

    const oldFx1 = cfg.fx1 ? cfg.fx1.module : null;
    const oldFx2 = cfg.fx2 ? cfg.fx2.module : null;
    const oldFx3 = cfg.fx3 ? cfg.fx3.module : null;
    const oldFx4 = cfg.fx4 ? cfg.fx4.module : null;

    cfg.synth = synthModule && synthModule !== "" ? { module: synthModule.toLowerCase(), params: {} } : null;
    cfg.midiFx = midiFxModule && midiFxModule !== "" ? { module: midiFxModule.toLowerCase(), params: {} } : null;
    cfg.fx1 = fx1Module && fx1Module !== "" ? { module: fx1Module.toLowerCase(), params: {} } : null;
    cfg.fx2 = fx2Module && fx2Module !== "" ? { module: fx2Module.toLowerCase(), params: {} } : null;
    cfg.fx3 = fx3Module && fx3Module !== "" ? { module: fx3Module.toLowerCase(), params: {} } : null;
    cfg.fx4 = fx4Module && fx4Module !== "" ? { module: fx4Module.toLowerCase(), params: {} } : null;

    const newFx1 = cfg.fx1 ? cfg.fx1.module : null;
    const newFx2 = cfg.fx2 ? cfg.fx2.module : null;
    const newFx3 = cfg.fx3 ? cfg.fx3.module : null;
    const newFx4 = cfg.fx4 ? cfg.fx4.module : null;
    if (newFx1 !== oldFx1) delete fxDisplayNameCache[`${slotIndex}:fx1`];
    if (newFx2 !== oldFx2) delete fxDisplayNameCache[`${slotIndex}:fx2`];
    if (newFx3 !== oldFx3) delete fxDisplayNameCache[`${slotIndex}:fx3`];
    if (newFx4 !== oldFx4) delete fxDisplayNameCache[`${slotIndex}:fx4`];

    chainConfigs[slotIndex] = cfg;
    /* This IS the reload every other path invalidates towards, so the slot is
     * clean by definition once it returns. */
    chainConfigFresh[slotIndex] = true;
    return cfg;
}

/* Build a signature of module IDs for a slot to detect changes */
const SLOT_MODULE_SIGNATURE_KEYS = ["synth_module", "midi_fx1_module", "fx1_module",
                                    "fx2_module", "fx3_module", "fx4_module"];
function slotModuleSignatureOf(read) {
    return SLOT_MODULE_SIGNATURE_KEYS.map((k) => read(k) || "").join("|");
}
/* A slot's six module ids, { key: id }, in ONE bulk round trip; per key only
 * when the bulk read fails. A project switch reads every slot's ids twice
 * (signature, then the reload when it changed) — measured on the Move as ~100
 * single round trips inside one ~1 s tick. A failed read is "" either way, as
 * getSlotParamsBulk answers, which every caller already treats as empty. */
function readSlotModuleIds(slotIndex) {
    const bulk = getSlotParamsBulk(slotIndex, SLOT_MODULE_SIGNATURE_KEYS);
    if (bulk) return bulk;
    const out = {};
    for (const k of SLOT_MODULE_SIGNATURE_KEYS) out[k] = getSlotParam(slotIndex, k) || "";
    return out;
}
function getSlotModuleSignature(slotIndex) {
    const ids = readSlotModuleIds(slotIndex);
    return slotModuleSignatureOf((k) => ids[k]);
}

/* Refresh module signature for a slot and invalidate knob cache on changes.
 * `knownSignature` (optional): a signature the caller has JUST read, so the
 * six round-trips are not paid twice (the autosave reads it in its bulk). */
function refreshSlotModuleSignature(slotIndex, knownSignature) {
    if (slotIndex < 0 || slotIndex >= SHADOW_UI_SLOTS) return false;
    let ids = null;
    let signature = knownSignature;
    if (typeof signature !== "string") {
        ids = readSlotModuleIds(slotIndex);
        signature = slotModuleSignatureOf((k) => ids[k]);
    }
    noteSlotSeen(slotIndex, signature);
    if (signature !== lastSlotModuleSignatures[slotIndex]) {
        lastSlotModuleSignatures[slotIndex] = signature;
        invalidateFeedbackModuleCache();
        loadChainConfigFromSlot(slotIndex, ids);   /* reuses the ids just read */
        invalidateKnobContextCache();
        needsRedraw = true;
        return true;
    }
    return false;
}

/* Cache a module's abbreviation — and its NAME — from its module.json */
const moduleNameCache = {};
function cacheModuleAbbrev(json) {
    if (json && json.id && json.abbrev) {
        moduleAbbrevCache[json.id.toLowerCase()] = json.abbrev;
    }
    if (json && json.id && json.name) {
        moduleNameCache[json.id.toLowerCase()] = String(json.name);
    }
}

/* A module's NAME wherever a screen names one (Josh, 2026-11-09: "anywhere we
 * use module names, we should use the full module name (shortened to fit
 * whatever space there is for it if necessary)"): the declared name, else the
 * id until a scan has read its module.json. */
function getModuleDisplayName(moduleId) {
    if (!moduleId) return "--";
    return moduleNameCache[String(moduleId).toLowerCase()] || String(moduleId);
}
/* The name cut to `chars` characters, never ending on a dash or a space
 * ("OB-Xd" in three is "OB", not "OB-"). */
function fitModuleName(name, chars) {
    const s = String(name || "");
    if (s.length <= chars) return s;
    return s.slice(0, Math.max(1, chars)).replace(/[^A-Za-z0-9]+$/, "") || s.slice(0, 1);
}
/* "<before><module name><after>" in `max` characters: the module name gives
 * way first (down to `minName`), then the line is cut as before. */
function fitModuleLine(before, name, after, max, minName) {
    const room = max - before.length - after.length;
    const n = room >= name.length ? name : fitModuleName(name, Math.max(minName || 6, room));
    return truncateText(before + n + after, max);
}

/* Get abbreviation for a module */
function getModuleAbbrev(moduleId) {
    if (!moduleId) return "--";
    const lower = moduleId.toLowerCase();
    return moduleAbbrevCache[lower] || moduleId.substring(0, 2).toUpperCase();
}

/* Param API helper functions */

/* Read many keys of ONE chain slot in a single `chain:` bulk GET, answered in
 * the SINGLE-GET semantics the callers were written against, so switching a
 * caller onto it changes its round-trip count and nothing else:
 *   - a key the host did not resolve (`?` on the wire) reads as "" — exactly
 *     what shadow_get_param returns for it (the cleared value buffer; the two
 *     requests resolve a chain key through the same slot handler and plugin
 *     get_param, so they cannot disagree about WHICH keys resolve);
 *   - a request that failed (timeout, reply overflow) returns null for the
 *     WHOLE read, and the caller falls back to getSlotParam per key — a failed
 *     bulk costs speed, never the tri-state a single read would have given.
 * Returns { key: value } or null. `<prefix>:state` blobs do NOT belong here:
 * the reply shares one buffer, and two blobs overflow it. */
function getSlotParamsBulk(slotIndex, keys) {
    if (typeof shadow_get_params !== "function" || !keys.length || keys.length > 64) return null;
    let raw = null;
    try { raw = shadow_get_params(slotIndex, "chain:", bulkEncodeItems(keys)); }
    catch (e) { raw = null; }
    if (raw === null || raw === undefined) return null;
    const vals = bulkDecode(String(raw));
    if (!vals || vals.length !== keys.length) return null;
    const out = {};
    for (let k = 0; k < keys.length; k++) out[keys[k]] = (vals[k] === null) ? "" : vals[k];
    return out;
}
/* The same bulk read, ALIGNED with `keys` and keeping null for a key the host
 * could not resolve — the shape the param-pages controller's getParams takes
 * (its value rotation reads a whole lap in one round trip). Null overall when
 * the bulk read failed; the controller then reads singly. */
function getSlotParamsAligned(slotIndex, keys) {
    if (typeof shadow_get_params !== "function" || !keys.length || keys.length > 64) return null;
    let raw = null;
    try { raw = shadow_get_params(slotIndex, "chain:", bulkEncodeItems(keys)); }
    catch (e) { raw = null; }
    if (raw === null || raw === undefined) return null;
    const vals = bulkDecode(String(raw));
    return (vals && vals.length === keys.length) ? vals : null;
}
function getSlotParam(slot, key) {
    if (typeof shadow_get_param !== "function") return null;
    try {
        return shadow_get_param(slot, key);
    } catch (e) {
        return null;
    }
}

/* Blocking set_param for DISCRETE multi-field commits (e.g. LFO target+param,
 * MPE recv/fwd/enable). In co-run (overtake mode) shadow_set_param is
 * fire-and-forget and shares ONE shadow_param SHM slot, so two back-to-back
 * writes race — the 2nd clobbers the 1st before the host drains it, losing the
 * earlier write (e.g. LFO target reverts to "none"). The blocking variant
 * (shadow_set_param_timeout, force_blocking) waits for each write to be consumed,
 * serializing the pair. Knob streams keep the non-blocking path. */
const SHADOW_SET_BLOCKING_TIMEOUT_MS = 200;
function shadowSetParamBlocking(slot, key, value) {
    if (typeof shadow_set_param_timeout === "function") {
        return shadow_set_param_timeout(slot, key, String(value), SHADOW_SET_BLOCKING_TIMEOUT_MS);
    }
    if (typeof shadow_set_param === "function") {
        return shadow_set_param(slot, key, String(value));
    }
    return false;
}

function setSlotParam(slot, key, value) {
    if (typeof shadow_set_param !== "function") return false;
    try {
        const ok = shadow_set_param(slot, key, String(value));
        if (!ok) return false;

        /* Re-check MIDI FX warnings immediately after sync/module changes. */
        if (key === "midi_fx1:module") {
            warningShownForMidiFxSlots.delete(slot);
        }
        if (key === "midi_fx1:sync") {
            warningShownForMidiFxSlots.delete(slot);
            if (String(value) === "clock") {
                checkAndShowMidiFxError(slot);
            }
        }

        return true;
    } catch (e) {
        return false;
    }
}

function setSlotParamWithTimeout(slot, key, value, timeoutMs) {
    const timeout = Number.isFinite(timeoutMs) ? Math.max(1, Math.floor(timeoutMs)) : 100;
    if (typeof shadow_set_param_timeout === "function") {
        try {
            return shadow_set_param_timeout(slot, key, String(value), timeout);
        } catch (e) {
            return false;
        }
    }
    return setSlotParam(slot, key, value);
}

function setSlotParamWithRetry(slot, key, value, timeoutMs, retryTimeoutMs, logLabel) {
    let ok = setSlotParamWithTimeout(slot, key, value, timeoutMs);
    if (!ok) {
        debugLog(`${logLabel} timeout slot ${slot + 1} key ${key} (retry)`);
        ok = setSlotParamWithTimeout(slot, key, value, retryTimeoutMs);
    }
    if (!ok) {
        debugLog(`${logLabel} timeout slot ${slot + 1} key ${key} (final)`);
    }
    return ok;
}

/* ---- Continuous feedback guard (boot-feedback fix, 2026-06-25) ----
 * A line-input slot (e.g. Line In) producing audio while the built-in speakers
 * are active and no cable is plugged feeds the mic straight back to the speakers.
 * The shim BYPASSES such a slot at boot (visible "B" glyph + slot:feedback_hold
 * marker), since it can't read jack state there. Here in JS — where jack state is
 * reliable — we keep guarding continuously:
 *   - risk present (speakers on, no line-in cable) -> bypass any Line In slot,
 *       at boot AND if the user unplugs headphones mid-session; announce + (when
 *       the shadow UI is on screen) raise the "Speaker Feedback Risk" modal
 *   - safe (headphones or line-in cable) -> un-bypass the guard's bypass
 *   - user un-bypasses manually (Mute+JogClick) or chooses "enable anyway" in the
 *       modal -> treat as an override; don't re-bypass until it's safe again or a
 *       reboot
 * feedback_hold marks bypasses the guard owns (vs. a user's own bypass). The
 * modal's draw/input are gated on shadow_get_display_mode()==1 so the gate can
 * never steal Move's native jog/back while the shadow UI is hidden. */
let feedbackOverride = {};       /* slot -> user enabled despite risk (until safe/reboot) */
let feedbackEpisode = {};        /* slot -> currently guard-bypassing due to risk */
let feedbackModalPending = {};   /* slot -> show the visual modal next time the UI is up */
let feedbackSafeSince = {};      /* slot -> Date.now() when the safe reading began, 0 while at risk */
let feedbackGuardModalRaised = false;  /* the active feedback modal is the guard's (auto-dismissable) */
let lineInConsumerCache = {};    /* moduleId -> bool (consumesLineInput) */

/* Safe must hold this long before the guard undoes a bypass / clears the user's
 * override, so a brief jack-sense blip (e.g. USB-C audio renegotiating) can't
 * wipe the override and storm the modal. The protective direction (risk -> bypass)
 * is never debounced. */
const FEEDBACK_SAFE_DEBOUNCE_MS = 2000;

function bootFeedbackRisk() {
    if (typeof host_speaker_active !== "function") return false;
    if (typeof host_line_in_connected !== "function") return false;
    return host_speaker_active() && !host_line_in_connected();
}

function isLineInConsumerModule(moduleId) {
    if (!moduleId) return false;
    if (moduleId in lineInConsumerCache) return lineInConsumerCache[moduleId];
    let meta = null;
    try {
        if (typeof host_get_module_metadata === "function") meta = host_get_module_metadata(moduleId);
    } catch (e) { meta = null; }
    const v = consumesLineInput(meta);
    lineInConsumerCache[moduleId] = v;
    return v;
}

/*
 * ============================================================================
 * default_fx — a module says what belongs in the chain behind it   (upstream
 * #460, extended by #463; ported 2026-09-07)
 * ============================================================================
 *
 *   "capabilities": { "default_fx": [
 *       { "module": "clap", "params": { "plugin_id": "Galactic" },
 *         "preset": "Big Room" } ] }
 *
 * A drum module voiced through a bus compressor has otherwise no way to ship
 * that: the effect either lives INSIDE the module — a second, worse copy of
 * what the slot chain already provides, reachable only from in there and
 * persisted by hand — or the user adds it after every load and it is not part
 * of the sound.
 *
 * ⭐ THE DESIGN IS ENTIRELY *WHEN* IT FIRES, and all three rules are load-bearing:
 *
 *  · ON AN INTERACTIVE PICK AND NOWHERE ELSE. Not boot, not a set change, not a
 *    patch load — those reconstruct a chain the user has already shaped, so
 *    seeding there puts back an effect they deleted, on every boot, with no way
 *    to refuse it permanently. A default is an opening position, not a policy.
 *  · INTO AN EMPTY FX SECTION ONLY. A slot carrying effects has been shaped by
 *    somebody and appending rewrites their signal path silently.
 *  · ON AN EXPLICIT ZERO ONLY. Anything that is not a definite zero declines, so
 *    a read that did not complete cannot append a module to somebody's chain.
 *
 * What lands is an ORDINARY INSERT: editable, removable, saved by the same
 * autosave. Nothing marks it as the module's, because a position that could not
 * be removed would be a worse version of the in-module effect this replaces.
 */

/* ⚠ THE CAP IS DERIVED, NOT A LITERAL. Upstream bounds this with CHAIN_CAP.fx
 * (MAX_FX = 2); this fork has no MAX_FX at all and carries FOUR audio-FX blocks
 * (the fork-only fx3/fx4 divergence). A hardcoded 2 would silently truncate a
 * module's declaration here, and a hardcoded 4 would break the day the count
 * moves — CHAIN_COMPONENTS is the one place the fork states it. */
function chainFxCap() {
    return CHAIN_COMPONENTS.filter((c) => /^fx\d+$/.test(c.key)).length;
}

function moduleDefaultFx(moduleId) {
    if (!moduleId) return [];
    let meta = null;
    try {
        if (typeof host_get_module_metadata === "function") meta = host_get_module_metadata(moduleId);
    } catch (e) { return []; }
    if (typeof meta === "string") {
        try { meta = JSON.parse(meta); } catch (e) { return []; }
    }
    const list = meta && meta.capabilities && meta.capabilities.default_fx;
    if (!Array.isArray(list)) return [];
    /* Bounded by the section cap, so a module cannot declare a chain longer than
     * the slot can hold and have the tail vanish without a word. */
    return list.filter((e) => e && typeof e.module === "string" && e.module)
               .slice(0, chainFxCap());
}

/*
 * `capabilities.default_buses: [{ name, voices, fx: [...] }]`   (upstream #464,
 * with #466/#467 folded in — ported at v1.3.0)
 *
 * A module that ships its own effects can hand them over as a BUS rather than
 * bake them in. dr32 is the case, and it is ours: its Drum Bus was four stages
 * in series over the whole kit, and shipping that as one insert loses the only
 * thing anyone wants from it — swapping just the compressor, or putting a drive
 * between two stages. A container of positions is the point. (We REMOVED that
 * always-on Drum Bus in schwung-dr32 7da1f5f precisely because there was no
 * honest way to ship it; this is the way.)
 *
 * A BUS AND NOT THE SLOT CHAIN, and the difference is real rather than
 * cosmetic. A bus catches the VOICES; the slot chain catches the synth's whole
 * output, including any returns it sums internally. And a bus keeps the
 * module's own glue out of the slot positions the user wants for their effects.
 *
 * `voices: "*"` means every voice the synth publishes — the "everything, by
 * default" routing. A list of ids means those, for a module that wants its kick
 * glued and its hats left alone.
 *
 * Same rules as default_fx, for the same reasons: interactive pick only, and
 * only into a slot that has NO buses yet. A slot with buses has been arranged
 * by somebody, and adding to it silently re-routes their voices.
 */
function moduleDefaultBuses(moduleId) {
    if (!moduleId) return [];
    let meta = null;
    try {
        if (typeof host_get_module_metadata === "function") meta = host_get_module_metadata(moduleId);
    } catch (e) { return []; }
    if (typeof meta === "string") {
        try { meta = JSON.parse(meta); } catch (e) { return []; }
    }
    const list = meta && meta.capabilities && meta.capabilities.default_buses;
    if (!Array.isArray(list)) return [];
    /* NOT capped here. The seeding loop breaks at SLOT_BUSES, and a second cap
     * in front of it is a branch no mutation can kill — upstream wrote one and
     * removed it for exactly that reason. */
    return list.filter((b) => b && typeof b === "object");
}

let pendingBusInsertWrites = [];
const BUS_INSERT_WRITE_TRIES = 120;   /* ~2s at the 60Hz tick */

function queueBusInsertParams(slotIndex, pos, entry) {
    const params = (entry.params && typeof entry.params === "object") ? entry.params : null;
    if (!params && !entry.preset) return;
    pendingBusInsertWrites.push({
        slot: slotIndex, pos, module: entry.module,
        params, preset: entry.preset ? String(entry.preset) : "",
        tries: 0,
    });
}

/*
 * One pass over the queue. Called from the tick.
 *
 * The readiness test is the position reporting the module we ASKED FOR, not
 * merely reporting something: a position being reloaded answers with the
 * outgoing module until the worker installs, and writing this module's params
 * into that one would set parameters on somebody else's plugin.
 */
function flushPendingBusInsertWrites() {
    if (!pendingBusInsertWrites.length) return;
    const keep = [];
    for (const w of pendingBusInsertWrites) {
        const got = getSlotParam(w.slot, `${w.pos}:module`);
        /* null is "the read did not complete" and "" is "nothing there yet" —
         * neither is a reason to give up, only to wait. */
        if (got !== w.module) {
            if (++w.tries < BUS_INSERT_WRITE_TRIES) keep.push(w);
            else debugLog(`default_buses: ${w.pos} never reported ${w.module}; params dropped`);
            continue;
        }
        if (w.params) {
            for (const pk in w.params) {
                setSlotParam(w.slot, `${w.pos}:${pk}`, String(w.params[pk]));
            }
        }
        /* Last, for the reason default_fx applies it last: a preset is a whole
         * state and overwrites anything written after it. */
        if (w.preset) setSlotParam(w.slot, `${w.pos}:preset_name`, w.preset);
        debugLog(`default_buses: applied queued params to ${w.pos}`);
    }
    pendingBusInsertWrites = keep;
}

function seedDefaultBusesForSlot(slotIndex, moduleId) {
    const wanted = moduleDefaultBuses(moduleId);
    if (!wanted.length) return 0;

    /* Only into a slot with NO buses. Read through the model rather than a raw
     * param so an unresolved config answers -1 and declines — busCount returns
     * -1 for "the read did not complete", never 0, exactly so this can tell the
     * two apart. */
    const cfg = BusModel.parseBusesConfig(getSlotParam(slotIndex, "buses:config"));
    if (BusModel.busCount(cfg) !== 0) return 0;

    /*
     * The voices the synth publishes.
     *
     * DECLINING ON EMPTY CARRIES THE TRI-STATE HERE, rather than a test of its
     * own. parseSplitVoices answers `unresolved: true` only for null/undefined,
     * and always with `voices: []` alongside it — so an explicit unresolved
     * check is a branch nothing can kill, and upstream wrote one and removed it.
     * Both roads lead to the same place and the same place is right: a read that
     * did not complete must not create a bus with nothing routed into it, and
     * neither must a synth that genuinely splits into nothing.
     */
    const sv = BusModel.parseSplitVoices(getSlotParam(slotIndex, "synth:split_voices"));
    const allIds = ((sv && sv.voices) || []).map((v) => v && v.id).filter((x) => x);
    if (!allIds.length) return 0;

    let made = 0;
    for (const decl of wanted) {
        const at = made;   /* buses are positional; we are filling an empty set */
        if (at >= BusModel.SLOT_BUSES) break;
        const bus = `bus${at + 1}`;
        if (!setSlotParam(slotIndex, `${bus}:create`, "1")) break;

        const ids = (decl.voices === "*" || decl.voices === undefined)
            ? allIds
            : (Array.isArray(decl.voices) ? decl.voices.filter((v) => allIds.indexOf(v) >= 0) : []);
        /* ONE write, the whole list: every bus<N>:voices write is a replace, so
         * the write has to carry the complete membership. */
        if (ids.length) setSlotParam(slotIndex, `${bus}:voices`, ids.join(","));
        if (decl.name) setSlotParam(slotIndex, `${bus}:name`, String(decl.name));

        const fx = Array.isArray(decl.fx) ? decl.fx : [];
        let k = 0;
        for (const entry of fx) {
            if (!entry || typeof entry.module !== "string" || !entry.module) continue;
            if (k >= BusModel.BUS_FX_SLOTS) break;
            const pos = `${bus}:fx${k + 1}`;
            if (!setSlotParam(slotIndex, `${pos}:module`, entry.module)) break;
            k++;
            /*
             * THE PARAMS ARE QUEUED, NOT WRITTEN. A bus insert loads on the
             * WORKER — chain_bus.c does the dlopen and create_instance off the
             * RT thread — and its set_param drops anything that arrives before
             * the instance exists. ⚠ VERIFIED IN THIS FORK, not inherited:
             * chain_bus.c:396-400 carries the same rule verbatim, "A write
             * during a reconcile is dropped rather than queued: the UI re-sends
             * on the next detent".
             *
             * A human turning a knob re-sends seconds later and never notices.
             * Seeding writes microseconds later, so every param was dropped and
             * four declared inserts all came up as the module's default — four
             * boxes reading "Crunch". Reported from hardware upstream, and
             * INTERMITTENT, because a reload lands the same writes after the
             * load and works: the worst shape a race can have.
             *
             * The slot chain does not need this. chain_host.c loads an audio FX
             * on the SPI callback, so default_fx's writes land on a plugin that
             * already exists.
             */
            queueBusInsertParams(slotIndex, pos, entry);
        }
        made++;
    }
    if (made) debugLog(`default_buses: created ${made} bus(es) for ${moduleId}`);
    return made;
}

/*
 * MODULE-DECLARED DEFAULTS, FOR EVERY CONSUMER — not only the host's own picker.
 *
 * ⚠⚠ THIS BINDING EXISTS BECAUSE BOTH FEATURES WERE DEAD IN THIS FORK. Both
 * seedings hang off applyComponentSelectionConfirmed, which is the HOST's
 * component picker. davebox — the only UI this fork actually ships — picks
 * modules through its own applyModulePick -> engineLoadModule, a bare
 * `shadow_set_param(slot, comp + ':module', id)`, and never goes near that
 * hook. So `default_fx` shipped here for months and, verified on device
 * 2026-09-08, had NEVER LOGGED A SINGLE LINE. `default_buses` was inert on
 * arrival for the same reason.
 *
 * ⭑ It is a BINDING rather than a copy in davebox for the reason the 09-07
 * audit landed on: a shared split drawn around DATA loses BEHAVIOUR, and the
 * answer is to move the mechanism somewhere both consumers reach rather than
 * to port it twice and watch the copies drift. The seeding, its guards and its
 * queue stay in ONE place; a consumer only says "an interactive pick just
 * happened".
 *
 * INTERACTIVE PICKS ONLY. Both seedings guard themselves (an empty chain, a
 * slot with no buses), but the caller still has to be a deliberate choice —
 * never a project load or a reconstruction, which would re-seed a chain
 * somebody has already shaped.
 *
 * Returns [fxSeeded, busesCreated] so a caller can decide whether to re-read.
 */
globalThis.host_seed_module_defaults = function(slot, moduleId) {
    const s = slot | 0;
    if (s < 0 || s >= SHADOW_UI_SLOTS || !moduleId) return [0, 0];
    const fx = seedDefaultFxForSlot(s, String(moduleId));
    const buses = seedDefaultBusesForSlot(s, String(moduleId));
    return [fx, buses];
};

/* Returns how many positions were seeded (0 when it declined), so the caller can
 * decide whether the chain needs re-reading rather than re-reading always. */
function seedDefaultFxForSlot(slotIndex, moduleId) {
    const wanted = moduleDefaultFx(moduleId);
    if (!wanted.length) return 0;

    /* The DSP's own count, not the cached model: this runs right after a synth
     * write, and the cached chain is the one from before it. */
    const held = parseInt(getSlotParam(slotIndex, "fx_count"), 10);
    if (!Number.isFinite(held) || held !== 0) return 0;

    let seeded = 0;
    for (const entry of wanted) {
        const key = `fx${seeded + 1}`;
        if (!setSlotParam(slotIndex, `${key}:module`, entry.module)) break;
        seeded++;
        if (entry.params && typeof entry.params === "object") {
            for (const pk in entry.params) {
                setSlotParam(slotIndex, `${key}:${pk}`, String(entry.params[pk]));
            }
        }
        /* THE FACTORY PRESET, APPLIED LAST — a preset is a whole state, so
         * anything written after it is overwritten by it, and `plugin_id` in
         * particular has to land FIRST for a host like Airwindows where the
         * preset only means something once the plugin behind it is chosen.
         * By NAME, not index: a module's preset list is its own and reorders
         * between versions, so an index would quietly name a different sound.
         * Factory only — a user preset is dialled in afterwards and its name is
         * unknowable when the module is authored. */
        if (entry.preset) {
            setSlotParam(slotIndex, `${key}:preset_name`, String(entry.preset));
        }
    }
    if (seeded) debugLog(`default_fx: seeded ${seeded} position(s) for ${moduleId}`);
    return seeded;
}

/* The slots' synth module ids, for the feedback guard. A round-trip each, and
 * the guard used to ask all eight every pass — measured on device (keyed
 * OTLP trace, 2026-09-02): ~130 reads a second at idle, the largest single
 * read left in the tick, for an answer that changes only when a module is
 * swapped. Refreshed at most every couple of seconds, and at once when a
 * slot's module signature changes (refreshSlotModuleSignature). */
const FEEDBACK_MODULE_CACHE_MS = 2000;
let _feedbackModuleCache = null;
let _feedbackModuleCacheAt = 0;
function feedbackSlotModuleId(slot) {
    const now = Date.now();
    if (!_feedbackModuleCache || now - _feedbackModuleCacheAt > FEEDBACK_MODULE_CACHE_MS) {
        _feedbackModuleCache = [];
        for (let s = 0; s < SHADOW_UI_SLOTS; s++) _feedbackModuleCache[s] = getSlotParam(s, "synth_module");
        _feedbackModuleCacheAt = now;
    }
    return _feedbackModuleCache[slot];
}
function invalidateFeedbackModuleCache() { _feedbackModuleCache = null; }

function reconcileFeedbackHolds() {
    const risk = bootFeedbackRisk();
    for (let slot = 0; slot < SHADOW_UI_SLOTS; slot++) {
        const moduleId = feedbackSlotModuleId(slot);
        if (!isLineInConsumerModule(moduleId)) {
            /* Not a line-in slot — drop any stale guard state. */
            feedbackEpisode[slot] = false;
            feedbackModalPending[slot] = false;
            feedbackOverride[slot] = false;
            feedbackSafeSince[slot] = 0;
            continue;
        }

        const bypassed = getSlotParam(slot, "synth:bypassed") === "1";
        const hold = getSlotParam(slot, "slot:feedback_hold") === "1";

        /* User manually un-bypassed a guard bypass (Mute+JogClick) → override. */
        if (hold && !bypassed) {
            setSlotParam(slot, "slot:feedback_hold", "0");
            feedbackOverride[slot] = true;
            feedbackEpisode[slot] = false;
            feedbackModalPending[slot] = false;
            debugLog(`feedback guard: slot ${slot} user-enabled (override)`);
            continue;
        }

        if (risk) {
            /* Any risk reading resets the safe-stability timer, so a brief safe
             * blip below can't undo the guard. */
            feedbackSafeSince[slot] = 0;
            if (!feedbackOverride[slot]) {
                if (!bypassed) {
                    /* Entering risk (e.g. headphones unplugged) on a live Line In.
                     * Bypass immediately — the protective direction is never
                     * debounced. */
                    setSlotParam(slot, "synth:bypassed", "1");
                    setSlotParam(slot, "slot:feedback_hold", "1");
                    debugLog(`feedback guard: slot ${slot} bypassed (feedback risk)`);
                }
                if (!feedbackEpisode[slot]) {
                    feedbackEpisode[slot] = true;
                    feedbackModalPending[slot] = true;
                    announce("Feedback risk. Audio monitoring disabled. Plug in headphones.");
                    debugLog(`feedback guard: slot ${slot} alert raised`);
                }
            }
            /* risk && override: the user chose to keep it live — leave it alone. */
        } else {
            /* Safe — but require it to hold for FEEDBACK_SAFE_DEBOUNCE_MS before
             * undoing the guard, so a single jack-sense blip can't wipe the
             * user's override and re-raise the modal every few seconds. */
            if (!feedbackSafeSince[slot]) feedbackSafeSince[slot] = Date.now();
            if (Date.now() - feedbackSafeSince[slot] >= FEEDBACK_SAFE_DEBOUNCE_MS) {
                feedbackOverride[slot] = false;
                feedbackEpisode[slot] = false;
                feedbackModalPending[slot] = false;
                if (bypassed && hold) {
                    setSlotParam(slot, "synth:bypassed", "0");
                    setSlotParam(slot, "slot:feedback_hold", "0");
                    debugLog(`feedback guard: slot ${slot} un-bypassed (safe)`);
                }
                /* If the risk cleared while the modal was up (e.g. headphones
                 * plugged back in), dismiss it — the slot is already enabled. */
                if (feedbackGuardModalRaised && feedbackGateActive() && feedbackGateCancel()) {
                    feedbackGuardModalRaised = false;
                    announce("Headphones connected. Line In enabled.");
                    debugLog(`feedback guard: modal dismissed (safe)`);
                }
            }
        }
    }
    pumpFeedbackAlertModal();
}

/* Raise the "Speaker Feedback Risk" modal for a pending slot, but only while the
 * shadow UI is actually on screen (display_mode==1) — otherwise the gate's input
 * handler would intercept Move's native jog/back. The active modal swallows
 * input, so the user can't dismiss the UI without answering. */
function pumpFeedbackAlertModal() {
    if (typeof shadow_get_display_mode !== "function") return;
    if (shadow_get_display_mode() !== 1) return;
    if (feedbackGateActive()) return;
    for (let slot = 0; slot < SHADOW_UI_SLOTS; slot++) {
        if (!feedbackModalPending[slot]) continue;
        feedbackModalPending[slot] = false;
        feedbackGuardModalRaised = true;
        confirmLineInput("Line In", (ok) => {
            feedbackGuardModalRaised = false;
            if (ok) {
                /* Enable anyway → un-bypass + override (no re-bypass until safe/reboot). */
                setSlotParam(slot, "synth:bypassed", "0");
                setSlotParam(slot, "slot:feedback_hold", "0");
                feedbackOverride[slot] = true;
                feedbackEpisode[slot] = false;
                debugLog(`feedback guard: slot ${slot} enabled by user (modal)`);
            } else {
                /* Keep bypassed — the "B" glyph remains; Mute+JogClick enables later. */
                debugLog(`feedback guard: slot ${slot} kept bypassed (modal)`);
            }
        }, {
            title: "Feedback Risk",
            lines: ["Audio monitoring", "disabled.", "Plug in headphones."],
            footer: "Back:No  Jog:Override",
            announceText: "Feedback risk. Audio monitoring disabled. Plug in headphones.",
        });
        return;  /* one modal at a time */
    }
}

/* Tear down a raised feedback-guard modal before an overtake surface takes over.
 * The gate's input handler only runs at display_mode==1, so under an overtake
 * tool the modal can't be answered — Back leaks through and exits the tool
 * (issue #158). Cancel the modal but keep the slot bypassed and re-arm it
 * pending, so pumpFeedbackAlertModal re-raises it once the shadow UI is back on
 * screen. */
function deferFeedbackModalForOvertake() {
    if (!feedbackGuardModalRaised) return;
    if (!(feedbackGateActive() && feedbackGateCancel())) return;
    feedbackGuardModalRaised = false;
    /* Re-arm on every line-in slot still under the guard (bypassed + held), so
     * the modal returns when the user is back in the shadow UI. */
    for (let slot = 0; slot < SHADOW_UI_SLOTS; slot++) {
        if (!isLineInConsumerModule(getSlotParam(slot, "synth_module"))) continue;
        if (getSlotParam(slot, "synth:bypassed") === "1" &&
            getSlotParam(slot, "slot:feedback_hold") === "1") {
            feedbackModalPending[slot] = true;
        }
    }
    debugLog("feedback guard: modal deferred for overtake entry");
}

/* Scan modules directory for audio_fx modules */
function scanForAudioFxModules() {
    const MODULES_DIR = "/data/UserData/schwung/modules";
    const AUDIO_FX_DIR = `${MODULES_DIR}/audio_fx`;
    const result = [{ id: "", name: "None", dspPath: "" }];

    /* Helper to scan a directory for audio_fx modules */
    function scanDir(dirPath) {
        try {
            const entries = os.readdir(dirPath) || [];
            const dirList = entries[0];
            if (!Array.isArray(dirList)) return;

            for (const entry of dirList) {
                if (entry === "." || entry === "..") continue;

                const modulePath = `${dirPath}/${entry}/module.json`;
                try {
                    const content = std.loadFile(modulePath);
                    if (!content) continue;

                    const json = JSON.parse(content);
                    cacheModuleAbbrev(json);
                    /* Check if this is an audio_fx module */
                    if (json.component_type === "audio_fx" ||
                        (json.capabilities && json.capabilities.component_type === "audio_fx")) {
                        const dspFile = json.dsp || "dsp.so";
                        const dspPath = `${dirPath}/${entry}/${dspFile}`;
                        result.push({
                            id: json.id || entry,
                            name: json.name || entry,
                            dspPath: dspPath
                        });
                    }
                } catch (e) {
                    /* Skip modules without readable module.json */
                }
            }
        } catch (e) {
            /* Failed to read directory */
        }
    }

    /* Scan audio_fx directory for all audio effects */
    scanDir(AUDIO_FX_DIR);

    /* Sort modules alphabetically by name, keeping "None" at the top */
    const noneItem = result[0];
    const modules = result.slice(1);
    modules.sort((a, b) => a.name.localeCompare(b.name));
    return [noneItem, ...modules];
}

/* Scan modules directory for overtake modules */
function scanForOvertakeModules() {
    const MODULES_DIR = "/data/UserData/schwung/modules";
    const result = [];

    debugLog("scanForOvertakeModules starting");

    /* Helper to check a directory for an overtake module */
    function checkDir(dirPath, name) {
        const modulePath = `${dirPath}/module.json`;
        try {
            const content = std.loadFile(modulePath);
            if (!content) return;

            const json = JSON.parse(content);
            debugLog(name + ": component_type=" + json.component_type);
            /* Check if this is an overtake module */
            if (json.component_type === "overtake" ||
                (json.capabilities && json.capabilities.component_type === "overtake")) {
                /* Skip modules whose required path doesn't exist on device */
                if (json.requires_path && !host_file_exists(json.requires_path)) {
                    debugLog("SKIP overtake (requires_path missing): " + json.name + " needs " + json.requires_path);
                    return;
                }
                debugLog("FOUND overtake: " + json.name);
                result.push({
                    id: json.id || name,
                    name: json.name || name,
                    path: dirPath,
                    uiPath: `${dirPath}/${json.ui || 'ui.js'}`,
                    dsp: json.dsp || null,
                    basePath: dirPath,
                    capabilities: json.capabilities || null
                });
            }
        } catch (e) {
            /* Skip directories without readable module.json */
        }
    }

    /* Scan the modules directory for overtake modules */
    try {
        const entries = os.readdir(MODULES_DIR) || [];
        debugLog("readdir result: " + JSON.stringify(entries));
        const dirList = entries[0];
        if (!Array.isArray(dirList)) {
            debugLog("dirList not an array, returning empty");
            return result;
        }
        debugLog("found entries: " + dirList.join(", "));

        for (const entry of dirList) {
            if (entry === "." || entry === "..") continue;

            const entryPath = `${MODULES_DIR}/${entry}`;

            /* Check if this entry itself is a module */
            checkDir(entryPath, entry);

            /* Also scan subdirectories (utilities/, sound_generators/, etc.) */
            try {
                const subEntries = os.readdir(entryPath) || [];
                const subDirList = subEntries[0];
                if (Array.isArray(subDirList)) {
                    for (const subEntry of subDirList) {
                        if (subEntry === "." || subEntry === "..") continue;
                        checkDir(`${entryPath}/${subEntry}`, subEntry);
                    }
                }
            } catch (e) {
                /* Not a directory or can't read, skip */
            }
        }
    } catch (e) {
        debugLog("scan error: " + e);
        /* Failed to read modules directory */
    }

    result.sort((a, b) => a.name.localeCompare(b.name));
    debugLog("returning " + result.length + " modules");
    return result;
}

/* Invoke a module's optional onUnload() callback before we clear callbacks.
 * Wrapped in try/catch so a buggy module can't block the exit path. As a safety
 * net, we also emit "all notes off" on every MIDI channel so any hanging note
 * from a sequencer module gets released even if the module's onUnload missed it. */
function invokeModuleOnUnload(callbacks, moduleId) {
    if (callbacks && typeof callbacks.onUnload === "function") {
        try {
            debugLog("invokeModuleOnUnload: " + moduleId);
            callbacks.onUnload();
        } catch (e) {
            debugLog("invokeModuleOnUnload(" + moduleId + ") threw: " + e);
        }
    }
    if (typeof shadow_send_midi_to_dsp === "function") {
        for (let ch = 0; ch < 16; ch++) {
            shadow_send_midi_to_dsp([0xB0 | ch, 123, 0]);  // CC 123 = All Notes Off
        }
    }
}

/* Invoke a module's optional onResume() callback once per suspend→resume.
 *
 * Module-facing contract: onResume() runs each time the user returns to
 * an already-loaded overtake module that was suspended (another module or
 * MoveOriginal had been brought to the front). It is NOT a second init()
 * — init() ran once at load and is not repeated — it is the signal to
 * re-establish whatever state does not survive being backgrounded. Notably
 * the hardware LEDs are cleared while suspended, so a module that paints
 * LEDs should force a full repaint here. Optional: a module that needs
 * nothing on resume simply omits it.
 *
 * Wrapped in try/catch so a buggy module can't break the resume path. */
/* Every gesture that starts or resumes an overtake module holds Shift
 * (Shift+Vol+jog click to launch, Shift+long-press Step13 to resume). The
 * release lands during the blackout when the module is not yet receiving
 * MIDI, so it is discarded and both the host and the module stay latched in
 * shift-mode for the whole session — upstream issue #191.
 *
 * It does not present as one bug. Upstream saw a knob editing a base value
 * instead of writing a parameter lock, a pad loading the wrong machine, and a
 * pad opening the sample browser: three unrelated hardware reports, one
 * cause. davebox is intensely shift-modal, so the same latch reaches dozens
 * of branches across ui_input_cc / ui_dialogs / ui_drummodel.
 *
 * loadOvertakeModule already clears hostShiftHeld, but too early — the stale
 * state arrives afterwards, once MIDI starts flowing. So repair it at the
 * point the blackout actually ends: clear the host flag and synthesise the
 * release the module never got.
 *
 * Width of the window is the module's own init(), which for davebox is long.
 *
 * Unconditional by design. A Shift-up delivered to a module that already
 * thinks Shift is up is a no-op, whereas guessing from the shim's own
 * shift_held is not safe here — shadow_ui tracks Shift locally precisely
 * because the shim's tracking does not hold up in overtake mode. The cost of
 * being wrong is that someone still physically holding Shift through init has
 * to re-press it; the cost of not doing it is a latched session. */
function repairSwallowedShiftRelease(reason) {
    hostShiftHeld = false;
    hostVolumeKnobTouched = false;
    if (!overtakeModuleCallbacks || !overtakeModuleCallbacks.onMidiMessageInternal) return;
    try {
        runToolCallback(function() {
            overtakeModuleCallbacks.onMidiMessageInternal([0xB0, 49, 0]);  /* CC 49 = Shift, released */
        });
        debugLog("repairSwallowedShiftRelease(" + reason + "): synthesised Shift-up");
    } catch (e) {
        debugLog("repairSwallowedShiftRelease(" + reason + ") threw: " + e);
    }
}

function invokeModuleOnResume(callbacks, moduleId) {
    if (callbacks && typeof callbacks.onResume === "function") {
        try {
            debugLog("invokeModuleOnResume: " + moduleId);
            callbacks.onResume();
        } catch (e) {
            debugLog("invokeModuleOnResume(" + moduleId + ") threw: " + e);
        }
    }
}

/* Overtake exit state - clear LEDs before returning to Move */
let overtakeExitPending = false;

/* Exit overtake mode back to Move */
function exitOvertakeMode() {
    /* The module no longer owns the screen: Move answers POWER again. */
    if (typeof host_power_claim === "function") host_power_claim(0);
    /* PRIMARY (P4a): the surface is unloading — registration and stack die
     * with it; claims fall back to the classic teardown below. */
    primarySurface = null;
    primaryStack = [];
    primaryPrevClaims = { ...PRIMARY_NEUTRAL_CLAIMS };
    corunTeardown();
    /* Flush set state on the way out — defensive, since chain state is not
     * edited during overtake, but keeps the invariant "all transitions
     * persist state" honest. */
    autosaveAllSlots();
    saveAllFxBusConfigs();
    saveChainConfigToDir(activeSlotStateDir);
    debugLog("exitOvertakeMode: flushed set state on exit");

    /* Let the module clean up (send note-offs, etc.) before we tear callbacks down. */
    invokeModuleOnUnload(overtakeModuleCallbacks, overtakeModuleId);

    /* Deactivate LED queue before cleanup - restores original move_midi_internal_send */
    deactivateLedQueue();

    /* Unload overtake DSP if loaded */
    unloadOvertakeDsp();
    autosaveHold = false;
    delete globalThis.host_autosave_hold;
    delete globalThis.host_autosave_kick;
    delete globalThis.host_module_set_param;
    delete globalThis.host_module_set_param_blocking;
    delete globalThis.host_module_get_param;

    /* Write exiting module ID so shim runs the correct per-module hook */
    debugLog("exitOvertakeMode: overtakeModuleId=" + overtakeModuleId + " host_write_file=" + (typeof host_write_file));
    if (overtakeModuleId && typeof host_write_file === "function") {
        var writeResult = host_write_file("/data/UserData/schwung/hooks/.exiting-module-id", overtakeModuleId);
        debugLog("exitOvertakeMode: wrote module ID file, result=" + writeResult);
    } else {
        debugLog("exitOvertakeMode: SKIPPED file write - id=" + overtakeModuleId + " fn=" + (typeof host_write_file));
    }

    /* If this module is in the suspended map (shouldn't be normally — active
     * means not-suspended — but exit-from-paused flows can land here), drop it. */
    if (overtakeModuleId && suspendedOvertakes[overtakeModuleId]) {
        delete suspendedOvertakes[overtakeModuleId];
    }

    overtakeModuleLoaded = false;
    overtakeModulePath = "";
    overtakeModuleId = "";
    overtakeModuleCallbacks = null;
    overtakeSuspendKeepsJs = false;
    overtakeSuspendSelfManaged = false;
    overtakePassthroughCCs = [];
    if (typeof shadow_set_param_timeout === "function") {
        shadow_set_param_timeout(0, "passthrough", "", 100);  /* clear list */
    } else if (typeof shadow_set_param === "function") {
        shadow_set_param(0, "passthrough", "");
    }

    /* Reset encoder accumulation */
    for (let k = 0; k < NUM_KNOBS; k++) overtakeKnobDelta[k] = 0;
    overtakeJogDelta = 0;

    /* NOTE: the C-side restores its LED snapshot when it observes the
     * overtake_mode transition, so JS must not clear that byte in the same
     * tick. skip_led_clear is NOT consumed and is not touched here -- it is a
     * standing claim owned by whoever set it. */

    /* Signal exit — C-side LED cache will restore Move's LEDs
     * when overtake_mode transitions back to 0 */
    overtakeExitPending = true;
    needsRedraw = true;
}

/* Suspend overtake mode — leave background processes running */
function suspendOvertakeMode() {
    /* Parked: Move owns the screen, and its own power prompt with it. The
     * module claims POWER again on resume. */
    if (typeof host_power_claim === "function") host_power_claim(0);
    corunTeardown();
    /* PRIMARY (P4a): the registration survives the park (suspend_keeps_js —
     * init() will NOT re-run on resume), but its services are gone and the
     * host is about to clear the module's claims imperatively below. Reset
     * the engine's notion of "applied" so the first reconcile after resume
     * re-derives and re-applies the full declared set — the derived-claims
     * answer to the old resume-time re-assertion sites. */
    primaryStack = [];
    primaryPrevClaims = { ...PRIMARY_NEUTRAL_CLAIMS };
    if (overtakeSuspendKeepsJs && overtakeModuleCallbacks && overtakeModuleId) {
        debugLog("suspendOvertakeMode: suspend_keeps_js — parking " + overtakeModuleId + " in background");

        /* Snapshot LED state BEFORE deactivation clears the queues. Modules that
         * only write LEDs on-change rely on this snapshot to reappear on resume. */
        const ledNotesSnapshot = Object.assign({}, ledQueueNotes);
        const ledCCsSnapshot = Object.assign({}, ledQueueCCs);
        const ledNotesFollowSnapshot = Object.assign({}, ledQueueNotesFollow);
        const ledCCsFollowSnapshot = Object.assign({}, ledQueueCCsFollow);

        deactivateLedQueue();

        /* Pending init? Call it now — the module expects init() before its first tick. */
        if (overtakeInitPending && overtakeModuleCallbacks.init) {
            overtakeInitPending = false;
            ledClearIndex = 0;
            try { overtakeModuleCallbacks.init(); } catch (e) {
                debugLog("suspendOvertakeMode: init() threw " + e);
            }
        }

        /* Reset encoder accumulation — any pending deltas belong to the pre-suspend UI. */
        for (let k = 0; k < NUM_KNOBS; k++) overtakeKnobDelta[k] = 0;
        overtakeJogDelta = 0;

        /* Park this module in the suspended map. Callbacks stay alive via closure.
         * Stash dspPath so resume can detect "another tool clobbered slot 0" and
         * reload the DSP (Bug C, 2026-05-04).
         * Snapshot the param-shim handles too: chain-component editors mutate
         * globalThis.host_module_get_param/_set_param/_set_param_blocking, which
         * would otherwise leave the parked tick talking to the wrong shim
         * (or to a deleted global → SHIM MISS). The parked-tick loop swaps
         * these in for the duration of each tick(); resume restores them
         * back to globalThis. (Bug D, 2026-05-06.) */
        suspendedOvertakes[overtakeModuleId] = {
            id: overtakeModuleId,
            path: overtakeModulePath,
            callbacks: overtakeModuleCallbacks,
            ledNotes: ledNotesSnapshot,
            ledCCs: ledCCsSnapshot,
            ledNotesFollow: ledNotesFollowSnapshot,
            ledCCsFollow: ledCCsFollowSnapshot,
            dspPath: currentSlot0DspPath,
            selfManaged: overtakeSuspendSelfManaged,
            shimGet: globalThis.host_module_get_param,
            shimSet: globalThis.host_module_set_param,
            shimSetBlocking: globalThis.host_module_set_param_blocking
        };
        lastSuspendedToolId = overtakeModuleId;

        /* Clear active-module state so a different module can be loaded next. */
        overtakeModuleLoaded = false;
        overtakeModuleCallbacks = null;
        overtakeSuspendKeepsJs = false;
        overtakeSuspendSelfManaged = false;

        /* Tell shim to skip exit hook (module stays loaded). */
        if (typeof shadow_set_suspend_overtake === "function") {
            shadow_set_suspend_overtake(1);
        }

        /* Ask the audio-side transition to leave Move's fresh native LED output
         * authoritative. A tool's entry snapshot can be incomplete for dynamic
         * note layouts and the Shift row, so replaying it here leaves the grid
         * dark or stale.
         *
         * ⚠ NEVER RAISE skip_led_clear TO MEAN "repaint on exit". A backport did
         * exactly that, and in this fork skip_led_clear is a standing CLAIM
         * davebox's primary-services layer holds for a whole move_native
         * session -- so the audio side read every ordinary exit as a repaint
         * request and discarded davebox's queued pad writes. Hardware
         * regression; see shadow_constants.h. */
        if (typeof shadow_set_overtake_mode === "function") {
            /* ⚠ NOTHING IS ASKED FOR HERE, and that is the point. Dropping
             * overtake_mode lets the audio side restore its entry LED snapshot,
             * which is what puts Move's own pads back.
             *
             * A backport briefly made this path request a "native repaint"
             * instead, discarding the snapshot on upstream's premise that Move
             * redraws the surface itself. It does not, on this path: the pads
             * kept davebox's colours after every hold-Back suspend. The request
             * and its machinery were removed outright. */
            shadow_set_overtake_mode(0);
        }
        /* Clear the opt-in sysex suppression so it never leaks to the next tool. */
        if (typeof shadow_set_overtake_suppress_sysex === "function") {
            shadow_set_overtake_suppress_sysex(0);
        }

        /* Dismiss shadow UI entirely so Move's native UI returns — UNLESS
         * the set-select gate is armed: the suspend is then the first step
         * of a picker/actuator run and the gate owns the display; dropping
         * it here let one native frame latch onto the OLED before the gate
         * reclaimed (hardware 2026-08-07). */
        parkOnToolsMenu();
        const gateArmed = (typeof shadow_select_phase_active === "function") &&
                          shadow_select_phase_active();
        if (!gateArmed && typeof shadow_request_exit === "function") {
            shadow_request_exit();
        }
        needsRedraw = true;
        return;
    }

    debugLog("suspendOvertakeMode: suspending overtake, JACK keeps running");

    /* Deactivate LED queue */
    deactivateLedQueue();

    /* Do NOT unload overtake DSP — JACK stays running */

    /* Clean up JS state */
    delete globalThis.host_module_set_param;
    delete globalThis.host_module_set_param_blocking;
    delete globalThis.host_module_get_param;

    overtakeModuleLoaded = false;
    overtakeModulePath = "";
    overtakeModuleId = "";
    overtakeModuleCallbacks = null;

    /* Reset encoder accumulation */
    for (let k = 0; k < NUM_KNOBS; k++) overtakeKnobDelta[k] = 0;
    overtakeJogDelta = 0;

    /* Tell shim to skip exit hook on overtake_mode transition.
     * Must write directly to shadow_control (not via param interface)
     * to guarantee the flag is set before overtake_mode drops to 0. */
    if (typeof shadow_set_suspend_overtake === "function") {
        shadow_set_suspend_overtake(1);
    }

    /* JACK display override is cleared by the shim on overtake_mode transition.
     * No need to set jack:display here — the shim always clears it on exit. */

    /* Begin LED clearing ceremony, then return to Move */
    overtakeExitPending = true;
    needsRedraw = true;
}

/* Resume a previously suspended overtake module by id.
 * Called when the user re-selects a suspended module in the overtake menu. */
function resumeOvertakeModule(moduleId) {
    const parked = suspendedOvertakes[moduleId];
    if (!parked || !parked.callbacks) return false;
    debugLog("resumeOvertakeModule: resuming " + moduleId);

    /* Restore active-module state from the parked entry. */
    overtakeModuleCallbacks = parked.callbacks;
    overtakeModulePath = parked.path;
    overtakeModuleId = parked.id;
    overtakeModuleLoaded = true;
    overtakeSuspendKeepsJs = true;
    overtakeSuspendSelfManaged = !!parked.selfManaged;
    overtakeInitPending = false;  /* Already ran */
    overtakeExitPending = false;

    /* Re-activate LED queue and restore the snapshot so LEDs the module had set
     * before suspend reappear. Needed for modules that write LEDs on-change. */
    activateLedQueue();
    if (parked.ledNotes) Object.assign(ledQueueNotes, parked.ledNotes);
    if (parked.ledCCs) Object.assign(ledQueueCCs, parked.ledCCs);
    if (parked.ledNotesFollow) Object.assign(ledQueueNotesFollow, parked.ledNotesFollow);
    if (parked.ledCCsFollow) Object.assign(ledQueueCCsFollow, parked.ledCCsFollow);

    /* Bug C fix: slot-0 overtake DSP is single-tenant. If another tool loaded
     * its DSP since we suspended, ours got destroyed — reload before the JS
     * module starts polling host_module_get_param against a dead/wrong DSP. */
    if (parked.dspPath && parked.dspPath !== currentSlot0DspPath) {
        debugLog("resumeOvertakeModule: slot 0 DSP mismatch (current=" +
                 (currentSlot0DspPath || "(empty)") + " parked=" + parked.dspPath +
                 ") — reloading DSP");
        loadOvertakeDsp(parked.dspPath);
    }

    /* Bug D fix: chain-component editor may have overwritten or deleted the
     * overtake param-shim globals while we were parked. Restore the snapshot
     * captured at suspend so the resumed module's tick/UI sees its own shims
     * regardless of what's currently on globalThis. */
    if (parked.shimGet) globalThis.host_module_get_param = parked.shimGet;
    if (parked.shimSet) globalThis.host_module_set_param = parked.shimSet;
    if (parked.shimSetBlocking) globalThis.host_module_set_param_blocking = parked.shimSetBlocking;

    delete suspendedOvertakes[moduleId];
    if (lastSuspendedToolId === moduleId) lastSuspendedToolId = "";

    if (typeof shadow_set_suspend_overtake === "function") {
        shadow_set_suspend_overtake(0);
    }
    if (typeof shadow_set_overtake_mode === "function") {
        shadow_set_overtake_mode(2);
    }

    setView(VIEWS.OVERTAKE_MODULE);
    needsRedraw = true;

    /* Sent before onResume() so a module that tracks its own modifiers can
     * still override in the hook. */
    repairSwallowedShiftRelease("resume");

    /* Fire the module's onResume() hook (init() is NOT re-run on resume).
     * Called after the full callback / LED-queue / shim restore above so
     * the module sees its own globals in place. See invokeModuleOnResume
     * for the module-facing contract. */
    invokeModuleOnResume(overtakeModuleCallbacks, overtakeModuleId);
    /* Flush restored LEDs to SHM so they render this frame. */
    flushLedQueue();
    return true;
}

/* Direct exit for interactive tools - skip LED clearing ceremony */
function exitToolOvertake() {
    corunTeardown();
    debugLog("exitToolOvertake: direct tool exit, nonOvertake=" + toolNonOvertake);

    /* Let the module clean up before teardown. */
    invokeModuleOnUnload(overtakeModuleCallbacks, overtakeModuleId);

    /* Deactivate LED queue (no-op if never activated for non-overtake tools) */
    deactivateLedQueue();

    /* Unload overtake DSP */
    unloadOvertakeDsp();

    /* Evict any parked suspend_keeps_js modules. Their DSP was already
     * unloaded when *this* foreground module loaded its own (the shim
     * has only one overtake_dsp slot — see schwung_shim.c:1284-1296),
     * so they're talking to nothing. Worse, we're about to delete the
     * host_module_set_param/get_param shims below; if we leave parked
     * entries in place the parked-tick loop (see ~line 13745) keeps
     * calling their tick() into deleted globals — silent set-failures
     * and 100% null get-reads, indefinitely. Fully unload them now. */
    var parkedIds = Object.keys(suspendedOvertakes);
    for (var pi = 0; pi < parkedIds.length; pi++) {
        var pid = parkedIds[pi];
        var parked = suspendedOvertakes[pid];
        if (parked && parked.callbacks) {
            invokeModuleOnUnload(parked.callbacks, pid);
        }
        delete suspendedOvertakes[pid];
    }
    if (parkedIds.length > 0) {
        debugLog("exitToolOvertake: evicted " + parkedIds.length + " parked module(s): " + parkedIds.join(","));
        if (lastSuspendedToolId && parkedIds.indexOf(lastSuspendedToolId) >= 0) {
            lastSuspendedToolId = "";
        }
    }

    /* Clean up shims */
    delete globalThis.host_module_set_param;
    delete globalThis.host_module_set_param_blocking;
    delete globalThis.host_module_get_param;
    delete globalThis.host_exit_module;
    delete globalThis.host_suspend_overtake;
    delete globalThis.host_hide_module;

    /* Write exiting module ID so shim runs the correct per-module hook */
    if (overtakeModuleId && typeof host_write_file === "function") {
        host_write_file("/data/UserData/schwung/hooks/.exiting-module-id", overtakeModuleId);
    }

    /* Reset overtake state */
    overtakeModuleLoaded = false;
    overtakeModulePath = "";
    overtakeModuleId = "";
    overtakeModuleCallbacks = null;
    overtakeExitPending = false;
    overtakeInitPending = false;

    /* Reset encoder accumulation */
    for (let k = 0; k < NUM_KNOBS; k++) overtakeKnobDelta[k] = 0;
    overtakeJogDelta = 0;

    /* Disable overtake mode. The C-side restores its LED snapshot when
     * it observes this transition; clearing that byte here would race the
     * audio thread. skip_led_clear is a standing claim and is left alone. */
    if (!toolNonOvertake && typeof shadow_set_overtake_mode === "function") {
        shadow_set_overtake_mode(0);
    }

    /* Return to tools menu — preserve hidden session state if one exists
     * (this tool exit may be from a *different* tool, e.g. Song Mode) */
    toolOvertakeActive = false;
    toolNonOvertake = false;
    if (!toolHiddenFile) {
        /* No hidden session — clean slate */
    } else {
        /* Hidden session exists from a different tool — don't clear it */
    }
    enterToolsMenu();
}

/* Hide an interactive tool - exit overtake but keep DSP loaded */
function hideToolOvertake() {
    corunTeardown();
    debugLog("hideToolOvertake: hiding tool, keeping DSP");

    /* Deactivate LED queue */
    deactivateLedQueue();

    /* Do NOT unload overtake DSP — it stays running */
    /* Do NOT delete host_module_set_param/get_param shims — they'll be reused */

    /* Clean up module callbacks only (JS UI is being torn down) */
    overtakeModuleCallbacks = null;

    /* Reset encoder accumulation */
    for (let k = 0; k < NUM_KNOBS; k++) overtakeKnobDelta[k] = 0;
    overtakeJogDelta = 0;

    /* Exit overtake mode — restore Move's LEDs and input. The C-side consumes
     * its LED snapshot when it observes this transition; skip_led_clear
     * is a standing claim and is left alone. */
    if (!toolNonOvertake && typeof shadow_set_overtake_mode === "function") {
        shadow_set_overtake_mode(0);
    }

    /* Mark as hidden, not fully exited */
    toolOvertakeActive = false;
    toolNonOvertake = false;
    /* Use sentinel "_hidden_" when no file was selected (e.g. fileless tools like
     * Wave Edit that removed input_extensions). Without this, toolHiddenFile stays
     * empty, dspAlreadyLoaded = "" && ... = false, and reconnect is never detected. */
    toolHiddenFile = toolSelectedFile || "_hidden_";
    toolHiddenModulePath = overtakeModulePath;  /* Remember module path independently */
    debugLog("hideToolOvertake: toolHiddenFile set to '" + toolHiddenFile + "' overtakeModuleLoaded=" + overtakeModuleLoaded + " overtakeModulePath=" + overtakeModulePath);

    /* Keep these set so re-launch can detect existing session:
     * overtakeModuleLoaded stays true
     * overtakeModulePath stays set */

    enterToolsMenu();
}

/* Complete the exit after LEDs are cleared */
function completeOvertakeExit() {
    overtakeExitPending = false;

    /* Disable overtake mode to allow MIDI to reach Move again */
    if (typeof shadow_set_overtake_mode === "function") {
        shadow_set_overtake_mode(0);
    }

    /* The C-side restores its LED snapshot when it observes the
     * transition. Do not clear that byte here: JS and the audio thread run
     * independently. skip_led_clear is a standing claim and is left alone. */

    /* If exiting an interactive tool, return to tools menu instead of Move */
    if (toolOvertakeActive) {
        toolOvertakeActive = false;
        enterToolsMenu();
        return;
    }

    /* Park on the Tools menu (the SLOTS root view died in P5) */
    parkOnToolsMenu();
    needsRedraw = true;
    /* Request exit from shadow UI to return to Move */
    if (typeof shadow_request_exit === "function") {
        shadow_request_exit();
    }
}

/* Load and run an overtake module */
function loadOvertakeModule(moduleInfo, skipOvertake) {
    debugLog("loadOvertakeModule called with: " + JSON.stringify(moduleInfo) + " skipOvertake=" + !!skipOvertake);
    if (!moduleInfo || !moduleInfo.uiPath) {
        debugLog("loadOvertakeModule: no moduleInfo or uiPath");
        return false;
    }
    /* A raised feedback-guard modal can't be answered under an overtake tool —
     * defer it so Back doesn't leak into the tool (issue #158). */
    deferFeedbackModalForOvertake();

    /* Flush set state before entering overtake — covers the Tools-menu path
     * (enterToolsMenu → pick tool) which bypasses enterOvertakeMenu, and the
     * suspended-module resume path below. Periodic autosave is suppressed
     * once view == OVERTAKE_MODULE, so recent slot edits would otherwise be
     * lost on reboot. */
    autosaveAllSlots();
    saveAllFxBusConfigs();
    saveChainConfigToDir(activeSlotStateDir);
    debugLog("loadOvertakeModule: flushed set state before overtake");

    /* If this module is already running in the background (suspended), just resume it
     * instead of reloading. User re-picking a suspended module from the overtake menu
     * should pop them back into it with state intact. */
    if (moduleInfo.id && suspendedOvertakes[moduleInfo.id]) {
        debugLog("loadOvertakeModule: " + moduleInfo.id + " is suspended — resuming");
        return resumeOvertakeModule(moduleInfo.id);
    }

    try {
        /* Step 1: Set overtake mode.
         * Non-overtake tools stay at mode 0 — jog/click/back already forwarded to shadow,
         * and everything else (pads, steps, knobs) passes through to Move normally.
         * If skip_led_clear, tell C-side to preserve LED state on overtake entry. */
        if (!skipOvertake && typeof shadow_set_overtake_mode === "function") {
            const wantSkipLed = !!(moduleInfo.capabilities && moduleInfo.capabilities.skip_led_clear);
            /* Set both branches explicitly so an interrupted prior tool
             * cannot leak native-LED ownership into this module. */
            shadow_set_skip_led_clear(wantSkipLed ? 1 : 0);
            if (wantSkipLed) debugLog("loadOvertakeModule: skip_led_clear set");
            shadow_set_overtake_mode(2);  /* 2 = module mode (all events) */
            debugLog("loadOvertakeModule: overtake_mode=2 (module)");
        }

        /* Reset escape state variables for clean state */
        hostShiftHeld = false;
        hostVolumeKnobTouched = false;
        debugLog("loadOvertakeModule: escape state reset");

        /* Activate LED queue before loading module - intercepts move_midi_internal_send
         * to prevent SHM buffer flooding from modules that send many LEDs per tick.
         * Non-overtake tools don't own LEDs, so skip this.
         * skip_led_clear modules also don't own LEDs — Move's LEDs pass through. */
        const wantLedQueue = !skipOvertake && !(moduleInfo.capabilities && moduleInfo.capabilities.skip_led_clear);
        if (wantLedQueue) activateLedQueue();

        /* Save current globals before loading - module may overwrite them */
        const savedInit = globalThis.init;
        const savedTick = globalThis.tick;
        const savedMidi = globalThis.onMidiMessageInternal;

        overtakeModulePath = moduleInfo.uiPath;
        overtakeModuleId = moduleInfo.id || "";
        setView(VIEWS.OVERTAKE_MODULE);
        needsRedraw = true;

        /* Step 2: Load DSP plugin if the module has one (before JS load so params work) */
        if (moduleInfo.dsp && typeof shadow_set_param === "function") {
            const dspPath = moduleInfo.basePath + "/" + moduleInfo.dsp;
            debugLog("loadOvertakeModule: loading DSP from " + dspPath);
            loadOvertakeDsp(dspPath);
        }

        /* Step 3: Install host_module_set_param / host_module_get_param shims BEFORE
         * loading the module JS. QuickJS ES modules resolve bare global identifiers at
         * compile time — if the identifier doesn't exist on globalThis when the module
         * is evaluated, it won't be found later even if added afterwards. */
        globalThis.host_module_set_param = function(key, value) {
            if (typeof shadow_set_param === "function") {
                return shadow_set_param(0, "overtake_dsp:" + key, String(value));
            }
        };
        /* Blocking set_param that waits for the shim to process the request.
         * Use for critical params (e.g. file_path) that must be delivered
         * before a subsequent get_param reads the result. In overtake mode
         * the normal set_param is fire-and-forget, which can lose params
         * when multiple rapid writes hit the single shared-memory slot. */
        globalThis.host_module_set_param_blocking = function(key, value, timeoutMs) {
            var timeout = (typeof timeoutMs === "number" && timeoutMs > 0) ? timeoutMs : 500;
            if (typeof shadow_set_param_timeout === "function") {
                return shadow_set_param_timeout(0, "overtake_dsp:" + key, String(value), timeout);
            }
            if (typeof shadow_set_param === "function") {
                return shadow_set_param(0, "overtake_dsp:" + key, String(value));
            }
        };
        globalThis.host_module_get_param = function(key) {
            if (typeof shadow_get_param === "function") {
                return shadow_get_param(0, "overtake_dsp:" + key);
            }
            return null;
        };
        /* Bulk get/set: ONE round-trip for many keys (the per-key wait is the
         * cost, not the in-module get/set). `blob` is the module's
         * length-prefixed payload; key is just the "overtake_dsp:" routing
         * marker. Returns the response blob (get) / true (set), null if the
         * host lacks the binding (module falls back to single calls). */
        globalThis.host_module_get_params = function(blob) {
            if (typeof shadow_get_params === "function") {
                return shadow_get_params(0, "overtake_dsp:", blob);
            }
            return null;
        };
        globalThis.host_module_set_params = function(blob) {
            if (typeof shadow_set_params === "function") {
                return shadow_set_params(0, "overtake_dsp:", blob);
            }
            return false;
        };
        /* host_autosave_hold(on): while on, the host's mid-session slot/bus
         * autosave is deferred (edits stay marked; the transition flushes
         * still run). For a module whose performance must not share the SPI
         * thread with a slot serialization. Cleared on unload. */
        /* Snapshot / recall for the overtake module (item 18a). dAVEBOx owns
         * the gesture and the directory; the host owns capture and the
         * state-only recall. See the block above saveOneDirtyUnit. */
        /* Optional 2nd arg: a chain SLOT — the take copies only that slot's file and the
         * recall plans only that slot's positions (TRACK snapshots, Josh 2026-09-05). */
        /* Optional 3rd arg to recall: the dir to take the Undo before-image
         * into, scoped to the positions the recall will write (2026-09-06). */
        /* 3rd arg to take / 4th to recall: the track's own Move FX bus (1-based;
         * 0 = none). A track occupies one mixer position and a Move-routed
         * track's is that bus, so a track snapshot has to carry it. */
        globalThis.host_snapshot_take   = function(dir, slot, moveBus) {
            return hostSnapshotTake(String(dir || ""), slotArg(slot), null, moveBus | 0);
        };
        globalThis.host_snapshot_recall = function(dir, slot, undoDir, moveBus) {
            return hostSnapshotRecall(String(dir || ""), slotArg(slot), undoDir ? String(undoDir) : "", moveBus | 0);
        };
        globalThis.host_snapshot_status = function() { return hostSnapshotStatus(); };
        globalThis.host_autosave_hold = function(on) {
            autosaveHold = !!on;
        };
        /* host_autosave_kick(): bring the PENDING autosave forward instead of
         * waiting out AUTOSAVE_QUIET_MS. A caller that already implements its
         * own idle-gesture debounce (e.g. dAVEBOx's session-fader idle save)
         * can ask the dirty-driven autosave to flush now rather than forcing
         * a full shadow_save_state_now() sweep of every slot/bus.
         *
         * No-op when nothing is dirty. Never bypasses hold, preset-preview
         * audition or set-change suppression — those are the SAME gates the
         * tick loop's own dirty-driven save checks
         * (`ready && !autosaveHold && !isPresetPreviewActive()`, itself only
         * reached once `nowMs >= autosaveSuppressUntil`); this only moves
         * `autosaveNotBefore` into the past so the NEXT such check reads
         * "ready" instead of waiting for the quiet period to elapse on its
         * own. */
        globalThis.host_autosave_kick = function() {
            if (autosaveDirtySlots || autosaveDirtyConfig || autosaveDirtyBuses) {
                autosaveNotBefore = Date.now();
            }
        };
        globalThis.host_exit_module = function() {
            debugLog("host_exit_module called by overtake module");
            if (toolOvertakeActive) {
                exitToolOvertake();
            } else {
                exitOvertakeMode();
            }
        };
        globalThis.host_suspend_overtake = function() {
            debugLog("host_suspend_overtake called by overtake module");
            suspendOvertakeMode();
        };
        globalThis.host_hide_module = function() {
            debugLog("host_hide_module called by overtake module");
            if (toolOvertakeActive) {
                hideToolOvertake();
            }
        };
        /* Expose file I/O to overtake modules */
        if (typeof host_write_file === "function") {
            globalThis.host_write_file = host_write_file;
        }
        if (typeof host_ensure_dir === "function") {
            globalThis.host_ensure_dir = host_ensure_dir;
        }
        if (typeof host_file_exists === "function") {
            globalThis.host_file_exists = host_file_exists;
        }
        if (typeof host_read_file === "function") {
            globalThis.host_read_file = host_read_file;
        }
        if (typeof host_system_cmd === "function") {
            globalThis.host_system_cmd = host_system_cmd;
        }
        /* Expose text entry to overtake modules */
        globalThis.host_open_text_entry = function(opts) {
            openTextEntry({
                title: opts.title || "Text Entry",
                initialText: opts.initialText || "",
                onAnnounce: announce,
                onConfirm: opts.onConfirm || function() {},
                onCancel: opts.onCancel || function() {}
            });
        };
        debugLog("loadOvertakeModule: param shims installed");

        /* Step 4: Load the module's UI script (after DSP + shims so module can use them) */
        debugLog("loadOvertakeModule: loading " + moduleInfo.uiPath);
        if (typeof shadow_load_ui_module === "function") {
            const result = shadow_load_ui_module(moduleInfo.uiPath);
            debugLog("loadOvertakeModule: shadow_load_ui_module returned " + result);
            if (!result) {
                deactivateLedQueue();
                overtakeModuleLoaded = false;
                overtakeModuleCallbacks = null;
                delete globalThis.host_module_set_param;
                delete globalThis.host_module_get_param;
                unloadOvertakeDsp();
                if (typeof shadow_set_overtake_mode === "function") {
                    shadow_set_overtake_mode(0);
                }
                return false;
            }
        } else {
            debugLog("loadOvertakeModule: shadow_load_ui_module not available");
            deactivateLedQueue();
            delete globalThis.host_module_set_param;
            delete globalThis.host_module_get_param;
            return false;
        }

        /* Step 5: Capture the module's callbacks */
        overtakeModuleCallbacks = {
            init: (globalThis.init !== savedInit) ? globalThis.init : null,
            tick: (globalThis.tick !== savedTick) ? globalThis.tick : null,
            onMidiMessageInternal: (globalThis.onMidiMessageInternal !== savedMidi) ? globalThis.onMidiMessageInternal : null,
            onUnload: (typeof globalThis.onUnload === "function") ? globalThis.onUnload : null,
            /* onResume(): optional. Called once each time the module is
             * resumed from suspend (init() is NOT re-run). See
             * invokeModuleOnResume for the module-facing contract. */
            onResume: (typeof globalThis.onResume === "function") ? globalThis.onResume : null
        };

        /* Restore shadow UI's globals */
        globalThis.init = savedInit;
        globalThis.tick = savedTick;
        globalThis.onMidiMessageInternal = savedMidi;
        if (typeof globalThis.onUnload === "function") delete globalThis.onUnload;
        if (typeof globalThis.onResume === "function") delete globalThis.onResume;

        debugLog("loadOvertakeModule: callbacks captured - init:" + !!overtakeModuleCallbacks.init +
                 " tick:" + !!overtakeModuleCallbacks.tick +
                 " midi:" + !!overtakeModuleCallbacks.onMidiMessageInternal);

        overtakeModuleLoaded = true;
        overtakeSuspendKeepsJs = !!(moduleInfo.capabilities && moduleInfo.capabilities.suspend_keeps_js);
        /* suspend_self_managed: the module uses Back for its own navigation and
         * calls host_suspend_overtake() when it decides to park. It implies
         * keeps-JS — the closure must stay alive to keep deciding + ticking. An
         * older host that predates this capability simply ignores it, so the
         * module degrades to a plain exit on Back. */
        overtakeSuspendSelfManaged = !!(moduleInfo.capabilities && moduleInfo.capabilities.suspend_self_managed);
        if (overtakeSuspendSelfManaged) overtakeSuspendKeepsJs = true;

        /* button_passthrough: array of CC numbers for buttons the module yields
         * to Move firmware (press events reach Move, LEDs stay Move-driven).
         * We push as a single CSV write because overtake_mode=2 makes
         * shadow_set_param fire-and-forget; multiple consecutive writes would
         * overwrite the shared buffer before the shim reads them. */
        const bp = moduleInfo.capabilities && moduleInfo.capabilities.button_passthrough;
        overtakePassthroughCCs = Array.isArray(bp) ? bp.slice().filter((c) => typeof c === "number" && c >= 0 && c < 128) : [];
        /* Blocking write: the caller (loadTool) fires more shadow_set_param
         * calls immediately after this returns. In overtake_mode=2 plain
         * shadow_set_param is fire-and-forget, which clobbers the request
         * before the shim reads it. */
        if (typeof shadow_set_param_timeout === "function") {
            shadow_set_param_timeout(0, "passthrough", overtakePassthroughCCs.join(","), 100);
        } else if (typeof shadow_set_param === "function") {
            shadow_set_param(0, "passthrough", overtakePassthroughCCs.join(","));
        }

        /* Step 6: Defer init() call - LEDs will be cleared progressively during loading screen.
         * Non-overtake tools don't own LEDs, so call init() immediately.
         * Modules with skip_led_clear capability skip LED clearing and init immediately
         * (e.g. song-mode wants Move's pad colors to stay visible). */
        const skipLedClear = moduleInfo.capabilities && moduleInfo.capabilities.skip_led_clear;
        if (skipOvertake || skipLedClear) {
            overtakeInitPending = false;
            debugLog("loadOvertakeModule: " + (skipOvertake ? "non-overtake" : "skip_led_clear") + ", calling init() immediately");
            if (overtakeModuleCallbacks && overtakeModuleCallbacks.init) {
                overtakeModuleCallbacks.init();
            }
        } else {
            overtakeInitPending = true;
            overtakeInitTicks = 0;
            ledClearIndex = 0;  /* Start LED clearing from beginning */
            debugLog("loadOvertakeModule: init deferred, LEDs will clear progressively");
        }

        return true;
    } catch (e) {
        debugLog("loadOvertakeModule error: " + e);
        deactivateLedQueue();
        overtakeModuleLoaded = false;
        overtakeModuleCallbacks = null;
        /* Clean up DSP and param shims on error */
        unloadOvertakeDsp();
        delete globalThis.host_module_set_param;
        delete globalThis.host_module_get_param;
        delete globalThis.host_exit_module;
        delete globalThis.host_suspend_overtake;
        if (typeof shadow_set_overtake_mode === "function") {
            shadow_set_overtake_mode(0);
        }
        return false;
    }
}

/* Fetch chain_params metadata from a component */
function getComponentChainParams(slot, componentKey) {
    /* Chain params are typically in module.json, but we query via get_param */
    const key = componentKey === "synth" ? "synth:chain_params" :
                componentKey === "fx1" ? "fx1:chain_params" :
                componentKey === "fx2" ? "fx2:chain_params" :
                componentKey === "fx3" ? "fx3:chain_params" :
                componentKey === "fx4" ? "fx4:chain_params" :
                componentKey === "midiFx" ? "midi_fx1:chain_params" : null;
    if (!key) return [];

    const json = getSlotParam(slot, key);
    if (!json) return [];

    try {
        return JSON.parse(json);
    } catch (e) {
        return [];
    }
}

/* Synthesize a minimal one-level ui_hierarchy from a component's chain_params
 * so a module lacking a real ui_hierarchy still gets the full hierarchy param
 * editor. Used in co-run (loadModuleUi is refused there, so a preset-less
 * module would otherwise dead-end on the bare "No presets" browser). The level
 * only needs each param's `key` — getParamMetadata() merges the real
 * min/max/type/options from hierEditorChainParams at edit time. Returns null
 * when there are no usable params (caller then keeps the preset-browser path). */
function buildSynthHierarchyFromChainParams(chainParams) {
    if (!Array.isArray(chainParams) || chainParams.length === 0) return null;
    const params = [];
    const knobs = [];
    for (const p of chainParams) {
        if (!p || !p.key) continue;
        params.push({ key: p.key, label: p.name || p.label || p.key });
        if (knobs.length < NUM_KNOBS) knobs.push(p.key);
    }
    if (params.length === 0) return null;
    return { levels: { root: { label: "Parameters", params: params, knobs: knobs } } };
}

/* Fetch ui_hierarchy from a component */
function getComponentHierarchy(slot, componentKey) {
    const key = componentKey === "synth" ? "synth:ui_hierarchy" :
                componentKey === "fx1" ? "fx1:ui_hierarchy" :
                componentKey === "fx2" ? "fx2:ui_hierarchy" :
                componentKey === "fx3" ? "fx3:ui_hierarchy" :
                componentKey === "fx4" ? "fx4:ui_hierarchy" :
                componentKey === "midiFx" ? "midi_fx1:ui_hierarchy" : null;
    if (!key) {
        debugLog(`getComponentHierarchy: no key for componentKey=${componentKey}`);
        return null;
    }

    const json = getSlotParam(slot, key);
    debugLog(`getComponentHierarchy: slot=${slot}, key=${key}, json=${json ? json.substring(0, 100) + '...' : 'null'}`);
    if (!json) return null;

    try {
        return JSON.parse(json);
    } catch (e) {
        return null;
    }
}

/* Fetch chain_params metadata from a Master FX slot */
function getMasterFxChainParams(fxSlot) {
    if (fxSlot < 0 || fxSlot >= activeFxBus.slotCount) return [];
    const key = fxBusSlotKey(fxSlot, "chain_params");
    const json = shadow_get_param(0, key);
    if (!json) return [];
    try {
        return JSON.parse(json);
    } catch (e) {
        return [];
    }
}

/* Fetch ui_hierarchy from a Master FX slot */
function getMasterFxHierarchy(fxSlot) {
    if (fxSlot < 0 || fxSlot >= activeFxBus.slotCount) return null;
    const key = fxBusSlotKey(fxSlot, "ui_hierarchy");
    const json = shadow_get_param(0, key);
    if (!json) return null;
    try {
        return JSON.parse(json);
    } catch (e) {
        return null;
    }
}

/* fetchPatchDetail -> shadow_ui_patches.mjs */

/* Fetch knob mappings for the selected slot */
function fetchKnobMappings(slot) {
    knobMappings = [];
    for (let i = 1; i <= NUM_KNOBS; i++) {
        const name = getSlotParam(slot, `knob_${i}_name`) || `Knob ${i}`;
        const value = getSlotParam(slot, `knob_${i}_value`) || "-";
        knobMappings.push({ cc: 70 + i, name, value });
    }
    lastKnobSlot = slot;
}

/* getDetailItems -> shadow_ui_patches.mjs */

/* SYNTH_PARAMS, FX_PARAMS -> shadow_ui_patches.mjs */

/* fetchComponentParams, enterComponentParams, formatParamValue,
 * adjustParamValue -> shadow_ui_patches.mjs */

function safeLoadJson(path) {
    try {
        const raw = std.loadFile(path);
        if (!raw) return null;
        return JSON.parse(raw);
    } catch (e) {
        return null;
    }
}

function loadSlotsFromConfig() {
    const data = safeLoadJson(CONFIG_PATH);
    if (!data || !Array.isArray(data.patches)) {
        return DEFAULT_SLOTS.map((slot) => ({ ...slot }));
    }
    /* Load saved slots, preserving both channel and name */
    const slotsFromConfig = data.patches.map((entry, idx) => {
        const channel = (typeof entry.channel === "number") ? entry.channel : (DEFAULT_SLOTS[idx]?.channel ?? 1 + idx);
        return {
            channel: channel,
            name: (typeof entry.name === "string") ? entry.name : (DEFAULT_SLOTS[idx]?.name ?? "Unknown")
        };
    });
    return slotsFromConfig;
}

function loadMasterFxFromConfig() {
    const data = safeLoadJson(CONFIG_PATH);
    return {
        id: (data && typeof data.master_fx === "string") ? data.master_fx : "",
        path: (data && typeof data.master_fx_path === "string") ? data.master_fx_path : ""
    };
}

function saveSlotsToConfig(nextSlots) {
    /* Read existing config to preserve fields written by C-side shadow_save_state()
     * (slot_volumes, slot_muted, slot_soloed, slot_forward_channels, etc.) */
    const existing = safeLoadJson(CONFIG_PATH) || {};
    existing.patches = nextSlots.map((slot, idx) => ({
        name: slot.name,
        channel: slot.channel,
        forward_channel: parseInt(getSlotParam(idx, "slot:forward_channel") || "-1")
    }));
    existing.master_fx = currentMasterFxId || "";
    try {
        host_write_file(CONFIG_PATH, JSON.stringify(existing, null, 2) + "\n");
    } catch (e) {
        /* ignore */
    }
}

/* The slot settings shadow_chain_config.json holds, read per slot in ONE
 * `chain:` bulk GET. Keep in step with the C writer in shadow_set_pages.c —
 * both write this file and the last one to run wins it whole, so a field
 * missing from either is silently dropped (test_autosave_units.sh cross-pins
 * the two). */
const CHAIN_CONFIG_KEYS = [
    "slot:volume", "slot:pan", "slot:receive_channel", "slot:forward_channel",
    "slot:muted", "slot:soloed", "slot:send_a", "slot:send_b",
    "slot:transpose", "slot:synth_volume",
    /* the channel strip, all five in one key (mix_strip.h): "low mid freq high comp" */
    "slot:strip",
];

/* A Move FX bus's saved fields (move_fx_meta.json), read in one bulk GET:
 * the six levels, then the channel strip as one key. */
const MOVE_STRIP_META_KEYS = ["volume", "pan", "send_a", "send_b", "muted", "soloed", "strip"];

/* A channel strip's five values from a `strip` read ("low mid freq high comp")
 * as the saved fields, and back. Flat / off when missing. */
const STRIP_FIELDS = ["eq_low", "eq_mid", "eq_mid_freq", "eq_high", "comp"];
const STRIP_DEFAULTS = [0, 0, 0.5, 0, 0];
const STRIP_RANGES = [[-15, 15], [-15, 15], [0, 1], [-15, 15], [0, 1]];
function stripFieldsFromWire(raw) {
    const parts = String(raw || "").trim().split(/\s+/);
    const out = {};
    STRIP_FIELDS.forEach((f, k) => {
        const v = parseFloat(parts[k]);
        out[f] = isFinite(v) ? v : STRIP_DEFAULTS[k];
    });
    return out;
}
function stripWireFromSaved(s) {
    return STRIP_FIELDS.map((f, k) => {
        const v = s ? s[f] : undefined;
        const [lo, hi] = STRIP_RANGES[k];
        return (typeof v === "number" && isFinite(v) && v >= lo && v <= hi) ? v : STRIP_DEFAULTS[k];
    }).join(" ");
}

/* One slot's CHAIN_CONFIG_KEYS values, in order — or null when ANY of them was
 * not answered: a failed request (timeout, overflow) or a `?` (the host did not
 * resolve that key). Never a partial array: the caller's defaults would fill
 * the gaps and be written as the user's settings. */
function readSlotConfigValues(slotIndex) {
    if (typeof shadow_get_params !== "function") return null;
    let raw = null;
    try { raw = shadow_get_params(slotIndex, "chain:", bulkEncodeItems(CHAIN_CONFIG_KEYS)); }
    catch (e) { raw = null; }
    if (raw === null || raw === undefined) return null;
    const vals = bulkDecode(String(raw));
    if (!vals || vals.length !== CHAIN_CONFIG_KEYS.length) return null;
    for (const v of vals) if (v === null) return null;
    return vals;
}

/* Save chain config (volumes, channels, mute/solo) to a per-set directory.
 * Mirrors what shadow_save_config_to_dir() did on the C side, but runs
 * on the UI thread to avoid blocking the audio thread. */
function saveChainConfigToDir(dir) {
    if (!dir) return false;
    const path = dir + "/shadow_chain_config.json";
    try {
        /* Every field below falls back to a DEFAULT when its value is empty,
         * so a round of failed reads would not error — it would quietly write
         * a file full of defaults over the user's settings. So EVERY slot is
         * read before anything is written, and one unanswered key refuses the
         * whole write (refusing to overwrite with defaults); the caller keeps
         * its dirty bits and retries. One bulk GET per slot: 8 round-trips
         * where this used to cost 81 single reads. */
        const perSlot = [];
        for (let i = 0; i < SHADOW_UI_SLOTS; i++) {
            const vals = readSlotConfigValues(i);
            if (!vals) {
                debugLog("saveChainConfigToDir: slot " + i + " params unreadable — skipping " +
                         "(refusing to overwrite with defaults)");
                return false;
            }
            perSlot.push(vals);
        }
        const cfgSlots = [];
        for (let i = 0; i < SHADOW_UI_SLOTS; i++) {
            const [volR, panR, chR, fwdR, mutedR, soloedR, sendAR, sendBR, transposeR, synthVolR, stripR] = perSlot[i];
            const vol = parseFloat(volR || "1");
            const pan = parseFloat(panR || "0.5");
            const ch = parseInt(chR || "0");
            const fwd = parseInt(fwdR || "-1");
            const muted = parseInt(mutedR || "0");
            const soloed = parseInt(soloedR || "0");
            const sendA = parseFloat(sendAR || "0");
            const sendB = parseFloat(sendBR || "0");
            /* Transpose was exposed as a slot setting and wired through the
             * shim (set + get, reset to 0 on start) but never serialised by
             * anything — so it silently reverted to 0 on every host start.
             * Reported on hardware 2026-08-05 as "the change didn't stick". */
            const transpose = parseInt(transposeR || "0", 10) || 0;
            const synthVol = parseFloat(synthVolR || "1");
            cfgSlots.push({ name: slots[i] ? slots[i].name : "", channel: ch, volume: vol, pan: isNaN(pan) ? 0.5 : pan, forward_channel: fwd, muted: muted, soloed: soloed, send_a: sendA, send_b: sendB, transpose: transpose, synth_volume: isNaN(synthVol) ? 1 : synthVol, ...stripFieldsFromWire(stripR) });
        }
        return !!host_write_file(path, JSON.stringify({ slots: cfgSlots }, null, 2) + "\n");
    } catch (e) {
        debugLog("saveChainConfigToDir error: " + e);
        return false;
    }
}

/* Load chain config (volumes, channels, mute/solo) from a per-set directory.
 * Mirrors what shadow_load_config_from_dir() did on the C side, but runs
 * on the UI thread to avoid blocking the audio thread. */
/* Save current RNBO graph name to a per-set directory.
 * Only writes if RNBO is running and returns a graph name. */
/* Helper: query an RNBO OSCQuery endpoint and return parsed VALUE, or null. */
function rnboGetValue(urlPath) {
    const tmpFile = "/data/UserData/schwung/tmp_rnbo_query.json";
    host_system_cmd('sh -c "wget -q -O ' + tmpFile + ' http://localhost:5678' + urlPath + ' 2>/dev/null"');
    const raw = host_read_file(tmpFile);
    if (!raw) return null;
    try {
        const data = JSON.parse(raw);
        if (data && data.VALUE !== undefined && data.VALUE !== null) return data.VALUE;
    } catch (e) {}
    return null;
}

/* Helper: send an OSC message with a string argument via UDP.
 * async=true (default) runs in background, async=false blocks until sent. */
function rnboSendOsc(path, value, async) {
    const script = "/data/UserData/schwung/modules/overtake/rnbo-runner/osc_send.py";
    const safeValue = value.replace(/"/g, "").replace(/'/g, "");
    const bg = (async !== false) ? " &" : "";
    host_system_cmd('sh -c "python3 ' + script + ' \'' + path + '\' \'' + safeValue + '\'' + bg + '"');
}

/* Save current RNBO graph name and state to a per-set directory.
 * Auto-saves the current RNBO state as a set preset named _schwung_{uuid}
 * so all parameter tweaks are captured without manual preset saves.
 * Only writes if RNBO is running and returns valid values. */
function saveRnboGraphToDir(dir) {
    if (!dir || typeof host_system_cmd !== "function") return;
    const graphName = rnboGetValue("/rnbo/inst/control/sets/current/name");
    if (!graphName || typeof graphName !== "string") return;
    /* Extract UUID from dir path (last path component) */
    const parts = dir.split("/");
    const uuid = parts[parts.length - 1];
    if (!uuid || uuid.length < 8) return;
    /* Auto-save current RNBO state as a set preset tied to this Schwung set.
     * Synchronous — must complete before we load the next set's preset. */
    const autoPresetName = "_schwung_" + uuid;
    rnboSendOsc("/rnbo/inst/control/sets/presets/save", autoPresetName, false);
    /* Brief pause to let RNBO persist the preset before we proceed */
    host_system_cmd('sh -c "sleep 0.2"');
    const state = { graph: graphName, auto_preset: autoPresetName };
    /* Also record the user's last loaded preset (if any) for reference */
    const userPreset = rnboGetValue("/rnbo/inst/control/sets/presets/loaded");
    if (userPreset && typeof userPreset === "string" && userPreset.length > 0 && !userPreset.startsWith("_schwung_")) {
        state.user_preset = userPreset;
    }
    host_write_file(dir + "/rnbo_state.json", JSON.stringify(state) + "\n");
    debugLog("SET_CHANGED: saved RNBO state: " + graphName + " auto_preset=" + autoPresetName);
}

/* Load RNBO graph and state from a per-set directory via OSC.
 * Loads the auto-saved preset (_schwung_{uuid}) to restore full state.
 * Only sends if there's saved state and RNBO is running. */
function loadRnboGraphFromDir(dir) {
    if (!dir || typeof host_system_cmd !== "function") return;
    /* Support both new format (rnbo_state.json) and old format (rnbo_graph.txt) */
    let graphName = null;
    let presetName = null;
    const stateRaw = host_read_file(dir + "/rnbo_state.json");
    if (stateRaw) {
        try {
            const state = JSON.parse(stateRaw);
            graphName = state.graph || null;
            /* Prefer auto_preset (full state), fall back to user_preset */
            presetName = state.auto_preset || state.user_preset || state.preset || null;
        } catch (e) {}
    }
    if (!graphName) {
        /* Fallback to old format */
        const old = host_read_file(dir + "/rnbo_graph.txt");
        if (old) graphName = old.trim();
    }
    if (!graphName) return;
    /* Check if RNBO is running */
    const currentGraph = rnboGetValue("/rnbo/inst/control/sets/current/name");
    if (currentGraph === null) return;  /* RNBO not running */
    /* Load graph (skip if already loaded) */
    if (currentGraph !== graphName) {
        rnboSendOsc("/rnbo/inst/control/sets/load", graphName);
        debugLog("SET_CHANGED: loading RNBO graph: " + graphName);
        /* Wait for graph to load before loading preset */
        if (presetName) {
            const script = "/data/UserData/schwung/modules/overtake/rnbo-runner/osc_send.py";
            const safeName = presetName.replace(/"/g, "").replace(/'/g, "");
            host_system_cmd('sh -c "sleep 3 && python3 ' + script + ' /rnbo/inst/control/sets/presets/load \'' + safeName + '\' &"');
            debugLog("SET_CHANGED: queued RNBO preset: " + presetName + " (3s delay)");
        }
    } else if (presetName) {
        /* Same graph, just load preset immediately */
        rnboSendOsc("/rnbo/inst/control/sets/presets/load", presetName);
        debugLog("SET_CHANGED: loading RNBO preset: " + presetName);
    }
}

function loadChainConfigFromDir(dir) {
    if (!dir) return;
    const path = dir + "/shadow_chain_config.json";
    try {
        /* ⭑ EVERY slot setting is per-set, so EVERY one is written on every
         * load: the saved value when the file has it, else the default. The
         * shim's slot settings are global and NOT reset per set, so a field
         * this skipped kept the PREVIOUS set's value — transpose leaked into a
         * new project (whose seeded config has none) and Module Level
         * (synth_volume) leaked across every switch, because nothing at
         * runtime ever read it back (only the boot loader,
         * shadow_set_pages.c). A missing or unreadable file is every slot at
         * its defaults, never "leave everything as it was". */
        let data = null;
        const raw = host_read_file(path);
        if (raw) { try { data = JSON.parse(raw); } catch (e) { data = null; } }
        const saved = (data && Array.isArray(data.slots)) ? data.slots : [];
        const num = (v, lo, hi, def) => (typeof v === "number" && isFinite(v) && v >= lo && v <= hi) ? v : def;
        for (let i = 0; i < SHADOW_UI_SLOTS; i++) {
            const s = (saved[i] && typeof saved[i] === "object") ? saved[i] : {};
            setSlotParamWithTimeout(i, "slot:volume", String(num(s.volume, 0, 4, 1.0)), 500);
            setSlotParamWithTimeout(i, "slot:pan", String(num(s.pan, 0, 1, 0.5)), 500);
            setSlotParamWithTimeout(i, "slot:receive_channel", String(typeof s.channel === "number" ? s.channel : (i + 1)), 500);
            setSlotParamWithTimeout(i, "slot:forward_channel", String(typeof s.forward_channel === "number" ? s.forward_channel : -1), 500);
            /* Mute and solo only when the file says so (as before): the shim's
             * mute also carries the boot feedback guard (slot:feedback_hold),
             * which a forced unmute here would cut across. Saved and seeded
             * configs always carry both. */
            if (typeof s.muted === "number") setSlotParamWithTimeout(i, "slot:muted", String(s.muted), 500);
            if (typeof s.soloed === "number") setSlotParamWithTimeout(i, "slot:soloed", String(s.soloed), 500);
            setSlotParamWithTimeout(i, "slot:transpose", String(num(s.transpose, -12, 12, 0) | 0), 500);
            setSlotParamWithTimeout(i, "slot:send_a", String(num(s.send_a, 0, 2, 0)), 500);
            setSlotParamWithTimeout(i, "slot:send_b", String(num(s.send_b, 0, 2, 0)), 500);
            setSlotParamWithTimeout(i, "slot:synth_volume", String(num(s.synth_volume, 0, 4, 1.0)), 500);
            /* the channel strip: flat / off when the file has none */
            setSlotParamWithTimeout(i, "slot:strip", stripWireFromSaved(s), 500);
        }
        debugLog("SET_CHANGED: loaded chain config from " + path + (data ? "" : " (none: defaults)"));
    } catch (e) {
        debugLog("loadChainConfigFromDir error: " + e);
    }
}

function refreshSlots() {
    let hostSlots = null;
    try {
        if (typeof shadow_get_slots === "function") {
            hostSlots = shadow_get_slots();
        }
    } catch (e) {
        hostSlots = null;
    }
    /* Always load config to get authoritative slot names */
    const configSlots = loadSlotsFromConfig();
    let newSlots;
    if (Array.isArray(hostSlots) && hostSlots.length) {
        newSlots = hostSlots.map((slot, idx) => ({
            channel: (typeof slot.channel === "number") ? slot.channel : (DEFAULT_SLOTS[idx] ? DEFAULT_SLOTS[idx].channel : 1 + idx),
            /* Prefer config name (set by save), fall back to shim name, then default */
            name: (configSlots[idx] && configSlots[idx].name) || slot.name || (DEFAULT_SLOTS[idx] ? DEFAULT_SLOTS[idx].name : "Unknown Patch")
        }));
    } else {
        newSlots = configSlots;
    }
    /* Only redraw if slot data actually changed */
    let changed = (newSlots.length !== slots.length);
    if (!changed) {
        for (let i = 0; i < newSlots.length; i++) {
            if (newSlots[i].name !== slots[i].name || newSlots[i].channel !== slots[i].channel) {
                changed = true;
                break;
            }
        }
    }
    slots = newSlots;
    if (selectedSlot >= slots.length) {
        selectedSlot = Math.max(0, slots.length - 1);
    }
    if (changed) {
        needsRedraw = true;
    }
}

/* parsePatchName, loadPatchList, findPatchIndexByName,
 * enterPatchBrowser, enterPatchDetail, PATCH_INDEX_NONE,
 * applyPatchSelection -> shadow_ui_patches.mjs */

/* ========== Slot Preset Save/Delete Functions ========== */

/* Check if current slot has an existing preset (vs "Untitled" or empty) */
function isExistingPreset(slotIndex) {
    const name = slots[slotIndex] ? slots[slotIndex].name : null;
    return name && name !== "" && name !== "Untitled";
}

/* Get dynamic settings items (excludes Delete for new presets) */
function getChainSettingsItems(slotIndex) {
    if (isExistingPreset(slotIndex)) {
        /* Existing preset: show all items (Save, Save As, Delete) */
        return CHAIN_SETTINGS_ITEMS;
    }
    /* New preset: hide Save As and Delete (only Save makes sense) */
    return CHAIN_SETTINGS_ITEMS.filter(function(item) {
        return item.key !== "save_as" && item.key !== "delete";
    });
}

/* findPatchByName -> shadow_ui_patches.mjs (imported) */

/* Generate default name from chain components */
function generateSlotPresetName(slotIndex) {
    const cfg = chainConfigs[slotIndex];
    if (!cfg) return "Untitled";

    const parts = [];
    if (cfg.synth && cfg.synth.module) {
        const abbrev = moduleAbbrevCache[cfg.synth.module] || cfg.synth.module.toUpperCase().slice(0, 3);
        parts.push(abbrev);
    }
    if (cfg.fx1 && cfg.fx1.module) {
        const abbrev = moduleAbbrevCache[cfg.fx1.module] || cfg.fx1.module.toUpperCase().slice(0, 2);
        parts.push(abbrev);
    }
    if (cfg.fx2 && cfg.fx2.module) {
        const abbrev = moduleAbbrevCache[cfg.fx2.module] || cfg.fx2.module.toUpperCase().slice(0, 2);
        parts.push(abbrev);
    }

    return parts.length > 0 ? parts.join(" + ") : "Untitled";
}

/* Query a slot:component state via shadow_get_param, retrying briefly if
 * the first call returns empty. The shim audio thread can be momentarily
 * busy during set-change / heavy SPI activity, which makes a single 100ms
 * round-trip race and return "" — silently dropping the save and losing
 * recent edits (diagnosed 2026-05-12). 3 retries adds up to ~400ms worst
 * case which is well under typical set-change duration. */
/*
 * A state read has THREE answers, and only retrying is right for one of them.
 *
 *   JSON/text  the component serialised its state
 *   ""         the channel served us and the module declares no `state` key
 *   null       the read did not complete (shadow_get_param returns JS_NULL on
 *              a refused claim or a timeout)
 *
 * `if (state)` collapsed the last two, so a module that legitimately
 * implements no `state` looked identical to a shim round-trip that timed out —
 * and the caller's bail-to-protect-a-good-file then abandoned the WHOLE slot's
 * autosave, including every other component in it. Silent by construction: the
 * protection that fires is the one designed to leave a good file alone.
 *
 * Branch on the RAW value before testing it for truthiness, because "" and
 * null are both falsy and by then the distinction is gone.
 */
function getSlotStateWithRetry(slotIndex, key) {
    let state = getSlotParam(slotIndex, key);
    if (state) return state;
    /* Served, and the module has nothing here. Retrying cannot change that. */
    if (state === "") return "";
    for (let attempt = 1; attempt <= 3; attempt++) {
        state = getSlotParam(slotIndex, key);
        if (state) {
            debugLog("getSlotStateWithRetry: slot " + slotIndex + " " +
                     key + " succeeded on retry " + attempt);
            return state;
        }
        if (state === "") return "";
    }
    return null;
}

/* Build patch JSON for saving
 * Note: save_patch expects raw chain content (synth, audio_fx at root)
 * with "custom_name" for the name. It wraps it with name/version/chain.
 */
function buildSlotPatchJson(slotIndex, name, forAutosave, moduleChanged) {
    const cfg = chainConfigs[slotIndex];
    if (!cfg) return null;

    /* Reason for moduleChanged: the "state query returned empty" guard
     * below exists to avoid clobbering a good file when a shim round-trip
     * times out. But it also blocks legitimate saves when the user swaps
     * to a module that doesn't implement get_param("state") at all. When
     * the signature differs from the last-saved one, the old file's state
     * is inapplicable anyway — save with whatever we have (possibly empty)
     * so the module selection survives a reboot. */
    const bailIfEmpty = forAutosave && !moduleChanged;

    /* Every NON-blob read below in ONE bulk round-trip (the state blobs stay
     * single reads — see getSlotParamsBulk). `pre(key)` answers from it, and
     * reads singly when the bulk failed or did not carry the key, so the
     * document is byte-identical to the one the single reads built. */
    const preKeys = ["slot:receive_channel", "slot:forward_channel", "midi_fx_pre_mode", "midi_fx_to_host",
                     "midi_fx_host_route", "knob_mappings", "buses:config", "lfo_config"];
    for (const [c, k] of [[cfg.synth, "synth"], [cfg.midiFx, "midi_fx1"], [cfg.fx1, "fx1"],
                          [cfg.fx2, "fx2"], [cfg.fx3, "fx3"], [cfg.fx4, "fx4"]]) {
        if (c && c.module) preKeys.push(k + ":bypassed");
    }
    const preVals = getSlotParamsBulk(slotIndex, preKeys);
    const pre = (key) => (preVals && Object.prototype.hasOwnProperty.call(preVals, key))
        ? preVals[key] : getSlotParam(slotIndex, key);

    const patch = {
        custom_name: name,
        input: "both",
        /* DECLARED HERE, filled in below, and the position is the point: an
         * object keeps a key's insertion position when it is reassigned, so
         * naming them ahead of every component puts them ahead of every opaque
         * `state` blob in the stringified document. bus_parse_section scans the
         * WHOLE document for "buses" and "main_sends" and takes the first hit,
         * so a module that stores a key by either name cannot answer for the
         * slot. JSON.stringify drops an undefined value, so a slot with no
         * buses still writes neither key. */
        main_sends: undefined,
        buses: undefined,
        synth: null,
        audio_fx: []
    };

    if (cfg.synth && cfg.synth.module) {
        /* Try to get full state from synth plugin */
        let synthConfig = cfg.synth.params || {};
        const stateJson = getSlotStateWithRetry(slotIndex, "synth:state");
        if (stateJson) {
            try {
                const state = JSON.parse(stateJson);
                synthConfig = { state: state };
            } catch (e) {
                /* State is not JSON (e.g. key=value pairs) — store as opaque string */
                synthConfig = { state: stateJson };
            }
        } else if (stateJson === null && bailIfEmpty) {
            /* The read FAILED (timeout / refused claim) AND the module is
             * unchanged — skip autosave rather than clobber a good file, which
             * would revert the synth to defaults.
             *
             * `=== null` is load-bearing: "" means the module declares no
             * `state`, which is an answer, not a failure. Bailing on that
             * abandoned the whole slot forever — see getSlotStateWithRetry. */
            debugLog("buildSlotPatchJson: slot " + slotIndex +
                     " synth:state read FAILED after retries — bailing (preserving existing slot_" +
                     slotIndex + ".json)");
            return null;
        }
        patch.synth = {
            module: cfg.synth.module,
            config: synthConfig,
            bypassed: parseInt(pre("synth:bypassed") || "0", 10) === 1 ? 1 : 0
        };
    }

    if (cfg.midiFx && cfg.midiFx.module) {
        /* Try to get full state from midi_fx plugin */
        let midiFxConfig = cfg.midiFx.params || {};
        const midiFxStateJson = getSlotStateWithRetry(slotIndex, "midi_fx1:state");
        if (midiFxStateJson) {
            try {
                const state = JSON.parse(midiFxStateJson);
                midiFxConfig = { state: state };
            } catch (e) {
                /* State is not JSON — store as opaque string */
                midiFxConfig = { state: midiFxStateJson };
            }
        } else if (midiFxStateJson === null && bailIfEmpty) {
            debugLog("buildSlotPatchJson: slot " + slotIndex +
                     " midi_fx1:state read FAILED after retries — bailing (preserving existing slot_" +
                     slotIndex + ".json)");
            return null;
        }
        patch.midi_fx = [{
            type: cfg.midiFx.module,
            params: midiFxConfig,
            bypassed: parseInt(pre("midi_fx1:bypassed") || "0", 10) === 1 ? 1 : 0
        }];
    }

    if (cfg.fx1 && cfg.fx1.module) {
        /* Try to get full state from fx1 plugin */
        let fx1Config = cfg.fx1.params || {};
        const fx1StateJson = getSlotStateWithRetry(slotIndex, "fx1:state");
        if (fx1StateJson) {
            try {
                const state = JSON.parse(fx1StateJson);
                fx1Config = { state: state };
            } catch (e) {
                /* State is not JSON (e.g. key=value pairs) — store as opaque string */
                fx1Config = { state: fx1StateJson };
            }
        } else if (fx1StateJson === null && bailIfEmpty) {
            debugLog("buildSlotPatchJson: slot " + slotIndex +
                     " fx1:state read FAILED after retries — bailing (preserving existing slot_" +
                     slotIndex + ".json)");
            return null;
        }
        patch.audio_fx.push({
            type: cfg.fx1.module,
            slot: 0,
            params: fx1Config,
            bypassed: parseInt(pre("fx1:bypassed") || "0", 10) === 1 ? 1 : 0
        });
    }
    if (cfg.fx2 && cfg.fx2.module) {
        /* Try to get full state from fx2 plugin */
        let fx2Config = cfg.fx2.params || {};
        const fx2StateJson = getSlotStateWithRetry(slotIndex, "fx2:state");
        if (fx2StateJson) {
            try {
                const state = JSON.parse(fx2StateJson);
                fx2Config = { state: state };
            } catch (e) {
                /* State is not JSON (e.g. key=value pairs) — store as opaque string */
                fx2Config = { state: fx2StateJson };
            }
        } else if (fx2StateJson === null && bailIfEmpty) {
            debugLog("buildSlotPatchJson: slot " + slotIndex +
                     " fx2:state read FAILED after retries — bailing (preserving existing slot_" +
                     slotIndex + ".json)");
            return null;
        }
        patch.audio_fx.push({
            type: cfg.fx2.module,
            slot: 1,
            params: fx2Config,
            bypassed: parseInt(pre("fx2:bypassed") || "0", 10) === 1 ? 1 : 0
        });
    }
    if (cfg.fx3 && cfg.fx3.module) {
        let fx3Config = cfg.fx3.params || {};
        const fx3StateJson = getSlotStateWithRetry(slotIndex, "fx3:state");
        if (fx3StateJson) {
            try {
                const state = JSON.parse(fx3StateJson);
                fx3Config = { state: state };
            } catch (e) {
                fx3Config = { state: fx3StateJson };
            }
        } else if (fx3StateJson === null && bailIfEmpty) {
            debugLog("buildSlotPatchJson: slot " + slotIndex +
                     " fx3:state read FAILED after retries — bailing (preserving existing slot_" +
                     slotIndex + ".json)");
            return null;
        }
        patch.audio_fx.push({
            type: cfg.fx3.module,
            slot: 2,
            params: fx3Config,
            bypassed: parseInt(pre("fx3:bypassed") || "0", 10) === 1 ? 1 : 0
        });
    }
    if (cfg.fx4 && cfg.fx4.module) {
        let fx4Config = cfg.fx4.params || {};
        const fx4StateJson = getSlotStateWithRetry(slotIndex, "fx4:state");
        if (fx4StateJson) {
            try {
                const state = JSON.parse(fx4StateJson);
                fx4Config = { state: state };
            } catch (e) {
                fx4Config = { state: fx4StateJson };
            }
        } else if (fx4StateJson === null && bailIfEmpty) {
            debugLog("buildSlotPatchJson: slot " + slotIndex +
                     " fx4:state read FAILED after retries — bailing (preserving existing slot_" +
                     slotIndex + ".json)");
            return null;
        }
        patch.audio_fx.push({
            type: cfg.fx4.module,
            slot: 3,
            params: fx4Config,
            bypassed: parseInt(pre("fx4:bypassed") || "0", 10) === 1 ? 1 : 0
        });
    }

    /* Include slot channel settings */
    const recvCh = pre("slot:receive_channel");
    const fwdCh = pre("slot:forward_channel");
    if (recvCh !== null) patch.receive_channel = parseInt(recvCh);
    if (fwdCh !== null) patch.forward_channel = parseInt(fwdCh);

    /* Include MIDI FX placement (Pre/Post) */
    const preMode = pre("midi_fx_pre_mode");
    if (preMode !== null) patch.midi_fx_pre_mode = parseInt(preMode) ? 1 : 0;
    /* ...and whether its generated notes also go to the host's sequencer. */
    const toHost = pre("midi_fx_to_host");
    if (toHost !== null) patch.midi_fx_to_host = parseInt(toHost) ? 1 : 0;
    /* ...and whether ALL its output goes back to the host instead of the synth. */
    const hostRoute = pre("midi_fx_host_route");
    if (hostRoute !== null) patch.midi_fx_host_route = parseInt(hostRoute) ? 1 : 0;

    /* Include knob mappings */
    const knobMappingsJson = pre("knob_mappings");
    if (knobMappingsJson) {
        try {
            const mappings = JSON.parse(knobMappingsJson);
            if (mappings && mappings.length > 0) {
                patch.knob_mappings = mappings;
            }
        } catch (e) {
            /* Ignore parse errors */
        }
    }

    /*
     * ---- BUSES ------------------------------------------------------------
     *
     * The producer half of the bus file format. chain_patch.c reads "buses"
     * and "main_sends" out of a saved slot, and until this block nothing wrote
     * them — which is worse than "buses do not persist": patch_info_t is zeroed
     * before the parse, so a document without the key arrives at
     * chain_bus_apply_patch as SLOT_BUSES absent buses and it RESETS all of
     * them. Loading any preset, or changing sets, would destroy a live bus kit
     * mid-session and say nothing.
     *
     * A FAILED READ BAILS THE WHOLE SAVE. Everywhere else in this function that
     * is the bail-if-empty rule for autosave only; here it applies to an
     * explicit save too, because the document we would otherwise write is not
     * merely missing a field — it is a document that DELETES the user's buses
     * the next time it is loaded. `""` is different and is not a failure: it is
     * a chain host that serves no bus keys at all, and it emits nothing.
     */
    /* A bulk answer is getSlotStateWithRetry's FIRST read: a value or "" is
     * final there too; only a failed bulk (null) takes the retrying path. */
    const busRaw = (preVals && typeof preVals["buses:config"] === "string")
        ? preVals["buses:config"] : getSlotStateWithRetry(slotIndex, "buses:config");
    if (busRaw !== "") {
        const busCfg = BusModel.parseBusesConfig(busRaw);
        if (busCfg.unresolved) {
            debugLog("buildSlotPatchJson: slot " + slotIndex +
                     " buses:config read FAILED — bailing (a document with no " +
                     "\"buses\" key WIPES them on load)");
            return null;
        }
        let busStateFailed = false;
        const fields = BusModel.busPatchFields(busCfg, (b, k) => {
            const raw = getSlotStateWithRetry(slotIndex,
                                              "bus" + (b + 1) + ":fx" + (k + 1) + ":state");
            if (raw === null) {
                /* The same tri-state rule the component saves use: null is a
                 * read that did not complete, "" is an insert that serves no
                 * state. Only the first may cost us the save. */
                if (bailIfEmpty) busStateFailed = true;
                return undefined;
            }
            if (!raw) return undefined;
            try { return JSON.parse(raw); } catch (e) { return raw; }
        });
        if (busStateFailed) {
            debugLog("buildSlotPatchJson: slot " + slotIndex +
                     " bus insert state read FAILED — bailing");
            return null;
        }
        if (fields) {
            /* main_sends FIRST: bus_parse_section scans the whole document for
             * it, and an insert's opaque state could carry the same key. */
            patch.main_sends = fields.main_sends;
            patch.buses = fields.buses;
        }
    }

    /* Include LFO config */
    const lfoConfigJson = pre("lfo_config");
    if (lfoConfigJson) {
        try {
            const lfos = JSON.parse(lfoConfigJson);
            if (lfos) {
                patch.lfos = lfos;
            }
        } catch (e) {
            /* Ignore parse errors */
        }
    }

    return JSON.stringify(patch);
}

/* Autosave all slot states to slot_state/slot_N.json */
/* onlySlot (optional): persist just that slot instead of all of them. Used by
 * the overtake autosave to spread a multi-slot flush across ticks — each slot
 * costs several get_param round-trips, so writing four at once inside one tick
 * would stall the overtake tool's frame. */
/* `forSnapshot`: a snapshot TAKE is an explicit gesture with no second chance,
 * so it writes with whatever the state reads answered (three retries each,
 * see getSlotStateWithRetry) rather than the autosave's bail-and-preserve —
 * a preserved file would copy STALE state into the snapshot and call it
 * current. A position whose read failed carries no state and the recall
 * counts it as "nostate" (upstream #385's rule). */
function autosaveAllSlots(onlySlot, forSnapshot) {
    /* Tracks whether the requested slot was actually written. Several paths
     * below `continue` deliberately (preset audition, a shim-reported-empty
     * slot, a state read that timed out) — all of them correct, all of them
     * silent. A caller that clears a dirty flag on the assumption a save
     * happened loses the user's edit permanently, which is exactly what the
     * overtake autosave did until this was threaded back. */
    let wrote = false;
    /* Never persist an uncommitted preset audition. While the user scrolls
     * User Presets, the live <prefix>:state is the previewed sound, not a
     * committed choice — saving it would let a slot silently adopt a preview
     * (e.g. if a periodic autosave or overtake-suspend teardown lands
     * mid-audition). previewActive clears on Load (commit) or Back (revert),
     * after which autosave resumes normally. */
    if (isPresetPreviewActive()) return false;
    for (let i = 0; i < SHADOW_UI_SLOTS; i++) {
        if (onlySlot !== undefined && i !== onlySlot) continue;
        /* Sync chainConfigs from DSP before checking - prevents clobbering
         * valid autosave files for slots we haven't navigated to yet.
         * The signature and the `dirty` flag come from ONE bulk read, and the
         * signature is reused below rather than read a second time (it was 12
         * single GETs per slot unit); a failed bulk reads them singly. */
        const sigVals = getSlotParamsBulk(i, SLOT_MODULE_SIGNATURE_KEYS.concat(["dirty"]));
        const sigRead = (k) => sigVals ? sigVals[k] : getSlotParam(i, k);
        const currentSig = slotModuleSignatureOf(sigRead);
        refreshSlotModuleSignature(i, currentSig);
        const cfg = chainConfigs[i];
        const hasSynth = cfg && cfg.synth && cfg.synth.module;
        const hasFx1 = cfg && cfg.fx1 && cfg.fx1.module;
        const hasFx2 = cfg && cfg.fx2 && cfg.fx2.module;
        /* fx3/fx4 are this fork's extra insert blocks — a slot holding only
         * those is NOT empty, and missing them here wrote `{}` over it. */
        const hasFx3 = cfg && cfg.fx3 && cfg.fx3.module;
        const hasFx4 = cfg && cfg.fx4 && cfg.fx4.module;
        const hasMidiFx = cfg && cfg.midiFx && cfg.midiFx.module;
        if (!hasSynth && !hasFx1 && !hasFx2 && !hasFx3 && !hasFx4 && !hasMidiFx) {
            /* Cross-check before clobbering: if the slot has a preset name
             * but the shim is reporting "no modules" AND the user did not
             * explicitly clear the slot via the picker, it's a transient
             * shim-side glitch (e.g. boot-time patch load failure
             * diagnosed 2026-04-18). Preserve the existing slot_N.json so
             * the next boot has a chance to reload it.
             *
             * slotUserCleared[i] = true means the user picked None for
             * every component in the slot, so the empty state is real and
             * must be persisted (otherwise removals never save — diagnosed
             * 2026-04-29). */
            const slotName = (slots[i] && slots[i].name) || "";
            if (!slotUserCleared[i] && !slotSeenLoaded[i] && slotName !== "") {
                /* Only guard when there's actually content on disk to protect.
                 * If slot_N.json is missing/empty, the chain-config name has
                 * drifted from the saved state — writing the empty marker is
                 * safe and stops the every-autosave log spam. */
                const existing = host_read_file(
                    activeSlotStateDir + "/slot_" + i + ".json");
                let hasSavedChain = false;
                if (existing) {
                    try {
                        const parsed = JSON.parse(existing);
                        hasSavedChain = !!(parsed && parsed.chain &&
                            ((parsed.chain.synth && parsed.chain.synth.module) ||
                             (parsed.chain.audio_fx && parsed.chain.audio_fx.length) ||
                             (parsed.chain.midi_fx && parsed.chain.midi_fx.length)));
                    } catch (e) { /* malformed → treat as no content */ }
                }
                if (hasSavedChain) {
                    debugLog("autosave: slot " + i + " shim reports empty but " +
                             "preset name=\"" + slotName + "\" and slot_" + i +
                             ".json has chain — preserving (likely shim glitch)");
                    slotDirtyCache[i] = false;
                    continue;
                }
                /* No saved chain on disk — chain-config name is stale. Fall
                 * through to write the empty marker so future autosaves stop
                 * tripping this branch. */
            }
            /* Empty slot - write empty marker to clear autosave */
            if (host_write_file(
                activeSlotStateDir + "/slot_" + i + ".json",
                "{}\n"
            )) {
                slotDirtyCache[i] = false;
                slotUserCleared[i] = false;
                if (onlySlot !== undefined) wrote = true;
            } else {
                debugLog("autosave: failed to write empty marker for slot " + i +
                         " — will retry next autosave");
            }
            continue;
        }

        const dirty = sigRead("dirty");
        slotDirtyCache[i] = (dirty === "1");

        const moduleChanged = currentSig !== lastSavedSlotSignature[i];
        const patchJson = buildSlotPatchJson(i, slots[i].name || "Untitled", !forSnapshot, moduleChanged);
        if (!patchJson) continue;

        /* Wrap with name, version, modified flag */
        const wrapper = {
            name: slots[i].name || "Untitled",
            version: 1,
            modified: slotDirtyCache[i],
            chain: JSON.parse(patchJson)
        };

        if (host_write_file(
            activeSlotStateDir + "/slot_" + i + ".json",
            JSON.stringify(wrapper, null, 2) + "\n"
        )) {
            lastSavedSlotSignature[i] = currentSig;
            if (onlySlot !== undefined) wrote = true;
        } else {
            debugLog("autosave: failed to write slot_" + i + ".json — " +
                     "keeping stale signature so the next autosave retries");
        }
    }
    return wrote;
}

/* Persist EVERY FX bus family, for the transition points whose contract is "all
 * state is now on disk" — set change, shutdown, and overtake entry/exit.
 *
 * Those points used to call saveMasterFxChainConfig() bare, which dispatches on
 * activeFxBus and therefore saved exactly ONE family: whichever bus the editor
 * happened to show last. With the editor on a send bus, a set change persisted
 * the sends and silently dropped master and Move — and the same on shutdown.
 * The bus files are per-set, so the loss landed on the outgoing set and was
 * invisible until that set was next loaded.
 *
 * Cost is irrelevant at these call sites: they are one-off transitions, not the
 * per-tick path, and the alternative is losing the user's work. */
function saveAllFxBusConfigs() {
    saveMasterFxChainConfig(true);
    saveSendFxChainConfig();
    saveMoveFxChainConfig();
}

/* One unit of dirty-driven autosave work: a single slot's chain, the slot
 * settings file (all slots, once per pass), or a single FX bus.
 *
 * Strictly one per tick. Every unit costs get_param round-trips — a Move bus
 * walks MOVE_FX_BLOCKS_JS blocks plus the shared strip meta — and a whole
 * flush inside one frame would stall the tick. Slots go first only because
 * they are the common case; the order carries no other meaning, and anything
 * not written this tick keeps its bit for the next.
 *
 * Each bus is persisted through its OWN saver rather than the editor's
 * dispatcher: activeFxBus reflects whichever bus was last opened on screen,
 * which is unrelated to the bus that actually changed. */
/* ==========================================================================
 * SNAPSHOT / RECALL — host bindings for the overtake module (item 18a,
 * 2026-09-05; ported from upstream #385 minus its gesture, toast and flags).
 *
 * TAKE reuses the autosave writers VERBATIM and copies the files they write
 * into `dir` — one serializer, not two. RECALL parses those files, plans
 * (shared/snapshot.mjs: id-guard, tri-state, counted skips) and puts the
 * STATE back through one bulk SET per slot per host tick — never load_file
 * (that reinstantiates and cuts tails), never N fire-and-forget SETs (one
 * frame each, and the mailbox stomp window between them). The job is
 * budgeted across ticks so a full rig never stalls the UI in one frame.
 * ========================================================================== */
const SNAPSHOT_BULK_BYTES = 60000;      /* under the 64 KB mailbox value */
let snapshotRecallJob = null;           /* { dir, batches, i, restored, skipped, reasons } */
/* "<dir>|<onlySlot>" -> Set of names this PROCESS last wrote real content into.
 * Lets a take blank only what falls out of scope instead of rewriting every
 * empty file; a key absent from the map is unknown and gets the full clear.
 * Not persisted on purpose — after a restart we cannot know what is on disk.
 * Never evicted either, which is deliberate and harmless: keys embed the set
 * uuid, so a project switch only ADDS keys (it can never mis-resolve one), and
 * the count is bounded by the dirs actually taken into — 16 device slots plus
 * an undo dir, plus 17 per track. */
const snapshotDirWritten = new Map();

function slotArg(v) { const n = (v === undefined || v === null || v === "") ? -1 : (v | 0); return (n >= 0 && n < SHADOW_UI_SLOTS) ? n : -1; }
function snapshotFileNames() {
    const names = [];
    for (let i = 0; i < SHADOW_UI_SLOTS; i++) names.push("/slot_" + i + ".json");
    for (let i = 0; i < 4; i++) names.push("/master_fx_" + i + ".json");
    for (const b of SEND_FX_BUSES)
        for (let s = 0; s < SEND_FX_SLOTS_JS; s++) names.push("/send_fx_" + b + "_" + s + ".json");
    for (let sl = 0; sl < MOVE_FX_SLOTS_JS; sl++)
        for (let b = 0; b < MOVE_FX_BLOCKS_JS; b++) names.push("/move_fx_" + sl + "_" + b + ".json");
    return names;
}

/* A TRACK's own Move FX bus, as file names and as prefixes (bus is 1-BASED, as
 * davebox's moveBusForChannel returns it; the files and the saver are 0-based).
 *
 * A track occupies ONE mixer position and which one depends on its route: a
 * Schwung track is chain slot t, a Move track is this bus. Capturing only the
 * slot meant a Move-routed track's snapshot restored its FADER but not the
 * effects on it (Josh, 2026-09-06: "track snapshots should include track
 * bus") — the levels were already in davebox.json, the FX blocks were in
 * nothing.
 *
 * ⚠ Deliberately the track's OWN bus only — never send A/B and never master
 * (Josh, same ruling: "no master bus/return params"). Those are SHARED across
 * tracks, so folding them into a track snapshot would mean recalling one track
 * silently changed another track's reverb. */
function moveBusFileNames(bus) {
    const out = [];
    const sl = (bus | 0) - 1;
    if (sl < 0 || sl >= MOVE_FX_SLOTS_JS) return out;
    for (let b = 0; b < MOVE_FX_BLOCKS_JS; b++) out.push("/move_fx_" + sl + "_" + b + ".json");
    return out;
}
function moveBusPrefixes(bus) {
    const out = [];
    const sl = (bus | 0) - 1;
    if (sl < 0 || sl >= MOVE_FX_SLOTS_JS) return out;
    for (let b = 0; b < MOVE_FX_BLOCKS_JS; b++) out.push("move_fx:" + (sl + 1) + ":fx" + (b + 1));
    return out;
}

/* prefix -> module id loaded RIGHT NOW, for every position a snapshot can
 * name. Slots and Master come from the mirrors JS already keeps; a send or
 * Move bus position has no mirror, so its `:name` is read — only for the
 * positions the snapshot actually holds (the caller passes them), never all 24. */
function snapshotLiveIds(busPrefixes, onlySlot, moveBus) {
    const live = {};
    for (let i = 0; i < SHADOW_UI_SLOTS; i++) {
        if (onlySlot >= 0 && i !== onlySlot) continue;
        const cfg = chainConfigs[i] || createEmptyChainConfig();
        live[i + ":synth"]    = (cfg.synth  && cfg.synth.module)  || "";
        live[i + ":midi_fx1"] = (cfg.midiFx && cfg.midiFx.module) || "";
        /* The second MIDI FX has no config field of its own — read it. */
        live[i + ":midi_fx2"] = String(getSlotParam(i, "midi_fx2:module") || "");
        for (let k = 1; k <= 4; k++) {
            const c = cfg["fx" + k];
            live[i + ":fx" + k] = (c && c.module) || "";
        }
    }
    if (onlySlot >= 0) {
        /* A track recall reads its OWN bus and nothing else — four name reads,
         * not the 24 a session recall does. */
        for (const pfx of moveBusPrefixes(moveBus)) {
            const name = shadow_get_param(0, pfx + ":name");
            live[pfx] = (name === null || name === undefined) ? "" : String(name);
        }
        return live;
    }
    /* ⚠ THE SHIM, not masterFxConfig. That mirror learns about a position only
     * when this file loads it or the master save adopts the shim's answer, so
     * a module loaded or MOVED by writing the shim directly (an overtake
     * tool's `master_fx:fx:move`) leaves it stale — and a stale id that still
     * matches the snapshot writes one module's state blob into another. It is
     * also shared with whichever bus the host editor last opened. A failed
     * read (null) falls back to the mirror: no worse than before. */
    for (let i = 1; i <= 4; i++) {
        const shimId = masterFxShimValue(i - 1, "name");
        live["master_fx:fx" + i] = shimId !== null ? String(shimId)
            : ((masterFxConfig["fx" + i] || {}).module || "");
    }
    /* EVERY bus position, not only those the snapshot recorded (Josh,
     * 2026-09-05): a position with a module now and no record is "added since
     * the save" and gets bypassed by the plan. The host keeps no in-memory
     * config for the send / Move buses, so this is one name read per position
     * (8 + 16) — on a recall only, inside the freeze Josh accepted for it. */
    const busAll = [];
    for (const b of SEND_FX_BUSES)
        for (let s = 0; s < SEND_FX_SLOTS_JS; s++) busAll.push("send_fx:" + b + ":fx" + (s + 1));
    for (let sl = 0; sl < MOVE_FX_SLOTS_JS; sl++)
        for (let b = 0; b < MOVE_FX_BLOCKS_JS; b++) busAll.push("move_fx:" + (sl + 1) + ":fx" + (b + 1));
    for (const pfx of busAll.concat(busPrefixes || [])) {
        if (pfx in live) continue;
        const name = shadow_get_param(0, pfx + ":name");
        live[pfx] = (name === null || name === undefined) ? "" : String(name);
    }
    return live;
}

/* The capture scope for the Undo before-image, as file names this file can
 * copy. The DERIVATION is pure and lives in shared/snapshot.mjs
 * (scopeForWrites), where it is unit-tested; all this adds is the mapping from
 * families to the on-disk names, which needs this file's own layout
 * constants. */
function snapshotScopeForWrites(writes) {
    const sc = scopeForWrites(writes, SHADOW_UI_SLOTS);
    const names = [];
    for (const i of sc.slots) names.push("/slot_" + i + ".json");
    if (sc.master) for (let i = 0; i < 4; i++) names.push("/master_fx_" + i + ".json");
    if (sc.send) for (const b of SEND_FX_BUSES)
        for (let s = 0; s < SEND_FX_SLOTS_JS; s++) names.push("/send_fx_" + b + "_" + s + ".json");
    if (sc.move) for (let sl = 0; sl < MOVE_FX_SLOTS_JS; sl++)
        for (let b = 0; b < MOVE_FX_BLOCKS_JS; b++) names.push("/move_fx_" + sl + "_" + b + ".json");
    return { slots: sc.slots, master: sc.master, send: sc.send, move: sc.move, names };
}

/* `scope` (optional) restricts the flush and the copy — see
 * snapshotScopeForWrites. null means the whole device, which is what a
 * user-facing save still takes. */
function hostSnapshotTake(dir, onlySlot, scope, moveBus) {
    if (!dir || typeof dir !== "string") return JSON.stringify({ ok: false, error: "no dir" });
    if (typeof host_ensure_dir === "function") host_ensure_dir(dir);
    if (onlySlot === undefined) onlySlot = -1;
    /* Flush live state to the set dir through the normal writers. The slot
     * writer is asked NOT to bail on a failed read (see autosaveAllSlots). A
     * TRACK take flushes and copies that one slot plus, for a Move-routed
     * track, its own bus — see moveBusFileNames. */
    const t0 = Date.now();
    if (scope) { for (const i of scope.slots) autosaveAllSlots(i, true); }
    else autosaveAllSlots(onlySlot >= 0 ? onlySlot : undefined, true);
    const t1 = Date.now();
    if (onlySlot >= 0) {
        /* A TRACK take flushes its own bus and nothing else. saveMoveFxChainConfig
         * already takes a 0-based bus filter, so this is ONE bus (4 positions),
         * not the 16 the session path walks — a track recall must not get
         * slower for gaining its bus. Skipped when the scope says the plan
         * writes no bus position. */
        if (moveBusFileNames(moveBus).length && (!scope || scope.move)) saveMoveFxChainConfig((moveBus | 0) - 1);
    } else if (scope) {
        if (scope.master) saveMasterFxChainConfig(true);
        if (scope.send)   saveSendFxChainConfig();
        if (scope.move)   saveMoveFxChainConfig();
    } else {
        saveMasterFxChainConfig(true); saveSendFxChainConfig(); saveMoveFxChainConfig();
    }
    const t2 = Date.now();
    /* ⚠⚠ EVERY name is WRITTEN, even when the flush was scoped — only the
     * CONTENT is scoped. The Undo dir is a single reused path per project
     * (davebox's undoDir()), nothing ever clears it, and no host binding
     * removes a file. So a take that writes only its in-scope names leaves the
     * PREVIOUS recall's files sitting in the dir, and Undo reads the dir with
     * snapshotRecords(), which walks every name regardless of what was last
     * written — it would restore slots the recall never touched, to a state
     * from some earlier recall, and across reboots.
     *
     * The unscoped take used to make that impossible by rewriting all 36 files
     * every time; scoping the copy would have reintroduced it through a side
     * door. Writing "{}\n" for the out-of-scope names costs nothing worth
     * counting IF it is only done when needed, and "{}\n" parses to ZERO
     * records in both parseSlotSnapshot and parseBusSnapshot, which is exactly
     * right: the recall is not touching those positions, so Undo has nothing
     * to put back there. The 475 ms was always the FLUSH, and the flush is
     * still scoped.
     *
     * ⚠ "costs nothing" was measured with the WRONG instrument the first time.
     * A python read+write of all 37 files on the device's own ext4 is 3-9 ms,
     * and that was quoted as the cost — but through host_write_file (QuickJS
     * binding, temp-then-rename per file) the same 36 files measured 86-96 ms
     * on device. The proxy was out by ~10x, and the clear became the single
     * largest phase of the gesture.
     *
     * So the clear is now a DELTA. snapshotDirWritten remembers which names
     * this process last wrote real content into for a given dir; the next take
     * blanks only those that fall out of scope, and leaves names already known
     * empty alone. A dir this process has not written before is unknown — it
     * may hold a previous session's files, which is exactly the staleness this
     * whole block exists to prevent — so the FIRST take into it still clears
     * everything. Steady state is 0-2 writes instead of 34. */
    const names = onlySlot >= 0
        ? ["/slot_" + onlySlot + ".json"].concat(moveBusFileNames(moveBus))
        : snapshotFileNames();
    const inScope = scope ? new Set(scope.names) : null;
    const prevHeld = snapshotDirWritten.get(dir + "|" + onlySlot + "|" + (moveBus | 0)) || null;   /* null = unknown, clear all */
    /* Then copy. host_write_file is temp-then-rename, so a failed take leaves
     * the previous snapshot's file whole. */
    let copied = 0, wrote = 0, positions = 0;
    const held = new Set();
    for (const name of names) {
        let content = null;
        if (!inScope || inScope.has(name)) {
            try { content = host_read_file(activeSlotStateDir + name); } catch (e) { content = null; }
            if (content && content.length > 3) { positions++; held.add(name); }
        } else if (prevHeld && !prevHeld.has(name)) {
            continue;         /* already blank from our own last take — leave it */
        }
        wrote++;
        /* ⚠ A FAILED write means the file still holds whatever it held —
         * host_write_file is temp-then-rename, so a failure leaves the previous
         * content WHOLE. Recording it as blank would poison the record for the
         * rest of the process: the next take would skip it as "already blank"
         * and Undo would restore a state from two recalls ago, and it would
         * never self-heal because only an UNKNOWN dir gets the full clear.
         * In-scope names are already added to `held` from the read, which is
         * the safe direction; this is the blanking path's half of that. */
        if (host_write_file(dir + name, content || "{}\n")) copied++;
        else held.add(name);
    }
    /* ⚠ The key must name EVERY input the NAME LIST depends on, because the
     * skip above reads "absent from prevHeld" as "we blanked it" — which is
     * only true while the list is fixed for a key. It depends on onlySlot (a
     * track take's list is its slot, a session take's is 36) AND on moveBus (a
     * Move-routed track's list is its slot plus four bus files; the same track
     * on route 0 is the slot alone).
     *
     * Keyed on the dir alone, one `host_snapshot_take(D, 3)` would claim the
     * other 35 names are blank forever. Keyed without the bus, a track that
     * changes route between recalls leaves its old bus files unblanked and
     * then SKIPPED — Undo would restore that bus from two recalls ago. Both
     * were found by review rather than by these tests. */
    snapshotDirWritten.set(dir + "|" + onlySlot + "|" + (moveBus | 0), held);
    /* Phase timings, so a slow take names its phase instead of us inferring it
     * from a total (device, 2026-09-06 — the slot/bus split had to be guessed
     * from a track take once already). */
    debugLog("snapshot: took " + copied + "/" + names.length + " files (" +
             positions + " occupied) into " + dir + (onlySlot >= 0 ? " (slot " + onlySlot + ")" : "") +
             (scope ? " [scoped: " + scope.slots.length + " slot(s)" +
                      (scope.master ? " master" : "") + (scope.send ? " send" : "") +
                      (scope.move ? " move" : "") + "]" : "") +
             " — slots " + (t1 - t0) + " ms, buses " + (t2 - t1) + " ms, copy " + (Date.now() - t2) +
             " ms (" + wrote + " written, " + (names.length - wrote) + " already blank)");
    /* `ok` is about the writes we ATTEMPTED — a name skipped because it is
     * already blank is a success, not a missing file. This replaced
     * `copied === names.length`, which counted names that were never
     * attempted. ⚠ It is NOT a guard against a vacuous true: in the steady
     * state an empty scope writes nothing and `0 === 0` still reports ok, and
     * that is correct — nothing needed doing. The undo unit it authorises is
     * davebox's own mixer/seq half, which was written separately. */
    return JSON.stringify({ ok: copied === wrote, copied, wrote, positions });
}

function snapshotRecords(dir, onlySlot, moveBus) {
    const records = [];
    const busPrefixes = [];
    const read = (name) => { try { return host_read_file(dir + name); } catch (e) { return null; } };
    /* Slot records carry a per-slot prefix so one flat liveIds map can address
     * all eight slots plus the buses without nine separate plans. */
    for (let i = 0; i < SHADOW_UI_SLOTS; i++) {
        if (onlySlot >= 0 && i !== onlySlot) continue;
        const content = read("/slot_" + i + ".json");
        if (!content) continue;
        for (const r of parseSlotSnapshot(content))
            records.push({ ...r, slot: i, prefix: i + ":" + r.prefix, key: r.prefix });
    }
    const trackBusNames = onlySlot >= 0 ? moveBusFileNames(moveBus) : null;
    const bus = (name, pfx) => {
        /* A track snapshot carries ONE bus — its own — and no send or master
         * (Josh, 2026-09-06). A session snapshot carries them all. */
        if (trackBusNames && trackBusNames.indexOf(name) < 0) return;
        const content = read(name);
        if (!content) return;
        for (const r of parseBusSnapshot(content, pfx)) {
            records.push({ ...r, slot: 0, key: pfx });
            if (pfx.indexOf("master_fx:") !== 0) busPrefixes.push(pfx);
        }
    };
    for (let i = 0; i < 4; i++) bus("/master_fx_" + i + ".json", "master_fx:fx" + (i + 1));
    for (const b of SEND_FX_BUSES)
        for (let s = 0; s < SEND_FX_SLOTS_JS; s++) bus("/send_fx_" + b + "_" + s + ".json", "send_fx:" + b + ":fx" + (s + 1));
    for (let sl = 0; sl < MOVE_FX_SLOTS_JS; sl++)
        for (let b = 0; b < MOVE_FX_BLOCKS_JS; b++) bus("/move_fx_" + sl + "_" + b + ".json", "move_fx:" + (sl + 1) + ":fx" + (b + 1));
    return { records, busPrefixes };
}

/* `undoDir` (optional): take the Undo before-image as part of THIS call,
 * scoped to the positions the plan is about to write.
 *
 * It lives here rather than in davebox's gesture for two reasons, both about
 * the cost that made recall feel slow on the device (2026-09-06):
 *   1. the SCOPE is `plan.writes`, which only exists once the plan is built;
 *   2. building the plan needs snapshotLiveIds(), whose bus half is ~24 name
 *      reads over SPI. Done as two separate host calls, the before-take and
 *      the recall each paid for their own live reads AND the take captured all
 *      36 positions. One call computes the live map once and captures only
 *      what it is about to overwrite.
 * The take necessarily happens BEFORE any write — that is the whole contract
 * of a before-image. `undoOk` in the result says whether Undo has something to
 * go back to; davebox registers the undo unit only when it is true. */
function hostSnapshotRecall(dir, onlySlot, undoDir, moveBus) {
    if (!dir || typeof dir !== "string") return JSON.stringify({ ok: false, error: "no dir" });
    if (snapshotRecallJob) return JSON.stringify({ ok: false, error: "recall in progress", pending: true });
    if (onlySlot === undefined) onlySlot = -1;
    /* ⚠ MIGRATION. A track snapshot taken before track snapshots carried a bus
     * has no move_fx files at all. Reading the live bus ids anyway would make
     * planRestore treat all four positions as "added since the save" and
     * BYPASS every FX block on that track's bus — on the user's existing
     * snapshots, the moment they recall one. The same applies to a snapshot
     * taken while the track was route 0 or 2.
     *
     * A snapshot that HAS a bus half always has all four files, even when the
     * positions are empty (the take writes "{}\n"), so their presence is the
     * format test. Absent, the bus is dropped from this recall entirely and
     * the old behaviour is preserved exactly. */
    let effBus = moveBus | 0;
    if (onlySlot >= 0 && effBus > 0) {
        let hasBusHalf = false;
        for (const n of moveBusFileNames(effBus)) {
            let c = null;
            try { c = host_read_file(dir + n); } catch (e) { c = null; }
            if (c) { hasBusHalf = true; break; }
        }
        if (!hasBusHalf) {
            debugLog("snapshot: " + dir + " has no bus half (pre-bus track snapshot) — recalling the slot only");
            effBus = 0;
        }
    }
    const { records, busPrefixes } = snapshotRecords(dir, onlySlot, effBus);
    /* ⚠ ZERO RECORDS IS A SNAPSHOT, NOT A FAILURE (device, 2026-09-05): a new
     * project whose tracks are all Move-routed and whose buses were empty at
     * the take has nothing for the host to restore — and davebox's own half
     * (mixer, Move bus levels) still applies, and every FX position that
     * holds a module NOW was added since the save and gets bypassed by the
     * plan. Treating it as "no snapshot" read as RECALL FAILED on every tap. */
    if (records.length === 0) debugLog("snapshot: no host records in " + dir + " — davebox's half and the added-since bypasses still apply");
    /* ⚠ The id-guard compares against the chainConfigs MIRROR, and the mirror
     * has to be fresh or the guard is worse than useless: a stale id that
     * still matches the snapshot lets a state blob be written into a module
     * that is no longer there.
     *
     * This used to be free and accidental. The before-take ran FIRST and its
     * autosaveAllSlots() called refreshSlotModuleSignature() on all 8 slots,
     * so the mirror was always resynced immediately before liveIds was built.
     * Folding the take into this function inverted that order, and the only
     * other refresh is a periodic ~30-tick sweep — so the guarantee was lost
     * without anything saying so.
     *
     * It is restored for the slots the SNAPSHOT NAMES rather than all eight:
     * those are the only ones whose recorded module id is compared against a
     * live one, and they are the case where staleness actually corrupts. A
     * signature is 6 get_params, so all eight would cost ~48 SPI round-trips
     * — a third of the saving this change exists for — to close a window the
     * periodic sweep already bounds. Slots absent from the snapshot are only
     * consulted for "added since the save", whose worst case is an FX left
     * un-bypassed. */
    /* ⚠ A BUS record carries slot: 0 (snapshotRecords), so filter on the
     * prefix, not the index — refreshing on a bus record would resync slot 0
     * for a snapshot that never mentions it. */
    const seen = [];
    for (const r of records) {
        const p = String((r && r.prefix) || "");
        if (p.indexOf("master_fx:") === 0 || p.indexOf("send_fx:") === 0 || p.indexOf("move_fx:") === 0) continue;
        const i = r.slot | 0;
        if (i >= 0 && i < SHADOW_UI_SLOTS && seen.indexOf(i) < 0) { seen.push(i); refreshSlotModuleSignature(i); }
    }
    /* A chain holding the snapshot's modules in ANOTHER ORDER (insert FX were
     * moved since the take) is moved back first — planReorders — so the
     * restore below finds each module where the snapshot put it, instead of
     * skipping them all as swapped. The plan is built against the order the
     * moves will leave. */
    const reorder = planReorders(records, snapshotLiveIds(busPrefixes, onlySlot, effBus));
    let plan = planRestore(records, reorder.live);
    /* The before-image, scoped to what the plan will actually touch — taken
     * BEFORE the moves, so Undo brings the old order back too. */
    let undoOk = false;
    if (undoDir) {
        let res = null;
        try { res = JSON.parse(hostSnapshotTake(undoDir, onlySlot, snapshotScopeForWrites(plan.writes), effBus)); }
        catch (e) { res = null; }
        undoOk = !!(res && res.ok);
        if (!undoOk) debugLog("snapshot: before-take for undo FAILED into " + undoDir + " — recall proceeds without an undo");
    }
    /* The moves, one at a time; a chain stops at its first refusal (a render
     * still in flight, a module gone since the read). `moved` goes back to the
     * caller, whose own references to positions (automation, macros) follow a
     * move the same way they follow one it made itself. */
    const moved = [];
    const refused = new Set();
    for (const mv of reorder.moves) {
        if (refused.has(mv.scope)) continue;
        let ok = false;
        try { ok = !!shadow_set_param(mv.slot, mv.key, mv.from + ">" + mv.to); } catch (e) { ok = false; }
        if (ok) moved.push({ scope: mv.scope, from: mv.from, to: mv.to });
        else { refused.add(mv.scope); debugLog("snapshot: move " + mv.key + " " + mv.from + ">" + mv.to + " refused — that chain keeps its order"); }
    }
    for (const mv of moved)
        if (/^\d+:$/.test(mv.scope)) refreshSlotModuleSignature(parseInt(mv.scope, 10));
    if (moved.length) debugLog("snapshot: " + moved.length + " insert FX move(s) put the saved order back");
    /* A refusal leaves that chain somewhere between the two orders: plan again
     * against what is really there, so the id-guard still stands. */
    if (refused.size) plan = planRestore(records, snapshotLiveIds(busPrefixes, onlySlot, effBus));
    for (const r of plan.reasons) {
        debugLog("snapshot: skipped " + r.prefix + " (" + r.reason +
                 (r.was ? ", was " + r.was : "") + (r.now ? ", now " + r.now : "") + ")");
    }
    for (const a of (plan.added || []))
        debugLog("snapshot: " + a.prefix + " holds " + a.now + " which was not there at the save — bypassing it");
    const batches = batchWrites(plan.writes, SNAPSHOT_BULK_BYTES);
    snapshotRecallJob = { dir, batches, i: 0, restored: 0, failed: 0, added: plan.added || [],
                          skipped: plan.skipped, reasons: plan.reasons, total: plan.writes.length };
    /* INSTANT (Josh, 2026-09-05: "I'm fine with a brief screen freeze if that's
     * the trade-off for instant recall"): every batch is written back-to-back
     * in THIS call — one bulk SET per slot, each one SPI frame — so a full rig
     * lands in a few tens of milliseconds and the UI freezes for exactly that
     * long. The per-tick budget that used to spread it out is gone; the job
     * object stays so the finish work (cache drop, grid refresh, the result)
     * runs once, in one place, and status answers "done" the moment we return. */
    while (snapshotRecallJob) snapshotRecallTick();
    return JSON.stringify(Object.assign(JSON.parse(hostSnapshotStatus()), { ok: true, undoOk, moved }));
}

/* Drive the job: one bulk SET per step. Called back-to-back by hostSnapshotRecall
 * (instant recall) — the tick hook only ever finds it idle now and is harmless. */
function snapshotRecallTick() {
    const job = snapshotRecallJob;
    if (!job) return;
    if (job.i < job.batches.length) {
        const b = job.batches[job.i++];
        let ok = false;
        try { ok = !!shadow_set_params(b.slot, "chain:", bulkEncodeItems(b.items), false); }
        catch (e) { ok = false; }
        if (ok) job.restored += b.positions.length;
        else {
            job.failed += b.positions.length;
            for (const p of b.positions) job.reasons.push({ prefix: p, reason: "refused" });
            debugLog("snapshot: bulk SET refused for slot " + b.slot + " (" + b.positions.join(",") + ")");
        }
    }
    if (job.i >= job.batches.length) {
        /* Every value a knob path is holding describes the sound from before
         * the recall (upstream's hardware lesson: the first turn after a
         * recall departed from the PRE-recall number and wrote the tweak back
         * over what had just been restored). Drop the caches. */
        invalidateKnobValueCache();
        paramPagesRefreshTrailing();     /* the grid's "My Presets" rides on the state blob just replaced */
        needsRedraw = true;
        debugLog("snapshot: restored " + job.restored + ", skipped " + (job.skipped + job.failed));
        snapshotRecallJob = null;
        snapshotLastResult = { ok: true, pending: false, restored: job.restored,
                               skipped: job.skipped + job.failed, reasons: job.reasons,
                               added: job.added.length, addedList: job.added.map((a) => a.prefix) };
    }
}
let snapshotLastResult = null;

function hostSnapshotStatus() {
    const job = snapshotRecallJob;
    if (job) return JSON.stringify({ ok: true, pending: true, done: job.i, total: job.batches.length,
                                     restored: job.restored, skipped: job.skipped + job.failed });
    return snapshotLastResult ? JSON.stringify(snapshotLastResult) : "null";
}

/* Run one autosave unit inside an `autosave.<kind>` span, so a trace shows
 * which unit a slow tick paid for (and its param.get children under it).
 * host_trace_begin returns 0 when tracing is off and the pair is then free;
 * the finally keeps the pair balanced within the tick if a saver throws. */
function autosaveTraced(kind, fn) {
    const h = host_trace_begin("autosave." + kind);
    try { return fn(); }
    finally { host_trace_end(h); }
}

function saveOneDirtyUnit() {
    for (let slot = 0; slot < SHADOW_UI_SLOTS; slot++) {
        const bit = 1 << slot;
        if ((autosaveDirtySlots & bit) && !(autosaveDeferredSlots & bit)) {
            /* Clear the bit ONLY if the slot was really written.
             *
             * Reading a synth's state needs a round trip through the param
             * mailbox, and while an overtake tool owns the device that mailbox
             * is busy — the read times out and buildSlotPatchJson bails rather
             * than clobber a good file with defaults. That bail is correct, but
             * clearing the dirty bit in front of it threw the user's edit away:
             * observed on hardware 2026-08-05, where a transpose change logged
             * a save and never reached disk.
             *
             * Keeping the bit means we simply try again on a later tick, and
             * the tool is not busy forever — the retry lands as soon as the
             * mailbox goes quiet, which is also when the read was always going
             * to succeed. */
            /* Two different files, and a slot edit can touch either — so they
             * are two DIRTY MASKS (host/shadow_dirty_policy.h) and two units.
             *   slot_N.json           — the CHAIN (synth/FX state blobs): here
             *   shadow_chain_config.json — the SLOT's own settings: volume,
             *                              channel, mute/solo, sends, transpose;
             *                              the config unit below, once per pass
             * Writing only the first is why a slot:transpose change survived
             * nothing on 2026-08-05: the chain file was the only thing this
             * path ever wrote, and transpose does not live there.
             *
             * Each unit clears only its own bits. That used to be unsafe for a
             * synth that serves no state (it would retry forever); it is not
             * now, because "" is an answer (getSlotStateWithRetry) and such a
             * slot writes. A unit that DOES fail is deferred for the rest of the
             * pass rather than blocking the units queued behind it. */
            const wroteChain = autosaveTraced("slot", () => autosaveAllSlots(slot));
            if (wroteChain) {
                autosaveDirtySlots &= ~bit;
                debugLog("autosave: slot " + slot + " chain written");
            } else {
                /* Back off briefly so a busy mailbox is not hammered every
                 * tick; the bit stays set, so nothing is lost. */
                autosaveDeferredSlots |= bit;
                autosaveNotBefore = Date.now() + AUTOSAVE_RETRY_MS;
                debugLog("autosave: slot " + slot +
                         " not persisted (mailbox busy) — retrying");
            }
            return;
        }
    }
    /* Any residue is bits outside the slot range — nothing to write — or a
     * slot deferred this pass, which keeps its bit. */
    autosaveDirtySlots &= autosaveDeferredSlots & ((1 << SHADOW_UI_SLOTS) - 1);

    /* The slot settings: ONE file for every slot, so ONE write however many
     * slots changed (a mixer gesture across four tracks used to rewrite it
     * four times). All config bits clear together, and only on success. */
    if (autosaveDirtyConfig && !autosaveConfigDeferred) {
        if (autosaveTraced("config", () => saveChainConfigToDir(activeSlotStateDir))) {
            autosaveDirtyConfig = 0;
            debugLog("autosave: slot config written");
        } else {
            autosaveConfigDeferred = true;
            autosaveNotBefore = Date.now() + AUTOSAVE_RETRY_MS;
            debugLog("autosave: slot config not persisted (unreadable) — retrying");
        }
        return;
    }

    /* FX buses. Live since P4b: the savers distinguish "empty" (persist the
     * removal) from "could not read" (preserve the file, return false), so a
     * busy mailbox can no longer blank a good bus config — the bit stays set
     * and the pass backs off, exactly like the slot path above. */
    if (autosaveDirtyBuses & FXBUS_DIRTY_MASTER) {
        if (autosaveTraced("master_fx", () => saveMasterFxChainConfig(true))) {
            autosaveDirtyBuses &= ~FXBUS_DIRTY_MASTER;
            debugLog("autosave: master fx written");
        } else {
            autosaveNotBefore = Date.now() + AUTOSAVE_RETRY_MS;
            autosaveEndPass();
            debugLog("autosave: master fx not persisted (mailbox busy) — retrying");
        }
        return;
    }
    if (autosaveDirtyBuses & FXBUS_DIRTY_SEND_A) {
        if (autosaveTraced("send_fx", () => saveSendFxChainConfig("a"))) {
            autosaveDirtyBuses &= ~FXBUS_DIRTY_SEND_A;
            debugLog("autosave: send fx a written");
        } else {
            autosaveNotBefore = Date.now() + AUTOSAVE_RETRY_MS;
            autosaveEndPass();
        }
        return;
    }
    if (autosaveDirtyBuses & FXBUS_DIRTY_SEND_B) {
        if (autosaveTraced("send_fx", () => saveSendFxChainConfig("b"))) {
            autosaveDirtyBuses &= ~FXBUS_DIRTY_SEND_B;
            debugLog("autosave: send fx b written");
        } else {
            autosaveNotBefore = Date.now() + AUTOSAVE_RETRY_MS;
            autosaveEndPass();
        }
        return;
    }
    for (let m = 0; m < MOVE_FX_SLOTS_JS; m++) {
        const bit = 1 << (FXBUS_DIRTY_MOVE_SHIFT + m);
        if (autosaveDirtyBuses & bit) {
            if (autosaveTraced("move_fx", () => saveMoveFxChainConfig(m))) {
                autosaveDirtyBuses &= ~bit;
                debugLog("autosave: move fx bus " + m + " written");
            } else {
                autosaveNotBefore = Date.now() + AUTOSAVE_RETRY_MS;
                autosaveEndPass();
            }
            return;
        }
    }
    autosaveDirtyBuses = 0;
    autosaveEndPass();
}

/* End the pass: what was deferred gets its retry on the next one. Called when
 * the pass runs dry AND when a bus unit fails — the buses are last in the
 * order, so a bus that keeps failing must not leave a deferred slot waiting
 * for a dry pass that never comes. */
function autosaveEndPass() {
    autosaveDeferredSlots = 0;
    autosaveConfigDeferred = false;
}

/* Actually save the preset */
function doSavePreset(slotIndex, name) {
    const json = buildSlotPatchJson(slotIndex, name);
    if (!json) {
        debugLog("doSavePreset: buildSlotPatchJson returned null for slot " + slotIndex);
        showWarning("Save Failed", "Could not read chain state. Try again.");
        return;
    }

    if (overwriteTargetIndex >= 0) {
        setSlotParam(slotIndex, "update_patch", overwriteTargetIndex + ":" + json);
    } else {
        setSlotParam(slotIndex, "save_patch", json);
    }

    slots[slotIndex].name = name;
    saveSlotsToConfig(slots);

    confirmingOverwrite = false;
    overwriteFromKeyboard = false;
    showingNamePreview = false;
    pendingSaveName = "";
    overwriteTargetIndex = -1;

    loadPatchList();
    announce("Chain Settings");
    /* Save complete */
    needsRedraw = true;
}

/* Actually delete the preset */
function doDeletePreset(slotIndex) {
    const name = slots[slotIndex] ? slots[slotIndex].name : null;
    const patchIndex = findPatchByName(name);

    if (patchIndex >= 0) {
        setSlotParam(slotIndex, "delete_patch", String(patchIndex));
    }

    /* Clear the slot to "Untitled" state */
    slots[slotIndex].name = "Untitled";
    saveSlotsToConfig(slots);

    /* Request slot clear (load PATCH_INDEX_NONE) */
    if (typeof shadow_request_patch === "function") {
        try {
            shadow_request_patch(slotIndex, PATCH_INDEX_NONE);
        } catch (e) {
            /* ignore */
        }
    }

    /* Refresh knob mappings (patch detail refreshed on re-entry) */
    fetchKnobMappings(slotIndex);
    invalidateKnobContextCache();  /* Clear stale knob contexts after slot clear */

    confirmingDelete = false;
    loadPatchList();
    setView(VIEWS.CHAIN_EDIT);
    /* Delete complete */
    needsRedraw = true;
}

function getSavePreviewText(name) {
    if (!name || name === "") return "Untitled";
    return name;
}

function announceSavePreview(name, selectedIndex, full = true) {
    const selected = selectedIndex === 0 ? "Edit" : "OK";
    if (!full) {
        announce(selected);
        return;
    }
    announce(`Save As, current text: ${getSavePreviewText(name)}. ${selected} selected`);
}


/* ========== Master Preset Picker Functions ========== */

function loadMasterPresetList() {
    masterPresets = [];
    const countStr = getSlotParam(0, activeFxBus.presetCountKey);
    const count = parseInt(countStr, 10) || 0;
    debugLog(`loadMasterPresetList: countStr='${countStr}' count=${count}`);

    for (let i = 0; i < count; i++) {
        const name = getSlotParam(0, `${activeFxBus.presetNamePrefix}${i}`) || `Preset ${i + 1}`;
        /* Hex dump first 20 chars to debug garbage issue */
        let hex = "";
        for (let j = 0; j < Math.min(20, name.length); j++) {
            hex += name.charCodeAt(j).toString(16).padStart(2, '0') + " ";
        }
        debugLog(`loadMasterPresetList: preset ${i} name='${name}' len=${name.length} hex=[${hex.trim()}]`);
        masterPresets.push({ name: name, index: i });
    }
}

function enterMasterPresetPicker() {
    loadMasterPresetList();
    inMasterPresetPicker = true;
    selectedMasterPresetIndex = 0;  /* Start at [New] */
    needsRedraw = true;

    /* Announce menu title + initial selection */
    announce(`${activeFxBus.presetPickerTitle}, [New]`);
}

function exitMasterPresetPicker() {
    inMasterPresetPicker = false;
    needsRedraw = true;
}

/* drawMasterPresetPicker -> shadow_ui_master_fx.mjs */

function findMasterPresetByName(name) {
    for (let i = 0; i < masterPresets.length; i++) {
        if (masterPresets[i].name === name) {
            return i;
        }
    }
    return -1;
}

function generateMasterPresetName() {
    const parts = [];
    for (let i = 0; i < activeFxBus.slotCount; i++) {
        const key = `fx${i + 1}`;
        const moduleId = masterFxConfig[key]?.module;
        if (moduleId) {
            const abbrev = moduleAbbrevCache[moduleId] || moduleId.toUpperCase().slice(0, 3);
            parts.push(abbrev);
        }
    }
    return parts.length > 0 ? parts.join(" + ") : activeFxBus.title;
}

function clearMasterFx() {
    /* Clear all FX slots on the active bus */
    for (let i = 0; i < activeFxBus.slotCount; i++) {
        setMasterFxSlotModule(i, "");
        masterFxConfig[`fx${i + 1}`].module = "";
    }
    saveMasterFxChainConfig();
    currentMasterPresetName = "";
    needsRedraw = true;
}

function loadMasterPreset(index, presetName) {
    /* Get preset JSON from DSP */
    const json = getSlotParam(0, `${activeFxBus.presetJsonPrefix}${index}`);
    if (!json) return;

    try {
        const preset = JSON.parse(json);
        const fx = preset[activeFxBus.presetJsonRoot] || {};

        /* Apply each FX slot */
        for (let i = 0; i < activeFxBus.slotCount; i++) {
            const key = `fx${i + 1}`;
            const fxConfig = fx[key];
            if (fxConfig && fxConfig.type) {
                /* Find module path from type */
                const opt = MASTER_FX_OPTIONS.find(o => o.id === fxConfig.type);
                if (opt) {
                    setMasterFxSlotModule(i, opt.dspPath || "");
                    masterFxConfig[key].module = opt.id;

                    /* Restore plugin_id first (CLAP sub-plugin selection) */
                    if (fxConfig.params && typeof shadow_set_param === "function") {
                        if (fxConfig.params.plugin_id) {
                            shadow_set_param(0, fxBusSlotKey(i, "plugin_id"), fxConfig.params.plugin_id);
                        }
                        /* Restore remaining params */
                        for (const [pkey, pval] of Object.entries(fxConfig.params)) {
                            if (pkey !== "plugin_id") {
                                shadow_set_param(0, fxBusSlotKey(i, pkey), String(pval));
                            }
                        }
                    }
                } else {
                    /* Module not found - clear slot */
                    setMasterFxSlotModule(i, "");
                    masterFxConfig[key].module = "";
                }
            } else {
                setMasterFxSlotModule(i, "");
                masterFxConfig[key].module = "";
            }
        }

        /* Restore FX LFO configs (master bus only — sends have no LFOs) */
        if (activeFxBus.hasLfo) {
            for (let li = 1; li <= 2; li++) {
                const lfoConfig = preset["lfo" + li];
                if (lfoConfig && typeof shadow_set_param === "function") {
                    restoreMasterFxLfo(li, lfoConfig);
                } else {
                    /* No LFO in preset — disable */
                    if (typeof shadow_set_param === "function") {
                        shadow_set_param(0, "master_fx:lfo" + li + ":enabled", "0");
                        shadow_set_param(0, "master_fx:lfo" + li + ":target", "");
                        shadow_set_param(0, "master_fx:lfo" + li + ":target_param", "");
                    }
                }
            }
        }

        /* Set preset name before saving so it persists */
        if (presetName) {
            currentMasterPresetName = presetName;
        }
        saveMasterFxChainConfig();
    } catch (e) {
        /* Parse error - ignore */
    }
    needsRedraw = true;
}

/* Build JSON for saving master preset */
function buildMasterPresetJson(name) {
    /* Flat fx1..N + custom_name. The DSP side re-roots this under the bus's
     * presetJsonRoot ("master_fx" / "send_fx") on save; loadMasterPreset reads
     * it back from that root. */
    const preset = { custom_name: name };
    for (let i = 0; i < activeFxBus.slotCount; i++) {
        preset[`fx${i + 1}`] = null;
    }

    for (let i = 0; i < activeFxBus.slotCount; i++) {
        const key = `fx${i + 1}`;
        const moduleId = masterFxConfig[key]?.module;
        if (moduleId) {
            const slotPreset = {
                type: moduleId,
                params: {}
            };

            /* Capture plugin_id (for CLAP sub-plugin selection) */
            if (typeof shadow_get_param === "function") {
                try {
                    const pluginId = shadow_get_param(0, fxBusSlotKey(i, "plugin_id"));
                    if (pluginId) {
                        slotPreset.params["plugin_id"] = pluginId;
                    }
                } catch (e) {}

                /* Capture individual params from chain_params */
                try {
                    const chainParams = getMasterFxChainParams(i);
                    if (chainParams && chainParams.length > 0) {
                        for (const p of chainParams) {
                            const val = shadow_get_param(0, fxBusSlotKey(i, p.key));
                            if (val !== null && val !== undefined && val !== "") {
                                slotPreset.params[p.key] = val;
                            }
                        }
                    }
                } catch (e) {}
            }

            preset[key] = slotPreset;
        }
    }

    /* Include FX LFO configs (master bus only) */
    if (activeFxBus.hasLfo) {
        for (let li = 1; li <= 2; li++) {
            try {
                const configJson = shadow_get_param(0, "master_fx:lfo" + li + ":config");
                if (configJson) {
                    preset["lfo" + li] = JSON.parse(configJson);
                }
            } catch (e) {}
        }
    }

    return JSON.stringify(preset);
}

/* Actually save the master preset */
function doSaveMasterPreset(name) {
    const json = buildMasterPresetJson(name);
    if (!json) {
        debugLog("doSaveMasterPreset: buildMasterPresetJson returned null");
        showWarning("Save Failed", "Could not read FX state. Try again.");
        return;
    }

    if (masterOverwriteTargetIndex >= 0) {
        /* Overwriting existing preset */
        setSlotParam(0, activeFxBus.presetUpdateKey, masterOverwriteTargetIndex + ":" + json);
    } else {
        /* Creating new preset */
        setSlotParam(0, activeFxBus.presetSaveKey, json);
    }

    currentMasterPresetName = name;

    /* Reset state */
    masterShowingNamePreview = false;
    masterConfirmingOverwrite = false;
    masterPendingSaveName = "";
    masterOverwriteTargetIndex = -1;
    inMasterFxSettingsMenu = false;

    loadMasterPresetList();
    needsRedraw = true;
}

/* Handle master FX settings menu actions */
function handleMasterFxSettingsAction(key) {
    if (key === "mfx_lfo1" || key === "mfx_lfo2") {
        const lfoIdx = (key === "mfx_lfo1") ? 0 : 1;
        lfoCtx = makeMfxLfoCtx(lfoIdx);
        selectedLfoItem = 0;
        editingLfoValue = false;
        setView(VIEWS.LFO_EDIT);
        const enabled = lfoCtx.getParam("enabled");
        if (enabled === "1") {
            const target = lfoCtx.getParam("target") || "";
            const param = lfoCtx.getParam("target_param") || "";
            if (target && param) {
                announce(lfoCtx.title + ", " + target + ":" + param);
            } else {
                announce(lfoCtx.title + ", no target");
            }
        } else {
            announce(lfoCtx.title + ", Off");
        }
        return;
    }
    if (key === "help") {
        if (!helpContent) {
            try {
                const raw = host_read_file("/data/UserData/schwung/shared/help_content.json");
                if (raw) {
                    helpContent = JSON.parse(raw);
                    /* Append core version to Schwung title */
                    const coreVersion = getHostVersion();
                    const meSection = helpContent.sections && helpContent.sections.find(s => s.title === "Schwung");
                    if (meSection) meSection.title = `Schwung v${coreVersion}`;
                }
            } catch (e) {
                debugLog("Failed to load help content: " + e);
            }
        }
        /* Try to load Move Manual (from bundled or cache — never HTTP) */
        if (helpContent && !helpContent._manualLoaded) {
            try {
                /* Pick up any completed background download first */
                processDownloadedHtml();
                const sections = fetchAndParseManual();
                if (sections && sections.length > 0) {
                    /* Find the Move Manual section and replace its children */
                    for (let i = 0; i < helpContent.sections.length; i++) {
                        if (helpContent.sections[i].title === "Move Manual") {
                            helpContent.sections[i].children = sections;
                            break;
                        }
                    }
                    helpContent._manualLoaded = true;
                    debugLog("Loaded Move Manual: " + sections.length + " chapters");
                }
            } catch (e) {
                debugLog("Move Manual not available: " + e);
            }
        }
        /* Build Modules section from all installed modules with versions */
        if (helpContent && helpContent.sections) {
            try {
                /* Remove previous Modules section if present */
                const oldIdx = helpContent.sections.findIndex(s => s.title === "Modules");
                if (oldIdx >= 0) helpContent.sections.splice(oldIdx, 1);

                /* Build a map of help.json content keyed by module directory */
                const MODULES_DIR = "/data/UserData/schwung/modules";
                const helpMap = {};
                const entries = os.readdir(MODULES_DIR) || [];
                const dirList = entries[0];
                if (Array.isArray(dirList)) {
                    for (const entry of dirList) {
                        if (entry === "." || entry === "..") continue;
                        const entryPath = `${MODULES_DIR}/${entry}`;
                        const loadHelp = function(dirPath, id) {
                            try {
                                const helpRaw = std.loadFile(`${dirPath}/help.json`);
                                if (!helpRaw) return;
                                const helpData = JSON.parse(helpRaw);
                                if (helpData.children) helpMap[id] = helpData.children;
                            } catch (e) { /* skip */ }
                        };
                        loadHelp(entryPath, entry);
                        /* Scan category subdirectories */
                        try {
                            const subEntries = os.readdir(entryPath) || [];
                            const subDirList = subEntries[0];
                            if (Array.isArray(subDirList)) {
                                for (const subEntry of subDirList) {
                                    if (subEntry === "." || subEntry === "..") continue;
                                    loadHelp(`${entryPath}/${subEntry}`, subEntry);
                                }
                            }
                        } catch (e) { /* not a directory */ }
                    }
                }

                /* List all installed modules with versions, merging help content */
                const allModules = host_list_modules();
                const moduleHelpChildren = [];
                for (const mod of allModules) {
                    const title = `${mod.name} v${mod.version || '?'}`;
                    const children = helpMap[mod.id] || [
                        { title: "Info", lines: ["No help content", "available for this", "module."] }
                    ];
                    moduleHelpChildren.push({ title, children });
                }

                if (moduleHelpChildren.length > 0) {
                    moduleHelpChildren.sort((a, b) => a.title.localeCompare(b.title));
                    const modulesSection = { title: "Modules", children: moduleHelpChildren };
                    const meIdx = helpContent.sections.findIndex(s => s.title.startsWith("Schwung"));
                    helpContent.sections.splice(meIdx >= 0 ? meIdx + 1 : 1, 0, modulesSection);
                    debugLog("Loaded module help: " + moduleHelpChildren.length + " modules");
                }
            } catch (e) {
                debugLog("Module help scan failed: " + e);
            }
        }
        /* Ensure Notice section is always present */
        if (helpContent && helpContent.sections &&
            !helpContent.sections.find(s => s.title === "Notice")) {
            helpContent.sections.push({
                title: "Notice",
                children: [{
                    title: "Copyright",
                    lines: [
                        "Ableton Move Manual",
                        "",
                        "Copyright 2024",
                        "Ableton AG.",
                        "All rights reserved.",
                        "Made in Germany.",
                        "",
                        "Manual content",
                        "displayed with",
                        "permission from",
                        "Ableton AG."
                    ]
                }, {
                    title: "Trademark Notice",
                    lines: [
                        "Ableton and Move are",
                        "trademarks of",
                        "Ableton AG.",
                        "",
                        "Schwung is",
                        "an independent",
                        "product and has not",
                        "been authorized,",
                        "sponsored, or",
                        "otherwise approved",
                        "by Ableton AG."
                    ]
                }]
            });
        }
        if (helpContent && helpContent.sections && helpContent.sections.length > 0) {
            helpNavStack = [{ items: helpContent.sections, selectedIndex: 0, title: "Help" }];
            needsRedraw = true;
            announce("Help, " + helpContent.sections[0].title);
        }
        return;
    }
    if (key === "save") {
        if (currentMasterPresetName) {
            /* Existing preset - confirm overwrite */
            masterPendingSaveName = currentMasterPresetName;
            masterOverwriteTargetIndex = findMasterPresetByName(currentMasterPresetName);
            masterConfirmingOverwrite = true;
            masterConfirmIndex = 0;
            masterOverwriteFromKeyboard = false;
            announce(`Overwrite ${currentMasterPresetName}?`);
        } else {
            /* New preset - show name preview */
            masterPendingSaveName = generateMasterPresetName();
            masterShowingNamePreview = true;
            masterNamePreviewIndex = 1;  /* Default to OK */
            masterOverwriteFromKeyboard = true;
            announceSavePreview(masterPendingSaveName, masterNamePreviewIndex);
            needsRedraw = true;
        }
    } else if (key === "save_as") {
        /* Save As - show name preview with current name */
        masterPendingSaveName = currentMasterPresetName || generateMasterPresetName();
        masterShowingNamePreview = true;
        masterNamePreviewIndex = 1;
        masterOverwriteFromKeyboard = true;
        masterOverwriteTargetIndex = -1;  /* Force create new */
        announceSavePreview(masterPendingSaveName, masterNamePreviewIndex);
        needsRedraw = true;
    } else if (key === "delete") {
        /* Delete - confirm */
        masterConfirmingDelete = true;
        masterConfirmIndex = 0;
        announce(`Delete ${currentMasterPresetName}?`);
        needsRedraw = true;
    }
}

/* Delete the current master preset */
function doDeleteMasterPreset() {
    const index = findMasterPresetByName(currentMasterPresetName);
    if (index >= 0) {
        setSlotParam(0, activeFxBus.presetDeleteKey, String(index));
    }

    /* Clear current preset and return to picker */
    clearMasterFx();
    currentMasterPresetName = "";
    masterConfirmingDelete = false;
    inMasterFxSettingsMenu = false;
    loadMasterPresetList();
    needsRedraw = true;
}

/* ========== End Master Preset Picker Functions ========== */

/* ========== Tools Menu Functions ========== */

/* scanForToolModules(), enterToolsMenu() -> shadow_ui_tools.mjs */

/* drawToolsMenu() -> shadow_ui_tools.mjs */

/* ========== Tool File Browser Functions (shared filepath_browser) ========== */

/**
 * Check if the active tool supports creating new files.
 */
function toolAllowsNewFile() {
    return toolActiveTool && toolActiveTool.tool_config && toolActiveTool.tool_config.allow_new_file;
}

/**
 * Inject a "+ New File" action item into the tool browser after refresh.
 * Only added when the active tool declares allow_new_file in tool_config.
 */
function injectNewFileItem() {
    if (!toolAllowsNewFile()) return;
    if (!toolBrowserState || !toolBrowserState.items) return;
    /* Insert after ".." (up) entry if present, otherwise at top */
    let insertIdx = 0;
    if (toolBrowserState.items.length > 0 && toolBrowserState.items[0].kind === "up") {
        insertIdx = 1;
    }
    toolBrowserState.items.splice(insertIdx, 0, {
        kind: "new_file",
        label: "+ New File",
        path: ""
    });
    /* Adjust selectedIndex if it was at or after the insert point */
    if (toolBrowserState.selectedIndex >= insertIdx) {
        toolBrowserState.selectedIndex++;
    }
}

/**
 * Generate a timestamped file path for a new file in the given directory.
 * Uses the first input extension from the tool config.
 */
function generateNewFilePath(dir) {
    const d = new Date();
    const pad2 = (n) => n < 10 ? "0" + n : "" + n;
    const stamp = d.getFullYear() + "-" + pad2(d.getMonth() + 1) + "-" + pad2(d.getDate())
        + "_" + pad2(d.getHours()) + "-" + pad2(d.getMinutes()) + "-" + pad2(d.getSeconds());
    const exts = (toolActiveTool && toolActiveTool.tool_config && toolActiveTool.tool_config.input_extensions) || [".wav"];
    const ext = Array.isArray(exts) ? exts[0] : exts;
    return dir + "/New_" + stamp + ext;
}

/* Launch a tool from the tools menu after the feedback gate has run (or
 * been bypassed when the tool has no id). Mirrors the original VIEWS.TOOLS
 * select dispatch — every launch path (overtake / set_picker /
 * skip_file_browser+interactive / file browser / standalone / fallback)
 * must be preserved here. */
function launchToolConfirmed(tool) {
    /* In a live session only the session's own module may start, parked or
     * not: anything else would replace the engine the session lives in
     * (enterToolsMenu). */
    if (standaloneSessionActive() && !(tool && tool.id
            && (suspendedOvertakes[tool.id] || tool.id === sessionBootToolId()))) {
        debugLog("TOOLS SELECT: refused in a session: " + (tool && tool.id));
        announce("Not available during a session");
        return;
    }
    if (tool.kind === 'overtake') {
        debugLog("TOOLS SELECT overtake: " + tool.id);
        announce(`Loading ${tool.name || tool.id}`);
        loadOvertakeModule(tool);
        return;
    }
    debugLog("TOOLS SELECT tool: " + tool.id + " config=" + JSON.stringify(tool.tool_config));
    if (tool.tool_config && tool.tool_config.set_picker) {
        debugLog("TOOLS SELECT: entering set picker");
        enterToolSetPicker(tool);
    } else if (tool.tool_config && tool.tool_config.skip_file_browser && tool.tool_config.interactive) {
        debugLog("TOOLS SELECT: skip_file_browser, launching interactive directly");
        startInteractiveTool(tool, "");
    } else if (tool.tool_config && (tool.tool_config.command || tool.tool_config.interactive || tool.tool_config.engines)) {
        debugLog("TOOLS SELECT: entering file browser");
        enterToolFileBrowser(tool);
    } else if (tool.standalone) {
        /* Refuse BEFORE anything is killed. launch-standalone.sh tears the
         * running stack down first and the launcher's own same-boot guard
         * only fires afterwards — mid-session that ordering strands two
         * restart paths (supervisor watchdog-restore + launch-standalone's
         * Move restart) fighting over the SPI device: observed twice on
         * hardware 2026-08-08 as a hard-frozen UI needing a manual restart. */
        if (standaloneSessionActive()) {
            debugLog("TOOLS SELECT: standalone refused — a session is live this boot");
            storePickerResultTitle = 'Session Running';
            storePickerMessage = 'A standalone session is\nalready running.\nExit it first (Shift+Back).';
            storeReturnView = null;
            setView(VIEWS.STORE_PICKER_RESULT);
            announce("A standalone session is already running");
            needsRedraw = true;
            return;
        }
        debugLog("TOOLS SELECT: launching standalone binary");
        announce(`Launching ${tool.name}`);
        const binaryPath = tool.path + "/standalone";
        host_system_cmd("sh /data/UserData/schwung/launch-standalone.sh " + binaryPath);
    } else {
        debugLog("TOOLS SELECT: tool not available");
        announce("Tool not available");
    }
}

function enterToolFileBrowser(toolModule) {
    debugLog("enterToolFileBrowser: " + toolModule.id);
    toolActiveTool = toolModule;
    const exts = (toolModule.tool_config && toolModule.tool_config.input_extensions) || [".wav"];
    const filter = Array.isArray(exts) ? exts : [exts];
    toolBrowserState = buildFilepathBrowserState(
        { root: "/data/UserData/UserLibrary", filter: filter, name: toolModule.name },
        ""
    );
    refreshFilepathBrowser(toolBrowserState, FILEPATH_BROWSER_FS);
    injectNewFileItem();
    /* Inject "Resume" item at top if a hidden session exists for this tool */
    debugLog("enterToolFileBrowser resume check: hiddenModulePath=" + toolHiddenModulePath +
             " id=" + toolModule.id + " hiddenFile=" + toolHiddenFile);
    if (toolHiddenFile && toolHiddenFile !== "_hidden_" && toolHiddenModulePath.indexOf("/" + toolModule.id + "/") !== -1) {
        const resumeLabel = "Resume: " + toolHiddenFile.substring(toolHiddenFile.lastIndexOf("/") + 1);
        toolBrowserState.items.splice(0, 0, { label: resumeLabel, kind: "resume", path: toolHiddenFile });
        toolBrowserState.selectedIndex = 0;
    }
    setView(VIEWS.TOOL_FILE_BROWSER);
    needsRedraw = true;
    const firstEntry = toolBrowserState.items.length > 0 ? toolBrowserState.items[0].label : "empty";
    announce(toolModule.name + " - Browse files, " + firstEntry);
    debugLog("enterToolFileBrowser: view now=" + view + " items=" + toolBrowserState.items.length);
}

function toolBrowserNavigate(delta) {
    if (!toolBrowserState || toolBrowserState.items.length === 0) return;
    moveFilepathBrowserSelection(toolBrowserState, delta);
    const item = toolBrowserState.items[toolBrowserState.selectedIndex];
    announce(item.label + (item.kind === "dir" ? " folder" : ""));
    /* Trigger preview for audio files */
    if (previewEnabled && item.kind === "file" && item.path && isPreviewableFile(item.path)) {
        previewPendingPath = item.path;
        previewPendingTime = Date.now();
    } else {
        previewStopIfPlaying();
    }
}

function toolBrowserSelect() {
    previewStopIfPlaying();
    if (!toolBrowserState || toolBrowserState.items.length === 0) return;
    const selItem = toolBrowserState.items[toolBrowserState.selectedIndex];
    /* Handle "Resume" session item */
    if (selItem && selItem.kind === "resume") {
        debugLog("toolBrowserSelect: resuming hidden session");
        startInteractiveTool(toolActiveTool, selItem.path);
        return;
    }
    /* Handle "+ New File" action item */
    if (selItem && selItem.kind === "new_file") {
        const newPath = generateNewFilePath(toolBrowserState.currentDir);
        toolSelectedFile = newPath;
        debugLog("toolBrowserSelect: new file -> " + newPath);
        if (toolActiveTool && toolActiveTool.tool_config && toolActiveTool.tool_config.interactive) {
            startInteractiveTool(toolActiveTool, newPath);
        } else {
            toolSelectedEngine = null;
            enterToolConfirm();
        }
        return;
    }
    const result = activateFilepathBrowserItem(toolBrowserState);
    if (result.action === "open") {
        refreshFilepathBrowser(toolBrowserState, FILEPATH_BROWSER_FS);
        injectNewFileItem();
        needsRedraw = true;
        if (toolBrowserState.items.length > 0) {
            announce(toolBrowserState.items[0].label);
        } else {
            announce("empty");
        }
    } else if (result.action === "select") {
        toolSelectedFile = result.value;
        if (toolActiveTool && toolActiveTool.tool_config && toolActiveTool.tool_config.interactive) {
            startInteractiveTool(toolActiveTool, result.value);
        } else if (toolActiveTool && toolActiveTool.tool_config &&
                   toolActiveTool.tool_config.engines) {
            enterToolEngineSelect();
        } else {
            toolSelectedEngine = null;
            enterToolConfirm();
        }
    }
}

function toolBrowserBack() {
    previewStopIfPlaying();
    if (!toolBrowserState) { enterToolsMenu(); return; }
    const root = toolBrowserState.root;
    if (toolBrowserState.currentDir === root) {
        enterToolsMenu();
        return;
    }
    /* Navigate up by setting currentDir to parent */
    const lastSlash = toolBrowserState.currentDir.lastIndexOf("/");
    if (lastSlash > 0) {
        toolBrowserState.currentDir = toolBrowserState.currentDir.substring(0, lastSlash);
        if (toolBrowserState.currentDir.length < root.length) {
            toolBrowserState.currentDir = root;
        }
    } else {
        toolBrowserState.currentDir = root;
    }
    toolBrowserState.selectedIndex = 0;
    toolBrowserState.selectedPath = "";
    refreshFilepathBrowser(toolBrowserState, FILEPATH_BROWSER_FS);
    injectNewFileItem();
    needsRedraw = true;
    const dirName = toolBrowserState.currentDir.substring(toolBrowserState.currentDir.lastIndexOf("/") + 1);
    announce(dirName);
}

/* drawToolFileBrowser() -> shadow_ui_tools.mjs */

/* ========== Tool Set Picker Functions ========== */

function scanSetsForPicker() {
    const SETS_DIR = "/data/UserData/UserLibrary/Sets";
    const result = [];
    try {
        const entries = os.readdir(SETS_DIR) || [];
        const dirList = entries[0];
        if (!Array.isArray(dirList)) return result;
        for (const uuid of dirList) {
            if (uuid.startsWith(".")) continue;
            const subEntries = os.readdir(SETS_DIR + "/" + uuid) || [];
            const subList = subEntries[0];
            if (!Array.isArray(subList)) continue;
            for (const name of subList) {
                if (name.startsWith(".")) continue;
                result.push({ uuid, name });
                break; /* only one subdirectory per UUID */
            }
        }
    } catch (e) {
        debugLog("scanSetsForPicker error: " + e);
    }
    result.sort((a, b) => a.name.localeCompare(b.name));
    return result;
}

function enterToolSetPicker(toolModule) {
    debugLog("enterToolSetPicker: " + toolModule.id);
    toolActiveTool = toolModule;
    toolSetList = scanSetsForPicker();
    toolSetPickerIndex = 0;
    setView(VIEWS.TOOL_SET_PICKER);
    needsRedraw = true;
    if (toolSetList.length > 0) {
        announce(toolModule.name + " - Choose set, " + toolSetList[0].name);
    } else {
        announce(toolModule.name + " - No sets found");
    }
}

function toolSetPickerNavigate(delta) {
    if (toolSetList.length === 0) return;
    toolSetPickerIndex = Math.max(0, Math.min(toolSetList.length - 1, toolSetPickerIndex + delta));
    announce(toolSetList[toolSetPickerIndex].name);
}

function toolSetPickerSelect() {
    if (toolSetList.length === 0) return;
    const chosen = toolSetList[toolSetPickerIndex];
    toolSelectedSetUuid = chosen.uuid;
    toolSelectedSetName = chosen.name;
    /* Use the set name as the "selected file" for display in confirm/processing */
    toolSelectedFile = chosen.name;
    toolSelectedEngine = null;
    enterToolConfirmForSet();
}

function enterToolConfirmForSet() {
    toolFileDurationSec = 0;  /* Unknown duration for sets */
    setView(VIEWS.TOOL_CONFIRM);
    needsRedraw = true;
    announce("Render " + toolSelectedSetName + "? Jog to confirm, Back to cancel");
}

/* drawToolSetPicker() -> shadow_ui_tools.mjs */

/* ========== Tool Engine Selection View ========== */

/* Filter engines to only those whose command script exists on disk */
function getAvailableEngines() {
    const engines = toolActiveTool.tool_config.engines;
    if (!engines) return [];
    return engines.filter(e => {
        const cmdPath = toolActiveTool.path + "/" + e.command;
        try {
            const st = os.stat(cmdPath);
            return st && st[1] === 0;
        } catch (err) { return false; }
    });
}

function enterToolEngineSelect() {
    toolEngineIndex = 0;
    toolSelectedEngine = null;
    toolAvailableEngines = getAvailableEngines();
    if (toolAvailableEngines.length === 0) {
        announce("No engines installed");
        return;
    }
    if (toolAvailableEngines.length === 1) {
        /* Only one engine available — skip selection */
        toolSelectedEngine = toolAvailableEngines[0];
        enterToolConfirm();
        return;
    }
    setView(VIEWS.TOOL_ENGINE_SELECT);
    needsRedraw = true;
    announce("Choose engine, " + toolAvailableEngines[0].name);
}

function toolEngineNavigate(delta) {
    if (toolAvailableEngines.length === 0) return;
    toolEngineIndex = Math.max(0, Math.min(toolAvailableEngines.length - 1, toolEngineIndex + delta));
    announce(toolAvailableEngines[toolEngineIndex].name);
}

function toolEngineConfirm() {
    toolSelectedEngine = toolAvailableEngines[toolEngineIndex];
    enterToolConfirm();
}

/* drawToolEngineSelect() -> shadow_ui_tools.mjs */

/* ========== Tool Confirm View ========== */

/* Read WAV file duration in seconds from header.
 * WAV format: bytes 24-27 = sample rate (uint32 LE),
 *             bytes 28-31 = byte rate (uint32 LE),
 *             bytes 32-33 = block align (uint16 LE).
 * File size minus header (~44 bytes) divided by byte rate = duration. */
function getWavDurationSec(filePath) {
    try {
        const st = os.stat(filePath);
        if (!st || st[1] !== 0) return 0;
        const fileSize = st[0].size;

        const fd = os.open(filePath, os.O_RDONLY);
        if (fd < 0) return 0;
        const buf = new ArrayBuffer(44);
        os.read(fd, buf, 0, 44);
        os.close(fd);

        const view = new DataView(buf);
        const byteRate = view.getUint32(28, true);  /* little-endian */
        if (byteRate <= 0) return 0;
        return (fileSize - 44) / byteRate;
    } catch (e) {
        debugLog("getWavDurationSec error: " + e);
        return 0;
    }
}

/* Estimate processing time based on selected engine.
 * SpleeterRT (3-stem): ~0.5x realtime on Move's Cortex-A72.
 * Spleeter TFLite (4-stem): ~3.0x realtime. */
function getToolProcessingRatio() {
    /* A tool's wall time relative to the input's duration, used only for the
     * "about N remaining" estimate.
     *
     * Order matters: a per-engine value is more specific than the module's, and
     * a module that ships several engines (each with its own speed) declares
     * both. tool_config.processing_ratio was declared by stems from the start
     * but never read here — and because the value it declared, 0.5, happened to
     * equal the hardcoded default below, the field looked like it worked. It
     * only showed up when stems corrected itself to a measured figure and the
     * estimate did not move. */
    if (toolSelectedEngine && toolSelectedEngine.processing_ratio) {
        return toolSelectedEngine.processing_ratio;
    }
    if (toolActiveTool && toolActiveTool.tool_config &&
        toolActiveTool.tool_config.processing_ratio) {
        return toolActiveTool.tool_config.processing_ratio;
    }
    return 0.5;  /* default for legacy/unknown engines */
}

function formatTime(seconds) {
    seconds = Math.round(seconds);
    if (seconds < 60) return seconds + "s";
    const m = Math.floor(seconds / 60);
    const s = seconds % 60;
    return m + "m " + (s < 10 ? "0" : "") + s + "s";
}

function enterToolConfirm() {
    /* Read file duration for time estimate */
    toolFileDurationSec = getWavDurationSec(toolSelectedFile);
    /* Auto-preview the selected file */
    if (toolSelectedFile.toLowerCase().endsWith(".wav")) {
        wavPlayerPlay(toolSelectedFile);
    }
    setView(VIEWS.TOOL_CONFIRM);
    needsRedraw = true;
    const fileName = toolSelectedFile.substring(toolSelectedFile.lastIndexOf("/") + 1);
    const estSec = Math.round(toolFileDurationSec * getToolProcessingRatio());
    const estStr = estSec > 0 ? (", about " + formatTime(estSec)) : "";
    announce("Separate " + fileName + "? Jog to confirm, Back to cancel" + estStr);
}

/* drawToolConfirm() -> shadow_ui_tools.mjs */

/* ========== Tool Processing View ========== */

function startToolProcess() {
    if (!toolActiveTool || !toolSelectedFile) return;

    const isSetPicker = toolActiveTool.tool_config && toolActiveTool.tool_config.set_picker;

    /* Compute output directory */
    if (isSetPicker) {
        toolOutputDir = "/data/UserData/UserLibrary/Recordings/Renders";
    } else {
        const fileName = toolSelectedFile.substring(toolSelectedFile.lastIndexOf("/") + 1);
        const baseName = fileName.replace(/\.[^.]+$/, "");  /* Remove extension */
        toolOutputDir = "/data/UserData/UserLibrary/Samples/Schwung/Stems/" + baseName;
    }

    /* Create output directory hierarchy */
    if (isSetPicker) {
        try { os.mkdir("/data/UserData/UserLibrary/Recordings", 0o755); } catch (e) {}
        try { os.mkdir("/data/UserData/UserLibrary/Recordings/Renders", 0o755); } catch (e) {}
    } else {
        try { os.mkdir("/data/UserData/UserLibrary/Samples/Schwung", 0o755); } catch (e) {}
        try { os.mkdir("/data/UserData/UserLibrary/Samples/Schwung/Stems", 0o755); } catch (e) {}
        try { os.mkdir(toolOutputDir, 0o755); } catch (e) {}
    }

    /* Remove stale marker files from previous runs */
    try { os.remove(toolOutputDir + "/.done"); } catch (e) {}
    try { os.remove(toolOutputDir + "/.error"); } catch (e) {}

    /* Spawn the tool process — use selected engine's command if available */
    const engineCmd = toolSelectedEngine ? toolSelectedEngine.command
        : (toolActiveTool.tool_config.command || "separate");
    const command = toolActiveTool.path + "/" + engineCmd;

    let execArgs;
    if (isSetPicker) {
        execArgs = [command, toolSelectedSetUuid, toolSelectedSetName, toolOutputDir];
        debugLog("startToolProcess (set): " + command + " " + toolSelectedSetUuid + " " + toolSelectedSetName);
    } else {
        execArgs = [command, toolSelectedFile, toolOutputDir];
        debugLog("startToolProcess: " + command + " " + toolSelectedFile + " " + toolOutputDir);
    }

    try {
        toolProcessPid = os.exec(execArgs, { block: false });
        debugLog("startToolProcess: pid=" + toolProcessPid);
    } catch (e) {
        debugLog("startToolProcess error: " + e);
        toolProcessPid = -1;
        toolResultSuccess = false;
        toolResultMessage = "Failed to start: " + e;
        setView(VIEWS.TOOL_RESULT);
        needsRedraw = true;
        announce("Error: " + toolResultMessage);
        return;
    }

    toolProcessingDots = 0;
    toolProcessStartTime = Date.now();
    toolStemsFound = 0;
    toolExpectedStems = (toolSelectedEngine && toolSelectedEngine.stems)
        ? toolSelectedEngine.stems.length
        : (toolActiveTool.tool_config && toolActiveTool.tool_config.stems)
            ? toolActiveTool.tool_config.stems.length : 4;
    setView(VIEWS.TOOL_PROCESSING);
    needsRedraw = true;
    const estSec = Math.round(toolFileDurationSec * getToolProcessingRatio());
    const estStr = estSec > 0 ? (", about " + formatTime(estSec) + " remaining") : "";
    announce("Processing" + estStr);
}

function startInteractiveTool(toolModule, filePath) {
    toolActiveTool = toolModule;
    toolSelectedFile = filePath;
    toolOvertakeActive = true;

    /* Non-overtake tools keep pads/buttons working for Move */
    const skipOvertake = (toolModule.tool_config && toolModule.tool_config.overtake === false);
    toolNonOvertake = skipOvertake;

    /* Check if this tool's DSP is already running (hidden session).
     * Use toolHiddenModulePath because overtakeModuleLoaded/Path get
     * overwritten when other tools (e.g. Song Mode) load and unload. */
    const dspAlreadyLoaded = toolHiddenFile &&
        toolHiddenModulePath.indexOf("/" + toolModule.id + "/") !== -1;

    if (dspAlreadyLoaded) {
        /* If a different file was selected, discard hidden session and start fresh */
        if (filePath && filePath !== toolHiddenFile) {
            debugLog("startInteractiveTool: different file, discarding hidden session");
            /* DSP may already be unloaded if another tool ran since hide */
            if (overtakeModuleLoaded) {
                unloadOvertakeDsp();
            }
            overtakeModuleLoaded = false;
            overtakeModulePath = "";
            overtakeModuleId = "";
            toolHiddenFile = "";
            toolHiddenModulePath = "";
            /* Fall through to normal fresh load below */
        } else if (!overtakeModuleLoaded) {
            /* Hidden session exists but DSP was replaced by another tool.
             * Do a fresh load with the hidden file — DSP will be reloaded.
             * Set host_tool_reconnect so Wave Edit checks sampler state. */
            debugLog("startInteractiveTool: hidden session DSP was replaced, doing fresh load with " + toolHiddenFile);
            filePath = (toolHiddenFile === "_hidden_") ? "" : toolHiddenFile;
            toolSelectedFile = filePath;
            toolHiddenFile = "";
            toolHiddenModulePath = "";
            globalThis.host_tool_reconnect = true;
            /* Fall through to normal fresh load below */
        } else {
            debugLog("startInteractiveTool: reconnecting to existing DSP session for " + toolModule.id);

            /* Re-enter overtake mode */
            if (!skipOvertake && typeof shadow_set_overtake_mode === "function") {
                shadow_set_overtake_mode(2);
            }

            /* Reset escape state variables for clean state */
            hostShiftHeld = false;
            hostVolumeKnobTouched = false;

            /* Re-activate LED queue */
            const wantLedQueue = !skipOvertake && !(toolModule.capabilities && toolModule.capabilities.skip_led_clear);
            if (wantLedQueue) activateLedQueue();

            /* Re-load the UI JS — DSP is already running */
            const uiPath = toolModule.path + "/ui.js";
            setView(VIEWS.OVERTAKE_MODULE);
            needsRedraw = true;

            /* Save current globals before loading - module may overwrite them */
            const savedInit = globalThis.init;
            const savedTick = globalThis.tick;
            const savedMidi = globalThis.onMidiMessageInternal;

            /* Reinstall shims before loading the ES module.
             * QuickJS resolves bare global identifiers at compile time,
             * so they must exist on globalThis when shadow_load_ui_module
             * evaluates the module JS — even if they were set before. */
            globalThis.host_module_set_param = function(key, value) {
                if (typeof shadow_set_param === "function") {
                    return shadow_set_param(0, "overtake_dsp:" + key, String(value));
                }
            };
            globalThis.host_module_set_param_blocking = function(key, value, timeoutMs) {
                var timeout = (typeof timeoutMs === "number" && timeoutMs > 0) ? timeoutMs : 500;
                if (typeof shadow_set_param_timeout === "function") {
                    return shadow_set_param_timeout(0, "overtake_dsp:" + key, String(value), timeout);
                } else if (typeof shadow_set_param === "function") {
                    return shadow_set_param(0, "overtake_dsp:" + key, String(value));
                }
            };
            globalThis.host_module_get_param = function(key) {
                if (typeof shadow_get_param === "function") {
                    return shadow_get_param(0, "overtake_dsp:" + key);
                }
            };
            globalThis.host_exit_module = function() {
                debugLog("host_exit_module called by overtake module (reconnect)");
                if (toolOvertakeActive) {
                    exitToolOvertake();
                } else {
                    exitOvertakeMode();
                }
            };
            globalThis.host_suspend_overtake = function() {
                debugLog("host_suspend_overtake called by overtake module (reconnect)");
                suspendOvertakeMode();
            };
            globalThis.host_hide_module = function() {
                debugLog("host_hide_module called by overtake module (reconnect)");
                if (toolOvertakeActive) {
                    hideToolOvertake();
                }
            };
            globalThis.host_open_text_entry = function(opts) {
                openTextEntry({
                    title: opts.title || "Text Entry",
                    initialText: opts.initialText || "",
                    onAnnounce: announce,
                    onConfirm: opts.onConfirm || function() {},
                    onCancel: opts.onCancel || function() {}
                });
            };
            globalThis.host_tool_file_path = filePath || "";

            if (typeof shadow_load_ui_module === "function") {
                const result = shadow_load_ui_module(uiPath);
                debugLog("startInteractiveTool reconnect: shadow_load_ui_module returned " + result);
                if (!result) {
                    debugLog("startInteractiveTool reconnect: failed to load UI");
                    toolOvertakeActive = false;
                    setView(VIEWS.TOOL_RESULT);
                    toolResultMessage = "Failed to reload UI";
                    toolResultSuccess = false;
                    needsRedraw = true;
                    return;
                }
            } else {
                debugLog("startInteractiveTool reconnect: shadow_load_ui_module not available");
                toolOvertakeActive = false;
                setView(VIEWS.TOOL_RESULT);
                toolResultMessage = "Failed to reload UI";
                toolResultSuccess = false;
                needsRedraw = true;
                return;
            }

            /* Capture callbacks (same keys as loadOvertakeModule) */
            overtakeModuleCallbacks = {
                init: (globalThis.init !== savedInit) ? globalThis.init : null,
                tick: (globalThis.tick !== savedTick) ? globalThis.tick : null,
                onMidiMessageInternal: (globalThis.onMidiMessageInternal !== savedMidi) ? globalThis.onMidiMessageInternal : null,
                onUnload: (typeof globalThis.onUnload === "function") ? globalThis.onUnload : null,
                /* onResume(): optional. Called once each time the module is
                 * resumed from suspend (init() is NOT re-run). See
                 * invokeModuleOnResume for the module-facing contract. */
                onResume: (typeof globalThis.onResume === "function") ? globalThis.onResume : null
            };
            globalThis.init = savedInit;
            globalThis.tick = savedTick;
            globalThis.onMidiMessageInternal = savedMidi;
            if (typeof globalThis.onUnload === "function") delete globalThis.onUnload;
            if (typeof globalThis.onResume === "function") delete globalThis.onResume;
            debugLog("startInteractiveTool reconnect: callbacks captured - init:" + !!overtakeModuleCallbacks.init +
                     " tick:" + !!overtakeModuleCallbacks.tick +
                     " midi:" + !!overtakeModuleCallbacks.onMidiMessageInternal);

            /* Signal reconnect to the UI via a global flag */
            globalThis.host_tool_reconnect = true;

            /* Defer init — clear LEDs progressively first, same as fresh load.
             * The overtake init phase will call init() after LEDs are cleared. */
            overtakeInitPending = true;
            overtakeInitTicks = 0;
            ledClearIndex = 0;
            debugLog("startInteractiveTool reconnect: init deferred, LEDs will clear progressively");

            /* Clear reconnect flag after init is called (in the deferred path) */
            /* Note: host_tool_reconnect stays set until init() runs */

            return;
        }
    }

    /* Build a moduleInfo descriptor compatible with loadOvertakeModule */
    const uiPath = toolModule.path + "/ui.js";
    const uiStat = os.stat(uiPath);
    if (!uiStat || uiStat[0] === -1) {
        announce("Tool UI not found");
        setView(VIEWS.TOOL_RESULT);
        toolResultSuccess = false;
        toolResultMessage = "Missing ui.js";
        toolOvertakeActive = false;
        toolNonOvertake = false;
        needsRedraw = true;
        return;
    }

    /* Check for DSP plugin */
    const dspPath = toolModule.path + "/dsp.so";
    const dspStat = os.stat(dspPath);
    const hasDsp = (dspStat && dspStat[0] !== -1) ? "dsp.so" : null;

    /* Construct moduleInfo in the same format as scanForOvertakeModules */
    const moduleInfo = {
        id: toolModule.id,
        name: toolModule.name,
        path: toolModule.path,
        uiPath: uiPath,
        dsp: hasDsp,
        basePath: toolModule.path,
        capabilities: toolModule.capabilities || null
    };

    /* Reuse the existing overtake module loading infrastructure */
    announce("Loading " + toolModule.name);
    const success = loadOvertakeModule(moduleInfo, skipOvertake);
    if (success) {
        /* DSP is now loaded — pass the selected file path */
        globalThis.host_tool_file_path = filePath || "";
        if (typeof shadow_set_param === "function") {
            shadow_set_param(0, "overtake_dsp:file_path", filePath);
            /* Pass project BPM for tempo-aware tools */
            if (overlayState && overlayState.samplerBpm > 0) {
                shadow_set_param(0, "overtake_dsp:project_bpm", String(overlayState.samplerBpm));
            }
        }
    } else {
        toolOvertakeActive = false;
        setView(VIEWS.TOOL_RESULT);
        toolResultSuccess = false;
        toolResultMessage = "Failed to load tool";
        needsRedraw = true;
        announce("Error: Failed to load tool");
    }
}

function countStemFiles() {
    /* Count .wav files in the output directory */
    try {
        const entries = os.readdir(toolOutputDir) || [];
        const dirList = entries[0];
        if (!Array.isArray(dirList)) return 0;
        let count = 0;
        for (const name of dirList) {
            if (name.toLowerCase().endsWith(".wav")) count++;
        }
        return count;
    } catch (e) { return 0; }
}

function getStemFileNames() {
    try {
        const entries = os.readdir(toolOutputDir) || [];
        const dirList = entries[0];
        if (!Array.isArray(dirList)) return [];
        const wavFiles = [];
        for (const name of dirList) {
            if (name.toLowerCase().endsWith(".wav")) wavFiles.push(name);
        }
        wavFiles.sort();
        return wavFiles;
    } catch (e) { return []; }
}

function pollToolProcess() {
    /* Count completed stem files for progress */
    toolStemsFound = countStemFiles();

    /* Check for .done or .error marker files */
    try {
        const doneStat = os.stat(toolOutputDir + "/.done");
        if (doneStat && doneStat[1] === 0) {
            /* Success! */
            toolProcessPid = -1;
            toolResultSuccess = true;
            const isSetPicker = toolActiveTool && toolActiveTool.tool_config && toolActiveTool.tool_config.set_picker;
            if (isSetPicker) {
                /* Set picker tools (e.g. render): skip stem review, show simple result */
                toolResultMessage = "Saved to\nrecordings/";
                setView(VIEWS.TOOL_RESULT);
                needsRedraw = true;
                announce("Complete! Saved to recordings");
            } else {
                toolStemFiles = getStemFileNames();
                if (toolStemFiles.length > 0) {
                    toolStemReviewIndex = 0;
                    toolStemKept = new Array(toolStemFiles.length).fill(true);
                    setView(VIEWS.TOOL_STEM_REVIEW);
                    needsRedraw = true;
                    announce("Complete! " + toolStemFiles.length + " stems. Push to save all, or jog to choose.");
                } else {
                    /* Fallback if no WAVs found */
                    const baseName = toolOutputDir.substring(toolOutputDir.lastIndexOf("/") + 1);
                    toolResultMessage = "Stems saved to\nStems/" + baseName + "/";
                    setView(VIEWS.TOOL_RESULT);
                    needsRedraw = true;
                    announce("Complete! Stems saved to Stems " + baseName);
                }
            }
            return;
        }
    } catch (e) { /* .done not found yet */ }

    try {
        const errStat = os.stat(toolOutputDir + "/.error");
        if (errStat && errStat[1] === 0) {
            /* Error */
            toolProcessPid = -1;
            toolResultSuccess = false;
            try {
                const errContent = std.loadFile(toolOutputDir + "/.error");
                toolResultMessage = "Error: " + (errContent || "unknown").trim();
            } catch (e2) {
                toolResultMessage = "Error: separation failed";
            }
            setView(VIEWS.TOOL_RESULT);
            needsRedraw = true;
            announce(toolResultMessage);
            return;
        }
    } catch (e) { /* .error not found yet */ }

    /* Also check if process exited via waitpid (non-blocking) */
    if (toolProcessPid > 0) {
        try {
            const wp = os.waitpid(toolProcessPid, os.WNOHANG);
            if (wp && wp[0] === toolProcessPid) {
                /* Process exited but no marker file — check exit status */
                const status = wp[1];
                const exitCode = (status >> 8) & 0xff;
                if (exitCode !== 0) {
                    toolProcessPid = -1;
                    toolResultSuccess = false;
                    toolResultMessage = "Process exited with code " + exitCode;
                    setView(VIEWS.TOOL_RESULT);
                    needsRedraw = true;
                    announce(toolResultMessage);
                }
                /* If exit code 0 but no .done yet, keep polling briefly */
            }
        } catch (e) { /* waitpid not available or error, keep polling */ }
    }
}

function cancelToolProcess() {
    if (toolProcessPid > 0) {
        try {
            os.kill(toolProcessPid, os.SIGTERM);
            debugLog("cancelToolProcess: killed pid " + toolProcessPid);
        } catch (e) {
            debugLog("cancelToolProcess error: " + e);
        }
        toolProcessPid = -1;
    }
    toolResultSuccess = false;
    toolResultMessage = "Cancelled";
    setView(VIEWS.TOOL_RESULT);
    needsRedraw = true;
    announce("Cancelled");
}

/* drawToolProcessing(), drawToolResult(), drawToolStemReview() -> shadow_ui_tools.mjs */

/* ========== Global Settings Functions ========== */

function enterGlobalSettings() {
    globalSettingsSectionIndex = 0;
    globalSettingsInSection = false;
    globalSettingsItemIndex = 0;
    globalSettingsEditing = false;
    setView(VIEWS.GLOBAL_SETTINGS);
    needsRedraw = true;
    const section = GLOBAL_SETTINGS_SECTIONS[0];
    announce("Settings, " + section.label);
}

function enterGlobalSettingsScreenReader() {
    /* Enter Global Settings and jump directly to Screen Reader section */
    const srIdx = GLOBAL_SETTINGS_SECTIONS.findIndex(s => s.id === "accessibility");
    globalSettingsSectionIndex = srIdx >= 0 ? srIdx : 0;
    globalSettingsInSection = true;
    globalSettingsItemIndex = 0;
    globalSettingsEditing = false;
    setView(VIEWS.GLOBAL_SETTINGS);
    needsRedraw = true;
    const section = GLOBAL_SETTINGS_SECTIONS[globalSettingsSectionIndex];
    const item = section.items[0];
    const value = getMasterFxSettingValue(item);
    announce("Screen Reader Settings, " + item.label + ": " + value);
}

function handleGlobalSettingsAction(key) {
    if (key === "help") {
        helpReturnView = VIEWS.GLOBAL_SETTINGS;
        handleMasterFxSettingsAction("help");
        return;
    }
}

/* ========== End Global Settings Functions ========== */

/* enterMasterFxSettings() -> shadow_ui_master_fx.mjs */

/* Load master FX chain configuration from DSP */
function loadMasterFxChainConfig() {
    /* Rebuild masterFxConfig for the active bus's slot count. Shared object,
     * repopulated on each editor entry (only one bus open at a time). */
    masterFxConfig = {};
    for (let i = 1; i <= activeFxBus.slotCount; i++) {
        masterFxConfig[`fx${i}`] = { module: "" };
    }

    /* Query each slot's module from DSP */
    for (let i = 1; i <= activeFxBus.slotCount; i++) {
        const key = `fx${i}`;
        const moduleId = getMasterFxSlotModule(i - 1);
        masterFxConfig[key].module = moduleId || "";
    }
}

/* Get a parameter from a master FX slot (0-3) */
function getMasterFxParam(slotIndex, key) {
    if (typeof shadow_get_param !== "function") return "";
    try {
        return shadow_get_param(0, fxBusSlotKey(slotIndex, key)) || "";
    } catch (e) {
        return "";
    }
}

/* Read one of the shim's own master-slot facts ("name" = module id, "module" =
 * DSP path).
 *
 * Distinct from getMasterFxSlotModule, which collapses a failed read into "".
 * The saver has to tell "this slot is empty" from "the shim did not answer",
 * because acting on the second as if it were the first erases a loaded slot.
 * Returns null when there is no answer.
 *
 * Hard-coded to the master-bus prefix rather than fxBusSlotKey: the only
 * caller is the master-bus-only branch of saveMasterFxChainConfig, which reads
 * `master_fx:fxN:state` the same way. */
function masterFxShimValue(slotIndex, field) {
    if (typeof shadow_get_param !== "function") return null;
    try {
        const v = shadow_get_param(0, `master_fx:fx${slotIndex + 1}:${field}`);
        return (v === null || v === undefined) ? null : v;
    } catch (e) {
        return null;
    }
}

/* Get module ID loaded in an FX slot (0-based) on the active bus */
function getMasterFxSlotModule(slotIndex) {
    if (typeof shadow_get_param !== "function") return "";
    try {
        /* Query returns the module_id from the shim */
        return shadow_get_param(0, fxBusSlotKey(slotIndex, "name")) || "";
    } catch (e) {
        return "";
    }
}

/* Set module for an FX slot on the active bus */
function setMasterFxSlotModule(slotIndex, dspPath) {
    if (typeof shadow_set_param !== "function") return false;
    /* Clear warning tracking for this slot so warning can show again for new module */
    warningShownForMasterFx.delete(slotIndex);
    try {
        return shadow_set_param(0, fxBusSlotKey(slotIndex, "module"), dspPath || "");
    } catch (e) {
        return false;
    }
}

/* Enter module selection for a Master FX slot */
function enterMasterFxModuleSelect(componentIndex) {
    const comp = activeFxBus.components[componentIndex];
    if (!comp || comp.key === "settings") return;

    /* Set selection index to current module if any */
    const currentModule = masterFxConfig[comp.key]?.module || "";
    selectedMasterFxModuleIndex = MASTER_FX_OPTIONS.findIndex(o => o.id === currentModule);
    if (selectedMasterFxModuleIndex < 0) selectedMasterFxModuleIndex = 0;

    selectingMasterFxModule = true;
    needsRedraw = true;

    /* Announce menu title + initial selection */
    const moduleName = MASTER_FX_OPTIONS[selectedMasterFxModuleIndex]?.name || "None";
    announce(`Select ${comp.label}, ${moduleName}`);
}

/* Apply module selection for Master FX slot */
function applyMasterFxModuleSelection() {
    const comp = activeFxBus.components[selectedMasterFxComponent];
    if (!comp || comp.key === "settings") return;

    const selected = MASTER_FX_OPTIONS[selectedMasterFxModuleIndex];
    if (selected) {
        /* Load the module into the slot */
        setMasterFxSlotModule(selectedMasterFxComponent, selected.dspPath || "");
        masterFxConfig[comp.key].module = selected.id;
        /* Save to config */
        saveMasterFxChainConfig();
    }

    /* Exit module selection mode */
    selectingMasterFxModule = false;
    needsRedraw = true;
}

/* Save master FX chain configuration */
/* forceMasterBus: persist the MASTER bus regardless of which bus the editor is
 * currently showing. The dispatch below reads activeFxBus, which is the right
 * behaviour for an in-editor save but wrong for any caller that already knows
 * which bus changed — notably the overtake autosave, where the editor is not
 * even on screen and activeFxBus is whatever was last visited. */
function saveMasterFxChainConfig(forceMasterBus) {
    /* Master-bus-only below. Send/Move buses persist via their own per-set files
     * instead — dispatch so in-editor edits are saved. Returns the saver
     * contract shared with the send/move savers: true = every due write
     * landed, false = a mailbox read timed out and a write was skipped. */
    if (!forceMasterBus && !activeFxBus.persistConfig) {
        if (activeFxBus.isMoveFx) return saveMoveFxChainConfig();
        return saveSendFxChainConfig();
    }
    let ok = true;
    /* The shim persists the state, but we also save to shadow config */
    try {
        const configPath = HOST_STATE_ROOT + "/shadow_config.json";
        let config = {};
        try {
            const content = host_read_file(configPath);
            if (content) config = JSON.parse(content);
        } catch (e) {}

        /* Save master FX chain - store dspPaths and plugin state for each slot */
        config.master_fx_chain = {
            preset_name: currentMasterPresetName || ""
        };
        let masterFxLfoConfig = null;
        if (typeof shadow_get_param === "function") {
            const lfos = {};
            for (let li = 1; li <= 2; li++) {
                try {
                    const configJson = shadow_get_param(0, "master_fx:lfo" + li + ":config");
                    if (configJson) {
                        lfos["lfo" + li] = JSON.parse(configJson);
                    }
                } catch (e) {}
            }
            if (Object.keys(lfos).length > 0) {
                masterFxLfoConfig = lfos;
            }
        }
        for (let i = 1; i <= 4; i++) {
            const key = `fx${i}`;
            const slotIdx = i - 1;
            /* The SHIM decides what is loaded, not this mirror.
             *
             * masterFxConfig only learns about a slot when something in this
             * file puts it there, so anything that loads a master module by
             * writing `master_fx:fxN:module` to the shim directly was
             * invisible here. The mirror still read empty, the empty-slot
             * branch below wrote "{}" over a slot the shim genuinely had
             * loaded, and the whole master chain was gone on the next boot.
             * It drifted the other way too: a slot cleared through the shim
             * was written back from the stale mirror.
             *
             * A null answer means the read failed (timeout), which is NOT the
             * same as an empty slot -- adopting it would erase a good slot on
             * a busy device. Only a real answer is adopted. */
            const shimId = masterFxShimValue(slotIdx, "name");
            if (shimId !== null && shimId !== (masterFxConfig[key]?.module || "")) {
                debugLog(`MFX save: ${key} adopting shim state "${shimId}" ` +
                         `(mirror had "${masterFxConfig[key]?.module || ""}")`);
                if (!masterFxConfig[key]) masterFxConfig[key] = {};
                masterFxConfig[key].module = shimId;
            }
            const moduleId = masterFxConfig[key]?.module || "";
            const stateFilePath = activeSlotStateDir + "/master_fx_" + slotIdx + ".json";

            if (!moduleId) {
                /* Empty slot - keep LFO snapshot with fx1 state for per-set restore */
                if (slotIdx === 0 && masterFxLfoConfig) {
                    host_write_file(stateFilePath, JSON.stringify({ lfos: masterFxLfoConfig }, null, 2) + "\n");
                } else {
                    host_write_file(stateFilePath, "{}\n");
                }
                continue;
            }

            /* Prefer the path the shim actually dlopen'd. MASTER_FX_OPTIONS is
             * scanned at startup, so a module installed since then is missing
             * from it and resolved to "" -- a state file that looks saved and
             * restores nothing, because the boot loader needs the path. Falls
             * back to the scan when the shim does not answer. */
            const opt = MASTER_FX_OPTIONS.find(o => o.id === moduleId);
            const dspPath = masterFxShimValue(slotIdx, "module") || opt?.dspPath || "";
            const slotConfig = {
                id: moduleId,
                path: dspPath
            };

            /* Snapshot plugin state if available */
            let stateObj = null;
            let paramsObj = null;
            if (typeof shadow_get_param === "function") {
                try {
                    const stateJson = shadow_get_param(0, `master_fx:${key}:state`);
                    if (stateJson) {
                        try {
                            stateObj = JSON.parse(stateJson);
                        } catch (parseErr) {
                            /* State is not JSON — store as opaque string */
                            stateObj = stateJson;
                        }
                        slotConfig.state = stateObj;
                    }
                } catch (e) {
                    /* state not supported - fall back to chain_params */
                }

                /* If no state, save individual params from chain_params */
                if (!stateObj) {
                    try {
                        paramsObj = {};
                        /* Query plugin_id first (needed by CLAP and other host plugins) */
                        try {
                            const pluginId = shadow_get_param(0, `master_fx:${key}:plugin_id`);
                            if (pluginId) {
                                paramsObj["plugin_id"] = pluginId;
                            }
                        } catch (e2) {}
                        const chainParams = getMasterFxChainParams(slotIdx);
                        if (chainParams && chainParams.length > 0) {
                            for (const p of chainParams) {
                                const val = shadow_get_param(0, `master_fx:${key}:${p.key}`);
                                if (val !== null && val !== undefined && val !== "") {
                                    paramsObj[p.key] = val;
                                }
                            }
                        }
                        if (Object.keys(paramsObj).length > 0) {
                            slotConfig.params = paramsObj;
                        }
                    } catch (e) {}
                }
            }

            config.master_fx_chain[key] = slotConfig;

            /* Guard against clobbering a good state file with empty data.
             * If every state/chain_params query came back empty (shim stalled,
             * teardown in progress, module not yet fully loaded), preserve the
             * existing file — same pattern as slot autosave (see ~line 3615). */
            let snapshotOk = false;
            if (stateObj) {
                snapshotOk = true;
            } else if (paramsObj) {
                const realKeys = Object.keys(paramsObj).filter(k => k !== "plugin_id");
                if (realKeys.length > 0) snapshotOk = true;
            }

            if (!snapshotOk) {
                debugLog(`MFX save: skipping ${key} write — no state/params from shim (preserving existing file)`);
                ok = false;
                continue;
            }

            /* Write per-slot state file for shim-side restore at boot */
            const stateFile = {
                module_path: dspPath,
                module_id: moduleId
            };
            if (stateObj) {
                stateFile.state = stateObj;
            } else if (paramsObj) {
                stateFile.params = paramsObj;
            }
            if (slotIdx === 0 && masterFxLfoConfig) {
                stateFile.lfos = masterFxLfoConfig;
            }
            /* Persist bypass — restored by loadMasterFxChainFromConfig at boot
             * via setSlotParam, since the shim's MFX load path doesn't carry
             * this flag through. */
            const bypassedVal = (typeof shadow_get_param === "function")
                ? parseInt(shadow_get_param(0, `master_fx:${key}:bypassed`) || "0", 10)
                : 0;
            if (bypassedVal === 1) {
                stateFile.bypassed = 1;
            }
            host_write_file(stateFilePath, JSON.stringify(stateFile, null, 2) + "\n");
        }

        /* Save overlay knobs mode */
        if (typeof overlay_knobs_get_mode === "function") {
            config.overlay_knobs_mode = overlay_knobs_get_mode();
        }
        /* Save TTS debounce */
        if (typeof tts_get_debounce === "function") {
            config.tts_debounce_ms = tts_get_debounce();
        }
        /* Use JS-cached values instead of reading from shim to avoid
         * race condition where periodic autosave reads shim defaults
         * before loadMasterFxChainFromConfig() has restored them. */
        config.resample_bridge_mode = cachedResampleBridgeMode;
        config.link_audio_routing = cachedLinkAudioRouting;
        config.link_audio_publish = cachedLinkAudioPublish;
        config.latency_comp_enabled = cachedLatencyCompEnabled;

        host_write_file(configPath, JSON.stringify(config, null, 2));
    } catch (e) {
        return false;
    }
    return ok;
}

function saveBrowserPreviewConfig() {
    try {
        const configPath = HOST_STATE_ROOT + "/shadow_config.json";
        let config = {};
        try {
            const content = host_read_file(configPath);
            if (content) config = JSON.parse(content);
        } catch (e) {}
        config.browser_preview = previewEnabled;
        host_write_file(configPath, JSON.stringify(config, null, 2));
    } catch (e) {}
}

function loadBrowserPreviewConfig() {
    try {
        const configPath = HOST_STATE_ROOT + "/shadow_config.json";
        const content = host_read_file(configPath);
        if (!content) return;
        const config = JSON.parse(content);
        if (config.browser_preview !== undefined) {
            previewEnabled = config.browser_preview;
        }
    } catch (e) {}
}

function saveFilebrowserConfig() {
    try {
        const configPath = HOST_STATE_ROOT + "/shadow_config.json";
        let config = {};
        try {
            const content = host_read_file(configPath);
            if (content) config = JSON.parse(content);
        } catch (e) {}
        config.filebrowser_enabled = filebrowserEnabled;
        host_write_file(configPath, JSON.stringify(config, null, 2));
    } catch (e) {}
}

function loadFilebrowserConfig() {
    try {
        const configPath = HOST_STATE_ROOT + "/shadow_config.json";
        const content = host_read_file(configPath);
        if (!content) return;
        const config = JSON.parse(content);
        if (config.filebrowser_enabled !== undefined) {
            filebrowserEnabled = config.filebrowser_enabled;
            /* Sync flag file with config */
            const flagPath = "/data/UserData/schwung/filebrowser_enabled";
            if (filebrowserEnabled) {
                host_write_file(flagPath, "1");
            } else {
                host_remove_dir(flagPath);
            }
        }
    } catch (e) {}
}

/* ==== Param View =========================================================
 *
 * WHICH parameter editor a hosted module opens into: the hierarchy LIST that
 * has always been here, or the KNOB GRID adopted from upstream. Persisted in
 * shadow_config.json alongside the other JS-only settings.
 *
 * Read out of band by shadow_ui_param_pages.mjs through the global below --
 * the same shape as tts_get_enabled / shadow_get_shift_held, because that
 * module is a leaf and must not import this file.
 *
 * Defaults to KNOBS. The grid is the point of the adoption; List is the
 * fallback for anyone who wants the old screen (and is what the screen reader
 * gets regardless -- see paramPagesEnabled). */
/* A LITERAL, not PARAM_VIEW_KNOBS, and deliberately so: test_param_pages_wiring.sh
 * and test_param_view_default.sh pin this number BY EXACT TEXT, so flipping the
 * default is a CI failure someone has to look at rather than a silent change of
 * which editor the whole fleet opens into. 1 is PARAM_VIEW_KNOBS. */
let paramViewGlobal = 1;
globalThis.param_view_get_mode = function() { return paramViewGlobal; };

function saveParamViewConfig() {
    try {
        const configPath = HOST_STATE_ROOT + "/shadow_config.json";
        let config = {};
        try {
            const content = host_read_file(configPath);
            if (content) config = JSON.parse(content);
        } catch (e) {}
        config.param_view = paramViewGlobal;
        host_write_file(configPath, JSON.stringify(config, null, 2));
    } catch (e) {}
}

function loadParamViewConfig() {
    try {
        const configPath = HOST_STATE_ROOT + "/shadow_config.json";
        const content = host_read_file(configPath);
        if (!content) return;
        const config = JSON.parse(content);
        if (typeof config.param_view === "number") {
            paramViewGlobal = config.param_view === PARAM_VIEW_KNOBS
                ? PARAM_VIEW_KNOBS : PARAM_VIEW_LIST;
        }
    } catch (e) {}
}

function savePadTypingConfig() {
    try {
        const configPath = HOST_STATE_ROOT + "/shadow_config.json";
        let config = {};
        try {
            const content = host_read_file(configPath);
            if (content) config = JSON.parse(content);
        } catch (e) {}
        config.pad_typing = padSelectGlobal;
        host_write_file(configPath, JSON.stringify(config, null, 2));
    } catch (e) {}
}

function loadPadTypingConfig() {
    try {
        const configPath = HOST_STATE_ROOT + "/shadow_config.json";
        const content = host_read_file(configPath);
        if (!content) return;
        const config = JSON.parse(content);
        if (config.pad_typing !== undefined) {
            setPadSelectGlobal(config.pad_typing);
        }
    } catch (e) {}
}

function saveTextPreviewConfig() {
    try {
        const configPath = HOST_STATE_ROOT + "/shadow_config.json";
        let config = {};
        try {
            const content = host_read_file(configPath);
            if (content) config = JSON.parse(content);
        } catch (e) {}
        config.text_preview = textPreviewGlobal;
        host_write_file(configPath, JSON.stringify(config, null, 2));
    } catch (e) {}
}

/* Periodic sync: re-read shadow_config.json and apply changes made by web UI.
 * Called from tick() every ~2 seconds. Only updates settings that differ from
 * cached state to avoid unnecessary writes to shared memory.
 *
 * Note: host_read_file() does fopen/fread on the UI thread, which is safe.
 * The SIGABRT was from display_mirror_set (and the late set-pages toggle) which did fopen+fwrite
 * to features.json — we now use _shm variants that only write shared memory. */
let _configSyncTickCounter = 0;
const CONFIG_SYNC_INTERVAL = 88; /* ~2 seconds at 44 ticks/sec */

let _feedbackHoldTickCounter = 0;
const FEEDBACK_HOLD_CHECK_INTERVAL = 10; /* ~4x/sec — run the continuous feedback guard */
let _upgradeOverlayText = null; /* Web-initiated upgrade status for OLED display */

/* Sync JS-only variables from shadow_config.json. Called from tick() every ~2s.
 * IMPORTANT: No C function calls here — only pure JS variable updates.
 * Shared-memory settings are handled by the Go web server via mmap. */
function syncJsOnlySettings() {
    try {
        const configPath = HOST_STATE_ROOT + "/shadow_config.json";
        const content = host_read_file(configPath);
        if (!content) return;
        const c = JSON.parse(content);

        if (c.pad_typing !== undefined && c.pad_typing !== padSelectGlobal) {
            setPadSelectGlobal(c.pad_typing);
        }
        if (c.text_preview !== undefined && c.text_preview !== textPreviewGlobal) {
            setTextPreviewGlobal(c.text_preview);
        }
        if (c.browser_preview !== undefined && c.browser_preview !== previewEnabled) {
            previewEnabled = c.browser_preview;
        }
        if (c.filebrowser_enabled !== undefined && c.filebrowser_enabled !== filebrowserEnabled) {
            filebrowserEnabled = c.filebrowser_enabled;
        }
    } catch (e) {
        /* Ignore errors — file may be mid-write */
    }
}

function loadTextPreviewConfig() {
    try {
        const configPath = HOST_STATE_ROOT + "/shadow_config.json";
        const content = host_read_file(configPath);
        if (!content) return;
        const config = JSON.parse(content);
        if (config.text_preview !== undefined) {
            setTextPreviewGlobal(config.text_preview);
        }
    } catch (e) {}
}

/* Load master FX chain from config at startup.
 * The shim handles actual module loading + state restore from
 * slot_state/master_fx_N.json files at boot. This function just
 * syncs the JS-side masterFxConfig to reflect what the shim loaded. */
function loadMasterFxChainFromConfig() {
    try {
        const configPath = HOST_STATE_ROOT + "/shadow_config.json";
        const content = host_read_file(configPath);
        const config = content ? JSON.parse(content) : {};

        /* Restore overlay knobs mode */
        if (typeof config.overlay_knobs_mode === "number" && typeof overlay_knobs_set_mode === "function") {
            overlay_knobs_set_mode(config.overlay_knobs_mode);
        }
        /* Restore TTS debounce */
        if (typeof config.tts_debounce_ms === "number" && typeof tts_set_debounce === "function") {
            tts_set_debounce(config.tts_debounce_ms);
        }
        if (config.resample_bridge_mode !== undefined && typeof shadow_set_param === "function") {
            const mode = parseResampleBridgeMode(config.resample_bridge_mode);
            shadow_set_param(0, "master_fx:resample_bridge", String(mode));
            cachedResampleBridgeMode = mode;
        }
        if (config.link_audio_routing !== undefined && typeof shadow_set_param === "function") {
            shadow_set_param(0, "master_fx:link_audio_routing", config.link_audio_routing ? "1" : "0");
            cachedLinkAudioRouting = !!config.link_audio_routing;
        }
        if (config.link_audio_publish !== undefined && typeof shadow_set_param === "function") {
            shadow_set_param(0, "master_fx:link_audio_publish", config.link_audio_publish ? "1" : "0");
            cachedLinkAudioPublish = !!config.link_audio_publish;
        }
        if (config.latency_comp_enabled !== undefined && typeof shadow_set_param === "function") {
            shadow_set_param(0, "master_fx:latency_comp_enabled", config.latency_comp_enabled ? "1" : "0");
            cachedLatencyCompEnabled = !!config.latency_comp_enabled;
        }

        /* Restore loaded preset name */
        if (config.master_fx_chain && config.master_fx_chain.preset_name) {
            currentMasterPresetName = config.master_fx_chain.preset_name;
        }

        /* Sync masterFxConfig from state files (shim already loaded the modules) */
        for (let i = 0; i < 4; i++) {
            const key = `fx${i + 1}`;
            const stateFilePath = activeSlotStateDir + "/master_fx_" + i + ".json";
            try {
                const raw = host_read_file(stateFilePath);
                if (raw) {
                    const stateFile = JSON.parse(raw);
                    if (stateFile.module_id) {
                        masterFxConfig[key].module = stateFile.module_id;
                        debugLog(`MFX sync ${key}: module=${stateFile.module_id} (loaded by shim)`);
                    }
                    /* Restore bypass via setSlotParam — the shim doesn't carry
                     * this flag through its load_file path, so we apply it
                     * after autosave has settled. */
                    if (stateFile.bypassed && typeof shadow_set_param === "function") {
                        shadow_set_param(0, `master_fx:${key}:bypassed`, "1");
                    }
                    if (i === 0 && stateFile.lfos && typeof shadow_set_param === "function") {
                        for (let li = 1; li <= 2; li++) {
                            const lfoConfig = stateFile.lfos["lfo" + li];
                            if (!lfoConfig) continue;
                            restoreMasterFxLfo(li, lfoConfig);
                            debugLog(`MFX LFO ${li}: restored target=${lfoConfig.target || "none"}`);
                        }
                    }
                }
            } catch (e) {}
        }
    } catch (e) {
        /* Ignore errors */
    }
}

/* ====================================================================
 * Send FX per-set persistence (auto-recall across set changes).
 *
 * Unlike Master FX (whose modules are restored C-side by the shim at
 * boot from master_fx_<n>.json), the send-FX shim has no boot/set-change
 * restore. So we persist each send slot to per-set files
 * (send_fx_<bus>_<slot>.json + send_fx_meta.json for return levels) and
 * re-load them in JS on set change and init. Format mirrors the master
 * slot files: { id, path, state | params, bypassed }.
 * These use explicit send_fx:* keys (NOT activeFxBus), so they are safe
 * to call regardless of which FX editor is open. JS-only — the Phase-1
 * send GET/SET handlers already forward :state/:chain_params/params. */
const SEND_FX_BUSES = ["a", "b"];
const SEND_FX_SLOTS_JS = 4;

/* onlyBusId (optional): persist just that send bus ("a"/"b"). Each block costs
 * get_param round-trips, so the overtake autosave narrows to the bus that
 * actually changed rather than walking both. */
function saveSendFxChainConfig(onlyBusId) {
    if (typeof shadow_get_param !== "function") return false;
    /* Returns true when every due write landed; false when a mailbox read
     * timed out and a write was skipped (file preserved) — the dirty-driven
     * autosave keeps the bus bit set and retries on false. */
    let ok = true;
    try {
        for (let bi = 0; bi < SEND_FX_BUSES.length; bi++) {
            const busId = SEND_FX_BUSES[bi];
            if (onlyBusId !== undefined && busId !== onlyBusId) continue;
            for (let s = 0; s < SEND_FX_SLOTS_JS; s++) {
                const key = "send_fx:" + busId + ":fx" + (s + 1);
                const filePath = activeSlotStateDir + "/send_fx_" + busId + "_" + s + ".json";
                /* null = mailbox timeout (preserve the file and report it);
                 * "" = genuinely empty slot (persist the removal). The old
                 * `|| ""` collapsed the two, so a stalled shim emptied the
                 * bus on disk. */
                const _name = shadow_get_param(0, key + ":name");
                if (_name === null || _name === undefined) { ok = false; continue; }
                const moduleId = _name;
                if (!moduleId) { host_write_file(filePath, "{}\n"); continue; }

                const opt = (MASTER_FX_OPTIONS || []).find(o => o.id === moduleId);
                const slotConfig = {
                    id: moduleId,
                    module_id: moduleId,
                    path: opt?.dspPath || "",
                    bypassed: parseInt(shadow_get_param(0, key + ":bypassed") || "0", 10) === 1 ? 1 : 0
                };

                /* Prefer opaque module state; fall back to chain_params snapshot. */
                let stateObj = null;
                let paramsObj = null;
                try {
                    const stateJson = shadow_get_param(0, key + ":state");
                    if (stateJson) {
                        try { stateObj = JSON.parse(stateJson); } catch (pe) { stateObj = stateJson; }
                        slotConfig.state = stateObj;
                    }
                } catch (e) {}
                if (!stateObj) {
                    try {
                        paramsObj = {};
                        const pid = shadow_get_param(0, key + ":plugin_id");
                        if (pid) paramsObj["plugin_id"] = pid;
                        const cpJson = shadow_get_param(0, key + ":chain_params");
                        if (cpJson) {
                            const cps = JSON.parse(cpJson);
                            if (Array.isArray(cps)) {
                                for (const p of cps) {
                                    if (p && p.key) {
                                        const v = shadow_get_param(0, key + ":" + p.key);
                                        if (v !== null && v !== undefined && v !== "") paramsObj[p.key] = v;
                                    }
                                }
                            }
                        }
                        if (Object.keys(paramsObj).length > 0) slotConfig.params = paramsObj;
                    } catch (e) {}
                }

                /* Guard against clobbering a good file with empty data when the
                 * shim stalls mid-query (mirrors the master snapshotOk guard). */
                const realParamKeys = paramsObj ? Object.keys(paramsObj).filter(k => k !== "plugin_id") : [];
                if (!stateObj && realParamKeys.length === 0) {
                    /* Got a module id but no usable state — keep any existing file. */
                    ok = false;
                    continue;
                }
                host_write_file(filePath, JSON.stringify(slotConfig, null, 2) + "\n");
            }
        }
        /* Per-set send return levels + Send A->B routing level. A timed-out
         * read must skip the write, not stamp defaults over real levels. */
        const _rlA = shadow_get_param(0, "send_fx:a:return_level");
        const _rlB = shadow_get_param(0, "send_fx:b:return_level");
        const _atob = shadow_get_param(0, "send_fx:a:to_b");
        if (_rlA === null || _rlB === null || _atob === null) {
            ok = false;
        } else {
            const rlA = parseFloat(_rlA || "1.0");
            const rlB = parseFloat(_rlB || "1.0");
            const atob = parseFloat(_atob || "0");
            host_write_file(activeSlotStateDir + "/send_fx_meta.json",
                JSON.stringify({ return_level: { a: isNaN(rlA) ? 1.0 : rlA, b: isNaN(rlB) ? 1.0 : rlB },
                                 send_a_to_b: isNaN(atob) ? 0 : atob }, null, 2) + "\n");
        }
    } catch (e) {
        debugLog("saveSendFxChainConfig error: " + e);
        return false;
    }
    return ok;
}

function restoreSendFxFromFiles() {
    if (typeof shadow_set_param !== "function") return;
    try {
        for (let bi = 0; bi < SEND_FX_BUSES.length; bi++) {
            const busId = SEND_FX_BUSES[bi];
            for (let s = 0; s < SEND_FX_SLOTS_JS; s++) {
                const key = "send_fx:" + busId + ":fx" + (s + 1);
                const filePath = activeSlotStateDir + "/send_fx_" + busId + "_" + s + ".json";
                let data = null;
                try {
                    const raw = host_read_file(filePath);
                    if (raw && raw.length > 3) data = JSON.parse(raw);
                } catch (e) {}

                const dspPath = (data && data.path) ? data.path : "";
                /* Load (or unload when empty) the module first. */
                shadow_set_param(0, key + ":module", dspPath);
                if (!dspPath) continue;

                if (data.state) {
                    const stateStr = (typeof data.state === "string") ? data.state : JSON.stringify(data.state);
                    shadow_set_param(0, key + ":state", stateStr);
                } else if (data.params) {
                    if (data.params.plugin_id) shadow_set_param(0, key + ":plugin_id", data.params.plugin_id);
                    for (const [pk, pv] of Object.entries(data.params)) {
                        if (pk !== "plugin_id") shadow_set_param(0, key + ":" + pk, String(pv));
                    }
                }
                if (data.bypassed) shadow_set_param(0, key + ":bypassed", "1");
            }
        }
        /* Restore per-set send return levels + Send A->B routing level. ALL are
         * ALWAYS pushed (return level default 1.0 unity, Send A->B default 0) so a
         * set with no meta file — or one predating these fields — resets to the
         * defaults instead of inheriting the previous set's values. The shim params
         * are global and not reset per set. */
        try {
            let rlA = 1.0, rlB = 1.0, atobVal = 0;
            const raw = host_read_file(activeSlotStateDir + "/send_fx_meta.json");
            if (raw) {
                const meta = JSON.parse(raw);
                if (meta && meta.return_level) {
                    if (typeof meta.return_level.a === "number") rlA = meta.return_level.a;
                    if (typeof meta.return_level.b === "number") rlB = meta.return_level.b;
                }
                if (meta && typeof meta.send_a_to_b === "number") atobVal = meta.send_a_to_b;
            }
            shadow_set_param(0, "send_fx:a:return_level", rlA.toFixed(3));
            shadow_set_param(0, "send_fx:b:return_level", rlB.toFixed(3));
            shadow_set_param(0, "send_fx:a:to_b", atobVal.toFixed(3));
        } catch (e) {}
    } catch (e) {
        debugLog("restoreSendFxFromFiles error: " + e);
    }
}

/* Move FX per-set persistence — mirrors the Send FX pair above. Each Move FX
 * slot's blocks persist to move_fx_<slot>_<block>.json; per-slot strip levels
 * (volume + Send A/B) go in move_fx_meta.json. MOVE_FX_SLOTS_JS /
 * MOVE_FX_BLOCKS_JS are defined near the FX bus descriptors above. */
/* onlySlot (optional, 0-based): persist just that Move bus. A full walk is
 * MOVE_FX_SLOTS_JS x MOVE_FX_BLOCKS_JS blocks — 16 today, each costing
 * get_param round-trips — which is far too much to spend inside one frame. */
function saveMoveFxChainConfig(onlySlot) {
    if (typeof shadow_get_param !== "function") return false;
    /* Same contract as saveSendFxChainConfig: true = every due write landed;
     * false = a read timed out, file(s) preserved, caller should retry. */
    let ok = true;
    try {
        for (let sl = 0; sl < MOVE_FX_SLOTS_JS; sl++) {
            if (onlySlot !== undefined && sl !== onlySlot) continue;
            for (let b = 0; b < MOVE_FX_BLOCKS_JS; b++) {
                const key = "move_fx:" + (sl + 1) + ":fx" + (b + 1);
                const filePath = activeSlotStateDir + "/move_fx_" + sl + "_" + b + ".json";
                /* null = timeout (preserve + report), "" = genuinely empty. */
                const _name = shadow_get_param(0, key + ":name");
                if (_name === null || _name === undefined) { ok = false; continue; }
                const moduleId = _name;
                if (!moduleId) { host_write_file(filePath, "{}\n"); continue; }

                const opt = (MASTER_FX_OPTIONS || []).find(o => o.id === moduleId);
                const slotConfig = {
                    id: moduleId,
                    module_id: moduleId,
                    path: opt?.dspPath || "",
                    bypassed: parseInt(shadow_get_param(0, key + ":bypassed") || "0", 10) === 1 ? 1 : 0
                };

                let stateObj = null;
                let paramsObj = null;
                try {
                    const stateJson = shadow_get_param(0, key + ":state");
                    if (stateJson) {
                        try { stateObj = JSON.parse(stateJson); } catch (pe) { stateObj = stateJson; }
                        slotConfig.state = stateObj;
                    }
                } catch (e) {}
                if (!stateObj) {
                    try {
                        paramsObj = {};
                        const pid = shadow_get_param(0, key + ":plugin_id");
                        if (pid) paramsObj["plugin_id"] = pid;
                        const cpJson = shadow_get_param(0, key + ":chain_params");
                        if (cpJson) {
                            const cps = JSON.parse(cpJson);
                            if (Array.isArray(cps)) {
                                for (const p of cps) {
                                    if (p && p.key) {
                                        const v = shadow_get_param(0, key + ":" + p.key);
                                        if (v !== null && v !== undefined && v !== "") paramsObj[p.key] = v;
                                    }
                                }
                            }
                        }
                        if (Object.keys(paramsObj).length > 0) slotConfig.params = paramsObj;
                    } catch (e) {}
                }

                const realParamKeys = paramsObj ? Object.keys(paramsObj).filter(k => k !== "plugin_id") : [];
                if (!stateObj && realParamKeys.length === 0) { ok = false; continue; }
                host_write_file(filePath, JSON.stringify(slotConfig, null, 2) + "\n");
            }
        }
        /* Per-slot strip state (volume + sends + mute/solo). ONE bulk GET for
         * all four slots' 7 fields (28 keys: the six levels and the channel strip) at slot 0 — the strip
         * fields resolve slot-independently off the key itself
         * (shadow_direct_get_param's "move_fx:" branch), so slot 0 is just
         * the routing arg. A timed-out read, a bulk-overflow null, or any
         * unresolved (`?`) key must skip the write, not stamp defaults over
         * real levels (test_move_fx_strip_bulk.sh). */
        const strips = [];
        let stripsOk = true;
        const stripKeys = [];
        for (let sl = 0; sl < MOVE_FX_SLOTS_JS; sl++) {
            for (const f of MOVE_STRIP_META_KEYS) {
                stripKeys.push("move_fx:" + (sl + 1) + ":" + f);
            }
        }
        const stripVals = (typeof shadow_get_params === "function")
            ? bulkDecode(String(shadow_get_params(0, "chain:", bulkEncodeItems(stripKeys)) || ""))
            : null;
        if (!stripVals || stripVals.length !== stripKeys.length || stripVals.some(v => v === null)) {
            stripsOk = false;
        } else {
            for (let sl = 0; sl < MOVE_FX_SLOTS_JS; sl++) {
                const base = sl * MOVE_STRIP_META_KEYS.length;
                const _v = stripVals[base], _p = stripVals[base + 1],
                      _sa = stripVals[base + 2], _sb = stripVals[base + 3],
                      _m = stripVals[base + 4], _so = stripVals[base + 5];
                const v = parseFloat(_v || "1.0"), p = parseFloat(_p || "0.5");
                const sa = parseFloat(_sa || "0.0"), sb = parseFloat(_sb || "0.0");
                strips.push({
                    volume: isNaN(v) ? 1.0 : v,
                    pan: isNaN(p) ? 0.5 : p,
                    send_a: isNaN(sa) ? 0.0 : sa,
                    send_b: isNaN(sb) ? 0.0 : sb,
                    muted: (parseInt(_m, 10) === 1) ? 1 : 0,
                    soloed: (parseInt(_so, 10) === 1) ? 1 : 0,
                    ...stripFieldsFromWire(stripVals[base + 6]),
                });
            }
        }
        if (stripsOk) {
            host_write_file(activeSlotStateDir + "/move_fx_meta.json",
                JSON.stringify({ strips: strips }, null, 2) + "\n");
        } else {
            ok = false;
        }
    } catch (e) {
        debugLog("saveMoveFxChainConfig error: " + e);
        return false;
    }
    return ok;
}

function restoreMoveFxFromFiles() {
    if (typeof shadow_set_param !== "function") return;
    try {
        for (let sl = 0; sl < MOVE_FX_SLOTS_JS; sl++) {
            for (let b = 0; b < MOVE_FX_BLOCKS_JS; b++) {
                const key = "move_fx:" + (sl + 1) + ":fx" + (b + 1);
                const filePath = activeSlotStateDir + "/move_fx_" + sl + "_" + b + ".json";
                let data = null;
                try {
                    const raw = host_read_file(filePath);
                    if (raw && raw.length > 3) data = JSON.parse(raw);
                } catch (e) {}

                const dspPath = (data && data.path) ? data.path : "";
                shadow_set_param(0, key + ":module", dspPath);
                if (!dspPath) continue;

                if (data.state) {
                    const stateStr = (typeof data.state === "string") ? data.state : JSON.stringify(data.state);
                    shadow_set_param(0, key + ":state", stateStr);
                } else if (data.params) {
                    if (data.params.plugin_id) shadow_set_param(0, key + ":plugin_id", data.params.plugin_id);
                    for (const [pk, pv] of Object.entries(data.params)) {
                        if (pk !== "plugin_id") shadow_set_param(0, key + ":" + pk, String(pv));
                    }
                }
                if (data.bypassed) shadow_set_param(0, key + ":bypassed", "1");
            }
        }
        /* Restore per-slot strip levels. Apply ALL slots every time, defaulting
         * to unity / no-send when the meta file or a slot entry is absent. The
         * shim's shadow_move_fx_strip[] is global and never reset on set change,
         * so a new/older set with no meta would otherwise inherit the previous
         * set's Move FX levels — explicitly writing defaults here resets them. */
        let moveStrips = null;
        try {
            const raw = host_read_file(activeSlotStateDir + "/move_fx_meta.json");
            if (raw) {
                const meta = JSON.parse(raw);
                if (meta && Array.isArray(meta.strips)) moveStrips = meta.strips;
            }
        } catch (e) {}
        for (let sl = 0; sl < MOVE_FX_SLOTS_JS; sl++) {
            const st = (moveStrips && moveStrips[sl]) ? moveStrips[sl] : null;
            const vol = (st && typeof st.volume === "number") ? st.volume : 1.0;
            const pan = (st && typeof st.pan === "number") ? st.pan : 0.5;
            const sa  = (st && typeof st.send_a === "number") ? st.send_a : 0.0;
            const sb  = (st && typeof st.send_b === "number") ? st.send_b : 0.0;
            shadow_set_param(0, "move_fx:" + (sl + 1) + ":volume", vol.toFixed(3));
            shadow_set_param(0, "move_fx:" + (sl + 1) + ":pan", pan.toFixed(3));
            shadow_set_param(0, "move_fx:" + (sl + 1) + ":send_a", sa.toFixed(3));
            shadow_set_param(0, "move_fx:" + (sl + 1) + ":send_b", sb.toFixed(3));
            /* the channel strip, all five in one write; flat / off when absent */
            shadow_set_param(0, "move_fx:" + (sl + 1) + ":strip", stripWireFromSaved(st));
            /* Both written for EVERY bus, for the same reason the levels are:
             * a set with no meta must RESET the process-wide value rather than
             * inherit the previous project's. That matters most for solo — a
             * stale bus solo would silence every chain slot in the new set,
             * which is why "write it only when this set solos it" is wrong.
             * Clearing is safe against the chain restore that ran just before:
             * the host's setter is a no-op for a bus that is not soloed, and
             * recomputes the shared count rather than zeroing it. */
            shadow_set_param(0, "move_fx:" + (sl + 1) + ":muted",
                             (st && st.muted) ? "1" : "0");
            shadow_set_param(0, "move_fx:" + (sl + 1) + ":soloed",
                             (st && st.soloed) ? "1" : "0");
        }
    } catch (e) {
        debugLog("restoreMoveFxFromFiles error: " + e);
    }
}

/* Enter chain editing view for a slot */
function enterChainEdit(slotIndex) {
    selectedSlot = slotIndex;
    updateFocusedSlot(slotIndex);
    selectedChainComponent = lastChainComponent[slotIndex] || 0;
    /* Load current chain config from DSP */
    loadChainConfigFromSlot(slotIndex);
    setView(VIEWS.CHAIN_EDIT);
    needsRedraw = true;

    /* Announce menu title + initial selection */
    const comp = CHAIN_COMPONENTS[selectedChainComponent];
    const cfg = chainConfigs[selectedSlot];
    const moduleData = cfg && cfg[comp.key];

    let info = "(empty)";
    if (moduleData && moduleData.module) {
        const prefix = comp.key === "midiFx" ? "midi_fx1" : comp.key;
        const displayName = getSlotParam(selectedSlot, `${prefix}:name`) || moduleData.module;
        info = displayName;
    }

    announce(`Slot ${slotIndex + 1}, ${comp.label} ${info}`);
}

/* Scan modules directory for modules of a specific component type */
function scanModulesForType(componentType) {
    const MODULES_DIR = "/data/UserData/schwung/modules";
    const result = [{ id: "", name: "None" }];

    /* Map component type to directory and expected component_type */
    let searchDirs = [];
    let expectedTypes = [];

    if (componentType === "synth") {
        searchDirs = [`${MODULES_DIR}/sound_generators`];
        expectedTypes = ["sound_generator"];
    } else if (componentType === "midiFx") {
        searchDirs = [`${MODULES_DIR}/midi_fx`];
        expectedTypes = ["midi_fx"];
    } else if (componentType === "fx1" || componentType === "fx2" || componentType === "fx3" || componentType === "fx4") {
        searchDirs = [`${MODULES_DIR}/audio_fx`];
        expectedTypes = ["audio_fx"];
    }

    function scanDir(dirPath) {
        try {
            const entries = os.readdir(dirPath) || [];
            const dirList = entries[0];
            if (!Array.isArray(dirList)) return;

            for (const entry of dirList) {
                if (entry === "." || entry === "..") continue;

                const modulePath = `${dirPath}/${entry}/module.json`;
                try {
                    const content = std.loadFile(modulePath);
                    if (!content) continue;

                    const json = JSON.parse(content);
                    cacheModuleAbbrev(json);
                    const modType = json.component_type ||
                                   (json.capabilities && json.capabilities.component_type);

                    if (expectedTypes.includes(modType)) {
                        const scanPacks = json.scan_packs;
                        if (scanPacks) {
                            /* Expand packs: scan subdirectory for extracted
                             * pack directories with info.json */
                            const packsDir = `${dirPath}/${entry}/${scanPacks}`;
                            /* Auto-extract any .rnbopack tarballs */
                            try {
                                const rawEntries = os.readdir(packsDir) || [];
                                const rawList = rawEntries[0];
                                if (Array.isArray(rawList)) {
                                    for (const fn of rawList) {
                                        if (!fn.endsWith('.rnbopack')) continue;
                                        const stem = fn.slice(0, -9);
                                        const infoCheck = `${packsDir}/${stem}/info.json`;
                                        /* Skip if already extracted */
                                        if (std.loadFile(infoCheck)) continue;
                                        host_system_cmd(`mkdir -p '${packsDir}/${stem}' && tar -xf '${packsDir}/${fn}' -C '${packsDir}/${stem}' --strip-components=1 2>/dev/null`);
                                    }
                                }
                            } catch (e2) { /* packs dir may not exist yet */ }
                            try {
                                const packEntries = os.readdir(packsDir) || [];
                                const packList = packEntries[0];
                                if (Array.isArray(packList)) {
                                    for (const pe of packList) {
                                        if (pe === '.' || pe === '..') continue;
                                        const infoPath = `${packsDir}/${pe}/info.json`;
                                        try {
                                            const infoContent = std.loadFile(infoPath);
                                            if (!infoContent) continue;
                                            const info = JSON.parse(infoContent);
                                            const packId = (json.id || entry) + '-' + pe;
                                            const packName = info.name || pe;
                                            if (!result.find(m => m.id === packId)) {
                                                result.push({ id: packId, name: packName });
                                            }
                                        } catch (e2) { /* skip */ }
                                    }
                                }
                            } catch (e2) { /* packs dir not found */ }
                        } else {
                            /* Regular module — add directly */
                            const id = json.id || entry;
                            if (!result.find(m => m.id === id)) {
                                result.push({
                                    id: id,
                                    name: json.name || entry
                                });
                            }
                        }
                    }
                } catch (e) {
                    /* Skip modules without readable module.json */
                }
            }
        } catch (e) {
            /* Failed to read directory */
        }
    }

    for (const dir of searchDirs) {
        scanDir(dir);
    }

    /* Sort modules alphabetically by name, keeping "None" at the top */
    const noneItem = result[0];
    const modules = result.slice(1);
    modules.sort((a, b) => a.name.localeCompare(b.name));

    return [noneItem, ...modules];
}

/* Handle selection in store picker result */
function handleStorePickerResultSelect() {
    /* Every result screen is informational; dismiss returns to the entry
     * context (storeReturnView) or falls back to the Tools menu. */
    if (storeReturnView === VIEWS.GLOBAL_SETTINGS) {
        storeReturnView = null;
        enterGlobalSettings();
        return;
    }
    enterToolsMenu();
    needsRedraw = true;
}

/* Handle back in store picker result — the only store view left. Back
 * and click-dismiss route identically to the entry context. */
function handleStorePickerBack() {
    handleStorePickerResultSelect();
    needsRedraw = true;
}

/* Enter component module selection view */
function enterComponentSelect(slotIndex, componentIndex) {
    const comp = CHAIN_COMPONENTS[componentIndex];
    if (!comp || comp.key === "settings") return;

    selectedSlot = slotIndex;
    selectedChainComponent = componentIndex;

    /* Scan for available modules of this type */
    availableModules = scanModulesForType(comp.key);

    /* Surface this component's User Presets manager (see shadow_ui_presets.mjs)
     * as an indented row tucked directly beneath the loaded module — for any
     * loaded chain component (synth, audio FX, MIDI FX). It rides alongside the
     * module it belongs to (rather than at the top of the swap list) so the
     * picker reads "<loaded module> / its presets" in place. Only shown when a
     * module is loaded, since a preset snapshots its <component>:state. */
    let presetsRowIndex = -1;
    {
        const loaded = chainConfigs[slotIndex] && chainConfigs[slotIndex][comp.key];
        const loadedId = loaded && loaded.module;
        if (loadedId) {
            const presetsRow = {
                id: "__user_presets__",
                /* No module abbrev needed — the indented row sits directly
                 * under the module it belongs to, so context is implicit. */
                name: "  [User Presets]"
            };
            /* Slot it right under the loaded module's entry; if that module
             * isn't in the scan list (e.g. uninstalled), fall back to the top. */
            const loadedIdx = availableModules.findIndex(m => m.id === loadedId);
            presetsRowIndex = loadedIdx >= 0 ? loadedIdx + 1 : 0;
            availableModules.splice(presetsRowIndex, 0, presetsRow);
        }
    }

    selectedModuleIndex = 0;

    if (presetsRowIndex >= 0) {
        /* A module is loaded — default the cursor to its presets row (entering
         * here is usually to reach presets, not to swap modules). */
        selectedModuleIndex = presetsRowIndex;
    } else {
        /* Nothing loaded — default the cursor to the current module if any. */
        const cfg = chainConfigs[slotIndex];
        const current = cfg && cfg[comp.key];
        if (current && current.module) {
            const idx = availableModules.findIndex(m => m.id === current.module);
            if (idx >= 0) selectedModuleIndex = idx;
        }
    }

    setView(VIEWS.COMPONENT_SELECT);
    needsRedraw = true;

    /* Announce menu title + initial selection */
    const moduleName = availableModules[selectedModuleIndex]?.name || "None";
    announce(`Select ${comp.label}, ${moduleName}`);
}

/* Apply the selected module to the component - updates DSP in realtime */
function applyComponentSelection() {
    const comp = CHAIN_COMPONENTS[selectedChainComponent];
    const selected = availableModules[selectedModuleIndex];

    if (!comp || comp.key === "settings") {
        setView(VIEWS.CHAIN_EDIT);
        return;
    }

    /* Check if user selected this component's User Presets manager */
    if (selected && selected.id === "__user_presets__") {
        const loaded = chainConfigs[selectedSlot] && chainConfigs[selectedSlot][comp.key];
        enterPresetBrowser(selectedSlot, comp.key, loaded && loaded.module,
                           getComponentParamPrefix(comp.key));
        return;
    }

    /* Update in-memory config */
    const cfg = chainConfigs[selectedSlot] || createEmptyChainConfig();
    if (selected && selected.id) {
        cfg[comp.key] = { module: selected.id, params: {} };
    } else {
        cfg[comp.key] = null;
    }
    chainConfigs[selectedSlot] = cfg;
    /* A swap MUTATES `cfg` in place and `None` writes null into it, so neither
     * object identity nor the module signature can be what notices this. The
     * model and the DSP disagree from here until something reloads. */
    invalidateChainConfig(selectedSlot);

    /* Track explicit user-removal so autosave can bypass the boot-glitch
     * guard. Set when the slot is now fully empty; reset on any non-empty
     * pick (the user is rebuilding the slot). */
    slotUserCleared[selectedSlot] =
        !cfg.synth && !cfg.fx1 && !cfg.fx2 && !cfg.midiFx;

    /* Apply to DSP - map component key to param key */
    const moduleId = selected && selected.id ? selected.id : "";
    let paramKey = "";
    switch (comp.key) {
        case "synth":
            paramKey = "synth:module";
            break;
        case "fx1":
            paramKey = "fx1:module";
            break;
        case "fx2":
            paramKey = "fx2:module";
            break;
        case "fx3":
            paramKey = "fx3:module";
            break;
        case "fx4":
            paramKey = "fx4:module";
            break;
        case "midiFx":
            paramKey = "midi_fx1:module";
            break;
    }

    /* Feedback gate: if the picked module pulls line-in, warn about speakers.
     * Callback-based — schwung's QuickJS doesn't pump pending jobs so
     * Promise.then never fires. */
    if (paramKey && moduleId) {
        const slotIndex = selectedSlot;  /* capture — shim JUMP_TO_SLOT path can mutate selectedSlot */
        let meta = null;
        try {
            if (typeof host_get_module_metadata === 'function') {
                meta = host_get_module_metadata(moduleId);
            }
        } catch (err) {
            if (typeof host_log === 'function') {
                host_log(`applyComponentSelection: feedback gate metadata error for ${moduleId}: ${err}`);
            }
        }
        maybeConfirmForModule(meta, (ok) => {
            if (!ok) {
                if (typeof host_log === 'function') {
                    host_log(`applyComponentSelection: declined feedback gate for ${moduleId}`);
                }
                loadChainConfigFromSlot(slotIndex);
                slotUserCleared[slotIndex] = false;
                setView(VIEWS.CHAIN_EDIT);
                needsRedraw = true;
                return;
            }
            applyComponentSelectionConfirmed(slotIndex, paramKey, moduleId, comp);
        });
        return;
    }

    /* Clearing a slot (empty moduleId) — no feedback risk, run directly. */
    applyComponentSelectionConfirmed(selectedSlot, paramKey, moduleId, comp);
}

function applyComponentSelectionConfirmed(slotIndex, paramKey, moduleId, comp) {
    if (paramKey) {
        if (typeof host_log === "function") host_log(`applyComponentSelection: slot=${slotIndex} param=${paramKey} module=${moduleId}`);
        const success = setSlotParam(slotIndex, paramKey, moduleId);
        if (typeof host_log === "function") host_log(`applyComponentSelection: setSlotParam returned ${success}`);
        if (!success) {
            print(2, 50, "Failed to apply", 1);
        }

    }

    /* A SYNTH the user just picked may declare the effects that belong behind it.
     * ⭐ ONLY HERE — this is the interactive pick; every restore path
     * reconstructs a chain that has already been shaped. See moduleDefaultFx.
     * Before the reload below, so the refreshed config carries what was seeded. */
    if (moduleId && comp && comp.key === "synth") {
        seedDefaultFxForSlot(slotIndex, moduleId);
        seedDefaultBusesForSlot(slotIndex, moduleId);
    }

    /* Force sync chainConfigs from DSP and reset caches after module change.
     * Without this, the knob overlay can show the old module's name and params
     * because the periodic refreshSlotModuleSignature (every 30 ticks) hasn't
     * run yet to sync the in-memory state with DSP. */
    loadChainConfigFromSlot(slotIndex);
    lastSlotModuleSignatures[slotIndex] = getSlotModuleSignature(slotIndex);
    invalidateKnobContextCache();
    setView(VIEWS.CHAIN_EDIT);
    needsRedraw = true;
}

/* Enter chain settings view */
function enterChainSettings(slotIndex) {
    selectedSlot = slotIndex;
    selectedChainSetting = 0;
    editingChainSettingValue = false;
    setView(VIEWS.CHAIN_SETTINGS);
    needsRedraw = true;

    /* Announce menu title + initial selection */
    const setting = SLOT_SETTINGS[0];
    const val = getSlotSettingValue(slotIndex, setting);
    announce(`Chain Settings, ${setting.label}: ${val}`);
}

/* Get current value for a chain setting */
/* Check if a slot is in MPE mode (Recv=All + Fwd=THRU) */
function isSlotMpeMode(slot) {
    const recv = parseInt(getSlotParam(slot, "slot:receive_channel")) || 0;
    const fwd = parseInt(getSlotParam(slot, "slot:forward_channel"));
    return recv === 0 && fwd === -2;
}

/* State to restore when MPE mode is turned off */
const chainMpePreState = [null, null, null, null];

function getChainSettingValue(slot, setting) {
    if (setting.key === "mpe_mode") {
        return isSlotMpeMode(slot) ? "On" : "Off";
    }
    const val = getSlotParam(slot, setting.key);
    if (val === null) return "-";

    if (setting.key === "slot:volume") {
        const pct = Math.round(parseFloat(val) * 100);
        return `${pct}%`;
    }
    if (setting.key === "slot:send_a" || setting.key === "slot:send_b") {
        const pct = Math.round(parseFloat(val) * 100);
        return `${pct}%`;
    }
    if (setting.key === "slot:muted") {
        return parseInt(val) ? "Yes" : "No";
    }
    if (setting.key === "slot:soloed") {
        return parseInt(val) ? "Yes" : "No";
    }
    if (setting.key === "slot:forward_channel") {
        const ch = parseInt(val);
        if (ch === -2) return "Thru";
        if (ch === -1) return "Auto";
        return `Ch ${ch + 1}`;  // Internal 0-15 → display 1-16
    }
    if (setting.key === "slot:receive_channel") {
        const ch = parseInt(val);
        return ch === 0 ? "All" : `Ch ${val}`;
    }
    if (setting.key === "slot:transpose") {
        const n = parseInt(val) || 0;
        if (n === 0) return "0 st";
        return `${n > 0 ? "+" : ""}${n} st`;
    }
    if (setting.key === "midi_fx_pre_mode") {
        return parseInt(val) ? "Schw+Move" : "Schw";
    }
    return String(val);
}

/* Adjust a chain setting value */
function adjustChainSetting(slot, setting, delta) {
    if (setting.type === "action") return;

    /* MPE Mode toggle: sets recv/fwd/synth MPE in one action */
    if (setting.key === "mpe_mode") {
        const mpeOn = isSlotMpeMode(slot);
        if (delta > 0 && !mpeOn) {
            chainMpePreState[slot] = {
                recv: getSlotParam(slot, "slot:receive_channel"),
                fwd: getSlotParam(slot, "slot:forward_channel"),
            };
            shadowSetParamBlocking(slot, "slot:receive_channel", "0");    /* All */
            shadowSetParamBlocking(slot, "slot:forward_channel", "-2");   /* THRU */
            shadowSetParamBlocking(slot, "synth:mpe_enabled", "1");
        } else if (delta < 0 && mpeOn) {
            const prev = chainMpePreState[slot];
            shadowSetParamBlocking(slot, "slot:receive_channel", prev?.recv || String(slot + 1));
            shadowSetParamBlocking(slot, "slot:forward_channel", prev?.fwd || "-1");
            shadowSetParamBlocking(slot, "synth:mpe_enabled", "0");
            chainMpePreState[slot] = null;
        }
        return;
    }

    const currentVal = getSlotParam(slot, setting.key);
    let newVal;

    if (setting.type === "float") {
        const parsed = parseFloat(currentVal);
        const current = isNaN(parsed) ? setting.min : parsed;
        newVal = Math.max(setting.min, Math.min(setting.max, current + delta * setting.step));
        newVal = newVal.toFixed(2);
    } else if (setting.type === "int") {
        const parsed = parseInt(currentVal);
        const current = isNaN(parsed) ? setting.min : parsed;
        newVal = Math.max(setting.min, Math.min(setting.max, current + delta * setting.step));
        newVal = String(newVal);
    }

    if (newVal !== undefined) {
        setSlotParam(slot, setting.key, newVal);
    }
}

/* ========== Knob Editor Functions ========== */

/* Enter knob editor for a slot */
function enterKnobEditor(slot) {
    knobEditorSlot = slot;
    knobEditorIndex = 0;
    loadKnobAssignments(slot);
    setView(VIEWS.KNOB_EDITOR);
    needsRedraw = true;

    /* Announce menu title + initial selection */
    const assignLabel = getKnobAssignmentLabel(knobEditorAssignments[0]);
    announce(`Knob Editor, Knob 1: ${assignLabel}`);
}

/* Load current knob assignments from DSP */
function loadKnobAssignments(slot) {
    knobEditorAssignments = [];
    for (let i = 0; i < NUM_KNOBS; i++) {
        const target = getSlotParam(slot, `knob_${i + 1}_target`) || "";
        const param = getSlotParam(slot, `knob_${i + 1}_param`) || "";
        knobEditorAssignments.push({ target, param });
    }
}

/* Get available targets for knob assignment (components with modules loaded) */
function getKnobTargets(slot) {
    const targets = [{ id: "", name: "(None)" }];
    const cfg = chainConfigs[slot];
    if (!cfg) return targets;

    /* MIDI FX */
    if (cfg.midiFx && cfg.midiFx.module) {
        const name = getSlotParam(slot, "midi_fx1:name") || cfg.midiFx.module;
        targets.push({ id: "midi_fx1", name: `MIDI FX: ${name}` });
    }

    /* Synth */
    if (cfg.synth && cfg.synth.module) {
        const name = getSlotParam(slot, "synth:name") || cfg.synth.module;
        targets.push({ id: "synth", name: `Synth: ${name}` });
    }

    /* FX 1 */
    if (cfg.fx1 && cfg.fx1.module) {
        const name = getSlotParam(slot, "fx1:name") || cfg.fx1.module;
        targets.push({ id: "fx1", name: `FX1: ${name}` });
    }

    /* FX 2 */
    if (cfg.fx2 && cfg.fx2.module) {
        const name = getSlotParam(slot, "fx2:name") || cfg.fx2.module;
        targets.push({ id: "fx2", name: `FX2: ${name}` });
    }

    /* FX 3 */
    if (cfg.fx3 && cfg.fx3.module) {
        const name = getSlotParam(slot, "fx3:name") || cfg.fx3.module;
        targets.push({ id: "fx3", name: `FX3: ${name}` });
    }

    /* FX 4 */
    if (cfg.fx4 && cfg.fx4.module) {
        const name = getSlotParam(slot, "fx4:name") || cfg.fx4.module;
        targets.push({ id: "fx4", name: `FX4: ${name}` });
    }

    return targets;
}

/* Get available params for a target via ui_hierarchy or known params */
function getKnobParamsForTarget(slot, target) {
    const params = [];

    /* Try to get params from ui_hierarchy */
    const hierarchy = getSlotParam(slot, `${target}:ui_hierarchy`);
    if (hierarchy) {
        try {
            const hier = JSON.parse(hierarchy);
            /* Collect all knob-mappable params from the hierarchy */
            if (hier.levels) {
                for (const levelName in hier.levels) {
                    const level = hier.levels[levelName];
                    if (level.knobs && Array.isArray(level.knobs)) {
                        for (const knob of level.knobs) {
                            /* knob can be just a param name or a {key, label} object */
                            if (typeof knob === "string") {
                                if (!params.find(p => p.key === knob)) {
                                    params.push({ key: knob, label: knob });
                                }
                            } else if (knob.key) {
                                if (!params.find(p => p.key === knob.key)) {
                                    params.push({ key: knob.key, label: knob.label || knob.key });
                                }
                            }
                        }
                    }
                    /* Also check params array */
                    if (level.params && Array.isArray(level.params)) {
                        for (const p of level.params) {
                            if (typeof p === "string") {
                                if (!params.find(pp => pp.key === p)) {
                                    params.push({ key: p, label: p });
                                }
                            } else if (p.key) {
                                if (!params.find(pp => pp.key === p.key)) {
                                    params.push({ key: p.key, label: p.label || p.key });
                                }
                            }
                        }
                    }
                }
            }
        } catch (e) {
            /* Parse error, fall back to known params */
        }
    }

    /* Fall back to chain_params metadata before using hardcoded defaults */
    if (params.length === 0) {
        const chainParamsJson = getSlotParam(slot, `${target}:chain_params`);
        if (chainParamsJson) {
            try {
                const chainParams = JSON.parse(chainParamsJson);
                if (Array.isArray(chainParams)) {
                    for (const p of chainParams) {
                        if (!p || !p.key) continue;
                        if (!params.find(pp => pp.key === p.key)) {
                            params.push({ key: p.key, label: p.name || p.label || p.key });
                        }
                    }
                }
            } catch (e) {
                /* Parse error, continue to legacy hardcoded fallback */
            }
        }
    }

    /* If no params from hierarchy, use known defaults */
    if (params.length === 0) {
        if (target === "synth") {
            params.push({ key: "preset", label: "Preset" });
            params.push({ key: "volume", label: "Volume" });
        } else {
            /* FX params */
            params.push({ key: "wet", label: "Wet" });
            params.push({ key: "dry", label: "Dry" });
            params.push({ key: "room_size", label: "Room Size" });
            params.push({ key: "damping", label: "Damping" });
        }
    }

    return params;
}

function getNumericParamsForTarget(slot, target, numericOnly = true) {
    const params = [];
    const seen = new Set();
    const chainMetaByKey = new Map();
    const chainParamsJson = getSlotParam(slot, `${target}:chain_params`);
    if (!chainParamsJson) return params;

    try {
        const chainParams = JSON.parse(chainParamsJson);
        if (!Array.isArray(chainParams)) return params;
        for (const p of chainParams) {
            if (!p || !p.key) continue;
            chainMetaByKey.set(p.key, p);
        }

        const hierarchyJson = getSlotParam(slot, `${target}:ui_hierarchy`);
        if (hierarchyJson) {
            try {
                const hierarchy = JSON.parse(hierarchyJson);
                const levels = hierarchy && hierarchy.levels && typeof hierarchy.levels === "object"
                    ? hierarchy.levels : null;
                if (levels) {
                    for (const levelName of Object.keys(levels)) {
                        const level = levels[levelName];
                        if (!level || !Array.isArray(level.params)) continue;

                        const childPrefix = (typeof level.child_prefix === "string") ? level.child_prefix : "";
                        const rawChildCount = parseInt(level.child_count, 10);
                        const childCount = Number.isFinite(rawChildCount) ? Math.max(0, rawChildCount) : 0;
                        const childLabel = (typeof level.child_label === "string" && level.child_label)
                            ? level.child_label : "Item";

                        for (const entry of level.params) {
                            const key = (typeof entry === "string") ? entry : (entry && entry.key ? entry.key : "");
                            if (!key) continue;

                            const meta = chainMetaByKey.get(key);
                            if (!meta) continue;
                            const type = (meta.type || "").toLowerCase();
                            const isNumeric = type === "float" || type === "int" ||
                                (!type && (meta.min !== undefined || meta.max !== undefined));
                            if (numericOnly && !isNumeric) continue;

                            if (childPrefix && childCount > 0) {
                                for (let i = 0; i < childCount; i++) {
                                    const fullKey = `${childPrefix}${i}_${key}`;
                                    if (seen.has(fullKey)) continue;
                                    const baseLabel = meta.name || meta.label || key;
                                    params.push({ key: fullKey, label: `${childLabel} ${i + 1} ${baseLabel}` });
                                    seen.add(fullKey);
                                }
                            } else {
                                if (seen.has(key)) continue;
                                params.push({ key, label: meta.name || meta.label || key });
                                seen.add(key);
                            }
                        }
                    }
                }
            } catch (e) {
                /* Ignore ui_hierarchy parse errors and fall back to chain_params list. */
            }
        }

        if (params.length > 0) return params;

        for (const p of chainParams) {
            if (!p || !p.key) continue;
            const type = (p.type || "").toLowerCase();
            const isNumeric = type === "float" || type === "int" ||
                (!type && (p.min !== undefined || p.max !== undefined));
            if (numericOnly && !isNumeric) continue;
            if (!seen.has(p.key)) {
                params.push({ key: p.key, label: p.name || p.label || p.key });
                seen.add(p.key);
            }
        }
    } catch (e) {
        /* Ignore parse errors and return empty numeric set. */
    }

    return params;
}

function inferLinkedTargetComponentKey(paramKey, meta) {
    if (meta && typeof meta.target_key === "string" && meta.target_key.trim()) {
        return meta.target_key.trim();
    }
    return "";
}

function inferLinkedTargetParamKey(componentKey, meta) {
    if (meta && typeof meta.param_key === "string" && meta.param_key.trim()) {
        return meta.param_key.trim();
    }
    return "";
}

function parseMetaStringList(value) {
    if (Array.isArray(value)) {
        return value
            .map(v => String(v).trim())
            .filter(Boolean);
    }
    if (typeof value === "string") {
        return value
            .split(",")
            .map(v => v.trim())
            .filter(Boolean);
    }
    return [];
}

function buildModulePickerOptions(meta) {
    if (hierEditorSlot < 0 || !hierEditorComponent || hierEditorIsMasterFx) {
        return [];
    }

    const opts = [];
    const seen = new Set();
    const allowNone = meta && meta.allow_none !== undefined ? parseMetaBool(meta.allow_none) : true;
    const allowSelf = meta && meta.allow_self !== undefined ? parseMetaBool(meta.allow_self) : false;
    const allowedTargets = new Set(parseMetaStringList(meta && meta.allowed_targets));
    const selfTarget = getComponentParamPrefix(hierEditorComponent);

    if (allowNone) {
        opts.push("");
        seen.add("");
    }

    const targets = getKnobTargets(hierEditorSlot);
    for (const target of targets) {
        if (!target || !target.id) continue;
        if (!allowSelf && selfTarget && target.id === selfTarget) continue;
        if (allowedTargets.size > 0 && !allowedTargets.has(target.id)) continue;
        if (seen.has(target.id)) continue;
        opts.push(target.id);
        seen.add(target.id);
    }

    return opts;
}

function buildParameterPickerOptions(paramKey, meta) {
    if (hierEditorSlot < 0 || !hierEditorComponent || hierEditorIsMasterFx) {
        return [];
    }

    const opts = [];
    const seen = new Set();
    const allowNone = meta && meta.allow_none !== undefined ? parseMetaBool(meta.allow_none) : true;
    if (allowNone) {
        opts.push("");
        seen.add("");
    }

    const prefix = getComponentParamPrefix(hierEditorComponent);
    if (!prefix) return opts;

    const targetKey = inferLinkedTargetComponentKey(paramKey, meta);
    if (!targetKey) return opts;

    const selectedTarget = getSlotParam(hierEditorSlot, `${prefix}:${targetKey}`) || "";
    if (!selectedTarget) return opts;

    const numericOnly = meta && meta.numeric_only !== undefined ? parseMetaBool(meta.numeric_only) : true;
    const params = getNumericParamsForTarget(hierEditorSlot, selectedTarget, numericOnly);
    for (const param of params) {
        if (!param || !param.key || seen.has(param.key)) continue;
        opts.push(param.key);
        seen.add(param.key);
    }

    return opts;
}

function getDynamicPickerMeta(key, meta) {
    if (!meta || typeof meta !== "object") return meta;
    const rawType = String(meta.type || "").toLowerCase();
    if (rawType !== "module_picker" && rawType !== "parameter_picker") return meta;

    const dynamicOptions = rawType === "module_picker"
        ? buildModulePickerOptions(meta)
        : buildParameterPickerOptions(key, meta);

    return {
        ...meta,
        type: "enum",
        options: dynamicOptions,
        picker_type: rawType,
        none_label: meta.none_label || "(none)"
    };
}

function buildDynamicPickerTargetItems(meta) {
    const optionIds = buildModulePickerOptions(meta);
    const sourceTargets = getKnobTargets(hierEditorSlot);
    const nameById = new Map();
    for (const target of sourceTargets) {
        if (!target || !target.id) continue;
        nameById.set(target.id, target.name || target.label || target.id);
    }
    return optionIds.map(id => ({
        id,
        label: id ? (nameById.get(id) || id) : (meta.none_label || "(none)")
    }));
}

function buildDynamicPickerParamItemsForTarget(meta, targetId) {
    if (!targetId) return [];
    const numericOnly = meta && meta.numeric_only !== undefined ? parseMetaBool(meta.numeric_only) : true;
    const params = getNumericParamsForTarget(hierEditorSlot, targetId, numericOnly);
    return params.map(p => ({ key: p.key, label: p.label || p.key }));
}

function resetDynamicParamPickerState() {
    dynamicPickerMeta = null;
    dynamicPickerKey = "";
    dynamicPickerTargetKey = "";
    dynamicPickerMode = "target";
    dynamicPickerIndex = 0;
    dynamicPickerTargets = [];
    dynamicPickerParams = [];
    dynamicPickerSelectedTarget = "";
}

function closeDynamicParamPicker(announcement) {
    resetDynamicParamPickerState();
    refreshHierarchyChainParams();
    refreshHierarchyVisibility();
    setView(VIEWS.HIERARCHY_EDITOR);
    needsRedraw = true;
    if (announcement) {
        announce(announcement);
    }
}

function openDynamicParamPicker(key, meta) {
    if (!meta || !meta.picker_type) return false;
    if (hierEditorSlot < 0 || !hierEditorComponent || hierEditorIsMasterFx) return false;

    const prefix = getComponentParamPrefix(hierEditorComponent);
    if (!prefix) return false;

    resetDynamicParamPickerState();
    dynamicPickerMeta = meta;
    dynamicPickerKey = key;
    dynamicPickerTargetKey = inferLinkedTargetComponentKey(key, meta);
    dynamicPickerTargets = buildDynamicPickerTargetItems(meta);

    const currentValue = getSlotParam(hierEditorSlot, `${prefix}:${key}`) || "";
    if (meta.picker_type === "module_picker") {
        const idx = dynamicPickerTargets.findIndex(t => t.id === currentValue);
        dynamicPickerIndex = idx >= 0 ? idx : 0;
        dynamicPickerMode = "target";
        dynamicPickerSelectedTarget = currentValue;
    } else {
        const currentTarget = dynamicPickerTargetKey
            ? (getSlotParam(hierEditorSlot, `${prefix}:${dynamicPickerTargetKey}`) || "")
            : "";
        dynamicPickerSelectedTarget = currentTarget;
        dynamicPickerParams = buildDynamicPickerParamItemsForTarget(meta, currentTarget);

        if (currentTarget && dynamicPickerParams.length > 0) {
            dynamicPickerMode = "param";
            const idx = dynamicPickerParams.findIndex(p => p.key === currentValue);
            dynamicPickerIndex = idx >= 0 ? idx : 0;
        } else {
            dynamicPickerMode = "target";
            const idx = dynamicPickerTargets.findIndex(t => t.id === currentTarget);
            dynamicPickerIndex = idx >= 0 ? idx : 0;
        }
    }

    setView(VIEWS.DYNAMIC_PARAM_PICKER);
    needsRedraw = true;
    if (meta.picker_type === "parameter_picker" && dynamicPickerMode === "param") {
        announce("Select target parameter");
    } else {
        announce("Select target component");
    }
    return true;
}

function handleDynamicParamPickerSelect() {
    if (!dynamicPickerMeta || !dynamicPickerKey) {
        closeDynamicParamPicker("Hierarchy Editor");
        return;
    }

    const prefix = getComponentParamPrefix(hierEditorComponent);
    if (!prefix) {
        closeDynamicParamPicker("Hierarchy Editor");
        return;
    }

    if (dynamicPickerMode === "target") {
        const selectedTarget = dynamicPickerTargets[dynamicPickerIndex];
        if (!selectedTarget) return;

        if (dynamicPickerMeta.picker_type === "module_picker") {
            setSlotParam(hierEditorSlot, `${prefix}:${dynamicPickerKey}`, selectedTarget.id || "");
            const linkedParamKey = inferLinkedTargetParamKey(dynamicPickerKey, dynamicPickerMeta);
            if (linkedParamKey) {
                setSlotParam(hierEditorSlot, `${prefix}:${linkedParamKey}`, "");
            }
            closeDynamicParamPicker(`Target component ${selectedTarget.label || "(none)"}`);
            return;
        }

        /* parameter_picker target stage */
        if (!dynamicPickerTargetKey) {
            closeDynamicParamPicker("No target key");
            return;
        }

        setSlotParam(hierEditorSlot, `${prefix}:${dynamicPickerTargetKey}`, selectedTarget.id || "");
        dynamicPickerSelectedTarget = selectedTarget.id || "";

        if (!dynamicPickerSelectedTarget) {
            setSlotParam(hierEditorSlot, `${prefix}:${dynamicPickerKey}`, "");
            closeDynamicParamPicker("Target cleared");
            return;
        }

        dynamicPickerParams = buildDynamicPickerParamItemsForTarget(dynamicPickerMeta, dynamicPickerSelectedTarget);
        if (dynamicPickerParams.length === 0) {
            setSlotParam(hierEditorSlot, `${prefix}:${dynamicPickerKey}`, "");
            closeDynamicParamPicker("No matching params");
            return;
        }

        dynamicPickerMode = "param";
        dynamicPickerIndex = 0;
        announceMenuItem("Param", dynamicPickerParams[0].label || dynamicPickerParams[0].key || "");
        needsRedraw = true;
        return;
    }

    const selectedParam = dynamicPickerParams[dynamicPickerIndex];
    if (!selectedParam) return;

    if (dynamicPickerTargetKey) {
        setSlotParam(hierEditorSlot, `${prefix}:${dynamicPickerTargetKey}`, dynamicPickerSelectedTarget || "");
    }
    setSlotParam(hierEditorSlot, `${prefix}:${dynamicPickerKey}`, selectedParam.key || "");
    closeDynamicParamPicker(`Target ${dynamicPickerSelectedTarget}:${selectedParam.key}`);
}

/* Get display label for a knob assignment */
function getKnobAssignmentLabel(assignment) {
    if (!assignment || !assignment.target || !assignment.param) {
        return "(None)";
    }
    return `${assignment.target}: ${assignment.param}`;
}

/* Enter param picker for current knob */
function enterKnobParamPicker() {
    knobParamPickerFolder = null;
    knobParamPickerIndex = 0;
    knobParamPickerParams = [];
    knobParamPickerHierarchy = null;
    knobParamPickerLevel = null;
    knobParamPickerPath = [];
    setView(VIEWS.KNOB_PARAM_PICKER);
    needsRedraw = true;

    /* Announce menu title + initial selection */
    const targets = getKnobTargets(knobEditorSlot);
    const targetName = targets[0]?.name || "None";
    announce(`Knob ${knobEditorIndex + 1} Target, ${targetName}`);
}

/* Get items for current level in knob param picker hierarchy */
function getKnobPickerLevelItems(hierarchy, levelName) {
    const items = [];
    if (!hierarchy || !hierarchy.levels || !hierarchy.levels[levelName]) {
        return items;
    }
    const level = hierarchy.levels[levelName];
    const componentPrefix = knobParamPickerFolder || "";
    const isVisible = (entry) => {
        if (!entry || typeof entry !== "object") return true;
        if (entry.visible_if &&
            !evaluateVisibilityConditionForContext(knobEditorSlot, componentPrefix, entry.visible_if, level, -1)) {
            return false;
        }
        if (entry.level && hierarchy.levels && hierarchy.levels[entry.level] &&
            hierarchy.levels[entry.level].visible_if) {
            return evaluateVisibilityConditionForContext(
                knobEditorSlot,
                componentPrefix,
                hierarchy.levels[entry.level].visible_if,
                hierarchy.levels[entry.level],
                -1
            );
        }
        return true;
    };

    /* Add navigation items (levels) and param items */
    if (level.params && Array.isArray(level.params)) {
        for (const p of level.params) {
            if (!isVisible(p)) continue;
            if (typeof p === "string") {
                /* Simple param name */
                items.push({ type: "param", key: p, label: p });
            } else if (p && typeof p === "object") {
                if (p.level) {
                    /* Navigation item - drill into another level */
                    items.push({ type: "nav", level: p.level, label: p.label || p.level });
                } else if (p.key) {
                    /* Param with label */
                    items.push({ type: "param", key: p.key, label: p.label || p.key });
                }
            }
        }
    }

    /* If no params but has knobs, use knobs as params */
    if (items.length === 0 && level.knobs && Array.isArray(level.knobs)) {
        for (const k of level.knobs) {
            if (typeof k === "string") {
                items.push({ type: "param", key: k, label: k });
            } else if (k && k.key) {
                items.push({ type: "param", key: k.key, label: k.label || k.key });
            }
        }
    }

    return items;
}

/* Find first level with params in hierarchy (skip preset browsers) */
function findFirstParamLevel(hierarchy) {
    if (!hierarchy || !hierarchy.levels) return "root";

    /* Check if root has children, follow to first real params level */
    let level = hierarchy.levels.root;
    let levelName = "root";

    /* Skip preset browser levels (those with list_param) */
    while (level && level.list_param && level.children) {
        levelName = level.children;
        level = hierarchy.levels[levelName];
    }

    return levelName;
}

/* Apply knob assignment from picker */
function applyKnobAssignment(target, param) {
    const assignment = { target: target || "", param: param || "" };
    knobEditorAssignments[knobEditorIndex] = assignment;

    /* Save to DSP via set_param */
    const knobNum = knobEditorIndex + 1;
    if (target && param) {
        /* Set knob mapping - DSP uses "target:param" format internally */
        setSlotParam(knobEditorSlot, `knob_${knobNum}_set`, `${target}:${param}`);
    } else {
        /* Clear knob mapping */
        setSlotParam(knobEditorSlot, `knob_${knobNum}_clear`, "1");
    }

    /* Refresh knob mappings cache */
    fetchKnobMappings(knobEditorSlot);
    invalidateKnobContextCache();

    /* Announce and return to knob editor */
    if (target && param) {
        announce(`Knob ${knobNum} assigned to ${param}`);
    } else {
        announce(`Knob ${knobNum} cleared`);
    }
    setView(VIEWS.KNOB_EDITOR);
    needsRedraw = true;
}

/* ========== End Knob Editor Functions ========== */

/* Handle Shift+Click - enter component edit mode */
function handleShiftSelect() {
    const comp = CHAIN_COMPONENTS[selectedChainComponent];
    if (!comp || comp.key === "settings") return;

    /* Shift+click always goes to module chooser (for swapping) */
    enterComponentSelect(selectedSlot, selectedChainComponent);
}

/* Enter component edit mode - try hierarchy editor first, then module UI, then preset browser */
function enterComponentEdit(slotIndex, componentKey) {
    debugLog(`enterComponentEdit: slot=${slotIndex}, key=${componentKey}`);
    selectedSlot = slotIndex;
    editingComponentKey = componentKey;

    /* Check for synth load errors first to show a warning overlay */
    if (componentKey === "synth" && checkAndShowSynthError(slotIndex)) {
        return;
    }

    /* Try hierarchy editor first (for plugins with ui_hierarchy) */
    const hierarchy = getComponentHierarchy(slotIndex, componentKey);
    debugLog(`enterComponentEdit: hierarchy=${hierarchy ? 'found' : 'null'}`);
    if (hierarchy) {
        debugLog(`enterComponentEdit: calling enterHierarchyEditor`);
        enterHierarchyEditor(slotIndex, componentKey);
        return;
    }

    /* Fall back to simple preset browser */
    debugLog(`enterComponentEdit: falling back to simple preset browser`);
    enterComponentEditFallback(slotIndex, componentKey);
}

/* Fallback component edit - simple preset browser */
function enterComponentEditFallback(slotIndex, componentKey) {
    selectedSlot = slotIndex;
    editingComponentKey = componentKey;

    /* Get module ID from chain config */
    const cfg = chainConfigs[slotIndex];
    const moduleData = cfg && cfg[componentKey];
    const moduleId = moduleData ? moduleData.module : null;

    /* Try to load the module's UI */
    if (moduleId && loadModuleUi(slotIndex, componentKey, moduleId)) {
        /* Module UI loaded successfully */
        setView(VIEWS.COMPONENT_EDIT);
        needsRedraw = true;
        return;
    }

    /* CO-RUN: loadModuleUi is refused (it would overwrite globalThis.tick and
     * starve the running tool), so a module with no ui_hierarchy would dead-end
     * on the bare preset browser — and with NO presets there is nothing to show
     * or edit. Before that, give the module its real param menu by synthesizing
     * a hierarchy from its chain_params and entering the (co-run-dispatched)
     * hierarchy editor. Gated to the no-preset case so preset-having modules
     * keep the working preset browser; non-co-run paths are untouched. */
    if (coRunUiActive()) {
        const cPrefix = componentKey === "midiFx" ? "midi_fx1" : componentKey;
        const cCountStr = getSlotParam(slotIndex, `${cPrefix}:preset_count`);
        const cPresetCount = cCountStr ? parseInt(cCountStr) : 0;
        if (cPresetCount <= 0) {
            const synthHier = buildSynthHierarchyFromChainParams(
                getComponentChainParams(slotIndex, componentKey));
            debugLog(`enterComponentEditFallback: co-run no-preset synth=${componentKey} ` +
                     `params=${synthHier ? synthHier.levels.root.params.length : 0}`);
            if (synthHier) {
                enterHierarchyEditorWith(slotIndex, componentKey, synthHier);
                return;
            }
        }
    }

    /* Fall back to simple preset browser */
    const prefix = componentKey === "midiFx" ? "midi_fx1" : componentKey;

    /* Fetch preset count and current preset */
    const countStr = getSlotParam(slotIndex, `${prefix}:preset_count`);
    editComponentPresetCount = countStr ? parseInt(countStr) : 0;

    const presetStr = getSlotParam(slotIndex, `${prefix}:preset`);
    editComponentPreset = presetStr ? parseInt(presetStr) : 0;

    /* Fetch preset name */
    editComponentPresetName = getSlotParam(slotIndex, `${prefix}:preset_name`) || "";

    setView(VIEWS.COMPONENT_EDIT);
    needsRedraw = true;

    /* Announce menu title + initial selection - name first, then position */
    const moduleName = getSlotParam(slotIndex, `${prefix}:name`) || componentKey;
    const presetName = editComponentPresetName || `Preset ${editComponentPreset + 1}`;
    if (editComponentPresetCount > 0) {
        announce(`${moduleName}, ${presetName}, Preset ${editComponentPreset + 1} of ${editComponentPresetCount}`);
    } else {
        announce(`${moduleName}, No presets`);
    }
}

/* ============================================================
 * Hierarchy Editor - Generic parameter editing for plugins
 * ============================================================ */

/* Enter hierarchy-based parameter editor for a component. Fetches the
 * component's real ui_hierarchy; falls back to the preset browser if absent. */
function enterHierarchyEditor(slotIndex, componentKey) {
    const hierarchy = getComponentHierarchy(slotIndex, componentKey);
    if (!hierarchy) {
        /* No hierarchy - fall back to simple preset browser */
        enterComponentEditFallback(slotIndex, componentKey);
        return;
    }
    enterHierarchyEditorWith(slotIndex, componentKey, hierarchy);
}

/* Enter the hierarchy editor with an explicit hierarchy object. Lets callers
 * inject a SYNTHESIZED hierarchy (see buildSynthHierarchyFromChainParams) for a
 * component that lacks a real ui_hierarchy — used in co-run, where loadModuleUi
 * is refused so a preset-less module would otherwise dead-end on "No presets".
 * Editing resolves real min/max/type/options from hierEditorChainParams via
 * getParamMetadata(), so the injected level only needs each param's `key`.
 * NOTE for future edits: a synthesized hierarchy has no preset level, so
 * changeHierPreset() early-returns and the loading-transition re-fetch is
 * guarded by `if (newHier)` — don't "fix" those guards to re-pull the
 * hierarchy unconditionally or it would clobber the synthesized one with null. */
/*
 * One-shot: skip the grid for the NEXT entry only.
 *
 * The grid hands a param it will not edit itself (a filepath, a canvas, a
 * wav_position, a string) back to the list editor, and it does that by
 * re-entering the list editor for the same component -- which is the very
 * call the grid intercepts. Without this the hand-off would bounce straight
 * back into the grid and the file browser would be unreachable.
 *
 * Cleared by the entry it suppresses, never by anything else, so it cannot
 * leak into a later unrelated open.
 */
let suppressParamPagesOnce = false;

/*
 * The io the grid writes THROUGH for an ordinary chain component.
 *
 * FORK NOTE: minimal on purpose. Upstream's also supplies `trailingMenus`
 * (My Presets / Module pages appended to the plan) and `runAction` (what Save
 * or Swap does), which need the user-preset record store and the
 * grid-opened-a-modal reconciler this fork does not have -- see the TODOs in
 * docs/PARAM_PAGES.md. Without them the plan simply carries no trailing menu
 * pages, which is a smaller page set, not a broken one.
 *
 * `null` is a valid answer and means "use the controller's defaults", which
 * for a slot chain read/write straight through getSlotParam/setSlotParam.
 */
function componentParamPagesIo(slotIndex, componentKey) {
    return null;
}

/*
 * The three things that differ between chain editors, handed to the grid as
 * DATA. FORK NOTE: null everywhere for now -- this pass wires the SLOT chain
 * only, so the defaults (label "S<n>", moduleKey "<prefix>_module", Back to
 * VIEWS.CHAIN_EDIT) are correct. Master FX opens through a different function
 * in this fork and is not wired; when it is, this is where its label/moduleKey
 * /returnView go, and it is deliberately the ONE place that knows there are
 * two chain editors.
 */
function paramPagesChromeFor(componentKey) {
    return null;
}

/*
 * The grid could not draw this page kind (modes, child) -- or could not draw
 * at all -- so fall back to the list editor for the component it was on.
 *
 * Called from the draw dispatchers, which is the only place that can know the
 * grid declined: drawParamPages() returns false rather than leaving a blank
 * screen.
 */
function enterHierarchyEditorFromParamPages() {
    if (!paramPagesActive()) return false;
    const slotIndex = paramPagesSlot();
    const componentKey = paramPagesComponent();
    exitParamPages();
    suppressParamPagesOnce = true;
    enterHierarchyEditor(slotIndex, componentKey);
    return view === VIEWS.HIERARCHY_EDITOR;
}

/*
 * Hand one param to the LIST editor's own screen.
 *
 * A filepath, canvas, wav_position or string param has an editor that only
 * exists inside the hierarchy editor, and the grid deliberately does not
 * reimplement it (see shadow_ui_param_pages.mjs). So leave the grid, open the
 * list editor on the same component, and let the user finish there.
 *
 * FORK NOTE: upstream additionally re-finds the param inside the freshly
 * planned hierarchy and opens ITS editor directly, restoring level and child
 * index. That needs indexOfHierParam / findLevelListingParam plumbing this
 * fork has not grown yet, so here you land on the component's list and pick
 * the row -- one extra gesture, and never a dead end. TODO in
 * docs/PARAM_PAGES.md.
 */
function openParamEditorFromGrid(slotIndex, fullKey, meta) {
    const componentKey = paramPagesComponent();
    clearParamPagesTouch();
    exitParamPages();
    suppressParamPagesOnce = true;
    enterHierarchyEditor(slotIndex, componentKey);
    needsRedraw = true;
}

function enterHierarchyEditorWith(slotIndex, componentKey, hierarchy) {
    if (!hierarchy) {
        /* No hierarchy - fall back to simple preset browser */
        enterComponentEditFallback(slotIndex, componentKey);
        return;
    }

    /*
     * THE KNOB GRID IS THE DEFAULT PARAMETER EDITOR.
     *
     * Same component, same declared contract, a different arrangement of it.
     * paramPagesEnabled() is the whole of the decision -- Param View, and the
     * screen reader, which always gets the list because a grid announces a
     * page where a list announces a row.
     *
     * Placed here rather than in enterHierarchyEditor() above so a caller that
     * injects a SYNTHESIZED hierarchy (co-run) reaches it too: the grid plans
     * from ui_hierarchy + chain_params itself and does not need the object,
     * but the fallback below does, and both entries must agree about which
     * editor opens or the two paths drift.
     */
    if (paramPagesEnabled() && !suppressParamPagesOnce) {
        enterParamPages(slotIndex, componentKey,
                        getComponentParamPrefix(componentKey), null,
                        componentParamPagesIo(slotIndex, componentKey),
                        paramPagesChromeFor(componentKey));
        return;
    }
    suppressParamPagesOnce = false;

    /* Dismiss any active overlay and clear pending knob state */
    hideOverlay();
    invalidateKnobContextCache();
    pendingHierKnobIndex = -1;
    pendingHierKnobDelta = 0;

    hierEditorSlot = slotIndex;
    hierEditorComponent = componentKey;
    hierEditorHierarchy = hierarchy;
    hierEditorLevel = hierarchy.modes ? null : "root";  // Start at mode select if modes exist
    hierEditorPath = [];
    hierEditorChildIndex = -1;
    hierEditorChildCount = 0;
    hierEditorChildLabel = "";
    hierEditorSelectedIdx = 0;
    hierEditorEditMode = false;
    resetHierarchyEditState();
    hierEditorIsMasterFx = false;
    hierEditorMasterFxSlot = -1;
    filepathBrowserState = null;
    filepathBrowserParamKey = "";
    resetDynamicParamPickerState();

    /* Fetch chain_params metadata for this component */
    hierEditorChainParams = getComponentChainParams(slotIndex, componentKey);

    /* Set up param shims for this component */
    setupModuleParamShims(slotIndex, componentKey);

    /* Load current level's params and knobs */
    loadHierarchyLevel();

    /* Check for synth errors (missing assets) when entering synth editor */
    if (componentKey === "synth") {
        checkAndShowSynthError(slotIndex);
    }

    setView(VIEWS.HIERARCHY_EDITOR);
    needsRedraw = true;

    /* Announce menu title + initial selection */
    const prefix = componentKey === "midiFx" ? "midi_fx1" : componentKey;
    const moduleName = getSlotParam(slotIndex, `${prefix}:name`) || componentKey;

    if (hierEditorIsPresetLevel && hierEditorPresetCount > 0) {
        /* Preset browser level - announce preset name first, then position */
        const presetName = hierEditorPresetName || `Preset ${hierEditorPresetIndex + 1}`;
        announce(`${moduleName}, ${presetName}, Preset ${hierEditorPresetIndex + 1} of ${hierEditorPresetCount}`);
    } else if (hierEditorParams.length > 0) {
        const param = hierEditorParams[0];
        const label = param.label || param.key;
        const value = param.value || "";
        announce(`${moduleName}, ${label}: ${value}`);
    } else {
        announce(`${moduleName}, No parameters`);
    }
}

/* Enter hierarchy-based parameter editor for a Master FX slot */
function enterMasterFxHierarchyEditor(fxSlot) {
    if (fxSlot < 0 || fxSlot >= 4) return;

    const hierarchy = getMasterFxHierarchy(fxSlot);
    if (!hierarchy) {
        /* No hierarchy - just return, module selection is available */
        return;
    }

    /* Dismiss any active overlay and clear pending knob state */
    hideOverlay();
    invalidateKnobContextCache();
    pendingHierKnobIndex = -1;
    pendingHierKnobDelta = 0;

    /* Set up hierarchy editor for Master FX
     * Use slot 0 (all Master FX params use slot 0)
     * Component key is "master_fx:fxN" so params become "master_fx:fxN:param" */
    const fxKey = `fx${fxSlot + 1}`;
    hierEditorSlot = 0;
    hierEditorComponent = `master_fx:${fxKey}`;
    hierEditorHierarchy = hierarchy;
    hierEditorLevel = hierarchy.modes ? null : "root";
    hierEditorPath = [];
    hierEditorChildIndex = -1;
    hierEditorChildCount = 0;
    hierEditorChildLabel = "";
    hierEditorSelectedIdx = 0;
    hierEditorEditMode = false;
    resetHierarchyEditState();
    hierEditorIsMasterFx = true;
    hierEditorMasterFxSlot = fxSlot;
    resetDynamicParamPickerState();

    /* Fetch chain_params metadata for this Master FX slot */
    hierEditorChainParams = getMasterFxChainParams(fxSlot);

    /* Set up param shims for Master FX component */
    setupModuleParamShims(0, `master_fx:${fxKey}`);

    /* Load current level's params and knobs */
    loadHierarchyLevel();

    setView(VIEWS.HIERARCHY_EDITOR);
    needsRedraw = true;

    /* Announce menu title + initial selection */
    const moduleName = getSlotParam(0, `master_fx:${fxKey}:name`) || `FX ${fxSlot + 1}`;
    if (hierEditorIsPresetLevel && hierEditorPresetCount > 0) {
        /* Preset browser level - announce preset name first, then position */
        const presetName = hierEditorPresetName || `Preset ${hierEditorPresetIndex + 1}`;
        announce(`${moduleName}, ${presetName}, Preset ${hierEditorPresetIndex + 1} of ${hierEditorPresetCount}`);
    } else if (hierEditorParams.length > 0) {
        const param = hierEditorParams[0];
        const label = param.label || param.key;
        const value = param.value || "";
        announce(`${moduleName}, ${label}: ${value}`);
    } else {
        announce(`${moduleName}, No parameters`);
    }
}

function enterSendFxHierarchyEditor(bus, fxSlot) {
    /* Each send bus has 4 FX slots (SEND_FX_SLOTS_JS); the prior >= 3 cap was a
     * leftover from the 3-slot era and blocked the 4th slot's param editor. */
    if (fxSlot < 0 || fxSlot >= SEND_FX_SLOTS_JS) return;
    const busKey = bus === 0 ? "a" : "b";
    const busLabel = bus === 0 ? "Send FX A" : "Send FX B";
    const compKey = `send_fx:${busKey}:fx${fxSlot + 1}`;

    const hierJson = shadow_get_param(0, `${compKey}:ui_hierarchy`);
    let hierarchy = null;
    if (hierJson) {
        try { hierarchy = JSON.parse(hierJson); } catch (e) { /* ignore */ }
    }
    if (!hierarchy) return;

    hideOverlay();
    invalidateKnobContextCache();
    pendingHierKnobIndex = -1;
    pendingHierKnobDelta = 0;

    hierEditorSlot = 0;
    hierEditorComponent = compKey;
    hierEditorHierarchy = hierarchy;
    hierEditorLevel = hierarchy.modes ? null : "root";
    hierEditorPath = [];
    hierEditorChildIndex = -1;
    hierEditorChildCount = 0;
    hierEditorChildLabel = "";
    hierEditorSelectedIdx = 0;
    hierEditorEditMode = false;
    resetHierarchyEditState();
    /* Treat a send slot as an FX-bus component (same as Master FX), NOT a chain
     * slot. The param engine's isMasterFx path builds keys as `${component}:key`
     * (here send_fx:bus:fxN:key) and uses the bus-aware getMasterFx* helpers
     * (activeFxBus is the send bus during send editing) — so it resolves to
     * send_fx:* correctly. The isMasterFx=false (chain-slot) path used
     * getComponentParamPrefix + `${prefix}_module`, which doesn't fit send_fx
     * keys and left modules like dissolver unable to open their params. */
    hierEditorIsMasterFx = true;
    hierEditorMasterFxSlot = fxSlot;
    resetDynamicParamPickerState();

    hierEditorChainParams = getMasterFxChainParams(fxSlot);

    setupModuleParamShims(0, compKey);
    loadHierarchyLevel();

    /* Sends now live in the shared generic editor (MASTER_FX view); return there. */
    hierEditorReturnView = VIEWS.MASTER_FX;
    setView(VIEWS.HIERARCHY_EDITOR);
    needsRedraw = true;

    const moduleName = shadow_get_param(0, `${compKey}:name`) || `FX ${fxSlot + 1}`;
    if (hierEditorParams.length > 0) {
        const param = hierEditorParams[0];
        announce(`${busLabel} ${moduleName}, ${param.label || param.key}: ${param.value || ""}`);
    } else {
        announce(`${busLabel} ${moduleName}, No parameters`);
    }
}

/* Move FX hierarchy editor — mirrors enterSendFxHierarchyEditor. The compKey
 * (move_fx:<slot+1>:fx<block+1>) IS the param prefix the generic editor uses, so
 * everything else resolves the same way as Master/Send FX. */
function enterMoveFxHierarchyEditor(moveSlot, fxSlot) {
    if (moveSlot < 0 || moveSlot >= MOVE_FX_SLOTS_JS) return;
    if (fxSlot < 0 || fxSlot >= MOVE_FX_BLOCKS_JS) return;
    const busLabel = "Move " + (moveSlot + 1) + " FX";
    const compKey = `move_fx:${moveSlot + 1}:fx${fxSlot + 1}`;

    const hierJson = shadow_get_param(0, `${compKey}:ui_hierarchy`);
    let hierarchy = null;
    if (hierJson) {
        try { hierarchy = JSON.parse(hierJson); } catch (e) { /* ignore */ }
    }
    if (!hierarchy) return;

    hideOverlay();
    invalidateKnobContextCache();
    pendingHierKnobIndex = -1;
    pendingHierKnobDelta = 0;

    hierEditorSlot = 0;
    hierEditorComponent = compKey;
    hierEditorHierarchy = hierarchy;
    hierEditorLevel = hierarchy.modes ? null : "root";
    hierEditorPath = [];
    hierEditorChildIndex = -1;
    hierEditorChildCount = 0;
    hierEditorChildLabel = "";
    hierEditorSelectedIdx = 0;
    hierEditorEditMode = false;
    resetHierarchyEditState();
    /* Same as Master/Send FX: treat as an FX-bus component so the param engine
     * builds keys as `${component}:key` (here move_fx:N:fxM:key). */
    hierEditorIsMasterFx = true;
    hierEditorMasterFxSlot = fxSlot;
    resetDynamicParamPickerState();

    hierEditorChainParams = getMasterFxChainParams(fxSlot);

    setupModuleParamShims(0, compKey);
    loadHierarchyLevel();

    hierEditorReturnView = VIEWS.MASTER_FX;
    setView(VIEWS.HIERARCHY_EDITOR);
    needsRedraw = true;

    const moduleName = shadow_get_param(0, `${compKey}:name`) || `FX ${fxSlot + 1}`;
    if (hierEditorParams.length > 0) {
        const param = hierEditorParams[0];
        announce(`${busLabel} ${moduleName}, ${param.label || param.key}: ${param.value || ""}`);
    } else {
        announce(`${busLabel} ${moduleName}, No parameters`);
    }
}

/* Root of the standalone-session tree. */
const STANDALONE_DIR = "/data/UserData/daveboxSA";

/* `standaloneSessionActive` is imported from shared/session_state.mjs — ONE
 * definition, because the file browsers ask the same question to decide
 * whether to hide a live session's project library, and two copies of a
 * liveness probe are two things to keep in step. The rationale for the probe
 * — why liveness rather than a marker, why the fallbacks are permissive —
 * lives with it there.
 *
 * Here it decides whether "exit" means "hand the device back to stock Schwung"
 * rather than "unload this module", so a stale answer sends Shift+Back down
 * the wrong path. */

/* Load params and knobs for current hierarchy level */
function loadHierarchyLevel() {
    if (!hierEditorHierarchy) return;

    const levels = hierEditorHierarchy.levels;
    const levelDef = hierEditorLevel ? levels[hierEditorLevel] : null;

    if (!levelDef) {
        /* At mode selection level - include swap module here */
        hierEditorAllParams = [...(hierEditorHierarchy.modes || []),
                               ...moduleLevelRows(), SWAP_MODULE_ACTION];
        hierEditorAllKnobs = [];
        hierEditorParams = [...hierEditorAllParams];
        hierEditorKnobs = [];
        hierEditorIsPresetLevel = false;
        hierEditorIsDynamicItems = false;
        return;
    }

    /* Determine if this is the top level (swap module only at top) */
    /* Also treat the direct child of root as top level when root has children,
       since root's edit mode (where swap is injected) is never shown in that case */
    const rootDef = levels["root"];
    const isTopLevel = !hierEditorHierarchy.modes && (
        hierEditorLevel === "root" ||
        (rootDef && rootDef.children === hierEditorLevel)
    );

    /* Child selector for levels that require child_prefix */
    if (levelDef.child_prefix && hierEditorChildCount > 0 && hierEditorChildIndex < 0) {
        hierEditorIsPresetLevel = false;
        hierEditorIsDynamicItems = false;
        hierEditorPresetEditMode = false;
        hierEditorAllKnobs = [];
        hierEditorAllParams = [];
        const label = hierEditorChildLabel || "Child";
        for (let i = 0; i < hierEditorChildCount; i++) {
            hierEditorAllParams.push({
                isChild: true,
                childIndex: i,
                label: `${label} ${i + 1}`
            });
        }
        hierEditorParams = [...hierEditorAllParams];
        hierEditorKnobs = [];
        return;
    }

    /* Check if this is a preset browser level */
    if (levelDef.list_param && levelDef.count_param) {
        hierEditorIsPresetLevel = true;
        hierEditorIsDynamicItems = false;
        hierEditorPresetEditMode = false;  /* Reset edit mode when entering preset level */
        hierEditorAllKnobs = levelDef.knobs || [];

        /* Fetch preset count and current preset */
        const prefix = getComponentParamPrefix(hierEditorComponent);
        const countStr = getSlotParam(hierEditorSlot, `${prefix}:${levelDef.count_param}`);
        hierEditorPresetCount = countStr ? parseInt(countStr) : 0;

        const presetStr = getSlotParam(hierEditorSlot, `${prefix}:${levelDef.list_param}`);
        hierEditorPresetIndex = presetStr ? parseInt(presetStr) : 0;

        /* Fetch preset name */
        const nameParam = levelDef.name_param || "preset_name";
        hierEditorPresetName = getSlotParam(hierEditorSlot, `${prefix}:${nameParam}`) || "";

        /* Also load params for preset edit mode (swap only at top level) */
        hierEditorAllParams = isTopLevel
            ? [...(levelDef.params || []), ...moduleLevelRows(), SWAP_MODULE_ACTION]
            : (levelDef.params || []);
    } else if (levelDef.items_param) {
        /* Dynamic items level - fetch items from plugin */
        hierEditorIsPresetLevel = false;
        hierEditorIsDynamicItems = true;
        hierEditorPresetEditMode = false;
        hierEditorSelectParam = levelDef.select_param || "";
        hierEditorNavigateTo = levelDef.navigate_to || "";
        hierEditorAllKnobs = levelDef.knobs || [];

        /* Fetch items list from plugin */
        const prefix = getComponentParamPrefix(hierEditorComponent);
        const itemsJson = getSlotParam(hierEditorSlot, `${prefix}:${levelDef.items_param}`);
        let items = [];
        if (itemsJson) {
            try {
                items = JSON.parse(itemsJson);
            } catch (e) {
                console.log(`Failed to parse items_param: ${e}`);
            }
        }

        /* Convert items to params format with isDynamicItem flag */
        hierEditorAllParams = items.map(item => ({
            isDynamicItem: true,
            label: item.label || item.name || `Item ${item.index}`,
            index: item.index
        }));
        hierEditorParams = [...hierEditorAllParams];
        hierEditorKnobs = [...hierEditorAllKnobs];
    } else {
        hierEditorIsPresetLevel = false;
        hierEditorIsDynamicItems = false;
        hierEditorPresetEditMode = false;
        /* Use hierarchy params for scrollable list, knobs for physical mapping */
        hierEditorAllParams = isTopLevel
            ? [...(levelDef.params || []), ...moduleLevelRows(), SWAP_MODULE_ACTION]
            : (levelDef.params || []);
        hierEditorAllKnobs = levelDef.knobs || [];
    }

    applyHierarchyVisibilityFilters(levelDef);
}

/* Change preset in hierarchy editor preset browser */
function changeHierPreset(delta) {
    if (hierEditorPresetCount <= 0) return;

    /* Get level definition to find param names */
    const levelDef = hierEditorHierarchy.levels[hierEditorLevel];
    if (!levelDef) return;

    /* Calculate new preset with wrapping */
    let newPreset = hierEditorPresetIndex + delta;
    if (newPreset < 0) newPreset = hierEditorPresetCount - 1;
    if (newPreset >= hierEditorPresetCount) newPreset = 0;

    /* Apply the preset change */
    const prefix = getComponentParamPrefix(hierEditorComponent);
    setSlotParam(hierEditorSlot, `${prefix}:${levelDef.list_param}`, String(newPreset));

    /* Update local state */
    hierEditorPresetIndex = newPreset;

    /* Fetch new preset name */
    const nameParam = levelDef.name_param || "preset_name";
    hierEditorPresetName = getSlotParam(hierEditorSlot, `${prefix}:${nameParam}`) || "";

    /* Announce preset change - name first for easier scrolling */
    const presetName = hierEditorPresetName || `Preset ${hierEditorPresetIndex + 1}`;
    announce(`${presetName}, Preset ${hierEditorPresetIndex + 1} of ${hierEditorPresetCount}`);

    /* Re-fetch chain_params for new preset/plugin and invalidate knob cache */
    if (hierEditorIsMasterFx) {
        hierEditorChainParams = getMasterFxChainParams(hierEditorMasterFxSlot);
    } else {
        hierEditorChainParams = getComponentChainParams(hierEditorSlot, hierEditorComponent);
    }
    /* Re-fetch ui_hierarchy too — plugins (e.g. schwung-sfz xsynth fork)
     * emit a different param/knob set per preset. Without this the menu
     * keeps the previous preset's slot list with stale labels until the
     * user exits and re-enters. */
    let newHierarchy = null;
    if (hierEditorIsMasterFx) {
        newHierarchy = getMasterFxHierarchy(hierEditorMasterFxSlot);
    } else {
        newHierarchy = getComponentHierarchy(hierEditorSlot, hierEditorComponent);
    }
    if (newHierarchy) {
        hierEditorHierarchy = newHierarchy;
        /* Rebuild the visible param list from the new hierarchy. */
        loadHierarchyLevel();
    }
    invalidateKnobContextCache();
    /* Plugin set_param("preset", N) may have overwritten knob-mapped values
     * internally (e.g. ambiotica mode change rewrites all 8 knobs). The
     * cached values are now stale, so force a re-read on next knob touch. */
    invalidateKnobValueCache();
}

/* Exit hierarchy editor */
function exitHierarchyEditor() {
    /* Clear pending knob state to prevent stale overlays */
    pendingHierKnobIndex = -1;
    pendingHierKnobDelta = 0;

    clearModuleParamShims();
    clearWavZoomStates();

    /* Determine return view based on whether we're editing Master FX */
    const returnToMasterFx = hierEditorIsMasterFx;

    hierEditorSlot = -1;
    hierEditorComponent = "";
    hierEditorHierarchy = null;
    hierEditorChainParams = [];
    hierEditorAllParams = [];
    hierEditorAllKnobs = [];
    hierEditorChildIndex = -1;
    hierEditorChildCount = 0;
    hierEditorChildLabel = "";
    hierEditorIsPresetLevel = false;
    hierEditorPresetEditMode = false;
    resetHierarchyEditState();
    hierEditorIsMasterFx = false;
    hierEditorMasterFxSlot = -1;
    filepathBrowserState = null;
    filepathBrowserParamKey = "";
    resetDynamicParamPickerState();

    if (hierEditorReturnView) {
        view = hierEditorReturnView;
        hierEditorReturnView = null;
    } else {
        view = returnToMasterFx ? VIEWS.MASTER_FX : VIEWS.CHAIN_EDIT;
    }
    needsRedraw = true;
}

/* Refresh chain_params metadata for dynamic filepath fields (e.g. start_path). */
function refreshHierarchyChainParams() {
    if (hierEditorIsMasterFx) {
        if (hierEditorMasterFxSlot >= 0) {
            hierEditorChainParams = getMasterFxChainParams(hierEditorMasterFxSlot);
        }
        return;
    }

    if (hierEditorSlot >= 0 && hierEditorComponent) {
        hierEditorChainParams = getComponentChainParams(hierEditorSlot, hierEditorComponent);
    }
}

/* Open generic file browser for a filepath parameter */
function openHierarchyFilepathBrowser(key, meta) {
    refreshHierarchyChainParams();
    const effectiveMeta = getParamMetadata(key) || meta;
    if (!effectiveMeta || effectiveMeta.type !== "filepath") return false;

    const fullKey = buildHierarchyParamKey(key);
    const currentVal = getSlotParam(hierEditorSlot, fullKey) || "";
    const prefix = getComponentParamPrefix(hierEditorComponent);

    filepathBrowserParamKey = key;
    filepathBrowserState = buildFilepathBrowserState(effectiveMeta, currentVal);
    /* Arms live preview and runs the module's on_open hook — BEFORE the first
     * refresh, because that hook may set the very params (start_path) the
     * listing is read from. */
    initFilepathPreview(filepathBrowserState, effectiveMeta, fullKey, currentVal,
                        prefix, FILEPATH_BROWSER_PARAM_IO);
    filepathBrowserKnobAccum = 0;

    refreshFilepathBrowser(filepathBrowserState, FILEPATH_BROWSER_FS);

    syncFilepathPreviewToSelection(filepathBrowserState, FILEPATH_BROWSER_PARAM_IO);

    setView(VIEWS.FILEPATH_BROWSER);

    if (filepathBrowserState.items.length > 0) {
        const selected = filepathBrowserState.items[filepathBrowserState.selectedIndex];
        announceMenuItem(selected.label || "File", "");
    } else {
        announce("No files found");
    }

    return true;
}

function closeHierarchyFilepathBrowser() {
    /* Commit the choice, or put back the parameter and everything a hook
     * borrowed. */
    finishFilepathPreview(filepathBrowserState, FILEPATH_BROWSER_PARAM_IO);

    filepathBrowserState = null;
    filepathBrowserParamKey = "";
    resetDynamicParamPickerState();
    setView(VIEWS.HIERARCHY_EDITOR);
}

/* Get param metadata from chain_params */
function getParamMetadata(key) {
    let chainMeta = null;
    let hierarchyMeta = null;

    if (Array.isArray(hierEditorChainParams)) {
        chainMeta = hierEditorChainParams.find(p => p && p.key === key) || null;
    }
    if (Array.isArray(hierEditorAllParams)) {
        hierarchyMeta = hierEditorAllParams.find(p => p && typeof p === "object" && p.key === key) || null;
    }

    const merged = chainMeta && hierarchyMeta
        ? { ...hierarchyMeta, ...chainMeta }
        : (chainMeta || hierarchyMeta);

    return normalizeExpandedParamMeta(key, merged);
}

function getStepPrecision(step, fallback) {
    const num = Number(step);
    if (!Number.isFinite(num) || num <= 0) return fallback;
    const text = String(num).toLowerCase();
    const expIdx = text.indexOf("e-");
    if (expIdx >= 0) {
        const exp = parseInt(text.slice(expIdx + 2), 10);
        if (Number.isFinite(exp)) return Math.max(0, Math.min(6, exp));
        return fallback;
    }
    const dotIdx = text.indexOf(".");
    if (dotIdx < 0) return 0;
    return Math.max(0, Math.min(6, text.length - dotIdx - 1));
}

function getWavPositionSetPrecision(meta) {
    const unit = String(meta && meta.display_unit || "percent").toLowerCase();
    if (unit === "ms") return 0;

    const baseStep = Math.abs(parseMetaNumber(meta && meta.step, 0.01));
    const shiftMult = getWavPositionShiftMultiplier(meta);
    const fineStep = baseStep > 0 ? Math.abs(baseStep * shiftMult) : 0;
    let effectiveStep = fineStep > 0
        ? Math.min(baseStep || fineStep, fineStep)
        : baseStep;
    /* When the knob can zoom, step is dynamically divided by up to 2^8 (256x).
     * Account for the smallest possible step or formatParamForSet will round
     * away sub-thousandth changes and the marker won't move at high zoom. */
    if (meta && meta.enable_zoom) {
        effectiveStep = effectiveStep / 256;
    }
    const fallback = (unit === "sec" || unit === "s") ? 3 : 2;
    const precision = getStepPrecision(effectiveStep, fallback);
    return Math.max(fallback, precision);
}

/* Format a param value for setting (respects type) */
function formatParamForSet(val, meta) {
    if (meta && meta.ui_type === "wav_position") {
        if (meta.display_unit === "ms") return Math.round(val).toString();
        const precision = getWavPositionSetPrecision(meta);
        return Number(val).toFixed(precision);
    }
    return ufFormatParamForSet(val, meta);
}

function formatParamForOverlay(val, meta) {
    /* Local-only special cases that param_format.mjs intentionally doesn't know about */
    if (meta && meta.ui_type === "wav_position") {
        return formatWavPositionDisplayValue(val, meta);
    }
    if (meta && meta.type === "canvas" && meta.show_value === false) {
        return "";
    }
    if (meta && meta.type === "canvas") {
        return formatCanvasDisplayValue(val, meta);
    }
    /* picker enum with empty value -> none_label */
    if (meta && (meta.type === "enum" || meta.type === "bool") &&
        meta.picker_type && (val === "" || val === null || val === undefined)) {
        return meta.none_label || "(none)";
    }
    /* enum/bool — go through formatMetaOptionValue (handles index↔label dual format) */
    if (meta && (meta.type === "enum" || meta.type === "bool")) {
        return String(formatMetaOptionValue(meta, val));
    }
    /* If the param has a unit or display_format, hand off to the shared formatter */
    if (meta && (meta.unit || meta.display_format)) {
        return ufFormatParamValue(val, meta);
    }
    /* Legacy auto-percent fallback for un-tagged floats in 0..(1..4] range —
     * preserves visual behavior of un-migrated modules until they declare unit:"%". */
    if (meta && meta.type === "int") {
        return Math.round(val).toString();
    }
    const min = meta && typeof meta.min === "number" ? meta.min : 0;
    const max = meta && typeof meta.max === "number" ? meta.max : 1;
    if (min === 0 && max >= 1 && max <= 4) {
        return Math.round(val * 100) + "%";
    }
    return Number(val).toFixed(2);
}

function getHierarchyLevelDef() {
    if (!hierEditorHierarchy || !hierEditorLevel) return null;
    return hierEditorHierarchy.levels ? hierEditorHierarchy.levels[hierEditorLevel] : null;
}

/* A key that is already slot-namespaced addresses the SLOT, not the component,
 * so it is passed through untouched — prefixing would produce `synth:slot:x`.
 * This is what lets an injected row like Module Level ride the ordinary param
 * machinery. (Same convention as wav_position's filepath_param, which treats an
 * embedded colon as "already a full key".) */
function isSlotScopedParamKey(key) {
    return typeof key === "string" && key.startsWith("slot:");
}

function buildHierarchyParamKey(key) {
    if (isSlotScopedParamKey(key)) return key;
    const prefix = getComponentParamPrefix(hierEditorComponent);
    const levelDef = getHierarchyLevelDef();
    if (levelDef && levelDef.child_prefix && hierEditorChildIndex >= 0) {
        return `${prefix}:${levelDef.child_prefix}${hierEditorChildIndex}_${key}`;
    }
    return `${prefix}:${key}`;
}

/* Read a param that a target is allowed NOT to implement.
 *
 * `:base` and `:modulated` are OPTIONAL readbacks — only a target that actually
 * has a modulation system answers them. An unimplemented key comes back one of
 * two ways depending on what the loaded DSP's get_param returns for a key it
 * does not know:
 *
 *   negative  -> the host flags an error, shadow_get_param yields null
 *   0         -> the host reports success with a zero-length value, and
 *                shadow_get_param yields an EMPTY STRING
 *
 * Both mean "no such key", but a bare `!== null` test only catches the first,
 * so on a module whose DSP returns 0 the caller would treat "" as a real value.
 * That is never correct here: these readbacks are numeric, and "" is not a
 * value any of them can legitimately have. Normalize both to null so callers
 * have one absence to test. */
function getOptionalSlotParam(slot, key) {
    const val = getSlotParam(slot, key);
    if (val === null || val === undefined || val === "") return null;
    return val;
}

function getHierarchyDisplayRawValue(slot, fullKey) {
    const baseVal = getOptionalSlotParam(slot, `${fullKey}:base`);
    if (baseVal !== null) return baseVal;
    return getSlotParam(slot, fullKey);
}

function isHierarchyParamModulated(slot, fullKey) {
    const modulated = getOptionalSlotParam(slot, `${fullKey}:modulated`);
    if (modulated === "1") return true;
    if (modulated === "0") return false;

    /* Fallback for targets that don't implement :modulated. */
    const baseVal = getOptionalSlotParam(slot, `${fullKey}:base`);
    if (baseVal === null) return false;
    const liveVal = getSlotParam(slot, fullKey);
    return liveVal !== null && liveVal !== undefined && liveVal !== baseVal;
}

function buildHierarchyParamKeyForLevel(levelDef, key, childIndex) {
    if (isSlotScopedParamKey(key)) return key;
    const prefix = getComponentParamPrefix(hierEditorComponent);
    if (levelDef && levelDef.child_prefix && childIndex >= 0) {
        return `${prefix}:${levelDef.child_prefix}${childIndex}_${key}`;
    }
    return `${prefix}:${key}`;
}

function resetHierarchyEditState() {
    hierEditorEditKey = "";
    hierEditorEditValue = null;
}

function beginHierarchyParamEdit(key) {
    const meta = getParamMetadata(key);
    if (meta && (meta.type === "string" || meta.type === "canvas")) {
        return false;
    }

    const fullKey = buildHierarchyParamKey(key);
    const baseVal = getOptionalSlotParam(hierEditorSlot, `${fullKey}:base`);
    const liveVal = getSlotParam(hierEditorSlot, fullKey);
    if (baseVal === null && liveVal === null) return false;

    hierEditorEditKey = fullKey;
    hierEditorEditValue = String((baseVal !== null) ? baseVal : liveVal);
    return true;
}

function shouldRefreshDynamicRateMeta(key) {
    return typeof key === "string" && /_rate_mode$/.test(key);
}

/* Some params change the very SET of params a component exposes — a plugin
 * that hosts multiple effects/instruments (each with its own knob names and
 * count) re-emits ui_hierarchy + chain_params after such a param is set. The
 * preset and dynamic-item paths already re-fetch on change; a plain param
 * does not, so its edit would leave the previous set's labels/rows on screen
 * until the block is re-entered. A param opts in via `reload_level: true` in
 * its chain_params metadata; the reload mirrors changeHierPreset's. */
function maybeReloadHierarchyForParam(meta) {
    if (!meta || !meta.reload_level) return;
    let newHierarchy = null;
    if (hierEditorIsMasterFx) {
        hierEditorChainParams = getMasterFxChainParams(hierEditorMasterFxSlot);
        newHierarchy = getMasterFxHierarchy(hierEditorMasterFxSlot);
    } else {
        hierEditorChainParams = getComponentChainParams(hierEditorSlot, hierEditorComponent);
        newHierarchy = getComponentHierarchy(hierEditorSlot, hierEditorComponent);
    }
    if (newHierarchy) {
        hierEditorHierarchy = newHierarchy;
        loadHierarchyLevel();
    }
    invalidateKnobContextCache();
    invalidateKnobValueCache();
}

/* Adjust selected param value via jog */
function adjustHierSelectedParam(delta) {
    if (hierEditorSelectedIdx >= hierEditorParams.length) return;

    const param = hierEditorParams[hierEditorSelectedIdx];
    if (param && typeof param === "object" && param.isChild) return;
    const key = typeof param === "string" ? param : param.key || param;

    /* Skip special actions */
    if (key === SWAP_MODULE_ACTION) return;
    const fullKey = buildHierarchyParamKey(key);

    const usingStableEditVal = hierEditorEditMode &&
                               hierEditorEditKey === fullKey &&
                               hierEditorEditValue !== null;
    const currentVal = usingStableEditVal ? String(hierEditorEditValue) : getSlotParam(hierEditorSlot, fullKey);
    if (currentVal === null) return;

    const meta = getParamMetadata(key);

    /* Debug: log what we found */
    debugLog(`adjustHierSelectedParam: key=${key}, currentVal=${currentVal}, meta=${JSON.stringify(meta)}, chainParams=${JSON.stringify(hierEditorChainParams)}`);

    if (meta && (meta.type === "string" || meta.type === "canvas")) {
        return;
    }

    /* Handle enum type - cycle through options */
    if (meta && meta.type === "enum" && meta.options && meta.options.length > 0) {
        /* Plugin may return option string ("Sine") or numeric index ("0") */
        let currentIndex = meta.options.indexOf(currentVal);
        const pluginUsesIndex = (currentIndex < 0);
        if (pluginUsesIndex) {
            const parsed = parseInt(currentVal, 10);
            currentIndex = (!isNaN(parsed) && parsed >= 0 && parsed < meta.options.length) ? parsed : 0;
        }
        let newIndex = currentIndex + delta;
        if (newIndex < 0) newIndex = meta.options.length - 1;
        if (newIndex >= meta.options.length) newIndex = 0;
        const newVal = meta.options[newIndex];
        /* Send in the format the plugin expects */
        setSlotParam(hierEditorSlot, fullKey, pluginUsesIndex ? String(newIndex) : newVal);
        if (usingStableEditVal) {
            hierEditorEditValue = pluginUsesIndex ? String(newIndex) : newVal;
        }
        if (shouldRefreshDynamicRateMeta(key)) {
            refreshHierarchyChainParams();
        }
        refreshHierarchyVisibility();
        maybeReloadHierarchyForParam(meta);
        return;
    }

    /* Legacy single-marker zoom (no view_group): Shift+jog still adjusts zoom
     * one step per click. Multi-marker (view_group) views use the dedicated
     * zoom knob instead — Shift+jog there is plain fine-step value editing. */
    if (meta && meta.ui_type === "wav_position" && meta.enable_zoom && !meta.view_group && isShiftHeld()) {
        const cur = getWavZoomLevel(hierEditorSlot, meta, fullKey);
        setWavZoomLevel(hierEditorSlot, meta, fullKey, cur + (delta > 0 ? 1 : -1));
        needsRedraw = true;
        return;
    }

    /* Handle numeric types — jog-click semantics: one declared step per click, no accel. */
    const num = parseFloat(currentVal);
    if (isNaN(num)) return;

    const isInt = meta && meta.type === "int";
    let step = (meta && meta.step > 0) ? meta.step : (isInt ? 1 : 0.01);
    if (meta && meta.ui_type === "wav_position" && isShiftHeld()) {
        const fineStep = Math.abs(step) * getWavPositionShiftMultiplier(meta);
        if (fineStep > 0) step = fineStep;
    }
    /* wav_position with enable_zoom: when zoomed in, scale step inversely
     * so jog-click moves a proportional fraction of the visible viewport. */
    if (meta && meta.ui_type === "wav_position" && meta.enable_zoom) {
        const z = getWavZoomLevel(hierEditorSlot, meta, fullKey);
        if (z > 0) step = step / Math.pow(2, z);
    }
    const min = meta && typeof meta.min === "number" ? meta.min : 0;
    const max = meta && typeof meta.max === "number" ? meta.max : 1;
    const newVal = Math.max(min, Math.min(max, num + delta * step));
    const formatted = formatParamForSet(newVal, meta);
    setSlotParam(hierEditorSlot, fullKey, formatted);
    if (usingStableEditVal) {
        hierEditorEditValue = formatted;
    }
    refreshHierarchyVisibility();
}

/*
 * Invalidate knob context cache - call when view/slot/component/level changes
 */
function invalidateKnobContextCache() {
    cachedKnobContexts = [];
    cachedKnobContextsView = "";
    cachedKnobContextsSlot = -1;
    cachedKnobContextsComp = -1;
    cachedKnobContextsLevel = "";
    cachedKnobContextsChildIndex = -1;
    /* NOTE: do NOT invalidate knob value cache here — this gets called on
     * every knob turn via refreshHierarchyVisibility. Value cache is invalidated
     * separately on actual slot/view/level changes. */
}

/*
 * Build knob context for a single knob - internal, called by rebuildKnobContextCache
 */
function buildKnobContextForKnob(knobIndex) {
    /* Hierarchy editor context */
    if (view === VIEWS.HIERARCHY_EDITOR && knobIndex < hierEditorKnobs.length) {
        const key = hierEditorKnobs[knobIndex];
        const fullKey = buildHierarchyParamKey(key);
        const meta = getParamMetadata(key);
        const prefix = getComponentParamPrefix(hierEditorComponent);
        const pluginName = getSlotParam(hierEditorSlot, `${prefix}:name`) || "";
        const displayName = meta && meta.name ? meta.name : key.replace(/_/g, " ");
        return {
            slot: hierEditorSlot,
            key,
            fullKey,
            meta,
            pluginName,
            displayName,
            title: `S${hierEditorSlot + 1}: ${pluginName} ${displayName}`
        };
    }
    /* Multi-marker editor view: knob 8 is the dedicated zoom knob even if the
     * level didn't declare a 7th knob, and knobs 1..N map to group members
     * (overriding whatever the level put there). Return a synthetic ctx so
     * adjustKnobAndShow / processPendingHierKnob can intercept. */
    if (view === VIEWS.HIERARCHY_EDITOR) {
        const mmRole = getMultiMarkerKnobRole(knobIndex);
        if (mmRole && (mmRole.type === "zoom" || mmRole.type === "marker")) {
            return {
                slot: hierEditorSlot,
                key: null,
                fullKey: null,
                meta: null,
                pluginName: "",
                displayName: mmRole.type === "zoom" ? "Zoom" : (mmRole.member.meta.name || mmRole.member.key),
                title: mmRole.type === "zoom" ? "Zoom" : (mmRole.member.meta.name || mmRole.member.key),
                noMapping: true
            };
        }
    }

    /* Chain editor with component selected */
    if (view === VIEWS.CHAIN_EDIT && selectedChainComponent >= 0 && selectedChainComponent < CHAIN_COMPONENTS.length) {
            const comp = CHAIN_COMPONENTS[selectedChainComponent];
            if (comp && comp.key !== "settings") {
                const prefix = getComponentParamPrefix(comp.key);
                /* MIDI FX uses different param key format than synth/fx */
                const isMidiFx = comp.key === "midiFx";
                const moduleIdKey = isMidiFx ? "midi_fx1_module" : `${prefix}_module`;
                const moduleId = getSlotParam(selectedSlot, moduleIdKey) || "";
                const nameParamKey = isMidiFx ? null : `${prefix}:name`;
                const pluginName = (nameParamKey ? getSlotParam(selectedSlot, nameParamKey) : null) || moduleId || "";
                const hasModule = moduleId && moduleId.length > 0;
                debugLog(`buildKnobContext: slot=${selectedSlot}, comp=${comp.key}, prefix=${prefix}, nameParamKey=${nameParamKey}, pluginName=${pluginName}, hasModule=${hasModule}`);

            /* No module loaded in this slot */
            if (!hasModule) {
                return {
                    slot: selectedSlot,
                    key: null,
                    fullKey: null,
                    meta: null,
                    pluginName: comp.label,
                    displayName: `Knob ${knobIndex + 1}`,
                    title: `S${selectedSlot + 1} ${comp.label}`,
                    noModule: true
                };
            }

            const hierarchy = getComponentHierarchy(selectedSlot, comp.key);
            debugLog(`buildKnobContext: hierarchy=${hierarchy ? JSON.stringify(hierarchy).substring(0, 200) : 'null'}`);
            if (hierarchy && hierarchy.levels) {
                let levelDef = hierarchy.levels.root || hierarchy.levels[Object.keys(hierarchy.levels)[0]];
                debugLog(`buildKnobContext: levelDef=${levelDef ? JSON.stringify(levelDef) : 'null'}, knobIndex=${knobIndex}`);
                /* If root has no knobs but has children, use first child level for knob mapping */
                if (levelDef && (!levelDef.knobs || levelDef.knobs.length === 0) && levelDef.children) {
                    const childLevel = hierarchy.levels[levelDef.children];
                    if (childLevel && childLevel.knobs && childLevel.knobs.length > 0) {
                        levelDef = childLevel;
                    }
                }
                if (levelDef && levelDef.knobs && knobIndex < levelDef.knobs.length) {
                    const key = levelDef.knobs[knobIndex];
                    const fullKey = `${prefix}:${key}`;
                    const chainParams = getComponentChainParams(selectedSlot, comp.key);
                    debugLog(`buildKnobContext: found knob key=${key}, fullKey=${fullKey}, chainParams count=${chainParams.length}`);
                    const rawMeta = chainParams.find(p => p.key === key);
                    const meta = normalizeExpandedParamMeta(key, rawMeta);
                    const displayName = meta && meta.name ? meta.name : key.replace(/_/g, " ");
                    return {
                        slot: selectedSlot,
                        key,
                        fullKey,
                        meta,
                        pluginName,
                        displayName,
                        title: `S${selectedSlot + 1}: ${pluginName} ${displayName}`
                    };
                }
                debugLog(`buildKnobContext: no knob mapping for knobIndex=${knobIndex}, levelDef.knobs=${levelDef?.knobs ? JSON.stringify(levelDef.knobs) : 'undefined'}`);
            } else {
                debugLog(`buildKnobContext: no hierarchy or no levels`);
            }

            /* Fallback to chain_params if ui_hierarchy is missing */
            if (!hierarchy || !hierarchy.levels) {
                const chainParams = getComponentChainParams(selectedSlot, comp.key);
                if (chainParams && chainParams.length > 0 && knobIndex < chainParams.length) {
                    const param = chainParams[knobIndex];
                    const key = param.key;
                    const fullKey = `${prefix}:${key}`;
                    const displayName = param.name || key.replace(/_/g, " ");
                    return {
                        slot: selectedSlot,
                        key,
                        fullKey,
                        meta: normalizeExpandedParamMeta(key, param),
                        pluginName,
                        displayName,
                        title: `S${selectedSlot + 1}: ${pluginName} ${displayName}`
                    };
                }
            }
            /* Component selected but no knob mappings - return generic context */
            return {
                slot: selectedSlot,
                key: null,
                fullKey: null,
                meta: null,
                pluginName,
                displayName: `Knob ${knobIndex + 1}`,
                title: `S${selectedSlot + 1} ${pluginName}`,
                noMapping: true
            };
        }
    }

    /* FX-bus overview with an FX slot selected: home-screen knobs (71-78) edit
     * that slot's params for ANY bus (Master / Send A-B / Move FX), using the
     * bus's own per-component paramPrefix. Previously master-only ("for now");
     * generalized so every bus behaves like upstream's master — the param engine
     * (isMasterFx path) + getMasterFx* helpers are already bus-aware via
     * activeFxBus, so only the component list + key prefixes needed unpinning. */
    if (view === VIEWS.MASTER_FX &&
        selectedMasterFxComponent >= 0 && selectedMasterFxComponent < activeFxBus.slotCount) {
        const comp = activeFxBus.components[selectedMasterFxComponent];
        if (comp && comp.key !== "settings") {
            /* Bus-aware overlay tag (master keeps its compact "MFX"; other buses
             * show their own title) — replaces the old hardcoded master label. */
            const busTag = activeFxBus.id === "master" ? "MFX" : (activeFxBus.title || "FX");
            const chainParams = getMasterFxChainParams(selectedMasterFxComponent);
            const pluginName = shadow_get_param(0, comp.paramPrefix + "name") || "";
            const hasModule = pluginName && pluginName.length > 0;

            /* No module loaded in this slot */
            if (!hasModule) {
                return {
                    slot: 0,
                    key: null,
                    fullKey: null,
                    meta: null,
                    pluginName: comp.label,
                    displayName: `Knob ${knobIndex + 1}`,
                    title: `${busTag} ${comp.label}`,
                    noModule: true,
                    isMasterFx: true,
                    masterFxSlot: selectedMasterFxComponent
                };
            }

            /* Try ui_hierarchy first for explicit knob mappings */
            const hierarchy = getMasterFxHierarchy(selectedMasterFxComponent);
            if (hierarchy && hierarchy.levels) {
                let levelDef = hierarchy.levels.root || hierarchy.levels[Object.keys(hierarchy.levels)[0]];
                /* If root has no knobs but has children, use first child level for knob mapping */
                if (levelDef && (!levelDef.knobs || levelDef.knobs.length === 0) && levelDef.children) {
                    const childLevel = hierarchy.levels[levelDef.children];
                    if (childLevel && childLevel.knobs && childLevel.knobs.length > 0) {
                        levelDef = childLevel;
                    }
                }
                if (levelDef && levelDef.knobs && knobIndex < levelDef.knobs.length) {
                    const key = levelDef.knobs[knobIndex];
                    const fullKey = comp.paramPrefix + key;
                    const rawMeta = chainParams.find(p => p.key === key);
                    const meta = normalizeExpandedParamMeta(key, rawMeta);
                    const displayName = meta && meta.name ? meta.name : key.replace(/_/g, " ");
                    return {
                        slot: 0,  /* Master FX always uses slot 0 for param access */
                        key,
                        fullKey,
                        meta,
                        pluginName,
                        displayName,
                        title: `${busTag} ${pluginName} ${displayName}`,
                        isMasterFx: true,
                        masterFxSlot: selectedMasterFxComponent
                    };
                }
            }

            /* Fall back to chain_params: map first 8 params to knobs 1-8 */
            if (chainParams && chainParams.length > 0 && knobIndex < chainParams.length) {
                const param = chainParams[knobIndex];
                const key = param.key;
                const fullKey = `master_fx:${comp.key}:${key}`;
                const displayName = param.name || key.replace(/_/g, " ");
                return {
                    slot: 0,
                    key,
                    fullKey,
                    meta: normalizeExpandedParamMeta(key, param),
                    pluginName,
                    displayName,
                    title: `${busTag} ${pluginName} ${displayName}`,
                    isMasterFx: true,
                    masterFxSlot: selectedMasterFxComponent
                };
            }

            /* FX slot selected but no params available */
            return {
                slot: 0,
                key: null,
                fullKey: null,
                meta: null,
                pluginName,
                displayName: `Knob ${knobIndex + 1}`,
                title: `${busTag} ${pluginName}`,
                noMapping: true,
                isMasterFx: true,
                masterFxSlot: selectedMasterFxComponent
            };
        }
    }

    /* Default: no special context */
    return null;
}

/*
 * Rebuild knob context cache for all 8 knobs
 */
function rebuildKnobContextCache() {
    cachedKnobContexts = [];
    for (let i = 0; i < NUM_KNOBS; i++) {
        cachedKnobContexts.push(buildKnobContextForKnob(i));
    }
    cachedKnobContextsView = view;
    cachedKnobContextsSlot = (view === VIEWS.HIERARCHY_EDITOR) ? hierEditorSlot : selectedSlot;
    cachedKnobContextsComp = (view === VIEWS.HIERARCHY_EDITOR) ? hierEditorComponent : selectedChainComponent;
    cachedKnobContextsLevel = (view === VIEWS.HIERARCHY_EDITOR) ? hierEditorLevel : "";
    cachedKnobContextsChildIndex = (view === VIEWS.HIERARCHY_EDITOR) ? hierEditorChildIndex : -1;
}

/*
 * Unified knob context resolution - used by both touch (peek) and turn (adjust)
 * Returns context object or null if no mapping exists for this knob
 * Uses caching to avoid IPC calls on every CC message
 */
let cachedKnobContextsMasterFxComp = -1;  /* Track Master FX component for cache */
let cachedKnobContextsFxBus = "";         /* Track active FX bus id for cache —
                                           * now that every bus (not just master)
                                           * uses FX-overview knob contexts, a bus
                                           * switch with the same view/slot must
                                           * invalidate or knobs leak across buses. */

function getKnobContext(knobIndex) {
    /* Check if cache is valid */
    const currentSlot = (view === VIEWS.HIERARCHY_EDITOR) ? hierEditorSlot : selectedSlot;
    const currentComp = (view === VIEWS.HIERARCHY_EDITOR) ? hierEditorComponent : selectedChainComponent;
    const currentLevel = (view === VIEWS.HIERARCHY_EDITOR) ? hierEditorLevel : "";
    const currentChildIndex = (view === VIEWS.HIERARCHY_EDITOR) ? hierEditorChildIndex : -1;
    const currentMasterFxComp = (view === VIEWS.MASTER_FX) ? selectedMasterFxComponent : -1;
    const currentFxBus = activeFxBus ? activeFxBus.id : "";

    const cacheValid = (
        cachedKnobContexts.length === NUM_KNOBS &&
        cachedKnobContextsView === view &&
        cachedKnobContextsSlot === currentSlot &&
        cachedKnobContextsComp === currentComp &&
        cachedKnobContextsLevel === currentLevel &&
        cachedKnobContextsChildIndex === currentChildIndex &&
        cachedKnobContextsMasterFxComp === currentMasterFxComp &&
        cachedKnobContextsFxBus === currentFxBus
    );

    if (!cacheValid) {
        rebuildKnobContextCache();
        cachedKnobContextsMasterFxComp = currentMasterFxComp;
        cachedKnobContextsFxBus = currentFxBus;
    }

    return cachedKnobContexts[knobIndex] || null;
}

/*
 * Show overlay for a knob - shared by touch and turn
 * If value is provided, shows that value; otherwise reads current value
 */
function showKnobOverlay(knobIndex, value) {
    const ctx = getKnobContext(knobIndex);

    if (ctx) {
        if (ctx.noModule) {
            /* Show "No Module Selected" when no module is loaded in slot */
            showOverlay(ctx.title, "No Module Selected");
        } else if (ctx.noMapping) {
            /* Show "not mapped" for unmapped knob */
            showOverlay(`Knob ${knobIndex + 1}`, "not mapped");
        } else if (ctx.fullKey) {
            /* Mapped knob - show value */
            const title = isHierarchyParamModulated(ctx.slot, ctx.fullKey) ? `${ctx.title}~` : ctx.title;
            let displayVal;
            const isEnum = ctx.meta && (ctx.meta.type === "enum" || ctx.meta.type === "bool");
            if (value !== undefined) {
                /* For enums, show string directly; for numbers, format */
                if (isEnum) {
                    displayVal = String(formatMetaOptionValue(ctx.meta, value));
                } else if (ctx.meta && ctx.meta.type === "canvas") {
                    displayVal = formatCanvasDisplayValue(value, ctx.meta);
                } else if (ctx.meta && ctx.meta.type === "string") {
                    displayVal = String(value || "");
                } else {
                    displayVal = formatParamForOverlay(value, ctx.meta);
                }
            } else {
                const currentVal = getHierarchyDisplayRawValue(ctx.slot, ctx.fullKey);
                /* For enums, show string directly; for numbers, parse and format */
                if (isEnum) {
                    if (isTriggerEnumMeta(ctx.meta)) {
                        displayVal = getTriggerEnumOverlayValue(knobIndex);
                    } else {
                        displayVal = (currentVal !== null && currentVal !== undefined && currentVal !== "")
                            ? formatMetaOptionValue(ctx.meta, currentVal)
                            : "-";
                    }
                } else if (ctx.meta && ctx.meta.type === "canvas") {
                    displayVal = formatCanvasDisplayValue(currentVal || "", ctx.meta);
                } else if (ctx.meta && ctx.meta.type === "string") {
                    displayVal = String(currentVal || "");
                } else {
                    const num = parseFloat(currentVal);
                    displayVal = !isNaN(num) ? formatParamForOverlay(num, ctx.meta) : (currentVal || "-");
                }
            }
            showOverlay(title, displayVal);
        }
        needsRedraw = true;
        return true;
    }
    return false;
}

/*
 * Adjust knob value and show overlay - used by turn handler
 * THROTTLED: Just accumulates delta, actual work done once per tick
 * Returns true if handled, false to fall through to default
 */
function adjustKnobAndShow(knobIndex, delta) {
    debugLog(`adjustKnobAndShow: knobIndex=${knobIndex}, delta=${delta}, view=${view}, selectedChainComponent=${selectedChainComponent}`);
    const ctx = getKnobContext(knobIndex);
    debugLog(`adjustKnobAndShow: ctx=${ctx ? 'present' : 'null'}, noModule=${ctx?.noModule}, noMapping=${ctx?.noMapping}, fullKey=${ctx?.fullKey}`);

    if (ctx) {
        if (ctx.noModule) {
            /* No module loaded - show "No Module Selected" */
            debugLog(`adjustKnobAndShow: noModule, showing overlay`);
            showOverlay(ctx.title, "No Module Selected");
            needsRedraw = true;
            return true;
        }
        if (ctx.noMapping || !ctx.fullKey) {
            /* Multi-marker view overrides the level's knob row — knob 8 is
             * the zoom override and knobs 1..N are group markers, both of
             * which need to accumulate delta even when the level didn't
             * declare them. */
            const mmRole = getMultiMarkerKnobRole(knobIndex);
            const overrideAccepts = mmRole && (mmRole.type === "zoom" || mmRole.type === "marker");
            if (!overrideAccepts) {
                debugLog(`adjustKnobAndShow: noMapping or no fullKey, showing not mapped`);
                showOverlay(`Knob ${knobIndex + 1}`, "not mapped");
                needsRedraw = true;
                return true;
            }
        }

        /* Accumulate delta for throttled processing */
        debugLog(`adjustKnobAndShow: accumulating delta, fullKey=${ctx.fullKey}`);
        if (pendingHierKnobIndex !== knobIndex) {
            /* Different knob - reset accumulator */
            pendingHierKnobIndex = knobIndex;
            pendingHierKnobDelta = delta;
        } else {
            /* Same knob - accumulate delta */
            pendingHierKnobDelta += delta;
        }
        needsRedraw = true;
        return true;
    }
    return false;
}

/*
 * Get cached knob value, or read from plugin if not yet cached.
 * Auto-invalidates if the knob's fullKey has changed (navigation, slot switch, etc).
 * For floats/ints, caches parsed number. For enums, caches string.
 */
function getKnobCachedValue(knobIndex, ctx) {
    if (!ctx || !ctx.fullKey) return null;

    /* Auto-invalidate if key changed (slot switch, navigation, etc) */
    if (knobValueCacheKey[knobIndex] !== ctx.fullKey) {
        knobValueCache[knobIndex] = null;
        knobValueCacheKey[knobIndex] = ctx.fullKey;
    }

    /* Return cached value if available */
    if (knobValueCache[knobIndex] !== null) {
        return knobValueCache[knobIndex];
    }

    /* First access: do a blocking read (one-time cost) */
    const baseVal = getOptionalSlotParam(ctx.slot, `${ctx.fullKey}:base`);
    const raw = (baseVal !== null) ? baseVal : getSlotParam(ctx.slot, ctx.fullKey);
    if (raw === null) return null;

    /* Cache as string for enums, number for float/int */
    const isEnum = ctx.meta && (ctx.meta.type === "enum" || ctx.meta.type === "bool");
    if (isEnum) {
        knobValueCache[knobIndex] = raw;
    } else {
        const num = parseFloat(raw);
        knobValueCache[knobIndex] = isNaN(num) ? null : num;
    }
    return knobValueCache[knobIndex];
}

/* Invalidate the knob value cache */
function invalidateKnobValueCache() {
    knobValueCache.fill(null);
    knobValueCacheKey.fill("");
    clearHierKnobStates();
}

/*
 * Process pending hierarchy knob adjustment - called once per tick.
 * Uses local value cache to avoid blocking IPC reads during active turning.
 * Only setSlotParam (write) is done per tick — zero reads during active turning.
 */
function processPendingHierKnob() {
    if (pendingHierKnobIndex < 0 || pendingHierKnobDelta === 0) {
        /* No pending adjustment, but still show overlay if knob active.
         * Use cached value — no IPC reads during active knob holding. */
        if (pendingHierKnobIndex >= 0) {
            const ctx = getKnobContext(pendingHierKnobIndex);
            if (ctx && ctx.fullKey) {
                const cached = getKnobCachedValue(pendingHierKnobIndex, ctx);
                if (cached !== null) {
                    if (ctx.meta && (ctx.meta.type === "enum" || ctx.meta.type === "bool")) {
                        if (isTriggerEnumMeta(ctx.meta)) {
                            showOverlay(ctx.title, getTriggerEnumOverlayValue(pendingHierKnobIndex));
                        } else {
                            showOverlay(ctx.title, formatMetaOptionValue(ctx.meta, cached));
                        }
                    } else if (ctx.meta && ctx.meta.type === "canvas") {
                        showOverlay(ctx.title, formatCanvasDisplayValue(String(cached), ctx.meta));
                    } else if (ctx.meta && ctx.meta.type === "string") {
                        showOverlay(ctx.title, String(cached || ""));
                    } else {
                        showOverlay(ctx.title, formatParamForOverlay(cached, ctx.meta));
                    }
                    needsRedraw = true;
                }
            }
        }
        return;
    }

    const knobIndex = pendingHierKnobIndex;
    const delta = pendingHierKnobDelta;
    pendingHierKnobDelta = 0;  /* Clear accumulated delta */

    /* Multi-marker view overrides the level's knob row entirely. Compute the
     * knob's role first so non-group knob mappings (loop_mode, xfade, etc.)
     * don't leak into the editor. */
    const mmRole = getMultiMarkerKnobRole(knobIndex);
    if (mmRole) {
        if (mmRole.type === "zoom") {
            const anchor = mmRole.anchor;
            const groupKey = anchor.meta.view_group
                ? `group:${hierEditorSlot}::${anchor.meta.view_group}`
                : `single:${anchor.fullKey}`;
            const cur = getWavZoomLevel(hierEditorSlot, anchor.meta, anchor.fullKey);
            /* Float zoom with step 0.5 → half-octave per click; knob_engine
             * accel divides further so slow turns feel smooth, fast turns snap. */
            const cfg = { type: "float", min: 0, max: 8, step: 0.5 };
            const st = getWavZoomKnobState(groupKey, cur);
            const newZoom = knobTick(st, cfg, delta, Date.now());
            setWavZoomLevel(hierEditorSlot, anchor.meta, anchor.fullKey, newZoom);
            needsRedraw = true;
            const factor = Math.pow(2, newZoom);
            const label = newZoom > 0.01 ? `${factor.toFixed(factor < 10 ? 1 : 0)}x` : "1x (off)";
            showOverlay("Zoom", label);
            return;
        }
        if (mmRole.type === "marker") {
            const m = mmRole.member;
            const slot = hierEditorSlot;
            /* Read current via the same path other handlers use. */
            const currentMarkerVal = getSlotParam(slot, m.fullKey);
            if (currentMarkerVal === null) return;
            const num = parseFloat(currentMarkerVal);
            if (isNaN(num)) return;
            const knobCfg = knobConfigFromMeta(m.meta);
            const z = getWavZoomLevel(slot, m.meta, m.fullKey);
            if (z > 0) knobCfg.step = knobCfg.step / Math.pow(2, z);
            const st = getPhysKnobState(m.fullKey, num);
            const newVal = knobTick(st, knobCfg, delta, Date.now());
            const formatted = formatParamForSet(newVal, m.meta);
            setSlotParam(slot, m.fullKey, formatted);
            if (hierEditorEditMode && hierEditorEditKey === m.fullKey) {
                hierEditorEditValue = formatted;
            }
            knobValueCache[knobIndex] = newVal;
            showOverlay(m.meta.name || m.key, formatParamForOverlay(newVal, m.meta));
            needsRedraw = true;
            return;
        }
        /* unmapped — swallow the turn silently */
        return;
    }

    const ctx = getKnobContext(knobIndex);
    if (!ctx || ctx.noMapping || !ctx.fullKey) return;

    /* Single-marker wav_position editor view: silence enum knob turns so the
     * user can't toggle e.g. loop_mode by accident from the editor. Only
     * applies when the active wav_position has opted into the new editor
     * (enable_zoom or view_group); legacy modules like MrDrums still let
     * the user turn enum knobs while editing pad_start. */
    if (hierEditorEditMode && ctx.meta && ctx.meta.type === "enum") {
        const sel = getSelectedHierarchyEditableKey();
        const selMeta = sel ? getParamMetadata(sel) : null;
        if (selMeta && selMeta.ui_type === "wav_position" &&
            (selMeta.enable_zoom || selMeta.view_group)) {
            return;
        }
    }

    /*
     * A TRIGGER fires on a detent, in either direction, ONCE PER GESTURE --
     * see TRIGGER_KNOB_GESTURE_GAP_MS.
     *
     * Before this, a write-only param was an ordinary enum here and the turn
     * WALKED THROUGH its fire value: magneto's `clear`, euclidrum's
     * `rnd_preset`, run from a nudge with no confirmation. The fork's older
     * isTriggerEnumMeta guard did not catch them -- it matches only the
     * ["idle","trigger"] naming convention, and these declare their options
     * as words and say what they are with `access`.
     *
     * The gesture LATCH is what makes firing-on-turn safe, and it is a
     * KNOB-only concern: a click is one gesture per press and may repeat as
     * fast as a finger can manage, while one flick of an encoder is a dozen
     * detents and a trigger is by definition something that DOES a thing.
     * Same constant and same either-direction rule as the knob grid
     * (page_controller.mjs), because the same physical knob on the same
     * parameter must not behave differently depending on which param view is
     * on screen.
     *
     * BEFORE the value read below, which is the point: a guard that runs
     * after the read is a guard the stepper has already got past.
     */
    if (isTriggerParam(ctx.meta)) {
        const t = Date.now();
        const last = triggerKnobLastMs[knobIndex] || 0;
        const sameKey = triggerKnobLastKey[knobIndex] === ctx.fullKey;
        /* The stamp is the last DETENT, not the last fire — every detent
         * extends the gesture, so the clock only runs while the knob is still.
         * Written before the early return for exactly that reason. */
        const startsGesture = !sameKey || (t - last) >= TRIGGER_KNOB_GESTURE_GAP_MS;
        triggerKnobLastMs[knobIndex] = t;
        triggerKnobLastKey[knobIndex] = ctx.fullKey;
        if (!startsGesture) return;
        const fire = triggerFireValue(ctx.meta, getKnobCachedValue(knobIndex, ctx));
        if (fire !== null) {
            setSlotParam(ctx.slot, ctx.fullKey, fire);
            /* Re-seed the cache from the device: a trigger is the one
             * parameter whose value moves for a reason other than the knob,
             * so a stale cache makes the next turn disagree about the
             * reading. */
            const after = getSlotParam(ctx.slot, ctx.fullKey);
            knobValueCache[knobIndex] = after;
            showOverlay(ctx.title, after || "");
            needsRedraw = true;
        }
        return;
    }

    /*
     * A readout has nothing to set, so a turn shows the reading and writes
     * nothing. Before this it was writable, and a picker on it discarded the
     * choice in silence -- the keydetect case.
     *
     * Show the VALUE, not a sentence about the parameter. Upstream shipped
     * "Read only" here and had it reported straight back: "we show READ ONLY
     * in the header, that doesnt make sense, it just is a static value". A
     * readout exists to be READ.
     */
    if (isReadoutParam(ctx.meta)) {
        const cached = getKnobCachedValue(knobIndex, ctx);
        showOverlay(ctx.title,
                    cached === null ? "" : formatParamForOverlay(cached, ctx.meta));
        needsRedraw = true;
        return;
    }

    /* Get current value from cache (one-time IPC read, then local) */
    const currentVal = getKnobCachedValue(knobIndex, ctx);
    if (currentVal === null) return;

    /* Handle enum type - cycle through options (clamp at ends, don't wrap) */
    if (ctx.meta && ctx.meta.type === "enum" && ctx.meta.options && ctx.meta.options.length > 0) {
        if (isTriggerEnumMeta(ctx.meta)) {
            const shouldFire = updateTriggerEnumAccum(knobIndex, delta);
            if (shouldFire) {
                setSlotParam(ctx.slot, ctx.fullKey, "trigger");
                showOverlay(ctx.title, "Triggered");
            } else {
                showOverlay(ctx.title, getTriggerEnumOverlayValue(knobIndex));
            }
            return;
        }

        /* Find current index — plugin may return the option string ("Sine")
         * or the numeric index ("0"). Handle both. */
        let currentIndex = ctx.meta.options.indexOf(currentVal);
        if (currentIndex < 0) {
            /* Not a string match — try as numeric index */
            const parsed = parseInt(currentVal, 10);
            if (!isNaN(parsed) && parsed >= 0 && parsed < ctx.meta.options.length) {
                currentIndex = parsed;
            } else {
                currentIndex = 0;
            }
        }
        /* Run through knob_engine so the divisor curve applies — many ticks
         * required per option change, with the same staleness reset semantics. */
        const enumCfg = knobConfigFromMeta(ctx.meta);
        const st = getPhysKnobState(ctx.fullKey, currentIndex);
        const newIndex = knobTick(st, enumCfg, delta, Date.now());
        if (newIndex === currentIndex) {
            /* No option crossed yet — only update the overlay so the user sees
             * something happening, but DON'T setSlotParam (no value change). */
            showOverlay(ctx.title, formatMetaOptionValue(ctx.meta, ctx.meta.options[currentIndex]));
            return;
        }
        const newVal = ctx.meta.options[newIndex];
        /* Cache the value in the same format the plugin returned (string or index) */
        const pluginUsesIndex = (ctx.meta.options.indexOf(currentVal) < 0);
        knobValueCache[knobIndex] = pluginUsesIndex ? String(newIndex) : newVal;
        /* Send in the format the plugin expects */
        setSlotParam(ctx.slot, ctx.fullKey, pluginUsesIndex ? String(newIndex) : newVal);
        if (shouldRefreshDynamicRateMeta(ctx.key)) {
            refreshHierarchyChainParams();
        }
        refreshHierarchyVisibility();
        maybeReloadHierarchyForParam(ctx.meta);
        showOverlay(ctx.title, formatMetaOptionValue(ctx.meta, newVal));
        return;
    }

    if (ctx.meta && ctx.meta.type === "canvas") {
        showOverlay(ctx.title, formatCanvasDisplayValue(String(currentVal), ctx.meta));
        return;
    }

    if (ctx.meta && ctx.meta.type === "string") {
        showOverlay(ctx.title, String(currentVal || ""));
        return;
    }

    const num = (typeof currentVal === "number") ? currentVal : parseFloat(currentVal);
    if (isNaN(num)) return;

    /* Build knob config from meta. */
    const knobCfg = knobConfigFromMeta(ctx.meta);
    /* Shift fine-step override for wav_position. */
    if (ctx.meta && ctx.meta.ui_type === "wav_position" && isShiftHeld()) {
        const fineStep = Math.abs(knobCfg.step) * getWavPositionShiftMultiplier(ctx.meta);
        if (fineStep > 0) knobCfg.step = fineStep;
    }
    /* wav_position with enable_zoom: scale step by 1/2^zoom so knob movement
     * stays proportional to the visible viewport. */
    if (ctx.meta && ctx.meta.ui_type === "wav_position" && ctx.meta.enable_zoom) {
        const z = getWavZoomLevel(ctx.slot, ctx.meta, ctx.fullKey);
        if (z > 0) knobCfg.step = knobCfg.step / Math.pow(2, z);
    }
    const st = getPhysKnobState(ctx.fullKey, num);
    const newVal = knobTick(st, knobCfg, delta, Date.now());

    /* Update local cache — no IPC read needed on next turn */
    knobValueCache[knobIndex] = newVal;

    /* Set the new value (fire-and-forget write, no blocking read) */
    const formattedKnobVal = formatParamForSet(newVal, ctx.meta);
    setSlotParam(ctx.slot, ctx.fullKey, formattedKnobVal);

    /* If a wav_position fullscreen editor is showing this param, keep its
     * stable edit value in sync — otherwise the renderer reads stale state
     * and the marker doesn't move when turning the knob. */
    if (hierEditorEditMode && hierEditorEditKey === ctx.fullKey) {
        hierEditorEditValue = formattedKnobVal;
    }

    /* Skip refreshHierarchyVisibility for float/int turns — it does IPC
     * (evaluateVisibilityCondition) and invalidates the context cache
     * (triggering 16+ IPC reads to rebuild). Only enum changes can affect
     * visibility; float/int knob turns never change which params are shown. */

    /* Show overlay directly — avoid showKnobOverlay which calls
     * isHierarchyParamModulated (1-3 blocking IPC reads). */
    const displayVal = formatParamForOverlay(newVal, ctx.meta);
    showOverlay(ctx.title, displayVal);
    needsRedraw = true;
}

/* Format a value for display in hierarchy editor */
function formatHierDisplayValue(key, val) {
    const meta = getParamMetadata(key);

    /* For enums, always return the raw string value */
    if (meta && meta.type === "enum") {
        if (meta.picker_type && (val === "" || val === null || val === undefined)) {
            return meta.none_label || "(none)";
        }
        return formatMetaOptionValue(meta, val);
    }

    if (meta && meta.type === "filepath") {
        if (!val) return "";
        const slashIdx = val.lastIndexOf('/');
        return slashIdx >= 0 ? val.slice(slashIdx + 1) : val;
    }

    if (meta && meta.ui_type === "wav_position") {
        return formatWavPositionDisplayValue(val, meta);
    }

    if (meta && meta.type === "canvas" && meta.show_value === false) {
        return "";
    }
    if (meta && meta.type === "canvas") {
        return formatCanvasDisplayValue(val, meta);
    }

    if (meta && meta.type === "string") {
        return String(val || "");
    }

    const num = parseFloat(val);
    if (isNaN(num)) return val;

    /* Unit or display_format → unified formatter (handles "440.00 Hz", "5.0 ms", etc.) */
    if (meta && (meta.unit || meta.display_format)) {
        return ufFormatParamValue(num, meta);
    }

    /* Show as percentage for 0-1 float values */
    if (meta && meta.type === "float") {
        const min = typeof meta.min === "number" ? meta.min : 0;
        const max = typeof meta.max === "number" ? meta.max : 1;
        if (min === 0 && max === 1) {
            return Math.round(num * 100) + "%";
        }
    }
    /* For int or other types, show raw value */
    if (meta && meta.type === "int") {
        return Math.round(num).toString();
    }
    return num.toFixed(2);
}

function getSelectedHierarchyEditableKey() {
    if (!Array.isArray(hierEditorParams) || hierEditorParams.length === 0) return "";
    const selected = hierEditorParams[hierEditorSelectedIdx];
    if (!selected) return "";
    if (typeof selected === "string") return selected;
    if (typeof selected === "object" && selected.key) return selected.key;
    return "";
}

function getCachedWavDurationSec(filePath) {
    if (!filePath) return 0;
    if (Object.prototype.hasOwnProperty.call(wavDurationCache, filePath)) {
        return wavDurationCache[filePath];
    }
    const seconds = getWavDurationSec(filePath);
    wavDurationCache[filePath] = seconds;
    return seconds;
}

function normalizeWavPathString(path) {
    if (!path) return "";
    let value = String(path).trim();
    if (value.startsWith("file://")) value = value.slice("file://".length);
    if ((value.startsWith("\"") && value.endsWith("\"")) || (value.startsWith("'") && value.endsWith("'"))) {
        value = value.slice(1, -1).trim();
    }
    return value;
}

function wavPositionPathExists(path) {
    if (!path || typeof path !== "string") return false;
    try {
        const st = os.stat(path);
        return !!(st && st[1] === 0);
    } catch (e) {
        return false;
    }
}

function joinWavPath(base, leaf) {
    if (!base) return leaf || "";
    if (!leaf) return base;
    const b = String(base).replace(/\/+$/, "");
    const l = String(leaf).replace(/^\/+/, "");
    return `${b}/${l}`;
}

function getWavPositionSourcePath(meta) {
    const filepathParam = String(meta && meta.filepath_param || "").trim();
    if (!filepathParam) return "";

    const linkedKey = filepathParam.includes(":") ? filepathParam : buildHierarchyParamKey(filepathParam);
    const rawPath = normalizeWavPathString(getSlotParam(hierEditorSlot, linkedKey) || "");
    if (!rawPath) return "";
    if (rawPath.startsWith("/") && wavPositionPathExists(rawPath)) return rawPath;
    if (wavPositionPathExists(rawPath)) return rawPath;

    const lookupKey = filepathParam.includes(":")
        ? String(filepathParam.split(":").pop() || "").trim()
        : filepathParam;
    const sourceMeta = lookupKey ? (getParamMetadata(lookupKey) || {}) : {};
    const candidates = [];
    if (sourceMeta.start_path) candidates.push(joinWavPath(sourceMeta.start_path, rawPath));
    if (sourceMeta.root) candidates.push(joinWavPath(sourceMeta.root, rawPath));

    for (const candidate of candidates) {
        if (wavPositionPathExists(candidate)) return candidate;
    }
    return rawPath;
}

function getWavPositionSourcePathForLevel(meta, levelDef, childIndex) {
    const filepathParam = String(meta && meta.filepath_param || "").trim();
    if (!filepathParam) return "";

    const linkedKey = filepathParam.includes(":")
        ? filepathParam
        : buildHierarchyParamKeyForLevel(levelDef, filepathParam, childIndex);
    const rawPath = normalizeWavPathString(getSlotParam(hierEditorSlot, linkedKey) || "");
    if (!rawPath) return "";
    if (rawPath.startsWith("/") && wavPositionPathExists(rawPath)) return rawPath;
    if (wavPositionPathExists(rawPath)) return rawPath;

    const lookupKey = filepathParam.includes(":")
        ? String(filepathParam.split(":").pop() || "").trim()
        : filepathParam;
    const sourceMeta = lookupKey ? (getParamMetadata(lookupKey) || {}) : {};
    const candidates = [];
    if (sourceMeta.start_path) candidates.push(joinWavPath(sourceMeta.start_path, rawPath));
    if (sourceMeta.root) candidates.push(joinWavPath(sourceMeta.root, rawPath));

    for (const candidate of candidates) {
        if (wavPositionPathExists(candidate)) return candidate;
    }
    return rawPath;
}

function normalizeWavPositionRatio(rawValue, meta, durationSec) {
    const num = Number(rawValue);
    if (!Number.isFinite(num)) return 0;

    const unit = String(meta && meta.display_unit || "percent").toLowerCase();
    if (unit === "sec" || unit === "s") {
        if (!durationSec || durationSec <= 0) return 0;
        return Math.max(0, Math.min(1, num / durationSec));
    }
    if (unit === "ms") {
        if (!durationSec || durationSec <= 0) return 0;
        return Math.max(0, Math.min(1, (num / 1000) / durationSec));
    }

    const min = parseMetaNumber(meta && meta.min, 0);
    const max = parseMetaNumber(meta && meta.max, 1);
    const span = max - min;
    if (span <= 0) return 0;
    return Math.max(0, Math.min(1, (num - min) / span));
}

function getWavPositionDisplayText(rawValue, meta, durationSec) {
    const num = Number(rawValue);
    if (!Number.isFinite(num)) return String(rawValue || "");

    const unit = String(meta && meta.display_unit || "percent").toLowerCase();
    if (unit === "ms") return `${Math.round(num)} ms`;
    if (unit === "sec" || unit === "s") return `${num.toFixed(3)} s`;

    const ratio = normalizeWavPositionRatio(num, meta, durationSec);
    return `${(ratio * 100).toFixed(2)}%`;
}

function getWavPositionShiftMultiplier(meta) {
    const raw = parseMetaNumber(meta && meta.shift_increment_multiplier, 0.1);
    return (Number.isFinite(raw) && raw > 0) ? raw : 0.1;
}

function isEmptyParamValue(rawValue) {
    return rawValue === null || rawValue === undefined || String(rawValue).trim() === "";
}

function getWavPositionMode(meta) {
    return String(meta && meta.wav_mode || "position").toLowerCase();
}

function getWavPositionEndDefaultValue(meta, durationSec) {
    const unit = String(meta && meta.display_unit || "percent").toLowerCase();
    if ((unit === "sec" || unit === "s") && durationSec > 0) {
        return Number(durationSec).toFixed(3);
    }
    if (unit === "ms" && durationSec > 0) {
        return String(Math.round(durationSec * 1000));
    }

    if (unit === "sec" || unit === "s") {
        const fallback = parseMetaNumber(meta && meta.max, 1);
        return Number(fallback).toFixed(3);
    }
    if (unit === "ms") {
        const fallback = parseMetaNumber(meta && meta.max, 1);
        return String(Math.round(fallback));
    }

    const min = parseMetaNumber(meta && meta.min, 0);
    const max = parseMetaNumber(meta && meta.max, 1);
    return String(Math.max(min, max));
}

function wavPositionGetBaseName(path) {
    if (!path) return "";
    const idx = path.lastIndexOf("/");
    return idx >= 0 ? path.slice(idx + 1) : path;
}

function wavContentToBytes(content) {
    if (!content) return null;
    try {
        if (content instanceof ArrayBuffer) {
            return new Uint8Array(content);
        }
        if (typeof ArrayBuffer !== "undefined" &&
            typeof ArrayBuffer.isView === "function" &&
            ArrayBuffer.isView(content)) {
            return new Uint8Array(content.buffer, content.byteOffset || 0, content.byteLength || 0);
        }
    } catch (e) {
        /* Fall through to string handling. */
    }

    if (typeof content === "string") {
        const bytes = new Uint8Array(content.length);
        for (let i = 0; i < content.length; i++) {
            bytes[i] = content.charCodeAt(i) & 0xff;
        }
        return bytes;
    }
    return null;
}

/*
 * The editor holds the WHOLE file, so it sweeps the data once here rather than
 * streaming it like the sample cell does. Which bytes those are, and how a
 * sample is encoded, is the shared question -- wav_format.mjs answers it for
 * both, which is what keeps the cell and the editor reading the same files.
 */
function parseWavPositionPeaks(content, width) {
    const bytes = wavContentToBytes(content);
    if (!bytes || bytes.length < 44) return { error: "file too small", points: [] };

    const located = locateAudioData(bytes);
    if (located.error) return { error: located.error, points: [] };

    const read = sampleReader(located.kind);
    if (!read) return { error: "unsupported format", points: [] };
    const sampleBytes = sampleBytesFor(located.kind);
    const effectiveBlockAlign = located.blockAlign > 0 ? located.blockAlign : Math.max(1, located.channels * sampleBytes);
    const dataOffset = located.dataOffset;
    /* Declared length, clamped to what the file actually carries: a truncated
     * take must draw the part that is there, not stop at the header. */
    const dataSize = Math.min(located.dataSize, Math.max(0, bytes.length - dataOffset));
    if (dataSize <= 0) return { error: "missing wav chunks", points: [] };
    const frameCount = Math.max(1, Math.floor(dataSize / effectiveBlockAlign));
    const points = new Array(width).fill(0);
    const dataEnd = dataOffset + dataSize;

    for (let x = 0; x < width; x++) {
        const start = Math.floor((x * frameCount) / width);
        const end = Math.max(start + 1, Math.floor(((x + 1) * frameCount) / width));
        const span = end - start;
        const stride = Math.max(1, Math.floor(span / 32));
        let maxAbs = 0;

        for (let frame = start; frame < end; frame += stride) {
            const base = dataOffset + frame * effectiveBlockAlign;
            if (base + sampleBytes > dataEnd) break;
            const abs = Math.abs(read(bytes, base));
            if (abs > maxAbs) maxAbs = abs;
        }

        points[x] = Math.max(0, Math.min(1, maxAbs));
    }

    return { error: "", points };
}

function getWavPositionWaveformPreview(path, width) {
    if (!path) {
        wavPositionWaveformCache = { signature: "", path: "", points: [], error: "select a wav file" };
        return wavPositionWaveformCache;
    }

    let signature = `${path}:${width}`;
    try {
        const st = os.stat(path);
        if (st && st[1] === 0 && st[0]) {
            const size = st[0].size || 0;
            const mtime = st[0].mtime || 0;
            signature = `${path}:${size}:${mtime}:${width}`;
        }
    } catch (e) {
        wavPositionWaveformCache = { signature: "", path, points: [], error: "file not found" };
        return wavPositionWaveformCache;
    }

    if (wavPositionWaveformCache.signature === signature) {
        return wavPositionWaveformCache;
    }

    let content = null;
    const readBinaryWithStdOpen = function(filePath) {
        let file = null;
        try {
            const st = os.stat(filePath);
            if (!st || st[1] !== 0 || !st[0]) return null;
            const size = Number(st[0].size || 0);
            if (!(size > 0)) return null;

            file = std.open(filePath, "rb");
            if (!file) return null;

            const buf = new ArrayBuffer(size);
            let total = 0;
            while (total < size) {
                const n = file.read(buf, total, size - total);
                if (!(n > 0)) break;
                total += n;
            }
            file.close();
            file = null;

            if (total <= 0) return null;
            const full = new Uint8Array(buf);
            if (total === size) return full;
            const out = new Uint8Array(total);
            out.set(full.subarray(0, total));
            return out;
        } catch (e) {
            if (file) {
                try { file.close(); } catch (closeErr) {}
            }
            return null;
        }
    };

    try {
        content = readBinaryWithStdOpen(path);
        if (!content) {
            content = std.loadFile(path, "binary");
            if (!content) {
                content = std.loadFile(path);
            }
        }
    } catch (e) {
        content = null;
    }

    if (!content) {
        wavPositionWaveformCache = { signature, path, points: [], error: "unable to read file" };
        return wavPositionWaveformCache;
    }

    const parsed = parseWavPositionPeaks(content, width);
    if (parsed.error) {
        const sig = `${path}|${parsed.error}`;
        if (wavPositionWaveformErrorSignature !== sig) {
            wavPositionWaveformErrorSignature = sig;
            debugLog(`wav_position parse error: ${parsed.error} path=${path}`);
        }
    } else {
        wavPositionWaveformErrorSignature = "";
    }

    wavPositionWaveformCache = {
        signature,
        path,
        points: parsed.points || [],
        error: parsed.error || ""
    };
    return wavPositionWaveformCache;
}

function sampleWavPointAt(points, idxF) {
    if (!Array.isArray(points) || points.length === 0) return 0;
    const len = points.length;
    const clamped = Math.max(0, Math.min(len - 1, idxF));
    const i0 = Math.floor(clamped);
    const i1 = Math.min(len - 1, i0 + 1);
    const frac = clamped - i0;
    const a = points[i0] || 0;
    const b = points[i1] || a;
    return (a * (1 - frac)) + (b * frac);
}

function sampleWavPointRange(points, startNorm, endNorm) {
    if (!Array.isArray(points) || points.length === 0) return 0;
    const len = points.length;
    const start = Math.max(0, Math.min(1, startNorm));
    const end = Math.max(start, Math.min(1, endNorm));
    const startF = start * (len - 1);
    const endF = end * (len - 1);
    const span = Math.max(0, endF - startF);

    if (span < 0.5) {
        return sampleWavPointAt(points, (startF + endF) * 0.5);
    }

    const steps = Math.min(32, Math.max(8, Math.ceil(span)));
    let maxAmp = 0;
    for (let i = 0; i <= steps; i++) {
        const t = i / steps;
        const amp = sampleWavPointAt(points, startF + span * t);
        if (amp > maxAmp) maxAmp = amp;
    }
    return Math.max(0, Math.min(1, maxAmp));
}

function getWavPositionPreviewData(fullKey, meta) {
    let value = (hierEditorEditMode && hierEditorEditKey === fullKey && hierEditorEditValue !== null)
        ? String(hierEditorEditValue)
        : (getSlotParam(hierEditorSlot, fullKey) || "");
    const mode = getWavPositionMode(meta);
    const wavPath = getWavPositionSourcePath(meta);
    let durationSec = 0;
    if (wavPath && wavPositionPathExists(wavPath)) {
        durationSec = getCachedWavDurationSec(wavPath);
    }

    if (!wavPath) {
        return {
            ok: false,
            ratio: normalizeWavPositionRatio(value, meta, 0),
            reason: "No file",
            value
        };
    }

    if (!wavPositionPathExists(wavPath)) {
        return {
            ok: false,
            ratio: normalizeWavPositionRatio(value, meta, 0),
            reason: "File missing",
            path: wavPath,
            value
        };
    }

    return {
        ok: true,
        ratio: normalizeWavPositionRatio(value, meta, durationSec),
        durationSec,
        path: wavPath,
        mode,
        value
    };
}

function applyLinkedWavEndDefaultsForFilepath(filepathKey) {
    const targetKey = String(filepathKey || "").trim();
    if (!targetKey || hierEditorSlot < 0) return false;
    const targetFullKey = buildHierarchyParamKey(targetKey);
    const levels = hierEditorHierarchy && hierEditorHierarchy.levels && typeof hierEditorHierarchy.levels === "object"
        ? Object.values(hierEditorHierarchy.levels)
        : [];
    if (levels.length === 0) return false;

    const chainMetaByKey = new Map();
    if (Array.isArray(hierEditorChainParams)) {
        for (const p of hierEditorChainParams) {
            if (p && p.key) chainMetaByKey.set(p.key, p);
        }
    }

    const selectedChildIndex = hierEditorChildIndex >= 0 ? hierEditorChildIndex : -1;
    const seen = new Set();
    let changed = false;

    for (const levelDef of levels) {
        if (!levelDef || !Array.isArray(levelDef.params)) continue;
        const hasChildren = !!(levelDef.child_prefix && typeof levelDef.child_prefix === "string");
        const childIndices = hasChildren && selectedChildIndex >= 0 ? [selectedChildIndex] : [-1];

        for (const entry of levelDef.params) {
            const wavKey = (typeof entry === "string")
                ? entry
                : (entry && typeof entry === "object" ? entry.key : "");
            if (!wavKey || wavKey === targetKey) continue;

            const chainMeta = chainMetaByKey.get(wavKey) || null;
            const levelMeta = (entry && typeof entry === "object") ? entry : null;
            const mergedMeta = chainMeta && levelMeta
                ? { ...levelMeta, ...chainMeta }
                : (chainMeta || levelMeta);
            const wavMeta = normalizeExpandedParamMeta(wavKey, mergedMeta);
            if (!wavMeta || wavMeta.ui_type !== "wav_position") continue;
            if (getWavPositionMode(wavMeta) !== "end") continue;

            const linked = String(wavMeta.filepath_param || "").trim();
            if (!linked) continue;

            for (const childIndex of childIndices) {
                const fullWavKey = buildHierarchyParamKeyForLevel(levelDef, wavKey, childIndex);
                if (seen.has(fullWavKey)) continue;
                seen.add(fullWavKey);

                const linkedFull = linked.includes(":")
                    ? linked
                    : buildHierarchyParamKeyForLevel(levelDef, linked, childIndex);
                const linkedSimple = linked.includes(":")
                    ? String(linked.split(":").pop() || "").trim()
                    : linked;
                if (linkedSimple !== targetKey && linkedFull !== targetFullKey) continue;

                const current = getSlotParam(hierEditorSlot, fullWavKey);
                if (!isEmptyParamValue(current)) continue;

                const wavPath = getWavPositionSourcePathForLevel(wavMeta, levelDef, childIndex);
                const durationSec = (wavPath && wavPositionPathExists(wavPath))
                    ? getCachedWavDurationSec(wavPath)
                    : 0;
                const endDefault = getWavPositionEndDefaultValue(wavMeta, durationSec);
                setSlotParam(hierEditorSlot, fullWavKey, String(endDefault));
                if (hierEditorEditMode && hierEditorEditKey === fullWavKey) {
                    hierEditorEditValue = String(endDefault);
                }
                changed = true;
            }
        }
    }

    return changed;
}

function drawWavPositionEditor(selectedKey, selectedMeta) {
    clear_screen();
    hideOverlay();

    const fullKey = buildHierarchyParamKey(selectedKey);
    const preview = getWavPositionPreviewData(fullKey, selectedMeta);
    const ratio = Math.max(0, Math.min(1, Number(preview.ratio) || 0));
    const shiftHeld = isShiftHeld();
    const enableZoom = !!(selectedMeta && selectedMeta.enable_zoom);
    const zoomLevel = enableZoom ? getWavZoomLevel(hierEditorSlot, selectedMeta, fullKey) : 0;
    /* Two regimes:
     *   enable_zoom + state-driven sticky zoom (zoomLevel > 0 → window = 1/2^z)
     *   legacy: shift-held preview zoom (10% window) when no sticky state
     */
    let zoomWindow;
    if (zoomLevel > 0) {
        zoomWindow = 1 / Math.pow(2, zoomLevel);
    } else {
        zoomWindow = shiftHeld ? 0.1 : 1.0;
    }
    /* Center viewport on the active marker (= currently edited param). */
    const zoomStart = Math.max(0, Math.min(1 - zoomWindow, ratio - (zoomWindow / 2)));
    const zoomEnd = zoomStart + zoomWindow;
    const zoomRange = Math.max(0.000001, zoomEnd - zoomStart);

    const plotX = 3;
    const plotY = 12;
    const plotW = 122;
    const plotH = 40;
    const innerW = plotW - 2;
    const midY = plotY + Math.floor(plotH / 2);
    const cursorNorm = Math.max(0, Math.min(1, (ratio - zoomStart) / zoomRange));
    const cursorX = plotX + 1 + Math.round(cursorNorm * (innerW - 1));

    const label = selectedMeta && (selectedMeta.label || selectedMeta.name)
        ? String(selectedMeta.label || selectedMeta.name)
        : selectedKey;
    let suffix = "";
    if (zoomLevel > 0.01) {
        const factor = Math.pow(2, zoomLevel);
        suffix = ` ${factor.toFixed(factor < 10 ? 1 : 0)}x`;
    } else if (shiftHeld) {
        suffix = " [fine]";
    }
    const valueText = `${getWavPositionDisplayText(preview.value, selectedMeta, preview.durationSec)}${suffix}`;
    const sourceText = wavPositionGetBaseName(preview.path || "") || "(no file)";

    /* Multi-marker overlay support: when this wav_position is part of a
     * view_group, collect all sibling wav_position members in the same
     * group so we can draw their markers on the same waveform. */
    const groupMembers = (selectedMeta && selectedMeta.view_group)
        ? getWavViewGroupMembers(selectedMeta.view_group)
        : [];
    const isMultiMarker = groupMembers.length > 1;

    print(Math.max(0, Math.floor((SCREEN_WIDTH - label.length * 5) / 2)), 2, truncateText(label, 24), 1);
    draw_rect(plotX, plotY, plotW, plotH, 1);

    if (!preview.ok) {
        const msg = preview.reason || "No WAV";
        print(Math.max(0, Math.floor((SCREEN_WIDTH - msg.length * 5) / 2)), 30, truncateText(msg, 24), 1);
    } else {
        const previewWidth = Math.max(1024, innerW * (shiftHeld ? 24 : 8));
        const waveform = getWavPositionWaveformPreview(preview.path, previewWidth);
        if (waveform.error || waveform.points.length === 0) {
            const msg = waveform.error || "no waveform";
            print(Math.max(0, Math.floor((SCREEN_WIDTH - msg.length * 5) / 2)), 30, truncateText(msg, 24), 1);
        } else {
            const points = waveform.points;
            const mode = preview.mode === "start" || preview.mode === "end"
                ? preview.mode
                : "position";
            /* In multi-marker mode the outline-on-one-side shading is
             * misleading because there are several reference points;
             * fall back to plain filled waveform. */
            const drawOutline = !isMultiMarker;
            for (let i = 0; i < innerW; i++) {
                const colStartNorm = zoomStart + ((i / innerW) * zoomRange);
                const colEndNorm = zoomStart + (((i + 1) / innerW) * zoomRange);
                const amp = sampleWavPointRange(points, colStartNorm, colEndNorm);
                const half = Math.floor(amp * (plotH - 4) / 2);
                if (half <= 0) continue;
                const x = plotX + 1 + i;
                const top = Math.max(plotY + 1, midY - half);
                const bottom = Math.min(plotY + plotH - 2, midY + half);
                let outline = false;
                if (drawOutline) {
                    if (mode === "start" && x <= cursorX) outline = true;
                    if (mode === "end" && x >= cursorX) outline = true;
                }

                if (!outline) {
                    for (let y = top; y <= bottom; y++) {
                        set_pixel(x, y, 1);
                    }
                } else {
                    /* Start/end modes render an envelope-style outline only. */
                    set_pixel(x, top, 1);
                    set_pixel(x, bottom, 1);
                }
            }
        }
    }

    if (isMultiMarker) {
        /* Draw all sibling markers; active = solid line, others = dashed. */
        for (const m of groupMembers) {
            const mPreview = getWavPositionPreviewData(m.fullKey, m.meta);
            const mRatio = Math.max(0, Math.min(1, Number(mPreview.ratio) || 0));
            const isActive = (m.fullKey === fullKey);
            let mX;
            let offscreen = 0;  /* -1 = left, +1 = right, 0 = in view */
            if (mRatio < zoomStart) {
                mX = plotX + 1;
                offscreen = -1;
            } else if (mRatio > zoomEnd) {
                mX = plotX + innerW;
                offscreen = 1;
            } else {
                const norm = (mRatio - zoomStart) / zoomRange;
                mX = plotX + 1 + Math.round(norm * (innerW - 1));
            }
            /* Marker line: active solid every pixel, others every other pixel */
            for (let y = plotY + 1; y < plotY + plotH - 1; y++) {
                if (isActive || ((y & 1) === 0)) {
                    set_pixel(mX, y, 1);
                }
            }
            /* Tiny label above plot. */
            const lbl = (m.meta && m.meta.marker_label) ? m.meta.marker_label
                       : (m.meta && m.meta.name ? String(m.meta.name).slice(0, 2) : String(m.key).slice(0, 2));
            const lblX = Math.max(0, Math.min(SCREEN_WIDTH - lbl.length * 5, mX - Math.floor(lbl.length * 5 / 2)));
            print(lblX, plotY - 8, lbl, 1);
            /* Offscreen arrow at clamped edge. */
            if (offscreen !== 0) {
                const arrow = offscreen < 0 ? "<" : ">";
                print(mX - (offscreen < 0 ? 0 : 4), midY - 3, arrow, 1);
            }
        }
    } else {
        /* Single-marker legacy: just the active cursor. */
        for (let y = plotY + 1; y < plotY + plotH - 1; y++) {
            set_pixel(cursorX, y, 1);
        }
    }

    drawFooter({
        left: truncateText(valueText, 20),
        right: truncateText(sourceText, 12)
    });
}

function resetCanvasState() {
    canvasParamKey = "";
    canvasParamMeta = null;
    canvasRuntime = null;
    canvasTickCounter = 0;
    /* Drop the shim's jog/master touch forwarding gate (every canvas close
     * path funnels through here; openCanvasPreview re-raises it). */
    if (typeof host_canvas_input === "function") host_canvas_input(0);
}

function moduleFileExists(path) {
    if (!path || typeof path !== "string") return false;
    try {
        const st = os.stat(path);
        return !!(st && st[1] === 0);
    } catch (e) {
        return false;
    }
}

/* The same lookup, with the tri-state INTACT on the slot path: null = the
 * read did not complete. getHierarchyActiveModuleId below is the `|| ""` view
 * of it, which is what every caller that only wants a name should use.
 * reconcileCcClaim wants the third answer, because "the read failed" and
 * "there is no module" lead to opposite decisions there (upstream #435). */
function hierarchyActiveModuleIdRaw() {
    if (hierEditorSlot < 0 || !hierEditorComponent) return "";
    if (hierEditorIsMasterFx) {
        /* FX-bus components (master/send/move FX) serve `:module` as the FULL
         * DSP PATH (master_fx_slot_t.module_path), not a module id — feeding
         * that to getModuleBasePath() broke canvas-script resolution ("No
         * canvas script found" when opening a type:"canvas" param from a
         * Master FX slot). `:name` is the real module id; fall back to
         * deriving the id from the DSP path's directory name for hosts/slots
         * that predate the `:name` key. */
        const id = getSlotParam(0, `${hierEditorComponent}:name`) || "";
        if (id && !id.includes("/")) return id;
        const dspPath = getSlotParam(0, `${hierEditorComponent}:module`) || "";
        const parts = dspPath.split("/").filter(Boolean);
        if (parts.length >= 2) return parts[parts.length - 2];
        return dspPath;
    }

    const prefix = getComponentParamPrefix(hierEditorComponent);
    if (!prefix) return "";
    return getSlotParam(hierEditorSlot, `${prefix}_module`);
}

function getHierarchyActiveModuleId() {
    return hierarchyActiveModuleIdRaw() || "";
}

/* ── Button claims: capabilities.claims_ccs / claims_edit_ccs ─────────────────
 *
 * A module declaring `capabilities.claims_ccs` (a list of CC numbers) or the
 * shorthand `claims_edit_ccs: true` (Undo 56, Copy 60, Delete 119) gets those
 * buttons delivered to it while its UI is on screen, and Move firmware does
 * not see them for that window -- so a hold-Copy + tap-pad style gesture
 * cannot also copy a Move clip behind the screen.
 *
 * ⚠ ENTRY-CONDITION TABLE. Every screen that may hold a claim, what opens it,
 * and where that condition is re-checked. A new screen wanting these buttons
 * declares itself HERE:
 *
 *   screen                       opened by                    re-checked in
 *   ──────────────────────────   ──────────────────────────   ─────────────────
 *   PARAM_PAGES (the knob grid)  a component whose module     reconcileCcClaim()
 *   HIERARCHY_EDITOR             declares a claim              -- and ONLY there
 *   COMPONENT_EDIT
 *   COMPONENT_PARAMS
 *   CANVAS (fullscreen)          a canvas param opened on
 *   CANVAS (co-run overlay)      such a component
 *
 * The claim is re-derived in ONE place from what is on screen right now, never
 * bookkept at the flag's write sites. That is the whole design: #154 blocked
 * Undo/Copy/Delete unconditionally whenever the shadow display was up, and was
 * reverted (#175) because it stole Move's native Undo during ordinary chain
 * use. The revert asked for a capability opt-in; this is it.
 *
 * The shim independently drops every claim when the shadow display closes, so
 * a shadow_ui that exits or crashes without reconciling cannot strand one; it
 * also refuses the host-owned controls below whatever is written. */
const CC_CLAIM_VIEWS = {};
CC_CLAIM_VIEWS[VIEWS.PARAM_PAGES] = true;
CC_CLAIM_VIEWS[VIEWS.HIERARCHY_EDITOR] = true;
CC_CLAIM_VIEWS[VIEWS.COMPONENT_EDIT] = true;
CC_CLAIM_VIEWS[VIEWS.COMPONENT_PARAMS] = true;
CC_CLAIM_VIEWS[VIEWS.CANVAS] = true;

/* The controls the host owns: how you leave a screen (Shift 49, Menu 50,
 * Back 51), what the host routes itself (jog 14/3, knobs 71-78, master 79,
 * tracks 40-43) and Mute 88 (Move-native Mute+Pad). Mirrors claim_denied_cc in
 * the shim, which is the enforcing copy; this one only tells the author. */
const CC_CLAIM_DENIED = new Set([49, 50, 51, 14, 3, 71, 72, 73, 74, 75, 76, 77, 78, 79, 88, 40, 41, 42, 43, 114, 115]);
const EDIT_CCS = [56, 60, 119];

let ccClaimCache = {};
let ccClaimKey = null;
let ccClaimed = "";
/* This fork's primary-surface engine (shadow_ui_primary.mjs, P4a) may hold the
 * edit buttons for the tool that owns the surface — its `edit_cc_block` op
 * used to write a dedicated register. Under upstream's bitmap (#425) it is a
 * UNION term in the one reconcile below, so neither owner can strand or
 * clobber the other's claim. */
let primaryEditCcClaim = false;
function setPrimaryEditCcClaim(on) {
    const v = !!on;
    if (v === primaryEditCcClaim) return;
    primaryEditCcClaim = v;
    ccClaimKey = null;                       /* force the next reconcile to recompute */
}

/* The tool-facing runtime claim on the edit trio. A tool that shows a module's
 * UI on its OWN screens (the host's entry-condition table lists host views,
 * so it cannot see that) raises the claim here while such a module is up and
 * drops it when the screen closes; the next tick's reconcile applies it as
 * the same union term the primary engine's `edit_cc_block` op feeds. A plain
 * global, like host_register_primary: tool and shadow_ui share one context.
 * (This replaces the retired C binding of the same name, which wrote a
 * dedicated register the #425 bitmap made redundant.) */
globalThis.host_edit_cc_block = function(on) {
    setPrimaryEditCcClaim(on);
    return true;
};

/* The sorted, host-permitted list of CCs `moduleId` claims, as a string
 * ("" = none). Cached per module: the lookup is a file read. */
function moduleClaimedCcs(moduleId) {
    if (!moduleId) return "";
    if (moduleId in ccClaimCache) return ccClaimCache[moduleId];
    let meta = null;
    try {
        if (typeof host_get_module_metadata === "function") {
            meta = host_get_module_metadata(moduleId);
        }
    } catch (e) {
        /* The read threw -- that is news about the CHANNEL, not about the
         * module. Answer "no claim" for this tick and leave the cache empty so
         * the next reconcile asks again; caching it would make one bad read
         * permanent for the session. A metadata object that simply declares no
         * capability is a real answer and IS cached below (upstream #435). */
        debugLog(`claims_ccs: metadata read for ${moduleId} failed (${e}) -- not cached`);
        return "";
    }
    const caps = (meta && meta.capabilities) || {};
    const want = new Set();
    if (caps.claims_edit_ccs) for (const cc of EDIT_CCS) want.add(cc);
    if (Array.isArray(caps.claims_ccs)) {
        for (const v of caps.claims_ccs) {
            const cc = Number(v);
            if (Number.isInteger(cc) && cc >= 0 && cc < 128) want.add(cc);
        }
    }
    const denied = [...want].filter((cc) => CC_CLAIM_DENIED.has(cc));
    if (denied.length) {
        debugLog(`claims_ccs: ${moduleId} asked for host-owned CC(s) ${denied.join(",")} -- ignored`);
        for (const cc of denied) want.delete(cc);
    }
    const v = [...want].sort((a, b) => a - b).join(",");
    ccClaimCache[moduleId] = v;
    return v;
}

function reconcileCcClaim() {
    if (typeof host_claim_ccs !== "function") return;
    const onScreen = !!CC_CLAIM_VIEWS[view] ||
        (coRunUiActive() && coRunView === VIEWS.CANVAS);
    /* Cheap identity of "whose UI is on screen". The module-id read costs a
     * blocking get_param round-trip (~2.8 ms), so it is consulted only when
     * this tuple changes -- not on every one of the ~44 ticks/sec. A module
     * SWAP always transits COMPONENT_SELECT, which moves `view`, so the tuple
     * catches swaps too. The knob grid keeps its own slot/component
     * (enterParamPages never touches hierEditorSlot), so on that view the
     * identity comes from the grid. */
    const onGrid = view === VIEWS.PARAM_PAGES && paramPagesActive();
    const slot = onGrid ? paramPagesSlot() : hierEditorSlot;
    const comp = onGrid ? paramPagesComponent() : hierEditorComponent;
    /*
     * THE DISPLAY MODE IS PART OF THE IDENTITY, because THE SHIM CLEARS THE
     * CLAIM AND DOES NOT TELL US (upstream #443).
     *
     * `shadow_display_mode` drops from several sites inside the SPI callback,
     * and the shim memsets `claim_cc_bits` on that edge (schwung_shim.c, the
     * `prev_display_mode && !shadow_display_mode` block). None of those runs
     * any JS. So `ccClaimKey` below is a MIRROR OF STATE ANOTHER PROCESS OWNS:
     * after a dismiss it still says "claimed" while the shim holds nothing,
     * the claim is never restated on the way back in, and the module's buttons
     * go to Move for the rest of the session.
     *
     * ⚠ Without this the save was INCIDENTAL. Most re-entries land on a
     * non-claim view, which empties the key and re-arms it; the paths that
     * land straight back on a claim view were kept apart only by the slot and
     * component halves of this tuple happening to differ. A real invariant
     * resting on a coincidence, with nothing at either site saying so.
     *
     * Reading it is an SHM byte, not an IPC round-trip, so it costs nothing on
     * the gate it guards — unlike the module-id read below, which is why that
     * one stays behind the gate and this one widens it.
     */
    const displayOn = (typeof shadow_get_display_mode === "function")
        ? shadow_get_display_mode() : 1;
    const key = onScreen
        ? (view + "|" + coRunView + "|" + slot + "|" + comp + "|" + displayOn)
        : "";
    if (key === ccClaimKey) return;
    /* THE READ COMES FIRST, AND null IS NOT AN ANSWER (upstream #435).
     *
     * getSlotParam is the tri-state: null means the read did not complete (the
     * claim was refused, or the response timed out), "" means served-but-empty.
     * Collapsing them with `|| ""` reads as "this component has no module", so
     * the claim is dropped -- and latching ccClaimKey before the read made that
     * verdict permanent for the whole visit to the screen, with Delete going
     * back to Move. That is the failure the capability exists to prevent.
     *
     * So the key is latched only once an answer is in hand; a failed read
     * leaves it alone and the next tick asks again. */
    let moduleId = "";
    if (onScreen && onGrid) {
        const prefix = getComponentParamPrefix(comp);
        if (prefix) {
            const raw = getSlotParam(slot, `${prefix}_module`);
            if (raw === null || raw === undefined) return;   /* retry next tick */
            moduleId = raw;
        }
    } else if (onScreen) {
        const raw = hierarchyActiveModuleIdRaw();
        if (raw === null || raw === undefined) return;       /* retry next tick */
        moduleId = raw;
    }
    ccClaimKey = key;
    let claim = onScreen ? moduleClaimedCcs(moduleId) : "";
    if (primaryEditCcClaim) {
        const set = new Set(claim ? claim.split(",").map(Number) : []);
        for (const cc of EDIT_CCS) set.add(cc);
        claim = [...set].sort((a, b) => a - b).join(",");
    }
    if (claim === ccClaimed) return;
    ccClaimed = claim;
    host_claim_ccs(claim ? claim.split(",").map(Number) : []);
}

function getModuleBasePath(moduleId) {
    if (!moduleId) return "";
    const searchDirs = [
        `${MODULES_ROOT}/${moduleId}`,
        `${MODULES_ROOT}/sound_generators/${moduleId}`,
        `${MODULES_ROOT}/audio_fx/${moduleId}`,
        `${MODULES_ROOT}/midi_fx/${moduleId}`,
        `${MODULES_ROOT}/utilities/${moduleId}`,
        `${MODULES_ROOT}/tools/${moduleId}`,
        `${MODULES_ROOT}/other/${moduleId}`
    ];
    for (const dir of searchDirs) {
        if (moduleFileExists(`${dir}/module.json`)) return dir;
    }
    return "";
}

function parseOverlayScriptSpec(value, fallbackScript) {
    const fallback = (typeof fallbackScript === "string" && fallbackScript.trim())
        ? fallbackScript.trim()
        : "";
    const raw = (typeof value === "string" && value.trim())
        ? value.trim()
        : fallback;
    if (!raw) return { scriptRef: "", overlayRef: "" };

    const hashPos = raw.indexOf("#");
    if (hashPos < 0) return { scriptRef: raw, overlayRef: "" };

    const scriptRef = raw.slice(0, hashPos).trim() || fallback;
    const overlayRef = raw.slice(hashPos + 1).trim();
    return { scriptRef, overlayRef };
}

function getObjectPathValue(root, pathRef) {
    if (!root || !pathRef || typeof pathRef !== "string") return undefined;
    const parts = pathRef.split(".").map((part) => part.trim()).filter(Boolean);
    if (parts.length === 0) return undefined;

    let cur = root;
    for (const part of parts) {
        if (!cur || (typeof cur !== "object" && typeof cur !== "function")) return undefined;
        cur = cur[part];
    }
    return cur;
}

function resolveOverlayObject(candidate) {
    if (!candidate) return { overlay: null, error: "" };
    if (typeof candidate === "function") {
        try {
            const built = candidate();
            if (built && typeof built === "object") return { overlay: built, error: "" };
            return { overlay: null, error: "overlay factory returned invalid value" };
        } catch (e) {
            return { overlay: null, error: String(e) };
        }
    }
    if (candidate && typeof candidate === "object") return { overlay: candidate, error: "" };
    return { overlay: null, error: "" };
}

function resolveOverlayFromGlobals(overlayRef, fallbackCandidates, missingMessage) {
    const seen = new Set();
    const candidates = [];
    let firstError = "";

    const pushCandidate = function(value) {
        if (!value || seen.has(value)) return;
        seen.add(value);
        candidates.push(value);
    };

    if (overlayRef && typeof overlayRef === "string" && overlayRef.trim()) {
        const key = overlayRef.trim();
        pushCandidate(getObjectPathValue(globalThis, key));
        pushCandidate(globalThis[key]);
        pushCandidate(getObjectPathValue(globalThis.canvas_overlays, key));
    }

    if (Array.isArray(fallbackCandidates)) {
        for (const candidate of fallbackCandidates) pushCandidate(candidate);
    }

    for (const candidate of candidates) {
        const resolved = resolveOverlayObject(candidate);
        if (resolved.overlay) return { overlay: resolved.overlay, error: "" };
        if (!firstError && resolved.error) firstError = resolved.error;
    }

    if (firstError) return { overlay: null, error: firstError };
    if (overlayRef && typeof overlayRef === "string" && overlayRef.trim()) {
        return { overlay: null, error: `overlay not found: ${overlayRef.trim()}` };
    }
    return { overlay: null, error: missingMessage };
}

function resolveCanvasScriptPath(meta) {
    const moduleId = getHierarchyActiveModuleId();
    const moduleDir = getModuleBasePath(moduleId);
    if (!moduleDir) return { scriptPath: "", overlayRef: "" };

    let scriptSpec = "canvas.js";
    let overlayRef = "";
    if (meta && meta.canvas_script !== undefined) {
        if (typeof meta.canvas_script === "string") {
            scriptSpec = meta.canvas_script.trim() || "canvas.js";
        } else if (meta.canvas_script && typeof meta.canvas_script === "object") {
            scriptSpec = String(meta.canvas_script.script || meta.canvas_script.file || meta.canvas_script.path || "canvas.js");
            if (typeof meta.canvas_script.overlay === "string" && meta.canvas_script.overlay.trim()) {
                overlayRef = meta.canvas_script.overlay.trim();
            } else if (typeof meta.canvas_script.target === "string" && meta.canvas_script.target.trim()) {
                overlayRef = meta.canvas_script.target.trim();
            } else if (typeof meta.canvas_script.entry === "string" && meta.canvas_script.entry.trim()) {
                overlayRef = meta.canvas_script.entry.trim();
            } else if (typeof meta.canvas_script.element === "string" && meta.canvas_script.element.trim()) {
                overlayRef = meta.canvas_script.element.trim();
            }
        }
    }

    if (meta && typeof meta.canvas_overlay === "string" && meta.canvas_overlay.trim()) {
        overlayRef = meta.canvas_overlay.trim();
    } else if (meta && typeof meta.overlay === "string" && meta.overlay.trim()) {
        overlayRef = meta.overlay.trim();
    } else if (meta && typeof meta.canvas_target === "string" && meta.canvas_target.trim()) {
        overlayRef = meta.canvas_target.trim();
    }

    const parsedSpec = parseOverlayScriptSpec(scriptSpec, "canvas.js");
    const scriptRef = parsedSpec.scriptRef;
    if (!overlayRef && parsedSpec.overlayRef) overlayRef = parsedSpec.overlayRef;

    const scriptPath = scriptRef.startsWith("/") ? scriptRef : `${moduleDir}/${scriptRef}`;
    return {
        scriptPath: moduleFileExists(scriptPath) ? scriptPath : "",
        overlayRef
    };
}

/*
 * A CARD script's path, resolved against the loaded module.
 *
 * The same join resolveCanvasScriptPath makes, without the canvas`s spelling
 * variants: a card names one file and one export, and the fragment has already
 * been split off by the controller. Returns "" when the module declares a file
 * it did not ship, which the caller reads as "no card" — a missing file is a
 * module bug, not a reason to fail a page.
 */
/*
 * Evaluate a card script and return its named export.
 *
 * ⚠ NOT loadCanvasOverlayScript, and the difference is not cosmetic. That
 * resolves a canvas OVERLAY OBJECT, and resolveOverlayObject treats a function
 * as a FACTORY — it CALLS the candidate and keeps the object it returns. A card
 * export is a plain drawer, so routing it through there invoked it with no
 * arguments, it threw on the rect it was not given, and the loader reported
 * "overlay factory returned invalid value" and answered null. The controller
 * cached that null exactly as designed and the knob had no picture, with no
 * error anywhere. It only showed up on one of the two consumers, because the
 * other supplies its own loader.
 *
 * A card is a FUNCTION. Take it as one.
 *
 * The saved/restored names are the module globals a UI script may assign, plus
 * the card's own export — which is arbitrary, so it has to be saved by name.
 * shadow_load_ui_module evaluates into the shared globalThis, and clobbering
 * init/tick there is how the host stops ticking.
 */
function loadCardDrawer(scriptPath, exportRef) {
    if (!scriptPath || !exportRef) return null;
    if (typeof shadow_load_ui_module !== "function") return null;

    const NAMES = ["init", "tick", "onMidiMessageInternal", "onMidiMessageExternal",
                   exportRef];
    const had = {}, saved = {};
    for (const n of NAMES) {
        had[n] = Object.prototype.hasOwnProperty.call(globalThis, n);
        saved[n] = globalThis[n];
    }

    let out = null;
    try {
        if (shadow_load_ui_module(scriptPath)) {
            const fn = globalThis[exportRef];
            if (typeof fn === "function") out = fn;
        }
    } catch (e) {
        out = null;
    } finally {
        for (const n of NAMES) {
            if (had[n]) globalThis[n] = saved[n];
            else { try { delete globalThis[n]; } catch (e) {} }
        }
    }
    return out;
}

function resolveCardScriptPath(slot, component, scriptRef) {
    if (!scriptRef) return "";
    if (scriptRef.startsWith("/")) {
        return moduleFileExists(scriptRef) ? scriptRef : "";
    }
    /*
     * ⚠ RESOLVED FROM THE SLOT AND COMPONENT THE GRID IS ON, never from
     * getHierarchyActiveModuleId() — that reads the LIST editor's state, which
     * is stale or empty while the knob grid is up. Using it resolved to "" and
     * the card silently never loaded: no error, a cached null, a knob with no
     * picture. davebox hid this by resolving from the live slot itself, so it
     * worked there and not here — found on the device, not in review.
     */
    const prefix = getComponentParamPrefix(component);
    if (!prefix || slot < 0) return "";
    const moduleId = getSlotParam(slot, `${prefix}_module`) || "";
    const moduleDir = getModuleBasePath(moduleId);
    if (!moduleDir) return "";
    const scriptPath = `${moduleDir}/${scriptRef}`;
    return moduleFileExists(scriptPath) ? scriptPath : "";
}

function loadCanvasOverlayScript(scriptPath, overlayRef) {
    if (!scriptPath || typeof shadow_load_ui_module !== "function") {
        return { overlay: null, error: "canvas script unavailable" };
    }

    const savedInit = globalThis.init;
    const savedTick = globalThis.tick;
    const savedMidiInternal = globalThis.onMidiMessageInternal;
    const savedMidiExternal = globalThis.onMidiMessageExternal;
    const hadCanvasOverlay = Object.prototype.hasOwnProperty.call(globalThis, "canvas_overlay");
    const hadCanvasOverlays = Object.prototype.hasOwnProperty.call(globalThis, "canvas_overlays");
    const savedCanvasOverlay = globalThis.canvas_overlay;
    const savedCanvasOverlays = globalThis.canvas_overlays;

    let ok = false;
    let loadError = "";
    try {
        ok = shadow_load_ui_module(scriptPath);
    } catch (e) {
        ok = false;
        loadError = String(e);
    }

    const resolved = resolveOverlayFromGlobals(
        overlayRef,
        [globalThis.canvas_overlay],
        "canvas script missing globalThis.canvas_overlay"
    );

    globalThis.init = savedInit;
    globalThis.tick = savedTick;
    globalThis.onMidiMessageInternal = savedMidiInternal;
    globalThis.onMidiMessageExternal = savedMidiExternal;

    if (hadCanvasOverlay) globalThis.canvas_overlay = savedCanvasOverlay;
    else delete globalThis.canvas_overlay;

    if (hadCanvasOverlays) globalThis.canvas_overlays = savedCanvasOverlays;
    else delete globalThis.canvas_overlays;

    if (!ok) return { overlay: null, error: loadError || "failed to load canvas script" };
    if (!resolved.overlay) return { overlay: null, error: resolved.error || "canvas script missing overlay object" };
    return { overlay: resolved.overlay, error: "" };
}

function createCanvasRuntimeContext() {
    const fullCanvasKey = canvasParamKey ? buildHierarchyParamKey(canvasParamKey) : "";
    const prefix = getComponentParamPrefix(hierEditorComponent);
    const toFullParam = function(key) {
        if (!key || typeof key !== "string") return "";
        if (key.includes(":")) return key;
        return prefix ? `${prefix}:${key}` : key;
    };

    const canvasCtx = {
        width: SCREEN_WIDTH,
        height: SCREEN_HEIGHT,
        state: canvasRuntime ? canvasRuntime.state : {},
        clear() { clear_screen(); },
        setPixel(x, y, value) { set_pixel(Math.round(x), Math.round(y), value ? 1 : 0); },
        drawRect(x, y, w, h, value) { draw_rect(Math.round(x), Math.round(y), Math.round(w), Math.round(h), value ? 1 : 0); },
        fillRect(x, y, w, h, value) { fill_rect(Math.round(x), Math.round(y), Math.round(w), Math.round(h), value ? 1 : 0); },
        /* ⚠ `draw_line`, NOT `display.drawLine`. There is no `display` object in
         * the SHADOW context: shadow_ui.c calls js_display_register_bindings,
         * which registers the bare snake_case globals only -- the `display`
         * wrapper is built in schwung_host.c, a different JSContext. So the old
         * guard did not read as falsy, it THREW a ReferenceError on an
         * undeclared identifier, which disabled the overlay for the session and
         * left a canvas page drawing chrome around an empty body. */
        drawLine(x1, y1, x2, y2, value) {
            draw_line(Math.round(x1), Math.round(y1), Math.round(x2), Math.round(y2), value ? 1 : 0);
        },
        print(x, y, text, color = 1) { print(Math.round(x), Math.round(y), String(text), color ? 1 : 0); },
        /* ⭐ HOW WIDE IS THAT TEXT? Needed by any module laying out its own
         * chrome. davebox's canvas ctx has always offered this; stock's did
         * not, so a module that measured worked on one host and had to guess a
         * fixed advance on the other. On the draw path deliberately -- a local
         * glyph-table sum, not an SPI round trip. */
        measureText(text) {
            const t = String(text == null ? "" : text);
            return typeof text_width === "function" ? text_width(t) : t.length * 6;
        },
        now() { return Date.now(); },
        random() { return Math.random(); },
        /*
         * ⭐ IS SHIFT DOWN? State, not chrome. A module owns its screen and
         * draws its own hints, so it is the one that needs to know a modifier
         * is held. It cannot learn this from MIDI: the host reads Shift from
         * the shim's shared memory, and the CC does not reliably reach a
         * canvas -- a module watching CC 49 worked here, where davebox forwards
         * the byte, and silently did nothing on stock.
         */
        shiftHeld() { return isShiftHeld(); },
        /*
         * ⭐ THE MODULE SAYS IT IS DONE. An enterable canvas owns the click,
         * so it also owns the moment its job is finished -- picking the sample
         * IS leaving the browser. `handleBack` cannot express it: that answers
         * a press, and this is not one.
         */
        close() { closeCanvasPreview(false); return true; },
        getValue() {
            if (!fullCanvasKey) return "";
            return getSlotParam(hierEditorSlot, fullCanvasKey) || "";
        },
        setValue(value) {
            if (!fullCanvasKey) return false;
            return setSlotParam(hierEditorSlot, fullCanvasKey, String(value));
        },
        getParam(key) {
            const full = toFullParam(key);
            if (!full) return null;
            return getSlotParam(hierEditorSlot, full);
        },
        setParam(key, value) {
            const full = toFullParam(key);
            if (!full) return false;
            return setSlotParam(hierEditorSlot, full, String(value));
        },
        sourcePath() {
            return canvasRuntime ? (canvasRuntime.scriptPath || "") : "";
        }
    };
    return canvasCtx;
}

/* "The hook did not run" -- told apart from a hook that ran and returned
 * undefined, which Back has to distinguish and `draw` does not. */
const CANVAS_HOOK_ABSENT = {};

/*
 * Call one overlay hook and hand back WHAT IT RETURNED.
 *
 * ⚠ A throw answers CANVAS_HOOK_ABSENT, never a value. Back reads this, and a
 * hook that died must not be able to consume the press -- being stuck on a
 * screen whose script just threw is the one outcome this must not produce.
 */
function canvasOverlayHookResult(hookName, payload) {
    if (!canvasRuntime || !canvasRuntime.overlay) return CANVAS_HOOK_ABSENT;
    /* ONE STRIKE, taken from upstream with the rest of this contract.
     *
     * This used to record the error, log, and carry on -- so a throwing overlay
     * threw on EVERY FRAME, forever, at 60Hz. The error was visible in the log
     * and the flood was not. A fresh canvasRuntime is built on every open, so
     * the flag clears itself when the screen is reopened. */
    if (canvasRuntime.hookDisabled) return CANVAS_HOOK_ABSENT;
    const fn = canvasRuntime.overlay[hookName];
    if (typeof fn !== "function") return CANVAS_HOOK_ABSENT;
    try {
        return fn(canvasRuntime.ctx, payload || {});
    } catch (e) {
        canvasRuntime.error = `${hookName} error: ${e}`;
        canvasRuntime.hookDisabled = true;
        debugLog(`canvas overlay disabled after throw in ${hookName}: ${e}`);
        return CANVAS_HOOK_ABSENT;
    }
}

/* Did the hook run at all? The older question, and still the right one for
 * `draw`, whose return value means nothing. */
function invokeCanvasOverlayHook(hookName, payload) {
    return canvasOverlayHookResult(hookName, payload) !== CANVAS_HOOK_ABSENT;
}

/*
 * ⭐ IS THIS CANVAS A PAGE YOU ENTER, or a picture you look at?
 *
 * A canvas gets the jog WHEEL and the knobs, and the host keeps the jog CLICK
 * and Back as the close gesture. For a visualiser that is right. For anything
 * NESTED it is fatal, because the one gesture that means "enter" is the one
 * spent on "leave", so a file browser or a settings menu cannot be built as a
 * canvas at all.
 *
 * `enterable: true` says the module has navigation inside it. Upstream's
 * contract; see docs/CANVAS_PAGES.md there. This replaces the fork's own
 * `canvas_takes_click`, which asked for the click rather than describing the
 * screen.
 */
function canvasIsEnterable() {
    return !!getMetaOption(canvasParamMeta, "enterable", false);
}

function dispatchCanvasMidi(data, source) {
    /* Also fire when the canvas is the active co-run overlay (outer view is
     * OVERTAKE_MODULE then). Runs before the co-run input block, so jog-turn /
     * encoders / knob-touch reach the canvas onMidi instead of the tool. */
    const canvasCorun = coRunUiActive() && coRunView === VIEWS.CANVAS;
    if (view !== VIEWS.CANVAS && !canvasCorun) return false;
    const midi = Array.isArray(data) ? data.slice() : Array.from(data || []);
    if (!midi || midi.length === 0) return true;

    /* In co-run the canvas is an overlay over a STILL-RUNNING tool. Consume only
     * the events the module's co-run spec routes to the peer (this shadow_ui
     * side); tool-kept and unclassified events must fall through so the buttons
     * available before the canvas opened (pads / steps / transport / ...) keep
     * working. Single source of truth = the host's corun_event_owner, so the
     * keep/cede spec and the legacy carve-out are honored without duplicating
     * the logic here. (Jog-click / Back are the close gesture, stolen before
     * this. A full-screen canvas — not co-run — still owns the whole surface.) */
    /* Pad presses are the one exception, and only because they are OBSERVED
     * rather than consumed. The owner check above answers "who may act on
     * this?" — for pads that is always the tool, which must keep them to play
     * them. But a drum canvas needs to know which pad a finger just hit so it
     * can focus it for editing, and that is not a claim on the event. Fire the
     * hook and still fall through, so the tool's handling is byte-for-byte
     * unchanged. Mirrors the shim's own pad forward (schwung_shim.c), which is
     * additional and passive for exactly the same reason — and which overtake
     * mode never reaches, since it returns before that block. A handler must
     * never sound these; the tool is already playing them. */
    const isPadNote = (midi[0] & 0xF0) === 0x90 && midi[1] >= 68 && midi[1] <= 99;
    if (canvasCorun && isPadNote) {
        invokeCanvasOverlayHook("onMidi", { source, data: midi });
        return false;   /* observation only — the tool still owns the pad */
    }

    if (canvasCorun && typeof shadow_corun_event_owner === "function") {
        if (shadow_corun_event_owner(midi[0] | 0, midi[1] | 0) !== CORUN_OWNER_PEER) return false;
    }

    invokeCanvasOverlayHook("onMidi", { source, data: midi });
    return true;
}

function openCanvasPreview(paramKey, meta) {
    resetCanvasState();
    canvasParamKey = paramKey || "";
    canvasParamMeta = meta || null;
    canvasRuntime = {
        moduleId: getHierarchyActiveModuleId(),
        scriptPath: "",
        overlayRef: "",
        overlay: null,
        state: {},
        ctx: null,
        error: ""
    };

    const scriptSpec = resolveCanvasScriptPath(meta);
    canvasRuntime.scriptPath = scriptSpec.scriptPath;
    canvasRuntime.overlayRef = scriptSpec.overlayRef || "";
    if (canvasRuntime.scriptPath) {
        const loaded = loadCanvasOverlayScript(canvasRuntime.scriptPath, canvasRuntime.overlayRef);
        canvasRuntime.overlay = loaded.overlay;
        canvasRuntime.error = loaded.error || "";
    } else {
        canvasRuntime.error = "No canvas script found";
    }

    canvasRuntime.ctx = createCanvasRuntimeContext();
    invokeCanvasOverlayHook("onOpen", {
        param_key: canvasParamKey,
        module_id: canvasRuntime.moduleId,
        script_path: canvasRuntime.scriptPath,
        overlay_ref: canvasRuntime.overlayRef
    });

    setView(VIEWS.CANVAS);
    hideOverlay();
    /* Raise the shim's canvas-input gate: forward jog/master capacitive touch
     * (notes 8-9) to us while a canvas is up, so overlays can react to jog
     * touch. Cleared in resetCanvasState on every close path. */
    if (typeof host_canvas_input === "function") host_canvas_input(1);
    const label = meta && (meta.label || meta.name) ? (meta.label || meta.name) : "Canvas";
    announce(`${label} canvas`);
    needsRedraw = true;
}

function closeCanvasPreview(cancelled) {
    /* Give the pads back. The tick that would have restated this is the very
     * thing that stops here, so leaving it raised strands the flag. */
    if (typeof host_pad_observe === "function") host_pad_observe(0);
    invokeCanvasOverlayHook("onClose", { cancelled: !!cancelled });
    invokeCanvasOverlayHook("onExit", { cancelled: !!cancelled });
    resetCanvasState();
    setView(VIEWS.HIERARCHY_EDITOR);
    needsRedraw = true;
}

function tickCanvasPreview() {
    if (view !== VIEWS.CANVAS) return;
    /*
     * ⭐ A CANVAS THAT ASKS FOR PADS HEARS THEM, passively.
     *
     * The knob grid reconciles `pad_observe` from the module's contract, and
     * opening a canvas LEAVES the grid -- so a module-drawn browser could not
     * tell which pad you pressed, on the one screen where filling a pad is the
     * entire job.
     *
     * OBSERVE, NEVER BLOCK: the shim adds a publish and does not `continue`, so
     * the pad still plays. That is what you want while auditioning.
     *
     * ⚠ RESTATED EVERY TICK rather than raised on open: the shim drops the flag
     * on its own authority when the shadow display closes, so a JS mirror goes
     * stale and the feature dies silently for the rest of the session.
     */
    if (typeof host_pad_observe === "function") {
        const ov = canvasRuntime && canvasRuntime.overlay;
        host_pad_observe(ov && ov.wantsPads ? 1 : 0);
    }
    invokeCanvasOverlayHook("tick", {});
}

function drawCanvasPreview() {
    clear_screen();
    const drew = invokeCanvasOverlayHook("draw", {});
    const title = canvasParamMeta && (canvasParamMeta.label || canvasParamMeta.name)
        ? String(canvasParamMeta.label || canvasParamMeta.name)
        : "Canvas";

    if (!drew) {
        const message = canvasRuntime && canvasRuntime.error ? canvasRuntime.error : "No module canvas overlay";
        print(Math.max(0, Math.floor((SCREEN_WIDTH - title.length * 5) / 2)), 10, truncateText(title, 24), 1);
        print(3, 29, truncateText(message, 24), 1);
        /* ⚠ An enterable canvas keeps the click, so only Back returns -- and a
         * broken overlay is exactly when the footer must not lie about the way
         * out. */
        print(3, 50, canvasIsEnterable() ? "Back: return" : "Click/Back: return", 1);
    }

    const showCanvasValue = !canvasParamMeta || canvasParamMeta.show_value !== false;
    let valueText = showCanvasValue ? "-" : "";
    if (showCanvasValue && canvasParamKey) {
        const fullKey = buildHierarchyParamKey(canvasParamKey);
        const raw = getSlotParam(hierEditorSlot, fullKey);
        if (raw !== null && raw !== undefined && raw !== "") {
            valueText = formatHierDisplayValue(canvasParamKey, raw);
        }
    }
    if (!canvasParamMeta || canvasParamMeta.show_footer !== false) {
        drawFooter({
            left: truncateText(String(valueText || "-"), 20),
            right: truncateText(title, 12)
        });
    }
}


/* Draw filepath browser for filepath chain params */
function drawFilepathBrowser() {
    clear_screen();

    const state = filepathBrowserState;
    const title = state && state.title ? state.title : "File Browser";
    drawHeader(truncateText(title, 24));

    if (!state) {
        print(4, LIST_TOP_Y, "Browser unavailable", 1);
        drawFooter({ left: "Click: return", right: "Jog: scroll" });
        return;
    }

    if (state.error) {
        print(4, LIST_TOP_Y, truncateText(state.error, 20), 1);
    }

    if (!state.items || state.items.length === 0) {
        print(4, LIST_TOP_Y + 10, "No files", 1);
    } else {
        drawMenuList({
            items: state.items,
            selectedIndex: state.selectedIndex,
            listArea: { topY: LIST_TOP_Y, bottomY: FOOTER_RULE_Y },
            getLabel: (item) => item.label,
            getValue: () => ""
        });
    }

    const selected = state.items && state.items.length > 0
        ? state.items[state.selectedIndex]
        : null;
    const actionText = selected && selected.kind === "file" ? "Click: select" : "Click: open";
    drawFooter({ left: actionText, right: "Jog: scroll" });
}

/* Track plugin async-load state per draw so a preset switch's deferred
 * convert/load can refresh ui_hierarchy + chain_params once it completes.
 * The schwung-sfz xsynth fork (and similar) defer the actual SFZ load by
 * a few audio blocks after setSlotParam("preset", N); a naive refetch
 * inside changeHierPreset observes the previous preset's knob list. */
let hierEditorPrevLoading = false;

/* Draw the hierarchy-based parameter editor */
function drawHierarchyEditor() {
    clear_screen();

    /* Re-fetch chain_params if empty — module may have still been loading
     * when we entered the hierarchy editor (e.g., Virus ROM loading) */
    if (!hierEditorChainParams || hierEditorChainParams.length === 0) {
        refreshHierarchyChainParams();
    }

    /* Poll is_loading and re-fetch hierarchy + chain_params on the
     * loading→ready transition. */
    {
        const prefix2 = getComponentParamPrefix(hierEditorComponent);
        const loadingStr = getSlotParam(hierEditorSlot, `${prefix2}:is_loading`);
        const loadingNow = loadingStr === "1";
        if (hierEditorPrevLoading && !loadingNow) {
            let newHier = null;
            if (hierEditorIsMasterFx) {
                hierEditorChainParams = getMasterFxChainParams(hierEditorMasterFxSlot);
                newHier = getMasterFxHierarchy(hierEditorMasterFxSlot);
            } else {
                hierEditorChainParams = getComponentChainParams(hierEditorSlot, hierEditorComponent);
                newHier = getComponentHierarchy(hierEditorSlot, hierEditorComponent);
            }
            if (newHier) {
                hierEditorHierarchy = newHier;
                loadHierarchyLevel();
            }
            invalidateKnobContextCache();
            /* Async preset load just landed — plugin may have overwritten
             * knob-mapped values during the deferred load. Cached values
             * predate the load, so drop them and re-read on next touch. */
            invalidateKnobValueCache();
        }
        hierEditorPrevLoading = loadingNow;
    }

    /* Get plugin info */
    const prefix = getComponentParamPrefix(hierEditorComponent);
    const cfg = chainConfigs[hierEditorSlot] || createEmptyChainConfig();
    const moduleData = cfg && cfg[hierEditorComponent];
    const abbrev = moduleData ? getModuleDisplayName(moduleData.module) : hierEditorComponent.toUpperCase();

    /* Get bank or preset name for header depending on view */
    let headerName;
    if (hierEditorIsPresetLevel && !hierEditorPresetEditMode) {
        /* Preset browser: show bank/soundfont name */
        headerName = getSlotParam(hierEditorSlot, `${prefix}:bank_name`) ||
                     getSlotParam(hierEditorSlot, `${prefix}:name`) || "";
    } else {
        /* Edit mode: show preset name */
        headerName = getSlotParam(hierEditorSlot, `${prefix}:preset_name`) ||
                     getSlotParam(hierEditorSlot, `${prefix}:name`) || "";
    }

    /* Check for mode indicator - show * for performance mode */
    let modeIndicator = "";
    if (hierEditorHierarchy && hierEditorHierarchy.modes && hierEditorHierarchy.mode_param) {
        const modeVal = getSlotParam(hierEditorSlot, `${prefix}:${hierEditorHierarchy.mode_param}`);
        const modeIndex = modeVal !== null ? parseInt(modeVal) : 0;
        /* modes[1] is typically "performance" - show * indicator */
        if (modeIndex === 1) {
            modeIndicator = "*";
        }
    }

    /* Build header: S#: Module: Bank (preset browser) or Preset (edit view) */
    const dirtyMark = slotDirtyCache[hierEditorSlot] ? "*" : "";
    let headerText;
    const hdrBefore = `S${hierEditorSlot + 1}${dirtyMark}: `;
    if (hierEditorIsPresetLevel && !hierEditorPresetEditMode) {
        /* In preset browser, always show bank name */
        headerText = fitModuleLine(hdrBefore, abbrev, `: ${headerName}${modeIndicator}`, 24);
    } else if (hierEditorPath.length > 0) {
        /* If navigated into sub-levels, append path */
        headerText = fitModuleLine(hdrBefore, abbrev, ` > ${hierEditorPath[hierEditorPath.length - 1]}`, 24);
    } else {
        headerText = fitModuleLine(hdrBefore, abbrev, `: ${headerName}${modeIndicator}`, 24);
    }

    drawHeader(headerText);

    /* Check if this is a preset browser level (and not in edit mode) */
    if (hierEditorIsPresetLevel && !hierEditorPresetEditMode) {
        /* Draw preset browser UI */
        const centerY = 32;

        /* Re-resolve while EITHER the count or the name is still missing.
         *
         * It used to run only while the count was zero, so a name read that
         * timed out once was cached as "" and never asked for again -- the
         * browser sat on a blank name until the user left the level and came
         * back. A read that did not answer must not latch, and the count is
         * not the only read here that can fail to answer. */
        if ((hierEditorPresetCount === 0 || !hierEditorPresetName)
            && hierEditorLevel && hierEditorHierarchy && hierEditorHierarchy.levels) {
            const levelDef = hierEditorHierarchy.levels[hierEditorLevel];
            if (levelDef && levelDef.count_param) {
                const retryPrefix = getComponentParamPrefix(hierEditorComponent);
                const countStr = getSlotParam(hierEditorSlot, `${retryPrefix}:${levelDef.count_param}`);
                const newCount = countStr ? parseInt(countStr) : 0;
                if (newCount > 0) {
                    hierEditorPresetCount = newCount;
                    const presetStr = getSlotParam(hierEditorSlot, `${retryPrefix}:${levelDef.list_param}`);
                    hierEditorPresetIndex = presetStr ? parseInt(presetStr) : 0;
                }
                /* Independently of the count: the name can be the half that
                 * is missing, and a module that answers the count from one
                 * table and the name from another will hand them over on
                 * different frames. */
                if (!hierEditorPresetName) {
                    const nameParam = levelDef.name_param || "preset_name";
                    hierEditorPresetName = getSlotParam(hierEditorSlot, `${retryPrefix}:${nameParam}`) || "";
                }
            }
        }

        if (hierEditorPresetCount > 0) {
            /* Show preset number */
            const presetNum = `${hierEditorPresetIndex + 1} / ${hierEditorPresetCount}`;
            const numX = Math.floor((SCREEN_WIDTH - presetNum.length * 5) / 2);
            print(numX, centerY - 8, presetNum, 1);

            /* Show preset name — re-fetch each draw so plugins can publish
             * transient state (e.g. "Loading... <name> <spinner>") that
             * updates without requiring another preset-change. Falls back to
             * the cached value while the IPC read settles. */
            /* The LEVEL'S name_param, not the literal "preset_name".
             *
             * Hardcoding it meant this refresh asked for a key that only
             * modules using the default name ever had. Everything else --
             * JE-8086's patch_name / performance_name among them -- got an
             * empty answer every frame and fell back to the value cached on
             * entry, so the name could never change without leaving the
             * level and coming back. */
            const drawLevelDef = (hierEditorHierarchy && hierEditorHierarchy.levels)
                ? hierEditorHierarchy.levels[hierEditorLevel] : null;
            const drawNameParam = (drawLevelDef && drawLevelDef.name_param) || "preset_name";
            const freshPresetName = getSlotParam(hierEditorSlot, `${prefix}:${drawNameParam}`);
            const presetNameForDraw = (freshPresetName && freshPresetName.length > 0)
                ? freshPresetName : hierEditorPresetName;
            const name = truncateText(presetNameForDraw || "(unnamed)", 22);
            const nameX = Math.floor((SCREEN_WIDTH - name.length * 5) / 2);
            print(nameX, centerY + 4, name, 1);

            /* Check for load error and display if present */
            const loadError = getSlotParam(hierEditorSlot, `${prefix}:load_error`);
            if (loadError && loadError.length > 0) {
                /* Word-wrap error into lines of ~20 chars */
                const maxChars = 20;
                const words = loadError.split(' ');
                const lines = [];
                let line = '';
                for (const word of words) {
                    if (line.length + word.length + 1 > maxChars && line.length > 0) {
                        lines.push(line);
                        line = word;
                    } else {
                        line = line.length > 0 ? line + ' ' + word : word;
                    }
                }
                if (line.length > 0) lines.push(line);
                const errY = centerY + 16;
                for (let i = 0; i < Math.min(lines.length, 2); i++) {
                    const errX = Math.floor((SCREEN_WIDTH - lines[i].length * 5) / 2);
                    print(errX, errY + i * 10, lines[i], 1);
                }
            }

            /* Draw navigation arrows */
            print(4, centerY - 2, "<", 1);
            print(SCREEN_WIDTH - 10, centerY - 2, ">", 1);
        } else {
            print(4, centerY, "No presets available", 1);
        }

        /* Footer hints - always push to edit (for swap/params) */
        drawFooter({left: "Click: edit", right: "Jog: browse"});
    } else {
        const selectedKey = getSelectedHierarchyEditableKey();
        const selectedMeta = selectedKey ? getParamMetadata(selectedKey) : null;

        if (hierEditorEditMode && selectedMeta && selectedMeta.ui_type === "wav_position") {
            drawWavPositionEditor(selectedKey, selectedMeta);
            return;
        }

        /* Draw param list */
        if (hierEditorParams.length === 0) {
            print(4, 24, "No parameters", 1);
        } else {
            /* Calculate visible range - only fetch values for items on screen */
            const maxVisible = Math.max(1, Math.floor((FOOTER_RULE_Y - LIST_TOP_Y) / LIST_LINE_HEIGHT));
            const halfVisible = Math.floor(maxVisible / 2);
            const visibleStart = Math.max(0, hierEditorSelectedIdx - halfVisible);
            const visibleEnd = Math.min(hierEditorParams.length, visibleStart + maxVisible + 1);

            /* Build items with labels and values */
            const items = hierEditorParams.map((param, idx) => {
                if (param && typeof param === "object" && param.isChild) {
                    return {
                        label: param.label,
                        value: "",
                        key: `child_${param.childIndex}`,
                        isChild: true,
                        childIndex: param.childIndex
                    };
                }
                /* Handle navigation params (params with level property) */
                if (param && typeof param === "object" && param.level) {
                    return {
                        label: `[${param.label || param.level}...]`,
                        value: "",
                        key: `nav_${param.level}`,
                        isNavigation: true,
                        targetLevel: param.level
                    };
                }

                /* Handle dynamic items (from items_param) */
                if (param && typeof param === "object" && param.isDynamicItem) {
                    return {
                        label: param.label,
                        value: "",
                        key: `item_${param.index}`,
                        isDynamicItem: true,
                        itemIndex: param.index
                    };
                }

                const key = typeof param === "string" ? param : param.key || param;

                /* Handle special swap module action */
                if (key === SWAP_MODULE_ACTION) {
                    return { label: "[Swap module...]", value: "", key, isAction: true };
                }

                const meta = getParamMetadata(key);
                const label = meta && meta.name ? meta.name : key.replace(/_/g, " ");
                let displayLabel = label;

                /* Only fetch param value if this item is visible on screen */
                let displayVal = "";
                if (idx >= visibleStart && idx < visibleEnd) {
                    const fullKey = buildHierarchyParamKey(key);
                    const usingStableEditVal = hierEditorEditMode &&
                                               hierEditorEditKey === fullKey && hierEditorEditValue !== null;
                    const val = usingStableEditVal ? String(hierEditorEditValue) : getHierarchyDisplayRawValue(hierEditorSlot, fullKey);
                    displayVal = val !== null ? formatHierDisplayValue(key, val) : "";
                    if (isHierarchyParamModulated(hierEditorSlot, fullKey)) {
                        displayLabel = `${label}~`;
                    }
                }
                return { label: displayLabel, value: displayVal, key };
            });

            drawMenuList({
                items,
                selectedIndex: hierEditorSelectedIdx,
                listArea: { topY: LIST_TOP_Y, bottomY: LIST_BOTTOM_CLEARANCE },
                getLabel: (item) => item.label,
                getValue: (item) => item.value,
                valueAlignRight: true,
                valueX: 72,  // Lower floor for non-selected rows to maximize label width before truncation
                getValueX: (val, floor) => Math.max(floor, SCREEN_WIDTH - text_width(val) - VALUE_RIGHT_CLEARANCE),
                editMode: hierEditorEditMode,
                scrollSelectedValue: true,
                prioritizeSelectedValue: true,
                selectedMinLabelChars: 6
            });
        }

        /* Footer hints */
        let hint = hierEditorEditMode ? {left: "Click: done", right: "Jog: adjust"} : {left: "Click: edit", right: "Jog: scroll"};
        if (!hierEditorEditMode && selectedMeta && selectedMeta.type === "string") {
            hint = { left: "Click: keyboard", right: "Jog: scroll" };
        } else if (!hierEditorEditMode && selectedMeta && selectedMeta.type === "canvas") {
            hint = { left: "Click: open", right: "Jog: scroll" };
        }
        drawFooter(hint);
    }
}

/* Change preset in component edit mode */
function changeComponentPreset(delta) {
    if (editComponentPresetCount <= 0) return;

    /* Calculate new preset with wrapping */
    let newPreset = editComponentPreset + delta;
    if (newPreset < 0) newPreset = editComponentPresetCount - 1;
    if (newPreset >= editComponentPresetCount) newPreset = 0;

    /* Apply the preset change */
    const prefix = editingComponentKey === "midiFx" ? "midi_fx1" : editingComponentKey;
    setSlotParam(selectedSlot, `${prefix}:preset`, String(newPreset));

    /* Update local state */
    editComponentPreset = newPreset;

    /* Fetch new preset name */
    editComponentPresetName = getSlotParam(selectedSlot, `${prefix}:preset_name`) || "";

    /* Announce preset change - name first for easier scrolling */
    const presetName = editComponentPresetName || `Preset ${editComponentPreset + 1}`;
    announce(`${presetName}, Preset ${editComponentPreset + 1} of ${editComponentPresetCount}`);
}


/* Get Master FX setting current value for display */
function getMasterFxSettingValue(setting) {
    /* Generic param-backed setting (Move FX volume/sends). Shown as a percentage. */
    if (setting.param) {
        const val = shadow_get_param(0, setting.param);
        if (val === null || val === undefined || val === "") return "0%";
        const num = parseFloat(val);
        return isNaN(num) ? val : `${Math.round(num * 100)}%`;
    }
    if (setting.key === "master_volume") {
        const val = shadow_get_param(0, activeFxBus.volumeKey);
        if (!val) return "100%";
        const num = parseFloat(val);
        return isNaN(num) ? val : `${Math.round(num * 100)}%`;
    }
    if (setting.key === "link_audio_routing") {
        const val = shadow_get_param(0, "master_fx:link_audio_routing");
        return (val === "1") ? "On" : "Off";
    }
    if (setting.key === "link_audio_publish") {
        const val = shadow_get_param(0, "master_fx:link_audio_publish");
        return (val === "1") ? "On" : "Off";
    }
    if (setting.key === "latency_comp_enabled") {
        const val = shadow_get_param(0, "master_fx:latency_comp_enabled");
        return (val === "1") ? "On" : "Off";
    }
    if (setting.key === "resample_bridge") {
        const modeRaw = shadow_get_param(0, "master_fx:resample_bridge");
        const mode = parseResampleBridgeMode(modeRaw);
        return RESAMPLE_BRIDGE_LABEL_BY_MODE[mode] || "Off";
    }
    if (setting.key === "overlay_knobs") {
        const mode = typeof overlay_knobs_get_mode === "function" ? overlay_knobs_get_mode() : 0;
        return ["+Shift", "+Jog Touch", "Off", "Native"][mode] || "+Shift";
    }
    if (setting.key === "param_view") {
        return paramViewGlobal === PARAM_VIEW_KNOBS ? "Knobs" : "List";
    }
    if (setting.key === "display_mirror") {
        return (typeof display_mirror_get === "function" && display_mirror_get()) ? "On" : "Off";
    }
    if (setting.key === "screen_reader_enabled") {
        return (typeof tts_get_enabled === "function" && tts_get_enabled()) ? "On" : "Off";
    }
    if (setting.key === "screen_reader_engine") {
        if (typeof tts_get_engine === "function") {
            const eng = tts_get_engine();
            return eng === "flite" ? "Flite" : "eSpeak-NG";
        }
        return "eSpeak-NG";
    }
    if (setting.key === "screen_reader_speed") {
        if (typeof tts_get_speed === "function") {
            return tts_get_speed().toFixed(1) + "x";
        }
        return "1.0x";
    }
    if (setting.key === "screen_reader_pitch") {
        if (typeof tts_get_pitch === "function") {
            return Math.round(tts_get_pitch()) + " Hz";
        }
        return "110 Hz";
    }
    if (setting.key === "screen_reader_volume") {
        if (typeof tts_get_volume === "function") {
            return tts_get_volume() + "%";
        }
        return "70%";
    }
    if (setting.key === "screen_reader_debounce") {
        if (typeof tts_get_debounce === "function") {
            return tts_get_debounce() + "ms";
        }
        return "300ms";
    }
    if (setting.key === "skipback_seconds") {
        const sec = typeof skipback_seconds_get === "function" ? skipback_seconds_get() : 30;
        if (sec >= 60) return (sec / 60) + "m";
        return sec + "s";
    }
    if (setting.key === "browser_preview") {
        return previewEnabled ? "On" : "Off";
    }
    if (setting.key === "pad_typing") {
        return padSelectGlobal ? "On" : "Off";
    }
    if (setting.key === "text_preview") {
        return textPreviewGlobal ? "On" : "Off";
    }
    if (setting.key === "filebrowser_enabled") {
        return filebrowserEnabled ? "On" : "Off";
    }
    if (setting.key === "midi_indicator_enabled") {
        return midiIndicatorEnabled ? "On" : "Off";
    }
    return "-";
}

/* Adjust Master FX setting value by delta */
function adjustMasterFxSetting(setting, delta) {
    if (setting.type === "action") return;

    /* Generic param-backed setting (Move FX volume/sends). */
    if (setting.param) {
        let val = parseFloat(shadow_get_param(0, setting.param) || "0");
        val += delta * setting.step;
        val = Math.max(setting.min, Math.min(setting.max, val));
        shadow_set_param(0, setting.param, val.toFixed(2));
        return;
    }

    if (setting.key === "master_volume") {
        let val = parseFloat(shadow_get_param(0, activeFxBus.volumeKey) || "1.0");
        val += delta * setting.step;
        val = Math.max(setting.min, Math.min(setting.max, val));
        shadow_set_param(0, activeFxBus.volumeKey, val.toFixed(2));
        return;
    }

    if (setting.key === "link_audio_routing") {
        const current = shadow_get_param(0, "master_fx:link_audio_routing");
        const newVal = (current === "1") ? "0" : "1";
        shadow_set_param(0, "master_fx:link_audio_routing", newVal);
        cachedLinkAudioRouting = (newVal === "1");
        saveMasterFxChainConfig();
        if (newVal === "1") warnIfLinkDisabled("Move->Schwung");
        return;
    }
    if (setting.key === "link_audio_publish") {
        const current = shadow_get_param(0, "master_fx:link_audio_publish");
        const newVal = (current === "1") ? "0" : "1";
        shadow_set_param(0, "master_fx:link_audio_publish", newVal);
        cachedLinkAudioPublish = (newVal === "1");
        saveMasterFxChainConfig();
        if (newVal === "1") warnIfLinkDisabled("Schwung->Link");
        return;
    }
    if (setting.key === "latency_comp_enabled") {
        const current = shadow_get_param(0, "master_fx:latency_comp_enabled");
        const newVal = (current === "1") ? "0" : "1";
        shadow_set_param(0, "master_fx:latency_comp_enabled", newVal);
        cachedLatencyCompEnabled = (newVal === "1");
        saveMasterFxChainConfig();
        return;
    }
    if (setting.key === "resample_bridge") {
        const current = parseResampleBridgeMode(shadow_get_param(0, "master_fx:resample_bridge"));
        const values = (Array.isArray(setting.values) && setting.values.length > 0)
            ? setting.values
            : RESAMPLE_BRIDGE_VALUES;
        let idx = values.indexOf(current);
        if (idx < 0) idx = 0;
        const nextIdx = (idx + (delta > 0 ? 1 : values.length - 1)) % values.length;
        shadow_set_param(0, "master_fx:resample_bridge", String(values[nextIdx]));
        cachedResampleBridgeMode = values[nextIdx];
        saveMasterFxChainConfig();
        if (values[nextIdx] === 2) {
            warningTitle = "Schwung Mix";
            warningLines = wrapText("Replaces Mic and Line-in with ME + Move Audio", 18);
            warningActive = true;
        }
        return;
    }
    if (setting.key === "param_view") {
        paramViewGlobal = (paramViewGlobal === PARAM_VIEW_KNOBS)
            ? PARAM_VIEW_LIST : PARAM_VIEW_KNOBS;
        saveParamViewConfig();
        announce(paramViewGlobal === PARAM_VIEW_KNOBS ? "Param View Knobs"
                                                      : "Param View List");
        return;
    }
    if (setting.key === "overlay_knobs" && typeof overlay_knobs_set_mode === "function") {
        const current = typeof overlay_knobs_get_mode === "function" ? overlay_knobs_get_mode() : 0;
        const count = setting.values.length;
        const next = ((current + (delta > 0 ? 1 : count - 1)) % count);
        overlay_knobs_set_mode(next);
        saveMasterFxChainConfig();
        return;
    }

    if (setting.key === "display_mirror" && typeof display_mirror_set === "function") {
        /* Toggle boolean */
        const current = typeof display_mirror_get === "function" ? display_mirror_get() : false;
        display_mirror_set(!current ? 1 : 0);
        return;
    }

    if (setting.key === "screen_reader_enabled" && typeof tts_set_enabled === "function") {
        /* Toggle boolean */
        const current = typeof tts_get_enabled === "function" ? tts_get_enabled() : true;
        tts_set_enabled(!current);
        return;
    }

    if (setting.key === "screen_reader_engine" && typeof tts_set_engine === "function") {
        const current = typeof tts_get_engine === "function" ? tts_get_engine() : "espeak";
        const values = setting.values;
        let idx = values.indexOf(current);
        if (idx < 0) idx = 0;
        const nextIdx = (idx + (delta > 0 ? 1 : values.length - 1)) % values.length;
        tts_set_engine(values[nextIdx]);
        return;
    }

    if (setting.key === "screen_reader_speed" && typeof tts_set_speed === "function") {
        let val = typeof tts_get_speed === "function" ? tts_get_speed() : 1.0;
        val += delta * setting.step;
        val = Math.max(setting.min, Math.min(setting.max, val));
        tts_set_speed(val);
        return;
    }

    if (setting.key === "screen_reader_pitch" && typeof tts_set_pitch === "function") {
        let val = typeof tts_get_pitch === "function" ? tts_get_pitch() : 110.0;
        val += delta * setting.step;
        val = Math.max(setting.min, Math.min(setting.max, val));
        tts_set_pitch(val);
        return;
    }

    if (setting.key === "screen_reader_volume" && typeof tts_set_volume === "function") {
        let val = typeof tts_get_volume === "function" ? tts_get_volume() : 70;
        val += delta * setting.step;
        val = Math.max(setting.min, Math.min(setting.max, val));
        tts_set_volume(Math.round(val));
        return;
    }

    if (setting.key === "screen_reader_debounce" && typeof tts_set_debounce === "function") {
        let val = typeof tts_get_debounce === "function" ? tts_get_debounce() : 300;
        val += delta * setting.step;
        val = Math.max(setting.min, Math.min(setting.max, val));
        tts_set_debounce(Math.round(val));
        return;
    }

    if (setting.key === "skipback_seconds") {
        if (typeof skipback_seconds_set !== "function") return;
        const current = typeof skipback_seconds_get === "function" ? skipback_seconds_get() : 30;
        const values = setting.values;
        let idx = values.indexOf(current);
        if (idx < 0) idx = 0;
        const nextIdx = (idx + (delta > 0 ? 1 : values.length - 1)) % values.length;
        skipback_seconds_set(values[nextIdx]);
        return;
    }

    if (setting.key === "browser_preview") {
        previewEnabled = !previewEnabled;
        if (!previewEnabled) previewStopIfPlaying();
        saveBrowserPreviewConfig();
        return;
    }

    if (setting.key === "pad_typing") {
        setPadSelectGlobal(!padSelectGlobal);
        savePadTypingConfig();
        return;
    }

    if (setting.key === "text_preview") {
        setTextPreviewGlobal(!textPreviewGlobal);
        saveTextPreviewConfig();
        return;
    }

    if (setting.key === "filebrowser_enabled") {
        filebrowserEnabled = !filebrowserEnabled;
        const flagPath = "/data/UserData/schwung/filebrowser_enabled";
        if (filebrowserEnabled) {
            host_write_file(flagPath, "1");
            /* Start filebrowser now */
            if (typeof host_system_cmd === "function") {
                host_system_cmd("sh -c '/data/UserData/schwung/bin/filebrowser --noauth --address 0.0.0.0 --port 404 --root /data/UserData --database /data/UserData/schwung/filebrowser.db --disableThumbnails --disablePreviewResize --disableExec --disableTypeDetectionByHeader >/dev/null 2>&1 &'");
            }
        } else {
            host_remove_dir(flagPath);
            /* Stop filebrowser now */
            if (typeof host_system_cmd === "function") {
                host_system_cmd("sh -c 'killall filebrowser 2>/dev/null'");
            }
        }
        saveFilebrowserConfig();
        warningTitle = "File Browser";
        warningLines = filebrowserEnabled
            ? wrapText("On. Access at http://move.local:404", 18)
            : ["Off."];
        warningActive = true;
        return;
    }

    if (setting.key === "midi_indicator_enabled") {
        midiIndicatorEnabled = !midiIndicatorEnabled;
        if (typeof midi_indicator_set === "function") {
            midi_indicator_set(midiIndicatorEnabled ? 1 : 0);
        }
        return;
    }
}

/* Update the focused slot in shared memory for knob CC routing */
function updateFocusedSlot(slot) {
    if (typeof shadow_set_focused_slot === "function") {
        shadow_set_focused_slot(slot);
    }

    /* Check for synth errors when selecting a chain slot (not Master FX) */
    if (slot >= 0 && slot < SHADOW_UI_SLOTS) {
        if (!warningShownForSlots.has(slot)) {
            const synthModule = getSlotParam(slot, "synth_module");
            if (synthModule && synthModule.length > 0) {
                /* Slot has a synth - check for errors */
                if (checkAndShowSynthError(slot)) {
                    warningShownForSlots.add(slot);
                    return;
                }
            }
        }

    }

    /* Check for Master FX errors when selecting the Master FX slot (slot 4) */
    if (slot === SHADOW_UI_SLOTS) {  /* Slot 4 = Master FX */
        for (let fx = 0; fx < 4; fx++) {
            if (warningShownForMasterFx.has(fx)) continue;
            const fxModule = getMasterFxParam(fx, "module");
            if (fxModule && fxModule.length > 0) {
                /* FX slot has a module loaded - check for errors */
                if (checkAndShowMasterFxError(fx)) {
                    warningShownForMasterFx.add(fx);
                    break;  /* Show one warning at a time */
                }
            }
        }
    }
}

function handleJog(delta) {
    hideOverlay();
    switch (view) {
        case VIEWS.MASTER_FX:
            if (masterShowingNamePreview) {
                /* Navigate Edit/OK */
                masterNamePreviewIndex = masterNamePreviewIndex === 0 ? 1 : 0;
                announceSavePreview(masterPendingSaveName, masterNamePreviewIndex, false);
            } else if (masterConfirmingOverwrite || masterConfirmingDelete) {
                /* Navigate No/Yes */
                masterConfirmIndex = masterConfirmIndex === 0 ? 1 : 0;
                announce(masterConfirmIndex === 0 ? "No" : "Yes");
            } else if (helpDetailScrollState) {
                handleScrollableTextJog(helpDetailScrollState, delta);
            } else if (helpNavStack.length > 0) {
                const frame = helpNavStack[helpNavStack.length - 1];
                frame.selectedIndex = Math.max(0, Math.min(frame.items.length - 1, frame.selectedIndex + delta));
                announce(frame.items[frame.selectedIndex].title);
            } else if (inMasterPresetPicker) {
                /* Navigate preset picker */
                const totalItems = 1 + masterPresets.length;  /* [New] + presets */
                selectedMasterPresetIndex = Math.max(0, Math.min(totalItems - 1, selectedMasterPresetIndex + delta));
                const presetName = selectedMasterPresetIndex === 0 ? "[New]" : masterPresets[selectedMasterPresetIndex - 1];
                announceMenuItem("Preset", presetName);
            } else if (inMasterFxSettingsMenu) {
                /* Navigate settings menu */
                const items = getMasterFxSettingsItems();
                if (editingMasterFxSetting) {
                    /* Adjust value */
                    const item = items[selectedMasterFxSetting];
                    if (item.type === "float" || item.type === "int" || item.type === "bool" || item.type === "enum") {
                        adjustMasterFxSetting(item, delta);
                        const newVal = getMasterFxSettingValue(item);
                        announceParameter(item.label, newVal);
                    }
                } else {
                    selectedMasterFxSetting = Math.max(0, Math.min(items.length - 1, selectedMasterFxSetting + delta));
                    const item = items[selectedMasterFxSetting];
                    const value = getMasterFxSettingValue(item);
                    announceMenuItem(item.label, value);
                }
            } else if (selectingMasterFxModule) {
                /* Navigate module list */
                selectedMasterFxModuleIndex = Math.max(0, Math.min(MASTER_FX_OPTIONS.length - 1, selectedMasterFxModuleIndex + delta));
                const module = MASTER_FX_OPTIONS[selectedMasterFxModuleIndex];
                announceMenuItem("Module", module.name);
            } else {
                /* Navigate chain components (-1 = preset selection, like instrument slots)
                 * Preset picker is only accessible via click, not scroll.
                 * Buses with a preset store (master + Move FX) reach the -1 column. */
                const minComp = activeFxBus.presetCountKey ? -1 : 0;
                selectedMasterFxComponent = Math.max(minComp, Math.min(activeFxBus.components.length - 1, selectedMasterFxComponent + delta));
                if (selectedMasterFxComponent === -1) {
                    announce("Preset Selection");
                } else {
                    const comp = activeFxBus.components[selectedMasterFxComponent];
                    const compKey = comp.key;
                    const moduleName = masterFxConfig?.[compKey]?.module || "Empty";
                    announceMenuItem(comp.label, moduleName);
                }
            }
            break;
        case VIEWS.FX_BUS_PICKER:
            fxBusPickerIndex = Math.max(0, Math.min(2 + MOVE_FX_SLOTS_JS, fxBusPickerIndex + delta));
            break;
        case VIEWS.PATCHES:
            handlePatchesJog(delta);
            break;
        case VIEWS.PATCH_DETAIL:
            handlePatchDetailJog(delta);
            break;
        case VIEWS.COMPONENT_PARAMS:
            handleComponentParamsJog(delta);
            break;
        case VIEWS.PRESETS:
            handlePresetsJog(delta);
            break;
        case VIEWS.PRESET_DETAIL:
            handlePresetDetailJog(delta);
            break;
        case VIEWS.CHAIN_EDIT:
            /* Navigate horizontally through chain components (-1 = chain/patch selection) */
            selectedChainComponent = Math.max(-1, Math.min(CHAIN_COMPONENTS.length - 1, selectedChainComponent + delta));
            lastChainComponent[selectedSlot] = selectedChainComponent;
            /* Announce component */
            if (selectedChainComponent === -1) {
                announce("Patch Selection");
            } else {
                const comp = CHAIN_COMPONENTS[selectedChainComponent];
                const compKey = comp.key;
                const moduleName = chainConfigs[selectedSlot]?.[compKey]?.module || "Empty";
                announceMenuItem(comp.label, moduleName);
            }
            break;
        case VIEWS.COMPONENT_SELECT:
            /* Navigate available modules list */
            selectedModuleIndex = Math.max(0, Math.min(availableModules.length - 1, selectedModuleIndex + delta));
            if (availableModules.length > 0) {
                const mod = availableModules[selectedModuleIndex];
                announceMenuItem("Module", mod.name || mod.id || "Unknown");
            }
            break;
        case VIEWS.CHAIN_SETTINGS:
            if (showingNamePreview) {
                namePreviewIndex = namePreviewIndex === 0 ? 1 : 0;
                announceSavePreview(pendingSaveName, namePreviewIndex, false);
            } else if (confirmingOverwrite || confirmingDelete) {
                confirmIndex = confirmIndex === 0 ? 1 : 0;
                announce(confirmIndex === 0 ? "No" : "Yes");
            } else if (editingChainSettingValue) {
                const items = getChainSettingsItems(selectedSlot);
                const setting = items[selectedChainSetting];
                adjustChainSetting(selectedSlot, setting, delta);
                /* Announce new value */
                const newVal = getChainSettingValue(selectedSlot, setting);
                announceParameter(setting.label, newVal);
            } else {
                const items = getChainSettingsItems(selectedSlot);
                selectedChainSetting = Math.max(0, Math.min(items.length - 1, selectedChainSetting + delta));
                /* Announce selected setting */
                const setting = items[selectedChainSetting];
                const val = getChainSettingValue(selectedSlot, setting);
                announceMenuItem(setting.label, val);
            }
            break;
        case VIEWS.COMPONENT_EDIT:
            /* Jog changes preset */
            changeComponentPreset(delta);
            break;
        case VIEWS.HIERARCHY_EDITOR:
            if (hierEditorIsPresetLevel && !hierEditorPresetEditMode) {
                /* Browse presets */
                changeHierPreset(delta);
                /* Announcement happens in changeHierPreset */
            } else if (hierEditorEditMode) {
                /* Adjust selected param value */
                adjustHierSelectedParam(delta);
                /* Fetch fresh value and announce it */
                if (hierEditorParams.length > 0 && hierEditorSelectedIdx >= 0 && hierEditorSelectedIdx < hierEditorParams.length) {
                    const param = hierEditorParams[hierEditorSelectedIdx];
                    const key = typeof param === "string" ? param : param.key || param;
                    const fullKey = buildHierarchyParamKey(key);
                    const freshVal = (hierEditorEditKey === fullKey && hierEditorEditValue !== null)
                        ? String(hierEditorEditValue)
                        : getHierarchyDisplayRawValue(hierEditorSlot, fullKey);
                    const displayVal = freshVal !== null ? formatHierDisplayValue(key, freshVal) : "";
                    const modSuffix = isHierarchyParamModulated(hierEditorSlot, fullKey) ? "~" : "";
                    announceParameter((param.label || key) + modSuffix, displayVal);
                }
            } else {
                /* Scroll param list (includes preset edit mode) */
                hierEditorSelectedIdx = Math.max(0, Math.min(hierEditorParams.length - 1, hierEditorSelectedIdx + delta));
                /* Announce selected parameter */
                if (hierEditorParams.length > 0 && hierEditorSelectedIdx >= 0 && hierEditorSelectedIdx < hierEditorParams.length) {
                    const param = hierEditorParams[hierEditorSelectedIdx];
                    const key = typeof param === "string" ? param : (param && param.key ? param.key : "");
                    const label = (param && typeof param === "object" && param.label) ? param.label : key;
                    if (typeof key !== "string" || key.startsWith("nav_") || key.startsWith("item_") || key === SWAP_MODULE_ACTION) {
                        announceMenuItem(label || param.key, param.value || "");
                    } else {
                        let value = "";
                        if (key) {
                            const fullKey = buildHierarchyParamKey(key);
                            const val = getHierarchyDisplayRawValue(hierEditorSlot, fullKey);
                            value = val !== null ? formatHierDisplayValue(key, val) : "";
                            const modSuffix = isHierarchyParamModulated(hierEditorSlot, fullKey) ? "~" : "";
                            announceMenuItem((label || key) + modSuffix, value);
                        } else {
                            announceMenuItem(label || "Param", "");
                        }
                    }
                }
            }
            break;
        case VIEWS.CANVAS:
            /* Canvas animation is autonomous; jog is forwarded via onMidi hook. */
            break;
        case VIEWS.FILEPATH_BROWSER:
            filepathBrowserJog(delta);
            break;
        case VIEWS.KNOB_EDITOR:
            /* Navigate knob list (8 knobs) */
            knobEditorIndex = Math.max(0, Math.min(NUM_KNOBS - 1, knobEditorIndex + delta));
            /* Announce knob and current assignment */
            const knobNum = knobEditorIndex + 1;
            const assignment = knobEditorAssignments[knobEditorIndex];
            const assignLabel = assignment ? `${assignment.target}: ${assignment.label}` : "Unassigned";
            announceMenuItem(`Knob ${knobNum}`, assignLabel);
            break;
        case VIEWS.KNOB_PARAM_PICKER:
            if (knobParamPickerFolder === null) {
                /* Navigate targets list */
                const targets = getKnobTargets(knobEditorSlot);
                knobParamPickerIndex = Math.max(0, Math.min(targets.length - 1, knobParamPickerIndex + delta));
                if (targets.length > 0) {
                    const t = targets[knobParamPickerIndex];
                    announceMenuItem("Target", t.label || t.id || "None");
                }
            } else {
                /* Navigate params list */
                knobParamPickerIndex = Math.max(0, Math.min(knobParamPickerParams.length - 1, knobParamPickerIndex + delta));
                if (knobParamPickerParams.length > 0) {
                    const kp = knobParamPickerParams[knobParamPickerIndex];
                    announceMenuItem("Param", kp.label || kp.key || "Unknown");
                }
            }
            break;
        case VIEWS.DYNAMIC_PARAM_PICKER:
            if (dynamicPickerMode === "param") {
                dynamicPickerIndex = Math.max(0, Math.min(dynamicPickerParams.length - 1, dynamicPickerIndex + delta));
                if (dynamicPickerParams.length > 0) {
                    const paramItem = dynamicPickerParams[dynamicPickerIndex];
                    announceMenuItem("Param", paramItem.label || paramItem.key || "");
                }
            } else {
                dynamicPickerIndex = Math.max(0, Math.min(dynamicPickerTargets.length - 1, dynamicPickerIndex + delta));
                if (dynamicPickerTargets.length > 0) {
                    const targetItem = dynamicPickerTargets[dynamicPickerIndex];
                    announceMenuItem("Target", targetItem.label || targetItem.id || "");
                }
            }
            break;
        case VIEWS.TOOLS: {
            /* Skip divider rows when moving the cursor. */
            const step = delta > 0 ? 1 : -1;
            let remaining = Math.abs(delta);
            let idx = toolsMenuIndex;
            while (remaining > 0) {
                let next = idx + step;
                while (next >= 0 && next < toolModules.length && toolModules[next]?.type === 'divider') {
                    next += step;
                }
                if (next < 0 || next >= toolModules.length) break;
                idx = next;
                remaining--;
            }
            toolsMenuIndex = idx;
            if (toolModules.length > 0 && toolModules[toolsMenuIndex]?.type !== 'divider') {
                const item = toolModules[toolsMenuIndex];
                announce(item.suspended ? (item.name + ", suspended") : item.name);
            }
            break;
        }
        case VIEWS.TOOL_FILE_BROWSER:
            toolBrowserNavigate(delta);
            break;
        case VIEWS.TOOL_SET_PICKER:
            toolSetPickerNavigate(delta);
            break;
        case VIEWS.TOOL_ENGINE_SELECT:
            toolEngineNavigate(delta);
            break;
        case VIEWS.TOOL_STEM_REVIEW: {
            const maxIdx = toolStemFiles.length; // 0=Save All, 1..N=stems
            toolStemReviewIndex = Math.max(0, Math.min(maxIdx, toolStemReviewIndex + delta));
            if (toolStemReviewIndex === 0) {
                wavPlayerStop();
                const kc = toolStemKept.filter(k => k).length;
                if (kc === 0) announce("Cancel");
                else if (kc === toolStemFiles.length) announce("Save All");
                else announce("Save " + kc + " stems");
            } else {
                /* Preview the highlighted stem */
                wavPlayerPlay(toolOutputDir + "/" + toolStemFiles[toolStemReviewIndex - 1]);
                const name = toolStemFiles[toolStemReviewIndex - 1].replace(/\.wav$/i, "");
                const kept = toolStemKept[toolStemReviewIndex - 1];
                announce(name + (kept ? ", selected" : ", deselected"));
            }
            break;
        }
        case VIEWS.LFO_EDIT: {
            const items = getLfoItems();
            if (editingLfoValue) {
                const item = items[selectedLfoItem];
                adjustLfoParam(item, delta);
                const newVal = getLfoDisplayValue(item);
                announceParameter(item.label, newVal);
            } else {
                selectedLfoItem = Math.max(0, Math.min(items.length - 1, selectedLfoItem + delta));
                const item = items[selectedLfoItem];
                const val = getLfoDisplayValue(item);
                announceMenuItem(item.label, val);
            }
            break;
        }
        case VIEWS.LFO_TARGET_COMPONENT:
            selectedLfoTargetComp = Math.max(0, Math.min(lfoTargetComponents.length - 1, selectedLfoTargetComp + delta));
            if (lfoTargetComponents.length > 0) {
                announceMenuItem(lfoTargetComponents[selectedLfoTargetComp].label);
            }
            break;
        case VIEWS.LFO_TARGET_PARAM:
            selectedLfoTargetParam = Math.max(0, Math.min(lfoTargetParams.length - 1, selectedLfoTargetParam + delta));
            if (lfoTargetParams.length > 0) {
                announceMenuItem(lfoTargetParams[selectedLfoTargetParam].label);
            }
            break;
        case VIEWS.OVERTAKE_MODULE:
            /* Overtake module handles its own jog input */
            break;
        case VIEWS.GLOBAL_SETTINGS:
            if (helpDetailScrollState) {
                handleScrollableTextJog(helpDetailScrollState, delta);
            } else if (helpNavStack.length > 0) {
                const frame = helpNavStack[helpNavStack.length - 1];
                frame.selectedIndex = Math.max(0, Math.min(frame.items.length - 1, frame.selectedIndex + delta));
                announce(frame.items[frame.selectedIndex].title);
            } else if (globalSettingsInSection) {
                const section = GLOBAL_SETTINGS_SECTIONS[globalSettingsSectionIndex];
                if (globalSettingsEditing) {
                    /* Adjust value with jog */
                    const item = section.items[globalSettingsItemIndex];
                    adjustMasterFxSetting(item, delta);
                    const newVal = getMasterFxSettingValue(item);
                    announceParameter(item.label, newVal);
                } else {
                    /* Navigate items within section */
                    globalSettingsItemIndex = Math.max(0, Math.min(section.items.length - 1, globalSettingsItemIndex + delta));
                    const item = section.items[globalSettingsItemIndex];
                    const value = item.type === "action" ? "" : getMasterFxSettingValue(item);
                    announceMenuItem(item.label, value);
                }
            } else {
                /* Navigate sections at top level */
                globalSettingsSectionIndex = Math.max(0, Math.min(GLOBAL_SETTINGS_SECTIONS.length - 1, globalSettingsSectionIndex + delta));
                announce(GLOBAL_SETTINGS_SECTIONS[globalSettingsSectionIndex].label);
            }
            break;
    }
    needsRedraw = true;
}

function handleSelect() {
    debugLog("handleSelect called, view=" + view);
    hideOverlay();
    switch (view) {
        case VIEWS.MASTER_FX:
            if (masterShowingNamePreview) {
                /* Name preview: Edit or OK */
                if (masterNamePreviewIndex === 0) {
                    /* Edit - open keyboard */
                    masterShowingNamePreview = false;
                    const savedName = masterPendingSaveName;
                    openTextEntry({
                        title: "Save As",
                        initialText: savedName,
                        onAnnounce: announce,
                        onConfirm: (newName) => {
                            masterPendingSaveName = newName;
                            masterShowingNamePreview = true;
                            masterNamePreviewIndex = 1;
                            announceSavePreview(masterPendingSaveName, masterNamePreviewIndex);
                            needsRedraw = true;
                        },
                        onCancel: () => {
                            masterShowingNamePreview = true;
                            announceSavePreview(masterPendingSaveName, masterNamePreviewIndex);
                            needsRedraw = true;
                        }
                    });
                } else {
                    /* OK - proceed with save (check for conflicts) */
                    masterShowingNamePreview = false;
                    const existingIdx = findMasterPresetByName(masterPendingSaveName);
                    if (existingIdx >= 0 && existingIdx !== masterOverwriteTargetIndex) {
                        /* Name conflict */
                        masterOverwriteTargetIndex = existingIdx;
                        masterConfirmingOverwrite = true;
                        masterConfirmIndex = 0;
                    } else {
                        doSaveMasterPreset(masterPendingSaveName);
                    }
                }
                needsRedraw = true;
                break;
            }
            if (masterConfirmingOverwrite) {
                /* Overwrite confirmation: No or Yes */
                if (masterConfirmIndex === 0) {
                    /* No - return to name preview */
                    masterConfirmingOverwrite = false;
                    if (masterOverwriteFromKeyboard) {
                        masterShowingNamePreview = true;
                        masterNamePreviewIndex = 0;
                        announceSavePreview(masterPendingSaveName, masterNamePreviewIndex);
                    }
                    /* If not from keyboard, just return to settings menu */
                } else {
                    /* Yes - overwrite */
                    doSaveMasterPreset(masterPendingSaveName);
                }
                needsRedraw = true;
                break;
            }
            if (masterConfirmingDelete) {
                /* Delete confirmation: No or Yes */
                if (masterConfirmIndex === 0) {
                    /* No - return to settings */
                    masterConfirmingDelete = false;
                } else {
                    /* Yes - delete */
                    doDeleteMasterPreset();
                }
                needsRedraw = true;
                break;
            }
            if (inMasterPresetPicker) {
                /* Preset picker click */
                if (selectedMasterPresetIndex === 0) {
                    /* [New] - clear master FX and exit picker */
                    clearMasterFx();
                    currentMasterPresetName = "";
                    exitMasterPresetPicker();
                } else {
                    /* Load selected preset */
                    const preset = masterPresets[selectedMasterPresetIndex - 1];
                    loadMasterPreset(preset.index, preset.name);
                    exitMasterPresetPicker();
                }
            } else if (helpDetailScrollState) {
                if (isActionSelected(helpDetailScrollState)) {
                    helpDetailScrollState = null;
                    needsRedraw = true;
                    const frame = helpNavStack[helpNavStack.length - 1];
                    announce(frame.title + ", " + frame.items[frame.selectedIndex].title);
                }
            } else if (helpNavStack.length > 0) {
                const frame = helpNavStack[helpNavStack.length - 1];
                const item = frame.items[frame.selectedIndex];
                if (item.children && item.children.length > 0) {
                    /* Branch node - push children onto stack */
                    helpNavStack.push({ items: item.children, selectedIndex: 0, title: item.title });
                    needsRedraw = true;
                    announce(item.title + ", " + item.children[0].title);
                } else if (item.lines && item.lines.length > 0) {
                    /* Leaf node - show scrollable text */
                    helpDetailScrollState = createScrollableText({
                        lines: item.lines,
                        actionLabel: "Back",
                        visibleLines: 4,
                        onActionSelected: (label) => announce(label)
                    });
                    needsRedraw = true;
                    announce(item.title + ". " + item.lines.join(". "));
                }
            } else if (inMasterFxSettingsMenu) {
                /* Settings menu click */
                const items = getMasterFxSettingsItems();
                const item = items[selectedMasterFxSetting];
                if (item.type === "action") {
                    handleMasterFxSettingsAction(item.key);
                } else if (item.type === "bool" || item.type === "enum") {
                    /* Toggle/cycle value immediately */
                    adjustMasterFxSetting(item, 1);
                    const newVal = getMasterFxSettingValue(item);
                    announceParameter(item.label, newVal);
                } else if (item.type === "float" || item.type === "int") {
                    /* Toggle value editing */
                    editingMasterFxSetting = !editingMasterFxSetting;
                }
                needsRedraw = true;
            } else if (selectingMasterFxModule) {
                /* Apply module selection */
                applyMasterFxModuleSelection();
            } else if (selectedMasterFxComponent === -1) {
                /* Preset selected - enter preset picker */
                enterMasterPresetPicker();
            } else {
                const selectedComp = activeFxBus.components[selectedMasterFxComponent];
                if (selectedComp.key === "settings") {
                    /* Enter settings submenu */
                    inMasterFxSettingsMenu = true;
                    selectedMasterFxSetting = 0;
                    editingMasterFxSetting = false;
                    needsRedraw = true;
                    /* Announce menu title + initial selection */
                    const items = getMasterFxSettingsItems();
                    if (items.length > 0) {
                        const item = items[0];
                        const value = getMasterFxSettingValue(item);
                        announce(`${activeFxBus.title} Settings, ${item.label}: ${value}`);
                    }
                } else {
                    /* FX slot - check if module is loaded with hierarchy */
                    const moduleData = masterFxConfig[selectedComp.key];

                    /* Mute+JogClick: toggle bypass on a populated slot */
                    if (hostMuteHeld && moduleData && moduleData.module) {
                        const fullKey = activeFxBus.paramPrefix + selectedComp.key + ":bypassed";
                        const cur = parseInt(shadow_get_param(0, fullKey) || "0", 10);
                        const next = cur ? 0 : 1;
                        shadow_set_param(0, fullKey, String(next));
                        announce(next ? `${selectedComp.label} bypassed` : `${selectedComp.label} active`);
                        needsRedraw = true;
                        break;
                    }

                    if (moduleData && moduleData.module) {
                        /* Module is loaded - open the param editor. Sends use the
                         * dedicated send hierarchy editor; Move FX its own;
                         * master uses its own. */
                        if (activeFxBus.isMoveFx) {
                            const hierarchy = getMasterFxHierarchy(selectedMasterFxComponent);
                            if (hierarchy) {
                                enterMoveFxHierarchyEditor(activeFxBus.moveSlot, selectedMasterFxComponent);
                            } else {
                                enterMasterFxModuleSelect(selectedMasterFxComponent);
                            }
                        } else if (activeFxBus.id === "master") {
                            const hierarchy = getMasterFxHierarchy(selectedMasterFxComponent);
                            if (hierarchy) {
                                enterMasterFxHierarchyEditor(selectedMasterFxComponent);
                            } else {
                                enterMasterFxModuleSelect(selectedMasterFxComponent);
                            }
                        } else {
                            const busIdx = (activeFxBus.id === "sendB") ? 1 : 0;
                            /* Mirror master exactly: use the PARSED hierarchy (getMasterFxHierarchy
                             * is activeFxBus-relative, so it reads this send slot). A module whose
                             * ui_hierarchy is empty/invalid (e.g. dissolver) parses to null → fall
                             * back to the module browser instead of a silent no-op. */
                            const hierarchy = getMasterFxHierarchy(selectedMasterFxComponent);
                            if (hierarchy) {
                                enterSendFxHierarchyEditor(busIdx, selectedMasterFxComponent);
                            } else {
                                enterMasterFxModuleSelect(selectedMasterFxComponent);
                            }
                        }
                    } else {
                        /* No module loaded - enter module selection */
                        enterMasterFxModuleSelect(selectedMasterFxComponent);
                    }
                }
            }
            break;
        case VIEWS.FX_BUS_PICKER:
            if (fxBusPickerIndex === 0) {
                enterFxBusEditor("master");
            } else if (fxBusPickerIndex === 1 || fxBusPickerIndex === 2) {
                enterFxBusEditor(fxBusPickerIndex === 1 ? "sendA" : "sendB");
            } else {
                /* 3..(2+MOVE_FX_SLOTS_JS) → Move FX 1..N */
                /* Always opens directly: a Move track is unconditionally its
                 * own bus now, so there is nothing to confirm peeling from. */
                const ms = fxBusPickerIndex - 3;   /* 0-based Move slot/track */
                enterFxBusEditor("moveFx" + (ms + 1));
            }
            break;
        case VIEWS.PATCHES:
            handlePatchesSelect();
            break;
        case VIEWS.PATCH_DETAIL:
            handlePatchDetailSelect();
            break;
        case VIEWS.COMPONENT_PARAMS:
            handleComponentParamsSelect();
            break;
        case VIEWS.PRESETS:
            handlePresetsSelect();
            break;
        case VIEWS.PRESET_DETAIL:
            handlePresetDetailSelect();
            break;
        case VIEWS.CHAIN_EDIT:
            if (selectedChainComponent === -1) {
                /* Chain selected - open patch browser */
                enterPatchBrowser(selectedSlot);
            } else if (selectedChainComponent === CHAIN_COMPONENTS.length - 1) {
                /* Settings selected - go to chain settings */
                enterChainSettings(selectedSlot);
            } else {
                /* Component selected - check if populated or empty */
                const comp = CHAIN_COMPONENTS[selectedChainComponent];
                const cfg = chainConfigs[selectedSlot];
                const moduleData = cfg && cfg[comp.key];

                /* Mute+JogClick: toggle bypass on a populated module */
                if (hostMuteHeld && moduleData && moduleData.module) {
                    const dspPrefix = comp.key === "midiFx" ? "midi_fx1" : comp.key;
                    const key = `${dspPrefix}:bypassed`;
                    const cur = parseInt(getSlotParam(selectedSlot, key) || "0", 10);
                    const next = cur ? 0 : 1;
                    setSlotParam(selectedSlot, key, String(next));
                    announce(next ? `${comp.label} bypassed` : `${comp.label} active`);
                    needsRedraw = true;
                    break;
                }

                debugLog(`CHAIN_EDIT select: slot=${selectedSlot}, comp=${comp?.key}, moduleData=${JSON.stringify(moduleData)}`);

                if (moduleData && moduleData.module) {
                    /* Populated - enter component details (hierarchy editor) */
                    debugLog(`Entering component edit for ${moduleData.module}`);
                    enterComponentEdit(selectedSlot, comp.key);
                } else {
                    /* Empty - enter module selection */
                    debugLog(`Entering component select (empty slot)`);
                    enterComponentSelect(selectedSlot, selectedChainComponent);
                }
            }
            break;
        case VIEWS.COMPONENT_SELECT:
            /* Apply selected module to the component */
            if (availableModules.length > 0) {
                const selMod = availableModules[selectedModuleIndex];
                announce(`Loading ${selMod.name || selMod.id || "module"}`);
            }
            applyComponentSelection();
            break;
        case VIEWS.STORE_PICKER_RESULT:
            handleStorePickerResultSelect();
            break;
        case VIEWS.CHAIN_SETTINGS:
            {
                if (showingNamePreview) {
                    if (namePreviewIndex === 0) {
                        /* Edit - open keyboard to edit name */
                        showingNamePreview = false;
                        const savedName = pendingSaveName;
                        openTextEntry({
                            title: "Save As",
                            initialText: savedName,
                            onAnnounce: announce,
                            onConfirm: (newName) => {
                                pendingSaveName = newName;
                                /* Return to name preview with edited name */
                                showingNamePreview = true;
                                namePreviewIndex = 1;  /* Default to OK */
                                announceSavePreview(pendingSaveName, namePreviewIndex);
                                needsRedraw = true;
                            },
                            onCancel: () => {
                                /* Return to name preview unchanged */
                                showingNamePreview = true;
                                announceSavePreview(pendingSaveName, namePreviewIndex);
                                needsRedraw = true;
                            }
                        });
                    } else {
                        /* OK - proceed with save (check for conflicts) */
                        showingNamePreview = false;
                        overwriteTargetIndex = -1;
                        const existingIdx = findPatchByName(pendingSaveName);
                        if (existingIdx >= 0) {
                            /* Name exists - ask to overwrite */
                            overwriteTargetIndex = existingIdx;
                            confirmingOverwrite = true;
                            confirmIndex = 0;
                            announce(`Overwrite ${pendingSaveName}?`);
                        } else {
                            /* No conflict - save directly */
                            doSavePreset(selectedSlot, pendingSaveName);
                        }
                    }
                    needsRedraw = true;
                    break;
                }
                if (confirmingOverwrite) {
                    if (confirmIndex === 0) {
                        /* No - behavior depends on how we got here */
                        confirmingOverwrite = false;
                        if (overwriteFromKeyboard) {
                            /* Came from Save/Save As flow - return to name preview */
                            showingNamePreview = true;
                            namePreviewIndex = 0;  /* Default to Edit so they can change the name */
                            announceSavePreview(pendingSaveName, namePreviewIndex);
                        } else {
                            /* Direct Save on existing - just return to settings */
                            pendingSaveName = "";
                            overwriteTargetIndex = -1;
                        }
                    } else {
                        /* Yes - save */
                        doSavePreset(selectedSlot, pendingSaveName);
                    }
                    needsRedraw = true;
                    break;
                }
                if (confirmingDelete) {
                    if (confirmIndex === 0) {
                        /* No - cancel */
                        confirmingDelete = false;
                    } else {
                        /* Yes - delete */
                        doDeletePreset(selectedSlot);
                    }
                    needsRedraw = true;
                    break;
                }
                const items = getChainSettingsItems(selectedSlot);
                const setting = items[selectedChainSetting];
                if (setting.type === "action") {
                    if (setting.key === "knobs") {
                        enterKnobEditor(selectedSlot);
                    } else if (setting.key === "save") {
                        /* Start save flow */
                        const currentName = slots[selectedSlot] ? slots[selectedSlot].name : "";
                        if (!currentName || currentName === "" || currentName === "Untitled") {
                            /* New - show name preview with Edit/OK */
                            pendingSaveName = generateSlotPresetName(selectedSlot);
                            showingNamePreview = true;
                            namePreviewIndex = 1;  /* Default to OK */
                            overwriteFromKeyboard = true;  /* Will use keyboard if Edit is selected */
                            announceSavePreview(pendingSaveName, namePreviewIndex);
                            needsRedraw = true;
                        } else {
                            /* Existing - confirm overwrite (no keyboard needed) */
                            pendingSaveName = currentName;
                            overwriteTargetIndex = findPatchByName(currentName);
                            confirmingOverwrite = true;
                            overwriteFromKeyboard = false;  /* Direct save, no keyboard */
                            confirmIndex = 0;
                            needsRedraw = true;
                        }
                    } else if (setting.key === "save_as") {
                        /* Save As - show name preview with Edit/OK */
                        const currentName = slots[selectedSlot] ? slots[selectedSlot].name : "";
                        pendingSaveName = currentName && currentName !== "" && currentName !== "Untitled"
                            ? currentName
                            : generateSlotPresetName(selectedSlot);
                        showingNamePreview = true;
                        namePreviewIndex = 1;  /* Default to OK */
                        overwriteFromKeyboard = true;  /* Will use keyboard if Edit is selected */
                        announceSavePreview(pendingSaveName, namePreviewIndex);
                        needsRedraw = true;
                    } else if (setting.key === "lfo1" || setting.key === "lfo2") {
                        const lfoIdx = (setting.key === "lfo1") ? 0 : 1;
                        enterSlotLfoEditor(selectedSlot, lfoIdx);
                    } else if (setting.key === "delete") {
                        if (isExistingPreset(selectedSlot)) {
                            confirmingDelete = true;
                            confirmIndex = 0;
                            const patchName = slots[selectedSlot]?.name || "patch";
                            announce(`Delete ${patchName}?`);
                            needsRedraw = true;
                        }
                    }
                } else {
                    editingChainSettingValue = !editingChainSettingValue;
                }
            }
            break;
        case VIEWS.HIERARCHY_EDITOR:
            /* Check for mode selection (hierEditorLevel is null when modes exist) */
            if (!hierEditorLevel && hierEditorHierarchy.modes) {
                /* Select mode and navigate into it */
                const selectedMode = hierEditorParams[hierEditorSelectedIdx];
                /* An injected editable row can sit among the modes. For a
                 * modes-based hierarchy the mode list IS the module's root, and
                 * isTopLevel is false at every level below it, so this is the
                 * only screen such a module could carry the row on — it has to
                 * be editable here, not just drawn. Handle it as a param before
                 * the mode branches, which only understand strings. */
                if (selectedMode && typeof selectedMode === "object" &&
                    isSlotScopedParamKey(selectedMode.key)) {
                    if (!hierEditorEditMode) {
                        if (beginHierarchyParamEdit(selectedMode.key)) hierEditorEditMode = true;
                    } else {
                        hierEditorEditMode = false;
                        resetHierarchyEditState();
                    }
                    invalidateKnobContextCache();
                    needsRedraw = true;
                } else if (selectedMode === SWAP_MODULE_ACTION) {
                    const compIndex = CHAIN_COMPONENTS.findIndex(c => c.key === hierEditorComponent);
                    const slotToSwap = hierEditorSlot;
                    if (compIndex >= 0) {
                        exitHierarchyEditor();
                        enterComponentSelect(slotToSwap, compIndex);
                    }
                } else if (selectedMode && hierEditorHierarchy.levels[selectedMode]) {
                    /* If hierarchy specifies mode_param, set it to the mode index */
                    if (hierEditorHierarchy.mode_param) {
                        const modeIndex = hierEditorHierarchy.modes.indexOf(selectedMode);
                        if (modeIndex >= 0) {
                            const modePrefix = getComponentParamPrefix(hierEditorComponent);
                            setSlotParam(hierEditorSlot, `${modePrefix}:${hierEditorHierarchy.mode_param}`, String(modeIndex));
                        }
                    }
                    hierEditorPath.push("Mode");
                    hierEditorLevel = selectedMode;
                    hierEditorSelectedIdx = 0;
                    loadHierarchyLevel();
                }
            } else if (hierEditorIsPresetLevel && !hierEditorPresetEditMode) {
                /* On preset browser - drill into children or enter edit mode */
                const levelDef = hierEditorHierarchy.levels[hierEditorLevel];
                if (levelDef && levelDef.children) {
                    /* Push current level onto path and enter children level */
                    hierEditorPath.push(hierEditorPresetName || `Preset ${hierEditorPresetIndex + 1}`);
                    hierEditorChildIndex = -1;
                    hierEditorChildCount = levelDef.child_count || 0;
                    hierEditorChildLabel = levelDef.child_label || "Child";
                    hierEditorLevel = levelDef.children;
                    hierEditorSelectedIdx = 0;
                    loadHierarchyLevel();
                    invalidateKnobContextCache();
                } else {
                    /* No children - enter preset edit mode to show params/swap */
                    hierEditorPresetEditMode = true;
                    hierEditorSelectedIdx = 0;
                    /* Re-fetch chain_params now that a preset/plugin is selected */
                    if (hierEditorIsMasterFx) {
                        hierEditorChainParams = getMasterFxChainParams(hierEditorMasterFxSlot);
                    } else {
                        hierEditorChainParams = getComponentChainParams(hierEditorSlot, hierEditorComponent);
                    }
                    /* Invalidate knob context cache to use new chain_params */
                    invalidateKnobContextCache();
                }
            } else if (hierEditorPresetEditMode || !hierEditorIsPresetLevel) {
                /* On params level - check for special actions */
                const selectedParam = hierEditorParams[hierEditorSelectedIdx];
                if (selectedParam && typeof selectedParam === "object" && selectedParam.isChild) {
                    hierEditorChildIndex = selectedParam.childIndex;
                    hierEditorPath.push(selectedParam.label);
                    hierEditorSelectedIdx = 0;
                    loadHierarchyLevel();
                    invalidateKnobContextCache();
                    break;
                }
                /* Handle navigation params (params with level property) */
                if (selectedParam && typeof selectedParam === "object" && selectedParam.level) {
                    hierEditorPath.push(selectedParam.label || selectedParam.level);
                    hierEditorLevel = selectedParam.level;
                    hierEditorSelectedIdx = 0;
                    hierEditorPresetEditMode = false;
                    /* Set up child count/label if target level has child_prefix */
                    const targetLevel = hierEditorHierarchy.levels[selectedParam.level];
                    if (targetLevel && targetLevel.child_prefix && targetLevel.child_count) {
                        hierEditorChildIndex = -1;
                        hierEditorChildCount = targetLevel.child_count;
                        hierEditorChildLabel = targetLevel.child_label || "Child";
                    }
                    loadHierarchyLevel();
                    invalidateKnobContextCache();
                    break;
                }
                /* Handle dynamic items (from items_param) */
                if (selectedParam && typeof selectedParam === "object" && selectedParam.isDynamicItem) {
                    /* Set the select_param to this item's index */
                    if (hierEditorSelectParam) {
                        const prefix = getComponentParamPrefix(hierEditorComponent);
                        setSlotParam(hierEditorSlot, `${prefix}:${hierEditorSelectParam}`, String(selectedParam.index));
                    }

                    /* Check if level specifies where to navigate after selection */
                    if (hierEditorNavigateTo) {
                        /* Navigate to specified level, clearing path */
                        hierEditorPath = [];
                        hierEditorLevel = hierEditorNavigateTo;
                    } else {
                        /* Go back to previous level */
                        if (hierEditorPath.length > 0) {
                            hierEditorPath.pop();
                        }
                        /* Find parent level - look for level that navigates here */
                        const levels = hierEditorHierarchy.levels;
                        let parentLevel = "root";
                        for (const [name, def] of Object.entries(levels)) {
                            if (def.params) {
                                for (const p of def.params) {
                                    if (p && typeof p === "object" && p.level === hierEditorLevel) {
                                        parentLevel = name;
                                        break;
                                    }
                                }
                            }
                        }
                        hierEditorLevel = parentLevel;
                    }
                    hierEditorSelectedIdx = 0;
                    /* Selecting a dynamic item (e.g. an instrument from
                     * the library browser) loads a new SFZ/preset, which
                     * for plugins like schwung-sfz changes the emitted
                     * ui_hierarchy + chain_params. Re-fetch both before
                     * rebuilding the level so the next param list shows
                     * the freshly-loaded preset's knobs instead of the
                     * previous one's stale slots. */
                    let newHierarchy = null;
                    if (hierEditorIsMasterFx) {
                        hierEditorChainParams = getMasterFxChainParams(hierEditorMasterFxSlot);
                        newHierarchy = getMasterFxHierarchy(hierEditorMasterFxSlot);
                    } else {
                        hierEditorChainParams = getComponentChainParams(hierEditorSlot, hierEditorComponent);
                        newHierarchy = getComponentHierarchy(hierEditorSlot, hierEditorComponent);
                    }
                    if (newHierarchy) hierEditorHierarchy = newHierarchy;
                    loadHierarchyLevel();
                    invalidateKnobContextCache();
                    /* Dynamic-item commit (e.g. select a mode/soundfont) may
                     * have rewritten knob-mapped param values inside the
                     * plugin. Drop stale cached values so next touch re-reads. */
                    invalidateKnobValueCache();
                    break;
                }
                if (selectedParam === SWAP_MODULE_ACTION) {
                    /* Swap module - handle Master FX vs regular chain slots */
                    if (hierEditorIsMasterFx) {
                        /* Master FX: use Master FX module select */
                        const fxSlot = hierEditorMasterFxSlot;
                        exitHierarchyEditor();
                        /* Restore Master FX component selection and enter module select */
                        selectedMasterFxComponent = fxSlot;
                        enterMasterFxModuleSelect(fxSlot);
                    } else {
                        /* Regular chain slot: find component index and enter module select */
                        const compIndex = CHAIN_COMPONENTS.findIndex(c => c.key === hierEditorComponent);
                        const slotToSwap = hierEditorSlot;  /* Save before exit clears it */
                        if (compIndex >= 0) {
                            exitHierarchyEditor();
                            enterComponentSelect(slotToSwap, compIndex);
                        }
                    }
                } else {
                    /* Normal param - open filepath browser or toggle edit mode */
                    const selectedKey = (selectedParam && typeof selectedParam === "object")
                        ? (selectedParam.key || selectedParam)
                        : selectedParam;
                    if (!selectedKey || typeof selectedKey !== "string") {
                        break;
                    }
                    const meta = getParamMetadata(selectedKey);
                    if (!hierEditorEditMode && meta && meta.picker_type) {
                        openDynamicParamPicker(selectedKey, meta);
                    } else if (!hierEditorEditMode && meta && meta.type === "string") {
                        const fullKey = buildHierarchyParamKey(selectedKey);
                        const currentText = getSlotParam(hierEditorSlot, fullKey) || "";
                        openTextEntry({
                            title: meta.name || selectedKey,
                            initialText: String(currentText),
                            onAnnounce: announce,
                            onConfirm: (nextText) => {
                                setSlotParam(hierEditorSlot, fullKey, String(nextText || ""));
                                refreshHierarchyVisibility();
                                announceParameter(meta.name || selectedKey, String(nextText || ""));
                                needsRedraw = true;
                            },
                            onCancel: () => {
                                needsRedraw = true;
                            }
                        });
                    } else if (!hierEditorEditMode && meta && meta.type === "canvas") {
                        openCanvasPreview(selectedKey, meta);
                        needsRedraw = true;
                    } else if (!hierEditorEditMode && meta && meta.type === "filepath") {
                        openHierarchyFilepathBrowser(selectedKey, meta);
                    /*
                     * A TRIGGER is pushed, not opened. Clicking it FIRES it;
                     * it must not enter edit mode, which on a two-option enum
                     * hands the jog a way to walk onto the fire value -- the
                     * same destructive write the knob turn above now guards,
                     * reached from the other gesture.
                     *
                     * No gesture latch here, and that is deliberate: a click
                     * is one gesture per press and may repeat as fast as a
                     * finger can manage. A shared timer with the knob is how
                     * "clicking twice quickly only fired once" gets
                     * introduced.
                     *
                     * BEFORE the enum/edit fallthrough below, or it is dead
                     * code.
                     */
                    } else if (!hierEditorEditMode && isTriggerParam(meta)) {
                        const fullKey = buildHierarchyParamKey(selectedKey);
                        const fire = triggerFireValue(meta,
                                        getSlotParam(hierEditorSlot, fullKey));
                        if (fire !== null) {
                            setSlotParam(hierEditorSlot, fullKey, fire);
                            needsRedraw = true;
                        }
                    /* A READOUT has nothing to set. Entering edit mode on one
                     * gave the jog a value to change that the module would
                     * discard in silence. */
                    } else if (!hierEditorEditMode && isReadoutParam(meta)) {
                        /* nothing to open, nothing to edit */
                    } else {
                        if (!hierEditorEditMode) {
                            if (beginHierarchyParamEdit(selectedKey)) {
                                hierEditorEditMode = true;
                                /* Knob context override depends on edit mode +
                                 * multi-marker role; force re-evaluation. */
                                invalidateKnobContextCache();
                            }
                        } else {
                            hierEditorEditMode = false;
                            resetHierarchyEditState();
                            invalidateKnobContextCache();
                        }
                    }
                }
            }
            break;
        case VIEWS.CANVAS:
            /* ⚠ An enterable canvas owns the click, so "select" must not close
             * it from here either. The MIDI path never reaches this case for
             * one, but this is also the screen reader's and the remote UI's
             * select, and those would close a browser mid-navigation. */
            if (canvasIsEnterable()) break;
            closeCanvasPreview(false);
            announce("Hierarchy Editor");
            break;
        case VIEWS.FILEPATH_BROWSER:
            if (!filepathBrowserState) {
                closeHierarchyFilepathBrowser();
                break;
            }
            {
                const result = activateFilepathBrowserItem(filepathBrowserState);
                if (result.action === "open") {
                    refreshFilepathBrowser(filepathBrowserState, FILEPATH_BROWSER_FS);
                    syncFilepathPreviewToSelection(filepathBrowserState, FILEPATH_BROWSER_PARAM_IO);
                } else if (result.action === "select") {
                    const key = filepathBrowserParamKey || result.key;
                    const fullKey = buildHierarchyParamKey(key);
                    commitFilepathSelection(filepathBrowserState, result.value);
                    setSlotParam(hierEditorSlot, fullKey, result.value || "");
                    applyLinkedWavEndDefaultsForFilepath(key);
                    announceParameter(filepathBrowserState.title || key, result.filename || result.value || "");
                    closeHierarchyFilepathBrowser();
                }
            }
            break;
        case VIEWS.KNOB_EDITOR:
            /* Edit this knob's assignment */
            enterKnobParamPicker();
            break;
        case VIEWS.KNOB_PARAM_PICKER:
            if (knobParamPickerFolder === null) {
                /* Main view - selecting a target */
                const targets = getKnobTargets(knobEditorSlot);
                const selected = targets[knobParamPickerIndex];
                if (selected) {
                    if (selected.id === "") {
                        /* (None) selected - clear assignment */
                        applyKnobAssignment("", "");
                    } else {
                        /* Enter param selection for this target */
                        knobParamPickerFolder = selected.id;
                        knobParamPickerIndex = 0;
                        knobParamPickerPath = [];

                        /* Try to load hierarchy for this target */
                        const hierarchyJson = getSlotParam(knobEditorSlot, `${selected.id}:ui_hierarchy`);
                        if (hierarchyJson) {
                            try {
                                knobParamPickerHierarchy = JSON.parse(hierarchyJson);
                                /* Find first level with actual params (skip preset browser) */
                                knobParamPickerLevel = findFirstParamLevel(knobParamPickerHierarchy);
                                knobParamPickerParams = getKnobPickerLevelItems(knobParamPickerHierarchy, knobParamPickerLevel);
                            } catch (e) {
                                /* Parse error - fall back to flat mode */
                                knobParamPickerHierarchy = null;
                                knobParamPickerLevel = null;
                                knobParamPickerParams = getKnobParamsForTarget(knobEditorSlot, selected.id);
                            }
                        } else {
                            /* No hierarchy - use flat mode */
                            knobParamPickerHierarchy = null;
                            knobParamPickerLevel = null;
                            knobParamPickerParams = getKnobParamsForTarget(knobEditorSlot, selected.id);
                        }
                    }
                }
            } else if (knobParamPickerHierarchy && knobParamPickerLevel) {
                /* Hierarchy mode - check if selecting nav item or param */
                const selected = knobParamPickerParams[knobParamPickerIndex];
                if (selected) {
                    if (selected.type === "nav") {
                        /* Navigate into sub-level */
                        knobParamPickerPath.push(knobParamPickerLevel);
                        knobParamPickerLevel = selected.level;
                        knobParamPickerIndex = 0;
                        knobParamPickerParams = getKnobPickerLevelItems(knobParamPickerHierarchy, knobParamPickerLevel);
                    } else if (selected.type === "param") {
                        /* Select this param */
                        applyKnobAssignment(knobParamPickerFolder, selected.key);
                    }
                }
            } else {
                /* Flat mode - selecting a param */
                const selected = knobParamPickerParams[knobParamPickerIndex];
                if (selected) {
                    applyKnobAssignment(knobParamPickerFolder, selected.key);
                }
            }
            break;
        case VIEWS.DYNAMIC_PARAM_PICKER:
            handleDynamicParamPickerSelect();
            break;
        case VIEWS.TOOLS:
            debugLog("TOOLS SELECT: idx=" + toolsMenuIndex + " count=" + toolModules.length);
            if (toolsMenuIndex >= 0 && toolsMenuIndex < toolModules.length) {
                const tool = toolModules[toolsMenuIndex];
                if (tool.type === 'divider') break;
                if (tool.id) {
                    let meta = null;
                    try {
                        if (typeof host_get_module_metadata === 'function') {
                            meta = host_get_module_metadata(tool.id);
                        }
                    } catch (err) {
                        if (typeof host_log === 'function') {
                            host_log(`tools: feedback gate metadata error for ${tool.id}: ${err}`);
                        }
                    }
                    maybeConfirmForModule(meta, (ok) => {
                        if (!ok) {
                            if (typeof host_log === 'function') {
                                host_log(`tools: declined feedback gate for ${tool.id}`);
                            }
                            needsRedraw = true;
                            return;
                        }
                        launchToolConfirmed(tool);
                    });
                    break;
                }
                /* No tool.id (shouldn't happen, but defensive): launch directly. */
                launchToolConfirmed(tool);
            }
            break;
        case VIEWS.TOOL_FILE_BROWSER:
            toolBrowserSelect();
            break;
        case VIEWS.TOOL_SET_PICKER:
            toolSetPickerSelect();
            break;
        case VIEWS.TOOL_ENGINE_SELECT:
            toolEngineConfirm();
            break;
        case VIEWS.TOOL_CONFIRM:
            wavPlayerStop();
            unloadWavPlayerDsp();
            if (toolActiveTool && toolActiveTool.tool_config && toolActiveTool.tool_config.interactive) {
                startInteractiveTool(toolActiveTool, toolSelectedFile);
            } else {
                startToolProcess();
            }
            break;
        case VIEWS.TOOL_RESULT:
            enterToolsMenu();
            break;
        case VIEWS.TOOL_STEM_REVIEW: {
            if (toolStemReviewIndex === 0) {
                /* Action button — save selected or cancel */
                wavPlayerStop();
                unloadWavPlayerDsp();
                const kc = toolStemKept.filter(k => k).length;
                if (kc === 0) {
                    /* Cancel — discard all */
                    for (const f of toolStemFiles) {
                        try { os.remove(toolOutputDir + "/" + f); } catch (e) {}
                    }
                    try { os.remove(toolOutputDir + "/.done"); } catch (e) {}
                    try { os.remove(toolOutputDir); } catch (e) {}
                    enterToolsMenu();
                    announce("Cancelled");
                } else {
                    /* Save selected, delete unselected */
                    for (let i = 0; i < toolStemFiles.length; i++) {
                        if (!toolStemKept[i]) {
                            try { os.remove(toolOutputDir + "/" + toolStemFiles[i]); } catch (e) {}
                        }
                    }
                    try { os.remove(toolOutputDir + "/.done"); } catch (e) {}
                    const baseName = toolOutputDir.substring(toolOutputDir.lastIndexOf("/") + 1);
                    toolResultMessage = kc + " stem" + (kc > 1 ? "s" : "") + " saved to\nStems/" + baseName + "/";
                    setView(VIEWS.TOOL_RESULT);
                    needsRedraw = true;
                    announce(kc + " stem" + (kc > 1 ? "s" : "") + " saved");
                }
            } else {
                /* Toggle individual stem */
                const idx = toolStemReviewIndex - 1;
                toolStemKept[idx] = !toolStemKept[idx];
                const stemName = toolStemFiles[idx].replace(/\.wav$/i, "");
                needsRedraw = true;
                announce(stemName + (toolStemKept[idx] ? " selected" : " deselected"));
            }
            break;
        }
        case VIEWS.LFO_EDIT: {
            const items = getLfoItems();
            const item = items[selectedLfoItem];
            if (item.key === "target") {
                /* Open target picker */
                enterLfoTargetPicker();
            } else if (item.type === "action") {
                /* Other actions - ignore */
            } else if (editingLfoValue) {
                /* Exit edit mode */
                editingLfoValue = false;
                needsRedraw = true;
                announce(item.label + ", " + getLfoDisplayValue(item));
            } else {
                /* Enter edit mode */
                editingLfoValue = true;
                needsRedraw = true;
                announceParameter(item.label, getLfoDisplayValue(item));
            }
            break;
        }
        case VIEWS.LFO_TARGET_COMPONENT: {
            if (lfoTargetComponents.length > 0 && lfoCtx) {
                const comp = lfoTargetComponents[selectedLfoTargetComp];
                if (comp.key === "__clear__") {
                    lfoCtx.setParamBlocking("target", "");
                    lfoCtx.setParamBlocking("target_param", "");
                    setView(VIEWS.LFO_EDIT);
                    announce("Target cleared");
                    needsRedraw = true;
                } else {
                    enterLfoTargetParamPicker(comp.key);
                }
            }
            break;
        }
        case VIEWS.LFO_TARGET_PARAM: {
            if (lfoTargetParams.length > 0 && lfoCtx) {
                const comp = lfoTargetComponents[selectedLfoTargetComp];
                const param = lfoTargetParams[selectedLfoTargetParam];
                lfoCtx.setParamBlocking("target", comp.key);
                lfoCtx.setParamBlocking("target_param", param.key);
                setView(VIEWS.LFO_EDIT);
                announce("Target set: " + comp.label + " " + param.label);
                needsRedraw = true;
            }
            break;
        }
        case VIEWS.OVERTAKE_MODULE:
            /* Overtake module handles its own select input */
            break;
        case VIEWS.GLOBAL_SETTINGS:
            if (helpDetailScrollState) {
                if (isActionSelected(helpDetailScrollState)) {
                    helpDetailScrollState = null;
                    needsRedraw = true;
                    const frame = helpNavStack[helpNavStack.length - 1];
                    announce(frame.title + ", " + frame.items[frame.selectedIndex].title);
                }
            } else if (helpNavStack.length > 0) {
                const frame = helpNavStack[helpNavStack.length - 1];
                const item = frame.items[frame.selectedIndex];
                if (item.children && item.children.length > 0) {
                    helpNavStack.push({ items: item.children, selectedIndex: 0, title: item.title });
                    needsRedraw = true;
                    announce(item.title + ", " + item.children[0].title);
                } else if (item.lines && item.lines.length > 0) {
                    helpDetailScrollState = createScrollableText({
                        lines: item.lines,
                        actionLabel: "Back",
                        visibleLines: 4,
                        onActionSelected: (label) => announce(label)
                    });
                    needsRedraw = true;
                    announce(item.title + ". " + item.lines.join(". "));
                }
            } else if (globalSettingsInSection) {
                const section = GLOBAL_SETTINGS_SECTIONS[globalSettingsSectionIndex];
                const item = section.items[globalSettingsItemIndex];
                if (globalSettingsEditing) {
                    /* Exit editing */
                    globalSettingsEditing = false;
                } else if (item.type === "action") {
                    handleGlobalSettingsAction(item.key);
                } else if (item.type === "bool" || item.type === "enum") {
                    adjustMasterFxSetting(item, 1);
                    const newVal = getMasterFxSettingValue(item);
                    announceParameter(item.label, newVal);
                } else if (item.type === "float" || item.type === "int") {
                    globalSettingsEditing = !globalSettingsEditing;
                }
            } else {
                const section = GLOBAL_SETTINGS_SECTIONS[globalSettingsSectionIndex];
                if (section.isAction) {
                    /* Direct action section (Help) */
                    handleGlobalSettingsAction(section.id);
                } else {
                    /* Enter section */
                    globalSettingsInSection = true;
                    globalSettingsItemIndex = 0;
                    const firstItem = section.items[0];
                    const value = firstItem.type === "action" ? "" : getMasterFxSettingValue(firstItem);
                    announce(section.label + ", " + firstItem.label + (value ? ": " + value : ""));
                    if (section.id === "audio") warnIfLinkDisabled();
                }
            }
            break;
    }
    needsRedraw = true;
}

function handleBack() {
    /* Pre-emption: in component-edit, let a module with a custom chain_ui
     * handle Back for its own internal navigation. Truthy = consumed;
     * falsy/absent falls through to the host unload logic below. */
    if (view === VIEWS.COMPONENT_EDIT && loadedModuleUi &&
        typeof loadedModuleUi.handleBack === "function" &&
        loadedModuleUi.handleBack()) {
        needsRedraw = true;
        return;
    }
    hideOverlay();
    switch (view) {
        case VIEWS.PATCHES:
            handlePatchesBack();
            break;
        case VIEWS.PATCH_DETAIL:
            handlePatchDetailBack();
            break;
        case VIEWS.COMPONENT_PARAMS:
            handleComponentParamsBack();
            break;
        case VIEWS.PRESETS:
            handlePresetsBack();
            break;
        case VIEWS.PRESET_DETAIL:
            handlePresetDetailBack();
            break;
        case VIEWS.FX_BUS_PICKER:
            {
                /* Back exits the shadow UI back to Move native. (The previous
                 * exitShadowUI() was undefined and threw, so Back did nothing.) */
                if (typeof shadow_request_exit === "function") {
                    shadow_request_exit();
                }
            }
            break;
        case VIEWS.MASTER_FX:
            if (masterShowingNamePreview) {
                /* Cancel name preview */
                masterShowingNamePreview = false;
                needsRedraw = true;
                announce(`${activeFxBus.title} Settings`);
            } else if (masterConfirmingOverwrite) {
                /* Cancel overwrite - return to settings */
                masterConfirmingOverwrite = false;
                needsRedraw = true;
                announce(`${activeFxBus.title} Settings`);
            } else if (masterConfirmingDelete) {
                /* Cancel delete */
                masterConfirmingDelete = false;
                needsRedraw = true;
                announce(`${activeFxBus.title} Settings`);
            } else if (helpDetailScrollState) {
                helpDetailScrollState = null;
                needsRedraw = true;
                const frame = helpNavStack[helpNavStack.length - 1];
                announce(frame.title + ", " + frame.items[frame.selectedIndex].title);
            } else if (helpNavStack.length > 0) {
                helpNavStack.pop();
                needsRedraw = true;
                if (helpNavStack.length > 0) {
                    const frame = helpNavStack[helpNavStack.length - 1];
                    announce(frame.title + ", " + frame.items[frame.selectedIndex].title);
                } else if (helpReturnView === VIEWS.GLOBAL_SETTINGS) {
                    helpReturnView = null;
                    enterGlobalSettings();
                } else {
                    announce(`${activeFxBus.title} Settings`);
                }
            } else if (inMasterPresetPicker) {
                /* Exit preset picker, return to FX list */
                exitMasterPresetPicker();
                announce(activeFxBus.title);
            } else if (inMasterFxSettingsMenu) {
                /* Exit settings menu */
                inMasterFxSettingsMenu = false;
                editingMasterFxSetting = false;
                needsRedraw = true;
                announce(activeFxBus.title);
            } else if (selectingMasterFxModule) {
                /* Cancel module selection, return to chain view */
                selectingMasterFxModule = false;
                needsRedraw = true;
                announce(activeFxBus.title);
            } else {
                enterFxBusPicker();
            }
            break;
        case VIEWS.CHAIN_EDIT:
            /* Exit shadow mode and return to Move */
            if (typeof shadow_request_exit === "function") {
                shadow_request_exit();
            }
            break;
        case VIEWS.COMPONENT_SELECT:
            /* Return to chain edit */
            setView(VIEWS.CHAIN_EDIT);
            announce("Chain Editor");
            needsRedraw = true;
            break;
        case VIEWS.STORE_PICKER_RESULT:
            handleStorePickerBack();
            break;
        case VIEWS.CHAIN_SETTINGS:
            if (showingNamePreview) {
                showingNamePreview = false;
                pendingSaveName = "";
                needsRedraw = true;
                announce("Chain Settings");
            } else if (confirmingOverwrite) {
                confirmingOverwrite = false;
                pendingSaveName = "";
                overwriteTargetIndex = -1;
                needsRedraw = true;
                announce("Chain Settings");
            } else if (confirmingDelete) {
                confirmingDelete = false;
                needsRedraw = true;
                announce("Chain Settings");
            } else if (editingChainSettingValue) {
                editingChainSettingValue = false;
                needsRedraw = true;
                announce("Chain Settings");
            } else {
                setView(VIEWS.CHAIN_EDIT);
                announce("Chain Editor");
                needsRedraw = true;
            }
            break;
        case VIEWS.COMPONENT_EDIT:
            /* Unload module UI and return to chain edit */
            unloadModuleUi();
            setView(VIEWS.CHAIN_EDIT);
            announce("Chain Editor");
            needsRedraw = true;
            break;
        case VIEWS.FILEPATH_BROWSER:
            closeHierarchyFilepathBrowser();
            {
                const ld = getHierarchyLevelDef();
                announce(ld && ld.label ? ld.label : "Parameters");
            }
            needsRedraw = true;
            break;
        case VIEWS.CANVAS:
            closeCanvasPreview(true);
            announce("Hierarchy Editor");
            needsRedraw = true;
            break;
        case VIEWS.HIERARCHY_EDITOR: {
            /* Helper: announce current hierarchy level label after navigation */
            const announceHierLevel = () => {
                const ld = getHierarchyLevelDef();
                announce(ld && ld.label ? ld.label : "Parameters");
            };
            if (hierEditorEditMode) {
                /* Exit param edit mode first */
                hierEditorEditMode = false;
                resetHierarchyEditState();
                needsRedraw = true;
                announceHierLevel();
            } else if (hierEditorPresetEditMode) {
                /* Exit preset edit mode - return to preset browser */
                hierEditorPresetEditMode = false;
                needsRedraw = true;
                announceHierLevel();
            } else if (hierEditorChildIndex >= 0) {
                const levelDef = getHierarchyLevelDef();
                if (levelDef && levelDef.child_prefix) {
                    /* Return to child selector list */
                    hierEditorChildIndex = -1;
                    if (hierEditorPath.length > 0) {
                        hierEditorPath.pop();
                    }
                    hierEditorSelectedIdx = 0;
                    loadHierarchyLevel();
                    invalidateKnobContextCache();
                    needsRedraw = true;
                    announceHierLevel();
                }
            } else if (hierEditorPath.length > 0) {
                /* Go back to parent level */
                hierEditorPath.pop();

                /* Check if current level is a mode (top-level) - go back to mode selection */
                if (hierEditorHierarchy.modes && hierEditorHierarchy.modes.includes(hierEditorLevel)) {
                    hierEditorLevel = null;  // Return to mode selection
                    hierEditorSelectedIdx = 0;
                    loadHierarchyLevel();
                    needsRedraw = true;
                    announce("Mode Selection");
                } else {
                    const levelDef = getHierarchyLevelDef();
                    if (levelDef && levelDef.child_prefix) {
                        hierEditorChildIndex = -1;
                        hierEditorChildCount = 0;
                        hierEditorChildLabel = "";
                    }
                    /* Find the parent level that has children pointing to current level,
                     * or has a navigation param with level pointing to current level */
                    const levels = hierEditorHierarchy.levels;
                    let parentLevel = "root";
                    let foundParent = false;
                    for (const [name, def] of Object.entries(levels)) {
                        /* Check children property */
                        if (def.children === hierEditorLevel) {
                            parentLevel = name;
                            foundParent = true;
                            break;
                        }
                        /* Check params array for navigation params with level property */
                        if (def.params && Array.isArray(def.params)) {
                            for (const p of def.params) {
                                if (p && typeof p === "object" && p.level === hierEditorLevel) {
                                    parentLevel = name;
                                    foundParent = true;
                                    break;
                                }
                            }
                            if (foundParent) break;
                        }
                    }
                    hierEditorLevel = parentLevel;
                    hierEditorSelectedIdx = 0;
                    loadHierarchyLevel();
                    needsRedraw = true;
                    announceHierLevel();
                }
            } else {
                /* At root level - exit hierarchy editor */
                const wasMasterFx = hierEditorIsMasterFx;
                const returnView = hierEditorReturnView;
                exitHierarchyEditor();
                announce(returnView === VIEWS.MASTER_FX ? activeFxBus.title : wasMasterFx ? "Master FX" : "Chain Editor");
            }
            break;
        }
        case VIEWS.KNOB_EDITOR:
            /* Return to chain settings */
            setView(VIEWS.CHAIN_SETTINGS);
            announce("Chain Settings");
            needsRedraw = true;
            break;
        case VIEWS.KNOB_PARAM_PICKER:
            if (knobParamPickerFolder !== null) {
                if (knobParamPickerHierarchy && knobParamPickerPath.length > 0) {
                    /* In hierarchy mode with path - go back up one level */
                    knobParamPickerLevel = knobParamPickerPath.pop();
                    knobParamPickerIndex = 0;
                    knobParamPickerParams = getKnobPickerLevelItems(knobParamPickerHierarchy, knobParamPickerLevel);
                    needsRedraw = true;
                    announce("Knob Target");
                } else {
                    /* At top of hierarchy or flat mode - return to target selection */
                    knobParamPickerFolder = null;
                    knobParamPickerIndex = 0;
                    knobParamPickerParams = [];
                    knobParamPickerHierarchy = null;
                    knobParamPickerLevel = null;
                    knobParamPickerPath = [];
                    needsRedraw = true;
                    announce("Knob Target");
                }
            } else {
                /* Return to knob editor */
                setView(VIEWS.KNOB_EDITOR);
                announce("Knob Editor");
                needsRedraw = true;
            }
            break;
        case VIEWS.DYNAMIC_PARAM_PICKER:
            if (dynamicPickerMode === "param" && dynamicPickerMeta && dynamicPickerMeta.picker_type === "parameter_picker") {
                dynamicPickerMode = "target";
                const targetIdx = dynamicPickerTargets.findIndex(t => t.id === dynamicPickerSelectedTarget);
                dynamicPickerIndex = targetIdx >= 0 ? targetIdx : 0;
                needsRedraw = true;
                announce("Select target component");
            } else {
                closeDynamicParamPicker("Hierarchy Editor");
            }
            break;
        case VIEWS.TOOLS:
            /* Exit Tools menu → exit shadow mode */
            if (typeof shadow_request_exit === "function") {
                shadow_request_exit();
            }
            break;
        case VIEWS.TOOL_FILE_BROWSER:
            toolBrowserBack();
            break;
        case VIEWS.TOOL_SET_PICKER:
            enterToolsMenu();
            break;
        case VIEWS.TOOL_ENGINE_SELECT:
            /* Return to file browser */
            setView(VIEWS.TOOL_FILE_BROWSER);
            needsRedraw = true;
            announce("Back to files");
            break;
        case VIEWS.TOOL_CONFIRM:
            wavPlayerStop();
            unloadWavPlayerDsp();
            /* Return to set picker, engine selection, or file browser */
            if (toolActiveTool && toolActiveTool.tool_config && toolActiveTool.tool_config.set_picker) {
                setView(VIEWS.TOOL_SET_PICKER);
                needsRedraw = true;
                announce("Back to sets");
            } else if (toolActiveTool && toolActiveTool.tool_config &&
                toolActiveTool.tool_config.engines && toolActiveTool.tool_config.engines.length > 1) {
                enterToolEngineSelect();
                announce("Back to engine selection");
            } else {
                setView(VIEWS.TOOL_FILE_BROWSER);
                needsRedraw = true;
                announce("Cancelled, back to files");
            }
            break;
        case VIEWS.TOOL_PROCESSING:
            cancelToolProcess();
            break;
        case VIEWS.TOOL_RESULT:
            enterToolsMenu();
            break;
        case VIEWS.TOOL_STEM_REVIEW: {
            wavPlayerStop();
            if (toolStemReviewIndex === 0) {
                /* Already at action button — back exits, discards all */
                unloadWavPlayerDsp();
                for (const f of toolStemFiles) {
                    try { os.remove(toolOutputDir + "/" + f); } catch (e) {}
                }
                try { os.remove(toolOutputDir + "/.done"); } catch (e) {}
                try { os.remove(toolOutputDir); } catch (e) {}
                enterToolsMenu();
                announce("Cancelled");
            } else {
                /* Jump to action button first */
                toolStemReviewIndex = 0;
                needsRedraw = true;
                const keptCount = toolStemKept.filter(k => k).length;
                if (keptCount === 0) announce("Cancel");
                else if (keptCount === toolStemFiles.length) announce("Save All");
                else announce("Save " + keptCount + " stems");
            }
            break;
        }
        case VIEWS.LFO_EDIT:
            if (editingLfoValue) {
                editingLfoValue = false;
                needsRedraw = true;
                const lfoItems = getLfoItems();
                const curItem = lfoItems[selectedLfoItem];
                announceMenuItem(curItem.label, getLfoDisplayValue(curItem));
            } else {
                setView(lfoCtx ? lfoCtx.returnView : VIEWS.CHAIN_SETTINGS);
                announce(lfoCtx ? lfoCtx.returnAnnounce : "Chain Settings");
                needsRedraw = true;
            }
            break;
        case VIEWS.LFO_TARGET_COMPONENT:
            setView(VIEWS.LFO_EDIT);
            announce(lfoCtx ? lfoCtx.title : "LFO");
            needsRedraw = true;
            break;
        case VIEWS.LFO_TARGET_PARAM:
            setView(VIEWS.LFO_TARGET_COMPONENT);
            if (lfoTargetComponents.length > 0) {
                announce("Target, " + lfoTargetComponents[selectedLfoTargetComp].label);
            }
            needsRedraw = true;
            break;
        case VIEWS.OVERTAKE_MODULE:
            /* Overtake module handles its own back input.
             * Use Shift+Vol+Jog Click to exit overtake mode. */
            break;
        case VIEWS.GLOBAL_SETTINGS:
            if (helpDetailScrollState) {
                helpDetailScrollState = null;
                needsRedraw = true;
                const frame = helpNavStack[helpNavStack.length - 1];
                announce(frame.title + ", " + frame.items[frame.selectedIndex].title);
            } else if (helpNavStack.length > 0) {
                helpNavStack.pop();
                needsRedraw = true;
                if (helpNavStack.length > 0) {
                    const frame = helpNavStack[helpNavStack.length - 1];
                    announce(frame.title + ", " + frame.items[frame.selectedIndex].title);
                } else {
                    announce("Settings, " + GLOBAL_SETTINGS_SECTIONS[globalSettingsSectionIndex].label);
                }
            } else if (globalSettingsEditing) {
                /* Exit editing mode */
                globalSettingsEditing = false;
                needsRedraw = true;
                const section = GLOBAL_SETTINGS_SECTIONS[globalSettingsSectionIndex];
                const item = section.items[globalSettingsItemIndex];
                const val = getMasterFxSettingValue(item);
                announce(item.label + (val ? ", " + val : ""));
            } else if (globalSettingsInSection) {
                /* Return to section list */
                globalSettingsInSection = false;
                needsRedraw = true;
                announce("Settings, " + GLOBAL_SETTINGS_SECTIONS[globalSettingsSectionIndex].label);
            } else {
                /* Exit Global Settings → exit shadow mode */
                if (typeof shadow_request_exit === "function") {
                    shadow_request_exit();
                }
            }
            break;
    }
}

/* Handle knob turn for global slot knob mappings - accumulate delta and refresh overlay
 * Called when no component is selected (entire slot highlighted) */
function handleKnobTurn(knobIndex, delta) {
    if (pendingKnobIndex !== knobIndex) {
        /* Different knob - reset accumulator */
        pendingKnobIndex = knobIndex;
        pendingKnobDelta = delta;
    } else {
        /* Same knob - accumulate delta */
        pendingKnobDelta += delta;
    }
    pendingKnobRefresh = true;
    needsRedraw = true;
}

/* Refresh knob overlay value - called once per tick to avoid display lag
 * Also applies accumulated delta for global slot knob adjustments */
function refreshPendingKnobOverlay() {
    if (!pendingKnobRefresh || pendingKnobIndex < 0) return;

    /* Use track-selected slot (what knobs actually control) */
    let targetSlot = 0;
    if (typeof shadow_get_selected_slot === "function") {
        targetSlot = shadow_get_selected_slot();
    }

    /* Refresh knob mappings if slot changed */
    if (lastKnobSlot !== targetSlot) {
        fetchKnobMappings(targetSlot);
        invalidateKnobContextCache();  /* Clear stale contexts when target slot changes */
    }

    /* Apply accumulated delta to global slot knob mapping */
    if (pendingKnobDelta !== 0) {
        const adjustKey = `knob_${pendingKnobIndex + 1}_adjust`;
        const deltaStr = pendingKnobDelta > 0 ? `+${pendingKnobDelta}` : `${pendingKnobDelta}`;
        setSlotParam(targetSlot, adjustKey, deltaStr);
        pendingKnobDelta = 0;
    }

    /* Get current value from DSP (only once per frame) */
    const newValue = getSlotParam(targetSlot, `knob_${pendingKnobIndex + 1}_value`);
    if (knobMappings[pendingKnobIndex]) {
        knobMappings[pendingKnobIndex].value = newValue || "-";
    }

    /* Show overlay using shared overlay system */
    const mapping = knobMappings[pendingKnobIndex];
    if (mapping && mapping.name) {
        const displayName = `S${targetSlot + 1}: ${mapping.name}`;
        showOverlay(displayName, mapping.value);
    } else {
        /* No mapping for this knob */
        showOverlay(`Knob ${pendingKnobIndex + 1}`, "not mapped");
    }

    pendingKnobRefresh = false;
    pendingKnobIndex = -1;
}

/* getMasterFxDisplayName() -> shadow_ui_master_fx.mjs */


/* drawPatches(), drawPatchDetail(), drawComponentParams() -> shadow_ui_patches.mjs */

/* Draw horizontal chain editor with boxed icons */
function drawChainEdit() {
    clear_screen();
    const dirtyMark = slotDirtyCache[selectedSlot] ? "*" : "";
    const patchName = isExistingPreset(selectedSlot) ? slots[selectedSlot].name : null;
    const headerText = patchName
        ? truncateText(`${dirtyMark}${patchName}`, 24)
        : `${dirtyMark}Slot ${selectedSlot + 1}`;
    drawHeader(headerText);

    /* The chain config, reloaded from the DSP only when something has made it
     * stale — see chainConfigFresh. This was an unconditional reload per frame,
     * `3 + <chain length>` IPC round trips at ~2.8ms, which is more than a
     * whole frame budget. An external load (patch restore, the shim loading a
     * slot) is caught by the periodic refreshSlotModuleSignature, which is
     * what that reload was really standing in for. */
    const cfg = ensureChainConfigFresh(selectedSlot);
    const chainSelected = selectedChainComponent === -1;

    /* Calculate box layout - 7 components, offset right to make room for slot indicators */
    const BOX_W = 16;
    const BOX_H = 16;
    const GAP = 1;
    const TOTAL_W = CHAIN_COMPONENTS.length * BOX_W + (CHAIN_COMPONENTS.length - 1) * GAP;
    const START_X = 6 + Math.floor((SCREEN_WIDTH - 6 - TOTAL_W) / 2);
    const BOX_Y = 20;  // Below header

    /* Draw slot indicators - one mark per slot in the left margin, spanning
     * from below header to footer. The height divides the available run by the
     * slot count, so the column stays correct if the count changes (⚠ it does
     * not stay LEGIBLE indefinitely — on a 64px screen the marks get thin fast,
     * which is a UI design question, not an arithmetic one). */
    const INDICATOR_X = 0;
    const INDICATOR_W = 4;
    const INDICATOR_GAP = 1;
    const INDICATOR_START_Y = BOX_Y;  // same margin below title rule as boxes
    const INDICATOR_END_Y = FOOTER_RULE_Y;  // same margin above footer
    const INDICATOR_H = Math.floor((INDICATOR_END_Y - INDICATOR_START_Y -
                                    (SHADOW_UI_SLOTS - 1) * INDICATOR_GAP) / SHADOW_UI_SLOTS);
    for (let s = 0; s < SHADOW_UI_SLOTS; s++) {
        const iy = INDICATOR_START_Y + s * (INDICATOR_H + INDICATOR_GAP);
        if (s === selectedSlot) {
            fill_rect(INDICATOR_X, iy, INDICATOR_W, INDICATOR_H, 1);
        } else {
            draw_rect(INDICATOR_X, iy, INDICATOR_W, INDICATOR_H, 1);
        }
    }

    /* Build map of LFO-targeted component keys → which LFOs (1, 2, or both) */
    const lfoTargets = {};  /* key → {lfo1: bool, lfo2: bool} */
    for (let li = 1; li <= 2; li++) {
        if (getSlotParam(selectedSlot, "lfo" + li + ":enabled") === "1") {
            let t = getSlotParam(selectedSlot, "lfo" + li + ":target") || "";
            if (t === "midi_fx1" || t === "midi_fx2") t = "midiFx";
            if (t) {
                if (!lfoTargets[t]) lfoTargets[t] = {};
                lfoTargets[t]["lfo" + li] = true;
            }
        }
    }

    /* Draw each component box */
    for (let i = 0; i < CHAIN_COMPONENTS.length; i++) {
        const comp = CHAIN_COMPONENTS[i];
        const x = START_X + i * (BOX_W + GAP);
        const isSelected = i === selectedChainComponent;

        /* Get abbreviation for this component */
        let abbrev = "--";
        if (comp.key === "settings") {
            abbrev = "*";
        } else {
            const moduleData = cfg[comp.key];
            abbrev = moduleData ? fitModuleName(getModuleDisplayName(moduleData.module), Math.floor(BOX_W / 5)) : "--";
        }

        /* Draw box:
         * - If chain selected (position -1): all boxes filled (inverted)
         * - If individual component selected: that box filled
         * - Otherwise: outlined box */
        const fillBox = chainSelected || isSelected;
        if (fillBox) {
            fill_rect(x, BOX_Y, BOX_W, BOX_H, 1);
        } else {
            draw_rect(x, BOX_Y, BOX_W, BOX_H, 1);
        }

        /* Draw abbreviation centered in box (original tuned formula) */
        const textColor = fillBox ? 0 : 1;
        const textX = x + Math.floor((BOX_W - abbrev.length * 5) / 2);
        const textY = BOX_Y + 5;
        print(textX, textY, abbrev, textColor);

        /* Draw bypass 'B' marker above box, same style as the LFO `~N` indicator
         * (4px-high glyph). Positioned at left so it doesn't collide with the
         * centered LFO marker when both are present. */
        let bypassed = false;
        if (comp.key !== "settings") {
            const dspPrefix = comp.key === "midiFx" ? "midi_fx1" : comp.key;
            bypassed = parseInt(getSlotParam(selectedSlot, `${dspPrefix}:bypassed`) || "0", 10) === 1;
        }
        if (bypassed) {
            const bx = x + 1;
            const by = BOX_Y - 6;
            /* "B" glyph: ##. / #.# / ##. / ### */
            set_pixel(bx,     by,     1); set_pixel(bx + 1, by,     1);
            set_pixel(bx,     by + 1, 1); set_pixel(bx + 2, by + 1, 1);
            set_pixel(bx,     by + 2, 1); set_pixel(bx + 1, by + 2, 1);
            set_pixel(bx,     by + 3, 1); set_pixel(bx + 1, by + 3, 1); set_pixel(bx + 2, by + 3, 1);
        }

        /* Draw LFO indicator above box: ~1, ~2, or ~1+2 using 4px-high tiny digits */
        const lfoInfo = lfoTargets[comp.key];
        if (lfoInfo) {
            const has1 = lfoInfo.lfo1;
            const has2 = lfoInfo.lfo2;
            const iy = BOX_Y - 6;  /* 6px above box top (4px glyph + 2px gap) */
            let cx = x + Math.floor(BOX_W / 2);
            if (has1 && has2) cx -= 7; /* center ~1+2 */
            else cx -= 3;              /* center ~N */
            /* 4px-high tilde squiggle: .... / .#.# / #.#. / .... */
            set_pixel(cx + 1, iy + 1, 1); set_pixel(cx + 3, iy + 1, 1);
            set_pixel(cx, iy + 2, 1); set_pixel(cx + 2, iy + 2, 1);
            let dx = cx + 5;
            if (has1 && has2) {
                /* tiny "1": .#. / ##. / .#. / .#. */
                set_pixel(dx + 1, iy, 1);
                set_pixel(dx, iy + 1, 1); set_pixel(dx + 1, iy + 1, 1);
                set_pixel(dx + 1, iy + 2, 1);
                set_pixel(dx + 1, iy + 3, 1);
                dx += 3;
                /* tiny "+": cross centered vertically */
                set_pixel(dx, iy + 2, 1);
                set_pixel(dx + 1, iy + 1, 1); set_pixel(dx + 1, iy + 2, 1); set_pixel(dx + 1, iy + 3, 1);
                set_pixel(dx + 2, iy + 2, 1);
                dx += 4;
                /* tiny "2": ##. / ..# / .#. / ### */
                set_pixel(dx, iy, 1); set_pixel(dx + 1, iy, 1);
                set_pixel(dx + 2, iy + 1, 1);
                set_pixel(dx + 1, iy + 2, 1);
                set_pixel(dx, iy + 3, 1); set_pixel(dx + 1, iy + 3, 1); set_pixel(dx + 2, iy + 3, 1);
            } else if (has1) {
                /* tiny "1": .#. / ##. / .#. / .#. */
                set_pixel(dx + 1, iy, 1);
                set_pixel(dx, iy + 1, 1); set_pixel(dx + 1, iy + 1, 1);
                set_pixel(dx + 1, iy + 2, 1);
                set_pixel(dx + 1, iy + 3, 1);
            } else {
                /* tiny "2": ##. / ..# / .#. / ### */
                set_pixel(dx, iy, 1); set_pixel(dx + 1, iy, 1);
                set_pixel(dx + 2, iy + 1, 1);
                set_pixel(dx + 1, iy + 2, 1);
                set_pixel(dx, iy + 3, 1); set_pixel(dx + 1, iy + 3, 1); set_pixel(dx + 2, iy + 3, 1);
            }
        }
    }

    /* Draw component label below boxes */
    const selectedComp = chainSelected ? null : CHAIN_COMPONENTS[selectedChainComponent];
    const labelY = BOX_Y + BOX_H + 4;
    const label = chainSelected ? "Chain" : (selectedComp ? selectedComp.label : "");
    const labelX = Math.floor((SCREEN_WIDTH - label.length * 5) / 2);
    print(labelX, labelY, label, 1);

    /* Draw current module name/preset below label */
    const infoY = labelY + 12;
    let infoLine = "";
    if (chainSelected) {
        /* Show patch name when chain is selected */
        infoLine = slots[selectedSlot]?.name || "(no patch)";
    } else if (selectedComp && selectedComp.key !== "settings") {
        const moduleData = cfg[selectedComp.key];
        if (moduleData) {
            /* Get display name from DSP if available */
            const prefix = selectedComp.key === "midiFx" ? "midi_fx1" : selectedComp.key;
            let displayName = getSlotParam(selectedSlot, `${prefix}:name`) || moduleData.module;
            /* Friendly name for RNBO pack entries */
            if (displayName === moduleData.module) {
                if (displayName.startsWith("rnbo-synth-")) displayName = displayName.substring(11) + " (RNBO)";
                else if (displayName.startsWith("rnbo-fx-")) displayName = displayName.substring(8) + " (RNBO)";
            }
            const preset = getSlotParam(selectedSlot, `${prefix}:preset_name`) ||
                          getSlotParam(selectedSlot, `${prefix}:preset`) || "";
            infoLine = preset ? `${displayName} (${truncateText(preset, 8)})` : displayName;
        } else {
            infoLine = "(empty)";
        }
    } else if (selectedComp && selectedComp.key === "settings") {
        infoLine = "Configure slot";
    }
    infoLine = truncateText(infoLine, 24);
    const infoX = Math.floor((SCREEN_WIDTH - infoLine.length * 5) / 2);
    print(infoX, infoY, infoLine, 1);
}

/* Draw component module selection list */
function drawComponentSelect() {
    clear_screen();
    const comp = CHAIN_COMPONENTS[selectedChainComponent];
    drawHeader(`Select ${comp ? comp.label : "Module"}`);

    if (availableModules.length === 0) {
        print(LIST_LABEL_X, LIST_TOP_Y, "No modules available", 1);
        return;
    }

    drawMenuList({
        items: availableModules,
        selectedIndex: selectedModuleIndex,
        listArea: { topY: LIST_TOP_Y, bottomY: FOOTER_RULE_Y },
        lineHeight: 9,  /* Smaller to fit 4 items */
        getLabel: (item) => item.name || item.id || "Unknown",
        getValue: (item) => {
            const cfg = chainConfigs[selectedSlot];
            const compKey = CHAIN_COMPONENTS[selectedChainComponent]?.key;
            const current = cfg && cfg[compKey];
            const currentId = current ? current.module : null;
            return currentId === item.id ? "*" : "";
        }
    });
}

/* ===== Store Picker Drawing Functions ===== */



/* drawStorePickerResult() -> shadow_ui_store.mjs */

/* SET_CHANGED processing, extracted from tick()'s flag block so the select
 * gate can run it too. ⚠ The select phase EARLY-RETURNS the tick while its
 * screen is up — with the handler inline below that return, a set switch
 * made from the picker could never be processed until the phase ended, so
 * the gate's own "wait for the reload before resuming" hold deadlocked
 * against it (observed on hardware 2026-08-06: 28 s hang, reload firing the
 * instant the phase died, tool resumed into the mid-reload host). Reads and
 * clears the flag itself; a no-op when the flag is down. */
/* True while the host's last published identity was a Move-CONFIRMED open.
 * Read from the same typed record dAVEBOx reads, so the two cannot disagree. */
function identityWasConfirmed() {
    try {
        const rec = getSlotParam(0, "active_set_state");
        return !!rec && String(rec).split("\n")[0].trim() === "open";
    } catch (e) {
        /* Unreadable means unknown, and unknown must not authorise a save. */
        return false;
    }
}

function processSetChangedFlag() {
    if (typeof shadow_get_ui_flags !== "function") return;
    const flags = shadow_get_ui_flags();
    if (!(flags & SHADOW_UI_FLAG_SET_CHANGED)) return;
            debugLog("SET_CHANGED flag detected — switching slot state directory");

            /* 2. Get UUID and set name from shim (in-memory, no file I/O on audio thread) */
            const activeSetRaw = getSlotParam(0, "active_set");
            const activeSetLines = activeSetRaw ? activeSetRaw.split("\n") : [];
            const uuid = activeSetLines[0] ? activeSetLines[0].trim() : "";
            const setName = activeSetLines[1] ? activeSetLines[1].trim() : "";

            /* 1. Save current state to outgoing directory.
             * ⭑⭑ THE GATE IS "WAS THE OUTGOING IDENTITY CONFIRMED", not "does the
             * INCOMING one look like a placeholder" (2026-09-16).
             *
             * The old test asked whether the arriving name carried a verdict
             * prefix. That named one symptom of the hazard rather than the
             * hazard, which is this: a save must never land in a project we
             * merely GUESSED was open. The resolver still supplies such guesses
             * — deliberately, as an early hint for the preload — so the question
             * has to be about what we are saving INTO, not about what is
             * arriving. `identityWasConfirmed` is true only while the last
             * published state was `open`, which is only ever Move's own word. */
            if (!identityWasConfirmed()) {
                debugLog("SET_CHANGED: outgoing identity was never confirmed — save skipped");
            } else {
                autosaveAllSlots();
                saveAllFxBusConfigs();
                /* Save chain config (volumes, channels, mute/solo) to outgoing set dir */
                saveChainConfigToDir(activeSlotStateDir);
                /* Save current RNBO graph (if RNBO is running) */
                saveRnboGraphToDir(activeSlotStateDir);
            }
            /* Write active_set.txt for boot persistence (UI thread, not audio thread).
             * ⚠ Only a CONFIRMED identity is recorded: this file is what the next
             * boot reads before anything has resolved, so a guess written here
             * outlives the session that made it. That is precisely how two
             * sessions came to run on the fallback state file (2026-09-16). The
             * gate publishes an empty uuid for anything but `open`, so this
             * condition is also what keeps the file's invariant true. */
            if (uuid) {
                host_write_file(HOST_STATE_ROOT + "/active_set.txt", uuid + "\n" + setName);
            }

            /* 3. Determine new directory */
            /* perSetStateDir returns "" for a provisional identity — fall back
             * to the install-local dir rather than building a path from "". */
            const _perSet = perSetStateDir(uuid, true);
            const newDir = _perSet ? _perSet : SLOT_STATE_DIR_DEFAULT;

            if (uuid && typeof host_ensure_dir === "function") {
                host_ensure_dir(newDir);
            }

            /* 4. First visit to this set: seed its state directory.
             *    A set with no slot_0.json has never been seen before, so it
             *    starts with empty slot/FX state. */
            if (uuid && !host_file_exists(newDir + "/slot_0.json")) {
                /* ⚠ There is no copy-DETECTION here any more (Phase 0 of the
                 * state-co-location plan). It used to guess whether this set
                 * was a duplicate — by reading a copy_source.txt breadcrumb, or
                 * failing that by matching "copy"/"duplicate" in the name and
                 * comparing Song.abl file SIZES — and then seed this set's slot
                 * state from the guessed ancestor.
                 *
                 * That guess only ever mattered for a set duplicated OUTSIDE
                 * the owning module. A module that manages its own projects
                 * seeds the new set's state when IT makes the copy, in which
                 * case slot_0.json already exists and this branch is skipped
                 * entirely. So the guess fired only for out-of-band copies,
                 * where the honest answer is a set that starts empty. */
                /* New set — start with empty slots */
                debugLog("SET_CHANGED: new set, starting with empty slots");
                for (let i = 0; i < SHADOW_UI_SLOTS; i++) {
                    host_write_file(newDir + "/slot_" + i + ".json", "{}\n");
                    host_write_file(newDir + "/master_fx_" + i + ".json", "{}\n");
                }
                /* Empty send FX files so a new set starts with no send chains. */
                for (let bi = 0; bi < SEND_FX_BUSES.length; bi++) {
                    for (let s = 0; s < SEND_FX_SLOTS_JS; s++) {
                        host_write_file(newDir + "/send_fx_" + SEND_FX_BUSES[bi] + "_" + s + ".json", "{}\n");
                    }
                }
                /* Empty Move FX files so a new set starts with no Move FX chains. */
                for (let sl = 0; sl < MOVE_FX_SLOTS_JS; sl++) {
                    for (let b = 0; b < MOVE_FX_BLOCKS_JS; b++) {
                        host_write_file(newDir + "/move_fx_" + sl + "_" + b + ".json", "{}\n");
                    }
                }
                /* Seed a default chain config so receive channels reset to
                 * per-track defaults (Ch 1-4). Without this, the upcoming
                 * loadChainConfigFromDir silently bails and the shim's
                 * slot.channel keeps stale values from the prior set —
                 * symptom: no audio on new sets until user toggles Recv Ch. */
                const defaultCfg = { slots: [] };
                for (let i = 0; i < SHADOW_UI_SLOTS; i++) {
                    defaultCfg.slots.push({
                        name: "",
                        channel: i + 1,
                        volume: 1.0,
                        forward_channel: -1,
                        muted: 0,
                        soloed: 0
                    });
                }
                host_write_file(newDir + "/shadow_chain_config.json",
                    JSON.stringify(defaultCfg, null, 2) + "\n");
            }

            /* 5. Switch directory and load chain config (volumes/channels/mute/solo) */
            const oldDir = activeSlotStateDir;
            activeSlotStateDir = newDir;
            debugLog("SET_CHANGED: " + oldDir + " -> " + newDir);
            loadChainConfigFromDir(newDir);

            /* 6. Two-pass reload: clear ALL old slots first (freeing memory),
             *    then load new slots. This reduces peak memory when switching
             *    between sets with heavy synths. */

            /* Pass 1: Clear all slots to free memory before loading anything new */
            debugLog("SET_CHANGED: pass 1 — clearing all slots");
            for (let i = 0; i < SHADOW_UI_SLOTS; i++) {
                setSlotParamWithTimeout(i, "clear", "", 1500);
            }

            /* Pass 2: Load new state for non-empty slots */
            debugLog("SET_CHANGED: pass 2 — loading new slot states");
            for (let i = 0; i < SHADOW_UI_SLOTS; i++) {
                const path = activeSlotStateDir + "/slot_" + i + ".json";
                if (host_file_exists(path)) {
                    const raw = host_read_file(path);
                    /* Non-empty state: try load_file with extended timeout + retry. */
                    if (raw && raw.length > 10) {
                        let loadOk = setSlotParamWithTimeout(i, "load_file", path, 1500);
                        if (!loadOk) {
                            debugLog("SET_CHANGED: load_file timeout slot " + (i + 1) + " path " + path + " (retry)");
                            loadOk = setSlotParamWithTimeout(i, "load_file", path, 3000);
                        }
                        if (loadOk) {
                            debugLog("SET_CHANGED: slot " + (i + 1) + " loaded");
                        } else {
                            debugLog("SET_CHANGED: slot " + (i + 1) + " not restored (load timeout)");
                        }
                    } else {
                        debugLog("SET_CHANGED: slot " + (i + 1) + " empty state (already cleared)");
                    }
                } else {
                    debugLog("SET_CHANGED: slot " + (i + 1) + " no state file (already cleared)");
                }
            }
            /* Refresh UI state immediately so display reflects new slot contents */
            for (let i = 0; i < SHADOW_UI_SLOTS; i++) {
                lastSlotModuleSignatures[i] = "";  /* force refresh */
                refreshSlotModuleSignature(i);
                /* Drop any pending user-cleared flag from the outgoing set;
                 * the new set's emptiness/non-emptiness is determined by its
                 * own files, not by what the user did before the switch. */
                slotUserCleared[i] = false;
                slotSeenLoaded[i] = false;
            }

            /* Suppress autosave briefly so async DSP settling doesn't
             * overwrite the freshly-written slot files */
            autosaveSuppressUntil = Date.now() + AUTOSAVE_SUPPRESS_MS;

            /* 7. Reload master FX modules from per-set state files.
             * This restore is always about the MASTER bus. Two things must be
             * reset first, because a Send FX editor (3 slots) may have been the
             * last-active bus when the set changed:
             *   - activeFxBus: setMasterFxSlotModule() is activeFxBus-relative, so
             *     a stale send bus would misdirect the master chain's modules to
             *     send_fx:* keys (loading heavy modules into send slots + firing the
             *     out-of-range fx4) and flood the blocking set_param channel.
             *   - masterFxConfig: it is rebuilt to activeFxBus.slotCount on editor
             *     entry, so after a 3-slot send editor it only has fx1..fx3. The
             *     loop below writes masterFxConfig["fx4"], which would be undefined
             *     → TypeError → the handler throws BEFORE clearing SHADOW_UI_FLAG_SET_CHANGED
             *     (step 11) → SET_CHANGED re-runs every tick → persistent global lag.
             * Rebuilding it for the 4 master slots makes the restore self-contained. */
            activeFxBus = FX_BUS.master;
            masterFxConfig = { fx1: { module: "" }, fx2: { module: "" },
                               fx3: { module: "" }, fx4: { module: "" } };
            for (let mfxi = 0; mfxi < 4; mfxi++) {
                const mfxPath = activeSlotStateDir + "/master_fx_" + mfxi + ".json";
                let mfxDspPath = "";
                let mfxModuleId = "";
                let mfxData = null;
                if (host_file_exists(mfxPath)) {
                    try {
                        const mfxRaw = host_read_file(mfxPath);
                        if (mfxRaw && mfxRaw.length > 10) {
                            mfxData = JSON.parse(mfxRaw);
                            mfxDspPath = mfxData.module_path || "";
                            mfxModuleId = mfxData.module_id || "";
                        }
                    } catch (e) {}
                }
                /* Load or unload the module */
                setMasterFxSlotModule(mfxi, mfxDspPath);
                const key = `fx${mfxi + 1}`;
                masterFxConfig[key].module = mfxModuleId;

                /* Restore plugin state/params if available */
                if (mfxData) {
                    try {
                        if (mfxDspPath && mfxData.state) {
                            const stateStr = (typeof mfxData.state === "string")
                                ? mfxData.state
                                : JSON.stringify(mfxData.state);
                            shadow_set_param(0, `master_fx:fx${mfxi + 1}:state`, stateStr);
                        }
                        if (mfxDspPath && mfxData.params) {
                            for (const [pk, pv] of Object.entries(mfxData.params)) {
                                shadow_set_param(0, `master_fx:fx${mfxi + 1}:${pk}`, String(pv));
                            }
                        }
                        if (mfxi === 0 && mfxData.lfos && typeof shadow_set_param === "function") {
                            for (let li = 1; li <= 2; li++) {
                                const lfoConfig = mfxData.lfos["lfo" + li];
                                if (!lfoConfig) continue;
                                restoreMasterFxLfo(li, lfoConfig);
                            }
                        }
                    } catch (e) {}
                }
                debugLog("SET_CHANGED: MFX " + mfxi + " -> " + (mfxModuleId || "(none)"));
            }

            /* 7b. Reload send FX chains + return levels for the new set. Uses
             * explicit send_fx:* keys, so it's independent of activeFxBus. */
            restoreSendFxFromFiles();
            /* 7c. Reload Move FX chains + strip levels for the new set. */
            restoreMoveFxFromFiles();

            /* 8. Refresh slot names from new autosave files */
            for (let i = 0; i < SHADOW_UI_SLOTS; i++) {
                slots[i].name = "";
                const raw = host_read_file(activeSlotStateDir + "/slot_" + i + ".json");
                if (raw) {
                    const m = raw.match(/"name"\s*:\s*"([^"]+)"/);
                    if (m && m[1]) slots[i].name = m[1];
                }
            }
            saveSlotsToConfig(slots);
            needsRedraw = true;

            /* 9. Overlay notification (~2 seconds) — but NOT in a standalone
             * session: there the set change is a project switch whose
             * LOADING screen already names the set, and this overlay popped
             * over the hosted tool right after resume (Josh, 2026-08-07).
             * The daily-driver install keeps it (set pages etc.). */
            if (setName && !standaloneSessionActive()) {
                showOverlay("Set Loaded", setName, 60);
            }

            /* 10. Load RNBO graph for this set (if RNBO is running) */
            loadRnboGraphFromDir(activeSlotStateDir);

            /* 10b. Request Link tempo override to match the new set's tempo.
             * link-subscriber picks this up and only applies when numPeers==1
             * (Move alone), so we don't clobber collaboration with Live. */
            if (uuid && setName) {
                try {
                    const songPath = "/data/UserData/UserLibrary/Sets/" + uuid + "/" + setName + "/Song.abl";
                    const songJson = host_read_file(songPath);
                    if (songJson) {
                        const m = songJson.match(/"tempo"\s*:\s*([0-9.]+)/);
                        if (m && m[1]) {
                            const bpm = parseFloat(m[1]);
                            if (bpm >= 20 && bpm <= 999) {
                                host_write_file("/data/UserData/schwung/desired-tempo", bpm.toFixed(4) + "\n");
                                debugLog("SET_CHANGED: requested Link tempo override " + bpm.toFixed(2) + " BPM");
                            }
                        }
                    }
                } catch (e) {
                    debugLog("SET_CHANGED: tempo-override write failed: " + e);
                }
            }

            /* 11. Clear flag */
            if (typeof shadow_clear_ui_flags === "function") {
                shadow_clear_ui_flags(SHADOW_UI_FLAG_SET_CHANGED);
            }
            debugLog("SET_CHANGED: reload complete");
            /* Select gate: a launch that switched sets WAITS for this reload
             * before resuming the tool (see tickSelectPhase) — resuming
             * earlier hands the tool a stale active-set view and its
             * set-mismatch reload never fires (hardware, 2026-08-06). */
            noteSetChangeReloaded();
}

/* Record that a SET_CHANGED reload ran, and for WHICH set: the index of a
 * Move-confirmed open, or -1 when the identity was anything else (a pending
 * request publishes a reload too, and that one must not release the hold).
 * The index is what lets a launch tell "the reload for my set already ran"
 * from "a reload ran". */
function noteSetChangeReloaded() {
    selectPhase.setChangeSeen = true;
    selectPhase.setChangeSeenIndex = -1;
    try {
        const rec = String(getSlotParam(0, "active_set_state") || "").split("\n");
        const idx = parseInt(rec[2], 10);
        if (rec[0].trim() === "open" && Number.isInteger(idx)) selectPhase.setChangeSeenIndex = idx;
    } catch (e) { /* unreadable: -1, the launch waits */ }
}

/* === Boot set-select gate: view + launch flow (state near the splash vars) === */

function enterSelectPhaseView() {
    selectPhase.active = true;
    selectPhase.launching = false;
    selectPhase.lastPad = -1;
    selectPhase.statusLine = "";
    selectPhase.awaitSetChange = false;
    selectPhase.setChangeSeen = false;
    selectPhase.setChangeSeenIndex = -1;
    selectPhase.setWaitTicks = 0;
    selectPhase.hookWaitTicks = 0;
    const _hpad = (typeof shadow_select_headless === "function")
        ? shadow_select_headless() : -1;
    if (_hpad >= 0) selectPhase.lastPad = _hpad;   /* name the TARGET from frame one */
    selectPhase.headless = _hpad >= 0;
    view = VIEWS.SELECT_PHASE;
    selectRefreshList();
}

/* Spawn the launcher's list script (names may have changed after a native
 * copy/delete flow); the JSON is picked up asynchronously in tickSelectPhase. */
function selectRefreshList() {
    if (typeof host_system_cmd !== "function" || !host_file_exists(SELECT_LIST_SH)) return;
    selectPhase.listPending = true;
    host_system_cmd('sh -c "rm -f ' + SELECT_LIST_JSON + '; sh ' + SELECT_LIST_SH + '"');
}

function selectParseList() {
    const raw = host_read_file(SELECT_LIST_JSON);
    if (!raw) return false;
    try {
        const j = JSON.parse(raw);
        if (j && typeof j === "object") {
            if (typeof j.title === "string" && j.title) selectPhase.title = j.title;
            if (j.names && typeof j.names === "object") selectPhase.names = j.names;
            if (typeof j.current === "number") selectPhase.current = j.current;
            return true;
        }
    } catch (e) {
        debugLog("select phase: list parse error: " + e);
    }
    return false;
}

function selectNameForIndex(idx) {
    if (idx < 0) return "";
    const n = selectPhase.names && selectPhase.names[String(idx)];
    return (typeof n === "string" && n) ? n : "New set";
}

/* Open the staged boot tool — the same resolution the open_tool_cmd handler
 * uses (hidden-INCLUSIVE scan: an explicit tool_id is a direct request). */
function selectOpenBootTool() {
    selectPhase.active = false;
    /* Drop any queued jump flags before the tool takes the surface. During a
     * long hold the user may have mashed escape gestures (Shift+Step13 →
     * JUMP_TO_TOOLS etc.); left pending, the first one fires right after the
     * resume and re-suspends the tool into the Tools menu — observed on
     * hardware as "dumped into Move native". SET_CHANGED (0x20) and
     * SAVE_STATE (0x08) are deliberately kept. */
    if (typeof shadow_clear_ui_flags === "function") {
        shadow_clear_ui_flags(0x01 | 0x02 | 0x04 | 0x10 | 0x40 | 0x80);
    }
    const cmdJson = host_read_file("/data/UserData/schwung/open_tool_cmd.json");
    let cmd = null;
    try { cmd = cmdJson ? JSON.parse(cmdJson) : null; } catch (e) { cmd = null; }
    if (!cmd || !cmd.tool_id) {
        debugLog("select phase: no staged open_tool_cmd — falling back to menu");
        parkOnToolsMenu();
        return;
    }
    /* Name the load: the select gate knows WHICH project is opening, so the
     * tool-load screen says so instead of a bare "Loading...". */
    {
        const _n = selectNameForIndex(selectPhase.lastPad >= 0 ? selectPhase.lastPad
                                                               : selectPhase.current);
        if (_n) overtakeLoadingLabel = "Loading " + _n;
    }

    /* Mid-session arming: the tool suspended itself before asking for the
     * picker (suspend_keeps_js park). Resume it rather than starting fresh —
     * its own resume edge detects a set-UUID change and reloads state, which
     * is exactly the project switch. */
    if (typeof suspendedOvertakes === "object" && suspendedOvertakes[cmd.tool_id]) {
        debugLog("select phase: resuming suspended tool " + cmd.tool_id);
        resumeOvertakeModule(cmd.tool_id);
        return;
    }
    const tool = scanForToolModules(true).find(t => t.id === cmd.tool_id);
    if (!tool) {
        debugLog("select phase: boot tool not found: " + cmd.tool_id);
        parkOnToolsMenu();
        return;
    }
    debugLog("select phase: opening boot tool " + cmd.tool_id);
    unloadModuleUi();
    startInteractiveTool(tool, cmd.file_path || "");
}

/* The shim reported a launch trigger (pad index, or 127 = resume current). */
function selectBeginLaunch(k) {
    selectPhase.launching = true;
    selectPhase.statusLine = "Preparing...";
    const chosen = String(k);
    selectPhase.lastPad = k;
    /* A selection that CHANGES the set must not resume the tool until the
     * host's SET_CHANGED reload has run (active_set.txt and slot state are
     * rewritten there). A same-index selection skips the wait. */
    selectPhase.awaitSetChange = (k !== selectPhase.current);
    /* Move often confirms the set INSIDE the shim's 700 ms launch-settle
     * window, so its reload has already run by the time the trigger lands.
     * Clearing "seen" here threw that away, and every such open then sat out
     * the ~6 s quiet timer below for a reload that had already happened
     * (device: about half of all opens). Keep it when the reload confirmed
     * THIS set; a reload for another set (tap one set, then another) or for a
     * still-pending request does not count. */
    selectPhase.setChangeSeen = selectPhase.setChangeSeen && selectPhase.setChangeSeenIndex === k;
    selectPhase.setWaitTicks = 0;

    /* End the phase FIRST: clear the SHM flag and the launcher's marker, so a
     * hook-triggered relaunch (or a crash recovery) direct-boots instead of
     * re-asking. From here on the selection is committed. */
    if (typeof shadow_select_phase_end === "function") shadow_select_phase_end();

    /* Future in-session relaunches (project switch, hook rewire) must boot
     * straight into the tool: stage boot_tool.json from the same command the
     * launcher staged for us. */
    const cmdJson = host_read_file("/data/UserData/schwung/open_tool_cmd.json");
    if (cmdJson) host_write_file(HOST_STATE_ROOT + "/boot_tool.json", cmdJson);

    if (typeof host_system_cmd === "function" && host_file_exists(SELECT_HOOK_SH)) {
        /* Overwrite any PREVIOUS selection's result with a pending marker
         * SYNCHRONOUSLY before spawning the hook. The old form deleted the
         * stale file inside the async command — and the tick poll could read
         * the previous result before that rm ever ran, skipping the hook
         * entirely (observed on hardware: resume 100 ms after the trigger,
         * no dbus-save, no wiring check). */
        host_write_file(SELECT_HOOK_JSON, '{"status": "pending"}');
        selectPhase.hookWaitTicks = SELECT_HOOK_TIMEOUT_TICKS;
        host_system_cmd('sh ' + SELECT_HOOK_SH + ' ' + chosen);
    } else {
        selectFinishLaunch();
    }
}

/* Hook said "open" (or there is no hook): resume/open the tool — but if the
 * selection switched sets, hold until the host's SET_CHANGED reload has run
 * (or a timeout passes: fail open rather than wedge). */
function selectFinishLaunch() {
    if (selectPhase.awaitSetChange && !selectPhase.setChangeSeen) {
        if (selectPhase.setWaitTicks === 0) {
            selectPhase.setWaitTicks = 300;      /* ~10 s of QUIET (no flag) */
            selectPhase.setWaitHardTicks = 900;  /* ~30 s absolute cap */
            selectPhase.statusLine = "Loading set...";
            debugLog("select phase: waiting for SET_CHANGED before resume");
        }
        return;   /* tickSelectPhase keeps calling until seen or timeout */
    }
    selectOpenBootTool();
}

/* Per-tick work while the phase is active. Called from tick() before the view
 * dispatch; the SELECT_PHASE view draws every frame like the splash does. */
function tickSelectPhase() {
    /* The select screen's tick block early-returns before the main flag
     * handlers, so a set switch made from the picker must be processed HERE
     * or it deadlocks the launch hold (see processSetChangedFlag's banner). */
    processSetChangedFlag();

    /* Async list refresh landed? */
    if (selectPhase.listPending && selectParseList()) {
        selectPhase.listPending = false;
    }

    /* Launch trigger from the shim? */
    if (!selectPhase.launching && typeof shadow_select_get_launch === "function") {
        const k = shadow_select_get_launch();
        if (k !== -1) selectBeginLaunch(k);
    }

    /* Waiting on the post-selection hook. The result file starts as a
     * synchronously-written {"status": "pending"} marker so a PREVIOUS
     * selection's result can never be mistaken for this one's. */
    if (selectPhase.launching && selectPhase.hookWaitTicks > 0) {
        selectPhase.hookWaitTicks--;
        const raw = host_file_exists(SELECT_HOOK_JSON) ? host_read_file(SELECT_HOOK_JSON) : null;
        let status = null;
        if (raw) {
            status = "open";   /* malformed = fail-open */
            try {
                const j = JSON.parse(raw);
                if (j && typeof j.status === "string") status = j.status;
            } catch (e) { /* keep fail-open */ }
            if (status === "pending") status = null;   /* hook still running */
        }
        if (status) {
            selectPhase.hookWaitTicks = 0;
            if (status === "relaunch") {
                /* The hook is restarting Move (set rewritten); this process
                 * dies with the session iteration and the next boot goes
                 * straight into the tool. Just keep the status screen up. */
                selectPhase.statusLine = "Restarting...";
                debugLog("select phase: hook requested relaunch");
            } else {
                selectFinishLaunch();
            }
        } else if (selectPhase.hookWaitTicks === 0) {
            /* Hook never answered — fail OPEN (the tool is more useful than a
             * frozen select screen; the set may just lack the hook's rewiring). */
            debugLog("select phase: hook timeout — opening tool anyway");
            selectFinishLaunch();
        }
    }

    /* Set-change hold: the hook said "open" but the selection switched sets —
     * resume only after the host's SET_CHANGED reload ran. Move writes
     * Settings.json LAZILY, so detection can lag past any fixed timeout
     * (observed: the reload arrived the same millisecond a 5 s fail-open
     * resumed the tool, and the two trampled each other). While the shim's
     * SET_CHANGED flag is RAISED the reload is detected-but-unprocessed —
     * never resume under it; the countdown only runs while nothing is
     * visibly pending, with a hard cap so a phantom flag cannot wedge us. */
    if (selectPhase.launching && selectPhase.setWaitTicks > 0) {
        const setChangePending =
            (typeof shadow_get_ui_flags === "function") &&
            (shadow_get_ui_flags() & 0x20) !== 0;   /* SHADOW_UI_FLAG_SET_CHANGED */
        selectPhase.setWaitHardTicks--;
        if (selectPhase.setChangeSeen) {
            selectFinishLaunch();
        } else if (selectPhase.setWaitHardTicks <= 0) {
            debugLog("select phase: SET_CHANGED hard timeout — resuming anyway");
            selectPhase.awaitSetChange = false;
            selectFinishLaunch();
        } else if (!setChangePending && --selectPhase.setWaitTicks === 0) {
            debugLog("select phase: no set change materialized — resuming anyway");
            selectPhase.awaitSetChange = false;
            selectFinishLaunch();
        }
    }
}

/* Both states of the select phase are "something is loading", so both draw the
 * shared loading screen: the set's name, and the stage under it. (The actuator
 * run is named from frame one — shadow_select_headless returns the armed pad.)
 * The phase TITLE is not drawn here: the loading screen carries its own
 * header, and a second title line said nothing the name did not. */
function drawSelectPhase() {
    /* ⭐ A HEADLESS run is a tool switching sets on its own behalf, and the
     * tool has already put ITS loading screen up — the last frame it drew
     * before suspending, which stays in the framebuffer. Drawing ours over it
     * made one load read as two products in two faces (Josh, 2026-09-22: "can
     * we have one screen that just say 'Loading / Name' and under it, which
     * part is being loaded?"). So draw nothing: the tool's frame IS the
     * loading screen. A boot selection (not headless) still draws ours. */
    if (selectPhase.headless) return;
    drawLoadingScreen(selectNameForIndex(selectPhase.lastPad >= 0 ? selectPhase.lastPad
                                                                  : selectPhase.current),
                      selectPhase.statusLine ||
                      (selectPhase.launching ? "Preparing..." : "Loading set..."));
}

/* Draw component edit view (presets, params) */
function drawComponentEdit() {
    clear_screen();

    /* Get component info */
    const cfg = chainConfigs[selectedSlot];
    const moduleData = cfg && cfg[editingComponentKey];
    const moduleName = moduleData ? moduleData.module.toUpperCase() : "Unknown";

    /* Get display name from DSP if available */
    const prefix = editingComponentKey === "midiFx" ? "midi_fx1" : editingComponentKey;
    const displayName = getSlotParam(selectedSlot, `${prefix}:name`) || moduleName;

    /* Build header: S#: Module: Bank (preset selection shows bank/soundfont) */
    const abbrev = moduleData ? getModuleDisplayName(moduleData.module) : moduleName;
    const bankName = getSlotParam(selectedSlot, `${prefix}:bank_name`) || displayName;
    const headerText = fitModuleLine(`S${selectedSlot + 1}: `, abbrev, `: ${bankName}`, 24);
    drawHeader(headerText);

    const centerY = 32;

    /* Check for load error.
     * ⚠ Read only when it can matter. This used to read `synth_error` on every
     * draw of this screen and then discard it unless the component was the
     * generator — a blocking round trip per frame for a value that was usually
     * thrown away. Same output, one fewer read. */
    const synthError = (editingComponentKey === "synth")
        ? readComponentError((k) => getSlotParam(selectedSlot, k), "synth")
        : null;
    if (synthError) {
        const titleText = "ERROR LOADING";
        const titleX = Math.floor((SCREEN_WIDTH - titleText.length * 5) / 2);
        print(titleX, centerY - 10, titleText, 1);

        const errorText = truncateText(synthError, 24);
        const errorX = Math.floor((SCREEN_WIDTH - errorText.length * 5) / 2);
        print(errorX, centerY + 2, errorText, 1);

        drawFooter({left: "Back: done"});
        return;
    }

    /* Re-fetch preset count if zero (module may still be loading) */
    if (editComponentPresetCount === 0) {
        const countStr = getSlotParam(selectedSlot, `${prefix}:preset_count`);
        const newCount = countStr ? parseInt(countStr) : 0;
        if (newCount > 0) {
            editComponentPresetCount = newCount;
            const presetStr = getSlotParam(selectedSlot, `${prefix}:preset`);
            editComponentPreset = presetStr ? parseInt(presetStr) : 0;
            editComponentPresetName = getSlotParam(selectedSlot, `${prefix}:preset_name`) || "";
        }
    }

    if (editComponentPresetCount > 0) {
        /* Show preset number */
        const presetNum = `${editComponentPreset + 1}/${editComponentPresetCount}`;
        const numX = Math.floor((SCREEN_WIDTH - presetNum.length * 5) / 2);
        print(numX, centerY - 8, presetNum, 1);

        /* Show preset name */
        const name = truncateText(editComponentPresetName || "(unnamed)", 22);
        const nameX = Math.floor((SCREEN_WIDTH - name.length * 5) / 2);
        print(nameX, centerY + 4, name, 1);

        /* Draw navigation arrows */
        print(4, centerY - 2, "<", 1);
        print(SCREEN_WIDTH - 10, centerY - 2, ">", 1);
    } else {
        /* No presets - show message */
        const msg = "No presets";
        const msgX = Math.floor((SCREEN_WIDTH - msg.length * 5) / 2);
        print(msgX, centerY, msg, 1);
    }

    /* Show hint at bottom */
    drawFooter({left: "Back: done", right: "Jog: preset"});
}

/* Draw chain settings view */
/* drawChainSettings() -> shadow_ui_settings.mjs */

/* Draw knob assignment editor - list of 8 knobs with their assignments */
function drawKnobEditor() {
    clear_screen();
    drawHeader(`S${knobEditorSlot + 1} Knobs`);

    const listY = LIST_TOP_Y;
    const lineHeight = 10;
    const maxVisible = Math.floor((FOOTER_RULE_Y - LIST_TOP_Y) / lineHeight);

    /* List all 8 knobs */
    const items = [];
    for (let i = 0; i < NUM_KNOBS; i++) {
        items.push({
            type: "knob",
            label: `Knob ${i + 1}`,
            assignment: knobEditorAssignments[i]
        });
    }

    /* Calculate scroll offset */
    let scrollOffset = 0;
    if (knobEditorIndex >= maxVisible) {
        scrollOffset = knobEditorIndex - maxVisible + 1;
    }

    for (let i = 0; i < maxVisible && (i + scrollOffset) < items.length; i++) {
        const itemIdx = i + scrollOffset;
        const item = items[itemIdx];
        const y = listY + i * lineHeight;
        const isSelected = itemIdx === knobEditorIndex;

        if (isSelected) {
            fill_rect(0, y - 1, SCREEN_WIDTH, LIST_HIGHLIGHT_HEIGHT, 1);
        }

        const labelColor = isSelected ? 0 : 1;
        print(LIST_LABEL_X, y, item.label, labelColor);

        /* Show assignment on the right */
        if (item.type === "knob") {
            const value = getKnobAssignmentLabel(item.assignment);
            const truncValue = truncateText(value, 12);
            const valueX = SCREEN_WIDTH - truncValue.length * 5 - 4;
            print(valueX, y, truncValue, labelColor);
        }
    }

    drawFooter({left: "Back: cancel", right: "Click: edit"});
}

/* Draw param picker - select target then param for knob assignment */
function drawKnobParamPicker() {
    clear_screen();
    const knobNum = knobEditorIndex + 1;

    if (knobParamPickerFolder === null) {
        /* Main view - show available targets */
        drawHeader(`Knob ${knobNum} Target`);

        const targets = getKnobTargets(knobEditorSlot);
        drawMenuList({
            items: targets,
            selectedIndex: knobParamPickerIndex,
            listArea: { topY: LIST_TOP_Y, bottomY: FOOTER_RULE_Y },
            getLabel: (item) => item.name,
            getValue: () => ""
        });

        drawFooter({left: "Back: cancel", right: "Click: select"});
    } else if (knobParamPickerHierarchy && knobParamPickerLevel) {
        /* Hierarchy mode - show current level */
        const levelDef = knobParamPickerHierarchy.levels[knobParamPickerLevel];
        const levelLabel = levelDef && levelDef.label ? levelDef.label : knobParamPickerLevel;
        drawHeader(`K${knobNum}: ${levelLabel}`);

        drawMenuList({
            items: knobParamPickerParams,
            selectedIndex: knobParamPickerIndex,
            listArea: { topY: LIST_TOP_Y, bottomY: FOOTER_RULE_Y },
            getLabel: (item) => item.type === "nav" ? `${item.label} >` : item.label,
            getValue: () => ""
        });

        const hasNav = knobParamPickerParams.some(p => p.type === "nav");
        drawFooter(hasNav ? {left: "Back: up", right: "Click: select"} : {left: "Back: up", right: "Click: assign"});
    } else {
        /* Flat mode - show params for selected target */
        drawHeader(`Knob ${knobNum} Param`);

        /* Get params for this target */
        if (knobParamPickerParams.length === 0) {
            knobParamPickerParams = getKnobParamsForTarget(knobEditorSlot, knobParamPickerFolder);
        }

        drawMenuList({
            items: knobParamPickerParams,
            selectedIndex: knobParamPickerIndex,
            listArea: { topY: LIST_TOP_Y, bottomY: FOOTER_RULE_Y },
            getLabel: (item) => item.label,
            getValue: () => ""
        });

        drawFooter({left: "Back: targets", right: "Click: assign"});
    }
}

function drawDynamicParamPicker() {
    clear_screen();

    if (dynamicPickerMode === "param") {
        drawHeader("Select Param");
        drawMenuList({
            items: dynamicPickerParams,
            selectedIndex: dynamicPickerIndex,
            listArea: { topY: LIST_TOP_Y, bottomY: FOOTER_RULE_Y },
            getLabel: (item) => item.label || item.key || "",
            getValue: () => ""
        });
        drawFooter({left: "Back: targets", right: "Click: select"});
    } else {
        drawHeader("Select Target");
        drawMenuList({
            items: dynamicPickerTargets,
            selectedIndex: dynamicPickerIndex,
            listArea: { topY: LIST_TOP_Y, bottomY: FOOTER_RULE_Y },
            getLabel: (item) => item.label || item.id || "",
            getValue: () => ""
        });
        drawFooter({left: "Back: cancel", right: "Click: select"});
    }
}

/* ========== Master Preset Draw Functions ========== */

/* drawMasterNamePreview, drawMasterConfirmOverwrite, drawMasterConfirmDelete,
 * drawMasterFxSettingsMenu -> shadow_ui_master_fx.mjs */

/* ========== Help Viewer Draw Functions ========== */

function drawHelpList() {
    const frame = helpNavStack[helpNavStack.length - 1];
    drawHeader(truncateText(frame.title, 18));

    drawMenuList({
        items: frame.items,
        selectedIndex: frame.selectedIndex,
        getLabel: (item) => item.title,
        getValue: () => "",
        listArea: { topY: LIST_TOP_Y, bottomY: FOOTER_RULE_Y },
        valueAlignRight: true
    });

    const backTarget = helpNavStack.length > 1
        ? helpNavStack[helpNavStack.length - 2].title
        : "Settings";
    drawFooter("Back: " + backTarget);
}

function drawHelpDetail() {
    const frame = helpNavStack[helpNavStack.length - 1];
    const item = frame.items[frame.selectedIndex];
    drawHeader(truncateText(item.title, 18));

    if (helpDetailScrollState) {
        drawScrollableText({
            state: helpDetailScrollState,
            topY: LIST_TOP_Y,
            bottomY: FOOTER_RULE_Y,
            actionY: -1
        });
    }

    const backTarget = helpNavStack.length > 1
        ? helpNavStack[helpNavStack.length - 2].title
        : "Settings";
    drawFooter("Back: " + backTarget);
}

/* ========== End Master Preset Draw Functions ========== */

/* drawGlobalSettings() -> shadow_ui_settings.mjs */

/* drawMasterFx(), drawMasterFxModuleSelect() -> shadow_ui_master_fx.mjs */

/* ============================================================================
 * Populate shared context for extracted view modules.
 * Modules access ctx properties *inside function bodies*, not at import time.
 * ============================================================================ */
(function populateCtx() {
    /* Shared state - use defineProperty so modules read/write the live variables */
    Object.defineProperty(_ctx, 'selectedSlot', {
        get() { return selectedSlot; }, set(v) { selectedSlot = v; }, enumerable: true
    });
    Object.defineProperty(_ctx, 'slots', {
        get() { return slots; }, set(v) { slots = v; }, enumerable: true
    });
    Object.defineProperty(_ctx, 'needsRedraw', {
        get() { return needsRedraw; }, set(v) { needsRedraw = v; }, enumerable: true
    });
    Object.defineProperty(_ctx, 'slotDirtyCache', {
        get() { return slotDirtyCache; }, enumerable: true
    });
    Object.defineProperty(_ctx, 'patches', {
        get() { return patches; }, set(v) { patches = v; }, enumerable: true
    });
    Object.defineProperty(_ctx, 'selectedPatch', {
        get() { return selectedPatch; }, set(v) { selectedPatch = v; }, enumerable: true
    });
    Object.defineProperty(_ctx, 'view', {
        get() { return view; }, set(v) { view = v; }, enumerable: true
    });

    /* Constants */
    _ctx.VIEWS = VIEWS;
    _ctx.DEFAULT_SLOTS = DEFAULT_SLOTS;
    _ctx.KNOB_BASE_STEP_FLOAT = KNOB_BASE_STEP_FLOAT;

    /* Master FX state (read/write) */
    Object.defineProperty(_ctx, 'masterFxConfig', {
        get() { return masterFxConfig; }, set(v) { masterFxConfig = v; }, enumerable: true
    });
    Object.defineProperty(_ctx, 'MASTER_FX_OPTIONS', {
        get() { return MASTER_FX_OPTIONS; }, set(v) { MASTER_FX_OPTIONS = v; }, enumerable: true
    });
    Object.defineProperty(_ctx, 'selectedMasterFxComponent', {
        get() { return selectedMasterFxComponent; }, set(v) { selectedMasterFxComponent = v; }, enumerable: true
    });
    Object.defineProperty(_ctx, 'selectingMasterFxModule', {
        get() { return selectingMasterFxModule; }, set(v) { selectingMasterFxModule = v; }, enumerable: true
    });

    /* Master FX state (read-only for module) */
    Object.defineProperty(_ctx, 'masterShowingNamePreview', {
        get() { return masterShowingNamePreview; }, enumerable: true
    });
    Object.defineProperty(_ctx, 'masterConfirmingOverwrite', {
        get() { return masterConfirmingOverwrite; }, enumerable: true
    });
    Object.defineProperty(_ctx, 'masterConfirmingDelete', {
        get() { return masterConfirmingDelete; }, enumerable: true
    });
    Object.defineProperty(_ctx, 'helpDetailScrollState', {
        get() { return helpDetailScrollState; }, enumerable: true
    });
    Object.defineProperty(_ctx, 'helpNavStack', {
        get() { return helpNavStack; }, enumerable: true
    });
    Object.defineProperty(_ctx, 'inMasterPresetPicker', {
        get() { return inMasterPresetPicker; }, enumerable: true
    });
    Object.defineProperty(_ctx, 'inMasterFxSettingsMenu', {
        get() { return inMasterFxSettingsMenu; }, enumerable: true
    });
    Object.defineProperty(_ctx, 'currentMasterPresetName', {
        get() { return currentMasterPresetName; }, enumerable: true
    });
    Object.defineProperty(_ctx, 'selectedMasterFxSetting', {
        get() { return selectedMasterFxSetting; }, enumerable: true
    });
    Object.defineProperty(_ctx, 'selectedMasterFxModuleIndex', {
        get() { return selectedMasterFxModuleIndex; }, enumerable: true
    });
    Object.defineProperty(_ctx, 'masterPresets', {
        get() { return masterPresets; }, enumerable: true
    });
    Object.defineProperty(_ctx, 'selectedMasterPresetIndex', {
        get() { return selectedMasterPresetIndex; }, enumerable: true
    });
    Object.defineProperty(_ctx, 'masterPendingSaveName', {
        get() { return masterPendingSaveName; }, enumerable: true
    });
    Object.defineProperty(_ctx, 'masterNamePreviewIndex', {
        get() { return masterNamePreviewIndex; }, enumerable: true
    });
    Object.defineProperty(_ctx, 'masterConfirmIndex', {
        get() { return masterConfirmIndex; }, enumerable: true
    });

    /* Components follow the active bus (master: 4 slots, sends: 3). */
    Object.defineProperty(_ctx, 'MASTER_FX_CHAIN_COMPONENTS', {
        get() { return activeFxBus.components; }, enumerable: true
    });
    /* Active FX bus descriptor (master/sendA/sendB) for the generic editor. */
    Object.defineProperty(_ctx, 'activeFxBus', {
        get() { return activeFxBus; }, set(v) { if (v) activeFxBus = v; }, enumerable: true
    });

    /* Utility functions */
    /*
     * ⚠⚠ THE SAMPLE READER, HANDED TO THE BINDING — and the host needs it for
     * the same reason dAVEBOx does, which is why it is here rather than left as
     * a fork-only member.
     *
     * `wav_io_qjs.mjs` self-registers through its own RELATIVE `./wav_peaks.mjs`,
     * which reaches whichever module instance THAT file resolved. The grid's
     * peaks PUMP (binding_movy) and its DRAWER (viz_draw) share a different one
     * whenever the two are reached by different specifiers — and on a device
     * carrying two complete installs, they were. The binding registers whatever
     * arrives here into the instance it and the drawer actually use, so the
     * picture no longer depends on module identity working out.
     */
    _ctx.wavPeaksIo = WAV_QJS_IO;
    _ctx.setView = setView;
    _ctx.getSlotParam = getSlotParam;
    /* The knob grid's value rotation: one bulk read per lap (param_pages). */
    _ctx.getSlotParams = getSlotParamsAligned;
    _ctx.setSlotParam = setSlotParam;
    _ctx.updateFocusedSlot = updateFocusedSlot;
    _ctx.getMasterFxDisplayName = () => getMasterFxDisplayName();
    _ctx.saveSlotsToConfig = (...args) => saveSlotsToConfig(...args);
    _ctx.fetchKnobMappings = (...args) => fetchKnobMappings(...args);
    _ctx.invalidateKnobContextCache = (...args) => invalidateKnobContextCache(...args);
    _ctx.loadChainConfigFromSlot = (...args) => loadChainConfigFromSlot(...args);
    _ctx.getSlotStateWithRetry = (...args) => getSlotStateWithRetry(...args);
    _ctx.showWarning = (...args) => showWarning(...args);

    /* Master FX functions */
    _ctx.scanForAudioFxModules = (...args) => scanForAudioFxModules(...args);
    _ctx.loadMasterFxChainConfig = (...args) => loadMasterFxChainConfig(...args);
    _ctx.getMasterFxSlotModule = (...args) => getMasterFxSlotModule(...args);
    _ctx.getMasterFxParam = (...args) => getMasterFxParam(...args);
    _ctx.getModuleAbbrev = (...args) => getModuleAbbrev(...args);
    _ctx.getModuleDisplayName = (...args) => getModuleDisplayName(...args);
    _ctx.fitModuleName = (...args) => fitModuleName(...args);
    /* ---- the knob grid (shadow_ui_param_pages.mjs) ----
     * Everything it needs from this file, and nothing it does not. Three
     * upstream entries with no fork equivalent -- userPresetHeaderMark,
     * runSlotAction, openEnumPicker -- are deliberately absent; each has a
     * documented fallback in that module (the module's own patch name, an
     * inert menu row, and the list editor respectively). See
     * docs/PARAM_PAGES.md. getModuleDisplayName is answered (above): a module
     * is named in full wherever it is named. */
    _ctx.evaluateVisibilityCondition = (...args) => evaluateVisibilityCondition(...args);
    /* The header keeps the PATCH name here — the chain editor you came through
     * already named the module. davebox answers false (its entry paths never
     * show a chain editor); stated explicitly on both sides so the seam pin
     * sees a decision, not drift. */
    _ctx.headerPresetName = true;
    _ctx.isParamModulated = (slot, fullKey) => isHierarchyParamModulated(slot, fullKey);
    /*
     * Load a module-supplied CARD DRAWER, for a parameter that declared one.
     *
     * The library cannot read a file and must not try, so this is injected the
     * same way isParamModulated is. It resolves the script against the module
     * that is actually loaded — the same base path the fullscreen canvas uses —
     * and returns the named export, or null.
     *
     * ⚠ CALLED FROM THE GESTURE, NEVER FROM THE DRAW. page_controller warms it
     * on touch and on turn and caches the answer, including a null. There is no
     * module script resident while the grid is up and shadow_load_ui_module
     * has no cache of its own, so a load from the draw path would evaluate the
     * script on every frame of a knob turn.
     */
    _ctx.loadCardScript = (slot, component, scriptPath, exportRef) => {
        if (!scriptPath || !exportRef) return null;
        return loadCardDrawer(
            resolveCardScriptPath(slot, component, scriptPath), exportRef);
    };
    _ctx.isMuteHeld = () => hostMuteHeld;
    /* A view that paces its own redraws can ask for one. The global gate draws
     * every other tick unless this is set, and a knob turn on the grid sets
     * nothing else. */
    _ctx.requestRedraw = () => { needsRedraw = true; };
    _ctx.openParamEditor = (slot, fullKey, meta) => openParamEditorFromGrid(slot, fullKey, meta);
    _ctx.isTextEntryActive = () => isTextEntryActive();
    _ctx.drawTextEntry = () => drawTextEntry();
    _ctx.drawHelpDetail = () => drawHelpDetail();
    _ctx.drawHelpList = () => drawHelpList();
    _ctx.getMasterFxSettingsItems = () => getMasterFxSettingsItems();
    _ctx.getMasterFxSettingValue = (...args) => getMasterFxSettingValue(...args);

    /* Tools state */
    Object.defineProperty(_ctx, 'toolModules', {
        get() { return toolModules; }, set(v) { toolModules = v; }, enumerable: true
    });
    Object.defineProperty(_ctx, 'toolsMenuIndex', {
        get() { return toolsMenuIndex; }, set(v) { toolsMenuIndex = v; }, enumerable: true
    });
    Object.defineProperty(_ctx, 'toolBrowserState', {
        get() { return toolBrowserState; }, enumerable: true
    });
    Object.defineProperty(_ctx, 'toolAvailableEngines', {
        get() { return toolAvailableEngines; }, enumerable: true
    });
    Object.defineProperty(_ctx, 'toolEngineIndex', {
        get() { return toolEngineIndex; }, enumerable: true
    });
    Object.defineProperty(_ctx, 'toolActiveTool', {
        get() { return toolActiveTool; }, enumerable: true
    });
    Object.defineProperty(_ctx, 'toolSelectedFile', {
        get() { return toolSelectedFile; }, enumerable: true
    });
    Object.defineProperty(_ctx, 'toolSelectedEngine', {
        get() { return toolSelectedEngine; }, enumerable: true
    });
    Object.defineProperty(_ctx, 'toolProcessStartTime', {
        get() { return toolProcessStartTime; }, enumerable: true
    });
    Object.defineProperty(_ctx, 'toolFileDurationSec', {
        get() { return toolFileDurationSec; }, enumerable: true
    });
    Object.defineProperty(_ctx, 'toolStemsFound', {
        get() { return toolStemsFound; }, enumerable: true
    });
    Object.defineProperty(_ctx, 'toolExpectedStems', {
        get() { return toolExpectedStems; }, enumerable: true
    });
    Object.defineProperty(_ctx, 'toolProcessingDots', {
        get() { return toolProcessingDots; }, set(v) { toolProcessingDots = v; }, enumerable: true
    });
    Object.defineProperty(_ctx, 'toolResultSuccess', {
        get() { return toolResultSuccess; }, enumerable: true
    });
    Object.defineProperty(_ctx, 'toolResultMessage', {
        get() { return toolResultMessage; }, enumerable: true
    });
    Object.defineProperty(_ctx, 'toolStemFiles', {
        get() { return toolStemFiles; }, enumerable: true
    });
    Object.defineProperty(_ctx, 'toolStemReviewIndex', {
        get() { return toolStemReviewIndex; }, enumerable: true
    });
    Object.defineProperty(_ctx, 'toolStemKept', {
        get() { return toolStemKept; }, enumerable: true
    });
    Object.defineProperty(_ctx, 'toolSetList', {
        get() { return toolSetList; }, enumerable: true
    });
    Object.defineProperty(_ctx, 'toolSetPickerIndex', {
        get() { return toolSetPickerIndex; }, enumerable: true
    });
    Object.defineProperty(_ctx, 'toolSelectedSetName', {
        get() { return toolSelectedSetName; }, enumerable: true
    });
    _ctx.menuLayoutDefaults = menuLayoutDefaults;
    _ctx.debugLog = debugLog;

    /* Store state */
    Object.defineProperty(_ctx, 'storePickerResultTitle', {
        get() { return storePickerResultTitle; }, enumerable: true
    });
    Object.defineProperty(_ctx, 'storePickerMessage', {
        get() { return storePickerMessage; }, enumerable: true
    });
    _ctx.drawStatusOverlay = (...args) => drawStatusOverlay(...args);
    _ctx.createScrollableText = (...args) => createScrollableText(...args);
    _ctx.drawScrollableText = (...args) => drawScrollableText(...args);
    _ctx.wrapText = (...args) => wrapText(...args);

    /* Overtake session state (for tools menu "Resume" indicator) */
    Object.defineProperty(_ctx, 'overtakeModuleLoaded', {
        get() { return overtakeModuleLoaded; }, enumerable: true
    });
    Object.defineProperty(_ctx, 'overtakeModulePath', {
        get() { return overtakeModulePath; }, enumerable: true
    });

    /* Chain settings state */
    Object.defineProperty(_ctx, 'showingNamePreview', {
        get() { return showingNamePreview; }, enumerable: true
    });
    Object.defineProperty(_ctx, 'pendingSaveName', {
        get() { return pendingSaveName; }, enumerable: true
    });
    Object.defineProperty(_ctx, 'namePreviewIndex', {
        get() { return namePreviewIndex; }, enumerable: true
    });
    Object.defineProperty(_ctx, 'confirmingOverwrite', {
        get() { return confirmingOverwrite; }, enumerable: true
    });
    Object.defineProperty(_ctx, 'confirmingDelete', {
        get() { return confirmingDelete; }, enumerable: true
    });
    Object.defineProperty(_ctx, 'confirmIndex', {
        get() { return confirmIndex; }, enumerable: true
    });
    Object.defineProperty(_ctx, 'selectedChainSetting', {
        get() { return selectedChainSetting; }, enumerable: true
    });
    Object.defineProperty(_ctx, 'editingChainSettingValue', {
        get() { return editingChainSettingValue; }, enumerable: true
    });
    _ctx.getChainSettingsItems = (...args) => getChainSettingsItems(...args);
    _ctx.getChainSettingValue = (...args) => getChainSettingValue(...args);

    /* Global settings state */
    Object.defineProperty(_ctx, 'globalSettingsInSection', {
        get() { return globalSettingsInSection; }, enumerable: true
    });
    Object.defineProperty(_ctx, 'globalSettingsSectionIndex', {
        get() { return globalSettingsSectionIndex; }, enumerable: true
    });
    Object.defineProperty(_ctx, 'globalSettingsItemIndex', {
        get() { return globalSettingsItemIndex; }, enumerable: true
    });
    Object.defineProperty(_ctx, 'globalSettingsEditing', {
        get() { return globalSettingsEditing; }, enumerable: true
    });
    _ctx.GLOBAL_SETTINGS_SECTIONS = GLOBAL_SETTINGS_SECTIONS;

    /* View transitions - bound lazily since some may be defined after this block */
    _ctx.enterChainEdit = (...args) => enterChainEdit(...args);
    _ctx.enterPatchBrowser = (...args) => _enterPatchBrowser(...args);
    _ctx.enterMasterFxSettings = (...args) => enterMasterFxSettings(...args);
    _ctx.enterFxBusEditor = (...args) => enterFxBusEditor(...args);
    _ctx.enterFxBusPicker = () => enterFxBusPicker();
    _ctx.enterSendFxHierarchyEditor = (...args) => enterSendFxHierarchyEditor(...args);
})();

/* Delegate draw/enter functions to extracted modules */
function drawPatches() { _drawPatches(); }
function drawPatchDetail() { _drawPatchDetail(); }
function drawComponentParams() { _drawComponentParams(); }
function drawPresets() { _drawPresets(); }
function drawPresetDetail() { _drawPresetDetail(); }
function enterPresetBrowser(...args) { _enterPresetBrowser(...args); }
function enterPatchBrowser(slotIndex) { _enterPatchBrowser(slotIndex); }
function enterPatchDetail(slotIndex, patchIndex) { _enterPatchDetail(slotIndex, patchIndex); }
function enterComponentParams(slot, component) { _enterComponentParams(slot, component); }
function applyPatchSelection() { _applyPatchSelection(); }
function drawMasterFx() { _drawMasterFx(); }
function getMasterFxDisplayName() { return _getMasterFxDisplayName(); }
function enterMasterFxSettings() { _enterMasterFxSettings(); }

/* Enter the generic FX editor for a bus (master/sendA/sendB). Sets the active
 * bus descriptor, then runs the shared Master-FX-style editor entry. */
function enterFxBusEditor(busId) {
    /* Stash the outgoing bus's loaded-preset name, then restore the incoming
     * bus's — keeps the preset name + overwrite target per-bus so a master
     * preset (e.g. SPECTRA) can't preselect overwrite on a send save. */
    if (activeFxBus && activeFxBus.id) fxBusPresetName[activeFxBus.id] = currentMasterPresetName;
    activeFxBus = FX_BUS[busId] || FX_BUS.master;
    currentMasterPresetName = fxBusPresetName[activeFxBus.id] || "";
    masterOverwriteTargetIndex = -1;
    enterMasterFxSettings();
}

let fxBusPickerIndex = 0;
function enterFxBusPicker() {
    fxBusPickerIndex = 0;
    view = VIEWS.FX_BUS_PICKER;
    needsRedraw = true;
}
function drawFxBusPicker() {
    clear_screen();
    drawHeader("FX Buses");
    const items = [
        { label: "Master FX", value: getMasterFxDisplayName() },
        { label: "Send FX A", value: "" },
        { label: "Send FX B", value: "" },
    ];
    for (let mv = 1; mv <= MOVE_FX_SLOTS_JS; mv++) {
        items.push({ label: "Move " + mv + " FX", value: "" });
    }
    drawMenuList({
        items,
        selectedIndex: fxBusPickerIndex,
        listArea: { topY: LIST_TOP_Y, bottomY: FOOTER_RULE_Y },
        getLabel: (item) => item.label,
        getValue: (item) => item.value,
        valueAlignRight: true
    });
    drawFooter("Back: exit");
}
function scanForToolModules(includeHidden) { return _scanForToolModules(includeHidden); }
/* Park the UI on the Tools menu without announcing — for the paths where the
 * display is leaving for Move native (suspend/exit) or recovering from an
 * error, i.e. every place that used to park on the deleted SLOTS root view
 * (P5). The list is scanned so the menu draws correctly if the parked view
 * does become visible (select gate, error recovery). */
function parkOnToolsMenu() {
    toolModules = scanForToolModules();
    /* In a session, the same list enterToolsMenu shows there: an error that
     * parks here must still offer the way back, and nothing that is refused. */
    if (standaloneSessionActive()) toolModules = sessionToolsMenu(toolModules, []);
    toolsMenuIndex = 0;
    setView(VIEWS.TOOLS);
}

/* The module the live session runs, as its launcher staged it for the boot
 * open (selectOpenBootTool reads the same file). Null when none is staged. */
function sessionBootToolId() {
    try {
        const raw = host_read_file("/data/UserData/schwung/open_tool_cmd.json");
        const cmd = raw ? JSON.parse(raw) : null;
        return (cmd && typeof cmd.tool_id === "string" && cmd.tool_id) ? cmd.tool_id : null;
    } catch (e) {
        return null;
    }
}

/* ⭐ INSIDE A LIVE SESSION THIS MENU IS ONLY THE WAY BACK. It is where
 * suspending the session lands, and it is how the session resumes, so it lists
 * what this session parked and the session's own module, and nothing else. The
 * own module is listed even when nothing is parked -- a load that failed, or an
 * error the UI recovered from by parking here -- or the menu is empty and the
 * session has no way back but a restart. It is `hidden` from browsing, so it is
 * resolved hidden-inclusive, as the boot open resolves it. A tool started here
 * would take the one engine slot the session's engine lives in, and closing it
 * would evict the parked session (launchToolConfirmed refuses one by any other
 * path). */
function sessionToolsMenu(tools, overtakes) {
    const bootId = sessionBootToolId();
    const out = [];
    const listed = {};
    const add = (e, kind) => {
        if (!e || !e.id || listed[e.id]) return;
        const parked = !!suspendedOvertakes[e.id];
        if (!parked && e.id !== bootId) return;
        listed[e.id] = true;
        out.push(Object.assign({}, e, { kind: kind, suspended: parked }));
    };
    for (const t of (Array.isArray(tools) ? tools : [])) if (!t.standalone) add(t, 'tool');
    for (const o of (Array.isArray(overtakes) ? overtakes : [])) add(o, 'overtake');
    const want = Object.keys(suspendedOvertakes).concat(bootId ? [bootId] : []);
    if (want.some((id) => !listed[id])) {
        for (const h of scanForToolModules(true)) if (!h.standalone) add(h, 'tool');
    }
    return out;
}

function enterToolsMenu() {
    _enterToolsMenu({ quiet: true });
    try {
        const overtakes = scanForOvertakeModules();
        let tools = Array.isArray(toolModules) ? toolModules : [];
        /* Inside a live standalone session, hide standalone LAUNCHER entries:
         * the session they launch is THIS one, selecting them is refused
         * anyway, and listing one next to the session module's suspended
         * entry showed the same product twice (P5 hands-on finding). */
        if (standaloneSessionActive()) {
            tools = tools.filter(function(t) { return !t.standalone; });
        }
        /* A SUSPENDED tool must be resumable from this menu even when its
         * module is `hidden`. `hidden` suppresses BROWSING, not resuming —
         * without this, a parked hidden module has no visible way back, and
         * the only same-named entry the user finds may be its LAUNCHER,
         * whose in-session launch tears the live session down (the exact
         * trap hit in the P4a hands-on test). */
        const listedIds = {};
        for (const t of tools) { if (t.id) listedIds[t.id] = true; }
        for (const sid of Object.keys(suspendedOvertakes)) {
            if (listedIds[sid]) continue;
            const all = scanForToolModules(true);
            for (const h of all) {
                if (h.id === sid) { tools.push(h); listedIds[sid] = true; break; }
            }
        }
        /* In a session: what it parked and its own module (sessionToolsMenu). */
        if (standaloneSessionActive()) {
            toolModules = sessionToolsMenu(tools, overtakes);
            toolsMenuIndex = 0;
            return;
        }
        if (!Array.isArray(overtakes) || overtakes.length === 0) {
            toolModules = tools.map(function(t) {
                return Object.assign({}, t, { kind: 'tool', suspended: !!(t.id && suspendedOvertakes[t.id]) });
            });
            return;
        }
        const merged = [];
        for (const t of tools) {
            const isSuspended = !!(t.id && suspendedOvertakes[t.id]);
            merged.push(Object.assign({}, t, { kind: 'tool', suspended: isSuspended }));
        }
        if (tools.length > 0) merged.push({ type: 'divider', label: 'Overtake Modules' });
        for (const o of overtakes) {
            const isSuspended = !!(o.id && suspendedOvertakes[o.id]);
            merged.push(Object.assign({}, o, { kind: 'overtake', suspended: isSuspended }));
        }
        toolModules = merged;
        if (toolsMenuIndex == null || toolsMenuIndex < 0 || toolsMenuIndex >= merged.length
            || (merged[toolsMenuIndex] && merged[toolsMenuIndex].type === 'divider')) {
            toolsMenuIndex = 0;
        }
    } catch (e) {
        debugLog("enterToolsMenu overtake merge failed: " + e);
    } finally {
        /* Spoken from the FINISHED list: in a session the scan's first tool
         * is filtered out, and naming it said a tool the screen does not show. */
        const sel = Array.isArray(toolModules) ? toolModules[toolsMenuIndex] : null;
        announce(sel && sel.name ? "Tools, " + sel.name : "Tools, no tools installed");
    }
}

/* Tools shortcut → resume the most-recently-suspended tool when triggered
 * via double-tap of Shift+Vol+Step13 OR Shift+long-press-Step13 (shim sets the
 * resume_last_tool hint for the latter). Returns true if the resume fired,
 * false if the caller should fall through to the normal Tools-menu open. */
function tryResumeSuspendedTool() {
    const now = Date.now();
    const isDoubleTap = (now - lastToolsShortcutMs) < TOOLS_DOUBLE_TAP_MS;
    lastToolsShortcutMs = now;
    let shimHint = false;
    try {
        if (typeof shadow_consume_resume_last_tool === "function") {
            shimHint = shadow_consume_resume_last_tool() !== 0;
        }
    } catch (e) { /* ignore */ }
    if (!isDoubleTap && !shimHint) return false;
    if (!lastSuspendedToolId || !suspendedOvertakes[lastSuspendedToolId]) {
        debugLog("tryResumeSuspendedTool: nothing suspended (lastId=" + lastSuspendedToolId + ")");
        return false;
    }
    debugLog("Tools shortcut " + (shimHint ? "long-press" : "double-tap") + " → resuming " + lastSuspendedToolId);
    return resumeOvertakeModule(lastSuspendedToolId);
}
function drawToolsMenu() { _drawToolsMenu(); }
function drawToolFileBrowser() { _drawToolFileBrowser(); }
function drawToolEngineSelect() { _drawToolEngineSelect(); }
function drawToolConfirm() { _drawToolConfirm(); }
function drawToolProcessing() { _drawToolProcessing(); }
function drawToolResult() { _drawToolResult(); }
function drawToolStemReview() { _drawToolStemReview(); }
function drawToolSetPicker() { _drawToolSetPicker(); }
function drawStorePickerResult() { _drawStorePickerResult(); }
function drawChainSettings() { _drawChainSettings(); }
function drawGlobalSettings() { _drawGlobalSettings(); }

/* ============================================================================
 * LFO Editor
 * ============================================================================ */

/* --- LFO Context Factories --- */

function makeSlotLfoCtx(slot, lfoIdx) {
    const prefix = "lfo" + (lfoIdx + 1) + ":";
    return {
        lfoIdx: lfoIdx,
        getParam: function(key) { return getSlotParam(slot, prefix + key); },
        setParam: function(key, val) { setSlotParam(slot, prefix + key, val); },
        setParamBlocking: function(key, val) { return shadowSetParamBlocking(slot, prefix + key, val); },
        getTargetComponents: function() {
            const comps = [];
            const synthModule = getSlotParam(slot, "synth_module");
            if (synthModule) {
                let name = getSlotParam(slot, "synth:name") || synthModule;
                if (name === synthModule && name.startsWith("rnbo-synth-")) {
                    name = name.substring("rnbo-synth-".length) + " (RNBO)";
                } else if (name === synthModule && name.startsWith("rnbo-fx-")) {
                    name = name.substring("rnbo-fx-".length) + " (RNBO)";
                }
                comps.push({ key: "synth", label: "Synth: " + name });
            }
            /* All routed FX blocks — matches getKnobTargets and the DSP's
             * generic fxN target parse (chain_mod.c atoi), which already
             * accepts fx3/fx4. The old 1..2 bound predated the 4-block fork. */
            for (let i = 1; i <= 4; i++) {
                const fxModule = getSlotParam(slot, "fx" + i + "_module");
                if (fxModule) {
                    const name = getSlotParam(slot, "fx" + i + ":name") || fxModule;
                    comps.push({ key: "fx" + i, label: "FX " + i + ": " + name });
                }
            }
            const midiFxCount = parseInt(getSlotParam(slot, "midi_fx_count") || "0");
            for (let i = 1; i <= midiFxCount && i <= 2; i++) {
                const mfxModule = getSlotParam(slot, "midi_fx" + i + "_module");
                if (mfxModule) {
                    const name = getSlotParam(slot, "midi_fx" + i + ":name") || mfxModule;
                    comps.push({ key: "midi_fx" + i, label: "MIDI FX " + i + ": " + name });
                }
            }
            /* Add the other LFO as a target (skip self) */
            const otherIdx = lfoIdx === 0 ? 1 : 0;
            comps.push({ key: "lfo" + (otherIdx + 1), label: "LFO " + (otherIdx + 1) });
            comps.push({ key: "__clear__", label: "[Clear Target]" });
            return comps;
        },
        getTargetParams: function(compKey) {
            /* LFO-to-LFO: return hardcoded LFO params */
            if (compKey === "lfo1" || compKey === "lfo2") {
                return LFO_TARGET_PARAMS.slice();
            }
            const result = [];
            const paramsJson = getSlotParam(slot, compKey + ":chain_params");
            if (paramsJson) {
                try {
                    const params = JSON.parse(paramsJson);
                    for (let i = 0; i < params.length; i++) {
                        const p = params[i];
                        if (p.type === "float" || p.type === "int" || p.type === "enum") {
                            result.push({ key: p.key, label: p.name || p.label || p.key });
                        }
                    }
                } catch (e) {
                    debugLog("LFO: Failed to parse chain_params: " + e);
                }
            }
            return result;
        },
        title: "LFO " + (lfoIdx + 1),
        returnView: VIEWS.CHAIN_SETTINGS,
        returnAnnounce: "Chain Settings",
        supportsRetrigger: true,
    };
}

/* Enter a slot's LFO editor. Shared by the Chain Settings LFO rows and the
 * lfo_editor overlay service — one entry, one announce, so the two paths
 * cannot drift. */
function enterSlotLfoEditor(slot, lfoIdx) {
    lfoCtx = makeSlotLfoCtx(slot, lfoIdx);
    selectedLfoItem = 0;
    editingLfoValue = false;
    setView(VIEWS.LFO_EDIT);
    const enabled = lfoCtx.getParam("enabled");
    if (enabled === "1") {
        const target = lfoCtx.getParam("target") || "";
        const param = lfoCtx.getParam("target_param") || "";
        if (target && param) {
            announce(lfoCtx.title + ", " + target + ":" + param);
        } else {
            announce(lfoCtx.title + ", no target");
        }
    } else {
        announce(lfoCtx.title + ", Off");
    }
    needsRedraw = true;
}

/* Hardcoded LFO param list for LFO-to-LFO modulation */
const LFO_TARGET_PARAMS = [
    { key: "depth", label: "Depth" },
    { key: "rate_hz", label: "Rate Hz" },
    { key: "phase_offset", label: "Phase Offset" },
];

function makeMfxLfoCtx(lfoIdx) {
    const prefix = "master_fx:lfo" + (lfoIdx + 1) + ":";
    return {
        lfoIdx: lfoIdx,
        getParam: function(key) { return shadow_get_param(0, prefix + key); },
        setParam: function(key, val) { shadow_set_param(0, prefix + key, val); },
        setParamBlocking: function(key, val) { return shadowSetParamBlocking(0, prefix + key, val); },
        getTargetComponents: function() {
            const comps = [];
            for (let i = 0; i < 4; i++) {
                const name = shadow_get_param(0, "master_fx:fx" + (i + 1) + ":name") || "";
                if (name) {
                    comps.push({ key: "fx" + (i + 1), label: "FX " + (i + 1) + ": " + name });
                }
            }
            /* Add the other LFO as a target (skip self) */
            const otherIdx = lfoIdx === 0 ? 1 : 0;
            comps.push({ key: "lfo" + (otherIdx + 1), label: "MFX LFO " + (otherIdx + 1) });
            comps.push({ key: "__clear__", label: "[Clear Target]" });
            return comps;
        },
        getTargetParams: function(compKey) {
            /* LFO-to-LFO: return hardcoded LFO params */
            if (compKey === "lfo1" || compKey === "lfo2") {
                return LFO_TARGET_PARAMS.slice();
            }
            const result = [];
            try {
                const json = shadow_get_param(0, "master_fx:" + compKey + ":chain_params");
                if (json) {
                    const params = JSON.parse(json);
                    for (let i = 0; i < params.length; i++) {
                        const p = params[i];
                        if (p.type === "float" || p.type === "int" || p.type === "enum") {
                            result.push({ key: p.key, label: p.name || p.label || p.key });
                        }
                    }
                }
            } catch (e) {
                debugLog("MFX LFO: Failed to parse chain_params: " + e);
            }
            return result;
        },
        title: "MFX LFO " + (lfoIdx + 1),
        returnView: VIEWS.MASTER_FX,
        returnAnnounce: "Master FX Settings",
    };
}

/* --- Generic LFO Editor Functions (driven by lfoCtx) --- */

function getLfoItems() {
    if (!lfoCtx) return [];
    const sync = lfoCtx.getParam("sync") === "1";

    const items = [
        { key: "target", label: "Target", type: "action" },
        { key: "enabled", label: "Enabled", type: "enum", options: ["Off", "On"] },
        { key: "shape", label: "Shape", type: "enum", options: LFO_SHAPES },
        { key: "polarity", label: "Mode", type: "enum", options: ["Unipolar", "Bipolar"] },
        { key: "sync", label: "Sync", type: "enum", options: ["Free", "Sync"] },
    ];

    if (sync) {
        items.push({ key: "rate_div", label: "Rate", type: "enum", options: LFO_DIVISIONS });
    } else {
        items.push({ key: "rate_hz", label: "Rate", type: "float", min: 0.1, max: 20.0, step: 0.1, unit: "Hz" });
    }

    items.push({ key: "depth", label: "Depth", type: "float", min: -1, max: 1, step: 0.01, unit: "%" });
    items.push({ key: "phase_offset", label: "Phase", type: "float", min: 0, max: 1, step: 0.0417, unit: "deg" });
    if (lfoCtx && lfoCtx.supportsRetrigger) {
        items.push({ key: "retrigger", label: "Retrigger", type: "enum", options: ["Off", "On"] });
    }

    return items;
}

function getLfoDisplayValue(item) {
    if (!lfoCtx) return "";
    const raw = lfoCtx.getParam(item.key);
    if (raw === null || raw === undefined) return "";

    if (item.key === "enabled") return raw === "1" ? "On" : "Off";
    if (item.key === "shape") {
        const idx = parseInt(raw);
        return (idx >= 0 && idx < LFO_SHAPES.length) ? LFO_SHAPES[idx] : raw;
    }
    if (item.key === "polarity") return raw === "1" ? "Bipolar" : "Unipolar";
    if (item.key === "sync") return raw === "1" ? "Sync" : "Free";
    if (item.key === "rate_div") {
        const idx = parseInt(raw);
        return (idx >= 0 && idx < LFO_DIVISIONS.length) ? LFO_DIVISIONS[idx] : raw;
    }
    if (item.key === "rate_hz") return parseFloat(raw).toFixed(1) + " Hz";
    if (item.key === "depth") return Math.round(parseFloat(raw) * 100) + "%";
    if (item.key === "phase_offset") return Math.round(parseFloat(raw) * 360) + "\u00b0";
    if (item.key === "retrigger") return raw === "1" ? "On" : "Off";
    if (item.key === "target") {
        const target = lfoCtx.getParam("target") || "";
        const param = lfoCtx.getParam("target_param") || "";
        if (target && param) return target + ":" + param;
        return "None";
    }
    return raw;
}

function adjustLfoParam(item, delta) {
    if (!lfoCtx) return;

    if (item.type === "enum") {
        const raw = parseInt(lfoCtx.getParam(item.key) || "0");
        let newVal = raw + delta;
        if (newVal < 0) newVal = 0;
        if (newVal >= item.options.length) newVal = item.options.length - 1;
        lfoCtx.setParam(item.key, String(newVal));
    } else if (item.type === "float") {
        const raw = parseFloat(lfoCtx.getParam(item.key) || "0");
        let newVal = raw + item.step * delta;
        if (newVal < item.min) newVal = item.min;
        if (newVal > item.max) newVal = item.max;
        lfoCtx.setParam(item.key, newVal.toFixed(4));
    }
}

function drawLfoEdit() {
    if (!lfoCtx) return;
    clear_screen();
    const enabled = lfoCtx.getParam("enabled") === "1";
    const target = lfoCtx.getParam("target") || "";
    const param = lfoCtx.getParam("target_param") || "";

    let title = lfoCtx.title;
    if (enabled && target && param) {
        title += ": " + target + ":" + param;
    } else if (!enabled) {
        title += ": Off";
    }
    drawHeader(truncateText(title, 22));

    const items = getLfoItems();
    const lineHeight = 9;
    const maxVisible = Math.floor((FOOTER_RULE_Y - LIST_TOP_Y) / lineHeight);

    let scrollOffset = 0;
    if (selectedLfoItem >= maxVisible) {
        scrollOffset = selectedLfoItem - maxVisible + 1;
    }

    for (let i = 0; i < maxVisible && (i + scrollOffset) < items.length; i++) {
        const itemIdx = i + scrollOffset;
        const y = LIST_TOP_Y + i * lineHeight;
        const item = items[itemIdx];
        const isSelected = itemIdx === selectedLfoItem;

        if (isSelected) {
            fill_rect(0, y - 1, SCREEN_WIDTH, LIST_HIGHLIGHT_HEIGHT, 1);
        }

        const labelColor = isSelected ? 0 : 1;
        print(LIST_LABEL_X, y, item.label, labelColor);

        const value = getLfoDisplayValue(item);
        if (value) {
            const valueX = SCREEN_WIDTH - value.length * 5 - 4;
            if (isSelected && editingLfoValue) {
                print(valueX - 8, y, "<", 0);
                print(valueX, y, value, 0);
                print(valueX + value.length * 5 + 2, y, ">", 0);
            } else {
                print(valueX, y, value, labelColor);
            }
        }
    }
}

/* LFO target picker: step 1 - select component */
function enterLfoTargetPicker() {
    if (!lfoCtx) return;
    lfoTargetComponents = lfoCtx.getTargetComponents();
    selectedLfoTargetComp = 0;
    setView(VIEWS.LFO_TARGET_COMPONENT);
    if (lfoTargetComponents.length > 0) {
        announce("Target, " + lfoTargetComponents[0].label);
    }
}

/* LFO target picker: step 2 - select parameter for chosen component */
function enterLfoTargetParamPicker(componentKey) {
    if (!lfoCtx) return;
    lfoTargetParams = lfoCtx.getTargetParams(componentKey);
    selectedLfoTargetParam = 0;
    setView(VIEWS.LFO_TARGET_PARAM);
    if (lfoTargetParams.length > 0) {
        announce("Param, " + lfoTargetParams[0].label);
    } else {
        announce("No parameters available");
    }
}

function drawLfoTargetComponent() {
    clear_screen();
    drawHeader((lfoCtx ? lfoCtx.title : "LFO") + " Target");

    drawMenuList({
        items: lfoTargetComponents,
        selectedIndex: selectedLfoTargetComp,
        getLabel: function(item) { return item.label; },
    });
}

function drawLfoTargetParam() {
    clear_screen();
    const compIdx = selectedLfoTargetComp;
    const compLabel = (compIdx >= 0 && compIdx < lfoTargetComponents.length)
        ? lfoTargetComponents[compIdx].label : "Param";
    drawHeader((lfoCtx ? lfoCtx.title : "LFO") + " > " + compLabel);

    if (lfoTargetParams.length === 0) {
        print(LIST_LABEL_X, LIST_TOP_Y, "No parameters", 1);
        return;
    }

    drawMenuList({
        items: lfoTargetParams,
        selectedIndex: selectedLfoTargetParam,
        getLabel: function(item) { return item.label; },
    });
}

globalThis.init = function() {
    debugLog("Shadow UI init");
    refreshSlots();
    loadPatchList();
    initChainConfigs();
    updateFocusedSlot(selectedSlot);
    fetchKnobMappings(selectedSlot);

    /* Scan for audio FX modules so display names are available */
    MASTER_FX_OPTIONS = scanForAudioFxModules();
    /* Also prime moduleAbbrevCache for synth/midi_fx modules so slots restored
     * from a saved patch show their real abbrev instead of the substring(0,2)
     * fallback in getModuleAbbrev() before their picker has ever been opened. */
    scanModulesForType("synth");
    scanModulesForType("midiFx");

    /* Load auto-update preference */
    loadBrowserPreviewConfig();
    loadParamViewConfig();
    loadPadTypingConfig();
    loadTextPreviewConfig();
    loadFilebrowserConfig();

    /* Legacy: migrate old single master_fx config to slot 1 */
    const savedMasterFx = loadMasterFxFromConfig();
    if (savedMasterFx.path && !masterFxConfig.fx1.module) {
        setMasterFxSlotModule(0, savedMasterFx.path);
        masterFxConfig.fx1.module = savedMasterFx.id;
    }
    /* Note: Jump-to-slot check moved to first tick() to avoid race condition */

    /* Auto-update check is manual only (Settings → Updates → Check Updates) */

    /* Detect whether the self-heal entrypoint is installed. If not, the
     * device is in the "needs bootstrap" state — first tick will surface
     * a one-shot banner pointing at the web manager / GUI installer. */
    shimBootstrapNeeded = detectShimBootstrapNeeded();
    if (shimBootstrapNeeded) {
        debugLog("init: self-heal bootstrap needed (entrypoint at /opt/move/Move lacks schwung-heal)");
    }

    /* Process any HTML left by a prior background download, then kick off
     * a new background download if the cache is stale. Both are non-blocking. */
    try { processDownloadedHtml(); } catch (e) { debugLog("Manual process: " + e); }
    try { refreshManualBackground(); } catch (e) { debugLog("Manual refresh: " + e); }

    /* Read active set UUID to point autosave at the correct per-set directory.
     * File format: line 1 = UUID, line 2 = set name */
    {
        const raw = host_read_file(HOST_STATE_ROOT + "/active_set.txt");
        if (raw) {
            const lines = raw.split("\n");
            const uuid = lines[0] ? lines[0].trim() : "";
            if (uuid) {
                const setDir = perSetStateDir(uuid);
                /* "" = provisional identity, no project to read from. Without
                 * this the probe would stat "/slot_0.json" at the filesystem
                 * root. */
                if (setDir && (host_file_exists(setDir + "/slot_0.json") || host_file_exists(setDir + "/shadow_chain_config.json"))) {
                    activeSlotStateDir = setDir;
                    debugLog("Init: using per-set state dir " + setDir);
                }
            }
        }
    }
    /* Re-apply Master FX sync after activeSlotStateDir resolves to the active set. */
    loadMasterFxChainFromConfig();
    /* Send FX has no shim-side boot restore — load the active set's send chains here. */
    restoreSendFxFromFiles();
    /* Move FX likewise has no shim-side boot restore. */
    restoreMoveFxFromFiles();

    /* Sync dirty cache and slot names from autosave files (shim loaded them on startup) */
    for (let i = 0; i < SHADOW_UI_SLOTS; i++) {
        const dirty = getSlotParam(i, "dirty");
        slotDirtyCache[i] = (dirty === "1");
        /* Sync slot names + per-component bypass from autosave if present.
         * The shim's load_file restores synth/FX/MIDI-FX modules + params via
         * the chain_host parser, but bypass flags are not in the C parser path;
         * apply them here via setSlotParam after autosave has settled. */
        const path = activeSlotStateDir + "/slot_" + i + ".json";
        if (host_file_exists(path)) {
            const raw = host_read_file(path);
            if (raw) {
                const m = raw.match(/"name"\s*:\s*"([^"]+)"/);
                if (m && m[1] && !slots[i].name) {
                    slots[i].name = m[1];
                }
                try {
                    const parsed = JSON.parse(raw);
                    /* Autosave wraps the patch as {name, version, modified, chain: ...}.
                     * Older legacy files might be unwrapped — accept either shape. */
                    const chain = (parsed && parsed.chain) ? parsed.chain : parsed;
                    if (chain && chain.synth && chain.synth.bypassed) {
                        setSlotParam(i, "synth:bypassed", "1");
                    }
                    /*
                     * BOTH lists, not just the first MIDI FX.
                     *
                     * This read `chain.midi_fx[0]` only — written when a chain
                     * was one MIDI FX. It is two here (MAX_MIDI_FX = 2), so
                     * bypass silently stopped being restored for midi_fx2: you
                     * bypassed it, rebooted, and it came back live with the B
                     * glyph gone. Nothing failed and nothing logged.
                     *
                     * The literals are the fork's caps (2 MIDI FX, 4 audio FX
                     * = MOVE_FX_BLOCKS). There is no MAX_MIDI_FX / MAX_FX
                     * constant on the JS side to bound them by; if that
                     * changes, tests/host/test_slot_fx_blocks_matches_js.sh is
                     * the pin that couples the two sides.
                     */
                    if (chain && Array.isArray(chain.midi_fx)) {
                        for (let mf = 0; mf < chain.midi_fx.length && mf < 2; mf++) {
                            if (chain.midi_fx[mf] && chain.midi_fx[mf].bypassed) {
                                setSlotParam(i, `midi_fx${mf + 1}:bypassed`, "1");
                            }
                        }
                    }
                    if (chain && Array.isArray(chain.audio_fx)) {
                        for (let fx = 0; fx < chain.audio_fx.length && fx < 4; fx++) {
                            const e = chain.audio_fx[fx];
                            /* `slot` is the position it was saved from (and
                             * reloaded into); a file without one loaded in
                             * order, so its index is its position. */
                            const pos = (e && Number.isInteger(e.slot) && e.slot >= 0 && e.slot < 4) ? e.slot : fx;
                            if (e && e.bypassed) {
                                setSlotParam(i, `fx${pos + 1}:bypassed`, "1");
                            }
                        }
                    }
                } catch (e) {
                    /* JSON parse failed — autosave is malformed or partial; skip
                     * bypass restore for this slot. Slot continues with bypass=0. */
                }
            }
        }
    }
    saveSlotsToConfig(slots);

    /* Announce initial view + selection */
    const slotName = slots[selectedSlot]?.name || "Unknown";
    announce(`Slots Menu, S${selectedSlot + 1} ${slotName}`);
};

/* Called by shadow_ui.c during controlled exits (restart/shutdown paths)
 * to guarantee one final persistence flush before process termination. */
globalThis.shadow_save_state_now = function() {
    autosaveAllSlots();
    saveAllFxBusConfigs();
    /* Also persist volumes/channels/mute/solo — otherwise the set's
     * shadow_chain_config.json drifts from slot_N.json across reboots,
     * e.g. toggling MPE (recv=All) before shutdown would revert on boot. */
    saveChainConfigToDir(activeSlotStateDir);
    debugLog("shadow_save_state_now: flushed set state before exit");
    return true;
};

function corunTeardown() {
    if (typeof shadow_corun_end === "function") shadow_corun_end();
    coRunView = -1;
    coRunKeepMask = 0;
}

/* Overlay helpers — see the coRunView declaration near top.
 *
 * runCoRunChainEdit(fn): temporarily set the outer `view` to coRunView so any
 * code that dispatches on view (handleJog/handleSelect/draws) lands in the
 * overlay's branch. Captures view-change side-effects back into coRunView
 * so navigation into deeper views (patch browser, component edit, etc.)
 * sticks across frames. Always restores the outer view to its prior value so
 * the main tick's view-switch still routes to VIEWS.OVERTAKE_MODULE. */
function runCoRunChainEdit(fn) {
    const _saved = view;
    view = coRunView;
    try { fn(); } finally {
        coRunView = view;
        view = _saved;
    }
}

/* dispatchCoRunDraw(): mirror of the chain-edit subtree of the main draw
 * switch (~line 14874). Called from co-run with view already set to coRunView
 * by runCoRunChainEdit. The chain editor's navigation lands on many views
 * (PATCHES, COMPONENT_PARAMS, COMPONENT_SELECT, etc.), each with its own
 * draw function — we must dispatch every reachable view explicitly. */
function dispatchCoRunDraw() {
    switch (view) {
        /* Addressable-view overlay roots — the co-run draw path
         * must render these too, not just the chain-editor subtree. */
        case VIEWS.MASTER_FX:            drawMasterFx(); break;
        case VIEWS.GLOBAL_SETTINGS:      drawGlobalSettings(); break;
        case VIEWS.CHAIN_EDIT:           drawChainEdit(); break;
        case VIEWS.PATCHES:              drawPatches(); break;
        case VIEWS.PATCH_DETAIL:         drawPatchDetail(); break;
        case VIEWS.COMPONENT_PARAMS:     drawComponentParams(); break;
        case VIEWS.PRESETS:              drawPresets(); break;
        case VIEWS.PRESET_DETAIL:        drawPresetDetail(); break;
        case VIEWS.COMPONENT_SELECT:     drawComponentSelect(); break;
        case VIEWS.CHAIN_SETTINGS:       drawChainSettings(); break;
        case VIEWS.COMPONENT_EDIT:
            /* In co-run, never invoke loadedModuleUi.tick(): the chain module's
             * own UI module takes over shadow_ui's drawing/MIDI/IPC and starves
             * the active tool. drawComponentEdit() is the simple preset-browser
             * fallback that lets the user pick patches without the deep
             * module-specific editor — still useful, and keeps the tool alive. */
            drawComponentEdit();
            break;
        /* The grid draws PAGE_KNOBS and the page kinds the controller owns.
         * A kind it deliberately does not own (modes, child) makes it return
         * false, and the LIST editor -- which has those screens -- takes the
         * component over for this frame. */
        case VIEWS.PARAM_PAGES:
            if (!drawParamPages()) {
                if (enterHierarchyEditorFromParamPages()) drawHierarchyEditor();
            }
            break;
        case VIEWS.HIERARCHY_EDITOR:     drawHierarchyEditor(); break;
        case VIEWS.CANVAS:               drawCanvasPreview(); break;
        case VIEWS.KNOB_EDITOR:          drawKnobEditor(); break;
        case VIEWS.KNOB_PARAM_PICKER:    drawKnobParamPicker(); break;
        case VIEWS.DYNAMIC_PARAM_PICKER: drawDynamicParamPicker(); break;
        case VIEWS.LFO_EDIT:             drawLfoEdit(); break;
        case VIEWS.LFO_TARGET_COMPONENT: drawLfoTargetComponent(); break;
        case VIEWS.LFO_TARGET_PARAM:     drawLfoTargetParam(); break;
        case VIEWS.STORE_PICKER_RESULT:  drawStorePickerResult(); break;
        case VIEWS.FILEPATH_BROWSER:     drawFilepathBrowser(); break;
        case VIEWS.FX_BUS_PICKER:        drawFxBusPicker(); break;
        default:
            /* Unknown view in co-run — draw a recoverable frame; Menu or
             * Back at the overlay root closes the service. (The old slot-
             * list fallback died with the SLOTS view, P5.) */
            clear_screen();
            print(10, 28, "Unknown view", 1);
    }
}

let lastDrawError = null;  /* one-shot log guard for the tick draw catch */
globalThis.tick = function() {
    /* Button claims, re-derived from whatever is on screen. Kept at the top of
     * the tick as the SINGLE re-check point for that entry condition -- see the
     * table above reconcileCcClaim(). */
    reconcileCcClaim();

    /* Background tick for JS-suspended overtake modules.
     * Each parked module's tick() keeps firing so it can emit MIDI or advance
     * internal state. Display and LED bindings are swapped for no-ops so the
     * suspended module can't stomp on whatever view is currently on screen. */
    {
        const parkedIds = Object.keys(suspendedOvertakes);
        if (parkedIds.length > 0) {
            /* Signal to each parked module's tick() that it is running blind in
             * the background (draw calls below are no-ops). Modules read
             * globalThis.overtakeParked to skip display/LED work while parked. */
            globalThis.overtakeParked = true;
            const _noop = function() {};
            const _saved = {
                clear_screen: globalThis.clear_screen,
                print: globalThis.print,
                draw_rect: globalThis.draw_rect,
                fill_rect: globalThis.fill_rect,
                draw_line: globalThis.draw_line,
                draw_image: globalThis.draw_image,
                move_midi_internal_send: globalThis.move_midi_internal_send
            };
            for (const k in _saved) globalThis[k] = _noop;
            /* Bug D fix: param-shim globals may have been mutated by a chain-
             * component editor while we were parked. Snapshot whatever is on
             * globalThis now (so we can restore it after the tick run), then
             * swap in each parked entry's own captured shims for its tick().
             * Per-parked: each module's tick sees ITS OWN overtake-DSP shim,
             * so multiple parked modules stay isolated. */
            const _savedShimGet = globalThis.host_module_get_param;
            const _savedShimSet = globalThis.host_module_set_param;
            const _savedShimSetBlocking = globalThis.host_module_set_param_blocking;
            try {
                for (let i = 0; i < parkedIds.length; i++) {
                    const id = parkedIds[i];
                    const parked = suspendedOvertakes[id];
                    if (parked && parked.callbacks && parked.callbacks.tick) {
                        if (parked.shimGet) globalThis.host_module_get_param = parked.shimGet;
                        if (parked.shimSet) globalThis.host_module_set_param = parked.shimSet;
                        if (parked.shimSetBlocking) globalThis.host_module_set_param_blocking = parked.shimSetBlocking;
                        try {
                            parked.callbacks.tick();
                        } catch (e) {
                            /* Don't evict on a transient tick() exception — that
                             * silently drops the parked module and the user's
                             * next "open" lands on a fresh load with stale DSP
                             * state. Log and keep it parked; re-entry will
                             * resume normally. */
                            debugLog("suspended overtake (" + id + ") tick() exception: " + e);
                        }
                    }
                }
            } finally {
                globalThis.overtakeParked = false;
                for (const k in _saved) globalThis[k] = _saved[k];
                if (_savedShimGet === undefined) delete globalThis.host_module_get_param;
                else globalThis.host_module_get_param = _savedShimGet;
                if (_savedShimSet === undefined) delete globalThis.host_module_set_param;
                else globalThis.host_module_set_param = _savedShimSet;
                if (_savedShimSetBlocking === undefined) delete globalThis.host_module_set_param_blocking;
                else globalThis.host_module_set_param_blocking = _savedShimSetBlocking;
            }
        }
    }

    /* Live preset audition: debounced apply of the highlighted module preset
     * while scrolling the list (see shadow_ui_presets.mjs). Called every frame —
     * it self-gates on its own pending state (only set while in the browser), so
     * no view guard is needed (and the view guard was unreliable here). */
    tickPresetPreview();

    /* Splash screen on boot */
    if (splashActive) {
        splashTick++;
        ensureCustomSplash();
        if (customSplash && !bootLedsCleared) {
            /* LEDs first — before the artwork, before anything. See
             * bootLedsCleared. ledClearIndex is left where the batches end so
             * the overtake init's own pass starts over (it resets it itself). */
            bootLedsCleared = clearLedBatch();
            if (bootLedsCleared) ledClearIndex = 0;
        }
        if (customSplashArt && splashArtUntilMs === 0) splashArtUntilMs = Date.now() + SPLASH_ART_MS;
        if (splashTick >= SPLASH_TOTAL_TICKS &&
                (!customSplashArt || Date.now() >= splashArtUntilMs)) {
            splashActive = false;
            if (shimBootstrapNeeded && !shimBootstrapPromptShown) {
                /* One-shot repair prompt: the live entrypoint at /opt/move/Move
                 * doesn't include the schwung-heal call, so the self-heal
                 * mechanism isn't running. Updates via web manager will
                 * silently no-op at the privileged-write step until this is
                 * repaired (web manager / GUI installer / SSH). Show the
                 * pointer screen once per boot so the user is unmistakeably
                 * informed instead of staring at a silently-stale install. */
                shimBootstrapPromptShown = true;
                storePickerResultTitle = 'Schwung Repair';
                storePickerMessage = 'Repair needed. visit\n' +
                                     'http://move.local:7700\n' +
                                     'or rerun GUI installer';
                storeReturnView = null;
                view = VIEWS.STORE_PICKER_RESULT;
                announce(storePickerMessage);
            } else if (typeof shadow_select_phase_active === "function" &&
                       shadow_select_phase_active()) {
                /* Boot set-select gate armed: hold the display and show the
                 * select screen — Move's native picker is live underneath. */
                enterSelectPhaseView();
            } else if (typeof host_file_exists === "function" &&
                       host_file_exists(HOST_STATE_ROOT + "/boot_tool.json")) {
                /* Boot-tool launch pending (a standalone session): do NOT hand
                 * the display back to Move. The open-tool command is consumed
                 * later in THIS SAME tick and the tool takes the screen.
                 *
                 * Without this guard the handoff was a per-boot RACE: the
                 * dismiss below lowered display_mode, and the shim could only
                 * re-raise it if one of its frames landed in the sub-ms window
                 * before shadow_get_open_tool_cmd() auto-cleared the flag —
                 * lose the race and the tool loads HEADLESS: LEDs alive,
                 * OLED and inputs on Move (observed on hardware 2026-08-06).
                 * An ordinary install never has boot_tool.json, so stock
                 * behaviour is untouched. */
                debugLog("splash end: boot tool pending — keeping shadow display");
            } else {
                /* Dismiss shadow display mode — return to Move's native UI */
                if (typeof shadow_request_exit === "function") {
                    shadow_request_exit();
                }
            }
        } else {
            ensureCustomSplash();
            /* Artwork for the opening beat, then the text screen — the two
             * stages the launch always had. The artwork carries no caption:
             * it is a picture, and the version belongs on the text screen. */
            if (customSplashArt && Date.now() < splashArtUntilMs) {
                drawCustomSplash(customSplashArt, "");
            } else if (customSplash) {
                drawCustomSplash();
            } else {
                drawSplashScreen();
            }
            return;
        }
    }

    /* Set-select gate armed MID-SESSION (a suspended tool asked for the
     * picker back via shadow_select_arm): enter the select view on the
     * rising edge. The overtake guards matter — the arming tool calls arm
     * before its own suspend lands, and this must not steal the view while
     * a module still owns the surface. */
    if (!selectPhase.active &&
        view !== VIEWS.OVERTAKE_MODULE &&
        typeof shadow_select_phase_active === "function" &&
        shadow_select_phase_active()) {
        enterSelectPhaseView();
    }

    /* Boot set-select gate: poll the shim's launch trigger + async results
     * every frame while the phase runs, and draw the select screen. Once the
     * tool opens (selectPhase.active drops), this block is inert. */
    if (selectPhase.active) {
        tickSelectPhase();
        if (view === VIEWS.SELECT_PHASE) {
            drawSelectPhase();
            return;
        }
    }

    /* Periodic config sync for JS-only variables from web UI.
     * Shared-memory settings (display_mirror, TTS, etc.) are handled
     * directly by the Go web server via mmap. This only syncs JS variables
     * that have no shared memory representation. No C calls here. */
    if (++_configSyncTickCounter >= CONFIG_SYNC_INTERVAL) {
        _configSyncTickCounter = 0;
        syncJsOnlySettings();

        /* Check for web-initiated upgrade status and show OLED overlay */
        try {
            const status = host_read_file("/data/UserData/schwung/upgrade_status");
            if (status && status.trim()) {
                _upgradeOverlayText = status.trim();
            } else if (_upgradeOverlayText) {
                _upgradeOverlayText = null;
            }
        } catch (e) {
            _upgradeOverlayText = null;
        }
    }

    /* Params for a bus insert that was still loading when it was seeded. Costs
     * one read per waiting position and nothing at all once the queue drains,
     * which it does within a second of a pick. */
    flushPendingBusInsertWrites();

    /* Continuous feedback guard: bypass Line In slots while speaker-feedback risk
     * is present (boot or headphones unplugged), un-bypass when safe, and raise
     * the modal when the shadow UI is on screen. Throttled to a few times/sec. */
    if (++_feedbackHoldTickCounter >= FEEDBACK_HOLD_CHECK_INTERVAL) {
        _feedbackHoldTickCounter = 0;
        try { reconcileFeedbackHolds(); } catch (e) { debugLog("reconcileFeedbackHolds error: " + e); }
    }

    /* Draw upgrade overlay if active (takes priority over normal UI) */
    if (_upgradeOverlayText) {
        clear_screen();
        drawStatusOverlay("Upgrading", _upgradeOverlayText);
        host_flush_display();
        return;
    }

    /* Check for jump-to-slot flag on EVERY tick (flag can be set while UI is running) */
    if (typeof shadow_get_ui_flags === "function") {
        const flags = shadow_get_ui_flags();
        globalThis._debugFlags = flags;  /* Debug: store for display */

        {
            /* Settings/Screenreader flags take priority (clear conflicting SLOT flag) */
            if (flags & SHADOW_UI_FLAG_JUMP_TO_TOOLS) {
                debugLog("TOOLS flag detected, entering Tools menu");
                try {
                    if (!tryResumeSuspendedTool()) {
                        /* Park (or fully exit) the active overtake before
                         * the view flips to TOOLS — otherwise its DSP and
                         * JS callbacks orphan: not in suspendedOvertakes
                         * (no * marker), still loaded in slot 0. Re-selecting
                         * the same module from the menu then takes the
                         * fresh-load path and the shim destroys+recreates
                         * the DSP, wiping all sequencer state. */
                        if (overtakeModuleLoaded && overtakeModuleCallbacks) {
                            if (overtakeSuspendKeepsJs) {
                                debugLog("TOOLS flag: suspending active overtake before menu");
                                suspendOvertakeMode();
                            } else if (toolOvertakeActive) {
                                debugLog("TOOLS flag: exiting active tool before menu");
                                exitToolOvertake();
                            } else {
                                debugLog("TOOLS flag: exiting active overtake before menu");
                                exitOvertakeMode();
                            }
                        }
                        enterToolsMenu();
                    }
                } catch (e) {
                    debugLog("TOOLS flag: enterToolsMenu threw: " + e + " stack=" + (e && e.stack ? e.stack : "none"));
                }
                /* Always clear flag, even on exception, so we don't loop forever */
                if (typeof shadow_clear_ui_flags === "function") {
                    shadow_clear_ui_flags(SHADOW_UI_FLAG_JUMP_TO_TOOLS | SHADOW_UI_FLAG_JUMP_TO_SLOT);
                }
            } else if (flags & SHADOW_UI_FLAG_JUMP_TO_SCREENREADER) {
                debugLog("SCREENREADER flag detected, entering Global Settings -> Screen Reader");
                enterGlobalSettingsScreenReader();
                if (typeof shadow_clear_ui_flags === "function") {
                    shadow_clear_ui_flags(SHADOW_UI_FLAG_JUMP_TO_SCREENREADER | SHADOW_UI_FLAG_JUMP_TO_SLOT);
                }
            }
            /* (JUMP_TO_SETTINGS / JUMP_TO_SLOT / JUMP_TO_MASTER_FX handlers
             * DELETED 2026-08-09 with their shim gestures — those screens are
             * the primary module's own, or opened by it as services. The flag
             * bits stay reserved in shadow_constants.h; drain any stale bit a
             * warm relaunch may have left so it can't sit latched forever. */
            if (flags & (SHADOW_UI_FLAG_JUMP_TO_SETTINGS | SHADOW_UI_FLAG_JUMP_TO_SLOT | SHADOW_UI_FLAG_JUMP_TO_MASTER_FX)) {
                if (typeof shadow_clear_ui_flags === "function")
                    shadow_clear_ui_flags(SHADOW_UI_FLAG_JUMP_TO_SETTINGS | SHADOW_UI_FLAG_JUMP_TO_SLOT | SHADOW_UI_FLAG_JUMP_TO_MASTER_FX);
            }
            if (flags & SHADOW_UI_FLAG_JUMP_TO_OVERTAKE) {
                const suspendedCount = Object.keys(suspendedOvertakes).length;
                debugLog("OVERTAKE flag detected, view=" + view + " suspended=" + suspendedCount);
                const isSuspend = (typeof shadow_get_suspend_overtake === "function") &&
                                  shadow_get_suspend_overtake() !== 0;
                try {
                    if (view === VIEWS.OVERTAKE_MODULE) {
                        if (isSuspend) {
                            debugLog("suspending overtake mode (shim-initiated)");
                            suspendOvertakeMode();
                        } else {
                            debugLog("exiting overtake mode");
                            exitOvertakeMode();
                        }
                    } else {
                        debugLog("entering tools menu (overtake merged)");
                        enterToolsMenu();
                    }
                } catch (e) {
                    debugLog("OVERTAKE flag handler threw: " + e + " stack=" + (e && e.stack ? e.stack : "none"));
                }
                /* Always clear flag so we don't loop */
                if (typeof shadow_clear_ui_flags === "function") {
                    shadow_clear_ui_flags(SHADOW_UI_FLAG_JUMP_TO_OVERTAKE);
                }
            }
        }
        if (flags & SHADOW_UI_FLAG_SAVE_STATE) {
            debugLog("SAVE_STATE flag detected — shutdown imminent, saving all state");
            autosaveAllSlots();
            saveAllFxBusConfigs();
            saveChainConfigToDir(activeSlotStateDir);
            if (typeof shadow_clear_ui_flags === "function") {
                shadow_clear_ui_flags(SHADOW_UI_FLAG_SAVE_STATE);
            }
        }
        if (flags & SHADOW_UI_FLAG_SET_CHANGED) {
            processSetChangedFlag();
        }
        /* SETTINGS and SCREENREADER flags are handled earlier with SLOT/MFX/OVERTAKE */
    }

    /* Check for open-in-tool command from web UI */
    if (typeof shadow_get_open_tool_cmd === "function") {
        const toolCmd = shadow_get_open_tool_cmd();
        if (toolCmd === 1) {
            const cmdJson = host_read_file("/data/UserData/schwung/open_tool_cmd.json");
            if (cmdJson) {
                try {
                    const cmd = JSON.parse(cmdJson);
                    /* file_path is optional. This path was written for "open
                     * this FILE in that tool", but a tool that takes no file is
                     * just as valid a target — the Tools menu itself launches
                     * exactly those with an empty path
                     * (startInteractiveTool(tool, "")). Requiring a non-empty
                     * file_path silently ignored every such request, which is
                     * how a standalone session ended up on the menu instead of
                     * in its module. */
                    if (cmd.tool_id) {
                        debugLog("open_tool_cmd: opening " + (cmd.file_path || "(no file)") + " in " + cmd.tool_id);
                        /* host_open_file_in_tool is only defined inside setupModuleParamShims,
                         * so we replicate its logic here using the global functions directly. */
                        /* Resolve against a hidden-INCLUSIVE scan, and do not
                         * cache it into toolModules (that is the browsable
                         * list). An explicit tool_id is a direct request, not
                         * browsing, so `hidden` must not block it — otherwise a
                         * tool deliberately kept off the menu and opened only by
                         * id becomes unreachable, failing silently with nothing
                         * but a debug line. */
                        const tool = scanForToolModules(true).find(t => t.id === cmd.tool_id);
                        if (tool) {
                            unloadModuleUi();
                            startInteractiveTool(tool, cmd.file_path || "");
                        } else {
                            debugLog("open_tool_cmd: tool not found: " + cmd.tool_id);
                        }
                    }
                } catch (e) {
                    debugLog("open_tool_cmd: JSON parse error: " + e);
                }
            }
        }
    }

    tickFilepathPreview(filepathBrowserState, FILEPATH_BROWSER_PARAM_IO);

    /* Tool file browser audio preview debounce */
    previewTick();

    refreshCounter++;

    /* Skip all IPC polling and file I/O while an overtake module is running. */
    const isOvertakeActive = (view === VIEWS.OVERTAKE_MODULE);

    if (!isOvertakeActive && refreshCounter % 120 === 0) {
        refreshSlots();
    }

    /* Dirty-driven autosave — the one mid-session persistence path (P4b),
     * NOT gated on what's on screen. Detection is free instead of polled:
     * the C layer sets a take-mask bit on each slot/bus param write, so the
     * save cost is paid only when something actually changed — and one unit
     * per tick, so a multi-slot flush never lands inside a single frame.
     * (The old interval save wrote every slot every ~10 s regardless.)
     *
     * Set changes stay in step for free: SET_CHANGED flushes the OUTGOING
     * set, switches activeSlotStateDir, then suppresses for ~5 s — so no
     * write here can land against the wrong set's directory. Dirty bits
     * that survive the switch are deliberately NOT cleared: the save
     * re-reads live state, so the worst case is one redundant but correct
     * write into the new set, whereas clearing could drop a real edit. */
    {
        const nowMs = Date.now();
        /* A recall in flight: ONE bulk SET per tick. Outside the autosave's
         * suppression window on purpose — a set change suppresses SAVES, not
         * a restore the user just asked for. */
        snapshotRecallTick();
        if (nowMs >= autosaveSuppressUntil &&
            typeof shadow_take_dirty_slots === "function") {
            const justDirtied = shadow_take_dirty_slots();
            const configDirtied = shadow_take_dirty_slot_config();
            const busDirtied = (typeof shadow_take_dirty_fx_buses === "function")
                ? shadow_take_dirty_fx_buses() : 0;
            if (justDirtied || configDirtied || busDirtied) {
                if (!autosaveDirtySlots && !autosaveDirtyConfig && !autosaveDirtyBuses) autosaveDirtySince = nowMs;
                autosaveDirtySlots |= justDirtied;
                autosaveDirtyConfig |= configDirtied;
                autosaveDirtyBuses |= busDirtied;
                /* Restart the quiet period: a knob sweep is one edit, not 200. */
                autosaveNotBefore = nowMs + AUTOSAVE_QUIET_MS;
            }
            if (autosaveDirtySlots || autosaveDirtyConfig || autosaveDirtyBuses) {
                /* A writer that fires every tick would hold the quiet period
                 * open forever, so cap the deferral (timeout-skip guard).
                 * Starvation here would silently lose the edit on a crash. */
                const ready = (nowMs >= autosaveNotBefore) ||
                              (nowMs - autosaveDirtySince >= AUTOSAVE_MAX_DEFER_MS);
                /* Leave the bits set through a preset audition — autosaveAllSlots
                 * refuses to persist an uncommitted preview, so clearing them
                 * here would drop the edit instead of deferring it. The hold
                 * defers the same way: bits stay set, nothing is lost. */
                if (ready && !autosaveHold && !isPresetPreviewActive()) {
                    saveOneDirtyUnit();
                    autosaveDirtySince = nowMs;
                }
            } else {
                autosaveDirtySince = 0;
            }
        }
    }
    /* Refresh dirty cache frequently for responsive UI */
    if (!isOvertakeActive && refreshCounter % 15 === 0) {
        for (let i = 0; i < SHADOW_UI_SLOTS; i++) {
            const dirty = getSlotParam(i, "dirty");
            const isDirty = (dirty === "1");
            if (slotDirtyCache[i] !== isDirty) {
                slotDirtyCache[i] = isDirty;
                needsRedraw = true;
            }
        }
    }

    /* Poll FX display_name for change-based announcements (e.g. key detection).
     * Check every ~1 second (30 ticks at 30fps). Only poll slots that have FX loaded. */
    if (!isOvertakeActive && refreshCounter % 30 === 0) {
        const fxComponents = ["fx1", "fx2", "fx3", "fx4"];
        /* Per-slot FX */
        for (let i = 0; i < SHADOW_UI_SLOTS; i++) {
            const cfg = chainConfigs[i];
            if (!cfg) continue;
            for (const comp of fxComponents) {
                if (!cfg[comp] || !cfg[comp].module) continue;
                const cacheKey = `${i}:${comp}`;
                const name = getSlotParam(i, `${comp}:display_name`);
                if (name && name !== fxDisplayNameCache[cacheKey]) {
                    const prev = fxDisplayNameCache[cacheKey];
                    fxDisplayNameCache[cacheKey] = name;
                    if (prev) {
                        announce(name);
                        needsRedraw = true;
                    }
                }
            }
        }
        /* Master FX */
        const masterFxKeys = ["fx1", "fx2", "fx3", "fx4"];
        for (const key of masterFxKeys) {
            if (!masterFxConfig[key] || !masterFxConfig[key].module) continue;
            const cacheKey = `master:${key}`;
            const name = getSlotParam(0, `master_fx:${key}:display_name`);
            if (name && name !== fxDisplayNameCache[cacheKey]) {
                const prev = fxDisplayNameCache[cacheKey];
                fxDisplayNameCache[cacheKey] = name;
                if (prev) {
                    announce(name);
                    needsRedraw = true;
                }
            }
        }
    }

    let currentTargetSlot = 0;
    if (typeof shadow_get_selected_slot === "function") {
        currentTargetSlot = shadow_get_selected_slot();
    }
    if (!isOvertakeActive && refreshCounter % 30 === 0) {
        refreshSlotModuleSignature(selectedSlot);
        if (currentTargetSlot !== selectedSlot) {
            refreshSlotModuleSignature(currentTargetSlot);
        }
    }

    /* Update text entry state */
    if (isTextEntryActive()) {
        if (tickTextEntry()) {
            needsRedraw = true;
        }
    }

    /* Update shared overlay timeout */
    if (tickOverlay()) {
        needsRedraw = true;
    }

    /* Throttled knob overlay refresh - once per frame instead of per CC */
    refreshPendingKnobOverlay();

    /* Throttled hierarchy knob adjustment - once per frame. During co-run the
     * outer view is OVERTAKE_MODULE; wrap so getKnobContext (cache keyed on
     * view) resolves against the chain editor's view and the accumulated knob
     * delta isn't silently dropped under the wrong context. */
    if (coRunUiActive()) {
        runCoRunChainEdit(processPendingHierKnob);
    } else {
        processPendingHierKnob();
    }

    if (view === VIEWS.CANVAS || (coRunUiActive() && coRunView === VIEWS.CANVAS)) {
        /* In co-run the outer view is OVERTAKE_MODULE, so call through
         * runCoRunChainEdit (sets view=coRunView) — otherwise tickCanvasPreview's
         * own `view !== VIEWS.CANVAS` guard early-returns and the module's tick
         * hook (animation/state polling) never fires. Mirrors the draw path. */
        if (coRunUiActive()) {
            runCoRunChainEdit(tickCanvasPreview);
        } else {
            tickCanvasPreview();
        }
        canvasTickCounter = (canvasTickCounter || 0) + 1;
        if (canvasTickCounter % 3 === 0) needsRedraw = true;
    }

    /* Refresh knob mappings if track-selected slot changed */
    if (lastKnobSlot !== currentTargetSlot) {
        fetchKnobMappings(currentTargetSlot);
        invalidateKnobContextCache();  /* Clear stale contexts when target slot changes */
        /* If in Master FX view, switch to that slot's detail when track button pressed */
        if (view === VIEWS.MASTER_FX) {
            enterChainEdit(currentTargetSlot);
        }
    }

    /* Poll overlay state from shim (sampler/skipback) */
    if (typeof shadow_get_overlay_sequence === "function") {
        const seq = shadow_get_overlay_sequence();
        if (seq !== lastOverlaySeq) {
            lastOverlaySeq = seq;
            overlayState = shadow_get_overlay_state();
        }
    }

    /*
     * The knob grid's per-frame work: poll for a contract that changed under
     * us, advance the staggered read cursor by exactly ONE param, and repaint
     * the knob ring LEDs from values it already holds.
     *
     * BEFORE the REDRAW_INTERVAL gate below, and that ordering is the point.
     * The gate draws every other tick unless `needsRedraw` is set, and a knob
     * TURN does not set it -- measured upstream at 0.34 draws per tick, which
     * is the "laggy knobs" report. tickParamPages asks for the redraw itself
     * (ctx.requestRedraw) and paces its own draws, so the decision lives where
     * the measurement does.
     */
    if (view === VIEWS.PARAM_PAGES) tickParamPages();

    redrawCounter++;
    /* Force redraw every frame when overlay is active (for VU meter + flash) */
    const overlayActive = overlayState && overlayState.type !== OVERLAY_NONE;
    if (!needsRedraw && !overlayActive && (redrawCounter % REDRAW_INTERVAL !== 0)) {
        return;
    }
    needsRedraw = false;

    /* Fullscreen sampler overlay takes over the entire display */
    if (overlayState && drawSamplerOverlay(overlayState)) {
        if (typeof shadow_set_display_overlay === "function") {
            shadow_set_display_overlay(2, 0, 0, 0, 0);
        }
        return;
    }

    /* Skipback toast - render to shadow display, request rect overlay on native */
    if (overlayState && overlayState.type === OVERLAY_SKIPBACK &&
        overlayState.skipbackActive && overlayState.skipbackOverlayTimeout > 0) {
        clear_screen();
        drawSkipbackToast();
        if (typeof shadow_set_display_overlay === "function") {
            shadow_set_display_overlay(1, 9, 22, 110, 20);
        }
        return;
    }

    /* Shift+knob overlay - render to shadow display, request rect overlay on native */
    if (overlayState && overlayState.type === OVERLAY_SHIFT_KNOB &&
        overlayState.shiftKnobActive && overlayState.shiftKnobTimeout > 0) {
        clear_screen();
        drawShiftKnobOverlay(overlayState);
        if (typeof shadow_set_display_overlay === "function") {
            shadow_set_display_overlay(1,
                SHIFT_KNOB_BOX_X, SHIFT_KNOB_BOX_Y,
                SHIFT_KNOB_BOX_W, SHIFT_KNOB_BOX_H);
        }
        return;
    }

    /* No overlay active - clear overlay display mode */
    if (typeof shadow_set_display_overlay === "function") {
        shadow_set_display_overlay(0, 0, 0, 0, 0);
    }

    /* Flush deferred wav player file_path after DSP load */
    wavPlayerTick();

    /* CO-RUN SHM poll: track the live keep_mask (the overlay intercept's
     * wants/cedes reads it) and tear down a stranded overlay if the tool
     * ended its co-run session (its own exit gesture / set change) while an
     * addressed-view overlay was open — the framework already restored the
     * display owner + keep_mask via shadow_corun_end(); clear the JS overlay
     * state so coRunUiActive() goes false and shadow_ui hands the screen back
     * to the tool. */
    if (typeof shadow_corun_state === "function") {
        const _st = shadow_corun_state();
        /* An overlay is STRANDED only when the co-run SESSION beneath it
         * ended. Over a bare primary surface there is no session at all —
         * shadow_corun_state() is null because corun.target was never set,
         * which is the NORMAL condition for a menu-opened overlay
         * (global_settings, knob/LFO editors). Tearing down on bare null
         * was the P5 "click does nothing" bug: the push flipped display
         * ownership and this poll cancelled it one tick later. */
        const overlayOverSession = primarySurface
            ? primaryStack.some(function(e) { return e.kind === "session"; })
            : true;   /* classic tool co-run: an overlay implies a session */
        if (corunOverlayId != null && !_st && overlayOverSession) {
            corunOverlayId = null;
            corunOverlayRootView = -1;
            coRunView = VIEWS.OVERTAKE_MODULE;
            needsRedraw = true;
        }
        /* The overlay intercept's wants/cedes reads this mirror. With a
         * session live it is the SHM truth; over a bare primary the SHM
         * report is null, so read the overlay's own keep mask from the
         * stack top — the same value its push wrote into corun.keep_mask.
         * Without this the mirror stays 0 and the default split cedes
         * jog/click/Back, leaving the overlay drawn but deaf. */
        if (_st && typeof _st.keep_mask === "number") {
            coRunKeepMask = _st.keep_mask | 0;
        } else if (corunOverlayId != null && primaryStackTopIsOverlay()) {
            const _top = primaryStack[primaryStack.length - 1];
            coRunKeepMask = ((_top.claims && _top.claims.overlay_keep_mask) | 0);
        } else {
            coRunKeepMask = 0;
        }
    }

    /* PRIMARY SURFACE: derive + apply ownership claims from the service
     * stack, and unwind stack entries whose co-run session the framework
     * already ended (runs right after the SHM poll above so both observers
     * agree within one tick). Inert until a surface registers. */
    reconcilePrimaryFrameworkClose();
    reconcilePrimaryClaims();

    /* Guarded: a throw in any draw function would otherwise repeat every
     * frame — frozen screen with no recovery, since the C loop keeps
     * calling tick() regardless. (The OVERTAKE_MODULE case has its own
     * handling; this guard covers every other view and the overlays.) */
    try {

    switch (view) {
        case VIEWS.PATCHES:
            drawPatches();
            break;
        case VIEWS.PATCH_DETAIL:
            drawPatchDetail();
            break;
        case VIEWS.COMPONENT_PARAMS:
            drawComponentParams();
            break;
        case VIEWS.PRESETS:
            drawPresets();
            break;
        case VIEWS.PRESET_DETAIL:
            drawPresetDetail();
            break;
        case VIEWS.MASTER_FX:
            drawMasterFx();
            break;
        case VIEWS.FX_BUS_PICKER:
            drawFxBusPicker();
            break;
        case VIEWS.CHAIN_EDIT:
            drawChainEdit();
            break;
        case VIEWS.COMPONENT_SELECT:
            drawComponentSelect();
            break;
        case VIEWS.CHAIN_SETTINGS:
            drawChainSettings();
            break;
        case VIEWS.COMPONENT_EDIT:
            if (loadedModuleUi && loadedModuleUi.tick) {
                /* Let the loaded module UI handle its own tick/draw */
                loadedModuleUi.tick();
            } else {
                /* Fall back to simple preset browser */
                drawComponentEdit();
            }
            break;
        /* The grid draws PAGE_KNOBS and the page kinds the controller owns.
         * A kind it deliberately does not own (modes, child) makes it return
         * false, and the LIST editor -- which has those screens -- takes the
         * component over for this frame. */
        case VIEWS.PARAM_PAGES:
            if (!drawParamPages()) {
                if (enterHierarchyEditorFromParamPages()) drawHierarchyEditor();
            }
            break;
        case VIEWS.HIERARCHY_EDITOR:
            drawHierarchyEditor();
            break;
        case VIEWS.CANVAS:
            drawCanvasPreview();
            break;
        case VIEWS.FILEPATH_BROWSER:
            drawFilepathBrowser();
            break;
        case VIEWS.KNOB_EDITOR:
            drawKnobEditor();
            break;
        case VIEWS.KNOB_PARAM_PICKER:
            drawKnobParamPicker();
            break;
        case VIEWS.DYNAMIC_PARAM_PICKER:
            drawDynamicParamPicker();
            break;
        case VIEWS.STORE_PICKER_RESULT:
            drawStorePickerResult();
            break;
        case VIEWS.GLOBAL_SETTINGS:
            drawGlobalSettings();
            break;
        case VIEWS.TOOLS:
            drawToolsMenu();
            break;
        case VIEWS.TOOL_FILE_BROWSER:
            drawToolFileBrowser();
            break;
        case VIEWS.TOOL_SET_PICKER:
            drawToolSetPicker();
            break;
        case VIEWS.TOOL_ENGINE_SELECT:
            drawToolEngineSelect();
            break;
        case VIEWS.TOOL_CONFIRM:
            drawToolConfirm();
            break;
        case VIEWS.TOOL_PROCESSING:
            pollToolProcess();
            drawToolProcessing();
            break;
        case VIEWS.TOOL_RESULT:
            drawToolResult();
            break;
        case VIEWS.TOOL_STEM_REVIEW:
            drawToolStemReview();
            break;
        case VIEWS.LFO_EDIT:
            drawLfoEdit();
            break;
        case VIEWS.LFO_TARGET_COMPONENT:
            drawLfoTargetComponent();
            break;
        case VIEWS.LFO_TARGET_PARAM:
            drawLfoTargetParam();
            break;
        case VIEWS.OVERTAKE_MODULE:
            try {
                /* Handle exit — LED restore is handled by C-side cache.
                 * When overtake_mode drops to 0, the shim detects the transition
                 * and progressively replays Move's cached LED state. */
                if (overtakeExitPending) {
                    debugLog("OVERTAKE tick: exit phase");
                    clear_screen();
                    print(40, 28, "Exiting...", 1);
                    completeOvertakeExit();
                }
                /* Handle deferred init - progressively clear LEDs then call module init() */
                else if (overtakeInitPending) {
                    overtakeInitTicks++;
                    /* Log every tick during init phase for debugging */
                    debugLog("OVERTAKE init phase: tick=" + overtakeInitTicks + " ledIdx=" + ledClearIndex);
                    /* Show loading screen while clearing LEDs. The label is
                     * "Loading..." unless a flow that KNOWS what is loading
                     * set a richer one (the select gate: "Loading <project>").
                     *
                     * ⭑ EXCEPT on a standalone boot with a custom splash, where
                     * a bare "Loading..." is a THIRD screen between the splash
                     * and the app for the sake of ~500 ms (Josh, 2026-08-24:
                     * "is there any way to skip the Loading.... after the
                     * schwung base screen?"). Holding the splash instead says
                     * the same thing — still starting up — without a hand-off
                     * to a screen that carries no more information than the one
                     * it replaced. The WORK is untouched: LEDs still clear on
                     * the same schedule and init still waits out the delay.
                     *
                     * ⚠ Only for the DEFAULT label. A richer one names the
                     * project being loaded, which is real information and beats
                     * the artwork; that path is unchanged. */
                    ensureCustomSplash();
                    if (customSplash && overtakeLoadingLabel === "Loading...") {
                        drawCustomSplash();
                    } else {
                        /* "Loading <name>" carries the name; the bare default
                         * has none, and the header already says LOADING. */
                        const _lbl = String(overtakeLoadingLabel || "");
                        const _nm = _lbl.indexOf("Loading ") === 0 ? _lbl.slice(8) : "";
                        drawLoadingScreen(_nm, _nm ? "" : "Starting up...");
                    }

                    /* Clear LEDs in batches (buffer is small) */
                    const ledsCleared = clearLedBatch();
                    flushLedQueue();  /* Drain queued LED clears to SHM */
                    debugLog("OVERTAKE init phase: ledsCleared=" + ledsCleared);

                    /* After LEDs cleared and delay passed, call init */
                    if (ledsCleared && overtakeInitTicks >= OVERTAKE_INIT_DELAY_TICKS) {
                        overtakeInitPending = false;
                        overtakeLoadingLabel = "Loading...";  /* consume any select-gate label */
                        ledClearIndex = 0;  /* Reset for next time */
                        debugLog("loadOvertakeModule: init delay complete, calling init()");
                        if (overtakeModuleCallbacks && overtakeModuleCallbacks.init) {
                            try {
                                overtakeModuleCallbacks.init();
                                debugLog("loadOvertakeModule: init() returned successfully");
                                repairSwallowedShiftRelease("launch");
                            } catch (e) {
                                debugLog("loadOvertakeModule: init() threw exception: " + e);
                                /* Exit overtake on init error */
                                exitOvertakeMode();
                            }
                        }
                        /* Clean up reconnect flag after init (no-op for fresh loads) */
                        delete globalThis.host_tool_reconnect;
                        flushLedQueue();  /* Drain any LEDs set during init() */
                    }
                } else {
                    /* Flush accumulated encoder deltas as synthetic CC messages
                     * before calling tick(). This batches rapid knob turns into
                     * a single message per knob per frame. The accumulated count
                     * is encoded as: CW = count (1-63), CCW = 128 - abs(count).
                     * Modules using decodeDelta() will get direction; modules
                     * reading the raw value get the magnitude for acceleration. */
                    if (overtakeModuleCallbacks && overtakeModuleCallbacks.onMidiMessageInternal) {
                        for (let k = 0; k < NUM_KNOBS; k++) {
                            if (overtakeKnobDelta[k] !== 0) {
                                const d = overtakeKnobDelta[k];
                                const ccVal = d > 0 ? Math.min(d, 63) : Math.max(128 + d, 65);
                                try {
                                    runToolCallback(function() {
                                        overtakeModuleCallbacks.onMidiMessageInternal([0xB0, KNOB_CC_START + k, ccVal]);
                                    });
                                } catch (e) {
                                    debugLog("OVERTAKE flush knob exception: " + e);
                                    exitOvertakeMode();
                                    break;
                                }
                                overtakeKnobDelta[k] = 0;
                            }
                        }
                        if (overtakeJogDelta !== 0) {
                            const d = overtakeJogDelta;
                            const ccVal = d > 0 ? Math.min(d, 63) : Math.max(128 + d, 65);
                            try {
                                runToolCallback(function() {
                                    overtakeModuleCallbacks.onMidiMessageInternal([0xB0, MoveMainKnob, ccVal]);
                                });
                            } catch (e) {
                                debugLog("OVERTAKE flush jog exception: " + e);
                                exitOvertakeMode();
                            }
                            overtakeJogDelta = 0;
                        }
                    } else {
                        /* No MIDI handler, just clear accumulators */
                        for (let k = 0; k < NUM_KNOBS; k++) overtakeKnobDelta[k] = 0;
                        overtakeJogDelta = 0;
                    }

                    /* POWER: a module that exports globalThis.onPowerButton
                     * answers the button itself (the onSessionExitRequest
                     * convention). The claim is DERIVED from that export, every
                     * tick (idempotent; the binding logs only on a change), so
                     * the module calls nothing and a resume re-claims by
                     * itself; exit and suspend drop it. Claimed, Move still
                     * gets every power SysEx and decides what is a press: its
                     * "Press wheel to shut down" announcement is the press,
                     * the host closes that prompt with Back, and it is
                     * delivered here (as 0x2A, a tap). The SysEx themselves
                     * are logged and handed to onPowerReport — they carry
                     * battery and charger reports as well as the button
                     * (src/host/shim_power_gate.h). */
                    {
                        if (typeof host_power_claim === "function")
                            host_power_claim(typeof globalThis.onPowerButton === "function" ? 1 : 0);
                        for (let n = 0; n < 2; n++) {
                            const powerRaw = typeof shadow_get_power_button === "function" ? shadow_get_power_button() : 0;
                            if (!powerRaw) break;
                            if (powerRaw & 0x20000) {
                                debugLog("POWER Move raised its power prompt -> closed with Back, press to the module");
                                if (typeof globalThis.onPowerButton === "function") {
                                    try { runToolCallback(function() { globalThis.onPowerButton(0x2A); }); }
                                    catch (e) { debugLog("OVERTAKE onPowerButton exception: " + e); }
                                }
                                continue;
                            }
                            const powerFlags = (powerRaw >> 8) & 0xFF;
                            const powerVal = powerRaw & 0xFF;
                            debugLog("POWER SysEx F0 00 21 1D 01 01 3A " + powerFlags.toString(16).padStart(2, "0") + " " +
                                     powerVal.toString(16).padStart(2, "0") + " 00 F7 -> passed to Move");
                            /* The same message is Move's battery report: the
                             * value is the charge in percent, flag 0x20 = on the
                             * charger. A module that exports onPowerReport gets
                             * each one (no report arrives at launch — the next
                             * comes when the level moves by 1%). */
                            if (typeof globalThis.onPowerReport === "function") {
                                try { runToolCallback(function() { globalThis.onPowerReport(powerFlags, powerVal); }); }
                                catch (e) { debugLog("OVERTAKE onPowerReport exception: " + e); }
                            }
                        }
                    }

                    /* Call the overtake module's tick() function with the
                     * tool's real host APIs (see runToolCallback). */
                    if (overtakeModuleCallbacks && overtakeModuleCallbacks.tick) {
                        try {
                            runToolCallback(function() { overtakeModuleCallbacks.tick(); });
                        } catch (e) {
                            debugLog("OVERTAKE tick() exception: " + e);
                            /* Exit overtake on tick error */
                            exitOvertakeMode();
                        }
                    }
                    flushLedQueue();  /* Drain queued LED updates to SHM after module tick */

                    /* CO-RUN: render chain editor over the tool's frame. By
                     * contract, a tool that enables co-run agrees not to draw
                     * to OLED while an overlay is up — but even if it does,
                     * every overlay subtree draw starts with clear_screen()
                     * so the editor's pixels win. */
                    if (coRunUiActive()) {
                        runCoRunChainEdit(dispatchCoRunDraw);
                    }
                }
            } catch (e) {
                debugLog("OVERTAKE_MODULE case EXCEPTION: " + e);
                /* Exit overtake on any exception */
                exitOvertakeMode();
            }
            break;
        default:
            /* Unknown view — draw the Tools menu as the recoverable screen
             * (the SLOTS fallback died with the SLOTS view, P5). */
            drawToolsMenu();
    }

    if (view !== VIEWS.CANVAS) {
        /* Draw text entry on top if active */
        if (isTextEntryActive()) {
            drawTextEntry();
        }

        /* Draw warning overlay if active */
        if (warningActive) {
            drawMessageOverlay(warningTitle, warningLines);
        }

        if (feedbackGateActive() &&
            (typeof shadow_get_display_mode !== "function" || shadow_get_display_mode() === 1)) {
            feedbackGateDraw();
        }

        /* Draw overlay on top of main view (uses shared overlay system) */
        drawOverlay();
    }

    } catch (e) {
        /* tick draw EXCEPTION — log once per distinct error, show a brief
         * error screen this frame, and fall back to the slots view so the
         * next frame draws something known-good. */
        if (lastDrawError !== String(e)) {
            lastDrawError = String(e);
            debugLog("tick draw EXCEPTION in view " + view + ": " + e +
                     (e && e.stack ? "\n" + e.stack : ""));
        }
        try {
            clear_screen();
            print(10, 22, "UI error, recovering", 1);
            print(10, 34, String(e).substring(0, 21), 1);
        } catch (e2) { /* display unavailable — nothing more to do */ }
        if (view !== VIEWS.TOOLS) {
            parkOnToolsMenu();
            announce("UI error, returning to Tools");
        }
        needsRedraw = true;
    }
};

globalThis.onMidiMessageInternal = function(data) {
    const status = data[0];
    const d1 = data[1];
    const d2 = data[2];

    /* Skip splash on any button press */
    if (splashActive && d2 > 0) {
        splashActive = false;
        if (typeof shadow_select_phase_active === "function" &&
                   shadow_select_phase_active()) {
            /* Boot set-select gate: an early press (often the very pad tap
             * that will choose a set) must land on the select screen, not
             * dismiss the display to Move. */
            enterSelectPhaseView();
        } else {
            if (typeof shadow_request_exit === "function") {
                shadow_request_exit();
            }
        }
        return;
    }

    /* Set-select actuator: no user surface — the shim strips every physical
     * control for the duration, and the target was chosen before arming.
     * Consume and ignore. */
    if (view === VIEWS.SELECT_PHASE) return;

    /* Always track shift state (CC 49), even when canvas or other views consume MIDI */
    if ((status & 0xF0) === 0xB0 && d1 === 49) {
        hostShiftHeld = (d2 > 0);
    }
    /* Always track mute state (CC 88) — modifier for Mute+JogClick module-bypass shortcut */
    if ((status & 0xF0) === 0xB0 && d1 === 88) {
        hostMuteHeld = (d2 > 0);
    }

    /* Debug: log all MIDI when in overtake mode to diagnose escape issues.
     *
     * ⚠⚠ NOT for status < 0x80. Those are torn/stale reads of the unfiltered
     * hardware MIDI_IN buffer — the publisher in schwung_shim.c discards them by
     * the same test, so they never reach a tool and logging them describes
     * nothing. They are also the overwhelming majority: measured 2026-08-26 on
     * Josh's device, 18342 of 19281 lines (95%) in a sample were this one line
     * with status=0, in a debug.log that had reached 712 MB.
     *
     * ⭑ This is a diagnostic in a HOT PATH with no rate limit, and dAVEBOx is
     * ALWAYS in overtake — so it fired twice per MIDI event, every event, straight
     * to disk, for the whole session. That is file I/O on the loop that has to
     * drain the input ring, and the ring drops silently when full. */
    if (overtakeMidiLogEnabled() && view === VIEWS.OVERTAKE_MODULE && (status & 0x80)) {
        debugLog(`MIDI_IN: view=${view} status=${status} d1=${d1} d2=${d2} loaded=${overtakeModuleLoaded} callbacks=${!!overtakeModuleCallbacks}`);
    }

    /* Feedback gate intercepts CC input while modal is showing — but only while
     * the shadow UI is on screen, so a pending boot/unplug feedback modal can
     * never steal Move's native jog/back when the shadow UI is hidden. */
    if (feedbackGateActive() && (status & 0xF0) === 0xB0 &&
        (typeof shadow_get_display_mode !== "function" || shadow_get_display_mode() === 1)) {
        if (feedbackGateInput(d1, d2)) {
            needsRedraw = true;
            return;
        }
    }

    /* In co-run the outer view is OVERTAKE_MODULE; the canvas is the active
     * co-run overlay when coRunView === CANVAS. Steal jog-click/Back to close it
     * (wrapped so coRunView returns to the hierarchy editor), mirroring the
     * non-co-run steal below. */
    var canvasInCorun = coRunUiActive() && coRunView === VIEWS.CANVAS;
    var canvasEnterable = (view === VIEWS.CANVAS || canvasInCorun) && canvasIsEnterable();
    if ((view === VIEWS.CANVAS || canvasInCorun) && (status & 0xF0) === 0xB0) {
        /*
         * ⭐⭐ SHIFT+JOG IS THE ESCAPE HATCH, and it is never the module's.
         *
         * An enterable canvas owns the jog, the click and (until it declines)
         * Back, so a module whose navigation is broken -- or simply deeper than
         * the user expected -- can make leaving feel like work. Shift+jog closes
         * the canvas and DOES NOT CONSUME THE TURN: the event falls through to
         * the screen underneath, which pages. Exit and move on, in one gesture.
         *
         * ⭑ Not new grammar: Shift+jog already pages out of every entered door,
         * and Shift+click already reaches the section picker from anywhere. A
         * dive was the one screen with no such way out.
         *
         * ⚠ NEVER OFFERED TO THE MODULE and not gated on `enterable` -- an
         * escape hatch a module can decline is not an escape hatch.
         */
        if (d1 === 14 && isShiftHeld() && d2 !== 0) {
            if (canvasInCorun) runCoRunChainEdit(function() { closeCanvasPreview(true); });
            else closeCanvasPreview(true);
            needsRedraw = true;
            /* NO return: the turn belongs to whatever is underneath now. */
        } else
        /* ⭐ AN ENTERABLE CANVAS KEEPS THE CLICK. Declining to steal is all that
         * is needed -- the press falls through to dispatchCanvasMidi below like
         * every other CC, and the module's onMidi sees it. */
        if (d1 === MoveMainButton && d2 > 0 && !canvasEnterable) {
            if (canvasInCorun) runCoRunChainEdit(function() { closeCanvasPreview(false); });
            else closeCanvasPreview(false);
            announce("Hierarchy Editor");
            needsRedraw = true;
            return;
        }
        if (d1 === MoveBack && d2 > 0) {
            /* ⭐ BACK IS THE EXIT CONTRACT, and it is what makes handing over the
             * click safe:
             *
             *   handleBack() === true   "I went up a level"    -> stay inside
             *   anything else           "I am at my top level" -> the host closes
             *
             * So a module implements a way UP, never a way OUT. Offered only to
             * an enterable canvas -- a visualiser has no levels to climb, and
             * asking it would make Back's meaning depend on a hook nobody
             * declared. A throwing hook answers CANVAS_HOOK_ABSENT, so it can
             * never hold the button. */
            if (canvasEnterable && canvasOverlayHookResult("handleBack") === true) {
                needsRedraw = true;
                return;
            }
            if (canvasInCorun) runCoRunChainEdit(function() { closeCanvasPreview(true); });
            else closeCanvasPreview(true);
            announce("Hierarchy Editor");
            needsRedraw = true;
            return;
        }
    }



    /* Handle text entry MIDI if active */
    if (isTextEntryActive()) {
        if (handleTextEntryMidi(data)) {
            needsRedraw = true;
            return;  /* Consumed by text entry */
        }
    }

    /*
     * The knob grid owns every control while it is up: eight encoders, their
     * touch sensors, the jog and Back. page_input.mjs decodes them and
     * page_controller.mjs decides; this only routes.
     *
     * After text entry, because a Save keyboard sits OVER the grid without
     * calling setView -- `view` is still PARAM_PAGES while you are typing, and
     * the keys have to reach the keyboard.
     */
    if (view === VIEWS.PARAM_PAGES && paramPagesActive() && !isTextEntryActive()) {
        if (handleParamPagesMidi(data)) {
            needsRedraw = true;
            return;
        }
    }

    if (dispatchCanvasMidi(data, "internal")) {
        needsRedraw = true;
        return;
    }

    /* Dismiss warning overlay on button presses, but not knob turns. */
    if (warningActive && (status & 0xF0) === 0xB0 && d2 > 0) {
        const isMainKnobTurn = d1 === MoveMainKnob;
        const isParamKnobTurn = d1 >= KNOB_CC_START && d1 <= KNOB_CC_END;
        if (!isMainKnobTurn && !isParamKnobTurn) {
            dismissWarning();
            return;  /* Consumed - don't process further */
        }
    }

    /* When a module UI is loaded, route MIDI to it (except Back button) */
    if (view === VIEWS.COMPONENT_EDIT && loadedModuleUi) {
        /* Always handle Back ourselves to allow exiting */
        if ((status & 0xF0) === 0xB0 && d1 === MoveBack && d2 > 0) {
            handleBack();
            return;
        }

        /* Route everything else to the loaded module UI */
        if (loadedModuleUi.onMidiMessageInternal) {
            loadedModuleUi.onMidiMessageInternal(data);
            needsRedraw = true;
        }
        return;
    }

    /* When in overtake module view, route MIDI to the overtake module */
    /* Don't forward MIDI until init() has been called (overtakeInitPending = false) */
    if (view === VIEWS.OVERTAKE_MODULE && overtakeModuleLoaded && overtakeModuleCallbacks && !overtakeInitPending) {
        /* Track shift locally - shim's shift tracking doesn't work in overtake mode */
        if ((status & 0xF0) === 0xB0 && d1 === 49) {  /* CC 49 = Shift */
            hostShiftHeld = (d2 > 0);
        }

        /* Track volume knob touch for Shift+Vol+Jog escape detection */
        if ((status & 0xF0) === MidiNoteOn) {
            if (d1 === VOLUME_TOUCH_NOTE) {
                hostVolumeKnobTouched = (d2 > 0);
            }
        }

        /* Debug: log key state. Same status < 0x80 exclusion as MIDI_IN above,
         * and for the same reason — this is the second of the two lines that
         * were filling the log with packets no tool ever sees. */
        if (overtakeMidiLogEnabled() && (status & 0x80)) {
            debugLog(`OVERTAKE MIDI: status=${status} d1=${d1} d2=${d2} hostShift=${hostShiftHeld} volTouch=${hostVolumeKnobTouched}`);
        }

        /* HOST-LEVEL ESCAPE: Shift+Vol+Jog Click always exits overtake mode
         * This runs BEFORE passing MIDI to the module, ensuring escape always works */
        if ((status & 0xF0) === 0xB0 && d1 === MoveMainButton && d2 > 0) {
            debugLog(`JOG CLICK: hostShift=${hostShiftHeld} volTouch=${hostVolumeKnobTouched}`);
            if (hostShiftHeld && hostVolumeKnobTouched) {
                debugLog("HOST: Shift+Vol+Jog detected, exiting overtake mode");
                if (toolOvertakeActive) {
                    exitToolOvertake();
                } else {
                    exitOvertakeMode();
                }
                return;
            }
        }

        /* Back button handling for suspend_keeps_js modules — Wave Editor convention.
         * Back alone: suspend (module parks in background, ticks continue).
         * Shift+Back: full exit (unload module).
         * Skip while co-run is active: the chain editor claims Back. */
        if ((status & 0xF0) === 0xB0 && d1 === MoveBack && d2 > 0 && overtakeSuspendKeepsJs && !coRunUiActive()) {
            if (hostShiftHeld) {
                /* In a standalone session this host IS the session: there is no
                 * shadow UI worth returning to, because the user launched
                 * straight into a module and everything happens through it. So
                 * Shift+Back leaves the whole host and hands the device back to
                 * stock Schwung, rather than unloading the module and stranding
                 * them on an empty menu.
                 *
                 * Gated on a marker the launcher writes, not on this being the
                 * davebox build: modules and this UI live in directories SHARED
                 * with the stock install, so the same code runs under both and
                 * only a runtime signal can tell them apart. Absent the marker
                 * this is exactly the stock behaviour.
                 *
                 * The script only stops this host; the launcher is waiting on it
                 * and owns the restore. */
                if (standaloneSessionActive()) {
                    /* Offer the exit to the module first. A module that
                     * exports onSessionExitRequest owns the leave-taking —
                     * it can save, paint a farewell frame and clear its LEDs
                     * before running the exit script itself (truthy return =
                     * taken). Running the script from here tears the stack
                     * down around whatever the module had on the surface. */
                    if (typeof globalThis.onSessionExitRequest === "function") {
                        let taken = false;
                        try { taken = !!globalThis.onSessionExitRequest(); }
                        catch (e) { debugLog("HOST: onSessionExitRequest threw: " + e); }
                        if (taken) {
                            debugLog("HOST: Shift+Back → module owns the session exit");
                            return;
                        }
                    }
                    debugLog("HOST: Shift+Back → leaving the standalone host");
                    if (typeof host_system_cmd === "function") {
                        host_system_cmd("sh " + STANDALONE_DIR + "/scripts/exit-to-stock.sh");
                        return;
                    }
                    debugLog("HOST: no host_system_cmd — falling back to module exit");
                }
                debugLog("HOST: Shift+Back → full exit (suspend_keeps_js module)");
                if (toolOvertakeActive) exitToolOvertake();
                else exitOvertakeMode();
                return;
            }
            if (!overtakeSuspendSelfManaged) {
                debugLog("HOST: Back → suspend (module parks in background)");
                suspendOvertakeMode();
                return;
            }
            /* suspend_self_managed: the module owns plain Back for its own
             * navigation and calls host_suspend_overtake() when it decides to
             * park. Fall through to its onMidiMessageInternal (Shift+Back above
             * is still the host's universal full-exit). */
        }

        /* CO-RUN: intercept chain-editor navigation CCs (jog turn, jog click,
         * track buttons) BEFORE encoder accumulation or tool dispatch. Tool
         * keeps everything else (pads, step buttons, knobs, transport, Shift).
         * Back is conditionally intercepted: when the editor is in a sub-view
         * (PATCHES, COMPONENT_*, KNOB_*, etc.) Back navigates up within the
         * editor; at CHAIN_EDIT (the top level) Back is silent so the tool's
         * own exit gesture (e.g. Menu) takes over. */
        if (coRunUiActive() && (status & 0xF0) === 0xB0) {
            if (d1 === MoveMainKnob && coRunWants(CORUN_GRP_JOG_TURN)) {
                const delta = decodeDelta(d2);
                if (delta !== 0) runCoRunChainEdit(function() { handleJog(delta); });
                needsRedraw = true;
                return;
            }
            if (d1 === MoveMainButton && d2 > 0 && coRunWants(CORUN_GRP_JOG_CLICK)) {
                /* Mirror the non-overtake Shift+Click handler (line ~15259):
                 * Shift+Click in CHAIN_EDIT → handleShiftSelect (enter
                 * component edit). Plain Click → handleSelect. */
                runCoRunChainEdit(function() {
                    if (hostShiftHeld && view === VIEWS.CHAIN_EDIT && selectedChainComponent >= 0) {
                        handleShiftSelect();
                    } else if (hostShiftHeld && view === VIEWS.MASTER_FX && selectedMasterFxComponent >= 0 && selectedMasterFxComponent < activeFxBus.slotCount) {
                        enterMasterFxModuleSelect(selectedMasterFxComponent);
                    } else {
                        handleSelect();
                    }
                });
                needsRedraw = true;
                return;
            }
            /* Back in an overlay: pop within the view; at the overlay's root
             * (corunOverlayRootView) close it to return to the underlay. The
             * close is a service-stack pop so claims re-derive. */
            if (d1 === MoveBack && d2 > 0 && coRunWants(CORUN_GRP_BACK)) {
                if (coRunView === corunOverlayRootView) {
                    host_close_service_impl(null);
                } else {
                    runCoRunChainEdit(function() { handleBack(); });
                }
                needsRedraw = true;
                return;
            }
            /* Shift (CC 49): give it ONLY to the overlay. hostShiftHeld
             * was already updated earlier before this branch, so the
             * isShiftHeld()-based code paths see the right state. Eating it
             * here prevents the tool from reacting (e.g. its own Shift+button
             * shortcuts while you're navigating the overlay). */
            if (d1 === 49 && coRunWants(CORUN_GRP_SHIFT)) {
                needsRedraw = true;
                return;
            }
            /* Menu (CC 50): an overlay closes (returns to the synth). */
            if (d1 === 50 && d2 > 0) {
                host_close_service_impl(null);
                needsRedraw = true;
                return;
            }
            /* Track buttons: an overlay has no chain slot — swallow so a
             * stray press can't disturb the underlay's session. */
            if (d1 >= 40 && d1 <= 43 && d2 > 0 && coRunWants(CORUN_GRP_TRACK_BUTTONS)) {
                needsRedraw = true;
                return;
            }
            /* Knob CCs (71-78): drive the focused chain component's params,
             * mirroring the non-overtake editor path (adjustKnobAndShow, with the
             * handleKnobTurn slot-global fallback). Wrapped in runCoRunChainEdit
             * so getKnobContext resolves against the editor's view rather than
             * OVERTAKE_MODULE (the context cache is keyed on view). Returns
             * before the tool knob-accumulation below, so the tool no longer
             * receives knob turns while co-run is active. Knob TOUCH notes still
             * forward to the tool — intentional turn-only split. */
            if (d1 >= KNOB_CC_START && d1 <= KNOB_CC_END && coRunWants(CORUN_GRP_KNOBS)) {
                const _kIdx = d1 - KNOB_CC_START;
                const _kDelta = decodeDelta(d2);
                if (_kDelta !== 0) {
                    runCoRunChainEdit(function() {
                        if (!adjustKnobAndShow(_kIdx, _kDelta)) handleKnobTurn(_kIdx, _kDelta);
                    });
                    needsRedraw = true;
                }
                return;
            }
        }

        /* Accumulate encoder/jog CCs instead of forwarding immediately.
         * Deltas are flushed as synthetic messages before tick(). */
        if ((status & 0xF0) === 0xB0) {
            if (d1 >= KNOB_CC_START && d1 <= KNOB_CC_END) {
                const knobIdx = d1 - KNOB_CC_START;
                overtakeKnobDelta[knobIdx] += decodeDelta(d2);
                needsRedraw = true;
                return;
            }
            if (d1 === MoveMainKnob) {
                overtakeJogDelta += decodeDelta(d2);
                needsRedraw = true;
                return;
            }
        }

        /* CO-RUN: knob capacitive touch (NoteOn for MoveKnob1Touch..8Touch;
         * d2>0 = touch, d2==0 = release). Route to the chain editor for
         * value-peek on touch and overlay dismiss on release, mirroring the
         * non-overtake touch handlers, wrapped so getKnobContext resolves under
         * the editor's view. Does NOT return — falls through to the tool forward
         * below so the tool still receives both touch edges (it already gets these
         * notes pre-change; keeping that avoids a stranded knobTouched on exit).
         * Release drains BOTH the hierarchy (pendingHierKnob) and slot-global
         * (pendingKnob) paths, which is what actually clears the value popup. */
        if (coRunUiActive() && (status & 0xF0) === MidiNoteOn &&
                d1 >= MoveKnob1Touch && d1 <= MoveKnob8Touch && coRunWants(CORUN_GRP_TOUCH)) {
            const _tk = d1 - MoveKnob1Touch;
            if (d2 > 0) {
                runCoRunChainEdit(function() {
                    const mmRole = getMultiMarkerKnobRole(_tk);
                    if (mmRole) {
                        if (mmRole.type === "marker") {
                            selectActiveWavMarker(mmRole.member);
                            const val = getSlotParam(hierEditorSlot, mmRole.member.fullKey);
                            showOverlay(mmRole.member.meta.name || mmRole.member.key,
                                        formatParamForOverlay(parseFloat(val), mmRole.member.meta));
                        } else if (mmRole.type === "zoom") {
                            const anchor = mmRole.anchor;
                            const cur = getWavZoomLevel(hierEditorSlot, anchor.meta, anchor.fullKey);
                            const factor = Math.pow(2, cur);
                            const label = cur > 0.01 ? `${factor.toFixed(factor < 10 ? 1 : 0)}x` : "1x (off)";
                            showOverlay("Zoom", label);
                        }
                    } else if (!showKnobOverlay(_tk)) {
                        handleKnobTurn(_tk, 0);
                    }
                });
            } else {
                runCoRunChainEdit(function() {
                    if (pendingHierKnobIndex === _tk) {
                        processPendingHierKnob();
                        pendingHierKnobIndex = -1;
                        pendingHierKnobDelta = 0;
                    }
                    if (pendingKnobIndex === _tk && pendingKnobDelta !== 0) {
                        refreshPendingKnobOverlay();
                    }
                });
            }
            needsRedraw = true;
        }

        /* Route non-encoder MIDI to the overtake module immediately, with
         * the tool's real host APIs swapped in. */
        if (overtakeModuleCallbacks.onMidiMessageInternal) {
            try {
                runToolCallback(function() { overtakeModuleCallbacks.onMidiMessageInternal(data); });
                needsRedraw = true;
            } catch (e) {
                debugLog("OVERTAKE onMidiMessageInternal exception: " + e);
                /* Exit overtake on MIDI handler error */
                exitOvertakeMode();
            }
        }
        return;
    }

    /* Handle CC messages */
    if ((status & 0xF0) === 0xB0) {
        if (d1 === MoveMainKnob) {
            const delta = decodeDelta(d2);
            if (delta !== 0) {
                handleJog(delta);
            }
            return;
        }
        if (d1 === MoveMainButton && d2 > 0) {
            /* Shift+Click in chain edit enters component edit mode */
            if (isShiftHeld() && view === VIEWS.CHAIN_EDIT && selectedChainComponent >= 0) {
                handleShiftSelect();
            } else if (isShiftHeld() && view === VIEWS.MASTER_FX && selectedMasterFxComponent >= 0 && selectedMasterFxComponent < activeFxBus.slotCount) {
                /* Shift+Click in FX editor enters module selector for the slot */
                enterMasterFxModuleSelect(selectedMasterFxComponent);
            } else {
                handleSelect();
            }
            return;
        }
        if (d1 === MoveBack && d2 > 0) {
            handleBack();
            return;
        }

        /* Handle knob CCs (71-78) for parameter control */
        if (d1 >= KNOB_CC_START && d1 <= KNOB_CC_END) {
            const knobIndex = d1 - KNOB_CC_START;
            const delta = decodeDelta(d2);

            /* The filepath browser is a full-screen list. Falling through
             * wrote knob_N_adjust into the SELECTED SLOT's global knob mapping
             * — a silent, unasked-for write behind a browser that covers the
             * screen, whose only visible sign was a legacy "Knob 1" card
             * sitting on top of the file list. Scroll the list instead. */
            if (view === VIEWS.FILEPATH_BROWSER) {
                filepathBrowserKnobAccum += delta;
                while (filepathBrowserKnobAccum >= FILEPATH_BROWSER_KNOB_PER_STEP) {
                    filepathBrowserKnobAccum -= FILEPATH_BROWSER_KNOB_PER_STEP;
                    filepathBrowserJog(1);
                }
                while (filepathBrowserKnobAccum <= -FILEPATH_BROWSER_KNOB_PER_STEP) {
                    filepathBrowserKnobAccum += FILEPATH_BROWSER_KNOB_PER_STEP;
                    filepathBrowserJog(-1);
                }
                return;
            }

            /* Use shared knob handler for hierarchy/chain editor contexts */
            if (adjustKnobAndShow(knobIndex, delta)) {
                return;
            }

            /* Default (slot selected, no component): adjust global slot knob mapping */
            handleKnobTurn(knobIndex, delta);
            return;
        }

        /* Handle track button CCs (40-43) for slot selection
         * Track 1 (top) = CC 43 → slot 0, Track 4 (bottom) = CC 40 → slot 3 */
        if (d1 >= TRACK_CC_START && d1 <= TRACK_CC_END && d2 > 0) {
            const slotIndex = TRACK_CC_END - d1;
            if (slotIndex >= 0 && slotIndex < SHADOW_UI_SLOTS) {
                selectedSlot = slotIndex;
                updateFocusedSlot(slotIndex);
                const slotName = slots[slotIndex]?.name || `Slot ${slotIndex + 1}`;
                announce(`Track ${slotIndex + 1}, ${slotName}`);
                needsRedraw = true;
            }
            return;
        }
    }

    /* Handle Note On for knob touch - peek at current value without turning
     * Move sends notes 0-7 for knob capacitive touch (Note On = touch start) */
    if ((status & 0xF0) === MidiNoteOn && d2 > 0) {
        if (d1 >= MoveKnob1Touch && d1 <= MoveKnob8Touch) {
            const knobIndex = d1 - MoveKnob1Touch;

            /* Multi-marker view overrides the level's knob row:
             *   marker knobs (1..N) → switch active marker + show its value
             *   zoom knob (8)       → show current zoom level
             *   unmapped (rest)     → silent, no overlay */
            const mmRole = getMultiMarkerKnobRole(knobIndex);
            if (mmRole) {
                if (mmRole.type === "marker") {
                    selectActiveWavMarker(mmRole.member);
                    const val = getSlotParam(hierEditorSlot, mmRole.member.fullKey);
                    showOverlay(mmRole.member.meta.name || mmRole.member.key,
                                formatParamForOverlay(parseFloat(val), mmRole.member.meta));
                    return;
                }
                if (mmRole.type === "zoom") {
                    const anchor = mmRole.anchor;
                    const cur = getWavZoomLevel(hierEditorSlot, anchor.meta, anchor.fullKey);
                    const factor = Math.pow(2, cur);
                    const label = cur > 0.01 ? `${factor.toFixed(factor < 10 ? 1 : 0)}x` : "1x (off)";
                    showOverlay("Zoom", label);
                    return;
                }
                /* unmapped — swallow the touch so the user doesn't see
                 * stale level mappings (like loop_mode). */
                return;
            }

            /* No knob card over the full-screen browser: it is a list, not a
             * parameter surface, and the card that used to appear there named
             * a mapping the turn was silently rewriting. */
            if (view === VIEWS.FILEPATH_BROWSER) return;

            /* Use shared knob overlay for hierarchy/chain editor contexts */
            if (showKnobOverlay(knobIndex)) {
                return;
            }

            /* Default (chain selected or settings): show overlay for slot's global knob mapping */
            handleKnobTurn(knobIndex, 0);
            return;
        }
    }

    /* Handle Note Off for knob release - clear pending knob state
     * This ensures accumulated deltas are processed before next touch
     *
     * BOTH note-off spellings. This matched only note-on-with-velocity-0, so
     * a real 0x80 note-off left the knob believing it was still held --
     * which, now that a release ends a trigger gesture below, would also
     * leave the latch armed. */
    if (((status & 0xF0) === MidiNoteOn && d2 === 0) ||
        (status & 0xF0) === MidiNoteOff) {
        if (d1 >= MoveKnob1Touch && d1 <= MoveKnob8Touch) {
            const knobIndex = d1 - MoveKnob1Touch;
            /*
             * LETTING GO ENDS A TRIGGER GESTURE, immediately.
             *
             * TRIGGER_KNOB_GESTURE_GAP_MS is the fallback for a cap sensor
             * that never registered; a release is the real boundary. Without
             * this you fire, let go, take hold again, and the next detent is
             * swallowed for up to 270ms -- which reads as a broken control
             * rather than as a safety. Same rule as the knob grid
             * (page_controller.mjs onKnobTouch).
             */
            triggerKnobLastMs[knobIndex] = 0;
            triggerKnobLastKey[knobIndex] = null;
            /* Process hierarchy knob delta */
            if (pendingHierKnobIndex === knobIndex) {
                processPendingHierKnob();
                pendingHierKnobIndex = -1;
                pendingHierKnobDelta = 0;
            }
            /* Process global slot knob delta */
            if (pendingKnobIndex === knobIndex && pendingKnobDelta !== 0) {
                refreshPendingKnobOverlay();
            }
            return;
        }
    }
};

globalThis.onMidiMessageExternal = function(data) {
    if (dispatchCanvasMidi(data, "external")) {
        needsRedraw = true;
    }
};
