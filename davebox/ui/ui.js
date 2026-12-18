/* ui.js — dAVEBOx host entry point.
 * Owns only: the globalThis entry bindings the host calls by name
 * (init / tick / onMidiMessageInternal / onMidiMessageExternal), the MIDI
 * dispatch impls behind them, and the captureError entry-point safety wrap.
 * ALL other logic lives in the ui_*.mjs modules, which import each other
 * freely but NEVER this file. (Modularity refactor, Phases 5-6, 2026-07.) */

import { auRecModalCC } from './ui_audio_rec.mjs';
import {
    MoveUp,
    MoveDown,
    MoveDelete,
    MoveBack,
    MovePlay
} from '/data/UserData/schwung/shared/constants.mjs';

import {
    setButtonLED,
    isNoiseMessage,
    decodeDelta
} from '/data/UserData/schwung/shared/input_filter.mjs';

import {
    installConsoleOverride
} from '/data/UserData/schwung/shared/logger.mjs';

import {
    MoveNoteSession, MoveMainTouch,
    MoveMainKnob, MoveMainButton, MoveCopy,
    LED_OFF,
    NUM_TRACKS,
    TRACK_PAD_BASE,
    BANKS, PAD_MODE_DRUM, MoveCapture } from './ui_constants.mjs';

import { S, knobAltOn } from './ui_state.mjs';
import { nowMs } from './ui_clock.mjs';
import { touchHoldTake, touchHoldFlush } from './ui_touch_hold.mjs';
import { DAVEBOX_HOST_DIR } from './ui_engine.mjs';
import { clipHasContent, effectiveVelocity } from './ui_pure.mjs';
import { showActionPopup, hostIdentity, projectDisplayName, resolveSetLoadDecision } from './ui_persistence.mjs';
import { checkProjectOpened, projectOpenFailedMidi,
         projectListFailedMidi } from './ui_dialogs.mjs';
import { automationParamTouch, automationKnobDispatch, automationKnobReleased, automationClearKey, automationToggleActive,
         automationRegisterSeqApply, automationRegisterMacApply } from './ui_automation.mjs';
import { snapMorphApply } from './ui_snapmorph.mjs';
import { seqAutoTargetForKnob, MoveLoop } from './ui_constants.mjs';
import { sessStripTargets, SESS_KNOB_MODES } from './ui_engine.mjs';
import { daveBoxRotate } from './ui_daves.mjs';
import { miActive, miOnKnob, miOnJog, miOnClick, miOnBack, miClose, miJogTouch, miPadTap, miPadRelease } from './ui_midi_import.mjs';
import { audioChooserOpen, audioChooserRotate, audioChooserClick, audioChooserBack, closeAudioChooser } from './ui_audio_chooser.mjs';
import { audioPanelInput, shortcutLeaves } from './ui_audio_editor.mjs';
import { isSampledTrack, AU_EXT_BASE, AU_NOTE_BASE, bankAutoTarget } from './ui_audio.mjs';
import {
    projectPickerTextEntryMidi, templateTextEntryMidi,
    projectPadPickerTap, projectPadPickerRotate, projectPadPickerClick
} from './ui_dialogs.mjs';
import { MoveShift, MoveLeft, MoveRight, MoveMute } from '/data/UserData/schwung/shared/constants.mjs';
import { computePadNoteMap } from './ui_drummodel.mjs';
import { effectiveClip, invalidateLEDCache, trackColor, forceRedraw, installFlagsWrap, buildLedInitQueue } from './ui_leds.mjs';
import { initPrimarySurface, coRunJogClick } from './ui_corun.mjs';
import { installReadMeter, readMeterTick, readMeterLine, readMeterReset } from './ui_readmeter.mjs';
/*
 * ⚠⚠ REGISTERED EXPLICITLY, through the SAME specifier the widgets import.
 *
 * The bare side-effect import below used to be the whole registration, and on
 * device it put the reader in the wrong module instance: dAVEBOx resolved a
 * real, existing sample and still reported "file not found" (measured
 * 2026-09-07: exists=yes, peaksIo=NO), because two `wav_peaks.mjs` files live
 * on the device — stock's tree and the SA tree — and the io module's own
 * relative import reached one while ui_wav.mjs reached the other. Same module,
 * fine on stock, dead in SA.
 *
 * Importing the io as a VALUE and registering it here makes the instance the
 * one THIS bundle uses, by construction.
 */
import { setWavPeaksIO } from '/data/UserData/schwung/shared/param_pages/wav_peaks.mjs';
import { setPpWavPeaksIo } from './pp_ctx.mjs';
import { WAV_QJS_IO } from '/data/UserData/schwung/shared/param_pages/wav_io_qjs.mjs';
import { setTrackMute, setTrackSolo, stepHoldCheckpoint } from './ui_editops.mjs';
import { applyTrackConfig,
    refreshSeqNotesIfCurrent,
    syncClipsFromDsp, syncMuteSoloFromDsp, restoreUiSidecar,
    liveSendNote, queueCaptureNote,
    _drumRecNoteOns, _drumRecNoteOffs } from './ui_dsp_bridge.mjs';
import { recordNoteOn, recordNoteOff,
    extHeldNotes, extCountInCapture } from './ui_record.mjs';
import { _onPadPress, _onPadRelease, _onPadAftertouch, _onStepButtons, customChordKeyEdit } from './ui_input_pads.mjs';
import { applyBankPick, heldStepJog, bankMapArmable, bankMapScreenNow, bankMapBegin, bankMapEnd, bankMapPadTap, bankMapStepTap,
         bankMapDeferrable, jogDeferBegin, jogDeferTake,
    bankMapRelease, bankMapFollowView } from './ui_input_cc.mjs';
import { standDownBankDisplay } from './ui_state.mjs';
import { _onCCMsg, syncCoRunShift } from './ui_input_cc.mjs';
import { songJobLock, songAnyViewInput } from './ui_song.mjs';
import { soundChainTakesPad, soundChainTakesStep, soundSetChainPadReplay, soundActive, soundOpen, soundResting, soundExit, soundOnCC, soundTrackModifier, soundOnNote, soundOnMidiRaw,
         installGateMemoInvalidation, soundSeqMirror, soundCanvasExternalMidi } from './ui_sound.mjs';
import { soundModeCovered } from './ui_render.mjs';
import { armCardHold } from './ui_prefs.mjs';
import { _tickImpl, applyExtMidiRemap, requestSessionExit, requestPowerOff } from './ui_tick.mjs';
import { batteryReport, lowBatteryInput } from './ui_battery.mjs';
import { dictationHooks } from './ui_audio_input.mjs';
import { setDictationHooks } from '/data/UserData/schwung/shared/dictation.mjs';

/*
 * ⚠⚠ THE WAVE PEAKS IO — WITHOUT THIS, EVERY SAMPLE WIDGET DRAWS NOTHING.
 *
 * `wav_peaks.mjs` reads a file through an INJECTED io and has none by default;
 * `wav_io_qjs.mjs` is the QuickJS half that registers it, and it is separate
 * precisely because it names the `std` and `os` modules, which would make the
 * renderer unloadable under node (where every host test runs).
 *
 * The host registers it from shadow_ui.js. dAVEBOx never did — so in SA
 * `fileSignature()` returned null for every path, `wavPeaksTick` cached the
 * sample as `missing:<path>` with "file not found", and the module editor's
 * sample widgets drew an empty box. ⚠ THE FAILURE IS SILENT AND LOOKS LIKE
 * DATA: a sample whose io is missing is indistinguishable from a sample whose
 * FILE is missing. Reported from the device as "no waveforms on the widgets"
 * (Josh, DR32, 2026-09-06), and the reason the #434 wave-format port had no
 * visible effect in SA.
 *
 * ⚠ IT BELONGS HERE, in the entry point, and nowhere else: this is the one
 * davebox file no test imports (the ui_*.mjs modules import each other, never
 * this one), which is the same property that makes shadow_ui.js the host's
 * place for it.
 *
 * ⚠⚠ THIS COMMENT USED TO SAY "side-effect import, NO EXPORTS — it registers on
 * load", and half of that was false in the direction that gets working code
 * deleted. The module DOES register on load — and it also EXPORTS `WAV_QJS_IO`,
 * which this file imports by name above and hands over explicitly at init.
 *
 * ⭐ THE EXPLICIT HANDOVER IS NOT A DUPLICATE OF THE SELF-REGISTRATION. The
 * device carries two complete installs, so a module reached by two different
 * specifiers is two INSTANCES: the self-registration lands in whichever
 * `wav_peaks` this import resolves to, and the grid's pump and drawer share a
 * DIFFERENT one. That is exactly the bug that made every sample cell draw a
 * flat line while the fullscreen editor drew fine (e744b404). Registering by
 * VALUE — `setWavPeaksIO(WAV_QJS_IO)` and `setPpWavPeaksIo(WAV_QJS_IO)` at init
 * — is what reaches the instance that matters.
 *
 * ⭑ So the bare side-effect import that used to sit here is GONE: the named
 * import above loads the module (and runs its self-registration) already, and
 * keeping a second line that looked like the mechanism was an invitation to
 * delete the one that IS the mechanism.
 */

/* ------------------------------------------------------------------ */
/* UI state                                                             */
/* ------------------------------------------------------------------ */

/* S.clipSteps[track][clip][step] — JS-authoritative mirror of DSP step data */
/* S.clipNonEmpty[track][clip] — cached result of clipHasContent; updated on every S.clipSteps write */

/* Drum mode state */
/* S.drumLaneSteps[t][l] — '0'/'1'/'2' per step (up to 256), cached from DSP for the active clip */
/* S.drumLaneHasNotes[t][l] — true if lane l has any programmed hits */
/* S.drumLaneNote[t][l] — current MIDI note for lane l (JS mirror of the track's drum_lane_note[l]; the same on every clip) */
/* S.drumLaneFlashTick[t][l] — S.tickCount when this lane last fired a hit (for pad flash) */
/* Per-track drum lane mute/solo bitmasks (uint32 mirrors of DSP drum_lane_mute/drum_lane_solo) */
/* Drum Repeat state */
/* Rpt2 state */
/* Per-track per-lane repeat groove state mirrors */
/* SEQ ARP per-clip step_vel[8] mirror. Stored as level 0..4:
 *   0 = step off (no note)
 *   1 = bottom row (vel 10)
 *   4 = top row (vel = incoming) — default. */
