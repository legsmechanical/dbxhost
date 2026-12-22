/* ui_tick.mjs
 * The tick() payload: _tickImpl (the ~1,300-line per-frame drain/LED/draw loop)
 * plus its tick-only satellite helpers (track-type/Conduct conversion, cable-2
 * MIDI remap, scene-playing cache, metronome click no-op). ui.js's globalThis.tick
 * wrapper stays resident and calls the imported _tickImpl; applyExtMidiRemap is
 * also called directly from ui.js's init() (exported for that).
 * Extracted from ui.js (Phase 6b, the FINAL extraction of the modularity refactor —
 * see docs/superpowers/plans/2026-07-10-refactor-phase6b-map.md).
 */

import { inputPrefsPush } from './ui_prefs.mjs';
import { inputMeterPoll, auInStale, auInTick } from './ui_audio_input.mjs';
import { auRecTick, auRecLedState } from './ui_audio_rec.mjs';
import { miOpen, miOpenGroove, miTick, miAnimating, miActive } from './ui_midi_import.mjs';
import { chordPadsOn } from './ui_custom_chords.mjs';
import { triggerFlashing } from './ui_trigger.mjs';
import {
    MoveShift, MovePlay, MoveLeft, MoveRight, MoveUp, MoveDown, MoveMute, MoveDelete,
    MoveBack
} from '/data/UserData/schwung/shared/constants.mjs';
import {
    Red, VividYellow, Green, DarkGrey2 as DarkGrey, White
} from '/data/UserData/schwung/shared/constants.mjs';
import { setLED, setButtonLED, setButtonLEDAnim } from '/data/UserData/schwung/shared/input_filter.mjs';

import {
    MoveNoteSession, MoveUndo, MoveLoop, MoveCopy, MoveRec, MoveCapture, MoveSample,
    LED_OFF, NUM_TRACKS, NUM_CLIPS, DRUM_LANES, NUM_STEPS, TPS_VALUES,
    PAD_MODE_DRUM, PAD_MODE_MELODIC_SCALE, PAD_MODE_CONDUCT,
    BANK_SOUND, BANK_MACROS, isSoundBank,
    POLL_INTERVAL, STEP_JOG_HINT_MS, BANK_CHORD, BANK_AUDIO, BANK_REMIX, BANK_INPUT, DEFAULT_TRACK_OCTAVE,
    LED_PULSE_4TH, LED_BLINK_8TH,
    } from './ui_constants.mjs';

import { lowBatteryTick } from './ui_battery.mjs';
import { S, standDownBankDisplay, stepRevealAvailable, loopViewActive, endLoopLatch, forgetUndo, forgetProjectJs, conductorTrackIdx } from './ui_state.mjs';
import { nowMs } from './ui_clock.mjs';
import { stripParseWire } from './ui_strip.mjs';
const SESS_GR_TICKS = 8;              /* COMPRESS: one bulk gain-reduction read per this many ticks */
import { tickPrefetch, dget, applyNewProjectSeed, midiFxResyncTick } from './ui_dsp_bridge.mjs';
import { ledClockState, ledClockStep, ledClockSend } from './ui_led_clock.mjs';
/* The LED controller's clock (ui_led_clock.mjs): its memory between ticks. */
const _ledClock = ledClockState();
import { dspGet, prefetchKeys, releaseTrackDigests } from './ui_dsp_get.mjs';
import { daveBoxTick, bannerDaveSync, loadDaveTick } from './ui_daves.mjs';
import { devSnapOpen, devSnapEnter, devSnapTick, DEVSNAP_HOLD_MS } from './ui_devsnap.mjs';
import { automationTick, automationPollWarnings, automationNoteListChangedElsewhere } from './ui_automation.mjs';
import { morphTick } from './ui_snapmorph.mjs';
import { reconcileParallelAll, parallelForgetPushed, parallelSweepTick } from './ui_parallel.mjs';
import { autoBankTick } from './ui_automation_bank.mjs';
import { clipHasContent, stepEntryVelocity, soundBankOnTrack } from './ui_pure.mjs';
import { saveState, showActionPopup, showActionPopupFor, showTrackVolCard, uuidToStatePath, hostIdentity, projectDisplayName,
    commitSnapshot, writeSidecar, noteWriteFailed } from './ui_persistence.mjs';
import { copyWaitTick, bakeWaitTick } from './ui_editops.mjs';
import { showMenuInfo , projectPadPickerModifiers, openProjectPadPicker,
         projectPickerTextEntryTick, requestSetForSlot, prepareSlotFor, slotRefusedUnreadable, reopenPickerRefusingUnreadable,
         checkProjectOpened, lockAfterProjectLost, templateTextEntryTick } from './ui_dialogs.mjs';
import { sceneAllQueued, updateSceneMapLEDs } from './ui_scene.mjs';
import { _padDispatchMutedNow, computePadNoteMap, syncDrumLaneSteps, syncDrumLanesMeta,
    syncDrumClipContent } from './ui_drummodel.mjs';
import { effectiveClip, updateStepLEDs, updateSessionLEDs, updateTrackLEDs, paintProjectPickerSurface, flashAtRate,
    invalidateLEDCache, trackColor, setPaletteEntryRGB, reapplyPalette, forceRedraw,
    updatePerfModeLEDs, altIndicatorActive, clearAllLEDs, installFlagsWrap, removeFlagsWrap,
    buildLedInitQueue, drainLedInit, shiftClaimedByGesture, dictationRecLed } from './ui_leds.mjs';
import { isTextEntryActive } from '/data/UserData/schwung/shared/text_entry.mjs';
import { dictationService } from '/data/UserData/schwung/shared/dictation.mjs';
import { schSlotForTrack, schSlotsForTrack, schSlotMasksAllTracks } from './ui_corun.mjs';
import { pollPendingExport } from './ui_export.mjs';
import { pollPendingMidiExport } from './ui_midi_export.mjs';
import { runTemplateSet } from './ui_template.mjs';
import { drawUI, drawLoadingScreen, sessMixerVisible, sessMixerShown, refreshInstrAbbrev } from './ui_render.mjs';
import { hudTick } from './hud/hud_publish.mjs';
import { pollDSP,
    refreshPerClipBankParams, refreshPerClipBankParamsFor, refreshDrumLaneBankParams, refreshSeqNotesIfCurrent,
    syncClipsFromDsp, syncClipsTargeted, syncMuteSoloFromDsp, restoreUiSidecar,
    liveSendNote, _drainLiveNotes,
    pendingDrumNoteOffs, _drumRecNoteOns, _drumRecNoteOffs } from './ui_dsp_bridge.mjs';
import { disarmRecord, _recordingNoteTrack, flushHeldMoveExtNotes, stepRecExit } from './ui_record.mjs';
import { xposeCancelPreview } from './ui_xpose.mjs';
import { songLoopButtonColor, songRecording, songSqRecLed } from './ui_song.mjs';   /* (cycled: used inside a function body only) */
import { remoteAskTick } from './ui_remote_ask.mjs';   /* (cycled, as above) */
import { checkBackHold, backTapWouldAct, applyShiftEdge, raiseExitConfirm, syncCoRunShift, goToSessionOverview,
    bankMapEnd, checkShiftStep11Hold, checkJogHold, refuseNotesPastEnd } from './ui_input_cc.mjs';
import { engineGetSlotParam, engineSetSlotParam, engineSaveState,
         engineGet, engineSet, engineGetMany, moveBusForChannel, moveBusComp,
         SLOT_LEVEL_KEY, SLOT_LEVEL_STEP, SLOT_LEVEL_MAX, slotIndex, CHAIN_SLOTS, DAVEBOX_HOST_DIR,
         SESS_KNOB_KEYS, SESS_KNOB_DEFAULTS, SESS_KNOB_MODES, sessLevelReal, sessLevelStore, faderStep, faderWire, faderFormatDb, faderGainToTravel, SHIFT_VOL_THROW, trackLevelCardText} from './ui_engine.mjs';
import { soundHasPendingAction, soundActive, soundOpen, soundResting, soundEnter, soundEnterMove, soundExit,
    soundTick, soundDirty, soundTrack, soundRetarget, soundIsGlobal,
    soundEnteredInSession, soundConsumeLedDirty,
    soundConsumeCoRunRequest, soundShowMenu, soundSetBank, midiVal, midiSendValue, soundShiftHeld } from './ui_sound.mjs';
import { enterMoveNativeCoRun, moveSettingsTick } from './ui_corun.mjs';
import { openGlobalMenuAt, menuAddonPoll } from './ui_menu.mjs';
import { cardHoldExpired } from './ui_prefs.mjs';
import { heldIndicatorChanged } from './ui_chord.mjs';
import { printTick } from './ui_print.mjs';
import { resampleTick } from './ui_resample.mjs';
import { auTick, auReadTrack, auForgetTrack, isSampledTrack, isAudioTrack, auRead, rmxMapPoll, rmxOrdersPoll } from './ui_audio.mjs';
import { auConvertStart, auConvertTick, auConvertApply } from './ui_audio_convert.mjs';
import { projectConvertTick } from './ui_project_convert.mjs';
import { songBakeTick } from './ui_song_bake.mjs';
import { songFrameOn } from './ui_song_frame.mjs';
import { auConvertToKit, auKitTick } from './ui_audio_kit.mjs';
import { openAudioChooser, closeAudioChooser, audioChooserTick } from './ui_audio_chooser.mjs';
import { closeAudioEditor, closeAudioPanel, auEditorFollowClip } from './ui_audio_editor.mjs';
import { applyInstrChoice, readConductorClip } from './ui_dsp_bridge.mjs';
import { INSTR_NONE, PAD_MODE_AUDIO, PAD_MODE_SLICER, padSampled } from './ui_constants.mjs';
import { bankListForMode } from './ui_pure.mjs';
import { soundTrackTypeChanged, soundEnterGlobalMacros, soundGlobalMacros } from './ui_sound.mjs';
import { flatUndoCapture, flatUndoArm, leaveUndoArm, flatUndoTick, flatCopySourceFx, convertUndoTaken } from './ui_flatten_undo.mjs';

const BANK_DISPLAY_MS = 1000;
const KNOB_TURN_HIGHLIGHT_MS = 600;               /* highlight after turn without touch */
/* Below = tap (enters the note), at/above = hold (the p-lock gesture). Milliseconds
 * off ui_clock, never ticks — ⚠ the field it is compared against is named
 * `stepBtnPressedTick` but holds `nowMs()` (ui_input_pads.mjs:1406), so this is an
 * ms-vs-ms comparison despite the name.
 *
 * 120 (Josh 2026-09-02) → 250 (Josh 2026-09-13): *"entering notes on steps requires
 * a really quick tap and release. need to make it about twice as long bc it's easy
 * to miss the quick release timing."*
 * ⭑ The precedent is NOTE_SESSION_HOLD_MS (ui_input_cc.mjs), which went 120 → 350 on
 * 2026-09-05 for the same complaint, reasoning *"a deliberate tap is well under
 * 250 ms"* — which is the argument for landing here rather than lower.
 *
 * ⚠ THE TRADE-OFF, so nobody has to rediscover it: raising this delays the HOLD by
 * the same 130 ms, and the hold is the p-lock gesture. What keeps that acceptable is
 * that dialling a lock sets S.stepHoldPromote (ui_automation.mjs), which promotes the
 * press to a hold IMMEDIATELY without waiting the window out — so the slower path is
 * only the one where you hold and touch nothing. */
export const STEP_HOLD_MS = 250;   /* (Song mode's held step reads it too) */
/* How long a select HANDOFF may be in flight before the SELECT-BEFORE-LOAD
 * watchdog is allowed to treat the session as stranded again. ~15s at the 94Hz
 * device tick. The handoff itself measured ~6.5s on hardware (arm -> walk Move
 * to its Set Overview -> replay the pad -> load the set -> resume), so this is
 * roughly double: too short re-opens the race it exists to close, and the only
 * cost of too long is a slower recovery from a handoff that genuinely died. */
const SELECT_HANDOFF_MS = 15000;
/* ⚠ This was 1400 TICKS ("~15 s at 94 Hz"). At the ~340 Hz tick that had become
 * ~4 s — SHORTER than the 6.5 s measured handoff, so the watchdog could fire
 * mid-handoff again: the exact wedge test_select_handoff_watchdog pins. The
 * window is a millisecond deadline now. */
/* ~500ms at 94Hz. How long the session-view level must sit still before the
 * chain state is written. Comfortably longer than the gaps inside one turn
 * (encoder messages come in bursts), short enough that a save always lands well
 * before a user could act on the result. */
const SESSVOL_SAVE_IDLE_MS = 500;
/* Reused across polls — this runs every POLL_INTERVAL ticks and a fresh array
 * each time is garbage the tick doesn't need to make. */
const _sessMaskScratch = new Array(8).fill(0);

function playMetronomeClick() {
    /* DSP handles click audio via render_block; nothing to do here */
}

/* Convert a track between melodic and drum, translating note content so the
 * music follows the track. The DSP handler (tN_convert_to_drum/_to_melodic)
 * does the data move AND flips pad_mode atomically in a single set_param, so
 * there is no coalescing drop. We then resync JS from DSP — syncClipsFromDsp()'s
 * get_param round-trips double as the audio-thread sync barrier. */
function trackHasAnyData(t) {
    for (let c = 0; c < NUM_CLIPS; c++)
        if (S.clipNonEmpty[t][c] || S.drumClipNonEmpty[t][c]) return true;
    return false;
}

/* A conversion may need memory the engine makes off the audio thread (a
 * drum lane as long as a clip longer than 16 bars, a clip as long as its
 * lanes, the drum clips and lanes a track becoming a drum track takes):
 * asked for ahead (tN_convert_prep) and waited for, so the conversion itself
 * — and everything this UI does with it — happens whole. A conversion that
 * moves notes between melodic and drum and holds many runs a clip a block in
 * the engine (tN_convert_ready 2) and is waited for too, so the screen reads
 * it back done. One wait per track (S.convWait), each with its own timeout;
 * a wait given up (timed out, refused, playing, or its request gone) gives
 * back what it asked for (tN_convert_cancel). The type changes only stopped:
 * playing, it is refused, and said. true: convert now; false: still waiting
 * (asked again next tick); null: refused, said on a card, the track left as
 * it is. */
const CONVERT_WAIT_MS = 8000;
function convertSpread(t, kind) {
    const m = S.trackPadMode[t];
    if (kind === 'drum') return m !== PAD_MODE_DRUM && !padSampled(m);
    if (kind === 'melodic' || kind === 'conduct') return m === PAD_MODE_DRUM;
    return false;
}
function convertGiveUp(t) {
    if (S.convWait) delete S.convWait[t];
    host_module_set_param('t' + t + '_convert_cancel', '1');
}
function convertReady(t, kind) {
    if (!S.convWait) S.convWait = {};
    let w = S.convWait[t];
    if (!w || w.kind !== kind) {
        host_module_set_param('t' + t + '_convert_prep', kind);   /* (another kind's: given back) */
        w = S.convWait[t] = { kind, ms: nowMs(), sent: false };
    }
    if (S.playing && !w.sent) {      /* Play pressed while it waited */
        convertGiveUp(t);
        showActionPopupFor(2500, 'CAN NOT CONVERT', 'STOP PLAYBACK');
        return null;
    }
    let v = host_module_get_param('t' + t + '_convert_ready');
    let r = parseInt(v, 10);
    if (v === null || v === undefined || v === '' || isNaN(r)) { delete S.convWait[t]; return true; }
    if (r === 1 && !w.sent && convertSpread(t, kind)) {
        /* sent here, so the wait covers it; the convert key the caller sends
         * after is the same type again: nothing more */
        host_module_set_param('t' + t + '_convert_to_' + kind, '1');
        w.sent = true;
        v = host_module_get_param('t' + t + '_convert_ready');
        r = parseInt(v, 10);
    }
    if (r === 1 || isNaN(r)) { delete S.convWait[t]; return true; }
    if (r === 2) return false;       /* converting: it finishes on its own */
    if (r === -2) {
        convertGiveUp(t);
        showActionPopupFor(2500, 'CAN NOT CONVERT', 'STOP PLAYBACK');
        return null;
    }
    if (r < 0 || nowMs() - w.ms > CONVERT_WAIT_MS) {
        convertGiveUp(t);
        showActionPopupFor(2500, 'CAN NOT CONVERT', 'NOT ENOUGH MEMORY');
        return null;
    }
    return false;
}
/* A wait whose request is gone (replaced by another, or dropped): given up. */
function convertWaitsTidy() {
    if (!S.convWait) return;
    for (const k of Object.keys(S.convWait)) {
        const t = +k;
        const pc = S.pendingTrackConvert;
        if ((pc && pc.t === t) || S.pendingConductConvert === t) continue;
        if (S.convWait[k].sent) {
            /* running in the engine: once done, the screen takes it as the
             * request would have */
            const kind = S.convWait[k].kind;
            if (parseInt(host_module_get_param('t' + t + '_convert_ready'), 10) === 2) continue;
            delete S.convWait[k];
            if (kind === 'conduct') convertTrackToConduct(t);
            else convertTrackType(t, kind === 'drum');
            continue;
        }
        convertGiveUp(t);
    }
}

function convertTrackType(t, toDrum) {
    /* A conversion re-types the very clip a step-record session is writing —
     * end the session first, exactly as a track SWITCH does (review finding:
     * the conduct path left stepRecActive true on a track the eligibility
     * gate forbids, and pad writes kept landing). */
    stepRecExit();
    /* Leaving Audio or a Slicer: the engine clears the steps and lets the
     * samples go (the same convert key), as ONE undo step ("u", Josh,
     * 2026-11-02: leaving is undoable) — the instrument picked after rides it
     * (leaveUndoArm); the UI forgets them. */
    const leaving = padSampled(S.trackPadMode[t]);
    const undo = leaving ? flatUndoCapture(t) : null;
    if (leaving) { audioScreensClose(t); auForgetTrack(t); }
    host_module_set_param('t' + t + (toDrum ? '_convert_to_drum' : '_convert_to_melodic'), leaving ? 'u' : '1');
    if (undo && convertUndoTaken(t)) leaveUndoArm(undo, toDrum ? PAD_MODE_DRUM : PAD_MODE_MELODIC_SCALE);
    S.trackPadMode[t] = toDrum ? PAD_MODE_DRUM : PAD_MODE_MELODIC_SCALE;
    /* Resync inline (this runs in tick(), so get_param works): the first get
     * in syncClipsFromDsp flushes the queued convert, then reads post-convert
     * state — it also runs the drum-side syncs when the result is a drum track.
     * Empty tracks skip the heavy all-track resync but still need a get_param
     * barrier so the convert set_param drains before computePadNoteMap pushes
     * tN_padmap (without the barrier, same-buffer coalescing drops the convert). */
    if (trackHasAnyData(t)) syncClipsFromDsp();
    else host_module_get_param('t' + t + '_pad_mode');
    /* A drum track has no pad modes, so no PADMODE bank either. */
    if (S.trackActiveBank[t] === BANK_CHORD) S.trackActiveBank[t] = 0;
    if (t === S.activeTrack && S.activeBank === BANK_CHORD) S.activeBank = 0;
    /* ...and only an Audio track has the AUDIO bank */
    if (S.trackActiveBank[t] === BANK_AUDIO || S.trackActiveBank[t] === BANK_REMIX || S.trackActiveBank[t] === BANK_INPUT) S.trackActiveBank[t] = 0;
    if (t === S.activeTrack && (S.activeBank === BANK_AUDIO || S.activeBank === BANK_REMIX || S.activeBank === BANK_INPUT)) S.activeBank = 0;
    if (toDrum) {
        if (t === S.activeTrack && (S.activeBank === 2 || S.activeBank === 4)) S.activeBank = 0;
    } else {
        if (t === S.activeTrack && S.activeBank === 7) S.activeBank = 0;
        /* DSP zeroed active_drum_lane/drum_perform_mode inside the convert
         * handler; only JS-side mirror state needs clearing here. */
        S.drumVelZoneArmed[t] = false;
        S.drumLastVelZone[t]  = 0;
    }
    computePadNoteMap();   /* get_param-free — rebuild pad LEDs immediately */
    invalidateLEDCache();
    forceRedraw();
}

/* The Audio screens close when their track stops being Audio. */
function audioScreensClose(t) {
    if (S.auPanel && S.auPanel.t === t) closeAudioPanel();
    if (S.auChooser && S.auChooser.t === t) closeAudioChooser();
}

/* -> AUDIO (Instmt/Dest "Audio"). The engine clears the notes (Q2, confirmed
 * before this) and makes every clip a fresh Audio clip; the track keeps (or
 * takes) its own Schwung slot with no instrument, its FX kept — an Audio track
 * on a Move track takes a Schwung slot (v1 default, Josh 2026-10-27). `takes`:
 * the clips' recordings (ui_audio_convert), loaded one per tick; `bypassFx`
 * (Flatten Post) bypasses the insert FX the recordings already hold. A track
 * whose instrument is not its own slot (a Move instrument, a follower) gets
 * that source's insert FX and levels on its slot (flatCopySourceFx). */