/* TRACK ARP per-track step_vel[8] mirror (per-track, not per-clip). */
/* S.drumClipNonEmpty[t][c] — true if any lane in drum clip c of track t has content */
/* Per-track config (formerly TRACK bank 0 params) */

/* Per-tick scene state cache — computed once at top of tick(), O(1) lookup in LED update fns */


/* ------------------------------------------------------------------ */
/* Parameter bank state                                                 */
/* ------------------------------------------------------------------ */

/* S.activeBank: index 0-6 (pad 92-98). CLIP bank (0) is default. */

/* S.knobTouched: 0-7 (MoveKnob1Touch-8Touch note numbers), or -1 = none */

/* Per-physical-knob sensitivity accumulators.
 * S.knobAccum[k] counts raw encoder ticks; fires delta when >= pm.sens.
 * S.knobLastDir[k] tracks last direction for reversal detection.
 * S.knobLocked[k] blocks further firing until touch release (used by lock=true params). */

/* S.bankSelectTick: S.tickCount at last bank select, used for the State 3 timeout.
 * -1 = timeout not active. */

/* S.bankParams[track][bankIdx][knobIdx] = integer value (JS-authoritative).
 * Initialized from BANKS defaults; refreshed from DSP on bank select. */

/* CC PARAM bank (bank 6) — per-track state, JS-authoritative */

/* Scratch palette indices for CC bank live value display (51-58, all undefined in palette).
 * Updated dynamically via SysEx each tick — one entry per knob. */

/* ------------------------------------------------------------------ */
/* Step entry state                                                     */
/* ------------------------------------------------------------------ */

/* S.heldStepBtn: physical button index 0-15 that is currently held (-1 = none).
 * Stored separately from S.heldStep so a second button press doesn't cause the
 * first button's release to exit step edit prematurely. */

/* Metronome */

/* Undo/redo availability (mirrors DSP undo_valid/redo_valid; set on every undoable action) */

/* Per-track mute/solo state (JS mirrors DSP) */

/* Suspend detection (suspend_keeps_js) */

/* Global menu state (Phase 5q) */

/* Tap Tempo screen state */

/* Real-time recording state */

/* ------------------------------------------------------------------ */
/* Lifecycle                                                            */
/* ------------------------------------------------------------------ */

/* --- DIAGNOSTIC (2026-05-23 crash investigation) ---------------------------
 * QuickJS swallows unhandled exceptions thrown inside entry-point callbacks:
 * the module silently stops (presents as a hang/freeze; orphaned audio thread
 * then spins → RT throttle). Wrap the top-level entry points so the NEXT
 * failure writes its error to a file we can pull over ssh instead of vanishing.
 * Deduped by (where|message) → a persistent error writes once (no I/O storm).
 * Errors are swallowed so the module survives. Originally a 2026-05-23 crash
 * diagnostic; kept PERMANENT as entry-point safety (decision at Phase-6b close). */
let _jsErrSeen = {};
let _jsErrBuf = '';
function captureError(where, e) {
    try {
        const msg = (e && e.message) ? e.message : String(e);
        const key = where + '|' + msg;
        if (_jsErrSeen[key]) return;
        _jsErrSeen[key] = 1;
        const stack = (e && e.stack) ? ('\n' + e.stack) : '';
        _jsErrBuf += '[tick=' + (S.tickCount | 0)
                   + ' sv=' + (S.sessionView ? 1 : 0)
                   + ' loop=' + (S.loopHeld ? 1 : 0)
                   + ' lock=' + (S.perfViewLocked ? 1 : 0)
                   + ' susp=' + (S.pendingSuspendSave ? 1 : 0)
                   + '] ' + where + ': ' + msg + stack + '\n\n';
        host_write_file('/data/UserData/schwung/seq8-jserr.log', _jsErrBuf);
    } catch (_e) { /* the logger must never throw */ }
}

globalThis.init = function () {
    installConsoleOverride('SEQ8');
    /* Clear any lingering co-run flag from a prior session — shim's SHM
     * may still hold target/id if we were warm-restarted (Shift+Back +
     * relaunch does not reset shadow_control). The host neutralizes the
     * SHM side of that as part of registration below. */
    S.moveCoRunTrack = -1;
    /* Same reasoning for sound mode: init() re-runs in the SAME runtime on
     * resume, so ui_sound.mjs's module-scope state survives. Start closed. */
    if (soundOpen()) soundExit();
    S.pendingSoundEnterTrack = -1;
    /* Register as the session's primary surface. Every ownership claim —
     * including sysex suppression — is DERIVED by the host from our
     * declared claims + the service stack from here on. */
    initPrimarySurface();
    /* The keyboard's push-to-talk: stopped transport only, monitoring off
     * for the take (ui_audio_input.mjs). */
    setDictationHooks(dictationHooks);
    /* preflight.sh (standalone/scripts/preflight.sh) runs at launch, before
     * this module ever loads, and writes DAVEBOX_HOST_DIR + '/preflight_failed'
     * when a stock-tree seam it checks (owned modules, the Tools-menu stub, the
     * shared/ import surface...) is broken. host_file_exists is a bare stat —
     * an empty file (its content is just "1") counts as existing, which is all
     * that is asked here. Read once; the project picker shows the notice. */
    S.preflightFailed = !!host_file_exists(DAVEBOX_HOST_DIR + '/preflight_failed');
    if (S.bankParams === null)
        S.bankParams = Array.from({length: NUM_TRACKS}, function() {
            return BANKS.map(function(bank) { return bank.knobs.map(function(k) { return k.def; }); });
        });

    const p = host_module_get_param('playing');

    console.log('SEQ8 init: ' + (p === '1' ? 'RESUMED playing' : 'FRESH/stopped'));

    /* SELECT-BEFORE-LOAD. A fresh session (launched from stock, not an
     * in-session relaunch) comes up with NOTHING loaded: the launcher arms
     * fresh_session at entry, create_instance sees it and skips its state
     * load, and the picker opens over an empty instance so the user chooses
     * before anything plays. The launcher's relaunch branch removes the
     * marker, so a project switch or rewire never re-asks.
     *
     * The DSP is asked, not the marker file — it made the decision, and
     * re-deriving it here could disagree with it (the marker is consumed by
     * blanking below, and init() re-runs on resume in the same runtime, where
     * the marker is long gone but the DSP may still be awaiting). */
    const _markerPath = DAVEBOX_HOST_DIR + '/fresh_session';
    let _markerArmed = false;
    const _fs = host_read_file(_markerPath);
    _markerArmed = !!(_fs && _fs.length);
    if (_markerArmed) host_write_file(_markerPath, '');
    /* The DSP is the authority here, and JS only mirrors it. The DSP arms the
     * flag from the marker on its own, so deciding independently in JS would let
     * the two disagree — and a disagreement is the worst state available: the DSP
     * refuses every save while JS, believing a project is live, keeps overwriting
     * the sidecar. Whatever the DSP decided, honour it. */
    const _aw = host_module_get_param('awaiting_select');
    if (_aw === null || _aw === undefined || _aw === '') {
        /* Key unimplemented => the dsp.so predates select-before-load. That
         * is a REAL deploy shape: bundle_ui.sh + install.sh ships JS alone
         * over an existing dsp.so. Fall back to the marker and the old
         * behaviour (picker over an already-loaded boot project) rather
         * than silently losing the picker with nothing logged. */
        S.awaitingProjectSelect = false;
        if (_markerArmed) {
            console.log('SEQ8 init: dsp.so has no awaiting_select — ' +
                        'select-before-load unavailable, picker over boot project');
            S.pendingOpenProjectPicker = true;
        }
    } else {
        S.awaitingProjectSelect = (parseInt(_aw, 10) === 1);
    }
    if (S.awaitingProjectSelect) {
        /* Drop any picker left over from before a suspend BEFORE arming the
         * reopen: openProjectPadPicker TOGGLES, so re-arming over a still-open
         * picker would close it — leaving an unloaded session with no picker
         * and no way back (Back is deliberately inert while awaiting). Reopening
         * fresh also re-lists the projects, which is what a resume wants anyway. */
        S.projectPadPicker = null;
        S.pendingOpenProjectPicker = true;
    }

    /* No boot splash: the SESSION already opened with the dAVEBOx-branded
     * launcher splash (dbxhost splash.hex contract) and the host's
     * "Loading <project>" screen — playing our own on top reads as two
     * products. State loads (S.stateLoading) still show the artwork. */
    S.bootSplashMs = 0;

    /* Which project is this session in? Ask the host, which decided it from
     * Move's own word. ⚠ An identity exists only when the state is `open`;
     * `pending` and `none` leave it EMPTY on purpose, and the load decision
     * below is skipped for both. Nothing here reads a file or waits out a
     * window — a change arrives as an event (applyHostIdentity). */
    {
        const _id = hostIdentity();
        S.currentSetUuid = _id.state === 'open' ? _id.uuid : '';
        /* The NAME is the project's tag; `_id.name` is Move's song FOLDER,
         * kept only for the one path that builds a file path from it. */
        S.currentSetName   = _id.state === 'open' ? projectDisplayName(_id.uuid) : '';
        S.currentSetFolder = _id.state === 'open' ? _id.name : '';
    }
    /* Did Move actually open the project the host resolved? The host's verdict
     * can land seconds after we start (it waits for Move's own load line), so
     * look now and keep looking for a window. And because it holds the
     * project's identity back until then, a real project can also arrive after
     * init — arm the same late-flip heal a resume gets. */
    checkProjectOpened();
    const currentDspNonce = host_module_get_param('instance_id');
    if (currentDspNonce) S.lastDspInstanceId = currentDspNonce;

    /* Load decision. Skipped entirely while awaiting a selection: nothing may
     * load yet, and the checks would all fire wrongly anyway — the DSP holds
     * no set, so state_uuid is empty and the mismatch branch would force the
     * very load we are deferring. The picker re-runs this chain (via
     * loadSelectedCurrentProject) the moment the user chooses, so a version
     * mismatch still asks. */
    if (!S.awaitingProjectSelect) {
        resolveSetLoadDecision();
    }

    /* What the engine ANSWERED, not whether it answered: '0' is a live,
     * stopped engine. */
    S.playing = (p === '1');

    for (let t = 0; t < NUM_TRACKS; t++) {
        const ac = host_module_get_param('t' + t + '_active_clip');
        if (ac !== null && ac !== undefined) S.trackActiveClip[t] = parseInt(ac, 10) | 0;
        const cs = host_module_get_param('t' + t + '_current_step');
        const csVal = (cs !== null && cs !== undefined) ? (parseInt(cs, 10) | 0) : -1;
        S.trackCurrentStep[t] = csVal;
        S.trackCurrentPage[t] = csVal >= 0 ? Math.floor(csVal / 16) : 0;
        const qc = host_module_get_param('t' + t + '_queued_clip');
        S.trackQueuedClip[t] = (qc !== null && qc !== undefined) ? (parseInt(qc, 10) | 0) : -1;
    }

    syncClipsFromDsp();
    syncMuteSoloFromDsp();

    extHeldNotes.clear();

    if (!S.hasInitedOnce) { S.sessionView = true; S.hasInitedOnce = true; S._forceSessionCold = true; }

    /* Restore UI state (active track, clip focus, view) from sidecar.
     * Deferred if pendingSetLoad: DSP hasn't loaded the new set yet, restoreUiSidecar
     * will be called again from the pendingDspSync completion path after the full resync.
     * Skipped outright while awaiting a selection — restoring a project's view
     * state before its data exists shows a session that isn't loaded. The
     * selection's state_load runs the same pendingDspSync completion path,
     * which calls restoreUiSidecar(true) then. */
    if (!S.awaitingProjectSelect) restoreUiSidecar(!S.pendingSetLoad);

    /* PHASE-1: capability gate for DSP-owned input. On patched Schwung the
     * shim delivers pad MIDI to overtake DSP's on_midi on the audio thread,
     * removing the slow-brain JS hop. We detect via shadow_inbound_pad_midi_active
     * (added in legsmechanical/schwung phase-1-inbound). When active, we suppress
     * queueLiveNoteOn/Off in liveSendNote AND push tN_padmap to DSP — which
     * doubles as the DSP-side capability signal (its padmap handler sets
     * inst->dsp_inbound_enabled). The push happens on every computePadNoteMap
     * recompute, so it survives DSP instance recreate (state_load path).
     * routed to the DSP rather than reconstructed in JS. */
    S.dspInboundEnabled = true;

    computePadNoteMap();

    /* Apply cable-2 channel remap for the current active track immediately
     * (tick() change-detect also covers this, but fires one tick later). */
    S.lastRemapTrack = -1;
    applyExtMidiRemap();

    S.ledInitComplete = false;
    invalidateLEDCache();
    S.ledInitQueue    = buildLedInitQueue();
    S.ledInitIndex    = 0;

    installFlagsWrap();
    /*
     * ⭐ COUNT THE ROUND TRIPS. Every slow thing dAVEBOx has hit is the screen
     * asking the engine for a value and waiting (~2.9 ms each, against a ~10.6 ms
     * tick), and every fix so far has been found by reasoning backwards from a
     * symptom — one of them after three wrong theories and a "150-270 reads per
     * frame" figure that was INFERRED and then cited as if counted.
     *
     * ⚠ HERE, and only here. It wraps the host BINDINGS, so it sees davebox's
     * own reads AND the vendored param-pages library's, which land on the same
     * globals. Instrumenting call sites would miss the ones nobody remembers —
     * which is where the surprises are. This is also the file no test imports,
     * the same property that makes it the right home for the wave-peaks io.
     * ⚠ Idempotent inside: `init()` re-runs in the SAME runtime on resume, and a
     * second wrap would double every number silently.
     */
    installReadMeter();
    /* ⭐ Gate values forget themselves whenever anything reaches the engine.
     * Installed HERE, beside the read meter, and for the same reason: both wrap
     * a host binding so no write call site can be forgotten. ⚠ After
     * installReadMeter, so the meter still counts the writes it wraps. */
    installGateMemoInvalidation();
    /* See the import: the registration must land in the instance the widgets
     * read from, so it is done here rather than left to a side effect. */
    setWavPeaksIO(WAV_QJS_IO);
    /* ...and to the binding, for the instance the grid's pump and drawer share
     * — a different one. See pp_ctx.setPpWavPeaksIo. */
    setPpWavPeaksIo(WAV_QJS_IO);
    /* ⚠⚠ THE SEQUENCER-LANE MIRROR, wired at RUNTIME. As a module-scope
     * registration in ui_sound.mjs it was wiped by ui_automation's own
     * `var seqApplier = null` — esbuild puts ui_sound's body first in the
     * shipped bundle, while node runs the dependency first, so it worked in
     * every test and never once on the device. Registered here, where nothing
     * can run afterwards to undo it. */
    automationRegisterSeqApply(soundSeqMirror);
    /* The SNAPMORPH-lane applier, same rule, same reason. */
    automationRegisterMacApply(snapMorphApply);
    S._origClearScreen = clear_screen;
    S._wasSuspended    = false;
};

/* One line every ~2 s at a ~10.6 ms tick. Logged unconditionally rather than
 * only when it looks bad: a silent meter and a broken meter read the same, and
 * a continuous baseline is what makes an INTERMITTENT stall legible — you scroll
 * the log and watch the number rise as you open the screen that hurts.
 * ⚠ console.log DOES reach debug.log ([[schwung-sa-log-map]]). */
const READMETER_LOG_TICKS = 200;
globalThis.tick = function () {
    /* ⚠ The tick boundary is taken FIRST, so a tick that THROWS still has its
     * reads counted — the catch below swallows into a file, and the ticks worth
     * seeing are exactly the ones that failed. */
    readMeterTick();
    if ((S.tickCount | 0) % READMETER_LOG_TICKS === 0) {
        console.log(readMeterLine());
        readMeterReset();
    }
    /* Touch releases whose hold has run out (ui_touch_hold.mjs). */
    try { touchHoldFlush(_onMidiInternal); } catch (e) { captureError('onMidiInternal', e); }
    try { _tickImpl(); } catch (e) { captureError('tick', e); }
};

/* Host's Shift+Back asks us to leave the session; owning it routes the
 * gesture through the same save → EXITING farewell → teardown staging as the
 * menu's Quit. Falsy on error tells the host to fall back to its own exit. */
globalThis.onSessionExitRequest = function () {
    try { return requestSessionExit(); } catch (e) { captureError('onSessionExitRequest', e); return false; }
};

/* The POWER button: exporting this claims it. Move still decides what is a
 * press; when it raises its own shutdown prompt the host closes that prompt and
 * calls this instead, so POWER OFF? is ours and nothing stays pending in Move. */
globalThis.onPowerButton = function (id) {
    try { requestPowerOff(id); } catch (e) { captureError('onPowerButton', e); }
};

/* Move's battery report, the same SysEx as the button: the level shown in
 * Project Settings' header (ui_battery). */
globalThis.onPowerReport = function (flags, value) {
    try { batteryReport(flags, value); } catch (e) { captureError('onPowerReport', e); }
};

/* ------------------------------------------------------------------ */
/* MIDI input                                                           */
/* ------------------------------------------------------------------ */

/* Every message, handled. A knob's touch is dispatched under its number and its
 * release reported last: whatever took either of them, the gesture the touch
 * opened ends with the hand (ui_automation.mjs automationKnobReleased). */
function _onMidiInternal(data) {
    const kind = (data[0] | 0) & 0xF0, n = (data[1] ?? 0) | 0, v = (data[2] ?? 0) | 0;
    if ((kind !== 0x90 && kind !== 0x80) || n > 7) { _onMidiInternalImpl(data); return; }
    const on = kind === 0x90 && v === 127;
    if (on) automationKnobDispatch(n);
    try { _onMidiInternalImpl(data); }
    finally {
        automationKnobDispatch(-1);
        if (!on && (kind === 0x80 || v < 64)) automationKnobReleased(n);
    }
}
globalThis.onMidiMessageInternal = function (data) { try { if (!touchHoldTake(data, _onMidiInternal)) _onMidiInternal(data); } catch (e) { captureError('onMidiInternal', e); } };
/* Letting go of the jog wheel.
 *
 * ⭑ This is where the bank picker COMMITS (Josh, 2026-08-25): you have to be
 * touching the wheel to turn it, so its release is the natural end of the
 * gesture — no modifier needed to say "I mean this one".
 *
 * ⚠ The release also stands the transient bank display down (bankSelectTick =
 * -1), and that must NOT happen on a commit: the bank you just chose would
 * vanish the instant you let go, and a pick of SOUND + CONFIG would lose the
 * window its deferred entry needs. So a commit keeps the window applyBankPick
 * just armed. (Same shape as the Shift-edge clear that bit earlier in the day —
 * a teardown running after the thing it tears down was deliberately set up.)
 *
 * The touch has two note-off encodings and both land here, rather than each
 * site remembering the rule. */