function convertTrackToAudio(t, takes, bypassFx, mode = PAD_MODE_AUDIO) {
    stepRecExit();
    /* one Undo brings it back: the engine keeps the clips and the type ("u"),
     * this the instrument, route and FX (ui_flatten_undo) */
    const undo = flatUndoCapture(t);
    if (padSampled(S.trackPadMode[t])) { audioScreensClose(t); auForgetTrack(t); }   /* Audio <-> Slicer */
    host_module_set_param('t' + t + (mode === PAD_MODE_SLICER ? '_convert_to_slicer' : '_convert_to_audio'), 'u');
    if (convertUndoTaken(t)) flatUndoArm(undo, mode);
    applyInstrChoice(t, INSTR_NONE);
    if (flatCopySourceFx(undo, bypassFx)) bypassFx = false;    /* copied bypassed already */
    S.trackPadMode[t] = mode;
    if (S.conductorTrack === t) S.conductorTrack = -1;
    /* the barrier: the convert lands before the reads and the padmap */
    if (trackHasAnyData(t)) syncClipsFromDsp();
    else host_module_get_param('t' + t + '_pad_mode');
    auReadTrack(t);
    if (takes) auConvertApply(t, takes, bypassFx);
    soundTrackTypeChanged(t);               /* an open menu loses MIDI FX, Mode, Transpose */
    /* a bank the Audio / Slicer walk does not have goes back to CLIP */
    if (bankListForMode(mode, t).indexOf(S.trackActiveBank[t]) < 0) S.trackActiveBank[t] = 0;
    if (t === S.activeTrack && bankListForMode(mode, t).indexOf(S.activeBank) < 0) S.activeBank = 0;
    computePadNoteMap();
    invalidateLEDCache();
    forceRedraw();
}

/* Route a track to Conductor. The DSP enforces one-Conductor: if another track
 * already holds the role, the convert handler returns without changing anything.
 * We optimistically flip the local mode, then verify the role next tick via
 * pendingConductReadback to detect (and revert) a refusal. */
function convertTrackToConduct(t) {
    stepRecExit();   /* same rule as convertTrackType — see its note */
    const leaving = padSampled(S.trackPadMode[t]);
    const undo = leaving ? flatUndoCapture(t) : null;
    if (leaving) { audioScreensClose(t); auForgetTrack(t); }
    const prevMode = S.trackPadMode[t];
    host_module_set_param('t' + t + '_convert_to_conduct', leaving ? 'u' : '1');
    if (undo && convertUndoTaken(t)) leaveUndoArm(undo, PAD_MODE_CONDUCT);
    S.trackPadMode[t] = PAD_MODE_CONDUCT;
    /* A Conductor transposes from the key's root at MIDI 60 (DSP
     * conductor_set_offset_from_note). It starts on the melodic default octave
     * (+1), which puts that no-shift root in the MIDDLE of the grid (in a
     * seven-note scale: the bottom row's last pad, the second row's fifth, the
     * third row's second; the bottom-left pad is an octave down), so the pads
     * reach down as well as up (Josh, 2026-09-26: "Middle of the grid"). ⚠ Octave 0 — the 09-24
     * value — was meant to put no-shift on the bottom-left pad, but the pads'
     * own root sits two octaves under 60, so every bottom-row pad dropped the
     * other tracks by two octaves. Measured, not reasoned: tests pin the pad. */
    const prevOctave = S.trackOctave[t];
    S.trackOctave[t] = DEFAULT_TRACK_OCTAVE;
    S.pendingConductReadback = { t: t, prevMode: prevMode, prevOctave: prevOctave };
    if (S.trackActiveBank[t] === BANK_CHORD || S.trackActiveBank[t] === BANK_AUDIO || S.trackActiveBank[t] === BANK_REMIX || S.trackActiveBank[t] === BANK_INPUT) S.trackActiveBank[t] = 0;
    if (t === S.activeTrack && (S.activeBank === BANK_CHORD || S.activeBank === BANK_AUDIO || S.activeBank === BANK_REMIX || S.activeBank === BANK_INPUT)) S.activeBank = 0;
    /* Mirror convertTrackType's drain barrier: the convert set_param must drain
     * before computePadNoteMap pushes tN_padmap, or same-buffer tN_* coalescing
     * drops the convert (DSP never sets the role → false refusal). The first
     * get_param in syncClipsFromDsp flushes the queued convert; empty tracks use
     * a bare get_param barrier. The refusal readback runs in tick() (get_param
     * valid there). */
    if (trackHasAnyData(t)) syncClipsFromDsp();
    else host_module_get_param('t' + t + '_pad_mode');
    computePadNoteMap();
    invalidateLEDCache();
    forceRedraw();
}

/* HAS THE `save` SENT LAST TICK REACHED THE FILE? A set_param does not wait for
 * the engine, which writes and fsyncs the project on its own thread: the tick
 * after is too soon, and a copy made then can be of the save BEFORE — an edit
 * made just before Save state was missing from it. A read is answered in order
 * after the save, so an answer means the save is over, and this one says
 * whether it was refused. null = not answered yet; after SAVE_LAND_MS, false. */
const SAVE_LAND_MS = 5000;
function saveLanded(p) {
    const r = host_module_get_param('save_refused');
    if (r === null || r === undefined) {
        if (p.askedAt === undefined) p.askedAt = nowMs();
        return nowMs() - p.askedAt > SAVE_LAND_MS ? false : null;
    }
    return String(r) !== '1';
}

/* Rewrite the cable-2 channel remap table for the active track.
 * When the active track is ROUTE_MOVE, incoming external MIDI is remapped to the
 * track's channel so Move's firmware routes it to the correct track instrument.
 * Called from tick() on any change to activeTrack/route/channel/midiInChannel,
 * and directly from init() on first load / resume after full exit. */
/* A load cut short by the song's memory turns saving off until the next load
 * (the file keeps the whole clip; a save would write the cut one over it).
 * Said once, when the loading screen has gone, long enough to read. */
const LOAD_SHORT_MS = 5000;
function loadShortNoticeTick() {
    if (S.loadShortNotice === null || S.loadShortNotice === undefined) return;
    if (S.loadDave !== null && S.loadDave !== undefined) return;
    if (S.stateLoading || S.pendingSetLoad || S.switchLoading || S.pendingProjectSwitch) return;
    const t = S.loadShortNotice;
    S.loadShortNotice = null;
    showActionPopupFor(LOAD_SHORT_MS, t >= 0 ? 'TRACK ' + (t + 1) + ' CUT SHORT' : 'PROJECT CUT SHORT',
                       'MEMORY FULL', 'SAVING OFF');
}

export function applyExtMidiRemap() {
    const t = S.activeTrack;
    const isMove = S.trackRoute[t] === 1;
    if (!isMove) {
        host_ext_midi_remap_clear();
        for (var _i = 0; _i < 16; _i++) {
            host_ext_midi_remap_set(_i, 254);  /* EXT_MIDI_REMAP_BLOCK */
        }
        host_ext_midi_remap_enable(1);
        S.extMidiRemapActive = false;
        return;
    }
    const outCh = S.trackChannel[t] - 1;  /* 0-indexed */
    /* A Move track playing through its MIDI FX: the same remap, but its NOTES
     * are held back from Move (EXT_MIDI_REMAP_HOLD_NOTES) — the engine plays
     * them through the effect. The hold is found from the REMAPPED channel, so
     * the track's own channel gets an entry too. */
    const hold = S.trackFxSlot[t] ? 0x80 : 0;
    host_ext_midi_remap_clear();
    if (S.midiInChannel === 0) {
        for (var _i = 0; _i < 16; _i++) {
            if (_i !== outCh || hold) host_ext_midi_remap_set(_i, outCh | hold);
        }
    } else {
        const inCh = S.midiInChannel - 1;  /* 0-indexed */
        if (inCh !== outCh || hold) host_ext_midi_remap_set(inCh, outCh | hold);
    }
    host_ext_midi_remap_enable(1);
    S.extMidiRemapActive = true;
}

function sceneAllPlaying(sceneIdx) {
    let hasAny = false;
    if (S.playing) {
        for (let t = 0; t < NUM_TRACKS; t++) {
            if (!S.trackClipPlaying[t]) continue;
            if (S.trackActiveClip[t] !== sceneIdx) return false;
            hasAny = true;
        }
    } else {
        for (let t = 0; t < NUM_TRACKS; t++) {
            if (!S.trackWillRelaunch[t] && S.trackQueuedClip[t] < 0) continue;
            if (effectiveClip(t) !== sceneIdx) return false;
            hasAny = true;
        }
    }
    return hasAny;
}

function sceneAnyPlaying(sceneIdx) {
    for (let t = 0; t < NUM_TRACKS; t++) {
        if (S.trackClipPlaying[t] && S.trackActiveClip[t] === sceneIdx) return true;
    }
    return false;
}

var _lastSessionView = false;

/* ------------------------------------------------------------------ */
/* _tickImpl drain-order constraints (phase 6b.5)                       */
/* ------------------------------------------------------------------ */
/* _tickImpl is a ~44-block flat sequence of independently-triggered
 * drains (each gated on its own S.pending* flag/countdown), but a handful
 * of pairs are load-bearing on RELATIVE ORDER within the function body —
 * reordering these blocks breaks behavior even though each block looks
 * self-contained. This banner is the "make the drain order explicit"
 * deliverable for phase 6b (map §3): NO dynamic drainPending registry —
 * every writer lives in a module and every drain here is statically
 * ordered, so the order belongs in comments, not indirection. Each
 * constraint below is anchored to its block by a searchable string.
 *
 * - CHORD TWO-TICK PHASE ORDER: the `S.pendingChordPhase2` check (anchor:
 *   "if (S.pendingChordPhase2 !== null)") MUST run BEFORE the
 *   `S.pendingChordToStep` check (anchor: "if (S.pendingChordToStep !==
 *   null && S.activeBank !== 6)") in the same tick. Phase-1 (_toggle) arms
 *   pendingChordPhase2 for the NEXT tick; _set_notes is a DSP no-op on an
 *   empty step, so _toggle must land a tick before _set_notes. Inverting
 *   this pair breaks chord entry.
 *
 * - DEFAULT-DRAIN BEFORE dspSync COUNTDOWN: the pendingDefaultSetParams
 *   drain (anchor: "else if (S.pendingDefaultSetParams.length > 0 &&
 *   !S.pendingSetLoad && S.pendingDspSync === 0") MUST run BEFORE the
 *   pendingDspSync countdown (anchor: "if (S.pendingDspSync > 0) {").
 *   On the tick pendingDspSync hits 1, the default-drain's `=== 0` guard
 *   correctly skips; the FOLLOWING tick's countdown-to-0 fires
 *   restoreUiSidecar(true), which *pushes* new defaults. Swapping the
 *   order would drain a half-populated queue.
 *
 * - pendingSetLoad GATES BOTH pendingDefaultSetParams (`!S.pendingSetLoad`
 *   guard), and pendingSetLoad's own
 *   drain (anchor: "if (S.pendingSetLoad) {")
 *   arms `S.pendingDspSync = 5`. Load is checked/drained first in program
 *   order; defaults wait on `pendingDspSync === 0` by construction.
 *
 * - pollDSP() BEFORE THE LED/SCENE/DRAW BLOCK: the POLL_INTERVAL-gated
 *   pollDSP() call (anchor: "if ((S.tickCount % POLL_INTERVAL) === 0) {
 *   pollDSP();") writes S.playing/trackCurrentStep/trackClipPlaying/merge
 *   state/drum playhead — all read by the scene-cache refresh and the LED
 *   painters that follow later in the same tick. Must stay drain-before-draw.
 *
 * - SUSPEND-SAVE FIRES LAST: the pendingSuspendSave drain (anchor:
 *   "if (S.pendingSuspendSave)") is placed deliberately near the end of the function so
 *   no subsequent set_param in the same tick can overwrite the save (see
 *   the block's own inline comment). Its else-if siblings
 *   (pendingExitAfterSave/pendingHideAfterSave/pendingSnapshotCopy/
 *   pendingProjectLostLock) each run a tick AFTER the save set_param reached
 *   DSP — do not hoist any of this earlier in the function.
 *   ⚠ pendingProjectLostLock is the one whose lateness is load-bearing for
 *   DATA rather than teardown: it sets awaiting_select, which is what makes
 *   seq8_save_state refuse, so running it in the same tick as the save would
 *   drop the very write it is waiting for (Josh's ruling ②, 2026-09-20).
 *
 * - isSuspended: EARLY COMPUTE, LATE CONSUME. `const isSuspended` (anchor:
 *   "const isSuspended = S._origClearScreen && (clear_screen !==
 *   S._origClearScreen);") is computed near the top of the function and
 *   consumed exactly once, at the final draw gate (anchor: "if
 *   (S.screenDirty && !isSuspended) { S.screenDirty = false; drawUI(); }").
 *   This is the one fn-local (not S-field) cross-block coupling in
 *   _tickImpl — it is why the suspend-detect block and the draw-gate block
 *   are not independently carve-safe.
 *
 * - 2-TICK COUNTDOWNS: pendingDrumResync (anchor: "if (S.pendingDrumResync
 *   > 0) {") and pendingStepsReread (anchor: "if (S.pendingStepsReread >
 *   0) {") both arm to 2, decrement once per tick, and act at 0 — the DSP
 *   move they're waiting on must settle a full tick before the JS mirror
 *   re-reads it. pendingScheduledDisarm (anchor: "if
 *   (S.pendingScheduledDisarm) {") is its own 2-tick pair: lock length on
 *   tick 1, disarm on tick 2.
 *
 * - STANDING WARNING: do NOT silently restore a "stepOpTick" /
 *   collision-aware deferred-drain block. An earlier revision of this file
 *   had one (removed in Phase 6, long before this extraction) — its ordering
 *   hazard was real but the block itself is gone from current behavior.
 *   (The write-only S.stepOpTick field + its two ui_input_pads.mjs writers
 *   that lingered after the Phase-6 removal were deleted in the post-refactor
 *   cleanup, 2026-07-11.) If a future change reintroduces a similar deferred
 *   step-op drain, treat its ordering against the blocks above as a fresh
 *   design question, not a copy-paste restore.
 */
/* dAVEBOx IS the session, so quitting hands the device back to stock.
 *
 * ⚠⚠ Historical note worth keeping, because the shape recurs: this used to test
 * for a marker FILE under /data, written by the launcher on take-over and removed
 * on hand-back. A file survives an unclean exit, and the documented recovery path
 * -- "a reboot always returns to stock" -- is exactly the path that skips the
 * launcher's cleanup, so a leftover marker convinced davebox it owned a session
 * it did not. Quit then killed MoveOriginal and the watchdog respawned it: every
 * Quit became a surprise device restart until somebody deleted the file by hand.
 * Never answer a liveness question with a file that only a clean exit removes. */

/* Session exit on the module's terms: the same staged flow as the menu's
 * Quit (save → farewell frame + LED clear → teardown cmd). Called by the
 * host's Shift+Back handler via globalThis.onSessionExitRequest, so the
 * gesture exit shows the same farewell as Quit instead of tearing the stack
 * down around a live screen. Returns true = exit owned and in flight. */
export function requestSessionExit() {
    if (S.exitFarewell !== 0 || S.pendingExitAfterSave) return true;  /* already leaving */
    /* Confirm first (Josh, 2026-09-05); the modal's Yes runs exitSessionNow().
     * Still "taken": the host must not tear the stack down under the dialog. */
    raiseExitConfirm('quit');
    return true;
}

/* The POWER button (the host calls globalThis.onPowerButton once the module
 * exports it — when Move raises its own shutdown prompt, which the host then
 * closes, so the id is always 0x2A). Tap and hold both ASK (Josh, 2026-10-23: a hold must
 * not skip the confirm); the modal's Yes runs powerOffNow(). Ignored while the
 * session is already leaving. */
export function requestPowerOff(id) {
    /* Logged so a report shows when the question came from the button (a
     * tester saw it every few minutes untouched on 1.1.0). */
    console.log('POWER OFF? from the power button, press 0x' + (id | 0).toString(16));
    if (S.exitFarewell !== 0 || S.pendingExitAfterSave) return;
    raiseExitConfirm('poweroff');
}

/* A note played DURING the count-in lands on the one, and its length is how
 * long you held it — expressed in the DSP's ticks.
 *
 * ⚠⚠ BOTH ARGUMENTS ARE MILLISECONDS, and that is the whole point of this
 * function existing. The count-in is one bar = 384 DSP ticks, so the ratio of
 * "how long you held" to "how long the bar took" IS the gate. Inline, the two
 * sites read `S.transportStartMs - pr.countInStart` and `released - pressed`
 * off fields that had drifted onto DIFFERENT UNITS — milliseconds minus a TICK
 * COUNT — which made the ratio ~0.0002, so every preroll note came out at the
 * minimum gate of 1 whatever you played (found 2026-09-10). A named function
 * with one unit in its contract is harder to feed the wrong thing. */
export function prerollGateTicks(countInDurMs, pressedDurMs, maxTicks) {
    const dspPerMs = countInDurMs > 0 ? 384 / countInDurMs : 4;
    return Math.max(1, Math.min(maxTicks, Math.round(pressedDurMs * dspPerMs)));
}