function _jogTouchRelease() {
    S.jogTouched = false;
    /* Letting go COMMITS an open pick, as the click does (Josh, 2026-08-25:
     * both feel natural and serve different purposes — the click chooses while
     * you stay in contact, the release is "I am done, take it").
     *
     * ⚠ Both paths converge on applyBankPick, so this is two GESTURES for one
     * behaviour, not two implementations of it. A click has already closed the
     * picker by the time its release arrives, so this cannot double-apply, and
     * the abandon paths (Shift+jog, Shift+click) close it first for the same
     * reason.
     *
     * ⭑ The window this arms survives the standDownBankDisplay below because
     * the owner declines a teardown from the same input pass — the bug that
     * bit three times is why that rule exists, and it makes this free. */
    if (S.bankPickerSel >= 0) applyBankPick();
    /* ⭑ ...and the same courtesy for an arrival that could NOT arm in this pass.
     * The sound-mode top-edge left turn leaves the screen mid-TURN and lands on
     * a real bank; its window is armed a tick or two before this release, so the
     * same-pass rule above cannot protect it and the teardown below would make
     * the arrival silent. Josh caught exactly that on hardware, 2026-08-26:
     * "scrolling back from the top of the sound+config bank ... does not
     * immediately show the picker overlay like it should." One-shot, cleared
     * whether or not it fires. */
    standDownBankDisplay();
    forceRedraw();
}

function _onMidiInternalImpl(data) {
    S.lastInputTick = nowMs();                 /* the save rule's "quiet" clock */
    const status = data[0] | 0;
    const d1     = (data[1] ?? 0) | 0;
    const d2     = (data[2] ?? 0) | 0;
    /* Co-run: Shift is Move's, so take dAVEBOx's from the hardware first. */
    syncCoRunShift();
    /* Which step buttons are down: the shortcut chord (Shift + Vol touch +
     * Step) must not turn the track volume when the touch nudges the knob. */
    if (((status & 0xF0) === 0x90 || (status & 0xF0) === 0x80) && d1 >= 16 && d1 <= 31) {
        const bit = 1 << (d1 - 16);
        S.stepsDownMask = ((status & 0xF0) === 0x90 && d2 > 0) ? (S.stepsDownMask | bit) : (S.stepsDownMask & ~bit);
    }

    /* Left/Right HELD (with Play, toggles Seq Follow): both edges recorded here,
     * above every modal gate, so a release inside sound mode or the MIDI
     * browser can never leave the flag stuck and turn the next Play into a
     * follow toggle. Nothing is consumed; the arrows go on to their owners. */
    if (status === 0xB0 && d1 === MoveLeft)  S.leftHeld  = d2 === 127;
    if (status === 0xB0 && d1 === MoveRight) S.rightHeld = d2 === 127;
    /* The JOG TOUCH release, the same way: a screen that takes the jog (the
     * MIDI browser, the project picker) swallowed it, the flag stayed set,
     * and once the jog-touch card could draw from it the card stayed up after
     * the screen closed — reading as a locked card view (Josh, 2026-09-30).
     * Not consumed: the owner still gets the message. The normal release
     * below is guarded on the flag, so it cannot run twice. */
    if (d1 === MoveMainTouch && S.jogTouched &&
            ((status & 0xF0) === 0x80 || ((status & 0xF0) === 0x90 && d2 < 64)))
        _jogTouchRelease();
    /* ...and the finger itself, both edges, whoever owns the jog: a touch that
     * began inside a screen (which swallows it) or that a screen teardown
     * forgot is still a finger on the jog when the bank map lets go
     * (bankMapTouchResume). */
    if (d1 === MoveMainTouch && ((status & 0xF0) === 0x80 || (status & 0xF0) === 0x90))
        S.jogTouchPhys = (status & 0xF0) === 0x90 && d2 >= 64;

    /* Pads physically down, both edges above every gate — the bank pad map
     * lets go of each one when it paints. */
    if (d1 >= 68 && d1 <= 99) {
        const _k = status & 0xF0;
        if (_k === 0x90 && d2 > 0) S.padPhysDown.add(d1);
        else if (_k === 0x80 || _k === 0x90) S.padPhysDown.delete(d1);
    }

    /* LOW BATTERY is over everything: it takes every press until a jog click
     * dismisses it, and the click's release with it (ui_battery). */
    if (lowBatteryInput(status, d1, d2)) return;
    /* A Merge or Make unique being built: every input waits (ui_song songJobLock). */
    if (songJobLock(status, d1, d2)) return;
    /* A song dialog shown in any view (ui_song songAnyViewInput): its controls are its. */
    if (songAnyViewInput(status, d1, d2)) return;
    /* RECORD's speaker-feedback question (an Audio track's input take,
     * ui_audio_rec): jog click Yes, Back No, every other button held off —
     * ahead of the jog's own press handling (the bank map takes a press). */
    if (status === 0xB0 && auRecModalCC(d1, d2)) return;

    /* A SHIFT TAP (POINT / PUNCH while a step is held, applyShiftEdge) is Shift
     * pressed and released with nothing else done: a knob or jog turned while
     * it is down is fine control, a button, step or pad pressed is a chord.
     * Touches do not count — a finger on a knob before turning it is neither. */
    if (S.autoShiftTap && S.shiftHeld && !(status === 0xB0 && d1 === MoveShift)) {
        const _k = status & 0xF0;
        if ((_k === 0xB0 && d1 !== MoveMainTouch && d2 > 0) || (_k === 0x90 && d1 > 9 && d1 !== MoveMainTouch && d2 > 0))
            S.autoShiftTap.turned = true;
    }

    /* THE BANK PAD MAP (Josh, 2026-10-02; 2026-10-04: "hold jog instantly peek
     * the pad map"; hold only since 2026-10-13). Where the map can arm, the
     * PRESS paints it at once and is the map's alone; the RELEASE puts it
     * away (bankMapRelease). Both edges live here, above every modal gate:
     * a release swallowed by a screen would strand the hold (the jog-touch
     * lesson above). Elsewhere the press goes on to its owner as before. */
    /* THE MAP FOLLOWS THE VIEW (Josh, 2026-11-19: "when pad map is up, allow
     * it to remain up while switching between session/track modes with the pad
     * map following"). Note/Session with the jog held does exactly what it does
     * without the map — a tap switches, a hold peeks and its release switches
     * back, from a screen it lands on Session — and the map comes back as the
     * new view's, under the same hold. Both edges, so a peek's return follows
     * too. Not in co-run or Move's Settings: leaving those is asynchronous, so
     * the map goes there as any other button ends it. */
    if (status === 0xB0 && d1 === MoveNoteSession && S.bankMapUp &&
            S.moveCoRunTrack < 0 && !S.moveSettingsOpen) {
        const _pressMs = S.jogPressMs;
        bankMapEnd();
        _dispatchBelowJogRouter(data, status, d1, d2);
        bankMapFollowView(_pressMs);
        return;
    }
    if (status === 0xB0 && d1 === MoveMainButton) {
        if (d2 === 127) {
            /* A press while a hold is still recorded: its release was lost.
             * End the stale hold first, then judge this press afresh. */
            if (S.jogPressMs >= 0) bankMapEnd();
            if (bankMapArmable()) { bankMapBegin(); return; }
            if (bankMapScreenNow()) return;
            /* A click the map cannot take (a knob touched: touch + click) goes
             * to its owner. */
            /* A SCREEN owns this click (a menu, the module editor, a door
             * screen): hold the press back. Let go early and the click is
             * delivered on the release, below; held, the tick paints the map
             * over the screen (checkJogHold). */
            if (bankMapDeferrable()) { jogDeferBegin(); return; }
        }
        if (d2 !== 127 && jogDeferTake()) {
            /* The short click: the owner gets the PRESS now, exactly as it
             * would have at the press, and then this release (inert for every
             * jog-click owner — they all act on the press). */
            _dispatchBelowJogRouter(JOG_PRESS_MSG, 0xB0, MoveMainButton, 127);
        } else if (d2 !== 127 && S.jogPressMs >= 0) { bankMapRelease(); return; }
    } else if (S.jogDeferred) {
        /* Something else happened while the press was undecided — a turn, a
         * button, a knob, a pad. Then it was a click, and it comes first:
         * "press, then X" stays "click, then X", as before the deferral.
         * Releases, pressure and the jog's own cap touch decide nothing. */
        const _k = status & 0xF0;
        const _acts = (_k === 0xB0 && (d1 === MoveMainKnob || (d1 >= 71 && d1 <= 79) || d2 === 127)) ||
                      (_k === 0x90 && d2 > 0 && d1 !== MoveMainTouch);
        if (_acts && jogDeferTake())
            _dispatchBelowJogRouter(JOG_PRESS_MSG, 0xB0, MoveMainButton, 127);
    } else if (S.jogPressMs >= 0 && status === 0xB0 && d2 === 127 &&
               d1 !== MoveMainKnob && !(d1 >= 71 && d1 <= 79)) {
        /* Another button while held (Shift, Delete, Back...): the gesture is
         * something else now. The map goes and the button goes on to its
         * owner. A jog turn, a knob or a step leave the map up. */
        bankMapEnd();
    }
    /* The step buttons belong to the TRACK map too (Steps 1-8 = the tracks);
     * Session View's map leaves them to their owner. */
    const _mapStep = d1 >= 16 && d1 <= 31;
    if ((d1 >= 68 && d1 <= 99) || _mapStep) {
        const _k = status & 0xF0;
        const _mapTakes = S.bankMapUp && !(_mapStep && S.bankMapKind === 'session');
        if (_k === 0x80 || (_k === 0x90 && d2 === 0)) {
            if (S.bankMapSwallow.delete(d1)) return;
        } else if (_k === 0xA0) {
            if (_mapTakes || S.bankMapSwallow.has(d1)) return;
        } else if (_k === 0x90) {
            if (_mapTakes) { if (_mapStep) bankMapStepTap(d1); else bankMapPadTap(d1); return; }
            /* A fresh press outside a hold supersedes a pending swallow (its
             * release was lost), or that press's own release would be eaten. */
            S.bankMapSwallow.delete(d1);
        }
    }

    _dispatchBelowJogRouter(data, status, d1, d2);
}
/* A pad a module's chain screen handed back ("inject to Move"): in a dAVEBOx
 * session the pads are dAVEBOx's, so it plays — and records — through the same
 * gates as a press nobody intercepted. */