let _tickGapLogMs = -1e9;
export function _tickImpl() {
    lowBatteryTick();   /* first: a later stage throwing must not keep it down */
    /* Dictation's own upkeep, keyboard or not: a take cancelled by the
     * keyboard closing still has a sampler to put back once it stops, a jack
     * message to deliver, and a cap. No host call when nothing is owed. */
    try { dictationService(); } catch (e) { console.log('[dictation] service: ' + e); }
    menuAddonPoll(Date.now());
    /* ⭑⭑ STUCK-MODIFIER RECONCILE — heal a Shift release that never arrived.
     *
     * ⚠ FIRST, and UNCONDITIONAL. The first cut sat beside updateTrackLEDs(),
     * which is inside the `else` of `if (S.sessionView)` — so a Shift stuck in
     * SESSION view would never have healed, and any earlier stage throwing would
     * skip it silently, because tick() swallows errors. A stuck modifier is
     * exactly the state that must not depend on which view you are in or on the
     * rest of the tick surviving. Caught by test_shift_stuck_reconcile.
     *
     * The shim publishes hardware MIDI to us through a 64-slot ring that
     * DROPS SILENTLY when full, and we drain it only between JS callbacks.
     * A dropped PRESS is self-healing; a dropped RELEASE latches forever.
     * Josh, 2026-08-25: after Shift+volume in track view the Shift+bottom-row
     * track LEDs kept animating "as if they're still in track switch mode" —
     * because as far as we knew, Shift WAS still down. The volume gesture is
     * the worst case for the ring: a CC 79 detent stream plus capacitive
     * touch, with per-detent work on our side.
     *
     * ⭑ The shim tracks Shift from the HARDWARE BUFFER, independently of that
     * ring, and already publishes it in shared memory — so there is an
     * authoritative answer available for free, no round-trip.
     *
     * ⚠ ONE DIRECTION ONLY. We heal stuck-HELD (we think down, hardware says
     * up) because that is the state that never recovers by itself. We do NOT
     * assert Shift from the other direction: a dropped press heals the moment
     * the user presses again, and synthesising a modifier nobody is holding is
     * a worse failure than the one being fixed.
     *
     * Routed through applyShiftEdge() rather than clearing the flag here, so
     * the heal drops the volume claim, flushes the pending level and re-pushes
     * the pad map exactly as a real release would. */
    /* In co-run, Shift is followed from the hardware in BOTH directions. */
    syncCoRunShift();
    /* Sound mode's copy counts as held too: it can outlive the global (a modal
     * picker or a resume clears the global directly), and applyShiftEdge lifts
     * both. */
    /* (A healed release is not a Shift TAP: the armed tap is dropped first.) */
    if ((S.shiftHeld || soundShiftHeld()) && !shadow_get_shift_held()) {
        console.log('stuck Shift healed — release was dropped by the input ring');
        S.autoShiftTap = null; applyShiftEdge(false);
    }

    /* Exit farewell: the EXITING frame and the LED clear were queued when Quit
     * drained; freeze everything else so no later stage can repaint over them
     * (drainLedInit completing would otherwise re-light the surface during the
     * teardown seconds). A few frozen ticks guarantee at least one SPI frame
     * flushes both before the stack dies — the panel then retains this frame
     * across the whole hand-back to stock. */
    if (S.exitFarewell !== 0) {
        if (S.screenDirty) { S.screenDirty = false; drawUI(); }
        if (S.exitFarewell > 0 && --S.exitFarewell === 0) {
            S.exitFarewell = -1;
            host_system_cmd(S.exitKind === 'poweroff'
                ? 'sh /data/UserData/daveboxSA/scripts/power-off.sh'
                : 'sh /data/UserData/daveboxSA/scripts/exit-to-stock.sh');
        }
        return;
    }

    S.tickCount++;
    {   /* THE CLOCK: one reading per tick; every UI duration is ms off it. */
        const _prevMs = S.clockMs;
        S.clockMs = nowMs();
        /* The Screen view: learn whether a browser watches (one host call a
         * second when nobody does); while one does, drawUI records and publishes.
         * Here, before any stage can return early. */
        hudTick(S.clockMs);
        const _dtMs = _prevMs > 0 ? Math.max(0, S.clockMs - _prevMs) : 0;
        if (S.bootSplashMs > 0) S.bootSplashMs = Math.max(0, S.bootSplashMs - _dtMs);
        /* PROBE (2026-09-25, Josh: the blinking automation steps "seem to hang
         * for a brief moment every now and again"): a gap between ticks long
         * enough to see is the whole UI pausing, not the blink — name it in
         * debug.log with what was on screen, at most once a second. Remove
         * once the cause is known. */
        if (_dtMs > 120 && S.clockMs - _tickGapLogMs > 1000) {
            _tickGapLogMs = S.clockMs;
            console.log('[tick] gap ' + Math.round(_dtMs) + ' ms bank=' + S.activeBank +
                        ' lane=' + (S.autoCycle ? 1 : 0) + ' playing=' + (S.playing ? 1 : 0));
        }
    }
    tickPrefetch();                              /* the tick's one read — see ui_dsp_bridge */
    /* The bank header's [instrument]: one shadow read a second, or at once after
     * a track switch / instrument change (S.instrAbbrevAt = 0). Never per frame. */
    if (S.clockMs >= S.instrAbbrevAt) refreshInstrAbbrev();
    loadDaveTick();
    loadShortNoticeTick();
    checkBackHold();   /* self-managed Back: fire suspend once a held Back crosses the long-press threshold */
    checkShiftStep11Hold(); /* Shift+Step 11: likewise — LIVE ARP's settings */
    checkJogHold();    /* a jog press held over a screen becomes the bank map */
    if (cardHoldExpired()) forceRedraw();   /* a knob's held page has run out */
    /* Note/Session left a co-run: once the host has handed the screen back,
     * land on Session View, its destination everywhere else. */
    if (S.pendingSessionAfterCoRun && S.moveCoRunTrack < 0 && !S.moveSettingsOpen) {
        S.pendingSessionAfterCoRun = false;
        goToSessionOverview();
    }

    /* Ableton .ablbundle export runs here (tick context) so get_param('bpm')
     * resolves — it returns null on the on_midi path where the menu action
     * fires. host_system_cmd blocks for the python packager; transport is
     * stopped (guarded in exportSession) so the brief tick stall is benign. */
    pollPendingExport();
    /* Export to MIDI (a TRACK CONFIG row): the same tick-context render. */
    pollPendingMidiExport();

    /* Deferred padmap recompute for leaving-DRUM (see applyTrackConfig
     * else branch). Fire ONLY when the pendingDefaultSetParams queue is
     * empty — otherwise the tN_padmap push would land in the same tick
     * as a queue-drained tN_* push for the same track, and the empirically-
     * observed same-track set_param interference drops the padmap push.
     * (See the val=1 case: it works because syncDrum* get_params between
     * the pad_mode and padmap pushes flush the buffer.) */
    /* Track-type conversion runs here (tick context) so the get_param
     * round-trips inside convertTrackType -> syncClipsFromDsp work — they
     * return null on the on_midi path where the triggers fire. */
    flatUndoTick();
    if (S.pendingTrackConvert) {
        const _pc = S.pendingTrackConvert;
        const _go = convertReady(_pc.t, _pc.toAudio ? 'audio' : _pc.toSlicer ? 'slicer' : _pc.toDrum ? 'drum' : 'melodic');
        if (_go !== false) S.pendingTrackConvert = null;
        if (!_go) { /* waiting, or refused (said) */ }
        else if (_pc.toAudio) convertTrackToAudio(_pc.t, _pc.takes, _pc.bypassFx);
        else if (_pc.toSlicer) convertTrackToAudio(_pc.t, null, false, PAD_MODE_SLICER);
        else convertTrackType(_pc.t, _pc.toDrum);
    }

    if (S.pendingConductConvert !== null) {
        const _cct = S.pendingConductConvert;
        const _go = convertReady(_cct, 'conduct');
        if (_go !== false) S.pendingConductConvert = null;
        if (_go) convertTrackToConduct(_cct);
    }
    convertWaitsTidy();
    copyWaitTick();          /* a copy / cut / clear asked ahead (ui_editops) */
    bakeWaitTick();          /* a bake waiting for its answer (ui_editops) */

    /* Verify the Conductor role landed (or detect a one-Conductor refusal).
     * Runs in tick() so get_param is valid. */
    if (S.pendingConductReadback !== null) {
        const _rb  = S.pendingConductReadback;
        S.pendingConductReadback = null;
        const _raw = host_module_get_param('conductor_track');
        const _ct  = parseInt(_raw, 10);
        const _val = isNaN(_ct) ? -1 : _ct;
        if (_val === _rb.t) {
            /* SUCCESS — the role landed on the requested track. */
            S.conductorTrack = _val;
        } else if (_val >= 0) {
            /* Refused — a different track already holds the role. Revert. */
            S.conductorTrack = _val;
            S.trackPadMode[_rb.t] = _rb.prevMode;
            if (typeof _rb.prevOctave === 'number') S.trackOctave[_rb.t] = _rb.prevOctave;
            computePadNoteMap();
            invalidateLEDCache();
            forceRedraw();
            /* Action popups are invisible while the global menu is open (drawUI
             * early-returns into drawGlobalMenu). Use the menu-visible info
             * dialog instead. */
            showMenuInfo('Conductor exists', 'on T' + (_val + 1) + '.', 'Route it back first.');
            S.screenDirty = true;
        } else {
            /* Unexpected — DSP reports no conductor right after convert.
             * Revert the optimistic mode but do NOT show the misleading
             * "exists" popup. */
            S.conductorTrack = _val;
            S.trackPadMode[_rb.t] = _rb.prevMode;
            if (typeof _rb.prevOctave === 'number') S.trackOctave[_rb.t] = _rb.prevOctave;
            computePadNoteMap();
            invalidateLEDCache();
            forceRedraw();
        }
    }

    /* A slot or PADMODE bank edit is saved once the knobs let go — never while
     * the transport plays (a file write mid-bar), and only once per edit. */
    if (S.chordDirty && S.knobTouched < 0 && !S.playing) { S.chordDirty = false; writeSidecar(); }
    /* A trigger button's press flash runs for ~0.5 s after the click. */
    if (triggerFlashing()) S.screenDirty = true;
    /* A Chord-layout modifier or setting that could not push from its own
     * handler (ui_chord_pads.mjs). */
    if (S.chordPadmapNow) { S.chordPadmapNow = false; S.pendingPadNoteMapRecompute = true; }
    if (S.pendingPadNoteMapRecompute && S.pendingDefaultSetParams.length === 0
            && S.clearDrainHold === 0) {
        S.pendingPadNoteMapRecompute = false;
        computePadNoteMap();
    }

    /* PHASE-1: edge-detect modal pad-dispatch mute changes that aren't
     * caught by explicit hooks (dialogs, ARP-step-edit, knob-touch state).
     * Cheap check — boolean compare. Tick is ~10.6 ms, more than fast
     * enough for non-button-CC modal transitions (dialog open / knob touch). */
    /* REMIX's Order list: read while the bank shows (only when the Chop or
     * the arrangement changed — the poll keys on them) */
    if (!S.sessionView && S.activeBank === BANK_REMIX && isSampledTrack(S.activeTrack)) {
        const _wasOrd = S.rmxOrders;
        rmxOrdersPoll(S.activeTrack);
        if (S.rmxOrders !== _wasOrd) S.screenDirty = true;
    }
    /* REMIX's bar picture: read while one of its knobs is in hand */
    if (!S.sessionView && S.activeBank === BANK_REMIX && S.knobTouched >= 0 && isSampledTrack(S.activeTrack)) {
        const _wasMap = S.rmxMap;
        rmxMapPoll(S.activeTrack);
        if (S.rmxMap !== _wasMap) S.screenDirty = true;
    } else {
        S.rmxMapDirty = true;
        if (S.rmxCard) { S.rmxCard = false; S.screenDirty = true; }   /* the release takes the card down */
    }
    if (S.dspInboundEnabled) {
        const _muted = _padDispatchMutedNow();
        if (_muted !== S.lastPushedMuted) computePadNoteMap();
        /* Self-heal: every 5 ticks (~50ms), read back DSP's pad_dispatch_muted
         * via get_param and re-push the padmap if it diverged from JS truth.
         * Necessary because tN_padmap pushes can be dropped when set_param
         * loses to shadow_send_midi_to_dsp in the same audio buffer (see
         * feedback_set_param_coalescing). Without this, an un-mute push lost
         * to MIDI contention leaves DSP stuck with pad_dispatch_muted=1 and
         * all pads silent until the user happens to gesture a modifier
         * (which retriggers computePadNoteMap). Worst-case stuck pad
         * duration is now ~50ms instead of indefinite. */
        if ((S.tickCount % POLL_INTERVAL) === 0) {
            const _dspM = dget('pad_dispatch_muted');
            if (_dspM !== null && _dspM !== undefined) {
                const _dspMi = parseInt(_dspM, 10);
                const _jsM = _muted ? 1 : 0;
                if (_dspMi !== _jsM) computePadNoteMap();
            }
            /* The Chord layout re-bakes the map on every chord (the strum row
             * follows it), so pad 0 alone proves nothing there: compare the
             * whole map's checksum instead — the same one read, not two. */
            const _chordSig = chordPadsOn(S.activeTrack);
            if (_chordSig) {
                const _sig = dget('padmap_sig');
                if (_sig !== null && _sig !== undefined && _sig !== '' &&
                        parseInt(_sig, 10) !== S.lastPadmapSig) computePadNoteMap();
            }
            const _dspMap0 = _chordSig ? null : dget('pad_note_map_0');
            if (_dspMap0 !== null && _dspMap0 !== undefined) {
                const _dspMap0i = parseInt(_dspMap0, 10);
                const _jsMap0 = _muted && S.sessionView ? 0xFF
                    : Math.max(0, Math.min(127, (S.padNoteMap[0] | 0) +
                        (S.trackPadMode[S.activeTrack] === PAD_MODE_DRUM ? 0 : (S.trackOctave[S.activeTrack] | 0) * 12)));
                const _expect = S.padNoteMap[0] === 0xFF ? 255 : _jsMap0;
                if (_dspMap0i !== _expect) computePadNoteMap();
            }
        }
    }

    /* Drain live-note events queued by onMidiMessage handlers since the last
     * tick. One set_param per track per tick — survives same-buffer
     * coalescing of multiple pad presses in one audio buffer. */
    _drainLiveNotes();

    /* A PRINT in flight (ui_print): its progress and its finish. */
    printTick();
    resampleTick();
    auRecTick();         /* an Audio track's input take (ui_audio_rec) */
    /* the device's input settings, to the engine once it is up */
    if (!S.inputPushed && S.ledInitComplete && !S.stateLoading) { inputPrefsPush(); S.inputPushed = true; }
    /* the INPUT bank's meter, while it is up */
    if (!S.sessionView && S.activeBank === BANK_INPUT && S.trackPadMode[S.activeTrack] === PAD_MODE_AUDIO)
        inputMeterPoll(S.activeTrack, S.clockMs);
    /* the active Audio track's Length / Overdub, read here and never in a handler */
    if (S.trackPadMode[S.activeTrack] === PAD_MODE_AUDIO && S.ledInitComplete && !S.stateLoading && (S.tickCount % 8) === 0)
        auInTick(S.activeTrack);

    /* Reapply cable-2 channel remap if anything affecting it changed. */
    {
        const _rt = S.activeTrack;
        const _rr = S.trackRoute[_rt];
        const _rc = S.trackChannel[_rt];
        const _rm = S.midiInChannel;
        const _rf = S.trackFxSlot[_rt] | 0;
        if (_rt !== S.lastRemapTrack || _rr !== S.lastRemapRoute ||
                _rc !== S.lastRemapChannel || _rm !== S.lastRemapMidiIn || _rf !== S.lastRemapFxSlot) {
            /* TARP latch is per-track musical intent — preserved across track/
             * route/channel/MIDI-in changes. Only Stop transport and Delete+Play
             * clear it deliberately. */
            /* BEFORE repointing the remap: release any ext notes still held on
             * a Move-routed track. Once the table is rewritten their physical
             * note-off can no longer reach Move on the old channel — stranded
             * firmware voice (finding 1; see flushHeldMoveExtNotes). */
            flushHeldMoveExtNotes();
            applyExtMidiRemap();
            S.lastRemapTrack = _rt; S.lastRemapRoute = _rr;
            S.lastRemapChannel = _rc; S.lastRemapMidiIn = _rm; S.lastRemapFxSlot = _rf;
        }
    }

    /* Reset TARP latch when the USER enters session view — not when a project
     * load opens in it (the latch is saved with the project). */
    const _svFromLoad = S.sessionViewFromLoad;
    S.sessionViewFromLoad = false;
    if (S.sessionView && !_lastSessionView && !_svFromLoad) {
        const _t = S.activeTrack;
        if (S.bankParams[_t][5][7] | 0) {
            S.bankParams[_t][5][7] = 0;
            host_module_set_param('t' + _t + '_tarp_latch', '0');
        }
    }
    /* Session-view edge re-pushes the padmap so DSP on_midi gates pad
     * dispatch (session pads launch clips, not notes). */
    if (S.sessionView !== _lastSessionView) {
        computePadNoteMap();
    }
    _lastSessionView = S.sessionView;

    /* Suspend detection: host swaps clear_screen to a no-op while we're parked.
     * Save state on the transition edge; let tick run normally (display is no-oped by host). */
    const isSuspended = S._origClearScreen && (clear_screen !== S._origClearScreen);
    if (isSuspended && !S._wasSuspended) {
        /* saveState() writes the sidecar synchronously and sets
         * pendingSuspendSave — drained at end of this tick (block below).
         * Keeps schema unified with the explicit save paths. */
        saveState();
        removeFlagsWrap();
        host_ext_midi_remap_enable(0);
    }
    if (!isSuspended && S._wasSuspended) {
        installFlagsWrap();
        applyExtMidiRemap();
        /* Clear any held-modifier state that may have got stuck on suspend
         * (key-up events fire after overtake exits, so onMidiMessage never sees them). */
        S.shiftHeld = false; S.deleteHeld = false; S.muteHeld = false;
        S.leftHeld  = false; S.rightHeld  = false;
        S.copyHeld  = false; S.loopHeld  = false; S.loopJogActive = false; endLoopLatch();
        S.captureHeld = false;
        S.heldStep  = -1;    S.heldStepBtn = -1; S.heldStepNotes = []; S.stepReveal = false;
        S.stepWasEmpty = false; S.stepWasHeld = false;
        /* ...and the bank pad map: the jog's release (and any pad's) fired
         * while parked, so a map up at suspend would mute the pads for good. */
        bankMapEnd(); S.padPhysDown.clear(); S.bankMapSwallow.clear();
        /* Sysex suppression needs no re-assert here: the host reset its
         * applied-claims snapshot on suspend, so the first reconcile after
         * resume re-derives the full declared set. */
        /* Check if the active set changed while we were parked.
         *
         * ⚠⚠ SELECT-BEFORE-LOAD OUTRANKS THIS. While the session is awaiting a
         * pick the DSP holds no set, so `_dspUuid` is ALWAYS empty and the
         * mismatch below is true for ANY open identity the host happens to be
         * holding — typically the project the LAST session was in, which
         * `active_set.txt` still names. This edge would then load it, with no
         * pick, while the picker is on screen asking the user to choose.
         *
         * That is the last unguarded "loads without a pick" path in the module
         * (its two siblings went on 2026-09-20: the boot capability probe and
         * _pppFailOpen's silent load). It is also the only route still standing
         * to a report Josh made on hardware 2026-09-16 — a relaunch auto-opening
         * the previous project behind the picker, which offered Resume for a
         * project he had only SELECTED. The gesture he used to get here (Back
         * out of the picker to suspend) no longer exists, so this is not
         * reachable by a user gesture today; a HOST-initiated park (co-run, Move
         * taking over) still reaches it. Guarded rather than argued about. */
        const _id = hostIdentity();
        const _dspUuid = (host_module_get_param('state_uuid') || '');
        /* ⚠⚠ AWAITING IS NOT THE SAME AS "NOBODY ASKED". An in-place project
         * switch PARKS this module and resumes it, and the DSP that comes back
         * is fresh — so `awaitingProjectSelect` is SET at exactly the moment we
         * must load the project the user just picked. Gating on the flag alone
         * blocked that load: Move switched correctly, the host published `open`,
         * and the module sat awaiting until the watchdog re-armed the picker.
         * Josh, on hardware: *"loaded project 12 and it hung ... and fell back
         * to picker"*. Shipped in `261dbb899` and caught within the hour.
         *
         * The discriminator is the REQUEST, not the flag. `S.requestedSet` is
         * written at the pick and survives the park (the module is suspended,
         * not restarted), so "we asked for exactly this uuid" is knowable. A
         * verdict about anything else, or with no request outstanding, is still
         * refused — which is the case the guard was added for. */
        const _asked = S.requestedSet && _id.uuid &&
                       S.requestedSet.uuid === _id.uuid;
        if ((!S.awaitingProjectSelect || _asked) &&
                _id.state === 'open' && _id.uuid && _dspUuid !== _id.uuid) {
            S.currentSetUuid = _id.uuid;
            S.currentSetName = projectDisplayName(_id.uuid);
            S.currentSetFolder = _id.name;
            S.pendingSetLoad = true;
        }
        /* Self-heal window: the host's set reload can land seconds AFTER we
         * resume (Move writes Settings.json lazily, so the host's detection
         * lags the actual load — observed racing the resume on hardware,
         * 2026-08-06). Keep re-checking active_set.txt for a while so a late
         * flip still triggers the reload instead of silently keeping the
         * previous project's data. */
        /* No window to arm: the permanent check below covers a resume the
         * same way it covers a boot. */
        S.ledInitComplete = false;
        invalidateLEDCache();
        S.ledInitQueue = buildLedInitQueue();
        S.ledInitIndex = 0;
        forceRedraw();
    }
    S._wasSuspended = isSuspended;

    /* ⭑⭑ THE TWO HEAL WINDOWS ARE GONE (2026-09-16).
     *
     * There used to be two: one re-reading the boot record for ~13 s after a
     * resume, and one polling the "did it open" verdict for ~34 s after
     * init/resume. Both existed because the answer used to arrive LATE and by
     * inference — so the code had to keep looking, and had to guess how long to
     * keep looking for. Everything outside those windows was simply missed.
     *
     * The host now decides identity from Move's own word and publishes a state
     * that includes `pending`, so waiting is a state rather than a gap in
     * coverage. What is left is one cheap read of an in-memory param every 16
     * ticks, forever — no window to expire, no flip to miss, and a change that
     * lands minutes in is handled exactly like one that lands at boot.
     *
     * ⚠ `checkProjectOpened` also adopts a LATE `open` (its first branch), so
     * the resume-flip case the first window existed for is covered here too. */
    if (!isSuspended && (S.tickCount & 15) === 0) checkProjectOpened();

    /* Age the select-handoff window. Observed handoff on hardware: ~6.5 s from
     * arm to resume (walk Move into its overview, replay the pad, load the set,
     * wake us). The timeout is generously above that — expiring early would
     * re-introduce the very race it exists to prevent — and its only job is to
     * make sure a handoff that never lands cannot disable the watchdog forever. */
    if (S.selectHandoffUntil > 0 && S.clockMs >= S.selectHandoffUntil) S.selectHandoffUntil = 0;

    /* PROJECTS pad picker: modifier releases cancel its two-step flows, and
     * a live rename keyboard gets its tick (pad-typing timers + redraw). */
    if (S.projectPadPicker) {
        projectPadPickerModifiers();
        projectPickerTextEntryTick();
    }
    templateTextEntryTick();          /* the keyboard naming a template */

    /* Fresh-session boot: open the picker once loading + LED init settle. */
    if (S.pendingOpenProjectPicker && !S.projectOpenFailed && !S.stateLoading && S.ledInitComplete &&
            !S.pendingSetLoad && S.pendingDspSync === 0) {
        S.pendingOpenProjectPicker = false;
        openProjectPadPicker();
    }

    /* SELECT-BEFORE-LOAD watchdog. "Awaiting, but no picker on screen" is a
     * DEAD END by construction: the LOADING screen is pinned, the transport is
     * locked, Back is inert, and there is no project to fall back to — the
     * device reads as hung and only a restart recovers it. So it is treated as
     * a state to repair rather than one to trust we never reach.
     *
     * Three known ways in, all real: backing out of the host set-select gate
     * (resumes with the picker closed and no set change, so no reload is
     * armed); an exception inside openProjectPadPicker, which _pppGuard
     * swallows after the arm was already consumed; and a resume that lands
     * with the arm spent. Rather than patch each, re-arm whenever the
     * condition holds and nothing else is in flight — the arm is idempotent
     * and the open re-lists projects, so a spurious re-arm costs nothing.
     * _pppFailOpen still backstops the case where the picker cannot open at
     * all, so this cannot spin forever. */
    /* ⚠ `S.selectHandoffUntil` is the load-bearing one, added 2026-08-11 after
     * this watchdog was caught FIRING DURING A HANDOFF and wedging the session
     * (device trace: actuator armed at T, this line at T+73ms). davebox declares
     * `suspend_keeps_js`, so its tick keeps running while it is parked for the
     * handoff — and mid-handoff every condition below is transiently true: the
     * picker was closed on the way out, and the DSP still says "awaiting"
     * because the chosen project has not loaded yet. The watchdog then armed a
     * picker reopen that landed AFTER the resume, so the session came back to
     * "Tap a pad to load a project" on top of the project it had just loaded,
     * with input gated by awaitingProjectSelect. Every control dead.
     *
     * The lesson is the general one: this is a repair for a DEAD END, so it
     * must not run while the thing that would end it is still in flight. */
    if (S.awaitingProjectSelect && !S.projectPadPicker &&
            !S.projectOpenFailed &&      /* its own screen owns the dead end */
            !S.projectListFailed &&      /* ...and so does NO PROJECT LIST: re-arming
                                         * the open here would fault, fail closed and
                                         * re-arm again, once a tick, forever */
            S.selectHandoffUntil === 0 &&
            !S.pendingOpenProjectPicker && !S.pendingSetLoad &&
            S.pendingProjectSwitch === null &&
            !S.confirmStateWipe &&
            S.pendingDspSync === 0 && S.ledInitComplete) {
        console.log('SELECT-BEFORE-LOAD: awaiting with no picker — re-arming');
        S.pendingOpenProjectPicker = true;
    }

    /* Metro note-off */
    if (S.metroNoteOffTick >= 0 && S.tickCount >= S.metroNoteOffTick) {
        S.metroNoteOffTick = -1;
        move_midi_inject_to_move([0x09, 0x80, 108, 0]);
    }

    /* Drain deferred drum tap note-offs */
    for (let _t = 0; _t < NUM_TRACKS; _t++) {
        if (pendingDrumNoteOffs[_t].length === 0) continue;
        const offs = pendingDrumNoteOffs[_t].splice(0);
        for (const pitch of offs) liveSendNote(_t, 0x80, pitch, 0);
    }

    /* Phase 1 / Bundle 2C-Rpt1: pendingRepeatLane queue removed. Lane swap
     * while holding a rate pad is now fired immediately on press from the
     * lane-pad branch in _onPadPress (different set_param key from the
     * other lane-pad pushes — no coalescing). */


    /* Set change detected in init(): send UUID so DSP constructs path and loads.
     * Suppressed while the inherit picker is open — state_load fires only
     * after the user picks a source (or "Start blank"). */
    if (S.pendingSetLoad) {
        S.pendingSetLoad = false;
        S.stateLoading = true;
        disarmRecord();
        S.heldStep = -1; S.heldStepBtn = -1; S.heldStepNotes = []; S.stepWasEmpty = false; S.stepWasHeld = false; S.stepReveal = false;
        S.seqActiveNotes.clear(); S.seqLastStep = -1; S.seqLastClip = -1;
        S.pendingDspSync = 5;
        forgetUndo();                 /* the units were the last project's; the DSP drops its own in state_load */
        forgetProjectJs();            /* per-project UI state saved nowhere: a fresh project's, not the last one's */
        host_module_set_param('state_load', S.currentSetUuid || '');
        /* NOTE: awaitingProjectSelect is deliberately NOT cleared here. Sending
         * the load is not evidence the load happened — see the pendingDspSync
         * completion path below, which clears it against the DSP's own
         * readback once the resync (and restoreUiSidecar) has landed. */
    }

    /* Drain first-run default set_params one per tick, after state is fully settled.
     * clearDrainHold defers the drain past the on_midi-context buffer where
     * a clearClip caller fired synchronous set_params (see clearClip comment). */
    if (S.clearDrainHold > 0) S.clearDrainHold--;
    else if (S.pendingDefaultSetParams.length > 0 && !S.pendingSetLoad && S.pendingDspSync === 0) {
        const _dp = S.pendingDefaultSetParams.shift();
        host_module_set_param(_dp.key, _dp.val);
        /* Device-originated clip edit (copy/cut/clear/row): the DSP will bump
         * rui_rev on the next audio buffer. Arm a short window so pollDSP treats
         * that bump as OURS — adopt the rev + cheap automation-only re-read of
         * S.localEditTouched — instead of the FULL syncClipsFromDsp() self-resync
         * (~1,540 get_params ≈ 4.3s). 12 ticks (~128ms) covers buffer-apply
         * latency + one POLL_INTERVAL. See ui_state.mjs localRevSuppressUntil. */
        if (_dp._local) S.localRevSuppressUntil = S.tickCount + 12;
    }

    /* One slot's render-pool pin per PARALLEL_SWEEP_TICKS, round-robin — a
     * module that arrived by a road the picker does not own (a snapshot
     * recall) is corrected within a sweep. One read per step. */
    if (!S.stateLoading) parallelSweepTick(S.tickCount);

    /* Poll every 100 ticks (~0.5s): detect DSP hot-reload via instance nonce. */
    if ((S.tickCount % 100) === 0) {
        const newInstanceId = dget('instance_id');   /* rides the poll's prefetch */
        if (newInstanceId && S.lastDspInstanceId !== '' && newInstanceId !== S.lastDspInstanceId) {
            pollDSP();
            for (let _t = 0; _t < NUM_TRACKS; _t++)
                S.trackCurrentPage[_t] = Math.max(0, Math.floor(S.trackCurrentStep[_t] / 16));
            syncClipsFromDsp();
            syncMuteSoloFromDsp();
            computePadNoteMap();
            invalidateLEDCache();
            forceRedraw();
        }
        if (newInstanceId) S.lastDspInstanceId = newInstanceId;
    }

    /* Deferred resync after set change: wait ~5 ticks for state_load to land on audio thread. */
    if (S.pendingDspSync > 0) {
        S.pendingDspSync--;
        if (S.pendingDspSync === 0) {
            /* ⭑ ONE full readback per load. The explicit sync below is it, so
             * the poll first adopts the engine's edit revision rather than
             * answering a changed one with a full sync of its own — a fresh
             * engine starts at 0, and an unread digest answers FULL. */
            S.lastRemoteRev = undefined;
            pollDSP();
            for (let _t = 0; _t < NUM_TRACKS; _t++)
                S.trackCurrentPage[_t] = Math.max(0, Math.floor(S.trackCurrentStep[_t] / 16));
            syncClipsFromDsp();
            syncMuteSoloFromDsp();
            /* ...and the reload watcher adopts the engine it just read, or a
             * fresh one after an in-session switch reads as a hot reload a
             * second later and the whole readback runs again. */
            {
                const _iid = host_module_get_param('instance_id');
                if (_iid) S.lastDspInstanceId = _iid;
            }
            /* Restore the Conductor role from DSP. syncClipsFromDsp ->
             * readTrackConfig already reads t<idx>_pad_mode (PAD_MODE_CONDUCT=2
             * preserved, not clamped), but S.conductorTrack is not derived from
             * any per-track read — pull it from the conductor_track get_param so
             * a reloaded set isn't desynced (white color, inert Channel/Route).
             * Runs here (tick context) where get_param is valid. */
            const _ct = parseInt(host_module_get_param('conductor_track'), 10);
            if (!isNaN(_ct) && _ct >= 0 && _ct < NUM_TRACKS) {
                S.conductorTrack = _ct;
                S.trackPadMode[_ct] = PAD_MODE_CONDUCT;
                /* Pull the Conductor's per-clip bank values back from DSP.
                 * get_param is valid here (tick/sync context) but NOT in
                 * onMidiMessage. Read all 16 clips once on load/resume so the
                 * full per-clip mirror (condResp/condWhen/condOct) is hot —
                 * later clip switches just re-point S.condActiveClip and need
                 * no DSP reads at all. Mirror the active clip into
                 * S.condActiveClip (the clip whose values the OLED grid
                 * renders). GET shapes (Task 2.1): _cond_resp / _cond_when =
                 * 8-char '0'/'1' strings; _cond_oct = 8 space-separated
                 * signed ints. */
                S.condActiveClip = S.trackActiveClip[_ct] | 0;
                /* 64 keys, one round trip. */
                const _ck = [];
                for (let _c = 0; _c < NUM_CLIPS; _c++)
                    for (const _s of ['_cond_resp', '_cond_when', '_cond_oct', '_cond_lock'])
                        _ck.push('t' + _ct + '_c' + _c + _s);
                prefetchKeys(_ck);
                try {
                for (let _c = 0; _c < NUM_CLIPS; _c++) readConductorClip(_ct, _c, dspGet);
                } finally { releaseTrackDigests(); }
            } else {
                S.conductorTrack = -1;
            }
            restoreUiSidecar(true);
            /* Per-clip settings the DSP saves but nothing re-read on a load —
             * NOTE FX / MIDI DLY random modes, SEQ ARP steps, playback
             * direction: they showed the previous project's (2026-10-02).
             * AFTER the sidecar: it decides each track's active clip and lane. */
            {
                const _rt = [];
                for (let _t = 0; _t < NUM_TRACKS; _t++)
                    /* the Conductor ignores Audio (v1 default, 2026-10-27) */
                    if (S.trackPadMode[_t] !== PAD_MODE_CONDUCT && !padSampled(S.trackPadMode[_t])) _rt.push(_t);
                refreshPerClipBankParamsFor(_rt);       /* one round trip for all of them */
            }
            computePadNoteMap();
            /* ⭐ AFTER the load, not before it: a brand-new project's random
             * key/scale is applied here because the state load immediately
             * above has just written the DSP's defaults over the copy the sync
             * applied. See applyNewProjectSeed. */
            applyNewProjectSeed();
            /* The host's slots were rebuilt by the load: re-pin every slot
             * for the module it now holds (ui_parallel.mjs). */
            parallelForgetPushed();
            reconcileParallelAll();
            S.stateLoading = false;
            {   /* cut short by the song's memory: saving is off — say so */
                const _ls = parseInt(host_module_get_param('load_short') || '0', 10);
                const _lt = parseInt(host_module_get_param('load_short_t') || '-1', 10);
                S.loadShortNotice = _ls === 1 ? (_lt >= 0 ? _lt : -1) : null;
            }
            S.instrAbbrevAt = 0;          /* the header's [instrument] is the new project's, now — not up to a second later */
            /* The Dave stays until it has stood its minimum (loadDaveTick). */
            /* Load completion is an INPUT-STATE BARRIER for touch state. The
             * resync above blocks the tick for seconds, the shim's UI MIDI
             * ring is 64 slots with silent tail-drop (shadow_ui_midi_publish),
             * so a touch RELEASE landing in that window can be lost for good —
             * observed as the jog touch from the picker's load click never
             * clearing, which pinned session view on the mixer page. A press
             * the user still holds re-arms on the next event; a dropped
             * release never does, so end every touch here. */
            S.jogTouched = false;
            S.jogTouchPhys = false;
            S.knobTouched = -1;
            S.knobPhysIdx = -1;
            bankMapEnd();                 /* a lost jog release must not strand the map */
            S.padPhysDown.clear();
            S.bankMapSwallow.clear();
            standDownBankDisplay(true);   /* a project switch: no window survives it */
            invalidateLEDCache();
            forceRedraw();
            /* SELECT-BEFORE-LOAD ends HERE, not when state_load was sent.
             *
             * Two reasons it cannot be the send site. (1) The DSP may have
             * REFUSED the load — a version mismatch returns early, and a
             * set_param can be coalesced away entirely — so only its own
             * awaiting_select readback proves a project is live. (2) Even on a
             * clean load, S still held startup defaults until restoreUiSidecar
             * ran just above; unlocking writeSidecar any earlier let a suspend
             * inside this multi-second window overwrite the project's sidecar
             * with defaults.
             *
             * The version-mismatch dialog is also raised here, and it has to
             * be: the mismatch is PRODUCED by the load, so nothing before the
             * load can see it. init() used to read it after create_instance
             * loaded; now that the load happens on selection, this is the only
             * point where the answer exists. Without it a project of another format opens
             * blank and silently refuses every save for the session. */
            const _aw = host_module_get_param('awaiting_select');
            const _awUnknown = (_aw === null || _aw === undefined || _aw === '');
            S.awaitingProjectSelect = _awUnknown ? false : (parseInt(_aw, 10) === 1);
            /* The request is SPENT once a project is live: this is the site that
             * proves the load landed, so it is where the asking ends. Leaving it
             * set would let a later Retry re-issue a request about a project we
             * are no longer trying to open. */
            if (!S.awaitingProjectSelect) S.requestedSet = null;
            /* The handoff LANDED — this is the site that proves it, because it
             * is where the DSP's own readback says a project is live. Close the
             * window here rather than on resume: a resume can also arrive with
             * nothing loaded (backing out of the gate), and that case must go
             * back to being the watchdog's to repair. */
            S.selectHandoffUntil = 0;
            const _svm = host_module_get_param('state_version_mismatch');
            const _svmN = _svm ? parseInt(_svm, 10) : 0;
            if ((_svmN === 1 || _svmN === 2) && !S.confirmStateWipe) {
                S.confirmStateWipe = true;
                S.stateTooNew = (_svmN === 2);
                S.confirmStateWipeSel = 1;
                S.screenDirty = true;
            }
        }
    }

    /* Move's own Settings in co-run (ui_corun.mjs): its injected Shift+Step 2,
     * and following Move out when Back leaves them at the top level. Then,
     * once the service has returned, back into Project Settings on the row. */
    moveSettingsTick();
    /* Waits out a project (re)load — Clear Sess and a state load return to the
     * Project menu once the project is back. */
    if (S.pendingMenuAt && !S.moveSettingsOpen && !S.pendingSetLoad &&
            S.pendingDspSync === 0 && !S.stateLoading) {
        const _label = S.pendingMenuAt;
        S.pendingMenuAt = null;
        openGlobalMenuAt(_label);
    }

    /* Deferred Move co-run entry inject — see enterMoveNativeCoRun(). Fire the
     * track-button press now that the shim's co-run path is active, so Move's
     * track + knob LED repaint passes through to hardware instead of being stripped. */
    if (S.pendingMoveCoRunInject > 0) {
        S.pendingMoveCoRunInject--;
        if (S.pendingMoveCoRunInject === 0 && S.moveCoRunTrack >= 0) {
            const ch = S.trackChannel[S.moveCoRunTrack] | 0;
            if (ch >= 1 && ch <= 4) {
                const coCC = 44 - ch;  /* ch 1 -> CC 43 (Track 1) ... ch 4 -> CC 40 (Track 4) */
                /* Reliable landing: alternate a neighbor track-button with the
                 * co-run track, ending on the co-run track (twice), so Move
                 * definitively selects + shows the routed track. Each neighbor->co-run
                 * transition forces a fresh selection; the doubled co-run tail covers
                 * a missed/coalesced final press. Well-spaced (gap below) so Move
                 * processes each as a distinct press. */
                const nb = (coCC === 43) ? 42 : 43;  /* any track button != co-run */
                S.moveCoRunPressQueue = [nb, coCC, nb, coCC];
                S.moveCoRunPressGap = 0;
            }
        }
    }
    /* Drain the co-run track-button press sequence (Option B full-row repaint):
     * one injected press every few ticks until the queue empties. Prefix each
     * press with a defensive Shift-off (CC 49=0) — Move firmware's internal
     * Shift state can be ambiguous when a tool entered co-run via Shift+Step
     * (the physical Shift release was zeroed shim-side in non-co-run mode, so
     * Move never saw it), and a plain track-button press with Shift "held"
     * lands on Move's track-routing menu instead of the preset editor. */
    if (S.moveCoRunPressQueue && S.moveCoRunPressQueue.length > 0) {
        if (S.moveCoRunPressGap > 0) {
            S.moveCoRunPressGap--;
        } else {
            const cc = S.moveCoRunPressQueue.shift();
            move_midi_inject_to_move([0x0B, 0xB0, 49, 0]);    /* Shift off (defensive) */
            move_midi_inject_to_move([0x0B, 0xB0, cc, 127]);
            move_midi_inject_to_move([0x0B, 0xB0, cc, 0]);
            S.moveCoRunPressGap = 5;
        }
    }

    /* Deferred targeted re-sync after undo/redo: re-read only the affected clip(s). */
    if (S.pendingUndoSync > 0) {
        S.pendingUndoSync--;
        if (S.pendingUndoSync === 0) {
            const _info = host_module_get_param('last_restore');
            syncClipsTargeted(_info);
            /* apply_clip_restore clears tr->recording on the DSP side; re-establish it.
             * Also flush stale JS note buffers since DSP called finalize_pending_notes. */
            if (S.recordArmed && !S.recordCountingIn && S.recordArmedTrack >= 0) {
                _recordingNoteTrack.clear();
                S._recNoteOns.length   = 0;
                S._recNoteOffs.length  = 0;
                _drumRecNoteOns.length  = 0;
                _drumRecNoteOffs.length = 0;
                host_module_set_param('t' + S.recordArmedTrack + '_recording', '1');
            }
            invalidateLEDCache();
            forceRedraw();
        }
    }

    /* Deferred _steps re-read after _reassign: confirm DSP move in JS mirror */
    if (S.pendingAllLanesStretchCheck >= 0) {
        const _sat = S.pendingAllLanesStretchCheck;
        S.pendingAllLanesStretchCheck = -1;
        const _res = host_module_get_param('t' + _sat + '_all_lanes_stretch_result');
        const _r = (_res !== null) ? parseInt(_res, 10) : 0;
        if (_r === -1 || _r === -2) {
            if (_r === -2) refuseNotesPastEnd();   /* a lane has hits past its end */
            else showActionPopup('NO ROOM');
            S.bankParams[_sat][7][1] -= (S.knobLastDir[1] || 1);
        }
    }
    if (S.allLanesQntResetTick >= 0 && S.tickCount >= S.allLanesQntResetTick) {
        S.bankParams[S.allLanesQntResetTrack][7][3] = -1;
        S.allLanesQntResetTick  = -1;
        S.allLanesQntResetTrack = -1;
        S.screenDirty = true;
    }
    if (S.allLanesResResetTick >= 0 && S.tickCount >= S.allLanesResResetTick) {
        S.bankParams[S.allLanesResResetTrack][7][0] = -1;
        S.allLanesResResetTick  = -1;
        S.allLanesResResetTrack = -1;
        S.screenDirty = true;
    }
    if (S.allLanesDirResetTick >= 0 && S.tickCount >= S.allLanesDirResetTick) {
        S.bankParams[S.allLanesDirResetTrack][7][6] = -1;
        S.allLanesDirResetTick  = -1;
        S.allLanesDirResetTrack = -1;
        S.screenDirty = true;
    }
    if (S.pendingDrumResync > 0) {
        S.pendingDrumResync--;
        if (S.pendingDrumResync === 0) {
            syncDrumClipContent(S.pendingDrumResyncTrack);
            syncDrumLanesMeta(S.pendingDrumResyncTrack);
            syncDrumLaneSteps(S.pendingDrumResyncTrack, S.activeDrumLane[S.pendingDrumResyncTrack]);
            /* An edit that moved the notes (double, crop, resolution, stretch,
             * shift) moved their linked automation too: the lane list and
             * its step maps are re-read, or the steps show the old lane. */
            automationNoteListChangedElsewhere();
            forceRedraw();
        }
    }
    /* Drain the record-off resend (see disarmRecord): re-asserts recording=0 for
     * a few ticks so a disarm coalesced in one audio buffer can't strand
     * recording=1 (which floods the automation lane). Idempotent DSP-side. The
     * re-arm guard stops the resend if recording is armed again in the window. */
    if (S.recOffTicks > 0 && S.recOffTrack >= 0) {
        if (S.recordArmed) {
            S.recOffTicks = 0; S.recOffTrack = -1;
        } else {
            S.recOffTicks--;
            host_module_set_param('t' + S.recOffTrack + '_recording', '0');
            if (S.recOffTicks <= 0) S.recOffTrack = -1;
        }
    }
    if (S.pendingDrumLaneResync > 0) {
        S.pendingDrumLaneResync--;
        if (S.pendingDrumLaneResync === 0) {
            const _drT = S.pendingDrumLaneResyncTrack;
            const _drL = S.pendingDrumLaneResyncLane;
            syncDrumLaneSteps(_drT, _drL);
            /* Also refresh per-lane bank params (NOTE FX, DELAY, Repeat Groove)
             * so post-reset and post-mutation pfx values reflect DSP. Without
             * this, Lane Reset would leave NOTE FX/DELAY mirrors showing the
             * pre-reset values until the next track switch. */
            refreshDrumLaneBankParams(_drT, _drL);
            forceRedraw();
        }
    }
    if (S.pendingStepsReread > 0) {
        S.pendingStepsReread--;
        if (S.pendingStepsReread === 0) {
            const prt  = S.pendingStepsRereadTrack;
            const prac = S.pendingStepsRereadClip;
            const bulk = host_module_get_param('t' + prt + '_c' + prac + '_steps');
            if (bulk && bulk.length >= NUM_STEPS) {
                for (let rs = 0; rs < NUM_STEPS; rs++)
                    S.clipSteps[prt][prac][rs] = bulk[rs] === '1' ? 1 : (bulk[rs] === '2' ? 2 : 0);
                S.clipNonEmpty[prt][prac] = clipHasContent(prt, prac);
            }
            const _plen = host_module_get_param('t' + prt + '_c' + prac + '_length');
            if (_plen !== null && _plen !== undefined) S.clipLength[prt][prac] = parseInt(_plen, 10) || 16;
            const _ptps = host_module_get_param('t' + prt + '_c' + prac + '_tps');
            if (_ptps !== null && _ptps !== undefined) {
                const _tv = parseInt(_ptps, 10);
                S.clipTPS[prt][prac] = TPS_VALUES.indexOf(_tv) >= 0 ? _tv : 24;
            }
            if (prac === S.trackActiveClip[prt]) refreshPerClipBankParams(prt);
            automationNoteListChangedElsewhere();    /* see the drum resync above */
            forceRedraw();
        }
    }
    if (S.pendingSceneBakeResync > 0) {
        S.pendingSceneBakeResync--;
        const _bk = S.pendingSceneBakeResync === 0 ? String(host_module_get_param('bake_au_kept') || '').split(' ') : null;
        const _bkSeen = _bk && _bk[0] !== '' && !isNaN(parseInt(_bk[0], 10));
        if (_bk && (S.pendingSceneBakeSeq < 0 ? S.pendingSceneBakeWait++ < 4
                    : (!_bkSeen || (parseInt(_bk[0], 10) | 0) === S.pendingSceneBakeSeq) && S.pendingSceneBakeWait++ < 100)) {
            S.pendingSceneBakeResync = 1;                     /* the bake has not run yet: next tick */
        } else if (_bk) {
            const sc = S.pendingSceneBakeClip;
            for (let _t = 0; _t < NUM_TRACKS; _t++) {
                if (S.trackPadMode[_t] === PAD_MODE_DRUM) {
                    if (S.trackActiveClip[_t] === sc) {
                        syncDrumClipContent(_t);
                        syncDrumLanesMeta(_t);
                        syncDrumLaneSteps(_t, S.activeDrumLane[_t]);
                    }
                } else {
                    const bulk = host_module_get_param('t' + _t + '_c' + sc + '_steps');
                    if (bulk && bulk.length >= NUM_STEPS) {
                        for (let rs = 0; rs < NUM_STEPS; rs++)
                            S.clipSteps[_t][sc][rs] = bulk[rs] === '1' ? 1 : (bulk[rs] === '2' ? 2 : 0);
                        S.clipNonEmpty[_t][sc] = clipHasContent(_t, sc);
                    }
                    const _plen = host_module_get_param('t' + _t + '_c' + sc + '_length');
                    if (_plen !== null && _plen !== undefined) S.clipLength[_t][sc] = parseInt(_plen, 10) || 16;
                    const _ptps = host_module_get_param('t' + _t + '_c' + sc + '_tps');
                    if (_ptps !== null && _ptps !== undefined) {
                        const _tv = parseInt(_ptps, 10);
                        S.clipTPS[_t][sc] = TPS_VALUES.indexOf(_tv) >= 0 ? _tv : 24;
                    }
                    if (sc === S.trackActiveClip[_t]) refreshPerClipBankParams(_t);
                    if (isAudioTrack(_t)) auRead(_t, sc);     /* Apply Conductor may have moved its Pitch */
                }
            }
            /* Apply Conductor on Audio tracks: one shift was folded into the
             * clip's Pitch (it stops following); a changing one was left, the
             * track still following — say which (bake_au_kept, bit t) */
            if (S.pendingSceneBakeApply) {
                S.pendingSceneBakeApply = false;
                const kept = parseInt(_bk[1], 10) | 0;
                const mask = S.condResp[sc | 0], ct = conductorTrackIdx(), names = [];
                for (let _t = 0; _t < NUM_TRACKS; _t++) {
                    if (_t === ct || !isSampledTrack(_t) || !mask || !mask[_t]) continue;
                    if (kept & (1 << _t)) names.push(_t + 1);
                    else mask[_t] = 0;
                }
                if (names.length) showActionPopupFor(3500, 'SCENE BAKED', 'Still follows the', 'Conductor: T' + names.join(' T'));
            }
            automationNoteListChangedElsewhere();    /* (the clips' effects' automation went into their notes) */
            forceRedraw();
        }
    }

    /* pendingClearLength drain removed (Group B): Clip Clear now preserves
     * length and loop window so the deferred length=16 reset is no longer
     * needed. The pendingClearLengthTrack/Clip fields are kept in ui_state
     * defaults (-1) but no setter remains. */

    /* Refresh step LEDs while drum repeat is recording into the active lane */
    if (S.recordArmed && S.playing && !S.sessionView &&
            S.trackPadMode[S.activeTrack] === PAD_MODE_DRUM &&
            (S.drumRepeatHeldPad[S.activeTrack] >= 0 || S.drumRepeat2HeldLanes[S.activeTrack].size > 0 || S.drumRepeat2LatchedLanes[S.activeTrack].size > 0)) {
        syncDrumLaneSteps(S.activeTrack, S.activeDrumLane[S.activeTrack]);
        forceRedraw();
    }

    /* Real-time preview while editing any global menu parameter.
     * Only send set_param when the edit value actually changes — avoids flooding
     * the DSP param queue (which would starve tN_launch_clip / transport commands). */
    if (S.globalMenuOpen && S.globalMenuState && S.globalMenuItems) {
        const item = S.globalMenuItems[S.globalMenuState.selectedIndex];
        if (item && S.globalMenuState.editing && S.globalMenuState.editValue !== null) {
            if (item.set && S.globalMenuState.editValue !== S.lastSentMenuEditValue) {
                item.set(S.globalMenuState.editValue);
                S.lastSentMenuEditValue = S.globalMenuState.editValue;
                S.screenDirty = true;
            }
            S.bpmWasEditing = true;
        } else if (S.bpmWasEditing && !S.globalMenuState.editing) {
            if (item && item.set && item.get) item.set(item.get());
            S.bpmWasEditing = false;
            S.lastSentMenuEditValue = null;
        }
    }

    /* Transpose preview self-heal: cancel a stranded preview/dialog if we've left
     * the Key/Scale edit by any path the edit-exit hook above doesn't cover (whole
     * menu closed, navigated away). */
    if (S.xposePrevKey !== null || S.confirmXpose) {
        const _it = (S.globalMenuOpen && S.globalMenuState && S.globalMenuItems)
                    ? S.globalMenuItems[S.globalMenuState.selectedIndex] : null;
        const _onKeyScale = !!(_it && S.globalMenuState.editing &&
                               (_it.label === 'Key' || _it.label === 'Scale'));
        if (S.confirmXpose) {
            /* dialog stranded by Back / menu close (Back isn't a jog-click) → cancel */
            if (!_onKeyScale) { S.confirmXpose = false; xposeCancelPreview(); }
        } else if (!_onKeyScale) {
            xposeCancelPreview();
        }
    }


    if (!S.ledInitComplete) {
        drainLedInit();
    } else {
        /* Bank select display timeout: State 3 → State 4 after ~2000ms.
         * ⚠ Runs while LATCHED too, on purpose. The latch is a SEPARATE reason
         * to hold the screen (see inTimeout in ui_render), not a pause button on
         * this window — freezing the window here as well made two mechanisms for
         * one behaviour, and a mutation that deleted either was invisible
         * because the other still held the screen. One reason, one place. */
        if (S.bankSelectTick >= 0 && (S.clockMs - S.bankSelectTick) >= BANK_DISPLAY_MS) {
            standDownBankDisplay();
            S.screenDirty = true;
        }
        /* THE BANK PAD MAP: the view changed under a held map. */
        if (S.bankMapUp && (S.bankMapKind === 'session') !== !!S.sessionView)
            bankMapEnd();
        /* Overlay expiry: clear timer here so drawUI() can gate on flag alone */
        if (S.stretchBlockedEndTick >= 0 && S.clockMs >= S.stretchBlockedEndTick) {
            S.stretchBlockedEndTick = -1;
            S.screenDirty = true;
        }
        if (S.actionPopupEndTick >= 0 && S.clockMs >= S.actionPopupEndTick) {
            S.actionPopupEndTick = -1;
            S.screenDirty = true;
        }
        /* Auto-clear the highlight ~600ms after a turn — but ONLY for a turn that
         * arrived without a physical touch (knobPhysIdx < 0). While a finger is
         * actually on the knob, the highlight (and enum overlay) must persist
         * until the touch is released, so skip the timeout in that case. */
        if (S.knobTouched >= 0 && S.knobPhysIdx < 0 && S.knobTurnedTick[S.knobTouched] >= 0 &&
                (S.clockMs - S.knobTurnedTick[S.knobTouched]) >= KNOB_TURN_HIGHLIGHT_MS) {
            S.knobTouched = -1;
            S.screenDirty = true;
        }
        if (S.noNoteFlashEndTick >= 0 && S.clockMs >= S.noNoteFlashEndTick) {
            S.noNoteFlashEndTick = -1;
            S.screenDirty = true;
        }
        if (S.stepSaveFlashEndTick >= 0 && S.clockMs >= S.stepSaveFlashEndTick) {
            S.stepSaveFlashEndTick   = -1;
            S.stepSaveFlashStartTick = -1;
        }
        /* THE SNAPSHOT LAYER (item 18): Capture held past the threshold in
         * session view, nothing else pressed meanwhile (a Capture+row / +pad
         * marks it used and keeps its meaning). Opening marks Capture used so
         * the release runs no tap action. */
        if (S.captureHeld && !S.captureUsedAsModifier && !devSnapOpen() &&
                S.captureHeldAt >= 0 && (S.clockMs - S.captureHeldAt) >= DEVSNAP_HOLD_MS) {
            S.captureUsedAsModifier = true;
            /* Session view: the DEVICE layer. Track view: THIS track's layer (Josh, 2026-09-05). */
            devSnapEnter(S.sessionView ? -1 : S.activeTrack);
        }
        devSnapTick();
        /* ⭐ THE HOLD-TO-SAVE DEFERRAL IS GONE (Josh, 2026-09-06). All three
         * step-slot surfaces — the snapshot layer, the mute states and the perf
         * presets — now commit on the PRESS: Shift+step saves, a bare press
         * recalls, Delete+step clears. A tap/hold decision cannot fire on the
         * press (it has to wait to learn which gesture it was), and that wait
         * was most of what a recall FELT like. Nothing sets sessionStepHeld any
         * more, so nothing here has to watch for it. See the grammar note in
         * ui_input_pads.mjs.
         *
         * STEP_SAVE_HOLD_MS went with it — it had no other reader. */

        if ((S.tickCount % POLL_INTERVAL) === 0) { pollDSP(); bannerDaveSync(); S.screenDirty = true; }
        remoteAskTick();                     /* what the browser editor asked for */
        /* MIDI clock to the LED controller, from the position just polled, so
         * the hardware's fades / pulses / blinks run at dAVEBOx's tempo. */
        ledClockSend(ledClockStep(_ledClock, S.playing, S.clockFollowOn, S.masterPos));

        /* Per-parameter automation: drain what the DSP staged and push what it
         * cannot write itself. EVERY tick, not on the POLL_INTERVAL cadence —
         * automation is a value the user hears, and running it at the poll rate
         * would quantise every parameter move to that interval. It costs one
         * read only when something is staged, and its own write budget caps the
         * rest (see ui_automation.mjs). */
        automationTick();
        /* A chain preset just loaded: its slot's MIDI FX hand-back follows the
         * track again (ui_dsp_bridge, midiFxResyncAfterPatch). */
        midiFxResyncTick();
        /* A SnapMorph turn's values were transient; once the hand is still
         * they go out once more as an edit (ui_snapmorph). */
        morphTick();
        /* The AUTOMATION menu's selected lane → the steps it holds points on,
         * for the step row. AFTER automationTick, so a clear it just flushed
         * has crossed before the map is re-read. Reads only on a cache miss. */
        autoBankTick();
        /* The two conditions only the DSP can see, on the slow cadence: neither
         * is per-tick news and each clears on read. */
        if ((S.tickCount % POLL_INTERVAL) === 0) {
            const lines = automationPollWarnings();
            if (lines) showActionPopup(...lines);
        }

        /* SESSION VIEW track levels: knob N drives track N's level.
         *
         * A track's level is its position in the mix, and a position is EITHER a
         * Schwung chain slot or a Move FX bus — the unified slot model. Both
         * flavours are resolved here, and only here, so the knob handler has a
         * single already-answered question to ask.
         *
         * Schwung: the level is the slot's OUTPUT (SLOT_LEVEL_KEY = the bus
         * fader). It was the sound generator's own level while Move tracks were
         * routed THROUGH Schwung slots — the fader would then have moved a Move
         * track sharing the slot too. Move tracks own their own buses now, so
         * nothing else is summed into a chain slot and the fader is simply the
         * track's level. The slot IS the track index (a track owns its
         * instrument), so each mask holds exactly the track's one addressed slot
         * — the old channel-match layering (and its "All"-channel hazard) is
         * gone.
         *
         * Move: the level is the bus fader itself (`move_fx:N:volume`), the same
         * value that track's sound mode shows on its VOLUME row. There is no
         * "synth" underneath to scale separately — Move's instrument is upstream
         * of us and the bus is where it arrives.
         *
         * Writes are synchronous SHM round-trips, so they stay budgeted here in
         * tick rather than in the MIDI handler. */
        if (S.sessionView && (S.tickCount % POLL_INTERVAL) === 0) {
            const _modeKey = SESS_KNOB_KEYS[S.sessKnobMode];
            const _modeDef = SESS_KNOB_DEFAULTS[S.sessKnobMode];
            /* a mode below zero (an EQ gain) reads down to its minimum, and is
             * cached offset (sessLevelStore) */
            const _mode = SESS_KNOB_MODES[S.sessKnobMode];
            const _modeMin = (_mode && _mode.min) || 0;
            schSlotMasksAllTracks(_sessMaskScratch);
            for (let _t = 0; _t < NUM_TRACKS; _t++) {
                const _bus = S.trackRoute[_t] === 1 /* ROUTE_MOVE */
                    ? moveBusForChannel(S.trackChannel[_t]) : 0;
                if (S.sessVolBus[_t] !== _bus) {
                    S.sessVolBus[_t] = _bus;
                    S.sessVolLevel[_t] = -1;
                }
                /* Under PLAYBACK the visible page re-reads (automation moves
                 * the levels), the knob under the hand excepted — one read
                 * per track per poll interval, only while the page shows. */
                const _follow = S.playing && sessMixerVisible() && !S.sessVolPending[_t] &&
                                !(S.sessVolLastKnob === _t && (nowMs() - S.sessVolLastTurn) < 300);
                if (_bus) {
                    S.sessVolSlots[_t] = 0;
                    if (S.sessVolLevel[_t] < 0 || _follow) {
                        const _raw = parseFloat(engineGet(0, moveBusComp(_bus), _modeKey));
                        S.sessVolLevel[_t] = sessLevelStore(_mode, isFinite(_raw) && _raw >= _modeMin ? _raw : _modeDef);
                    }
                    continue;
                }
                if (S.trackRoute[_t] === 2) {
                    /* A MIDI track: its strip is CC 7 / CC 10 from davebox's own
                     * MIDI knob values, in the mode's units (spec §2b). */
                    S.sessVolSlots[_t] = 0;
                    if (!(S.trackMidiTo[_t] | 0) && (_modeKey === 'volume' || _modeKey === 'pan') && S.sessVolLevel[_t] < 0) {
                        const _cc = midiVal(_t, _modeKey === 'volume' ? 'cc:7' : 'cc:10');
                        S.sessVolLevel[_t] = (_cc / 127) * SESS_KNOB_MODES[S.sessKnobMode].max;
                    }
                    continue;
                }
                if (S.trackRoute[_t] !== 0) { S.sessVolSlots[_t] = 0; continue; }
                const _m = _sessMaskScratch[_t];
                S.sessVolSlots[_t] = _m;
                if (_m !== 0 && (S.sessVolLevel[_t] < 0 || _follow)) {
                    let _s0 = 0;
                    while (_s0 < CHAIN_SLOTS && !(_m & (1 << _s0))) _s0++;
                    const _raw = parseFloat(engineGetSlotParam(_s0, _modeKey));
                    S.sessVolLevel[_t] = sessLevelStore(_mode, isFinite(_raw) && _raw >= _modeMin ? _raw : _modeDef);
                }
            }
        }
        /* THE CHANNEL STRIP on the Session mixer: an EQ knob in hand reads
         * that track's whole strip ONCE (the curve card needs all four bands);
         * COMPRESS on screen reads every track's gain reduction in ONE bulk
         * request every SESS_GR_TICKS (each knob's dot). */
        if (S.sessionView) {
            const _sm = SESS_KNOB_MODES[S.sessKnobMode];
            const _kt = S.knobTouched;
            if (_sm && _sm.eq && _kt >= 0 && _kt < NUM_TRACKS) {
                S.sessStripTrack = _kt;
                if (S.sessStripValsFor !== _kt) {
                    const _sb = S.sessVolBus[_kt] | 0, _ss = S.sessVolSlots[_kt] | 0;
                    let _s0 = 0;
                    while (_s0 < CHAIN_SLOTS && !(_ss & (1 << _s0))) _s0++;
                    const _raw = _sb > 0 ? engineGet(0, moveBusComp(_sb), 'strip')
                               : (S.trackRoute[_kt] === 0 && _ss) ? engineGetSlotParam(_s0, 'strip') : null;
                    S.sessStripVals = _raw != null ? stripParseWire(_raw) : null;
                    S.sessStripValsFor = _kt;
                }
            }
            /* ⚠ sessMixerShown, not sessMixerVisible: the page also shows on a
             * jog touch or a held mode pad, with no knob touched, and the dots
             * must move there too (Josh's Move, 2026-11-16: "the dot's there -
             * but it doesn't move like it does on mix"). */
            if (_sm && _sm.key === 'comp' && sessMixerShown()) {
                if (++S.sessCompGrTick >= SESS_GR_TICKS) {
                    S.sessCompGrTick = 0;
                    const _keys = [], _who = [];
                    for (let _t = 0; _t < NUM_TRACKS; _t++) {
                        const _sb = S.sessVolBus[_t] | 0, _ss = S.sessVolSlots[_t] | 0;
                        if (_sb > 0) { _keys.push('m' + _sb); _who.push(_t); }
                        else if (S.trackRoute[_t] === 0 && _ss) {
                            let _s0 = 0;
                            while (_s0 < CHAIN_SLOTS && !(_ss & (1 << _s0))) _s0++;
                            _keys.push('s' + _s0); _who.push(_t);
                        }
                    }
                    const _got = _keys.length ? engineGetMany(0, 'strip_gr', _keys) : {};
                    _who.forEach((_t, _i) => {
                        const _g = parseFloat(_got[_keys[_i]]);
                        const _v = isFinite(_g) ? Math.min(0, Math.round(_g * 4) / 4) : 0;
                        if (_v !== S.sessCompGr[_t]) { S.sessCompGr[_t] = _v; S.screenDirty = true; }
                    });
                }
            } else if (S.sessCompGr.some((g) => g)) S.sessCompGr.fill(0);
        }
        {
            const _wKey = SESS_KNOB_KEYS[S.sessKnobMode];
            let _wrote = 0;
            for (let _t = 0; _t < NUM_TRACKS && _wrote < 2; _t++) {
                if (!S.sessVolPending[_t]) continue;
                S.sessVolPending[_t] = false;
                /* ⚠ faderWire for VOLUME, not toFixed(3) — see faderWire in
                 * ui_engine: three decimals of gain wrote 20% of the fader's
                 * throw more than 0.05 dB off. Pan and sends keep theirs. */
                const _v = (SESS_KNOB_MODES[S.sessKnobMode] && SESS_KNOB_MODES[S.sessKnobMode].fader)
                    ? faderWire(S.sessVolLevel[_t]) : sessLevelReal(SESS_KNOB_MODES[S.sessKnobMode], S.sessVolLevel[_t]).toFixed(3);
                const _bus = S.sessVolBus[_t] | 0;
                if (_bus > 0) {
                    engineSet(0, moveBusComp(_bus), _wKey, _v);
                } else if (S.trackRoute[_t] === 2) {
                    const _mx = SESS_KNOB_MODES[S.sessKnobMode].max || 1;
                    const _cc = Math.round((S.sessVolLevel[_t] / _mx) * 127);
                    const _tg = _wKey === 'volume' ? 'cc:7' : 'cc:10';
                    if (_cc !== midiVal(_t, _tg)) midiSendValue(_t, _tg, _cc, midiVal(_t, _tg), false);   /* the owner heard it at the turn */
                } else {
                    const _m = S.sessVolSlots[_t] | 0;
                    for (let _s = 0; _s < CHAIN_SLOTS; _s++) {
                        if (_m & (1 << _s)) engineSetSlotParam(_s, _wKey, _v);
                    }
                }
                _wrote++;
            }
            /* Persist once the gesture is over, never per detent — neither the
             * host's slot-level setter nor its bus-strip setter saves, and
             * saving is a sync file write.
             *
             * The ordinary case kicks the host's dirty-driven autosave
             * (host_autosave_kick(), S5) rather than calling engineSaveState()
             * — that flush is a synchronous full sweep of EVERY slot and FX
             * bus family (0.6-0.9 s on 8 dirty slots, previously the whole
             * point of "500 ms after any fader turn" being a stall).
             * host_autosave_kick() just brings the ALREADY-PENDING dirty-mask
             * save forward, so it costs only what is actually dirty — a bus
             * level still reaches move_fx_meta.json, just via the normal
             * per-unit autosave rather than this call. Suspend keeps the full
             * engineSaveState() flush below — see that branch.
             *
             * ⚠ "No writes pending" is NOT the end of a gesture. Encoder messages
             * arrive in bursts, so a continuous turn leaves quiet ticks all the
             * way through it; keying the save off that fired a whole-chain file
             * write mid-turn, over and over, and the knob visibly froze on each
             * one. The gesture is over when the LEVEL STOPS MOVING, so wait for
             * a real gap since the last turn — long enough to cover the pauses
             * inside one gesture, short enough that letting go and pulling the
             * battery still keeps the move. */
            if (S.sessVolSaveOwed && !_wrote && !S.sessVolPending.some(Boolean) &&
                ((S.clockMs - S.sessVolLastTurn) >= SESSVOL_SAVE_IDLE_MS ||
                 S.pendingSuspendSave)) {
                S.sessVolSaveOwed = false;
                /* Suspend needs the FULL synchronous flush (device is about to
                 * lose power/suspend, so every dirty file must be on disk
                 * before we return) — engineSaveState() stays for that case.
                 * The ordinary idle-gesture case just needs the dirty-driven
                 * autosave to stop waiting out its own quiet period; kicking
                 * it does that in a fraction of the round-trips, since it
                 * re-reads only what is actually dirty rather than sweeping
                 * every slot/bus. */
                if (S.pendingSuspendSave) {
                    engineSaveState();
                } else {
                    host_autosave_kick();
                }
            }
        }

        /* SOUND MODE.
         *
         * Entry (queued by the Shift+Note/Session release dispatch) still
         * resolves in tick: the slot itself is now a direct per-track state
         * read (derived from the track index), but entry drives shadow_get/set_param traffic
         * that must stay on the tick budget, not in a MIDI handler.
         *
         * soundTick() is where every shadow_get/set_param for sound mode
         * happens: queued writes drain at most 2 per tick and polling is
         * budgeted. This is the whole reason sound mode isn't the lab rig
         * copied across — the rig calls the engine straight from its MIDI
         * handler, and a sequencer cannot. Placed after pollDSP() and before
         * the LED/draw block, so its dirty flag reaches this tick's draw. */
        /* (The bank-picker SETTLE timeout that used to sit here is gone: its
         * idle stamp stopped being written when the picker overlay retired —
         * `95e858e7`, 2026-08-31, the bank walk is DIRECT — so it could never
         * fire. Removed 2026-09-05 rather than converted to milliseconds.) */

        /* ⭑ THE INVARIANT, scoped to BANK MODE: with the bank view open,
         * activeBank === BANK_SOUND MEANS the gateway card is the screen —
         * sound mode standing at its prompt. The bank can arrive without the
         * screen (a sidecar load, a track switch, any future writer), and
         * BANKS[11] is a stub, so this is the one place that opens it rather
         * than each of those routes remembering to.
         *
         * ⚠ AT REST it must NOT fire (Josh, 2026-09-01, THE ONE LAW): a track
         * remembered on SOUND + CONFIG shows the resting overview like every
         * other bank. The unscoped version held sound mode open at rest, which
         * made soundActive() true at what looked like idle — the jog click's
         * `!soundActive()` gate then never latched bank mode and clicks fell
         * through into sound-mode handling (the S+C-as-active-bank bug).
         *
         * SILENT — arriving is not a bank gesture. ⚠ Only a sound bank ON the
         * track's walk opens: a Conductor has CONFIG but not MIX or MACROS, and
         * a stale record must not open a screen it has no row for. */
        /* ⭑ BOTH sound banks open AT REST (unlatched — soundResting, 2026-09-03):
         * their knobs (the macros, the levels) work on the overview like any
         * bank's, and Back never changes the bank. The 09-01 bug was the
         * prompt being open AND active at rest; resting is not active. */
        if (!S.sessionView && !soundOpen() && isSoundBank(S.activeBank)
                && S.pendingSoundEnterTrack < 0 && S.moveCoRunTrack < 0
                && !S.awaitingProjectSelect
                && soundBankOnTrack(S.trackPadMode[S.activeTrack], S.activeBank, S.activeTrack)) {
            S.pendingSoundEnterTrack = S.activeTrack;
            S.pendingSoundEnterSilent = true;
        } else if (S.sessionView && S.sessMacros && !soundOpen() && !S.awaitingProjectSelect
                   && S.moveCoRunTrack < 0) {
            /* ⭑ SESSION's MACROS bank (2026-11-22): the same invariant for the
             * Session map's CTRL pad — the GLOBAL macros page opens at rest,
             * silently, so the knobs are the global macros on the overview.
             * Note/Session out and back re-opens it here. */
            soundEnterGlobalMacros();
        } else if (soundGlobalMacros() && !S.sessMacros && !soundHasPendingAction()) {
            /* ...and closes when Session leaves the bank (a mixer pick on the
             * map). Its own arm: the one below tests the TRACK's bank, which
             * means nothing to the global page. */
            soundExit();
        } else if (soundOpen() && soundResting() && !isSoundBank(S.activeBank) && !soundGlobalMacros()
                   && S.pendingSoundEnterTrack < 0 && !soundHasPendingAction()) {
            /* The converse (2026-09-24): a resting sound mode whose track is no
             * longer on SOUND+CFG / MACROS — moved off by a non-jog writer such
             * as the Chord layout landing — closes. The resting mode exists only
             * to serve those two banks' knobs. */
            soundExit();
        }
        if (S.pendingSoundEnterTrack >= 0) {
            const _st = S.pendingSoundEnterTrack;
            S.pendingSoundEnterTrack = -1;
            /* ⚠ Cleared with the track, not after use: an entry that DECLINES
             * below (wrong track, already open) would otherwise leave the flag
             * armed for the next bank arrival, which would then open the menu
             * when the bank should have shown its prompt. */
            const _wantMenu = S.pendingSoundEnterMenu;
            S.pendingSoundEnterMenu = false;
            const _silent = S.pendingSoundEnterSilent;
            S.pendingSoundEnterSilent = false;
            if (_st === S.activeTrack && !soundOpen()) {
                /* The ROUTE picks the flavour: a Move-routed track's sound is
                 * its Move instrument bus, a Schwung-routed one's is its chain.
                 * Slot is addressed directly per track — always resolvable. */
                if (S.trackRoute[_st] === 1) soundEnterMove(_st);
                else soundEnter(_st, schSlotForTrack(_st));
                /* ⭑ The ASK decides the screen. Every route above lands on the
                 * bank's prompt; a gesture that asked for the MENU by name gets
                 * the menu. Consumed here so the route logic stays in one
                 * place. */
                if (_wantMenu) soundShowMenu();
                /* The card / MACROS page comes from the track's bank, chosen
                 * inside soundEnter (2026-09-24) — the entry never sets the bank. */
                /* A RETURN, not a gesture: the user switched tracks, they did
                 * not ask to see this screen. Both entry paths stamp the bank
                 * display window unconditionally (Shift+Note NEEDS that — see
                 * the 08-23 arm), so the return undoes it here rather than
                 * teaching the entries a second meaning. Without this the
                 * screen pops up over the track overview mid-switch, which is
                 * the very thing the display-law fix removed. */
                if (_silent) standDownBankDisplay(true);   /* a RETURN opens no window, by design */
            }
        }
        /* Sound mode asking for Move's own editor (the SYNTH row of a Move bus).
         * Co-run entry lives out here so ui_sound need not import ui_corun. */
        {
            const _cr = soundConsumeCoRunRequest();
            if (_cr >= 0) {
                /* 'sound' so Menu returns here rather than to track view. */
                soundExit();
                enterMoveNativeCoRun(_cr, 'sound');
            }
        }
        /* ---- sound mode: reconcile with the world it does not own ----
         *
         * Every screen here was opened under a CONDITION, and a condition that
         * is only tested at the door becomes a lie the moment the world moves.
         * All of them are re-checked in this block, deliberately together, so
         * the list can be read in one place instead of being inferred from the
         * write sites of five different flags:
         *
         *   opened when          | re-checked by
         *   ---------------------|--------------------------------------------
         *   the VIEW it was      | the view-binding check below -> soundExit
         *     called from        |
         *   OLED is ours         | co-run check below -> soundExit
         *   track is active      | _switchActiveTrack -> soundExit (see below)
         *   route picks FLAVOUR  | the follow below -> soundEnterMove / retarget
         *   track HAS a sound    | the follow below -> soundExit (Ext only)
         *
         * ⚠ THE FOLLOW IS RETIRED for user gestures (Josh, 2026-08-24). A track
         * switch now LEAVES sound mode, in _switchActiveTrack, for every route
         * alike — the bank itself is the memory (trackActiveBank holds
         * BANK_SOUND for a track left on it, and the invariant above reopens the
         * screen), which is what made following redundant. `_switchActiveTrack` and the sidecar restore are the only
         * two writers of S.activeTrack, so the branch below can now be reached
         * ONLY from the restore, and only if sound mode were somehow open
         * across a project load. Kept as a backstop rather than deleted,
         * because that one path was not worth proving cold.
         *
         * Track ROUTE cannot change while sound mode is up (route is set only
         * from the global menu, and the two are mutually exclusive), so it
         * needs no check of its own beyond the follow's — verified, not
         * assumed, 2026-07-29. */
        if (soundOpen()) {
            /* Sound mode and the bus screen are called from INSIDE a view, and
             * the view owns them: Shift+Note/Session opens the buses in session
             * view and the track's sound in track view. So leaving the view you
             * called it from ENDS it — both directions, no special case — and
             * you land back on the view you navigated to. Anything else leaves
             * a screen belonging to a view you are no longer in.
             *
             * Checked here rather than at each S.sessionView write site: there
             * are five, and spreading the bookkeeping across them is what
             * produced the earlier bugs of this shape. */
            if (soundEnteredInSession() !== S.sessionView) {
                /* ⭑ A LEAVE, not a close (Josh, 2026-08-25): "note/session should
                 * always jump to session view from track view without resetting
                 * the track's current bank place." The track comes WITH you —
                 * same shape as the track switch — so it stays RECORDED on
                 * SOUND + CONFIG and the invariant above re-opens the screen when
                 * you come back to track view. A plain close would land it on the
                 * default bank, which is the reset he saw.
                 * ⚠ Only the VIEW toggle. Shift+Note/Session still CLOSES (it is
                 * the deliberate way out), and lands on the default bank. */
                soundExit();                 /* never touches the bank (2026-09-24) */
                invalidateLEDCache();
                forceRedraw();
            }
            /* Move-native co-run took the OLED out from under us: sound mode
             * has nothing to draw on. */
            else if (S.moveCoRunTrack >= 0) soundExit();
            /* The track moved out from under us. Sound mode FOLLOWS it rather
             * than closing: re-point at the new track's slot, keeping the block
             * you were on, so switching tracks mid-edit compares two sounds
             * instead of dumping you back to the sequencer. Checked here rather
             * than at each switch site because there are several (Shift+pad,
             * session launchers, remote UI) and pads deliberately stay with the
             * sequencer, so sound mode never sees them.
             *
             * Only an EXT-routed track has no sound to edit and closes it: a
             * Schwung-routed track has its chain, a Move-routed one its Move
             * instrument bus (P8a 1b — before that, Move closed too). */
            /* ...but SESSION FX is not a track's sound. It reports track -1,
             * which never equals activeTrack, so without this the follow fired
             * on the very next tick and replaced the bus screen with the last
             * track module's editor — the screen appeared for one frame. */
            /* ...nor the GLOBAL macros page (track -1, like a bus). */
            else if (!soundIsGlobal() && !soundGlobalMacros() && S.activeTrack !== soundTrack()) {
                const _nt = S.activeTrack;
                /* Follow the track ACROSS flavours: a Move-routed track has a
                 * sound too (its instrument bus), so switching onto one
                 * retargets into the Move flavour instead of closing.
                 *
                 * ⭑ An EXT-routed track USED to close Track Control, because it
                 * has no chain and no bus. It no longer does, and that is a
                 * correctness fix rather than a preference: `Track to` lives on
                 * this screen, so closing here would take away the only control
                 * that can route the track back — set a track to MIDI out and it
                 * would be stranded, unreachable from the device. It retargets
                 * to a screen with no sound on it, which is the truth about an
                 * EXT track, and the destination row is still there. */
                if (S.trackRoute[_nt] === 1) {
                    soundEnterMove(_nt);
                } else {
                    /* Slot is addressed directly per track — always resolvable. */
                    soundRetarget(_nt, schSlotForTrack(_nt));
                }
            }
            else soundTick();
            /* The name keyboard painted its own pad LEDs; put davebox's back. */
            if (soundConsumeLedDirty()) { invalidateLEDCache(); forceRedraw(); }
            if (soundDirty()) S.screenDirty = true;
        }

        /* ---- Shift+volume = ACTIVE TRACK volume (Josh, 2026-08-24) ----
         * Deltas accumulated by the CC handler land as ONE read-modify-write
         * here. The seed read happens once per gesture per track (Shift
         * release clears tvSeeded), so a level edited elsewhere between
         * gestures is re-read, never assumed. Route decides the store: a
         * chain track's slot level, a Move track's bus strip Volume — the
         * same two families the mixer rows use. An EXT track has no volume;
         * it says so once per gesture instead of silently doing nothing. */
        if (S.tvDeltaAcc) {
            const _tvD = S.tvDeltaAcc; S.tvDeltaAcc = 0;
            /* In Move-native co-run the gesture belongs to the track whose
             * instrument is on screen — its Move bus strip volume (Josh,
             * 2026-08-25). That is normally the active track, but co-run names
             * its own, so take it from the source of truth rather than assuming
             * the two agree. Everywhere else: the active track, as before. */
            const _tvT = S.moveCoRunTrack >= 0 ? S.moveCoRunTrack : S.activeTrack;
            if (S.trackRoute[_tvT] === 2) {
                /* A MIDI-routed track's volume IS standard MIDI volume: send
                 * CC 7 on the track's channel out the port (Josh, 2026-08-24).
                 * One CC per detent, 0-127, seeded from the session-local
                 * last-sent value — the receiver owns the real state, this is
                 * just where the knob left off. A `MIDI to Track N` follower
                 * does not reach the port (its output feeds another track),
                 * so it keeps the NO VOLUME popup instead of sending a CC
                 * nothing will hear. */
                if ((S.trackMidiTo[_tvT] | 0) > 0) {
                    if (!S.tvExtWarned) { S.tvExtWarned = true; showActionPopup('MIDI FOLLOWER', 'NO VOLUME'); }
                } else {
                    /* ONE value for CC 7 (spec §2b): the session strip, the
                     * macro and this gesture share davebox's MIDI knob store. */
                    const _c0 = midiVal(_tvT, 'cc:7');
                    let _cc = _c0 + _tvD;
                    if (_cc < 0) _cc = 0;
                    if (_cc > 127) _cc = 127;
                    if (_cc !== _c0) midiSendValue(_tvT, 'cc:7', _cc, _c0, false);
                    /* Same card, MIDI's own unit: CC 7 is 0-127, not a 0-2x
                     * level, and the bar shows the proportion either way. */
                    if (S.moveCoRunTrack < 0)
                        showTrackVolCard('Tr ' + (_tvT + 1) + '  CC7  ' + _cc, _cc / 127);
                }
            } else {
                const _tvBus = S.trackRoute[_tvT] === 1 ? moveBusForChannel(S.trackChannel[_tvT]) : 0;
                if (!S.tvSeeded || S.tvTrack !== _tvT) {
                    const _raw = S.trackRoute[_tvT] === 1
                        ? engineGet(0, moveBusComp(_tvBus), 'volume')
                        : engineGetSlotParam(slotIndex(_tvT), SLOT_LEVEL_KEY);
                    const _sv = parseFloat(_raw);
                    S.tvLevel = (isFinite(_sv) && _sv >= 0) ? _sv : 1;
                    S.tvSeeded = true; S.tvTrack = _tvT;
                }
                /* ⭑ THE FADER LAW (Josh, 2026-09-11: "can we apply the same to
                 * shift+volume track volume shortcut…"). The throw is unchanged —
                 * SLOT_LEVEL_STEP is 1/64 of a 0..2 range, i.e. 128 detents from
                 * silence to the top — so crossing it takes the turns it always
                 * did; only where they land moved. */
                /* ⚠ 130, not SLOT_LEVEL_MAX / SLOT_LEVEL_STEP (= 128): unity sits at
                 * 0.80 of the throw, and 0.8 * 128 = 102.4 is not a detent, so on
                 * a 128 throw exactly 0.0 dB could never be dialled. 130 puts it
                 * on detent 104. The throw is 1.6% longer — below anything a
                 * hand can tell. */
                let _tvV = faderStep(S.tvLevel, _tvD, SHIFT_VOL_THROW);
                if (_tvV > SLOT_LEVEL_MAX) _tvV = SLOT_LEVEL_MAX;
                if (_tvV !== S.tvLevel) {
                    S.tvLevel = _tvV; S.tvDirty = true;
                    if (S.trackRoute[_tvT] === 1) engineSet(0, moveBusComp(_tvBus), 'volume', faderWire(_tvV));
                    else engineSetSlotParam(slotIndex(_tvT), SLOT_LEVEL_KEY, faderWire(_tvV));
                }
                /* ⚠ No card in co-run: Move owns the OLED, so it would draw
                 * into a buffer nobody composites — and worse, its timer would
                 * outlive the co-run exit and pop a stale level over the screen
                 * you land on. The gesture is deliberately blind there. */
                if (S.moveCoRunTrack < 0)
                    showTrackVolCard(trackLevelCardText(_tvT, _tvV),
                                     faderGainToTravel(_tvV));
            }
        }
        /* The save is deferred off the release — a synchronous file write has
         * no business in a MIDI handler. */
        /* ⚠⚠ NO explicit save here. engineSaveState() is shadow_save_state_now(),
         * whose own log line calls it "flushed set state before exit" — it writes
         * ALL EIGHT SLOTS, every FX bus and the chain config, synchronously, on
         * the UI loop. Calling that after a volume tweak froze the loop for
         * 771 ms, MEASURED on Josh's device 2026-08-26 against a median tick of
         * 11-17 ms.
         *
         * ⭑ That one stall explains the whole chain we chased for two days: the
         * freeze let the 64-slot input ring overflow, the overflow dropped the
         * Shift RELEASE, and the stuck modifier left the track LEDs blinking —
         * the "LED linger". The ring reserve and the stuck-Shift reconcile were
         * both treating symptoms of this.
         *
         * The host already persists this correctly and incrementally: the write
         * marks the slot dirty, and shadow_ui's autosave scheduler saves ONE unit
         * after a quiet period ("a knob sweep is one edit, not 200"), with a
         * deferral cap so an edit cannot starve. Bypassing that to force a full
         * flush was never buying durability the scheduler did not already give.
         *
         * ⚠ tvDirty is still cleared here: it exists so the SAVE happens once per
         * gesture rather than per detent, and dropping the flag keeps the rest of
         * that bookkeeping honest. */
        if (S.tvSavePending) {
            S.tvSavePending = false;
            S.tvDirty = false;
        }

        /* Metro beat detection, every tick while a record count-in runs (the
         * prefetch carries the key then) — it re-phases the count-in blink. */
        if (S.metronomeOn > 0 && S.recordCountingIn) {
            const _mbcRaw = dget('metro_beat_count');
            if (_mbcRaw !== null && _mbcRaw !== undefined) {
                const _mbc = parseInt(_mbcRaw, 10) | 0;
                if (_mbc !== S.metroPrevBeat) {
                    S.metroPrevBeat = _mbc;
                    playMetronomeClick();
                    /* ⚠ Re-phase the count-in blink ON the beat. This wrote
                     * S.tickCount into a field every reader subtracts from
                     * S.clockMs — a tick COUNT minus MILLISECONDS — so the
                     * first metronome beat knocked the blink permanently out
                     * of phase and it never lined up with the count again
                     * (Josh, 2026-09-10: "count-in blink on the step buttons
                     * out of sync"). The period was always right, which is why
                     * it looked like drift rather than a unit bug. */
                    if (S.recordCountingIn) S.countInBeatStartMs = nowMs();
                }
            }
        }

        /* The held-step jog hint ends for good once the hold is used or over —
         * jogging back LEFT must not bring it back (see actionCardShowing). */
        if (S.actionPopupStepHint && (S.heldStep < 0 || S.stepReveal || S.knobTouched >= 0)) {
            S.actionPopupStepHint = false;
            S.actionPopupEndTick = -1;
            S.screenDirty = true;
        }

        /* Step hold threshold: once elapsed, close the tap window so release won't toggle.
         * Also auto-assign empty step now so knobs work immediately in step edit. */
        if (S.heldStep >= 0 && S.heldStepBtn >= 0 && S.stepBtnPressedTick[S.heldStepBtn] >= 0 &&
                ((S.clockMs - S.stepBtnPressedTick[S.heldStepBtn]) >= STEP_HOLD_MS ||
                 S.stepHoldPromote)) {           /* a lock was dialled: that IS a hold */
            const _holdByTime = !S.stepHoldPromote;   /* a knob/jog turn already used the hold */
            S.stepHoldPromote = false;
            S.stepBtnPressedTick[S.heldStepBtn] = -1;
            S.stepWasHeld = true;
            if (S.trackPadMode[S.activeTrack] === PAD_MODE_DRUM) {
                /* ⭑ A HOLD NEVER CREATES (spec §2, Josh 2026-09-02): an empty
                 * drum step held past the threshold stays empty — heldStepNotes
                 * stays [], the knobs read `--`. A velocity-zone pad pressed
                 * while it is held creates the hit (ui_input_pads). The
                 * auto-assign that used to live here is gone. */
                if (S.drumHeldReadPending) {
                    /* Occupied drum step: the press handler couldn't read the
                     * step's real vel/gate/nudge/iter/rand/ratch (get_param
                     * null in MIDI context) — read them now from tick context
                     * so inspect-only holds don't clobber velocity with the
                     * placeholder 100 at release (audit js-input-2). */
                    const t    = S.activeTrack;
                    const lane = S.activeDrumLane[t];
                    const rv = host_module_get_param('t' + t + '_l' + lane + '_step_' + S.heldStep + '_vel');
                    const rg = host_module_get_param('t' + t + '_l' + lane + '_step_' + S.heldStep + '_gate');
                    const rn = host_module_get_param('t' + t + '_l' + lane + '_step_' + S.heldStep + '_nudge');
                    const ri = host_module_get_param('t' + t + '_l' + lane + '_step_' + S.heldStep + '_iter');
                    const rr = host_module_get_param('t' + t + '_l' + lane + '_step_' + S.heldStep + '_rand');
                    const rx = host_module_get_param('t' + t + '_l' + lane + '_step_' + S.heldStep + '_ratch');
                    S.stepEditVel   = rv !== null ? parseInt(rv, 10) : S.stepEditVel;
                    S.stepEditGate  = rg !== null ? parseInt(rg, 10) : S.stepEditGate;
                    S.stepEditNudge = rn !== null ? parseInt(rn, 10) : S.stepEditNudge;
                    S.stepEditIter  = ri !== null ? parseInt(ri, 10) : S.stepEditIter;
                    S.stepEditRand  = rr !== null ? parseInt(rr, 10) : S.stepEditRand;
                    S.stepEditRatch = rx !== null ? parseInt(rx, 10) : S.stepEditRatch;
                    S.drumHeldReadPending = false;
                }
                S.screenDirty = true;
            } else if (!S.stepWasEmpty && S.heldStepNotes.length === 0) {
                /* Non-empty step — notes not yet read (get_param null at press time).
                 * Read now from tick context where get_param works. */
                const ac_h2 = effectiveClip(S.activeTrack);
                const raw_h2 = host_module_get_param('t' + S.activeTrack + '_c' + ac_h2 + '_step_' + S.heldStep + '_notes');
                S.heldStepNotes = (raw_h2 && raw_h2.trim().length > 0)
                    ? raw_h2.trim().split(' ').map(Number).filter(function(n) { return n >= 0 && n <= 127; })
                    : [];
                const rv2 = host_module_get_param('t' + S.activeTrack + '_c' + ac_h2 + '_step_' + S.heldStep + '_vel');
                const rg2 = host_module_get_param('t' + S.activeTrack + '_c' + ac_h2 + '_step_' + S.heldStep + '_gate');
                const rn2 = host_module_get_param('t' + S.activeTrack + '_c' + ac_h2 + '_step_' + S.heldStep + '_nudge');
                const ri2 = host_module_get_param('t' + S.activeTrack + '_c' + ac_h2 + '_step_' + S.heldStep + '_iter');
                const rr2 = host_module_get_param('t' + S.activeTrack + '_c' + ac_h2 + '_step_' + S.heldStep + '_rand');
                const rx2 = host_module_get_param('t' + S.activeTrack + '_c' + ac_h2 + '_step_' + S.heldStep + '_ratch');
                S.stepEditVel   = rv2 !== null ? parseInt(rv2, 10) : 100;
                S.stepEditGate  = rg2 !== null ? parseInt(rg2, 10) : 12;
                S.stepEditNudge = rn2 !== null ? parseInt(rn2, 10) : 0;
                S.stepEditIter  = ri2 !== null ? parseInt(ri2, 10) : 0;
                S.stepEditRand  = rr2 !== null ? parseInt(rr2, 10) : 0;
                S.stepEditRatch = rx2 !== null ? parseInt(rx2, 10) : 0;
                if (S.trackPadMode[S.activeTrack] === PAD_MODE_SLICER) {
                    const _xp = 't' + S.activeTrack + '_c' + ac_h2 + '_step_' + S.heldStep;
                    const _xr = host_module_get_param(_xp + '_xrev'), _xs = host_module_get_param(_xp + '_xsemi');
                    const _xa = host_module_get_param(_xp + '_xstart'), _xl = host_module_get_param(_xp + '_xlen');
                    S.stepEditXrev = _xr !== null ? (parseInt(_xr, 10) | 0) : 0;
                    S.stepEditXsemi = _xs !== null ? (parseInt(_xs, 10) | 0) : 0;
                    S.stepEditXstart = _xa !== null ? (parseInt(_xa, 10) | 0) : 0;
                    S.stepEditXlen = _xl !== null ? (parseInt(_xl, 10) | 0) || 100 : 100;
                }
                S.screenDirty = true;
            } else if (S.stepWasEmpty && S.heldStepNotes.length === 0) {
                /* ⭑ A HOLD NEVER CREATES (spec §2, Josh 2026-09-02): an empty
                 * melodic step held past the threshold stays empty. A pad
                 * pressed while it is held creates the note (ui_input_pads,
                 * the step-first chord path). The lastPlayedNote auto-assign
                 * and its "NO NOTE" fallback that lived here are gone; the tap
                 * on an empty step still places the last note (release path).
                 * Nothing to do but mark the hold as such. */
                S.screenDirty = true;
            }
            /* ⭑ Say what the jog does now (Josh, 2026-09-22: "there's no
             * indication when you're holding a step that jogging will kick you
             * right into step mode"). Only a hold that became one by TIME, and
             * only where the jog can open the page — AFTER the reads above,
             * since a melodic step's notes are only known from here. */
            if (_holdByTime && !S.stepReveal && stepRevealAvailable()) {
                showActionPopupFor(STEP_JOG_HINT_MS, 'JOG RIGHT', 'Edit step');
                S.actionPopupStepHint = true;
            }
        }

        /* Chord-first phase 2: replace notes with full chord — fires the tick AFTER phase 1.
         * Must come before phase 1 so both can't fire in the same tick and coalesce. */
        if (S.pendingChordPhase2 !== null) {
            const _cp2 = S.pendingChordPhase2;
            if (_cp2.pitches.length > 1) {
                host_module_set_param('t' + _cp2.t + '_c' + _cp2.ac + '_step_' + _cp2.step + '_set_notes',
                    _cp2.pitches.join(' '));
            }
            S.heldStepNotes = _cp2.pitches.slice();
            refreshSeqNotesIfCurrent(_cp2.t, _cp2.ac, _cp2.step);
            S.screenDirty = true;
            S.pendingChordPhase2 = null;
        }

        /* Chord-first phase 1: activate empty step with first chord pitch so _set_notes works next tick.
         * _set_notes is a no-op on empty steps, so _toggle must fire first to activate.
         * Context is self-contained — does not depend on heldStep (may fire after quick release).
         * Sets pendingChordPhase2 for the NEXT tick; phase 2 check above ensures they never coalesce. */
        if (S.pendingChordToStep !== null && S.activeBank !== 6) {
            const _cp1 = S.pendingChordToStep;
            if (_cp1.wasEmpty) {
                host_module_set_param('t' + _cp1.t + '_c' + _cp1.ac + '_step_' + _cp1.step + '_toggle',
                    _cp1.pitches[0] + ' ' + _cp1.vel);
                S.clipSteps[_cp1.t][_cp1.ac][_cp1.step] = 1;
                S.clipNonEmpty[_cp1.t][_cp1.ac] = true;
            }
            S.pendingChordPhase2 = _cp1;
            S.pendingChordToStep = null;
        }

        /* Refresh scene state cache for O(1) lookups in LED update functions */
        for (let _i = 0; _i < 16; _i++) {
            S.cachedSceneAllPlaying[_i] = sceneAllPlaying(_i);
            S.cachedSceneAllQueued[_i]  = sceneAllQueued(_i);
            S.cachedSceneAnyPlaying[_i] = sceneAnyPlaying(_i);
        }

        /* STEP RECORD ends when the transport runs, whatever started it —
         * the Play button exits in its own handler; this belt catches the
         * remote UI, Link, and any DSP-side start. */
        if (S.stepRecActive && S.playing) stepRecExit();

        /* The picker owns the whole surface: ONE painter, nothing under it
         * (see paintProjectPickerSurface). */
        if (S.projectPadPicker) {
            paintProjectPickerSurface();
        } else if (S.switchLoading) {
            /* A project LOAD owns the lights: dark from the press until the
             * handover (Josh, 2026-09-24: "Have all leds turn off immediately
             * when project load starts. Keep oled."). _pppLoad blanked them;
             * painting nothing here is what keeps them blank while it saves. */
        } else {
            /* ⭑ Button BLINKS are the LED hardware's (Josh, 2026-10-24: "do the
             * 1/4 pulse on ... any function buttons that blink"): a state that
             * holds pulses at a quarter note of dAVEBOx's LED clock (channel 9,
             * the breathe Move uses for a playing clip), between off and the
             * button's colour; the two Rec "about to happen at the bar" flashes
             * are the faster eighth BLINK (channel 13) so urgency still reads as
             * urgency. Each is written ONCE per state change (setButtonLEDAnim
             * skips a running repeat), so the rules below must choose the final
             * state for a button in one place — a plain write after an animated
             * one STOPS the animation, which is why the Shift hints are decided
             * up front here rather than painted over the ordinary colour. */
            const _shiftFlash = S.shiftHeld && !shiftClaimedByGesture();
            /* Shift+Rec = Live Merge; advertise it only while merge is idle (an
             * active merge already owns the LED with its red/green state). */
            const _recShiftHint = _shiftFlash && S.dspMergeState === 0 && !S.recordArmed;
            /* Transport LEDs */
            setButtonLED(MovePlay, S.playing ? Green : LED_OFF);
            if (isTextEntryActive()) {
                /* A keyboard is up: Rec is its push-to-talk (dictation), and
                 * nothing else Rec does can happen under it. */
                const r = dictationRecLed();
                if (r.anim) setButtonLEDAnim(MoveRec, r.from, r.color, r.anim);
                else setButtonLED(MoveRec, r.color);
            } else if (_recShiftHint) {
                setButtonLEDAnim(MoveRec, LED_OFF, Red, LED_PULSE_4TH);
            } else if (S.moveCoRunTrack >= 0) {
                /* Co-run: keep Rec dark — you can't record while a co-run target owns
                 * input, and in Move co-run Move firmware lights its own Record button
                 * (passes through under skip_led_clear). Force OFF every POLL_INTERVAL
                 * so our blanking re-asserts over that layer instead of being eaten. */
                setButtonLED(MoveRec, LED_OFF, (S.tickCount % POLL_INTERVAL) === 0);
            } else if (auRecLedState()) {
                /* An Audio track's input take: blinking while it counts in or
                 * waits for its loop, solid while it records (as a note take). */
                if (auRecLedState() === 'wait') setButtonLEDAnim(MoveRec, LED_OFF, Red, LED_BLINK_8TH);
                else setButtonLED(MoveRec, Red);
            } else if (songSqRecLed()) {
                /* Recording Session into the song: blinking while it counts
                 * in or waits for its start, solid while it records. */
                if (songSqRecLed() === 'wait') setButtonLEDAnim(MoveRec, LED_OFF, Red, LED_BLINK_8TH);
                else setButtonLED(MoveRec, Red);
            } else if (songRecording()) {
                /* Recording mutes and solos into the song. */
                setButtonLED(MoveRec, Red);
            } else if (S.stepRecActive) {
                /* Step record: solid WHITE — red belongs to live recording, and
                 * the cursor's white blink on the step row matches it. */
                setButtonLED(MoveRec, White);
            } else if (S.recordScheduledStop || S.recordPendingPage) {
                /* recordScheduledStop = waiting for end-of-page to stop; recordPendingPage =
                 * waiting for next page boundary for DSP to flip recording=1. Both blink. */
                setButtonLEDAnim(MoveRec, LED_OFF, Red, LED_BLINK_8TH);
            } else if (S.mergeNoticePending) {
                /* Live Merge NOTICE up, waiting for you to press Rec to start the
                 * count-in: flash red to draw the eye to the Record button. */
                setButtonLEDAnim(MoveRec, LED_OFF, Red, LED_BLINK_8TH);
            } else if (S.dspMergeState === 2 || S.dspMergeState === 3) {
                /* Live Merge capturing: green. */
                setButtonLED(MoveRec, Green);
            } else if (S.dspMergeState === 1) {
                /* Live Merge armed, waiting for the bar boundary: red. */
                setButtonLED(MoveRec, Red);
            } else {
                /* Idle or CAPTURED (capture ended → LED off with Play). */
                setButtonLED(MoveRec, S.recordArmed ? Red : LED_OFF);
            }
            /* Sample = its menu, always available: dim ambient (same as Capture
             * idle); red while a scene resample is recording, as Move's own. */
            setButtonLED(MoveSample, S.resampleTake ? Red : DarkGrey);
            /* Back LED: lit where a TAP is functional — backTapWouldAct mirrors
             * _backTap (a dialog / menu / sound mode's screens / a bank page on
             * screen / an alt to flip back / the perf lock); off at the home
             * screens where a tap is a no-op. Dark during co-run — Back is ceded
             * to the peer there and never reaches us. */
            setButtonLED(MoveBack,
                (S.moveCoRunTrack < 0 && backTapWouldAct())
                    ? White : LED_OFF);
            /* Loop LED: flash White at 1/8 rate while Perf Mode view is locked (Session
             * View only) or drum repeat latched; VividYellow for latch mode; dim available
             * indicator (16) otherwise (always functional in both views). */
            {
                let loopColor = LED_OFF;
                const _lt = S.activeTrack;
                const _rptLatched = S.drumRepeatLatched[_lt] || S.drumRepeat2LatchedLanes[_lt].size > 0;
                /* TARP-latched indicator: when the active track has ARP IN on +
                 * latched with notes in the buffer, blink the Loop button at the
                 * arp's step-fire rate in the track color. fire_count is a DSP
                 * monotonic counter — parity drives a 50% duty cycle synced to
                 * each fired note. Gated to melodic tracks (TARP doesn't run on
                 * drum) and yields to perfViewLocked / drum-rpt latch above. */
                let _tarpBlinkActive = false;
                let _tarpBlinkOn = false;
                if (!(S.sessionView && S.perfViewLocked) && !_rptLatched) {
                    /* The ARP IN bank's mirror, not a read: Style (0 = off,
                     * which is how the DSP derives tarp_on) and Latch. */
                    const _ab = S.trackPadMode[_lt] !== PAD_MODE_DRUM && S.bankParams[_lt] && S.bankParams[_lt][5];
                    if (_ab && (_ab[0] | 0) !== 0 && (_ab[7] | 0) !== 0) {
                        const _fc = parseInt(host_module_get_param('t' + _lt + '_tarp_fc'), 10) || 0;
                        _tarpBlinkActive = true;
                        _tarpBlinkOn = (_fc % 2) === 0;
                    }
                }
                let loopAnim = 0;
                if (_shiftFlash && S.sessionView) {
                    loopColor = 16; loopAnim = LED_PULSE_4TH;      /* the Shift hint */
                } else if (S.songView) {
                    loopColor = songLoopButtonColor();       /* the song's loop: blinking while on */
                } else if (S.sessionView && S.perfViewLocked) {
                    loopColor = White; loopAnim = LED_PULSE_4TH;
                } else if (S.loopLatched && !S.sessionView) {
                    /* the latched Loop view pulses as Session View's locked
                     * Perf Mode does: tap Loop to close (Josh, 2026-10-01) */
                    loopColor = White; loopAnim = LED_PULSE_4TH;
                } else if (_rptLatched) {
                    loopColor = White; loopAnim = LED_PULSE_4TH;
                } else if (_tarpBlinkActive) {
                    loopColor = _tarpBlinkOn ? trackColor(_lt) : LED_OFF;
                } else if (S.sessionView && S.perfLatchMode) {
                    loopColor = VividYellow;
                } else {
                    /* Loop's LED renders palette colors brighter than Delete/Copy;
                     * scratch index 60 is a custom-RGB dim grey set in drainLedInit
                     * so Loop's ambient visually matches Delete/Copy at idx 16. */
                    loopColor = 60;
                }
                if (loopAnim) setButtonLEDAnim(MoveLoop, LED_OFF, loopColor, loopAnim);
                else setButtonLED(MoveLoop, loopColor);
            }
            /* Capture: blink White only when a tap would actually commit buffered
             * input (S.captureArmed — playing, or stopped in an empty session), dim
             * ambient otherwise. Blinking on stopped+non-empty (a no-op) misled. */
            if (S.captureArmed) setButtonLEDAnim(MoveCapture, LED_OFF, White, LED_PULSE_4TH);
            else setButtonLED(MoveCapture, DarkGrey);
            {
                const _muted      = S.trackMuted[S.activeTrack];
                const _soloed     = S.trackSoloed[S.activeTrack];
                if (_shiftFlash && !S.sessionView) setButtonLEDAnim(MoveMute, LED_OFF, 16, LED_PULSE_4TH);  /* the Shift hint */
                else if (_muted)                   setButtonLED(MoveMute, 124);
                else if (_soloed)                  setButtonLEDAnim(MoveMute, LED_OFF, 124, LED_PULSE_4TH);
                else                               setButtonLED(MoveMute, 16);
            }
            /* Contextual button LEDs: dim available indicator (16) on actionable buttons. */
            setButtonLED(MoveShift,       16);
            /* Session/Track view button. In Schwung co-run the CC 50 press AND its
             * LED are owned by the Schwung chain editor (Menu opens master/send FX,
             * editor paints it white via its LED queue) — NOT a dAVEBOx exit. We
             * can't win that LED (the editor's queue flush lands after us each
             * frame), so just paint White to agree rather than fight. In Move co-run
             * the button is disabled + dark; force OFF to override Move firmware.
             * Global Menu / Tap Tempo keep the blink (no competing LED layer). */
            if (S.moveCoRunTrack >= 0) {
                /* Move co-run: steady, like everywhere else (Josh, 2026-09-30:
                 * "note/session shouldnt' flash in move instrument co-run. it did
                 * that before b/c that was the only way to exit. now that we have
                 * the standard back gesture, we don't need it."). Still FORCED
                 * every POLL_INTERVAL: Move firmware writes this LED through. */
                setButtonLED(MoveNoteSession, 16, (S.tickCount % POLL_INTERVAL) === 0);
            } else if (S.globalMenuOpen) {
                /* Menu open: steady-lit (no blink) — Back exits the menu now, so the
                 * button doesn't need to flash to advertise itself as the exit. */
                setButtonLED(MoveNoteSession, White);
            } else if (S.tapTempoOpen || _shiftFlash) {
                /* the exit hint with Tap Tempo open, or the Shift hint */
                setButtonLEDAnim(MoveNoteSession, LED_OFF, 16, LED_PULSE_4TH);
            } else {
                /* song mode: lit full (Josh, 2026-12-02 — the mode light; the
                 * button is white-only, so brightness, not the song's green) */
                setButtonLED(MoveNoteSession, songFrameOn() ? White : 16);
            }
            if (_shiftFlash) {
                setButtonLEDAnim(MoveUndo, LED_OFF, 16, LED_PULSE_4TH);
                setButtonLEDAnim(MoveCopy, LED_OFF, 16, LED_PULSE_4TH);
            } else {
                setButtonLED(MoveUndo,    16);
                setButtonLED(MoveCopy,    16);
            }
            setButtonLED(MoveDelete,      16);
            setButtonLED(MoveUp,          16);
            setButtonLED(MoveDown,        16);
            setButtonLED(MoveLeft,  S.sessionView && !S.songView ? LED_OFF : 16);
            setButtonLED(MoveRight, S.sessionView && !S.songView ? LED_OFF : 16);
            /* The Shift hints (buttons with a Shift-modified function pulse
             * 16 while Shift is held — Note/Session, Undo, Copy, Rec, and Loop in
             * Session View / Mute in Track View) are decided INSIDE each button's
             * rule above, via `_shiftFlash`, never painted over it afterwards.
             * ⭑ Not while another gesture owns Shift — Capture's snapshot layer
             * above all (Josh, 2026-09-10). Advertising the general shortcuts over
             * a gesture that does not use them is a promise the press will break. */

            if (S.sessionView) {
                updateSessionLEDs();
                if (S.loopHeld || S.perfViewLocked) updatePerfModeLEDs();
                else updateSceneMapLEDs();
                /* Scene-merge count-in flash overrides the scene grid for the lead-in bar. */
                if (S.mergeCountingIn && S.countInQuarterMs > 0) {
                    const elapsed  = S.clockMs - S.countInBeatStartMs;
                    const flashOn  = (elapsed % S.countInQuarterMs) < (S.countInQuarterMs / 8);
                    const flashClr = flashOn ? White : LED_OFF;
                    for (let _i = 0; _i < 16; _i++) setLED(16 + _i, flashClr);
                }
            } else {
                updateStepLEDs();
                /* Count-in flash: blink all step buttons white at quarter-note rate
                 * (recording count-in, or a Track-View solo-merge count-in). */
                if (((S.recordArmed && S.recordCountingIn) || S.mergeCountingIn) && S.countInQuarterMs > 0) {
                    const elapsed  = S.clockMs - S.countInBeatStartMs;
                    const flashOn  = (elapsed % S.countInQuarterMs) < (S.countInQuarterMs / 8);
                    const flashClr = flashOn ? White : LED_OFF;
                    for (let _i = 0; _i < 16; _i++) setLED(16 + _i, flashClr);
                }
            }
            updateTrackLEDs();
        }

        /* Session overview blink: mark dirty when animation state toggles */
        if (S.sessionOverlayHeld) {
            const blinkOn = S.flashEighth;
            if (blinkOn !== S.lastBlinkOn) { S.lastBlinkOn = blinkOn; S.screenDirty = true; }
        } else {
            S.lastBlinkOn = null;
        }

        /* Solo blink: mark dirty when blink toggles and any track is soloed */
        if (S.trackSoloed.some(function(s) { return s; })) {
            const _sb = Math.floor(S.clockMs / 220) % 2;
            if (_sb !== S.lastSoloBlink) { S.lastSoloBlink = _sb; S.screenDirty = true; }
        } else {
            S.lastSoloBlink = null;
        }

        /* A latched Loop view is Track View's own screen: anything that takes
         * the screen over (Session, a menu, sound mode, the Arp Steps overlay,
         * a browser or picker) closes it rather than leave the step buttons
         * editing the loop underneath. */
        if (S.loopLatched && !S.loopHeld &&
                (S.sessionView || S.stepIntervalMode || S.globalMenuOpen || soundActive() ||
                 S.moveCoRunTrack >= 0 || S.projectPadPicker || S.stepRecActive ||
                 S.daveBox || S.snapshotPicker || S.templateManager || miActive())) {
            endLoopLatch();
            invalidateLEDCache();
        }

        /* Loop jog OOB view: revert to pages view after ~500ms of inactivity */
        if (S.loopJogActive && loopViewActive() && S.loopJogLastTick !== undefined) {
            if ((S.clockMs - S.loopJogLastTick) > 750) {
                S.loopJogActive = false;
                S.screenDirty = true;
            }
        }

        /* Dave Box scan: the album's vertical pan is tick-driven, like the
         * blink below — the draw path only paints what the tick advanced. */
        if (S.daveBox) daveBoxTick();

        /* Import MIDI (K8 of the CLIP / DRUM LANE card): opened HERE, because
         * opening lists a folder; then its read, preview clock and write. It
         * closes itself when the track changes or session view takes over. */
        if (S.pendingMidiImportOpen >= 0) {
            const _mt = S.pendingMidiImportOpen;
            S.pendingMidiImportOpen = -1;
            if (_mt === S.activeTrack && !S.sessionView) { miOpen(_mt); S.screenDirty = true; }
        }
        if (S.pendingGrooveMakeOpen) {
            S.pendingGrooveMakeOpen = false;
            miOpenGroove();
            S.screenDirty = true;
        }
        miTick();

        /* AUDIO: the sample chooser opens here (it lists a folder); its
         * audition clock; the active Audio clip's reads; the screens close
         * when the track changes or Session View takes over. */
        if (S.pendingAudioChooser) {
            const _ac = S.pendingAudioChooser;
            S.pendingAudioChooser = null;
            if (_ac.t === S.activeTrack && !S.sessionView) openAudioChooser(_ac.t, _ac.c);
        }
        /* ...except the REMOVE SAMPLE question Delete + clip asks (askClearAudioClip):
         * it is asked FROM Session View, about any track's clip, and closes itself */
        if (S.auChooser && !(S.auChooser.askNone && S.auChooser.askNone.only) &&
            (S.auChooser.t !== S.activeTrack || S.sessionView)) closeAudioChooser();
        if (S.auPanel && (S.auPanel.t !== S.activeTrack || S.sessionView || !isSampledTrack(S.auPanel.t))) closeAudioPanel();
        if (S.auEditor && !S.auPanel) closeAudioEditor();
        auEditorFollowClip();
        audioChooserTick();
        auTick();
        /* -> Audio with the clips resampled first (ui_audio_convert). */
        if (S.pendingAuConvertStart >= 0) {
            const _ct = S.pendingAuConvertStart;
            S.pendingAuConvertStart = -1;
            if (!S.playing) auConvertStart(_ct);
            else showMenuInfo('Stop playback', 'to change the', 'track type.');
        }
        auConvertTick();
        projectConvertTick();            /* a project changing mode (ui_project_convert) */
        songBakeTick();                  /* a Merge's Audio regions rendered (ui_song_bake) */
        if (S.pendingAuKit) {
            const _k = S.pendingAuKit;
            S.pendingAuKit = null;
            auConvertToKit(_k.t, _k.c);
        }
        auKitTick();                     /* a kit's bake in flight: its preset once it is in */
        if (S.pendingGrooveMenuReturn) {
            S.pendingGrooveMenuReturn = false;
            if (!miActive()) openGlobalMenuAt('Groove');
        }
        if (miAnimating()) S.screenDirty = true;

        /* ALL LANES blink: mark dirty when "ALL" blink toggles (bank header + loop-held overlay) */
        if (S.activeBank === 7 && S.trackPadMode[S.activeTrack] === PAD_MODE_DRUM) {
            const _ab = Math.floor(S.clockMs / 220) % 2;
            if (_ab !== S.lastAllLanesBlink) { S.lastAllLanesBlink = _ab; S.screenDirty = true; }
        } else {
            S.lastAllLanesBlink = null;
        }
    }
    /* Flush buffered recording events — one batched set_param per tick to survive coalescing.
     * Note-ons take priority; note-offs wait until the next tick if both are pending.
     * Ext-origin entries (external cable-2 MIDI) carry a PER-NOTE 'e' marker in the
     * payload ("e64 100"): the DSP handlers use slot-if-active-else-fallback for
     * ext notes (non-Move ext never reaches on_midi, so no press slot exists) while
     * plain pad notes keep the slot requirement. A batch can mix pad + ext. */
    if (S.recordArmed && !S.recordCountingIn) {
        if (S._recNoteOns.length > 0) {
            const rt   = S._recNoteOns[0].rt;
            const pairs = S._recNoteOns.map(function(n) { return (n.ext ? 'e' : '') + n.pitch + ' ' + n.vel; }).join(' ');
            host_module_set_param('t' + rt + '_record_note_on', pairs);
            S._recNoteOns.length = 0;
        } else if (_drumRecNoteOns.length > 0) {
            /* Batch all queued drum note-ons (same recordArmedTrack) into one
             * payload so a chord-press lands in DSP in a single audio buffer
             * rather than trickling out one-per-tick. */
            const rt = _drumRecNoteOns[0].track;
            const pairs = _drumRecNoteOns.map(function(n) { return (n.ext ? 'e' : '') + n.laneNote + ' ' + n.vel; }).join(' ');
            host_module_set_param('t' + rt + '_drum_record_note_on', pairs);
            _drumRecNoteOns.length = 0;
        } else if (S._recNoteOffs.length > 0) {
            const rt     = S._recNoteOffs[0].rt;
            const pitches = S._recNoteOffs.map(function(n) { return (n.ext ? 'e' : '') + n.pitch; }).join(' ');
            host_module_set_param('t' + rt + '_record_note_off', pitches);
            S._recNoteOffs.length = 0;
        } else if (_drumRecNoteOffs.length > 0) {
            const rt = _drumRecNoteOffs[0].track;
            const pitches = _drumRecNoteOffs.map(function(n) { return (n.ext ? 'e' : '') + n.laneNote; }).join(' ');
            host_module_set_param('t' + rt + '_drum_record_note_off', pitches);
            _drumRecNoteOffs.length = 0;
        } else if (S.pendingPrerollGate !== null) {
            const pg = S.pendingPrerollGate;
            S.pendingPrerollGate = null;
            /* Write to the first step of the loop window — playback starts at loop_start,
             * not at absolute step 0. */
            if (pg.isDrum) {
                const _ls = S.drumLaneLoopStart[pg.track] | 0;
                host_module_set_param('t' + pg.track + '_l' + pg.lane + '_step_' + _ls + '_gate', String(pg.gate));
            } else {
                const _ls = S.clipLoopStart[pg.track][pg.clip] | 0;
                host_module_set_param('t' + pg.track + '_c' + pg.clip + '_step_' + _ls + '_gate', String(pg.gate));
            }
        /* ⭑ THE MELODIC PREROLL PATH WAS HERE, AND IT WAS DEAD (deleted 2026-09-10).
         * `S.pendingPrerollNotes` and `S.pendingPrerollToggleQueue` were read
         * here, cleared in three places and mutated on release — but NOTHING in
         * ui/ ever pushed to them, and `git log -S` finds no push in the repo's
         * whole history. They are vestigial: melodic count-in presses go
         * through `recordNoteOn` (ui_input_pads), which queues into
         * `_recNoteOns` REGARDLESS of count-in state and flushes the moment
         * the count-in ends (see the batched flush above), with the DSP's own
         * on_midi preroll filter keeping the final eighth. The DRUM path below
         * is the one that still uses a JS preroll queue, because drum lanes
         * take a different route.
         * ⚠ Kept as a comment because the dead code READ as the live melodic
         * path and was reported as "melodic presses are dropped" on the
         * strength of having no writer — it took reading recordNoteOn to see
         * that another mechanism owns it. */
        } else if (S.pendingPrerollNote !== null && S.playing) {
            const pr = S.pendingPrerollNote;
            const _prLive = S.liveActiveNotes.has(pr.laneNote);
            if (pr.isDrum) {
                /* ⚠ The lane's step size, for the gate cap below. The 09-02 ms
                 * rework (7329e30e) deleted this declaration with the tick-count
                 * wait it also fed, and left the use: from then until
                 * 2026-09-11 a drum pad hit in the tail of a count-in threw here
                 * — AFTER the note was taken off the queue, so it was simply
                 * lost. Found by tools/check_undeclared.mjs. */
                const tps = S.drumLaneTPS[pr.track] || 24;
                const elapsed = S.clockMs - S.transportStartMs;
                /* Wait for note released AND one step elapsed (skip first loop pass to avoid double-trigger) */
                if (!_prLive && elapsed >= 15000 / Math.max(20, S.bpm || 120)) {
                    S.pendingPrerollNote = null;
                    const _ls = S.drumLaneLoopStart[pr.track] | 0;
                    if (S.drumLaneSteps[pr.track][pr.lane][_ls] === '0') {
                        const gate = prerollGateTicks(S.transportStartMs - pr.countInStart,
                                                      (pr.releasedAtMs || S.clockMs) - pr.pressedAtMs,
                                                      tps * 16);
                        host_module_set_param('t' + pr.track + '_l' + pr.lane + '_step_' + _ls + '_toggle', String(pr.vel));
                        S.pendingPrerollGate = { isDrum: true, track: pr.track, lane: pr.lane, gate };
                        S.drumLaneSteps[pr.track][pr.lane][_ls] = '1';
                        S.drumLaneHasNotes[pr.track][pr.lane] = true;
                        invalidateLEDCache();
                        forceRedraw();
                    }
                }
            }
        } else {
            /* No note event this tick — safe to send a length set_param without coalescing. */
            const _art = S.recordArmedTrack >= 0 ? S.recordArmedTrack : S.activeTrack;
            const _arac = S.trackActiveClip[_art];
            const _arDrum = S.trackPadMode[_art] === PAD_MODE_DRUM;
            if (S.pendingScheduledDisarm) {
                /* Tick 2: send tN_recording=0 alone (length was locked last tick) */
                S.pendingScheduledDisarm = false;
                disarmRecord();
            } else if (S.recordScheduledStop) {
                /* Tick 1: lock clip length; disarm deferred to next tick.
                 * recordStopNow (punch-out) fires the lock on THIS tick; the
                 * page-boundary wait remains for any path still scheduling. */
                const _sStp = _arDrum ? S.drumCurrentStep[_art] : S.trackCurrentStep[_art];
                if (S.recordStopNow || (_sStp >= 0 && _sStp >= S.recordScheduledStopTarget - 1)) {
                    S.recordStopNow = false;
                    const _lockLen = S.recordScheduledStopTarget;
                    if (_arDrum) {
                        S.drumLaneLength[_art] = _lockLen;
                        host_module_set_param('t' + _art + '_all_lanes_length', String(_lockLen));
                    } else {
                        S.clipLength[_art][_arac] = _lockLen;
                        host_module_set_param('t' + _art + '_c' + _arac + '_length', String(_lockLen));
                    }
                    S.clipAdaptiveMode[_art][_arac] = false;
                    S.recordScheduledStop           = false;
                    S.recordScheduledStopTarget     = -1;
                    S.pendingScheduledDisarm        = true;
                }
            } else if (S.clipAdaptiveMode[_art][_arac]) {
                /* Adaptive extend: grow clip by one page when approaching boundary */
                if (_arDrum) {
                    const _adCur = S.drumLaneLength[_art];
                    const _adStp = S.drumCurrentStep[_art];
                    if (_adStp >= 0 && _adCur > 0 && _adCur < 256 && _adStp >= _adCur - 4) {
                        const _adNew = _adCur + 16;
                        S.drumLaneLength[_art] = _adNew;
                        host_module_set_param('t' + _art + '_all_lanes_length', String(_adNew));
                    }
                } else {
                    const _adCur = S.clipLength[_art][_arac];
                    const _adStp = S.trackCurrentStep[_art];
                    if (_adStp >= 0 && _adCur > 0 && _adCur < 256 && _adStp >= _adCur - 4) {
                        const _adNew = _adCur + 16;
                        S.clipLength[_art][_arac] = _adNew;
                        host_module_set_param('t' + _art + '_c' + _arac + '_length', String(_adNew));
                    }
                }
            }
        }
    }

    /* Suspend save: fires last so no subsequent set_param can overwrite it.
     * Quit/Shift+Back use the else-if branches below so the exit/hide call
     * only runs on a tick AFTER the save set_param has reached DSP — same-tick
     * exit would tear the module down before the buffer processes the save. */
    if (S.pendingStopBeforeSave) {
        /* A project switch while playing: the stop takes this tick alone so
         * the save below cannot coalesce it (same buffer = last write wins);
         * the save then fires next tick, the switch the tick after. */
        S.pendingStopBeforeSave = false;
        host_module_set_param('transport', 'stop');
        S.playing = false;
    } else if (S.pendingSuspendSave) {
        S.pendingSuspendSave = false;
        host_module_set_param('save', '1');
    } else if (S.pendingProjectLostLock) {
        /* Ruling ② (Josh, 2026-09-20): the project went out from under a live session, the
         * branch above sent its last `save=1` on the previous tick, and the DSP
         * has had a whole buffer to write it. NOW the session may lock. Placed
         * here, as a sibling rather than inside checkProjectOpened, for the same
         * reason pendingExitAfterSave is: the lock sets awaiting_select, and
         * seq8_save_state refuses under it — do it in the same tick as the save
         * and the write the detour exists for is dropped. */
        lockAfterProjectLost();
    } else if (S.pendingExitAfterSave) {
        S.pendingExitAfterSave = false;
        removeFlagsWrap();
        S.ledInitComplete = false;
        invalidateLEDCache();
        clearAllLEDs();
        for (let _i = 0; _i < 4; _i++) setButtonLED(40 + _i, LED_OFF);
        /* Standalone session: dAVEBOx IS the session, so quitting hands the
         * device back to stock Schwung instead of unloading us onto an empty
         * shadow UI. The script only stops the dAVEBOx host — its launcher is
         * waiting on that and owns the restore, so we must NOT also try to
         * bring anything back.
         *
         * The teardown cmd itself fires from the farewell countdown at the
         * top of tick, not here: the EXITING frame and the LED clear above
         * need at least one flushed SPI frame ahead of the stack dying, and
         * the freeze keeps every later tick stage from repainting them. */
        S.exitFarewell = 8;
        S.screenDirty = true;
        return;
    } else if (S.pendingProjectRelaunch !== null) {
        /* The RELAUNCH route, reached only from Retry after a load Move did
         * not confirm (forceRelaunchNextLoad). A new project no longer comes
         * here: it sits behind a slot like any other and loads through the
         * normal switch below.
         *
         * project-cmd `switch` writes relaunch_song_index + relaunch_requested
         * and TERMs Move; the launcher's supervisor applies the index after Move
         * has exited and runs it again, which is the only path that makes Move
         * re-read the set list. Same one-tick-after-the-save shape as the
         * actuator switch below. */
        const _prl = S.pendingProjectRelaunch;
        S.pendingProjectRelaunch = null;
        if (S.switchLoading) S.switchLoading.stage = S.switchLoading.crossing ? 'Restarting dAVEBOx' : 'Restarting Move';
        host_system_cmd('sh /data/UserData/daveboxSA/scripts/project-cmd.sh switch ' + _prl);
        return;
    } else if (S.pendingProjectSwitch !== null) {
        /* Pad-picker project switch, one tick after the deferred save. The
         * host gate runs as a HEADLESS ACTUATOR: arm with the pad pre-queued,
         * park ourselves; the shim walks Move through its overview behind
         * the "Loading" screen and the selection RESUMES us (set-UUID reload
         * = the switch). */
        const _psw = S.pendingProjectSwitch;
        S.pendingProjectSwitch = null;
        /* ⭐⭐ DECIDE THE SLOT HERE, one step before the press.
         *
         * `switch-slot` re-points the IDLE slot at the project, reads the link
         * back, and answers with the slot to press. It is asked NOW rather
         * than at the pick because which slot is idle depends on where the
         * live project sits, and that is a fact about this moment.
         *
         * ⚠⚠ ON A REFUSAL WE DO NOT PRESS. A re-point that did not land leaves
         * the slot on its PREVIOUS project — and pressing it would still make
         * Move change set, still log, and log the slot we pressed, so
         * confirmation would pass and the wrong project would be reported
         * open. That is the failure this whole rewrite exists to remove, so
         * the one thing we must never do is press anyway. */
        const _sw = prepareSlotFor(_psw.uuid);
        if (!_sw) {
            console.log('project switch: could not prepare a slot for ' + _psw.uuid +
                        ' — NOT pressing');
            S.pendingProjectSwitch = null;
            S.switchLoading = null;
            /* The song broke after the picker listed it: say so, specifically. */
            if (slotRefusedUnreadable()) { reopenPickerRefusingUnreadable(slotRefusedUnreadable()); return; }
            showActionPopup('COULD NOT', 'OPEN');
            openProjectPadPicker();
            return;
        }
        /* The request names the SLOT, because that is what Move logs. */
        requestSetForSlot(_psw, _sw.slot_uuid, _sw.slot);
        removeFlagsWrap();
        S.ledInitComplete = false;
        invalidateLEDCache();
        clearAllLEDs();
        for (let _i = 0; _i < 4; _i++) setButtonLED(40 + _i, LED_OFF);
        /* Open the handoff window BEFORE arming: our own tick keeps running
         * while parked (`suspend_keeps_js`), so the SELECT-BEFORE-LOAD watchdog
         * gets a look in as soon as the next tick, and mid-handoff it would
         * read this as a dead end and re-arm the picker over the resume. */
        S.selectHandoffUntil = nowMs() + SELECT_HANDOFF_MS;
        /* The LAST frame we draw before the host takes over, and the one it
         * keeps on screen while Move switches sets (a headless run draws
         * nothing of its own — shadow_ui.js drawSelectPhase). */
        drawLoadingScreen((S.switchLoading && S.switchLoading.name) || _psw.name || '', 'Loading set');
        S.switchLoading = null;
        shadow_select_arm(_sw.slot);
        host_suspend_overtake();
        return;
    } else if (S.pendingHideAfterSave) {
        S.pendingHideAfterSave = false;
        removeFlagsWrap();
        S.ledInitComplete = false;
        invalidateLEDCache();
        clearAllLEDs();
        for (let _i = 0; _i < 4; _i++) setButtonLED(40 + _i, LED_OFF);
        host_hide_module();
    } else if (S.pendingSuspendManaged) {
        /* Self-managed Back suspend (tap-at-home / hold-anywhere). Same teardown
         * as the hide path, but calls host_suspend_overtake() so the host
         * parks us keeping JS in memory. */
        S.pendingSuspendManaged = false;
        removeFlagsWrap();
        S.ledInitComplete = false;
        invalidateLEDCache();
        clearAllLEDs();
        for (let _i = 0; _i < 4; _i++) setButtonLED(40 + _i, LED_OFF);
        host_suspend_overtake();
    } else if (S.pendingSnapshotCopy) {
        const _sc = S.pendingSnapshotCopy, _landed = saveLanded(_sc);
        if (_landed !== null) {
            S.pendingSnapshotCopy = null;
            const _ok = _landed && commitSnapshot(S.currentSetUuid, _sc.id, _sc.label);
            if (!_landed) noteWriteFailed('snapshot: the save before it', _sc.id);
            if (_sc.done) _sc.done(_ok);
        }
    } else if (S.pendingTemplateSet) {
        /* A template save copies the same file, so it waits for the same save
         * (ui_template.mjs). */
        const _landed = saveLanded(S.pendingTemplateSet);
        if (_landed === false) { S.pendingTemplateSet = null; noteWriteFailed('template: the save before it', ''); }
        else if (_landed) runTemplateSet();
    }

    /* (The orphan-prune branch that lived here is GONE — Phase C of the
     * state-co-location plan. Both state halves live inside the set dir now,
     * so an orphan cannot exist and there is nothing left to sweep.) */

    /* Drive the alt-mode arrow flash: repaint on each blink-phase edge so the
     * down-arrow animates even when the UI is otherwise idle. Covers both altMode
     * (most alt banks) and stepIntervalMode (Arp Steps overlay on melodic 4/5). */
    if (altIndicatorActive(S.activeTrack, S.activeBank) ||
            (!S.sessionView && S.trackPadMode[S.activeTrack] === PAD_MODE_CONDUCT)) {
        const _ph = Math.floor(S.clockMs / 220) % 2;
        if (_ph !== S._altBlinkPhase) { S._altBlinkPhase = _ph; S.screenDirty = true; }
    }
    /* The held-note indicator follows every press and release, whichever
     * path it came by (pads, external MIDI, octave shift clearing the set). */
    if (heldIndicatorChanged()) S.screenDirty = true;
    if (S.screenDirty && !isSuspended) { S.screenDirty = false; drawUI(); }

};