let _modulePadReplaying = false;
function _replayModulePad(status, d1, d2) {
    _modulePadReplaying = true;
    try { _dispatchBelowJogRouter(new Uint8Array([status, d1, d2]), status, d1, d2); }
    finally { _modulePadReplaying = false; }
}
soundSetChainPadReplay(_replayModulePad);
/* A jog press, for the click delivered late (see the router above). */
const JOG_PRESS_MSG = new Uint8Array([0xB0, MoveMainButton, 127]);
/* Everything below the jog router: the modal gates and every owner. Its own
 * function so a click the router held back can be delivered through the SAME
 * gates, in the same order, as a press that was never held back. */
function _dispatchBelowJogRouter(data, status, d1, d2) {
    /* Co-run: the jog click is kept only so it can be timed for the bank map;
     * every edge that gets this far is Move's. */
    if (status === 0xB0 && d1 === MoveMainButton && S.moveCoRunTrack >= 0) { coRunJogClick(d2); return; }

    /* PROJECT DID NOT OPEN is fully modal: nothing else may act while dAVEBOx
     * holds something Move does not. */
    if (S.projectOpenFailed && projectOpenFailedMidi(data)) return;

    /* NO PROJECT LIST is modal for the same reason: there is no project, no
     * picker and nothing loaded, so every control below it would act on an
     * empty instance. */
    if (S.projectListFailed && projectListFailedMidi(data)) return;

    /* Project-rename keyboard (picker menu -> Rename) is fully modal and
     * reads raw messages — same contract as sound mode's preset-name
     * keyboard below, but the picker can be up when sound mode is not. */
    if (S.projectPadPicker && S.projectPadPicker.renameActive &&
            projectPickerTextEntryMidi(data)) return;
    /* The keyboard naming a template (Save as Template..., Rename): the same
     * contract, from the Project menu or the TEMPLATES screen. */
    if (S.templateNameEntry && templateTextEntryMidi(data)) return;

    /* A module's CHAIN SCREEN that holds the pad block gets the pads FIRST and
     * decides what plays — stock's shim rule. What it hands back comes in
     * through _replayModulePad below, past this gate. */
    if (d1 >= TRACK_PAD_BASE && d1 < TRACK_PAD_BASE + 32 && !_modulePadReplaying) {
        const _k = status & 0xF0;
        if ((_k === 0x90 || _k === 0x80 || _k === 0xA0) && soundChainTakesPad(status, d1, d2)) return;
    }
    /* ...and the step buttons, while it claims them (claims_surface "steps"). */
    if (d1 >= 16 && d1 <= 31) {
        const _k = status & 0xF0;
        if ((_k === 0x90 || _k === 0x80) && soundChainTakesStep(status, d1, d2)) return;
    }

    /* Pad pressure arrives as poly aftertouch (0xA0) with the pad note in d1.
     * isNoiseMessage() classifies all 0xA0/0xD0 as noise, so handle pressure
     * here BEFORE that filter would drop it, then return. */
    if ((status & 0xF0) === 0xA0) {
        if (d1 >= TRACK_PAD_BASE && d1 < TRACK_PAD_BASE + 32 &&
            !S.projectPadPicker) _onPadAftertouch(d1, d2);
        return;
    }
    if (isNoiseMessage(data)) return;

    /* AUDIO's screens (ui_audio_chooser / ui_audio_editor): the sample
     * chooser takes the jog, its click and Back; the AUDIO editor takes the
     * knobs, the jog and Back (its slice editor the pads and Record too).
     * Steps are swallowed so nothing edits the track underneath; Note/Session
     * closes and falls through; transport, Shift and the volume keep doing
     * what they do. */
    /* ...a Shift shortcut leaves the chooser too, and the WAVE screen under it */
    if (audioChooserOpen() && shortcutLeaves(status, d1, d2)) closeAudioChooser();
    if (audioChooserOpen()) {
        const hi = status & 0xF0;
        if (hi === 0x90 || hi === 0x80) {
            /* A knob let go is let go: the touch that opened this (touch +
             * click) is released IN here, and swallowing it left the knob
             * touched — the next jog press was touch + click again. */
            if (d1 >= 0 && d1 <= 7) {
                if ((hi === 0x80 || d2 < 64) && S.knobTouched === d1) S.knobTouched = -1;
                if ((hi === 0x80 || d2 < 64) && S.knobPhysIdx === d1) S.knobPhysIdx = -1;
                return;
            }
            if (d1 >= 16 && d1 <= 31) return;
            if (d1 >= TRACK_PAD_BASE && d1 < TRACK_PAD_BASE + 32) return;
        } else if (status === 0xB0) {
            if (d1 >= 71 && d1 <= 78) return;
            if (d1 === MoveMainKnob && !S.shiftHeld) { const _jd = decodeDelta(d2); if (_jd) audioChooserRotate(_jd); return; }
            if (d1 === MoveMainButton) { if (d2 === 127) audioChooserClick(); return; }
            if (d1 === MoveBack) {
                if (d2 >= 64) { S.backPressTick = nowMs(); S.backHoldFired = false; return; }
                const _held = S.backHoldFired;
                S.backPressTick = -1; S.backHoldFired = false;
                if (!_held) audioChooserBack();
                return;
            }
            if (d1 === MoveNoteSession) closeAudioChooser();
        }
    }
    if (S.auPanel && audioPanelInput(status, d1, d2)) return;

    /* A Loop press that is used for anything (a step, a pad, the jog, Play…)
     * is a modifier, not a tap: on release it never latches the loop view.
     * Touches (knobs 0-9 incl. the jog) are not presses. */
    if (S.loopHeld && !S.sessionView) {
        const _hi = status & 0xF0;
        if ((_hi === 0x90 && d2 > 0 && d1 > 9) || (_hi === 0xB0 && d2 > 0 && d1 !== MoveLoop))
            S.loopUsed = true;
    }

    /* ---- SET MANAGER IS MODAL (Josh, 2026-08-23) ----------------------
     * "It should stand apart from the rest of davebox." While the project
     * picker is up, the surface belongs to IT: only its own controls do
     * anything, everything else is swallowed here rather than reaching the
     * loaded project underneath (the menu opener, transport, knobs, steps,
     * track buttons — all of it). Handled directly instead of allow-listed
     * into the normal dispatch, because the picker's branches sit DEEP in
     * those handlers and gestures like Shift+Delete+jog act on the project
     * before the picker's own branch is reached.
     *   pads 68-99  -> picker tap        jog turn/click -> picker nav
     *   Back (51)   -> normal dispatch (its Back logic starts at the picker:
     *                  peel overlay / close; hold-suspend + Shift+Back keep working)
     *   Shift/Delete/Copy -> held-state only (the tick's
     *                  projectPadPickerModifiers() and the copy/delete arm
     *                  gestures read these flags)
     * The rename keyboard already returned above; sound mode never steers
     * under the picker (soundModeCovered). The DSP side is muted separately:
     * _padDispatchMutedNow() blanks the padmap while the picker is open, so
     * pads stop SOUNDING the underlying instrument too. */
    if (S.projectPadPicker) {
        const hi = status & 0xF0;
        if (hi === 0x90 || hi === 0x80) {
            if (hi === 0x90 && d2 > 0 &&
                d1 >= TRACK_PAD_BASE && d1 < TRACK_PAD_BASE + 32) {
                projectPadPickerTap(d1 - TRACK_PAD_BASE);
            }
            return;                       /* knob/jog touches included */
        }
        if (status === 0xB0) {
            if (d1 === MoveBack) { /* falls through to the normal dispatch */ }
            /* ⭐ Note/Session falls through too (Josh's escape law, 2026-09-02):
             * it must reach the handler to go home. The STARTUP case — nothing
             * loaded behind the picker — is declined there by noOverviewYet(),
             * not swallowed here, so the law has ONE owner. */
            else if (d1 === MoveNoteSession) { /* falls through */ }
            /* ⭐ The EXIT CONFIRM falls through too (2026-09-16, Josh:
             * "permitting davebox exit from project manager (same as inside a
             * session)"). Hold-Back has always raised it from here — the tick's
             * checkBackHold() has no picker guard — but this router swallowed
             * the jog, and the renderer drew the picker over the dialog, so the
             * modal was LIVE AND INVISIBLE and the project manager was the one
             * screen with no way out. Same family as the two escapes above:
             * the wheel and the click reach the dialog, everything else stays
             * swallowed so a blind pad press cannot act under it. */
            else if (d1 === MoveMainKnob) {
                if (S.confirmExit) { /* falls through to the dialog */ }
                else {
                    const _pd = decodeDelta(d2);
                    if (_pd) projectPadPickerRotate(_pd);
                    return;
                }
            }
            else if (d1 === MoveMainButton) {
                if (S.confirmExit) { /* falls through to the dialog */ }
                else {
                    if (d2 === 127) projectPadPickerClick();
                    return;
                }
            }
            else if (d1 === MoveShift)  { S.shiftHeld  = d2 === 127; return; }
            else if (d1 === MoveDelete) { S.deleteHeld = d2 === 127; return; }
            else if (d1 === MoveCopy)   { S.copyHeld   = d2 === 127;
                                          if (!S.copyHeld) S.copySrc = null; return; }
            else return;                  /* every other button: swallowed */
        }
    }

    /* DAVE BOX album: modal like the pickers — jog browses, Back (falls
     * through) closes, everything else is swallowed so a blind pad press
     * cannot edit steps under a slideshow. Shift/Delete keep their state
     * tracked, same as the project picker above. */
    if (S.daveBox) {
        const hi = status & 0xF0;
        if (hi === 0x90 || hi === 0x80) return;
        if (status === 0xB0) {
            if (d1 === MoveBack) { /* falls through to the normal dispatch */ }
            else if (d1 === MoveNoteSession) { /* falls through — the escape law */ }
            else if (d1 === MoveMainKnob) {
                const _dd = decodeDelta(d2);
                if (_dd) daveBoxRotate(_dd);
                return;
            }
            else if (d1 === MoveShift)  { S.shiftHeld  = d2 === 127; return; }
            else if (d1 === MoveDelete) { S.deleteHeld = d2 === 127; return; }
            else return;
        }
    }

    /* THE MIDI BROWSER (ui_midi_import), opened from K8 of the CLIP / DRUM LANE
     * card: a modal. All eight knobs are its, plus the jog (and its touch, which
     * holds the list up), the click and Back; Shift+jog still switches track,
     * which closes it (miTick). Knob TOUCHES are taken here — the screen names
     * the touched setting — and consumed, so a Delete or Mute held with one
     * cannot act on the bank underneath. A drum track's pads place its sounds
     * (the engine still sounds them). Shift, Play and Shift+volume fall through;
     * Note/Session closes it and falls through (the escape law). Everything
     * else — steps, the arrows — is swallowed so nothing edits the track
     * underneath. Closing leaves the card it was opened from. */
    if (miActive()) {
        const hi = status & 0xF0;
        if (hi === 0x90 || hi === 0x80) {
            const on = hi === 0x90 && d2 === 127;
            if (d1 >= 0 && d1 <= 7) {
                /* a touch NAMES the knob; its list waits for a turn (knobTurnedTick) */
                if (on) { S.knobTouched = d1; S.knobTurnedTick[d1] = -1; }
                else if (S.knobTouched === d1) S.knobTouched = -1;
                S.screenDirty = true;
                return;
            }
            if (d1 === MoveMainTouch) { miJogTouch(on); return; }
            /* the step buttons are blocked (lit dim white): a step edit would
             * land on the preview, which is not the clip */
            if (d1 >= 16 && d1 <= 31) return;
            /* a drum track's pads place the file's sounds (the engine still
             * sounds the lanes); a melodic track's play as ever */
            if (d1 >= TRACK_PAD_BASE && d1 < TRACK_PAD_BASE + 32 && S.trackPadMode[S.activeTrack] === PAD_MODE_DRUM) {
                if (hi === 0x90 && d2 > 0) miPadTap(d1 - TRACK_PAD_BASE);
                else miPadRelease(d1 - TRACK_PAD_BASE);
                return;
            }
            /* anything else falls through */
        } else if (status === 0xB0) {
            if (d1 >= 71 && d1 <= 78) { S.knobTurnedTick[d1 - 71] = nowMs(); miOnKnob(d1 - 71, d2); S.screenDirty = true; return; }
            else if (d1 === MoveMainKnob) {
                if (S.shiftHeld) { /* Shift+jog: track switch, falls through */ }
                else { const _jd = decodeDelta(d2); if (_jd) miOnJog(_jd); S.screenDirty = true; return; }
            }
            else if (d1 === MoveMainButton) { if (d2 === 127) miOnClick(S.shiftHeld); S.screenDirty = true; return; }
            else if (d1 === MoveBack) {
                /* the PRESS is the global hold-to-suspend clock; a tap is the
                 * RELEASE (as sound mode's Back) */
                if (d2 >= 64) { S.backPressTick = nowMs(); S.backHoldFired = false; return; }
                const _held = S.backHoldFired;
                S.backPressTick = -1; S.backHoldFired = false;
                if (!_held) miOnBack();
                S.screenDirty = true;
                return;
            }
            else if (d1 === MoveNoteSession) { miClose(); /* falls through */ }
            /* everything else — transport, Loop, Undo, Shift, the volume —
             * keeps doing what it does (the browser claims only what it uses) */
        }
    }


    /* Master volume knob (CC 79) + its capacitive touch (note 8): PLAIN turns
     * are Move's native main output, EVERYWHERE — sound mode included (Josh,
     * 2026-08-24; it used to claim the plain knob for the screen's level).
     * The host still forwards the full detent stream in overtake mode, and
     * processing it competes with sequencer output, so plain events drop
     * here immediately.
     * SHIFT+volume is the ACTIVE TRACK's volume, everywhere — the claim
     * (host_vol_block) rides the Shift key itself (see the MoveShift handler),
     * so Move's master stays quiet under the gesture; the turn passes on to
     * sound mode (track flavour consumes: its screen level IS the active
     * track's volume) or to the track-volume handler in ui_input_cc. The
     * touch note stays dropped — the gesture is turn-driven. */
    if ((status & 0xF0) === 0xB0 && d1 === 79 && !S.shiftHeld) return;
    if (((status & 0xF0) === 0x90 || (status & 0xF0) === 0x80) && d1 === 8) return;

    /* Snapshot picker is a mid-session modal: swallow all input except the jog
     * (CC 3 click + CC 14 rotate, → _onCC_jog), Note/Session (CC 50, closes
     * it) and Back (a tap peels it in _backTap, a hold backs out), so
     * pads/steps/transport/knobs can't edit the underlying clip while the
     * picker is on screen. */
    if (S.snapshotPicker || S.templateManager) {   /* TEMPLATES: the same modal contract */
        const _ccPick = (status & 0xF0) === 0xB0 &&
            (d1 === 3 || d1 === MoveMainKnob || d1 === MoveNoteSession || d1 === MoveBack);
        if (!_ccPick) return;
    }

    /* While session overview is held, swallow everything except CC 50 release and Up/Down scroll. */
    if (S.sessionOverlayHeld) {
        const isRelease = (status === 0xB0 && d1 === MoveNoteSession && d2 === 0);
        const isScroll  = (status === 0xB0 && (d1 === MoveUp || d1 === MoveDown) && d2 === 127);
        if (!isRelease && !isScroll) return;
    }


    /* SOUND MODE owns the knobs (CC 71-78 + their capacitive touch notes 0-7),
     * the jog, and Back — and nothing else. Everything it declines falls
     * through untouched, so pads, step buttons and transport keep sequencing
     * while a synth is being dialled. Both hooks sit ahead of dAVEBOx's own
     * knob/CC handling because that is exactly what they replace.
     *
     * Back is the one shared button: sound mode takes a plain Back as "step
     * out", but Shift+Back is dAVEBOx's save-and-exit and must keep working
     * from anywhere — so it is never offered. (Hold-Back-to-suspend does not
     * reach _handleBack while sound mode is up; Back means step-out there,
     * and Shift+Back is the full exit.) */
    /* The preset-name keyboard is fully modal and reads raw messages, so it
     * comes before everything — including the noise filter's own decisions. */
    /* ...and none of it applies while an overlay ABOVE sound mode owns the OLED
     * (see soundModeCovered): sound mode has stopped drawing, so it must also
     * stop steering. Otherwise the overlay is visible but input-dead — the
     * global menu opened from sound mode drew and did nothing, because sound
     * mode ate the jog. */
    /* ⭑ HOLD A STEP + JOG belongs to the step (spec §2): right reveals the
     * STEP bank's page, left returns. Ahead of sound mode (which would page
     * the editor) and of the bank walk, and it swallows Shift+jog too. */
    if (status === 0xB0 && d1 === MoveMainKnob && S.heldStep >= 0 && heldStepJog(d2)) return;
    /* ⭑ CAPTURE ALWAYS REACHES DAVEBOX (Josh, 2026-09-05: snapshots "can be
     * taken from any track view"): the hold opens the snapshot layer from
     * inside a module editor too, so the CC is never offered to sound mode.
     * Once the layer is open it COVERS sound mode (soundModeCovered), and the
     * steps, Delete and the release are davebox's for the duration. */
    const _isCapture = (status === 0xB0 && d1 === MoveCapture);
    const _soundSteers = soundActive() && !soundModeCovered() && !_isCapture;
    /* ⭑ RESTING on MACROS (sound mode open, unlatched — see soundResting):
     * ONLY the eight knobs and their touches reach sound mode, so the macros
     * work on the overview like any bank's knobs; the jog, Back and the rest
     * stay davebox's (the click latches bank mode, as on every bank). A touch
     * is forwarded but NOT consumed: davebox's own touch bookkeeping below is
     * what arms the knob-touch PEEK of the page. */
    const _restKnob = !_soundSteers && soundOpen() && soundResting() && !soundModeCovered();
    /* ⚠ A knob let go is let go, whoever takes the release: a touch begun AT
     * REST (davebox's) and released after a touch + click opened a sound
     * editor (sound mode's) was consumed above davebox's bookkeeping, leaving
     * S.knobTouched stuck — the page stayed peeked and the jog click could not
     * open the map. */
    if (d1 <= 7 && ((status & 0xF0) === 0x80 || ((status & 0xF0) === 0x90 && d2 < 64)) &&
            S.knobTouched === d1) {
        S.knobTouched = -1; S.screenDirty = true;
    }
    if (_soundSteers && soundOnMidiRaw(data)) return;
    if (_soundSteers && soundOnNote(status, d1, d2)) return;
    /* ...and the modifiers a knob touch is read with (a release always: the page
     * may have gone to rest, or under a dialog, while one was held). */
    if (status === 0xB0 && !_soundSteers && (_restKnob || (d2 < 64 && soundOpen()))) soundTrackModifier(d1, d2);
    if (_restKnob && ((status & 0xF0) === 0x90 || (status & 0xF0) === 0x80) && d1 <= 7) soundOnNote(status, d1, d2);
    if (status === 0xB0 && (_soundSteers || (_restKnob && d1 >= 71 && d1 <= 78)) &&
            !(d1 === MoveBack && S.shiftHeld) && soundOnCC(d1, d2, decodeDelta)) return;

    /* Knob touch (notes 0-7). MoveKnob1-8Touch = notes 0-7.
     * Hardware: d2=127 = touch on; d2 in 0-63 (via 0x90 or 0x80) = touch off.
     * Note 9 (jog touch): shows bank overview while held, locked out in global menu. */
    if (d1 >= 0 && d1 <= 9) {
        if ((status & 0xF0) === 0x90) {
            if (d2 === 127) {
                if (d1 <= 7 && S.activeBank >= 0) {
                    S.knobTouched = d1; S.knobPhysIdx = d1; S.knobTurnedTick[d1] = -1; S.screenDirty = true;
                    /* A bank knob on the seq: list is an automation target:
                     * Delete + touch clears its automation, Mute + touch mutes
                     * it (and marks the Mute a modifier), and the touch opens
                     * the gesture — exactly as a macro's or an editor knob's
                     * (Josh, 2026-09-03: "show the actual destination param as
                     * automated for deleting, muting, the dot"). */
                    if (!S.sessionView) {
                        const _tg = bankAutoTarget(S.activeTrack, S.activeBank, d1, knobAltOn(d1));
                        if (_tg) {
                            const _t = S.activeTrack, _c = effectiveClip(_t);
                            if (S.deleteHeld) {
                                if (automationClearKey(_t, _c, _tg)) showActionPopup('AUTOMATION', 'CLEARED');
                            } else if (S.muteHeld) {
                                S.muteUsedAsModifier = true;
                                const _r = automationToggleActive(_t, _c, _tg);
                                if (_r !== null) showActionPopup('AUTOMATION', _r ? 'ON' : 'OFF');
                            }
                            automationParamTouch(_t, _c, 'seq', _tg.slice(4), true);
                        }
                    }
                    /* The session strip's automation gestures (2026-09-04, re-ruled
                     * 2026-09-05): Delete + touch clears the strip's automation in
                     * the track's clip, and the touch itself opens the gesture.
                     * ⚠ NO Mute + touch automation toggle here — Josh: "mute touch
                     * to mute track is the thing we need to keep", and Shift+Mute
                     * is already SOLO, so the chord has no free meaning in session
                     * view; a strip's lane is switched on/off from the AUTOMATION
                     * bank instead. The ring blink and the fader mark still show
                     * the lane. ONE popup for the clear, however many targets. */
                    /* (Not on Session's MACROS bank: the knob is a global
                     * macro there, not track k's strip — and the macros are
                     * live only, so the touch opens no gesture.) */
                    if (S.sessionView && !S.sessMacros) {
                        const _mode = SESS_KNOB_MODES[S.sessKnobMode];
                        if (_mode) {
                            const _c = effectiveClip(d1);
                            let _cleared = false;
                            for (const tg of sessStripTargets(S, d1, _mode.key)) {
                                if (S.deleteHeld && automationClearKey(d1, _c, tg.target)) _cleared = true;
                                automationParamTouch(d1, _c, tg.slot, tg.fullKey, true);
                            }
                            if (_cleared) showActionPopup('AUTOMATION', 'CLEARED');
                        }
                    }
                    if (S.sessionView && S.muteHeld && !S.sessMacros) {
                        if (S.shiftHeld) setTrackSolo(d1, !S.trackSoloed[d1]);
                        else             setTrackMute(d1, !S.trackMuted[d1]);
                        invalidateLEDCache();
                    }
                    /* Perf view: touch knob k toggles looper for track k */
                    if (S.perfViewLocked) {
                        const _lt = d1;
                        const _newLooper = S.trackLooper[_lt] !== 0 ? 0 : 1;
                        S.trackLooper[_lt] = _newLooper;
                        applyTrackConfig(_lt, 'track_looper', _newLooper);
                        showActionPopup('LOOPER ' + (_newLooper ? 'ON' : 'OFF'), 'TRACK ' + (_lt + 1));
                        setButtonLED(71 + _lt, _newLooper ? trackColor(_lt) : LED_OFF, true);
                    }
                    /* SEQ ARP K5 / TRACK ARP K5 touch: switch pads to vel-slider editor immediately. */
                    if ((S.activeBank === 4 && d1 === 4) || (S.activeBank === 5 && d1 === 4)) forceRedraw();
                }
                if (d1 === MoveMainTouch && !S.globalMenuOpen && !S.shiftHeld) { S.jogTouched = true; forceRedraw(); }
            } else if (d2 < 64) {
                if (d1 <= 7) {
                    if (S.sessionView && !S.sessMacros) {
                        const _mode = SESS_KNOB_MODES[S.sessKnobMode];
                        if (_mode)
                            for (const tg of sessStripTargets(S, d1, _mode.key))
                                automationParamTouch(d1, effectiveClip(d1), tg.slot, tg.fullKey, false);
                    }
                    if (!S.sessionView && S.activeBank >= 0) {
                        const _tg = bankAutoTarget(S.activeTrack, S.activeBank, d1, knobAltOn(d1));
                        if (_tg) automationParamTouch(S.activeTrack, effectiveClip(S.activeTrack), 'seq', _tg.slice(4), false);
                    }
                    if (S.activeBank >= 0 && BANKS[S.activeBank].knobs[d1]) {
                        const relPm = BANKS[S.activeBank].knobs[d1];
                        if (relPm.dspKey === 'nudge') {
                            S.bankParams[S.activeTrack][S.activeBank][d1] = 0;
                            const _isAllLanesNdg = S.trackPadMode[S.activeTrack] === PAD_MODE_DRUM && S.activeBank === 7;
                            const _isDrumNdg = S.trackPadMode[S.activeTrack] === PAD_MODE_DRUM && S.activeBank === 0;
                            if (_isAllLanesNdg)
                                host_module_set_param('t' + S.activeTrack + '_all_lanes_nudge', '0');
                            else if (_isDrumNdg)
                                host_module_set_param('t' + S.activeTrack + '_l' + S.activeDrumLane[S.activeTrack] + '_nudge', '0');
                            else
                                host_module_set_param('t' + S.activeTrack + '_nudge', '0');
                        } else if (relPm.dspKey === 'clock_shift' || relPm.dspKey === 'beat_stretch') {
                            S.clockShiftTouchDelta = 0;
                            S.bankParams[S.activeTrack][S.activeBank][d1] = 0;
                            /* Shft knob doubles as Nudge under Shift held — reset DSP nudge
                             * accumulator on release in case the user finished a Shift+turn. */
                            if (relPm.dspKey === 'clock_shift') {
                                const _isAllLanes = S.trackPadMode[S.activeTrack] === PAD_MODE_DRUM && S.activeBank === 7;
                                const _isDrum     = S.trackPadMode[S.activeTrack] === PAD_MODE_DRUM && S.activeBank === 0;
                                if (_isAllLanes)
                                    host_module_set_param('t' + S.activeTrack + '_all_lanes_nudge', '0');
                                else if (_isDrum)
                                    host_module_set_param('t' + S.activeTrack + '_l' + S.activeDrumLane[S.activeTrack] + '_nudge', '0');
                                else
                                    host_module_set_param('t' + S.activeTrack + '_nudge', '0');
                            }
                        }
                        /* ALL LANES: schedule display reset to '--' after ~500ms on touch release */
                        if (S.trackPadMode[S.activeTrack] === PAD_MODE_DRUM && S.activeBank === 7) {
                            if (d1 === 0) { S.allLanesResResetTick = S.tickCount + 47; S.allLanesResResetTrack = S.activeTrack; }
                            if (d1 === 3) { S.allLanesQntResetTick = S.tickCount + 47; S.allLanesQntResetTrack = S.activeTrack; }
                            if (d1 === 6) { S.allLanesDirResetTick = S.tickCount + 47; S.allLanesDirResetTrack = S.activeTrack; }
                        }
                    }
                    /* SEQ ARP K5 / TRACK ARP K5 release: refresh pads (vel-slider editor → normal pads). */
                    if ((S.activeBank === 4 && d1 === 4) || (S.activeBank === 5 && d1 === 4)) forceRedraw();
                    armCardHold();
                    S.knobTouched = -1;
                    S.knobPhysIdx = -1;
                    S.knobLocked[d1] = false;
                    S.knobAccum[d1]  = 0;
                    S.screenDirty = true;
                }
                if (d1 === MoveMainTouch && S.jogTouched) { _jogTouchRelease(); }
            }
            return;
        }
        if ((status & 0xF0) === 0x80) {
            if (d1 <= 7) {
                if (S.activeBank >= 0 && BANKS[S.activeBank].knobs[d1]) {
                    const relPm = BANKS[S.activeBank].knobs[d1];
                    if (relPm.dspKey === 'nudge') {
                        S.bankParams[S.activeTrack][S.activeBank][d1] = 0;
                        const _isAllLanesNdg = S.trackPadMode[S.activeTrack] === PAD_MODE_DRUM && S.activeBank === 7;
                        const _isDrumNdg = S.trackPadMode[S.activeTrack] === PAD_MODE_DRUM && S.activeBank === 0;
                        if (_isAllLanesNdg)
                            host_module_set_param('t' + S.activeTrack + '_all_lanes_nudge', '0');
                        else if (_isDrumNdg)
                            host_module_set_param('t' + S.activeTrack + '_l' + S.activeDrumLane[S.activeTrack] + '_nudge', '0');
                        else
                            host_module_set_param('t' + S.activeTrack + '_nudge', '0');
                    } else if (relPm.dspKey === 'clock_shift' || relPm.dspKey === 'beat_stretch') {
                        S.clockShiftTouchDelta = 0;
                        S.bankParams[S.activeTrack][S.activeBank][d1] = 0;
                    }
                    /* ALL LANES K4 (Qnt): schedule display reset to '--' after ~500ms */
                    if (S.trackPadMode[S.activeTrack] === PAD_MODE_DRUM && S.activeBank === 7 && d1 === 3) {
                        S.allLanesQntResetTick  = S.tickCount + 47;
                        S.allLanesQntResetTrack = S.activeTrack;
                    }
                }
                if ((S.activeBank === 4 && d1 === 4) || (S.activeBank === 5 && d1 === 4)) forceRedraw();
                armCardHold();
                S.knobTouched = -1;
                S.knobPhysIdx = -1;
                S.knobLocked[d1] = false;
                S.knobAccum[d1]  = 0;
                S.screenDirty = true;
            }
            if (d1 === MoveMainTouch && S.jogTouched) { _jogTouchRelease(); }
            return;
        }
    }

    if (status === 0xB0) { _onCCMsg(d1, d2); return; }

    /* Step buttons: notes 16-31, note-on only */
    if ((status & 0xF0) === 0x90 && d1 >= 16 && d1 <= 31 && d2 > 0) { _onStepButtons(d1, d2); return; }

    /* Pad presses: note-on */
    if ((status & 0xF0) === 0x90 && d2 > 0) { _onPadPress(status, d1, d2); return; }

    /* Pad releases: note-off */
    if ((status & 0xF0) === 0x80 || ((status & 0xF0) === 0x90 && d2 === 0)) { _onPadRelease(status, d1, d2); return; }

};


/* Whether an external note on a Move track goes to the Capture ring.
 *   - Not while a step is held: that note is an EDIT of the step, and taking
 *     it too would leave the Capture button blinking after every step edit.
 *   - Not when a pad is already sounding that pitch: the engine captured that
 *     press itself.
 *   - Not on the armed track: recording owns that input, and the ring would
 *     refuse it anyway.
 * ⚠ No sequencer-echo test here, unlike recording's. Move does not send its
 * notes back (the engine's on_midi comment records the device diagnosis), so
 * that test could only ever drop a note played in unison with the clip. */
function extCaptureWanted(t, pitch) {
    /* A Move track playing through its MIDI FX gets the note through the
     * engine, which captures it itself — like any other route. */
    if (S.trackRoute[t] !== 1 || S.trackFxSlot[t]) return false;
    if (S.heldStep >= 0 && !S.shiftHeld && !S.sessionView) return false;
    if (S.liveActiveNotes.has(pitch)) return false;
    return !(S.recordArmed && t === S.recordArmedTrack);
}
globalThis.onMidiMessageExternal = function (data) { try { _onMidiExternalImpl(data); } catch (e) { captureError('onMidiExternal', e); } };
function _onMidiExternalImpl(data) {
    /* A fullscreen module canvas hears external MIDI as stock's does (onMidi,
     * source 'external'), raw and before any filter here — and the bytes then
     * go on to the track exactly as they would without it. */
    soundCanvasExternalMidi(data);
    const status  = data[0] | 0;
    let   d1      = (data[1] ?? 0) | 0;
    const d2      = (data[2] ?? 0) | 0;
    const msgType = status & 0xF0;
    const msgCh   = (status & 0x0F) + 1;  /* 1-indexed */

    /* Route to S.activeTrack in all views — S.activeTrack always reflects last Track View focus */
    const t = S.activeTrack;

    /* ROUTE_MOVE: Move receives external cable-2 MIDI natively in overtake mode.
     * Never inject — injecting causes an echo cascade (Move echoes cable-2 back
     * as cable-2, we re-inject, infinite loop → crash). */
    const routeIsMove = S.trackRoute[t] === 1;
    /* ...except its NOTES on a Move track playing through its MIDI FX: those
     * the host holds back from Move (EXT_MIDI_REMAP_HOLD_NOTES, applyExtMidiRemap)
     * and the engine plays, through the effect, into Move itself. Its CC,
     * pressure and bend still go to Move natively, as on any Move track — they
     * are what Move echoes, so they must never be injected. */
    const nativeMove = routeIsMove && !S.trackFxSlot[t];

    /* Channel filter. When the cable-2 remap is active for a ROUTE_MOVE track the
     * shim rewrites the channel byte before we see it — messages arrive on
     * trackChannel[t], not their original channel. Filter against the remapped
     * channel so we don't accidentally drop them. */
    if (S.extMidiRemapActive && routeIsMove) {
        if (msgCh !== S.trackChannel[t]) return;
    } else {
        if (S.midiInChannel !== 0 && msgCh !== S.midiInChannel) return;
    }

    /* Audio: chop k is note k inside, but a keyboard's drum pads start at 36,
     * so external note 36 is chop 1 (Josh, 2026-10-28: 128 chops). Notes
     * below it reach nothing. */
    if (isSampledTrack(t) && (msgType === 0x90 || msgType === 0x80)) {
        d1 = d1 - AU_EXT_BASE + AU_NOTE_BASE;
        if (d1 < 0 || d1 > 127) return;
    }

    /* Drum track: route by pitch to lanes; skip melodic step assignment */
    if (S.trackPadMode[t] === PAD_MODE_DRUM) {
        if (msgType === 0x90 && d2 > 0) {
            const vel = effectiveVelocity(d2);
            S.lastPadVelocity = vel;
            if (!nativeMove) liveSendNote(t, 0x90, d1, vel, false, true);
            const isSeqEcho = routeIsMove && S.seqActiveNotes.has(d1);
            /* A Move track sounds the note itself; Capture still takes it. */
            const capOnly = extCaptureWanted(t, d1);
            if (capOnly) queueCaptureNote(t, false, d1, vel);
            /* Queue record events regardless of count-in state (pad precedent,
             * ui_input_pads.mjs): the tick flush is gated on !S.recordCountingIn
             * so entries accumulate during count-in and drain at the
             * count-in->recording transition; the DSP authoritatively filters
             * (ROUTE_MOVE ext without an on_midi slot -- early count-in
             * warm-up -- is dropped; in-window presses land at loop_start). */
            const isRec = !isSeqEcho && S.recordArmed && t === S.recordArmedTrack;
            /* Count-in last-1/8 filter — ext notes never reach the DSP on_midi
             * preroll (Move doesn't echo notes), so gate the capture here. */
            const recCap = isRec && extCountInCapture();
            if (recCap) {
                _drumRecNoteOns.push({ track: t, laneNote: d1, vel: vel, ext: true });
                const recLane = S.drumLaneNote[t].indexOf(d1);
                if (recLane >= 0) {
                    S.pendingDrumLaneResync      = 3;
                    S.pendingDrumLaneResyncTrack = t;
                    S.pendingDrumLaneResyncLane  = recLane;
                }
            }
            extHeldNotes.set(d1, { track: t, recording: recCap, echo: isSeqEcho, cap: capOnly, live: !nativeMove });
        } else if (msgType === 0x80 || (msgType === 0x90 && d2 === 0)) {
            const info = extHeldNotes.get(d1);
            const noteTrack = info ? info.track : t;
            if (info ? info.live : !nativeMove) liveSendNote(noteTrack, 0x80, d1, 0, false, true);
            else if (info && info.cap) queueCaptureNote(noteTrack, true, d1, 0);
            if (info && info.recording && S.recordArmed)
                _drumRecNoteOffs.push({ track: noteTrack, laneNote: d1, ext: true });
            extHeldNotes.delete(d1);
        } else if (msgType === 0xB0 || msgType === 0xD0 || msgType === 0xA0 || msgType === 0xE0) {
            if (!routeIsMove) liveSendNote(t, msgType, d1, d2);
        }
        return;
    }

    if (msgType === 0x90 && d2 > 0) {
        const vel = effectiveVelocity(d2);
        S.lastPlayedNote  = d1;
        S.lastPadVelocity = vel;
        if (!nativeMove) liveSendNote(t, 0x90, d1, vel, false, true);
        /* A Custom chord pad held: the key edits that chord, as a tapped pad
         * does — it sounds, and stays out of Record and Capture. */
        if (customChordKeyEdit(t, d1)) {
            extHeldNotes.set(d1, { track: t, recording: false, echo: false, cap: false, live: !nativeMove });
            return;
        }
        /* ROUTE_MOVE: sequencer inject echoes come back here on cable-2. Skip recording
         * for pitches the sequencer is already S.playing — those are echoes, not keyboard input.
         * Preserve any existing recording-active entry so the keyboard gate isn't overwritten. */
        const isSeqEcho = routeIsMove && S.seqActiveNotes.has(d1);
        /* A Move track sounds the note itself; Capture still takes it. */
        const capOnly = extCaptureWanted(t, d1);
        if (capOnly) queueCaptureNote(t, false, d1, vel);
        /* Count-in last-1/8 filter — ext notes never reach the DSP on_midi
         * preroll (Move doesn't echo notes to MIDI_OUT), so gate the capture
         * here; kept notes flush at the count-in->recording transition (~the one). */
        const isRec = !isSeqEcho && S.recordArmed && t === S.recordArmedTrack;
        const recCap = isRec && extCountInCapture();
        if (recCap) recordNoteOn(d1, vel, t, true);
        const prevInfo = extHeldNotes.get(d1);
        if (!prevInfo || !prevInfo.recording || !isSeqEcho) {
            extHeldNotes.set(d1, { track: t, recording: recCap, echo: isSeqEcho, cap: capOnly, live: !nativeMove });
        }
        if (S.heldStep >= 0 && !S.shiftHeld && !S.sessionView) {
            const ac = effectiveClip(t);
            /* Additive, like a pad: a hold never creates a note, so there is no
             * auto-assigned note to replace any more (spec §2). The note-in is
             * an edit of the held step — promote the press to a hold. */
            stepHoldCheckpoint(t);
            host_module_set_param('t' + t + '_c' + ac + '_step_' + S.heldStep + '_toggle', d1 + ' ' + vel);
            if (S.heldStepBtn >= 0) S.stepBtnPressedTick[S.heldStepBtn] = -1;
            S.stepWasHeld = true;
            const raw = host_module_get_param('t' + t + '_c' + ac + '_step_' + S.heldStep + '_notes');
            S.heldStepNotes = (raw && raw.trim().length > 0)
                ? raw.trim().split(' ').map(Number).filter(function(n) { return n >= 0 && n <= 127; })
                : [];
            S.clipSteps[t][ac][S.heldStep] = S.heldStepNotes.length > 0 ? 1 : 0;
            if (S.heldStepNotes.length > 0) {
                S.clipNonEmpty[t][ac] = true;
            } else if (S.clipNonEmpty[t][ac]) {
                S.clipNonEmpty[t][ac] = clipHasContent(t, ac);
            }
            refreshSeqNotesIfCurrent(t, ac, S.heldStep);
            forceRedraw();
        }
    } else if (msgType === 0x80 || (msgType === 0x90 && d2 === 0)) {
        const info = extHeldNotes.get(d1);
        const noteTrack = info ? info.track : t;
        if (info ? info.live : !nativeMove) liveSendNote(noteTrack, 0x80, d1, 0, false, true);
        else if (info && info.cap) queueCaptureNote(noteTrack, true, d1, 0);
        if (info && info.recording) recordNoteOff(d1, true);
        extHeldNotes.delete(d1);
    } else if (msgType === 0xB0 || msgType === 0xD0 || msgType === 0xA0 || msgType === 0xE0) {
        if (!routeIsMove) liveSendNote(t, msgType, d1, d2);
    }
};
