/* ui_input_cc.mjs
 * CC input family: jog wheel, top-row buttons, transport, side (track) buttons,
 * step-edit CC handling, knob-bank CC input, plus the shared knob-acceleration
 * helper and view-switch cleanup. Imports _resolveLoopGesture from
 * ui_input_pads (its sibling family, extracted first) — hence last.
 * Extracted from ui.js (Phase 5b, increment 7 of the modularity refactor).
 */

import { songEnter, songReturn, songLeave, songOnCC, songOnPlay, songOnRec, songModalUp, songCloseOpen, songBackChord, songOwnsClick, songUndoRefused,
         songClipEdPlay, songClipEdExit, songClipEdUp, songClipEdAssign, songClipEdSidesOff,
         songSessionAsk, songPasteAsk, rowSlots, songSqPress } from './ui_song.mjs';
import { inputBankKnob, inputBankReset } from './ui_audio_input.mjs';
import { auRecPress } from './ui_audio_rec.mjs';
import {
    MoveShift, MoveBack, MovePlay, MoveLeft, MoveRight, MoveUp, MoveDown,
    MoveMute, MoveDelete, Red
} from '/data/UserData/schwung/shared/constants.mjs';
import {
    setLED, setButtonLED, decodeDelta
} from '/data/UserData/schwung/shared/input_filter.mjs';
import {
    handleMenuInput
} from '/data/UserData/schwung/shared/menu_nav.mjs';
import {
    MoveNoteSession, MoveUndo, MoveLoop, MoveCopy, MoveRec,
    MoveCapture, MoveSample, MoveMainKnob, MoveMainTouch, MoveMainButton,
    LED_OFF, NUM_TRACKS, NUM_CLIPS,
    TRACK_PAD_BASE, TPS_VALUES,
    BANKS, knobMetaFor, PAD_MODE_DRUM, PAD_MODE_CONDUCT, PAD_MODE_AUDIO,
    BANK_RESPONDER, BANK_OCTAVE, BANK_WHEN, BANK_SOUND, BANK_STEP, BANK_MACROS, BANK_AUTOMATION, BANK_CHORD, BANK_CONFIG, LGTO_KNOB,
    CROP_KNOB, ALL_LANES_CROP_KNOB, IMPORT_KNOB, arpStepsBank, LOOP_NOT_AT_1_MS, isSoundBank, STEP_REVEAL_DEBOUNCE_MS,
    TICK_HZ, STEP_ITER_LIST, JOG_HOLD_MAP_MS,
    fmtRes, fmtDiq, fmtPlayDir, fmtLen, fmtGateMod, fmtDly,
    fmtArpStyle, fmtArpRate, fmtArpSteps, fmtArpOct, fmtBool } from './ui_constants.mjs';
import { chordEditSlot, chordSlotKnob, chordSlotReset } from './ui_chord_pads.mjs';
import { padModeBankKnob, padModeKnobDeliberate, customCardSlot, customCardKnob, customCardReset, shiftOctaveZoneB } from './ui_pad_mode.mjs';
import { bakeNeedsPrint, printStart, printModalCC } from './ui_print.mjs';
import { customLayoutOn, customEditTarget, customChordTranspose, customChordOctaveStep, revoiceIfSounding } from './ui_custom_chords.mjs';
import { triggerFire } from './ui_trigger.mjs';
import { S, conductorTrackIdx, armBankDisplay, standDownBankDisplay,
         markJsUndoPatch, stepRevealAvailable, loopViewActive, endLoopLatch, knobAltOn } from './ui_state.mjs';
import { nowMs } from './ui_clock.mjs';
import { SLOT_LEVEL_STEP, SLOT_LEVEL_MAX, SESS_KNOB_KEYS, SESS_KNOB_DEFAULTS,
         SESS_KNOB_MODES, SESS_EQ_MODE0, SESS_EQ_PAGES, SESS_COMP_MODE, sessModeIsEq, sessLevelReal, sessLevelStore, SWEEP_UNITS, engineVolBlock, faderStep, faderWire,
         PAGE_KNOB, pageFloatStep, pageIntDetents } from './ui_engine.mjs';
import { scaleNudgeNote, stepEntryVelocity,
         bankCycleForMode, bankListForMode, bankIsDoor, bankPadMapCellAt, bankPadMapActionAt, bankMapCellForPad, bankMapTrackForStep, bankMapModuleAt, SESS_PAD_MAP, bankDisplayName, clipHasContent } from './ui_pure.mjs';
import { saveState, writeSidecar, doClearSession, showActionPopup,
         showActionPopupFor, showActionPopupGauge } from './ui_persistence.mjs';
import {
    openSaveSnapshot, closeSnapshotPicker,
    snapshotPickerRotate, snapshotPickerClick,
    closeTemplateManager, templateManagerRotate, templateManagerClick, templateManagerBack,
    showMenuInfo, closeConvertConfirm,
    closeProjectPadPicker, projectPadPickerModifiers,
    projectPadPickerClick, projectPadPickerRotate, projectPadPickerBack,
    openGlobalEnumPick, closeGlobalEnumPick, globalEnumPickable
} from './ui_dialogs.mjs';
import { trackClipHasContent, sessionHasAnyContent } from './ui_scene.mjs';
import { computePadNoteMap, syncDrumLaneSteps, syncDrumLanesMeta,
    setDrumLanePage } from './ui_drummodel.mjs';
import { effectiveClip, forceRedraw, invalidateLEDCache,
    bankHasAltParams, clearAllLEDs, removeFlagsWrap, sendPerfMods } from './ui_leds.mjs';
import { exitMoveNativeCoRun, enterMoveNativeCoRun, exitMoveSettingsCoRun, coRunMapScreen } from './ui_corun.mjs';
import { autoBankClick, autoBankJog, autoBankBack, autoBankDeleteClick, autoBankReset, autoBankMenuOpen, autoMenuUp,
         autoBankJumpTarget, autoBankRestoreMenu, autoCyclePageStep,
         autoLanePinJump, autoLanePinClear, laneHome } from './ui_automation_bank.mjs';
import { automationParamEdit, automationCaptureCommit, automationCaptureCommitAfterNotes,
         automationCaptureClear, automationClearBanksQueued, automationShiftTap,
         automationNoteListChangedElsewhere } from './ui_automation.mjs';
import { sessStripTargets, engineLoadedModule, engineModuleName, slotIndex,
         moveBusForChannel, moveBusPrefix } from './ui_engine.mjs';
import { moduleIdOf } from './ui_discover.mjs';
import { CLIP_HID0, BANK_MAP_TRACK_POPUP_MS, SEQ_PAGE_POPUP_MS, seqAutoTargetForKnob, SEQ_AUTO_TARGETS, AU_AUTO_BANK, auAutoBank, midiTargetIsMidi, DEFAULT_TRACK_OCTAVE, BANK_REMIX, BANK_INPUT } from './ui_constants.mjs';
import { bankKnobLockTurn, performTypeChange, cancelTypeChange,
         performModuleChange, cancelModuleChange, soundJumpToParam, soundOpenModule, instrPickResume } from './ui_sound.mjs';
import { auPurgeRun, closeAudioChooser, askClearAudioClip } from './ui_audio_chooser.mjs';
import { isSampledTrack, isAudioTrack, isSlicerTrack, audioSliceMode, auClipOf, auClipBankKnob, auClipReset, auAltBit, knobAltOnTrack, auSetLayout, auSetPage, AU_NOTE_BASE, AU_EVEN_MAX, auInfo, rmxBankKnob, rmxApplyPreset, rmxBankReset, auPageFields } from './ui_audio.mjs';

/* AUDIO's CLIP bank (Slice mode) mirrors ALL LANES over the melodic clip's
 * knobs (Josh, 2026-10-27: "it seems like clip bank should mirror all lanes
 * rather than melodic track clip"): Res · Strch · Shift/Nudge · Mode · Crop ·
 * InQnt · Dir/Revrs · >Seq. K4 was a second NOTE FX Quant (Josh, 2026-10-28:
 * "get rid of the duplicate quantize on clip") and is Mode now, as in Loop
 * mode. Physical knob -> [bank, knob] it turns, where that is not the CLIP
 * bank's own same knob. */
const AUDIO_SEQ_KNOB = 7;                  /* a Slicer's CLIP bank: >Seq where Import is */
import { openWave, closeAudioPanel, slicesToSequence, slcPageForLane } from './ui_audio_editor.mjs';
import { soundActive, soundPageBarShown, soundOpen, soundExit, soundEnteredInSession, soundSetBank, soundIsGlobal, soundVolGestureEnd, soundShiftEdge, soundOpenGenerator,
    soundAtBlockRoot, soundGestureReturn, soundShowMenu,
    soundViewForTest, macroClearConfirmAnswer,
    macroClearConfirmReset, macroClearConfirmOpen, soundKnobCardClick, soundEnterSendFromSessionMixer, soundMixJog,
    soundOnCard, soundInEditor, soundEnterBusFx, soundResting, soundCardClick, soundKnobTouched,
    soundGlobalMacrosOnCard, soundGlobalMacros } from './ui_sound.mjs';
import { confirmExportStart, confirmExportCondClick } from './ui_export.mjs';
import { ensureGlobalMenuFresh, openGlobalMenu, openGlobalMenuAt } from './ui_menu.mjs';
/* ⚠ one-way: ui_render never imports this module (checked 2026-08-31) —
 * the visibility predicate must be the render's own or the click gate and
 * the screen can disagree. */
import { bankCardVisible, sessMixerVisible, soundModeCovered, sessMixerCellOpens, coveredByMoreThanMenu, trackInstrName } from './ui_render.mjs';
import { isTextEntryActive } from '/data/UserData/schwung/shared/text_entry.mjs';
import { closeDaveBox } from './ui_daves.mjs';
import { miActive, miClose, miOffered } from './ui_midi_import.mjs';
import { devSnapOpen, devSnapLeave, devSnapUndo, devSnapRedo } from './ui_devsnap.mjs';
import { applyTrackConfig, readBankParams, applyBankParam,
    refreshPerClipBankParams, resyncDrumTrack,
    unlatchAllTracks, queueLiveNoteOff } from './ui_dsp_bridge.mjs';
import { disarmRecord, handoffRecordingToTrack,
    closeTapTempo, extNoteOffAll,
    stepRecEligible, stepRecEnter, stepRecExit, stepRecArrow } from './ui_record.mjs';
import { sceneBakeHasConductor, commitSceneBake, anyMelodicClipHasContent,
    xposeCancelPreview, xposeCommit } from './ui_xpose.mjs';
import { setTrackMute, setTrackSolo, clearAllMuteSolo,
    clearClip, hardResetClip, copyClip, cutClip, copyRow, cutRow,
    copyDrumClip, cutDrumClip, clearRow, captureRow,
    _switchActiveTrack,
    resetFxBanks, resetBankParams, resetMidiFxChain, resetTarp, resetRptGroove, resetSingleFxBank, applyConductGridKnob, stepHoldCheckpoint , noteUndoUnit, bakeSend } from './ui_editops.mjs';
import { _resolveLoopGesture, chordApplyRevoice, _onPadRelease, selectTrackFromPad } from './ui_input_pads.mjs';
import { seqFollowOn, setSeqFollowOn } from './ui_prefs.mjs';
import { stripStep } from './ui_strip.mjs';
import { openSampleMenu, closeSampleFlow, sampleFlowUp, sampleMenuRotate, sampleMenuPick,
         reopenSampleMenu, menuIndexOf, openResampleOptions, resampleOptionsRotate,
         resampleOptionsClick, resampleOptionsBack, resampleRunning, cancelResample,
         resampleModalCC, notPlayingForResample, openClipResampleOptions, mergeStemsArm } from './ui_resample.mjs';

/* View lock: double-tap Loop keeps Perf Mode alive after Loop is released.
 * Single tap while locked → unlock + stop loop. */
const LOOP_TAP_MS  = 425;

/* A lone Loop tap on a drum track unlatches its repeats (snapshot at press in
 * loopTapUnlatchTrack). When there is a repeat to unlatch, that is the tap's
 * job — it does not also latch the loop view. */
function _loopTapUnlatches() {
    const t = S.loopTapUnlatchTrack;
    return t >= 0 && (S.drumRepeatLatched[t] || S.drumRepeat2LatchedLanes[t].size > 0);
}

const STRETCH_BLOCKED_MS = 1500;

/* Session overview overlay (hold CC 50) */
/* The Note/Session TAP-vs-HOLD threshold: a release before it toggles the
 * view; past it the view was a momentary PEEK and the release switches back.
 * Was 120 ms ("matching STEP_HOLD_MS") — Josh, 2026-09-05: "it's too easy to
 * peek now when you're trying to toggle." A deliberate toggle tap is well under
 * 250 ms; a peek is a hold you notice. Milliseconds on the one clock. */
const NOTE_SESSION_HOLD_MS = 350;
const BACK_HOLD_MS = 450;            /* a deliberate long-press on Back = back out to the overview (vs a short tap = back out one UI level) */

/* ⭑ ONE owner of "finish a Key/Scale pick". Their menu `set()` is a live
 * PREVIEW, never the commit — the commit is xposeCommit, and reaching it is
 * what makes a pick stick. Both edit flavours land here: the in-place enum
 * edit, and the PICKER overlay, which is how Key/Scale are actually edited
 * (>2 options ⇒ globalEnumPickable). The picker used to close through
 * item.set() alone, so the pick armed a preview and nothing else; the tick's
 * stranded-preview heal then dropped it and the row snapped back — Josh:
 * "changing scale from the global menu isn't sticking".
 * ⚠ The confirm branch must LEAVE `editing` true: that heal (ui_tick, the
 * `_onKeyScale` test) cancels a confirmXpose whose menu row is not in an
 * edit, so a dialog raised from the picker would die on the next tick. */
function _finishKeyScaleEdit(label, ev) {
    const candK = label === 'Key'   ? ev : S.padKey;
    const candS = label === 'Scale' ? ev : S.padScale;
    const _clearEdit = () => {
        S.globalMenuState.editing = false; S.globalMenuState.editValue = null;
        S.lastSentMenuEditValue = null; S.bpmWasEditing = false;
    };
    if (candK === S.padKey && candS === S.padScale) {
        xposeCancelPreview();
        _clearEdit();
    } else if (anyMelodicClipHasContent()) {
        S.confirmXpose = true; S.confirmXposeSel = 0;
        S.confirmXposeKey = candK; S.confirmXposeScale = candS;
        /* keep editing + preview armed under the dialog (see banner) */
        S.globalMenuState.editing = true; S.globalMenuState.editValue = ev;
    } else {
        xposeCommit(candK, candS);
        _clearEdit();
    }
    S.screenDirty = true;
}

function _onCC_jog(d1, d2) {
    /* ⭑⭑ BANK PICKER: the click is the ONLY thing that applies a bank (Josh,
     * 2026-08-25). Everything else abandons — the touch release, the settle
     * timeout, Shift+jog, Back.
     *
     * One rule, and it removes a class of bug rather than adding a case: the
     * settle timeout used to COMMIT, so a picker you forgot about quietly
     * changed your bank. Now nothing applies unless you say so.
     *
     * Click is also the app's existing verb for "choose this" — it is how a row
     * opens in sound mode — and committing without letting go keeps the card up
     * under your finger instead of making you re-touch to see where you landed.
     *
     * ⚠ FIRST among the click handlers, before the alt-param toggle further
     * down: while the overlay is up the click means commit. That is
     * context-dependent, but the context is a list filling the screen. */
    if (d1 === 3 && d2 === 127 && S.bankPickerSel >= 0 && !S.shiftHeld) {
        applyBankPick();
        return;
    }
    /* Tempo selector (post-capture): jog click keeps the current tempo. */
    if (d1 === 3 && d2 === 127 && S.tempoSelectActive) {
        host_module_set_param('t' + S.tempoSelectTrack + '_capture_confirm', '');
        S.tempoSelectActive = false;
        /* Warp mode's choices are BAR COUNTS, not tempos — it used to announce
         * "TEMPO SET / 2 BPM" for a 2-bar fit. */
        const _v = Math.round(S.tempoSelectBpms[S.tempoSelectIdx]);
        if (S.tempoSelectWarp) showActionPopup('LENGTH SET', _v + (_v === 1 ? ' BAR' : ' BARS'));
        else                   showActionPopup('TEMPO SET', _v + ' BPM');
        S.screenDirty = true;
        return;
    }
    /* PROJECTS pad picker: jog click drives the overlay stack (create-confirm,
     * color pick, the Load/Rename/Color menu) — and with nothing open it opens
     * the menu on the CURRENT project, the keyboard-free path under
     * SELECT-BEFORE-LOAD where the session starts here. */
    if (d1 === 3 && d2 === 127 && S.projectPadPicker && !S.confirmExit) {
        projectPadPickerClick();
        return;
    }
    /* Snapshot picker: jog click resolves a confirm or arms one. */
    if (d1 === 3 && d2 === 127 && S.snapshotPicker) {
        snapshotPickerClick();
        return;
    }
    if (d1 === 3 && d2 === 127 && S.templateManager) {   /* TEMPLATES (ui_dialogs.mjs) */
        templateManagerClick();
        return;
    }
    /* ⭑ SHIFT + CLICK ON A LANE JUMPS TO ITS PARAMETER (plan 6c2). Ahead of
     * the plain AUTOMATION click below (which requires Shift up) and of the
     * retired Shift + click's picker-abandon further down. */
    if (d1 === 3 && d2 === 127 && !S.sessionView && S.shiftHeld && S.moveCoRunTrack < 0 &&
            autoMenuUp() && autoBankJumpTarget()) {
        autoLaneJump();
        S.screenDirty = true;
        forceRedraw();
        return;
    }
    /* CHORD bank, a chord held, K8 touched: the click fires Reset (the stock
     * trigger gesture — touch the knob, click the jog). */
    if (d1 === 3 && d2 === 127 && !S.sessionView && !S.shiftHeld && S.activeBank === BANK_CHORD &&
            chordEditSlot() >= 0 && S.knobTouched === 7) {
        chordSlotReset(S.activeTrack, chordEditSlot());
        if (S.chordPendingRevoice) { chordApplyRevoice(S.chordPendingRevoice); S.chordPendingRevoice = null; }
        forceRedraw();
        return;
    }
    /* …and the same on a held Custom chord's card. */
    if (d1 === 3 && d2 === 127 && !S.sessionView && !S.shiftHeld && S.activeBank === BANK_CHORD &&
            customCardSlot() >= 0 && S.knobTouched === 7) {
        customCardReset(S.activeTrack, customCardSlot());
        computePadNoteMap();
        forceRedraw();
        return;
    }
    /* The Sample menu, and resample's options (ui_resample.mjs). */
    if (d1 === 3 && d2 === 127 && S.sampleMenu) { _sampleMenuPick(); return; }
    if (d1 === 3 && d2 === 127 && S.confirmResample) { resampleOptionsClick(); forceRedraw(); return; }
    /* Scene bake confirm: two-phase jog flow — loop count, then wrap yes/no. */
    if (d1 === 3 && d2 === 127 && S.confirmBakeScene) {
        if (S.confirmBakeSceneCondPhase) {
            /* Apply-Conductor dialog: 0=YES, 1=NO, 2=CANCEL */
            if (S.confirmBakeSceneCondSel === 2) {
                /* Cancel: abort the whole scene bake. */
                S.confirmBakeSceneCondPhase = false;
                S.confirmBakeScene          = false;
                S.screenDirty               = true;
                return;
            }
            const _apply = S.confirmBakeSceneCondSel === 0 ? 1 : 0;
            commitSceneBake(S.confirmBakeSceneClip, S.confirmBakeSceneLoops,
                            S.confirmBakeSceneWrap, _apply);
            S.confirmBakeSceneCondPhase = false;
            S.confirmBakeScene          = false;
            S.screenDirty               = true;
            return;
        }
        if (S.confirmBakeSceneWrapPhase) {
            /* Wrap dialog: 0=YES, 1=NO, 2=CANCEL */
            if (S.confirmBakeSceneWrapSel < 2) {
                const _wrap = S.confirmBakeSceneWrapSel === 0 ? 1 : 0;
                if (sceneBakeHasConductor(S.confirmBakeSceneClip)) {
                    /* Advance to the Apply-Conductor phase; hold loop+wrap. */
                    S.confirmBakeSceneWrap      = _wrap;
                    S.confirmBakeSceneWrapPhase = false;
                    S.confirmBakeSceneCondPhase = true;
                    S.confirmBakeSceneCondSel   = 1; /* default: NO */
                    S.screenDirty               = true;
                    return;
                }
                /* No conductor / no responders: commit immediately (A=0). */
                commitSceneBake(S.confirmBakeSceneClip, S.confirmBakeSceneLoops, _wrap, 0);
            }
            S.confirmBakeSceneWrapPhase = false;
            S.confirmBakeScene          = false;
            S.screenDirty               = true;
            return;
        }
        if (S.confirmBakeSceneSel > 0) {
            /* Advance to wrap phase, hold loop count for the commit step. */
            S.confirmBakeSceneLoops     = [1, 2, 4][S.confirmBakeSceneSel - 1];
            S.confirmBakeSceneWrapPhase = true;
            S.confirmBakeSceneWrapSel   = 1; /* default: NO */
            S.screenDirty               = true;
            return;
        }
        S.confirmBakeScene = false;
        S.screenDirty      = true;
        return;
    }

    /* MACROS-clear confirm: jog click commits (OK unassigns all 8, Cancel aborts).
     * ⚠⚠ IT LIVES HERE, NOT IN ui_sound's CC PATH, and that is load-bearing. The
     * flag is in `soundModeCovered()` so the dialog can DRAW over the MACROS bank
     * — and ui.js gates sound mode's input on that SAME predicate
     * (`_soundSteers = soundActive() && !soundModeCovered()`). A handler inside
     * `soundOnCC` is therefore unreachable the moment the flag goes up, which is
     * exactly how the first cut shipped a dialog nothing could dismiss. Every
     * sibling confirm is here for this reason. → [[wired-is-not-reachable]] */
    if (d1 === 3 && d2 === 127 && S.confirmMacroClear) {
        macroClearConfirmAnswer(S.confirmMacroClearSel === 0);
        S.screenDirty = true;
        forceRedraw();
        return;
    }

    /* LEGATO is a trigger (ui_trigger): touch its knob (K4 on the CLIP or
     * DRUM LANE bank) and click the jog. No confirm — the touch + click is the
     * deliberate part, and it is undoable. Delete + click keeps its own
     * meaning (reset the bank), so it is not taken here. */
    if (d1 === 3 && d2 === 127 && !S.sessionView && !S.shiftHeld && !S.deleteHeld &&
            S.activeBank === 0 && S.knobTouched === LGTO_KNOB && !isSampledTrack(S.activeTrack)) {
        applyLegato(S.trackPadMode[S.activeTrack] === PAD_MODE_DRUM);
        triggerFire('lgto');
        forceRedraw();
        return;
    }

    /* CROP is a trigger too: touch its knob (K6 on the CLIP or DRUM LANE bank,
     * K5 on ALL LANES) and click. */
    if (d1 === 3 && d2 === 127 && !S.sessionView && !S.shiftHeld && !S.deleteHeld) {
        const _drum = S.trackPadMode[S.activeTrack] === PAD_MODE_DRUM;
        /* A Slicer's CLIP bank is a MIDI clip's: Crop on its K6; an Audio
         * clip has none */
        if (S.activeBank === 0 && S.knobTouched === CROP_KNOB && !isAudioTrack(S.activeTrack)) {
            applyCrop(_drum, false);
            triggerFire('crop');
            forceRedraw();
            return;
        }
        if (_drum && S.activeBank === 7 && S.knobTouched === ALL_LANES_CROP_KNOB) {
            applyCrop(true, true);
            triggerFire('crop');
            forceRedraw();
            return;
        }
    }

    /* >SEQ is a trigger on an Audio track's CLIP bank in Slice mode: touch K8
     * and click — the slices onto the steps (Josh, 2026-10-28: "since it's
     * about the sequence, maybe we should put >seq in the clip BANK"). */
    if (d1 === 3 && d2 === 127 && !S.sessionView && !S.shiftHeld && !S.deleteHeld &&
            S.activeBank === 0 && S.knobTouched === AUDIO_SEQ_KNOB && isSampledTrack(S.activeTrack) &&
            audioSliceMode(S.activeTrack)) {
        if (slicesToSequence(S.activeTrack)) triggerFire('seq');
        forceRedraw();
        return;
    }

    /* IMPORT MIDI is a trigger too (Josh, 2026-09-29): touch K8 on the CLIP or
     * DRUM LANE bank and click. The tick opens it — opening lists a folder —
     * and it draws over the card, which is what Back at its top folder shows. */
    if (d1 === 3 && d2 === 127 && !S.sessionView && !S.shiftHeld && !S.deleteHeld &&
            S.activeBank === 0 && S.knobTouched === IMPORT_KNOB && !isSampledTrack(S.activeTrack)) {
        if (miOffered(S.activeTrack)) {
            S.pendingMidiImportOpen = S.activeTrack;
            triggerFire('import');
        }
        forceRedraw();
        return;
    }

    /* ⭑ A SINGLE-KNOB ALT flips on touch + click (Josh, 2026-10-03: "switch
     * those params through knob-touch+click"): Res↔Zoom, Shift↔Nudge,
     * Dir↔Revrs, Rand↔Algo, Rate↔ClkFb (KNOB_ALTS). Only the touched knob
     * changes; the cell names whichever is live and the footer says what a
     * click switches to. After the triggers above (no index overlaps), and
     * before the plain-click page alt below, which no longer covers these
     * banks. */
    /* REMIX touch + click: K6 cycles Stutter -> Rate -> Vel, K7 Gaps <-> Depth,
     * K3 opens Presets… (the RS7000's 80 remixes) */
    if (d1 === 3 && d2 === 127 && !S.sessionView && !S.shiftHeld && !S.deleteHeld &&
            !S.copyHeld && !S.muteHeld && S.activeBank === BANK_REMIX && !S.stepReveal && !S.rmxPresets && isSampledTrack(S.activeTrack) &&
            (S.knobTouched === 5 || S.knobTouched === 6 || S.knobTouched === 2)) {
        if (S.knobTouched === 5) S.rmxK6 = ((S.rmxK6 | 0) + 1) % 3;
        else if (S.knobTouched === 6) S.rmxK7 = S.rmxK7 ? 0 : 1;
        else {
            const _r = S.rmxSet[S.activeTrack] || [];
            S.rmxPresets = { t: S.activeTrack, sel: Math.max(0, Math.min(79, _r[2] | 0)) };
            S.rmxCard = false;
        }
        S.screenDirty = true;
        forceRedraw();
        return;
    }
    if (d1 === 3 && d2 === 127 && !S.sessionView && !S.shiftHeld && !S.deleteHeld &&
            !S.copyHeld && !S.muteHeld && S.knobTouched >= 0 &&
            knobAltOnTrack(S.activeTrack, S.trackPadMode[S.activeTrack], S.activeBank, S.knobTouched)) {
        S.knobAlt ^= 1 << auAltBit(S.activeTrack, S.activeBank, S.knobTouched);
        S.screenDirty = true;
        forceRedraw();
        return;
    }

    /* (Arp Steps and RPT GROOVE's Nudge page opened on a touch + click until
     * 2026-11-20; they are jog PAGES now — arpPageJog / the RPT GROOVE branch
     * of the jog turn.) */

    /* MIX and MACROS at REST (a touch peek, not latched): touch Send A / Send B
     * and click = that send's effects (Josh, 2026-10-01); touch a macro and
     * click = that macro's editor (2026-10-04). Latched, the click reaches sound
     * mode's own handler, which asks the same soundKnobCardClick. */
    if (d1 === 3 && d2 === 127 && !S.sessionView && !S.shiftHeld && !S.deleteHeld &&
            (S.activeBank === BANK_SOUND || S.activeBank === BANK_MACROS) &&
            S.knobTouched >= 0 && soundOpen() && soundKnobCardClick(S.knobTouched)) {
        forceRedraw();
        return;
    }

    /* State version mismatch dialog: Yes = wipe + clean start; No = exit module. */
    if (d1 === 3 && d2 === 127 && S.confirmStateWipe) {
        S.confirmStateWipe = false;
        if (S.confirmStateWipeSel === 0 && !S.stateTooNew) {
            S.pendingSetLoad = true;
        } else {
            removeFlagsWrap();
            clearAllLEDs();
            host_exit_module();
        }
        S.screenDirty = true;
        forceRedraw();
        return;
    }

    /* Item 16: the instrument TYPE change — Yes applies it and clears what the
     * new type cannot play; No changes nothing and reopens the picker. */
    if (d1 === 3 && d2 === 127 && S.confirmTypeChange) {
        const c = S.confirmTypeChange;
        S.confirmTypeChange = null;
        if (S.confirmTypeChangeSel === 0) performTypeChange(c);
        else cancelTypeChange(c);
        S.screenDirty = true;
        forceRedraw();
        return;
    }

    /* A MODULE swap/remove that would strand automation -- the other axis of the
     * same question. Yes prunes and then loads; No leaves the module in place. */
    if (d1 === 3 && d2 === 127 && S.confirmModuleChange) {
        const c = S.confirmModuleChange;
        S.confirmModuleChange = null;
        if (S.confirmModuleChangeSel === 0) performModuleChange(c);
        else cancelModuleChange();
        S.screenDirty = true;
        forceRedraw();
        return;
    }

    /* Confirm-before-exit: Yes runs the exit that was asked for, No stays. */
    if (d1 === 3 && d2 === 127 && S.confirmExit) {
        const kind = S.confirmExit;
        S.confirmExit = null;
        const _fromMenu = S.confirmExitFromMenu;
        S.confirmExitFromMenu = null;
        if (S.confirmExitSel === 0) {
            if (kind === 'quit') exitSessionNow();
            else if (kind === 'poweroff') powerOffNow();
            else _suspendModule();
        } else if (_fromMenu) {
            S.pendingMenuAt = _fromMenu;    /* No: back to the Project menu */
        }
        S.screenDirty = true;
        forceRedraw();
        return;
    }

    /* BPM-controlled-by-Move info: jog click = OK (dismiss). */
    if (d1 === 3 && d2 === 127 && S.bpmMoveInfo) {
        S.bpmMoveInfo = false;
        forceRedraw();
        return;
    }

    /* REC Unavailable dialog: jog click commits selection (OK = dismiss,
     * BAKE NOW = open standard bake confirm pre-targeted at active clip). */
    if (d1 === 3 && d2 === 127 && S.recordBlockedDialog) {
        const _sel = S.recordBlockedDialogSel | 0;
        S.recordBlockedDialog = false;
        if (_sel === 1) {
            /* Open bake confirm at active clip — same path as Capture-bare-tap. */
            S.sampleFlow = false;          /* not from the Sample menu: Back closes it */
            _openBakeConfirm();
        }
        S.screenDirty = true;
        forceRedraw();
        return;
    }

    /* REMIX › Presets…: a click loads the one under the cursor */
    if (d1 === 3 && d2 === 127 && S.rmxPresets) {
        rmxApplyPreset(S.rmxPresets.t, S.rmxPresets.sel);
        S.rmxPresets = null;
        S.screenDirty = true;
        forceRedraw();
        return;
    }
    if (d1 === 3 && S.rmxPresets) return;               /* its release */

    /* Bake confirm: jog click confirms/cancels when dialog is open */
    if (d1 === 3 && d2 === 127 && S.confirmBake) {
        if (S.confirmBakeWrapPhase) {
            /* Wrap dialog: 0=YES, 1=NO, 2=CANCEL */
            if (S.confirmBakeWrapSel < 2) {
                const _wrap = S.confirmBakeWrapSel === 0 ? 1 : 0;
                const _loops = S.confirmBakeLoops;
                const _bt = S.confirmBakeTrack, _bc = S.confirmBakeClip;
                if (S.confirmBakeIsDrum) {
                    const _laneArg = S.confirmBakeDrumMode === 1 ? ' ' + S.activeDrumLane[_bt] : ' 0';
                    bakeSend(_bt + ' ' + _bc + ' ' + S.confirmBakeDrumMode + ' ' + _loops + _laneArg + ' ' + _wrap, false, () => {
                        noteUndoUnit(); S.undoSeqArpSnapshot = null;
                        showActionPopup('BAKED', _loops + 'x');
                        S.pendingBankRefresh = _bt;
                        if (_bc === S.trackActiveClip[_bt]) {
                            S.pendingDrumResync      = 2;
                            S.pendingDrumResyncTrack = _bt;
                        }
                    });
                } else {
                    bakeSend(_bt + ' ' + _bc + ' 0 ' + _loops + ' 0 ' + _wrap, false, () => {
                        noteUndoUnit(); S.undoSeqArpSnapshot = null;
                        showActionPopup('BAKED', _loops + 'x');
                        S.pendingBankRefresh      = _bt;
                        S.pendingStepsReread      = 2;
                        S.pendingStepsRereadTrack = _bt;
                        S.pendingStepsRereadClip  = _bc;
                    });
                }
            }
            S.confirmBakeWrapPhase    = false;
            S.confirmBakeDrumLoopOpen = false;
            S.confirmBake  = false;
            S.screenDirty  = true;
            return;
        }
        if (S.confirmBakeIsMultiLoop) {
            if (S.confirmBakeSel > 0 && bakeNeedsPrint(S.confirmBakeTrack)) {
                /* A MIDI FX module in play: bake it by PLAYING the clip (no
                 * wrap question — the take is what was heard). */
                printStart(S.confirmBakeTrack, S.confirmBakeClip, [1, 2, 4][S.confirmBakeSel - 1]);
                S.confirmBake = false;
                S.screenDirty = true;
                return;
            }
            if (S.confirmBakeSel > 0) {
                /* advance to wrap dialog */
                S.confirmBakeLoops     = [1, 2, 4][S.confirmBakeSel - 1];
                S.confirmBakeWrapPhase = true;
                S.confirmBakeWrapSel   = 1; /* default: NO */
                S.screenDirty = true;
                return;
            }
        } else if (!S.confirmBakeIsDrum) {
            if (S.confirmBakeSel === 0) _bakeCopy(S.confirmBakeTrack, S.confirmBakeClip, 0);
        } else if (S.confirmBakeDrumLoopOpen) {
            /* drum step 2: loop count — 0=CANCEL, 1-3 = 1x/2x/4x → wrap dialog */
            if (S.confirmBakeDrumLoopSel > 0 && S.confirmBakeDrumMode === 2 &&
                    bakeNeedsPrint(S.confirmBakeTrack)) {
                /* the whole drum clip, with a MIDI FX module in play: PRINT */
                printStart(S.confirmBakeTrack, S.confirmBakeClip, [1, 2, 4][S.confirmBakeDrumLoopSel - 1]);
                S.confirmBakeDrumLoopOpen = false;
                S.confirmBake = false;
                S.screenDirty = true;
                return;
            }
            if (S.confirmBakeDrumLoopSel > 0) {
                S.confirmBakeLoops     = [1, 2, 4][S.confirmBakeDrumLoopSel - 1];
                S.confirmBakeWrapPhase = true;
                S.confirmBakeWrapSel   = 1; /* default: NO */
                S.screenDirty = true;
                return;
            }
            S.confirmBakeDrumLoopOpen = false;
            S.confirmBake = false;
            S.screenDirty = true;
            return;
        } else {
            /* drum step 1: 0=CLIP, 1=LANE, 2=CANCEL */
            if (S.confirmBakeSel < 2 && S.confirmBakeClip >= CLIP_HID0) {
                _bakeCopy(S.confirmBakeTrack, S.confirmBakeClip, S.confirmBakeSel === 0 ? 2 : 1);
            } else if (S.confirmBakeSel < 2) {
                S.confirmBakeDrumMode     = S.confirmBakeSel === 0 ? 2 : 1;
                S.confirmBakeDrumLoopOpen = true;
                S.confirmBakeDrumLoopSel  = 1;
                S.screenDirty = true;
                return;
            }
        }
        S.confirmBake = false;
        S.screenDirty = true;
        return;
    }

    /* CC 3 = jog wheel physical click */
    if (d1 === 3 && d2 === 127 && S.tapTempoOpen) {
        closeTapTempo();
        S.screenDirty = true;
        return;
    }
/* A modal dialog that can be raised from EITHER screen.
 *
 * The convert confirms and the info dialog used to belong to the global menu —
 * raised there, drawn inside drawGlobalMenu, and handled inside the
 * `S.globalMenuOpen` input branches. `Mode` moved to Track Control's Config
 * screen (2026-08-13), so they can now be raised with that menu shut, and a
 * modal that is invisible or unanswerable is worse than no modal.
 *
 * They are MODAL, so handling them first is correct whoever raised them. */
function modalDialogUp() {
    return !!(S.confirmConvertToDrum || S.confirmConvertToConduct ||
              (S.menuInfoLines && S.menuInfoLines.length > 0));
}

    if (d1 === 3 && d2 === 127 && (S.globalMenuOpen || modalDialogUp())) {
        if (S.exportDoneDialog) {            /* OK dismiss — back to the Project menu */
            S.exportDoneDialog = false;
            S.screenDirty = true;
            return;
        }
        if (S.confirmClearSession) {
            /* Clearing reloads the project; the menu comes back once it has. */
            if (S.confirmClearSel === 0) { doClearSession(); S.pendingMenuAt = 'Clear Sess...'; }
            else { S.confirmClearSession = false; }
            S.screenDirty = true;
            return;
        }
        if (S.confirmSaveState) {
            const yes = S.confirmSaveSel === 0;
            S.confirmSaveState = false;
            if (yes) openSaveSnapshot();
            S.screenDirty = true;
            return;
        }
        if (S.confirmConvertToDrum) {
            const _ct = S.confirmConvertTrack;
            const _yes = S.confirmConvertToDrumSel === 0;
            const _kind = S.confirmConvertAudio;
            const _target = S.confirmConvertTarget;
            closeConvertConfirm();
            S.confirmConvertTarget = null;
            /* Defer to tick() — this runs in the on_midi path where get_param
             * (inside convertTrackType -> syncClipsFromDsp) returns null.
             * -> Audio's resample offer: Yes records the clips first
             * (ui_audio_convert), No is the plain conversion (notes cleared).
             * Leaving Audio: Yes resumes the instrument pick it interrupted. */
            if (_kind === 'resample') {
                if (_yes) S.pendingAuConvertStart = _ct;
                else S.pendingTrackConvert = { t: _ct, toAudio: true };
            } else if (_kind === 'audio') {
                if (_yes) S.pendingTrackConvert = { t: _ct, toAudio: true };
            } else if (_kind === 'slicer') {
                if (_yes) S.pendingTrackConvert = { t: _ct, toSlicer: true };
            } else if (_kind === 'leave') {
                if (_yes) instrPickResume(_target);
            } else if (_yes) S.pendingTrackConvert = { t: _ct, toDrum: true };
            S.screenDirty = true;
            /* Raised over sound mode, which redraws on its own flag: without
             * this the dialog stayed on screen after the answer until the next
             * input (found on the device). */
            forceRedraw();
            return;
        }
        if (S.menuAsk) {
            const _a = S.menuAsk;
            S.menuAsk = null;
            if (_a.pick) _a.pick(S.menuAskSel);
            else if (S.menuAskSel === 0) _a.yes();
            S.screenDirty = true;
            return;
        }
        if (S.confirmPurge) {
            const _p = S.confirmPurge;
            S.confirmPurge = null;
            if (S.confirmPurgeSel === 0) {
                const _n = auPurgeRun(_p.files);
                showMenuInfo('Removed ' + _n + ' sample' + (_n === 1 ? '' : 's'), (_p.bytes / 1048576).toFixed(1) + ' MB freed.');
            }
            S.screenDirty = true;
            return;
        }
        if (S.confirmConvertToConduct) {
            const _ct  = S.confirmConvertTrack;
            const _yes = S.confirmConvertToConductSel === 0;
            closeConvertConfirm();
            /* Defer to tick() — convertTrackToConduct's role readback uses
             * get_param, which returns null in the on_midi path. */
            if (_yes) S.pendingConductConvert = _ct;
            S.screenDirty = true;
            return;
        }
        if (S.menuInfoLines.length > 0) {
            /* Single-button INFO dialog — any click dismisses. */
            S.menuInfoLines = [];
            S.screenDirty = true;
            return;
        }
        if (S.confirmExportCondPhase) {
            confirmExportCondClick();   /* 0=YES,1=NO commit; 2=CANCEL aborts export */
            S.screenDirty = true;
            return;
        }
        if (S.confirmExport) {
            if (S.confirmExportSel === 0) confirmExportStart();   /* Yes → cond stage or arm export */
            else S.confirmExport = false;
            S.screenDirty = true;
            return;
        }
        if (S.confirmXpose) {                 /* "Transpose all clips?" Yes/No */
            if (S.confirmXposeSel === 0) xposeCommit(S.confirmXposeKey, S.confirmXposeScale);
            else                         xposeCancelPreview();
            S.confirmXpose = false;
            if (S.globalMenuState) { S.globalMenuState.editing = false; S.globalMenuState.editValue = null; }
            S.lastSentMenuEditValue = null; S.bpmWasEditing = false;
            S.screenDirty = true;
            return;
        }
        /* Key/Scale: intercept the click that would finalize the enum edit.
         * No change → exit. Has melodic notes → confirm. Empty → commit silently. */
        {
            const _it = (S.globalMenuState && S.globalMenuItems)
                        ? S.globalMenuItems[S.globalMenuState.selectedIndex] : null;
            if (_it && S.globalMenuState.editing && (_it.label === 'Key' || _it.label === 'Scale')) {
                _finishKeyScaleEdit(_it.label,
                    S.globalMenuState.editValue !== null ? S.globalMenuState.editValue : _it.get());
                return;
            }
        }
        /* Mode (track type): DEFERRED COMMIT. The click that finalizes the Mode
         * edit triggers the conversion confirm; scrolling never does (Mode set()
         * is a no-op). No change → exit. Mirrors the Key/Scale interceptor. */
        {
            const _mi = (S.globalMenuState && S.globalMenuItems)
                        ? S.globalMenuItems[S.globalMenuState.selectedIndex] : null;
            /* The `Mode` commit-on-click intercept lived here while the row
             * was in this menu. The row moved to Track Control's Config screen
             * (2026-08-13) and the rules with it, into ui_dialogs'
             * requestTrackModeChange — so there is nothing to intercept. */
        }
        /* ⭑ An enum of more than two opens the PICKER instead of an in-place
         * edit — this menu holds the longest lists in the app (Scale is 14,
         * MIDI channel 17). Intercepted BEFORE handleMenuInput, which is the
         * host's shared editor and knows nothing about overlays. */
        if (S.globalEnumPick) {
            /* Key/Scale need the finisher, not just the close: their set() is
             * only a preview (see _finishKeyScaleEdit). Close FIRST so the
             * confirm dialog is not drawn under the overlay. */
            const _pk = S.globalEnumPick;
            const _pl = _pk.item && _pk.item.label;
            const _pv = _pk.raw[_pk.sel];
            const _ks = (_pl === 'Key' || _pl === 'Scale');
            /* ⚠ commit=false for Key/Scale: their set() is xposePreviewSet, which
             * writes t0_xpose_prev DIRECTLY — from this onMidiMessage context it
             * can be coalesced away (computePadNoteMap pushes a padmap in the
             * same buffer). The finisher owns the commit, and the tick's preview
             * driver re-sends the preview from tick context. */
            closeGlobalEnumPick(!_ks);
            if (_ks) { _finishKeyScaleEdit(_pl, _pv); return; }
            S.screenDirty = true; return;
        }
        {
            const _e = (S.globalMenuState && S.globalMenuItems)
                       ? S.globalMenuItems[S.globalMenuState.selectedIndex] : null;
            if (globalEnumPickable(_e) && !S.globalMenuState.editing) {
                openGlobalEnumPick(_e); return;
            }
        }
        handleMenuInput({
            cc: 3, value: d2,
            items: S.globalMenuItems, state: S.globalMenuState, stack: S.globalMenuStack,
            onBack: function() { S.globalMenuOpen = false; },
            shiftHeld: S.shiftHeld
        });
        S.screenDirty = true;
        return;
    }

    /* THE AUTOMATION BANK (latched): the click enters its menu / runs the
     * selected op; Delete + click clears the lane under the cursor.
     * Ahead of the generic Delete + click (which resets the bank's params)
     * and of the alt-param toggle — but AFTER every confirm, dialog and the
     * global menu above: it used to sit ahead of them, so a click on the
     * menu's Export to Ableton (or any confirm) with this card up ran the
     * card's op instead (Josh, 2026-09-25). */
    if (d1 === 3 && d2 === 127 && !S.sessionView && !S.shiftHeld && S.moveCoRunTrack < 0 &&
            S.activeBank === BANK_AUTOMATION) {
        if (S.deleteHeld) autoBankDeleteClick(); else autoBankClick();
        S.screenDirty = true;
        forceRedraw();
        return;
    }
    if (d1 === 3 && d2 === 127 && S.shiftHeld && S.deleteHeld && !S.sessionView) {
        /* ⭐ SHIFT + DELETE + JOG CLICK = the sequencer's MIDI FX CHAIN, and only
         * that (Josh, 2026-09-12): banks 1-4, and their automation.
         * ⛔ NOT clip / drum lane / ALL LANES params — *"leave clip, drum lane,
         * and all lanes out of shift+delete+click"*: they define the clip, not
         * the MIDI processing. ⛔ NOT ARP IN (reset from its own bank; it is not
         * automatable at all). ⛔ NOT SOUND / MACROS / AUTOMATION — those can
         * affect SOUND, not just MIDI out of the sequencer.
         * ⓘ The Dir / RvSt / SqFl and aftertouch writes that used to live in
         * both arms were exactly the clip-defining half, and came out here. */
        if (S.trackPadMode[S.activeTrack] === PAD_MODE_DRUM) {
            resetMidiFxChain(S.activeTrack);
            showActionPopup('FX CHAIN', 'RESET');
        } else {
            const _arpTrack = S.activeTrack;
            /* SEQ ARP's pre-reset values, so Undo can put the bank card back
             * (the whole-chain pfx_reset covers bank 4). */
            const _arpParams = Array.from({length: 8}, function(_, k) {
                const pm = BANKS[4].knobs[k]; return pm ? S.bankParams[_arpTrack][4][k] : 0;
            });
            resetMidiFxChain(_arpTrack);
            for (let k = 0; k < 8; k++) {
                const pm = BANKS[4].knobs[k];
                if (pm) S.bankParams[_arpTrack][4][k] = pm.def;
            }
            S.undoSeqArpSnapshot = { track: _arpTrack, params: _arpParams };
            showActionPopup('FX CHAIN', 'RESET');
        }
        return;
    }
    /* ⭐ Session's MACROS bank: Delete + jog clears the GLOBAL macros, after
     * asking — the track MACROS bank's gesture, on its Session twin. */
    if (d1 === 3 && d2 === 127 && S.deleteHeld && S.sessionView && S.sessMacros && macroClearConfirmOpen()) {
        S.screenDirty = true; forceRedraw(); return;
    }
    if (d1 === 3 && d2 === 127 && S.deleteHeld && !S.sessionView) {
        /* ⭐ MACROS: clear the track's assignments, after asking. Handled HERE as
         * well as in sound mode's own jog branch, because on the RESTING MACROS
         * overview only the eight knobs reach sound mode — the jog click is
         * davebox's (see ui.js's _restKnob). Without this the gesture did nothing
         * on the overview, which is the likelier place to use it. One owner does
         * the capture; this is just the second door into it. */
        if (S.activeBank === BANK_MACROS && macroClearConfirmOpen()) {
            S.screenDirty = true; forceRedraw(); return;
        }
        if (S.activeBank === BANK_REMIX && isSampledTrack(S.activeTrack)) {
            if (rmxBankReset(S.activeTrack)) showActionPopup('REMIX', 'RESET');
            S.screenDirty = true;
            return;
        }
        if (S.activeBank === BANK_INPUT && isAudioTrack(S.activeTrack)) {
            if (inputBankReset(S.activeTrack)) showActionPopup('INPUT', 'RESET');
            S.screenDirty = true;
            return;
        }
        if (S.activeBank === 0 && isAudioTrack(S.activeTrack)) {
            /* An Audio clip's CLIP bank is Mode and Strch only: its reset is
             * Mode's. The melodic arm below would write Res / InQ / Dir, which
             * this bank does not show — and Res changes the clip's length in
             * ticks, so the audio's window with it. */
            if (auClipReset(S.activeTrack, auClipOf(S.activeTrack))) showActionPopup('CLIP', 'RESET');
            S.screenDirty = true;
            return;
        }
        if (S.trackPadMode[S.activeTrack] === PAD_MODE_DRUM) {
            if (S.drumPerformMode[S.activeTrack] > 0) {
                /* Rpt/Rpt2 mode: Delete+jog = reset current lane groove params,
                 * whichever bank is up. On the RPT GROOVE bank itself the
                 * bank-reset arm below does the same, repeat mode or not. */
                resetRptGroove(S.activeTrack, S.activeDrumLane[S.activeTrack]);
                showActionPopup('RPT GROOVE', 'RESET');
            } else {
                /* Drum: Delete+jog = reset THE BANK YOU ARE ON (resetBankParams
                 * is the one owner), and its automation with it. */
                const _bt = S.activeTrack, _bl = S.activeDrumLane[_bt], _bac = effectiveClip(_bt);
                let _name = resetBankParams(_bt, S.activeBank);
                if (S.activeBank === 0) {
                    /* CLIP has no DSP reset verb of its own; its settable knobs
                     * are written here, and ONLY when the card is on it. */
                    /* ⭐ Res too (Josh, 2026-09-13) — per LANE on a drum track,
                     * which is the whole reason this arm exists separately.
                     * ⛔ InQ is NOT reset here: on a drum track it belongs to
                     * ALL LANES (DRUM_CONFIG_SITES[5]), and Josh ruled that bank
                     * untouched. The melodic arm resets it because there it sits
                     * on CLIP itself. */
                    /* Same recording refusal as the melodic arm — the DSP drops
                     * the key while recording and the mirror would diverge.
                     * ⚠ pendingDrumResync is armed at 3, not 2: every other arm
                     * site writes SYNCHRONOUSLY and then waits 2 ticks, but this
                     * write goes on pendingDefaultSetParams, which drains ONE per
                     * tick — so the countdown would start before the write went
                     * out and syncDrumLanesMeta could read the pre-rescale tps
                     * back over the mirror. One extra tick restores the margin the
                     * 2 was calibrated for. */
                    /* Armed is not recording — same rule as the melodic arm above. */
                    if (!(S.recordArmed && S.recordArmedTrack === _bt &&
                          S.playing && !S.recordCountingIn)) {
                        S.bankParams[_bt][0][0] = BANKS[0].knobs[0].def;
                        S.drumLaneTPS[_bt] = TPS_VALUES[BANKS[0].knobs[0].def];
                        S.pendingDefaultSetParams.push({ key: 't' + _bt + '_l' + _bl + '_clip_resolution',
                                                         val: String(BANKS[0].knobs[0].def) });
                        S.pendingDrumResync = 3; S.pendingDrumResyncTrack = _bt;
                    }
                    S.drumLanePlaybackDir[_bt][_bl] = 0;
                    S.drumLanePlaybackAudioReverse[_bt][_bl] = 0;
                    S.bankParams[_bt][0][6] = 0;
                    S.pendingDefaultSetParams.push({ key: 't' + _bt + '_l' + _bl + '_playback_dir', val: '0' });
                    S.pendingDefaultSetParams.push({ key: 't' + _bt + '_l' + _bl + '_playback_audio_reverse', val: '0' });
                    automationClearBanksQueued(S.pendingDefaultSetParams, _bt, _bac, [0]);
                    _name = BANKS[0].name;
                }
                if (_name) showActionPopup(_name, 'RESET');
            }
        } else if (S.activeBank === 5) {
            /* ARP IN: every TARP param (style/rate/oct/gate/steps_mode/
             * retrigger/latch/sync + step arrays + loop length). Shift+Delete
             * +jog leaves ARP IN alone — deliberately, and now for a stated
             * reason: its params are per-TRACK while a lane is per-CLIP, so it
             * is not automatable at all (see BANK_MACRO_ALLOW). Reset it here. */
            showActionPopup(resetBankParams(S.activeTrack, 5) || 'ARP IN', 'RESET');
        } else {
            /* ⭐ THE FIX (Josh, 2026-09-12): reset THE BANK YOU ARE ON. This arm
             * used to call resetFxBanks(), which resets banks 1-4 whatever bank
             * the card was on — Shift's job, contradicting the manual, and once
             * automation began following it took three other banks' lanes too.
             * That is the regression Josh hit on the device. */
            const _mt = S.activeTrack, _mac2 = effectiveClip(_mt);
            let _mname = resetBankParams(_mt, S.activeBank);
            S.undoSeqArpSnapshot = null;
            if (S.activeBank === 0) {
                /* ⭐ UNDOABLE (Josh, 2026-09-13: "it should be undoable on every
                 * bank"). Two halves, because the bank's state is split:
                 *  · Res / Dir / RvSt and the automation live IN THE CLIP, so ONE
                 *    checkpoint queued BEFORE the writes covers them for free;
                 *  · InQ (`diq`, per-TRACK) is outside any snapshot, so it rides
                 *    along as a JS patch. (Seq Follow is a device-wide switch now,
                 *    ui_prefs — a bank reset leaves it alone.)
                 * ⚠⚠ PUSHED, NOT UNSHIFTED, and the reasoning matters because the
                 * obvious advice is the other way round. What the checkpoint must
                 * precede is THIS gesture's writes — and it does, because they are
                 * queued after it in the same turn; the queue drains in order, one
                 * per tick. Unshifting would additionally jump it ahead of writes
                 * still PENDING FROM AN EARLIER gesture, so the snapshot would be
                 * taken before those landed and Undo would revert them too. That is
                 * strictly worse, and it is why a mutation swapping the two showed no
                 * behavioural difference here (the queue is empty at this point). */
                const _c0 = S.trackActiveClip[_mt];
                S.pendingDefaultSetParams.push({ key: 't' + _mt + '_c' + _c0 + '_undo_checkpoint', val: '1' });
                const _inqWas = S.drumInpQuant[_mt];
                noteUndoUnit();                       /* FIRST — it clears any patch */
                markJsUndoPatch('clip',
                    function () {
                        S.drumInpQuant[_mt] = _inqWas;
                        S.bankParams[_mt][0][4] = _inqWas;
                        S.pendingDefaultSetParams.push({ key: 't' + _mt + '_diq', val: String(_inqWas) });
                    },
                    function () {
                        S.drumInpQuant[_mt] = BANKS[0].knobs[4].def;
                        S.bankParams[_mt][0][4] = BANKS[0].knobs[4].def;
                        S.pendingDefaultSetParams.push({ key: 't' + _mt + '_diq',
                                                        val: String(BANKS[0].knobs[4].def) });
                    });
                /* ⭐ RES AND INQ COMPLETE THE BANK (Josh, 2026-09-13: *"reset it
                 * with the rest"*). Resolution was held back as destructive; it
                 * is not — `clip_resolution` RESCALES every note proportionally
                 * and calls `pa_link_scale` so note-linked automation follows,
                 * so the pattern keeps its step positions and only the tick
                 * granularity changes. Writing the same key the knob writes
                 * means the reset behaves exactly like turning Res back to
                 * default — including being no more undoable than that is (the
                 * DSP handler takes no undo snapshot; unchanged either way). */
                /* ⚠⚠ RESOLUTION IS REFUSED WHILE A TAKE IS ROLLING, by the DSP:
                 * `if (tr->recording) return 1;` — and SILENTLY, so writing the JS
                 * mirror anyway would leave S.clipTPS disagreeing with the DSP
                 * permanently. The step grid, the LED span and the automation step
                 * ticks all read that mirror, so notes would draw steps away from
                 * where they record.
                 * ⭑ ARMED IS NOT RECORDING (Josh, 2026-09-13, choosing this over the
                 * broader guard): arming while STOPPED still resets, because the DSP
                 * accepts the change then. The Resolution KNOB's own guard keys on
                 * ARMED and is therefore broader — deliberately NOT copied here, so
                 * this gesture is not a silent no-op in the common case.
                 * ⚠ JS has no per-track `recording` mirror, so this is a proxy for
                 * `tr->recording`, and its error is one-directional ON PURPOSE:
                 * skipping when the DSP would have accepted costs nothing, while
                 * resetting when the DSP REFUSES desyncs the grid.
                 * ⚠ And the clip index is the ACTIVE one, not effectiveClip():
                 * effectiveClip returns the QUEUED clip while stopped, but the DSP
                 * rescales `tr->clips[tr->active_clip]` (sp_track_config2.c) and
                 * applyBankParam mirrors against S.trackActiveClip. Using the
                 * queued index recorded the new tps against a clip that never
                 * changed. The rest of this block keeps effectiveClip — that
                 * pre-dates this change and is not mine to move here. */
                const _resRecBlocked = (S.recordArmed && S.recordArmedTrack === _mt &&
                                        S.playing && !S.recordCountingIn);
                if (!_resRecBlocked) {
                    const _resClip = S.trackActiveClip[_mt];
                    S.bankParams[_mt][0][0] = BANKS[0].knobs[0].def;
                    S.clipTPS[_mt][_resClip] = TPS_VALUES[BANKS[0].knobs[0].def];
                    S.pendingDefaultSetParams.push({ key: 't' + _mt + '_clip_resolution',
                                                     val: String(BANKS[0].knobs[0].def) });
                }
                /* InQ. ⚠ The SAME param as drum ALL LANES K5 (see
                 * CLIP_MELODIC_SITES, declared beside its twin) — which is why
                 * it is reset HERE, on the melodic CLIP bank where it lives, and
                 * NOT in the drum arm below, where it belongs to ALL LANES and
                 * Josh ruled that bank untouched. */
                S.drumInpQuant[_mt] = BANKS[0].knobs[4].def;
                S.bankParams[_mt][0][4] = BANKS[0].knobs[4].def;
                S.pendingDefaultSetParams.push({ key: 't' + _mt + '_diq',
                                                 val: String(BANKS[0].knobs[4].def) });
                S.clipPlaybackDir[_mt][_mac2] = 0;
                S.clipPlaybackAudioReverse[_mt][_mac2] = 0;
                S.bankParams[_mt][0][6] = 0;
                S.pendingDefaultSetParams.push({ key: 't' + _mt + '_clip_playback_dir', val: '0' });
                S.pendingDefaultSetParams.push({ key: 't' + _mt + '_clip_playback_audio_reverse', val: '0' });
                automationClearBanksQueued(S.pendingDefaultSetParams, _mt, _mac2, [0]);
                _mname = BANKS[0].name;
                /* ⓘ K2 Strch / K3 Shft / K4 Lgto are ACTIONS, not values — they
                 * are one-shot note transforms with nothing stored to reset, so
                 * "reset the bank" cannot mean "perform them". K6 is unassigned. */
            }
            if (_mname) showActionPopup(_mname, 'RESET');
        }
        return;
    }
    /* SESSION VIEW, SEND A / SEND B page: touch a track's send and click =
     * that send's effects (Josh, 2026-10-01). The plain click is the Session
     * map (2026-10-04); the mixer page shows while a knob is touched, and the
     * effect buses open from the map's FX pads. */
    if (d1 === 3 && d2 === 127 && !S.shiftHeld && !S.deleteHeld && !S.copyHeld && !S.muteHeld &&
            S.sessionView && !soundActive()) {
        /* On Session's MACROS bank the touched knob is a GLOBAL macro: its
         * click opens that macro's editor, as on the track MACROS bank. */
        if (S.sessMacros) {
            if (S.knobTouched >= 0 && soundOpen()) soundKnobCardClick(S.knobTouched);
        } else if (S.knobTouched >= 0 && sessMixerCellOpens(S.knobTouched))
            soundEnterSendFromSessionMixer(SESS_KNOB_MODES[S.sessKnobMode].key);
        S.screenDirty = true;
        forceRedraw();
        return;
    }
    /* (The plain click's bank-card latch and Bank Lock's overview click
     * retired 2026-10-04: the jog press is the bank map — bankMapBegin —
     * and a bank page shows only while a knob or the jog is touched.) */
    /* (The plain click's Arp Steps toggle on SEQ ARP / LIVE ARP retired
     * 2026-10-04: the editor opens from the Steps knob, touch + click, above.
     * Inside it the knobs are per-step offsets and the pads the step-vel
     * editor; a jog turn or Back closes it.) */
    /* Shift + jog click: RETIRED as a gesture (Josh, 2026-08-31 — its latch
     * job moved to the plain click above; ruled "nothing" until something
     * needs it). What survives is the abandon: Shift means the chord was not
     * about picking a bank, so an open picker closes uncommitted, exactly as
     * Shift+jog abandons it. */
    if (d1 === 3 && d2 === 127 && S.shiftHeld && !S.sessionView && !soundActive()) {
        if (S.bankPickerSel >= 0) { S.bankPickerSel = -1; }
        S.screenDirty = true;
        return;
    }

    /* (The plain click's page alt — RPT GROOVE Velocity/Nudge — retired
     * 2026-10-04: any knob touched + click, above. A plain click no bank
     * claims does nothing.) */

    if (d1 === MoveMainKnob) {

        /* Capture chooser: plain wheel cycles the coarse candidates (BPMs, or
         * bar lengths in warp mode). Shift+wheel (warp only) is a FINE tick-
         * level scale of the take within the fixed bar length — accelerated on
         * the jog; expanding scrolls trailing notes off the last bar (dropped),
         * compressing packs the take toward the front. */
        if (S.tempoSelectActive) {
            if (S.shiftHeld && S.tempoSelectWarp) {
                const u = ccKnobDelta(d2, 0);   /* run-length accel (slot 0 free here) */
                if (u !== 0) {
                    host_module_set_param('t' + S.tempoSelectTrack + '_capture_fine',
                                          String(u * 6));   /* ~6 ticks/detent, faster when spun */
                    S.screenDirty = true;
                }
                return;
            }
            const delta = decodeDelta(d2);
            if (delta !== 0) {
                const n = S.tempoSelectBpms.length;
                /* Stops at both ends — no list wraps (Josh, 2026-09-24). */
                const _ti = Math.max(0, Math.min(n - 1, S.tempoSelectIdx + (delta > 0 ? 1 : -1)));
                if (_ti === S.tempoSelectIdx) return;
                S.tempoSelectIdx = _ti;
                host_module_set_param('t' + S.tempoSelectTrack + '_capture_retempo',
                                      String(S.tempoSelectIdx));
                S.screenDirty = true;
            }
            return;
        }

        /* PROJECTS pad picker: the wheel drives whichever overlay is open.
         * (Swallow the turn either way — the picker owns the surface; without
         * this the turn fell through to the bank knob handling underneath.) */
        /* ⭑ ...unless the exit confirm is up over it (2026-09-16): the wheel
         * moves the dialog's Yes/No, not the picker underneath. */
        if (S.projectPadPicker && !S.confirmExit) {
            projectPadPickerRotate(decodeDelta(d2));
            return;
        }

        if (S.snapshotPicker) {
            snapshotPickerRotate(decodeDelta(d2));
            return;
        }
        if (S.templateManager) {
            templateManagerRotate(decodeDelta(d2));
            return;
        }
        if (S.sampleMenu)      { sampleMenuRotate(decodeDelta(d2)); return; }
        if (S.confirmResample) { resampleOptionsRotate(decodeDelta(d2)); return; }
        if (S.confirmBakeScene) {
            const delta = decodeDelta(d2);
            if (delta !== 0) {
                if (S.confirmBakeSceneCondPhase)
                    S.confirmBakeSceneCondSel = (S.confirmBakeSceneCondSel + (delta > 0 ? 1 : 2)) % 3;
                else if (S.confirmBakeSceneWrapPhase)
                    S.confirmBakeSceneWrapSel = (S.confirmBakeSceneWrapSel + (delta > 0 ? 1 : 2)) % 3;
                else
                    S.confirmBakeSceneSel = (S.confirmBakeSceneSel + (delta > 0 ? 1 : 3)) % 4;
                S.screenDirty = true;
            }
            return;
        }
        if (S.confirmStateWipe) {
            const delta = decodeDelta(d2);
            if (delta !== 0) {
                S.confirmStateWipeSel = S.confirmStateWipeSel === 0 ? 1 : 0;
                S.screenDirty = true;
            }
            return;
        }
        if (S.confirmExit) {
            const delta = decodeDelta(d2);
            if (delta !== 0) {
                S.confirmExitSel = S.confirmExitSel === 0 ? 1 : 0;
                S.screenDirty = true;
            }
            return;
        }
        if (S.confirmTypeChange) {
            const delta = decodeDelta(d2);
            if (delta !== 0) {
                S.confirmTypeChangeSel = S.confirmTypeChangeSel === 0 ? 1 : 0;
                S.screenDirty = true;
            }
            return;
        }
        if (S.confirmModuleChange) {
            const delta = decodeDelta(d2);
            if (delta !== 0) {
                S.confirmModuleChangeSel = S.confirmModuleChangeSel === 0 ? 1 : 0;
                S.screenDirty = true;
            }
            return;
        }
        if (S.recordBlockedDialog) {
            const delta = decodeDelta(d2);
            if (delta !== 0) {
                S.recordBlockedDialogSel = S.recordBlockedDialogSel === 0 ? 1 : 0;
                S.screenDirty = true;
            }
            return;
        }
        if (S.confirmMacroClear) {
            if (decodeDelta(d2) !== 0) {
                S.confirmMacroClearSel = S.confirmMacroClearSel === 0 ? 1 : 0;
                S.screenDirty = true;
            }
            return;
        }
        if (S.confirmBake && S.confirmBakeWrapPhase) {
            const delta = decodeDelta(d2);
            if (delta !== 0) {
                S.confirmBakeWrapSel = (S.confirmBakeWrapSel + (delta > 0 ? 1 : 2)) % 3;
                S.screenDirty = true;
            }
            return;
        }
        if (S.confirmBake && S.confirmBakeIsDrum && S.confirmBakeDrumLoopOpen) {
            const delta = decodeDelta(d2);
            if (delta !== 0) {
                S.confirmBakeDrumLoopSel = (S.confirmBakeDrumLoopSel + (delta > 0 ? 1 : 3)) % 4;
                S.screenDirty = true;
            }
            return;
        }
        if (S.rmxPresets) {
            const delta = decodeDelta(d2);
            if (delta !== 0) { S.rmxPresets.sel = Math.max(0, Math.min(79, S.rmxPresets.sel + delta)); S.screenDirty = true; }
            return;
        }
        if (S.confirmBake) {
            const delta = decodeDelta(d2);
            if (delta !== 0) {
                if (S.confirmBakeIsDrum) {
                    S.confirmBakeSel = (S.confirmBakeSel + (delta > 0 ? 1 : 2)) % 3;
                } else if (S.confirmBakeIsMultiLoop) {
                    S.confirmBakeSel = (S.confirmBakeSel + (delta > 0 ? 1 : 3)) % 4;
                } else {
                    S.confirmBakeSel = S.confirmBakeSel === 0 ? 1 : 0;
                }
                S.screenDirty = true;
            }
            return;
        }
        if (S.tapTempoOpen && !S.shiftHeld) {
            const delta = decodeDelta(d2);
            if (delta !== 0) {
                S.tapTempoBpm = Math.max(40, Math.min(250, S.tapTempoBpm + delta));
                host_module_set_param('bpm', String(S.tapTempoBpm));
                S.screenDirty = true;
            }
            return;
        }
        if ((S.globalMenuOpen || modalDialogUp()) && !S.shiftHeld) {
            if (S.globalMenuOpen) ensureGlobalMenuFresh();
            if (S.globalEnumPick) {
                /* The picker owns the jog while it is up — CLAMPED at the ends,
                 * the same as every other settings list (Josh, 2026-08-23). */
                const delta = decodeDelta(d2);
                if (delta !== 0) {
                    const n = S.globalEnumPick.options.length;
                    S.globalEnumPick.sel =
                        Math.max(0, Math.min(n - 1, S.globalEnumPick.sel + delta));
                    S.screenDirty = true;
                }
            } else if (S.exportDoneDialog) {
                /* single OK button — jog does nothing */
            } else if (S.menuAsk) {
                const delta = decodeDelta(d2);
                if (delta !== 0) {
                    const _bt = S.menuAsk.buttons;        /* its own row stops at both ends */
                    S.menuAskSel = _bt ? Math.max(0, Math.min(_bt.length - 1, S.menuAskSel + (delta > 0 ? 1 : -1)))
                                       : (S.menuAskSel === 0 ? 1 : 0);
                    S.screenDirty = true;
                }
            } else if (S.confirmPurge) {
                const delta = decodeDelta(d2);
                if (delta !== 0) { S.confirmPurgeSel = S.confirmPurgeSel === 0 ? 1 : 0; S.screenDirty = true; }
            } else if (S.confirmClearSession) {
                const delta = decodeDelta(d2);
                if (delta !== 0) { S.confirmClearSel = S.confirmClearSel === 0 ? 1 : 0; S.screenDirty = true; }
            } else if (S.confirmSaveState) {
                const delta = decodeDelta(d2);
                if (delta !== 0) { S.confirmSaveSel = S.confirmSaveSel === 0 ? 1 : 0; S.screenDirty = true; }
            } else if (S.confirmConvertToDrum) {
                const delta = decodeDelta(d2);
                if (delta !== 0) { S.confirmConvertToDrumSel = S.confirmConvertToDrumSel === 0 ? 1 : 0; S.screenDirty = true; }
            } else if (S.confirmConvertToConduct) {
                const delta = decodeDelta(d2);
                if (delta !== 0) { S.confirmConvertToConductSel = S.confirmConvertToConductSel === 0 ? 1 : 0; S.screenDirty = true; }
            } else if (S.menuInfoLines.length > 0) {
                /* Single-button INFO dialog — no selection to toggle; swallow jog turns. */
            } else if (S.confirmExportCondPhase) {
                const delta = decodeDelta(d2);
                if (delta !== 0) { S.confirmExportCondSel = (S.confirmExportCondSel + (delta > 0 ? 1 : 2)) % 3; S.screenDirty = true; }
            } else if (S.confirmExport) {
                const delta = decodeDelta(d2);
                if (delta !== 0) { S.confirmExportSel = S.confirmExportSel === 0 ? 1 : 0; S.screenDirty = true; }
            } else if (S.confirmXpose) {
                const delta = decodeDelta(d2);
                if (delta !== 0) { S.confirmXposeSel = S.confirmXposeSel === 0 ? 1 : 0; S.screenDirty = true; }
            } else if (S.globalMenuState.editing) {
                const delta = decodeDelta(d2);
                if (delta !== 0) {
                    const item = S.globalMenuItems[S.globalMenuState.selectedIndex];
                    if (item && item.type === 'value') {
                        const cur = S.globalMenuState.editValue !== null ? S.globalMenuState.editValue : item.get();
                        S.globalMenuState.editValue = Math.min(item.max, Math.max(item.min, cur + delta));
                    } else if (item && item.type === 'enum') {
                        /* Clamp, never wrap (Josh, 2026-08-23) — same law as
                         * menu_nav.adjustValue, which handles the other door
                         * into the same edit. */
                        const opts = item.options || [];
                        const idx  = opts.indexOf(S.globalMenuState.editValue);
                        const sign = delta > 0 ? 1 : -1;
                        S.globalMenuState.editValue = opts[Math.max(0, Math.min(opts.length - 1, idx + sign))];
                    }
                    S.screenDirty = true;
                }
            } else {
                handleMenuInput({
                    cc: MoveMainKnob, value: d2,
                    items: S.globalMenuItems, state: S.globalMenuState, stack: S.globalMenuStack,
                    onBack: function() { S.globalMenuOpen = false; },
                    shiftHeld: false
                });
                S.screenDirty = true;
            }
        } else {
            const delta = decodeDelta(d2);
            if (delta !== 0) {
                if (S.shiftHeld) {
                    /* Shift + jog (any view): step active track 0–7, clamp at
                     * ends. ⭑ Restored to every view on 2026-08-25: the bank
                     * picker moved onto the UNSHIFTED turn, so Shift no longer
                     * has to share this gesture with anything.
                     *
                     * ⭑ DROP the picker if it is up (Josh): pressing Shift means
                     * the jog is choosing a TRACK now, so leaving a bank list on
                     * screen — being scrolled under by a gesture that is no
                     * longer selecting banks — is a lie about what the wheel is
                     * doing. Dropped, NOT committed: the pick was abandoned, and
                     * a gesture you walked away from must not apply itself. */
                    if (S.bankPickerSel >= 0) {
                        S.bankPickerSel = -1;
                    }
                    const next = Math.min(NUM_TRACKS - 1, Math.max(0, S.activeTrack + delta));
                    if (next !== S.activeTrack) {
                        /* SOUND + CONFIG is a BANK, and a bank is PER TRACK
                         * (Josh, 2026-08-24). So this gesture closes it and the
                         * new track lands on whatever bank IT was on, exactly
                         * like every other bank. Before, ui_tick's reconcile
                         * FOLLOWED the track and re-took the bank identity, so
                         * every track you scrolled through reported SOUND +
                         * CONFIG — visible only once the screen started standing
                         * down for the switch, but true long before that.
                         *
                         * ⚠ Only THIS route. The follow is still right for the
                         * other switch sites (Shift+pad, session launchers,
                         * remote UI), where you are deep in a module's editor
                         * and switching tracks to compare two sounds is the
                         * whole point — that is what tick's reconcile is for.
                         *
                         * ⚠ Placed INSIDE the `next !== activeTrack` guard, so a
                         * clamped turn at track 0 or 7 does not close the screen
                         * for a gesture that moved nothing; and BEFORE the
                         * switch, so sound mode's queued writes flush while the
                         * outgoing track is still their target (the same
                         * ordering flushForRetarget exists to protect). */
                        /* (Leaving sound mode is _switchActiveTrack's job now —
                         * every switch route means the same thing.) */
                        extNoteOffAll();
                        handoffRecordingToTrack(next);
                        _switchActiveTrack(next);
                        if (S.trackPadMode[next] === PAD_MODE_DRUM) {
                            if (S.activeBank === 2 || S.activeBank === 4) S.activeBank = 0;
                            resyncDrumTrack(next);
                        } else {
                            if (S.activeBank === 7) S.activeBank = 0;
                            refreshPerClipBankParams(next);
                        }
                        computePadNoteMap();
                        S.seqActiveNotes.clear();
                        S.seqLastStep = -1;
                        S.seqLastClip = -1;
                        forceRedraw();
                    }
                } else if (S.sessionView && sessModeIsEq(S.sessKnobMode)) {
                    /* EQ's four pages — Low, Mid, Mid Freq, High (Josh,
                     * 2026-11-15: "just jog to switch pages"); clamped, no wrap.
                     * (Other modes: the turn walked the mixer modes until
                     * 2026-10-04 — "retire jog to switch banks"; the Session
                     * map's mixer columns pick the mode.) */
                    const _pg = Math.max(0, Math.min(SESS_EQ_PAGES - 1, (S.sessKnobMode - SESS_EQ_MODE0) + (delta > 0 ? 1 : -1)));
                    S.sessEqPage = _pg;
                    sessWalkTo(SESS_EQ_MODE0 + _pg);
                } else if (!S.sessionView && arpStepsBank(S.trackPadMode[S.activeTrack], S.activeBank)) {
                    /* SEQ ARP / LIVE ARP: three pages — the settings, Arp Steps'
                     * pitch, Arp Steps' velocity (Josh, 2026-11-20: "now that jog
                     * is free to move between pages ... off load those screens to
                     * bank pages") */
                    arpPageJog(delta);
                } else if (!S.sessionView && bankHasAltParams(S.activeTrack, S.activeBank)) {
                    /* RPT GROOVE: Velocity, then Nudge (same day); clamped */
                    const _alt = delta > 0;
                    if (_alt !== S.altMode) { S.altMode = _alt; S.screenDirty = true; }
                    armBankDisplay();
                    forceRedraw();
                } else if (!S.sessionView && S.activeBank === BANK_SOUND && soundMixJog(delta)) {
                    /* MIX's two pages (the levels, the channel strip): at rest on
                     * MIX the jog is davebox's (only the knobs reach sound mode),
                     * so the turn is offered to it here */
                } else if (S.sessionView && sessMixerVisible()) {
                } else if (loopViewActive()) {
                    /* Track View + Loop held: adjust length ±1 step */
                    const _t  = S.activeTrack;
                    if (S.recordArmed && !S.recordCountingIn) {
                        /* Block length changes during active recording */
                    } else if (S.trackPadMode[_t] === PAD_MODE_DRUM && S.activeBank !== 6) {
                        /* Drum: adjust length. In ALL LANES bank, length applies to all 32
                         * lanes atomically; in per-lane DRUM bank, just the active lane.
                         * (AUTO bank falls through to the CC-lane-length branch below — each
                         * automation param lane has its own loop length, like melodic.) */
                        const _lane = S.activeDrumLane[_t];
                        const _cur  = S.drumLaneLength[_t];
                        const _nv   = Math.max(1, Math.min(256, _cur + delta));
                        if (_nv !== _cur) {
                            S.drumLaneLength[_t] = _nv;
                            S.drumLaneLengthManuallySet[_t] = true;
                            /* Boundary page is window-aware: last absolute step is
                             * loop_start + length - 1, so the page containing it is
                             * floor((loop_start + length - 1) / 16). */
                            const _ls = S.drumLaneLoopStart[_t] | 0;
                            const _maxPage = Math.max(0, Math.floor((_ls + _nv - 1) / 16));
                            /* Show OOB step view in both modes — navigate to boundary page
                             * so the step-level OOB greying renders. */
                            S.loopJogActive = true;
                            S.loopJogLastTick = nowMs();
                            S.drumStepPage[_t] = _maxPage;
                            if (S.activeBank === 7) {
                                host_module_set_param('t' + _t + '_all_lanes_length', String(_nv));
                            } else {
                                host_module_set_param('t' + _t + '_l' + _lane + '_clip_length', String(_nv));
                            }
                            forceRedraw();
                        }
                    } else {
                    const _ac = effectiveClip(_t);
                    const _cur = S.clipLength[_t][_ac];
                    const _nv  = Math.max(1, Math.min(256, _cur + delta));
                    if (_nv !== _cur) {
                        S.clipLength[_t][_ac] = _nv;
                        S.clipLengthManuallySet[_t][_ac] = true;
                        /* Show OOB step view: navigate to boundary page (window-aware) */
                        S.loopJogActive = true;
                        S.loopJogLastTick = nowMs();
                        const _ls = S.clipLoopStart[_t][_ac] | 0;
                        S.trackCurrentPage[_t] = Math.max(0, Math.floor((_ls + _nv - 1) / 16));
                        host_module_set_param('t' + _t + '_clip_length', String(_nv));
                        forceRedraw();
                    }
                    }
                } else if (autoMenuUp()) {
                    /* The AUTOMATION menu owns the jog while it is open: the
                     * cursor, the ops, the loop value. The walk resumes when
                     * Back closes it. */
                    autoBankJog(delta);
                    S.screenDirty = true;
                    forceRedraw();
                } else if (doorScreenUp()) {
                    /* A DOOR SCREEN (AUTOMATION's menu) is a screen, not a bank
                     * on the walk: the turn does not walk off it. Back leaves. */
                }
                /* ⭑ THE JOG TURN NO LONGER SWITCHES BANKS (Josh, 2026-10-04:
                 * "i want to retire jog to switch banks and the bank column
                 * overlay") — on the card, under the overview, or the Session
                 * mixer modes. The bank map (hold or click the jog) picks. */
            }
        }
        return;
    }

}

/* SEQ ARP / LIVE ARP's pages, on the jog, clamped (no wrap): 0 the bank's
 * settings, 1 Arp Steps' pitch, 2 its velocity. Pages 1-2 are the Arp Steps
 * editor (S.stepIntervalMode — the pads edit step velocity there);
 * S.arpVelPage picks page 2 and means nothing while the editor is shut. */
export function arpPageJog(delta) {
    const pg = !S.stepIntervalMode ? 0 : S.arpVelPage ? 2 : 1;
    const np = Math.max(0, Math.min(2, pg + (delta > 0 ? 1 : delta < 0 ? -1 : 0)));
    if (np === pg) return;
    const was = S.stepIntervalMode;
    S.stepIntervalMode = np > 0;
    S.arpVelPage = np === 2;
    if (was !== S.stepIntervalMode) computePadNoteMap();   /* the pads stop playing while the editor is up */
    if (np === 0) armBankDisplay();
    S.screenDirty = true;
    forceRedraw();
}

const bankListFor  = (track) => bankListForMode(S.trackPadMode[track], track);    /* every bank the track has */

/* The session mixer MODE moves to `mode` (clamped) — the Session map's MIXER
 * column. `rest`: under the overview — nothing opens; otherwise the mixer
 * page's display window is armed. */
export function sessWalkTo(mode, rest) {
    /* A mixer mode is picked: Session leaves its MACROS bank, and the global
     * page closes NOW (the tick's arm is the backstop) — a pick under a held
     * map is followed by more taps before any tick runs. */
    if (S.sessMacros) {
        S.sessMacros = false;
        if (soundGlobalMacros()) { soundExit(); invalidateLEDCache(); }
    }
    const prev = S.sessKnobMode;
    S.sessKnobMode = Math.max(0, Math.min(SESS_KNOB_MODES.length - 1, mode | 0));
    if (S.sessKnobMode !== prev) _sessInvalidateAllLevels();
    if (!rest) armBankDisplay();
    forceRedraw();
}

/* Session's MACROS bank — the map's CTRL pad (2026-11-22). The mixer mode
 * underneath is kept; the tick opens the GLOBAL macros page at rest. `rest`
 * as sessWalkTo's. */
export function sessPickMacros(rest) {
    S.sessMacros = true;
    if (!rest) armBankDisplay();
    forceRedraw();
}

/* ---- THE BANK PAD MAP (Josh, 2026-10-02; hold only since 2026-10-13) ----
 * Hold the jog and the left 4x4 pads are the banks — tap one to land on it,
 * let go to play again. The map is up exactly as long as the jog is down:
 * there is no click that leaves it up. Everywhere the map cannot arm —
 * dialogs, menus, pickers, the module editor, a door screen, Shift / Delete
 * chords, a touched knob — the click goes to its owner on the press,
 * untouched.
 *
 * Where the map may arm: the overviews and the bank pages. */
export function bankMapArmable() {
    if (songOwnsClick()) return false;               /* the click is theirs */
    if (S.auChooser || S.auPanel) return false;      /* the Audio screens own the click */
    if (S.shiftHeld || S.deleteHeld || S.copyHeld || S.muteHeld || S.loopHeld) return false;
    if (S.knobTouched >= 0 || soundKnobTouched() || S.heldStep >= 0 || S.bankPickerSel >= 0 || S.stepIntervalMode) return false;
    if (S.moveCoRunTrack >= 0 || S.moveSettingsOpen || soundModeCovered()) return false;
    if (S.awaitingProjectSelect || S.stateLoading) return false;
    if (S.projectOpenFailed || S.projectListFailed) return false;
    if (S.backPressTick >= 0) return false;         /* Back is down: a suspend may follow */
    /* The GLOBAL macros page at rest is Session's bank, not a screen: the map
     * arms over it as it does over the track MACROS bank. */
    if (S.sessionView) return (!soundOpen() || soundGlobalMacrosOnCard()) && !S.perfViewLocked;
    /* A screen owns its click: a DOOR bank (CONFIG, AUTOMATION) is only ever
     * its screen, menu open or not, and any door screen likewise. */
    if (bankIsDoor(S.trackPadMode[S.activeTrack], S.activeBank) || autoMenuUp() || doorScreenUp()) return false;
    return !soundActive() || soundOnCard();
}

/* ⭑⭑ THE MAP OVER A SCREEN (Josh, 2026-10-07: "have jog click hold show the
 * pad map everywhere, even in menus, module editors, and immediately jump out
 * to whatever is selected").
 *
 * Where the map cannot arm on the press because a SCREEN owns the click — the
 * global menu, TRACK CONFIG and the other sound menus, the module editor, a
 * door screen, the Session FX editor — the press is held back instead
 * (S.jogDeferred): let go before JOG_HOLD_MAP_MS and the click is delivered to
 * its owner THEN, exactly as the press would have been; hold on and the map
 * paints over the screen. A pad tapped on it leaves the screen and lands on
 * that bank; letting go without a pick puts the screen back untouched.
 *
 * This says where that is allowed. Everything it refuses keeps the click on
 * the press: chords (Shift / Delete / Copy / Mute / Loop), a touched knob, a
 * held step, the picker's commit, Move's Settings, the keyboard (it reads the
 * pads), and every layer in coveredByMoreThanMenu — dialogs that must be
 * answered, pickers and placements whose pads mean something else.
 *
 * ⭑ MOVE CO-RUN is a screen like the rest (Josh, 2026-10-08): the click is
 * Move's, so the short one is passed on to Move at the release, and the map
 * shows over Move's editor (ui_corun.mjs coRunMapScreen). */
export function bankMapDeferrable() {
    if (S.shiftHeld || S.deleteHeld || S.copyHeld || S.muteHeld || S.loopHeld) return false;
    if (S.knobTouched >= 0 || soundKnobTouched() || S.heldStep >= 0 || S.bankPickerSel >= 0 || S.stepIntervalMode) return false;
    /* The Audio screens (the chooser, the AUDIO editor, WAVE) are screens like
     * any other: a short click is theirs, a hold is the map (Josh, 2026-10-28:
     * the map did not open from them). Not over a question, and not while a
     * Lazy chop has the pads. */
    if (S.auChooser || S.auPanel) return !(S.auEditor && (S.auEditor.ask || S.auEditor.mode === 'lazy'));
    if (S.moveSettingsOpen) return false;
    if (S.moveCoRunTrack >= 0) return true;
    if (S.awaitingProjectSelect || S.stateLoading) return false;
    if (S.projectOpenFailed || S.projectListFailed) return false;
    if (S.backPressTick >= 0) return false;
    if (isTextEntryActive() || coveredByMoreThanMenu()) return false;
    if (S.globalMenuOpen) return true;
    if (S.sessionView) return soundOpen() && !soundGlobalMacrosOnCard() && !S.perfViewLocked;        /* the Session FX editor, the global macros' assign screens */
    if (bankIsDoor(S.trackPadMode[S.activeTrack], S.activeBank) || autoMenuUp() || doorScreenUp()) return true;
    return soundActive() && !soundOnCard();
}

/* A screen with no click of its own shows the map on the PRESS, as a bank
 * page does — only the pick still leaves the screen first. The AUDIO editor's
 * pages (Josh, 2026-10-28: "there's a delay when entering pad map from
 * "audio" editor, but it's not necessary b/c there's no unmodified jog click
 * gesture available there"); WAVE and the chooser keep the wait: a click is
 * theirs. Returns true when the map is up. */
export function bankMapScreenNow() {
    if (!S.auPanel || S.auEditor || S.auChooser) return false;
    if (!bankMapDeferrable()) return false;           /* the chords, a touched knob */
    S.bankMapFromScreen = true;
    bankMapBegin();
    return true;
}

/* The press is taken, undecided: nothing drawn, the owner has not seen it. */
export function jogDeferBegin() {
    S.jogPressMs = nowMs();
    S.jogDeferred = true;
}
/* The undecided press is over (a release, or another input): the caller now
 * delivers the click. */
export function jogDeferTake() {
    if (!S.jogDeferred) return false;
    S.jogDeferred = false;
    S.jogPressMs = -1;
    return true;
}
/* Tick: a press held long enough over a screen becomes the map. The ORIGINAL
 * press time stays in jogPressMs, so the release sees the whole hold. */
export function checkJogHold() {
    if (!S.jogDeferred || S.clockMs - S.jogPressMs < JOG_HOLD_MAP_MS) return;
    S.jogDeferred = false;
    /* The screen changed under the press (a queued action on the tick): this
     * is no longer the screen the hand aimed at. Drop it — no map, no click. */
    if (!bankMapDeferrable()) { S.jogPressMs = -1; return; }
    S.bankMapFromScreen = true;
    S.bankMapKind = S.sessionView ? 'session' : 'track';
    bankMapArm();
}
/* A pick from a map that is up over a screen: leave the screen first, the way
 * a held Back does — every layer at once, edits flushed, confirms answered No.
 * A door screen is the exception: the pick itself restores where you came in
 * from (bankMapPadTap), and tearing it down here would change bank twice. */
function bankMapLeaveScreen() {
    if (!S.bankMapFromScreen) return;
    S.bankMapFromScreen = false;
    if (doorScreenUp()) return;
    /* Out of co-run a pick lands where it points — never back in the sound
     * menu the co-run was entered from. */
    if (S.moveCoRunTrack >= 0) S.moveCoRunOrigin = 'track';
    _tearDownToOverview();
}

/* ⭑⭑ THE JOG HELD IS THE MAP (Josh, 2026-10-04: "hold jog instantly peek the
 * pad map"; 2026-10-13: the hold is the only way in — the click that left it
 * up is retired). Where the map can arm, the jog PRESS paints it at once and
 * the release puts it away (bankMapRelease). In an armable context the plain
 * click has no other meaning — every click owner (pickers, confirms, menus,
 * dialogs, AUTOMATION, the Delete chords, a touched knob) is excluded by
 * bankMapArmable. */
export function bankMapBegin() {
    S.jogPressMs = nowMs();
    S.bankMapKind = S.sessionView ? 'session' : 'track';
    bankMapArm();
}

/* Note/Session under a held map (ui.js): the view switched with the map put
 * away, and it comes back as the NEW view's map under the same hold — the
 * original press time kept, so the release still sees the whole hold. Where
 * the new view cannot take a map (a chord, the Session FX editor, a locked
 * Performance view) it stays away, and the jog's release is inert. */
export function bankMapFollowView(pressMs) {
    if (S.bankMapUp) return;
    /* A sound bank (MIX / SOUND / CONFIG card) keeps the sound menu open under
     * Track View, and the tick closes it a frame AFTER a view switch (the
     * "sound mode follows the view" check in ui_tick). Until then Session
     * reads it as its FX editor owning the jog and refuses the map — seen on
     * the device. Close it now, the same call the tick makes, which keeps the
     * track's bank. */
    if (soundOpen() && soundEnteredInSession() !== S.sessionView) { soundExit(); invalidateLEDCache(); }
    if (!bankMapArmable()) return;
    S.jogPressMs = pressMs >= 0 ? pressMs : nowMs();
    S.bankMapKind = S.sessionView ? 'session' : 'track';
    bankMapArm();
}

/* The jog let go: the map goes, however short the hold was. */
export function bankMapRelease() {
    /* A MENU pad tapped during the hold opens now, on the release. */
    const menu = S.bankMapDeferred;
    if (menu) { S.bankMapDeferred = null; runBankMapMenu(menu); return; }
    bankMapEnd();
    bankMapTouchResume();
}

/* The click came up but the finger is still on the jog (Josh, 2026-10-15:
 * "when i let go of the click hold but am still touching jog i should land
 * with the oled on any bank that shows itself on jog touch"). A pick from a
 * map over a screen tears the screen down, and that teardown forgets the
 * touch; a touch that began inside a screen was never recorded at all. So
 * the touch is re-armed from the finger itself — but only where you LANDED
 * on the overview: a screen you are still on is not a bank. */
function bankMapTouchResume() {
    if (!S.jogTouchPhys || S.jogTouched || S.shiftHeld || S.globalMenuOpen) return;
    if (soundActive() || doorScreenUp() || S.moveCoRunTrack >= 0) return;
    S.jogTouched = true;
    forceRedraw();
}

/* Paint the map: OLED + pads. Every pad still down is let go through the real
 * release path first, so nothing sticks and the chord / drum books close. */
export function bankMapArm() {
    if (S.bankMapUp) return;
    S.bankMapUp = true;
    coRunMapScreen(true);
    for (const n of Array.from(S.padPhysDown)) {
        _onPadRelease(0x80, n, 0);
        S.bankMapSwallow.add(n);
    }
    computePadNoteMap();
    invalidateLEDCache();
    forceRedraw();
}

/* The map goes (the jog let go, or something ended the hold). Idempotent. */
export function bankMapEnd() {
    S.bankMapDeferred = null;
    S.jogDeferred = false;
    S.bankMapFromScreen = false;
    if (S.jogPressMs < 0 && !S.bankMapUp) return;
    const wasUp = S.bankMapUp;
    S.jogPressMs = -1;
    S.bankMapUp = false;
    S.bankMapKind = null;
    if (wasUp) {
        coRunMapScreen(false);
        computePadNoteMap();
        invalidateLEDCache();
    }
    forceRedraw();
}

/* A pad pressed while the map is up: a map tap. The dark pads do nothing.
 * The map stays up until the jog is let go, so several picks can follow one
 * another under one hold. */
/* Would a tap on this pad of the map do anything? The same lookups the tap
 * makes, asked first. */
function bankMapPadActs(note) {
    const cell = bankMapCellForPad(note);
    if (!cell) return false;
    /* The right 4x4: the module pads, on the track map. */
    if (cell.col > 3) return S.bankMapKind !== 'session' &&
        !!bankMapModuleAt(S.trackRoute[S.activeTrack], S.trackPadMode[S.activeTrack], cell.col, cell.row, S.activeTrack);
    if (S.bankMapKind === 'session') {
        if (cell.col === 0) return SESS_PAD_MAP.mixer.modes[cell.row] !== undefined;
        if (cell.col === SESS_PAD_MAP.strip.col) return SESS_PAD_MAP.strip.modes[cell.row] !== undefined;
        if (cell.col === SESS_PAD_MAP.ctrl.col) return !!SESS_PAD_MAP.ctrl.names[cell.row];
        if (cell.col === SESS_PAD_MAP.fx.col) return !!SESS_PAD_MAP.fx.buses[cell.row];
        return false;
    }
    const t = S.activeTrack;
    if (bankPadMapActionAt(S.trackPadMode[t], cell.col, cell.row)) return true;
    return bankPadMapCellAt(S.trackPadMode[t], t, cell.col, cell.row) !== null;
}
export function bankMapPadTap(note) {
    S.bankMapSwallow.add(note);
    /* Only a pad that DOES something leaves the screen under the map: the
     * right 4x4 and the dark cells are dead, and a dead tap must cost nothing. */
    if (S.bankMapFromScreen && !bankMapPadActs(note)) return;
    /* INST in co-run is the screen you are on: nothing to leave for. */
    if (S.moveCoRunTrack >= 0 && S.bankMapKind !== 'session') {
        const c = bankMapCellForPad(note);
        if (c && bankPadMapActionAt(S.trackPadMode[S.activeTrack], c.col, c.row) === 'inst') return;
    }
    bankMapLeaveScreen();
    /* From an overview a pick moves the bank underneath (the rest walk); from
     * a shown card the card follows, as a turn there does. */
    const pickRest = S.sessionView ? !sessMixerVisible() : !bankCardVisible();
    const cell = bankMapCellForPad(note);
    if (!cell) return;
    if (cell.col > 3) {
        /* ⭑ A MODULE PAD (Josh, 2026-10-15): a menu pad like INST — it waits
         * for the jog's release, then opens that editor. The map's OLED does
         * not show these, so the pad says what it is, as a track pick does. */
        if (S.bankMapKind === 'session') return;
        const t = S.activeTrack;
        const m = bankMapModuleAt(S.trackRoute[t], S.trackPadMode[t], cell.col, cell.row, t);
        if (!m) return;
        if (m.comp === 'slices') {
            /* the same door as the left map's SLICES */
            bankMapMenuTap({ kind: 'slices', col: cell.col, row: cell.row });
            shortcutPopup(m.label, trackInstrName(t));
            return;
        }
        bankMapMenuTap({ kind: 'module', comp: m.comp, col: cell.col, row: cell.row });
        shortcutPopup(m.label, bankMapModuleName(t, m.comp));
        return;
    }
    if (S.bankMapKind === 'session') {
        if (cell.col === 0) {
            const mode = SESS_PAD_MAP.mixer.modes[cell.row];
            if (mode !== undefined) { bankMapCancelMenu(); sessWalkTo(mode, pickRest); }
        } else if (cell.col === SESS_PAD_MAP.strip.col) {
            /* EQ opens on the band last turned to (the jog walks the four);
             * COMPRESS is one page */
            const mode = SESS_PAD_MAP.strip.modes[cell.row];
            if (mode !== undefined) {
                bankMapCancelMenu();
                sessWalkTo(mode === SESS_EQ_MODE0 ? SESS_EQ_MODE0 + Math.max(0, Math.min(SESS_EQ_PAGES - 1, S.sessEqPage | 0)) : mode, pickRest);
            }
        } else if (cell.col === SESS_PAD_MAP.ctrl.col) {
            /* MACROS: a bank pad, immediate like a mixer mode */
            if (SESS_PAD_MAP.ctrl.names[cell.row]) { bankMapCancelMenu(); sessPickMacros(pickRest); }
        } else if (cell.col === SESS_PAD_MAP.fx.col) {
            const bus = SESS_PAD_MAP.fx.buses[cell.row];
            if (bus) bankMapMenuTap({ kind: 'bus', bus, col: cell.col, row: cell.row });
        }
        return;
    }
    const t = S.activeTrack;
    const act = bankPadMapActionAt(S.trackPadMode[t], cell.col, cell.row);
    if (act === 'inst' || act === 'wave' || act === 'slices') {
        /* SLICES is a Slice clip's (the pad is dark on a Loop clip) */
        if (act === 'slices' && !audioSliceMode(t)) return;
        bankMapMenuTap({ kind: act, col: cell.col, row: cell.row });
        return;
    }
    const b = bankPadMapCellAt(S.trackPadMode[t], t, cell.col, cell.row);
    if (b === null) return;
    /* ⭑ DOORS are SCREENS, never the bank you are on (Josh, 2026-10-03) — and
     * a pick clicks straight INTO them ("actually get clicked into"). */
    if (bankIsDoor(S.trackPadMode[t], b)) {
        bankMapMenuTap({ kind: 'door', bank: b, col: cell.col, row: cell.row });
        return;
    }
    bankMapCancelMenu();
    /* A bank picked from a door screen lands as if from where you came in. */
    let rest = pickRest;
    if (doorScreenUp()) {
        const r = S.doorReturn;
        S.doorReturn = null;
        S.bankCardLatched = r.latched;
        rest = !r.latched;
        if (!r.latched) standDownBankDisplay(true);
    }
    S.bankPickerSel = bankListFor(t).indexOf(b);
    applyBankPick(rest);
}

/* ⭑ A TRACK BUTTON (Josh, 2026-10-08, moved to the steps 2026-10-14: "move
 * the track selectors off of the pads on the right 4x4 and down to step
 * buttons one through 8. should work the same way with the same leds"): on
 * the track map, Steps 1-8 switch track. Like a bank pad: the map stays and
 * repaints for the new track, so the bank you wanted there is the next tap.
 * Steps 9-16 are dark and do nothing while the map is up. */
export function bankMapStepTap(note) {
    S.bankMapSwallow.add(note);
    const nt = bankMapTrackForStep(note);
    if (nt < 0 || nt >= NUM_TRACKS || nt === S.activeTrack) return;
    bankMapLeaveScreen();
    bankMapCancelMenu();
    selectTrackFromPad(nt);
    /* The map's OLED does not name the track, so say it: the notice card,
     * over the map, for a glance (Josh, 2026-10-08: "a very brief
     * 'Track [n]' pop-up" · "under the track line ... the full name of
     * the instrument/destination"). */
    shortcutPopup('TRACK ' + (nt + 1), trackInstrName(nt));
    invalidateLEDCache();
    forceRedraw();
}

/* ⭑ MENU PADS — CONFIG, AUTOMATION, INST, and Session View's MASTER / SEND A /
 * SEND B — open a SCREEN, which takes the OLED and ends the map. They wait for
 * the jog's release (Josh, 2026-10-04: "when pad bank map is momentary, can we
 * hold the menu entries ... until release of jog to allow ALL pads to be
 * tapped through without exiting map"): the tap only marks the pad (White,
 * the filled box), a later tap replaces it — a bank tap cancels it — and
 * letting go opens it. */
function bankMapMenuTap(a) {
    S.bankMapDeferred = a;
    invalidateLEDCache();
    forceRedraw();
}
function bankMapCancelMenu() {
    if (!S.bankMapDeferred) return;
    S.bankMapDeferred = null;
    invalidateLEDCache();
}
/* The map goes first: a screen now owns the OLED, and the INST crumb records
 * where you were under it. (No door screen to close for INST: the map never
 * opens over one.) */
function runBankMapMenu(a) {
    const t = S.activeTrack;
    bankMapLeaveScreen();
    bankMapEnd();
    /* Any pick off the map leaves a lane jump's destination — even one that
     * re-opens the editor the jump landed on (Josh, 2026-10-20, on device:
     * Shift + click to the instrument, then the map's INSTRUMENT kept the
     * steps on the lane). The module pads pick no bank, so applyBankPick's
     * clear never runs for them. */
    autoLanePinClear();
    /* ...and leaves AUTOMATION itself (Josh, 2026-10-20: "BACK from
     * instrument mode puts me back into the automation list"): a module or
     * INST pick from the AUTOMATION door gives the door's bank back first, so
     * the editor opens over the bank you came in from and Back returns there. */
    if ((a.kind === 'module' || a.kind === 'inst' || a.kind === 'wave' || a.kind === 'slices') && doorScreenUp() &&
            S.doorReturn && S.doorReturn.door === BANK_AUTOMATION) {
        if (soundOpen()) soundExit();
        closeDoorScreen();
    }
    if (a.kind === 'bus') { soundEnterBusFx(a.bus); return; }
    if (a.kind === 'inst' || (a.kind === 'module' && a.comp === 'synth')) { openTrackInstrument(); return; }
    if (a.kind === 'wave' || a.kind === 'slices') {
        /* the SAMPLE / SLICES editor (Audio): the clip's sample or its chops */
        if (soundOpen()) soundExit();
        if (S.auPanel) closeAudioPanel();
        openWave(t, a.kind === 'slices' ? 'slices' : 'sample');
        forceRedraw();
        return;
    }
    if (a.kind === 'module') { openTrackModule(a.comp); return; }
    if (a.bank === BANK_CONFIG) {
        /* TRACK CONFIG: the menu, over whatever bank you are on; Back from its
         * top returns there. */
        closeDoorScreen();
        if (soundOpen() && !soundIsGlobal()) soundShowMenu();
        else { S.pendingSoundEnterTrack = t; S.pendingSoundEnterMenu = true; }
    } else {
        openDoorScreen(a.bank);      /* AUTOMATION's menu */
    }
}

/* A bank knob's turn, heard by the automation owner as its seq: target — a
 * held step locks it, Record takes it, a plain turn is a plain turn — exactly
 * as the macro pointing at the same parameter (Josh, 2026-09-03). No-op for a
 * knob that is not on the list. */
function seqAutoEdit(track, bank, k, altMode, nv, cur) {
    const tg = seqAutoTargetForKnob(track, bank, k, altMode);
    if (!tg) return;
    automationParamEdit(track, effectiveClip(track), 'seq', tg.slice(4), String(nv), String(cur));
}

/* Commit the picker's selection: the same work an unshifted jog step does when
 * it lands on that bank, including the deferred entry for SOUND + CONFIG (the
 * screen has to be re-entered — BANKS[11] draws nothing on its own).
 * `rest`: the walk under the overview — no display window, a SILENT sound
 * entry (it opens resting; the card is not shown). */
export function applyBankPick(rest) {
    const t = S.activeTrack;
    S.doorReturn = null;          /* a bank chosen any other way ends a door screen's way home */
    const cyc = bankListFor(t);   /* bankPickerSel indexes the track's FULL list: doors included */
    const idx = S.bankPickerSel;
    S.bankPickerSel = -1;
    if (idx < 0 || idx >= cyc.length) return;
    const next = cyc[idx];
    autoLanePinClear();                /* a bank chosen by hand ends a lane jump's pin */
    /* SOUND + CONFIG and MACROS are banks like any other (2026-09-24): recorded
     * and saved the moment the walk lands, exactly as below. Their screens are
     * sound mode's, so a closed mode is queued to open on the next tick (entry
     * reads the chain on the tick budget); an open one switches card in place. */
    if (isSoundBank(next)) {
        if (soundOpen() && !soundIsGlobal()) {
            soundSetBank(next);
        } else {
            S.activeBank = next;
            S.trackActiveBank[t] = next;
            S.globalMenuOpen = false;
            S.lastSentMenuEditValue = null;
            S.pendingSoundEnterTrack = t;
            if (rest) S.pendingSoundEnterSilent = true;
        }
        if (!rest) armBankDisplay();
        writeSidecar();
        S.screenDirty = true;
        forceRedraw();
        return;
    }
    if (next === S.activeBank) { forceRedraw(); return; }
    autoBankReset();                          /* the AUTOMATION menu does not survive a walk */
    /* ⚠⚠ LEAVE sound mode when the walk lands on a different bank. While it is
     * active it OWNS the bank identity and re-asserts BANK_SOUND on the next
     * tick — so without this the jog appears to walk away and then snaps
     * straight back to the prompt (Josh, on device). The old bank-walk exit
     * lived in soundOnCC's left-turn-off-the-top-row branch; the prompt hands
     * the jog back instead, so the exit has to live where the bank is actually
     * committed. */
    if (soundOpen()) soundExit();
    /* ...and a sound entry still QUEUED from the detent before is cancelled
     * the same way: two quick detents across MACROS (LIVE ARP → MACROS →
     * AUTOMATION before a tick) otherwise opened sound mode over AUTOMATION,
     * because the tick's entry does not look at the bank. */
    S.pendingSoundEnterTrack = -1;
    S.pendingSoundEnterSilent = false;
    S.pendingSoundEnterMenu = false;
    S.activeBank = next;
    S.trackActiveBank[t] = next;
    readBankParams(t, next);
    if (!rest) armBankDisplay();
    writeSidecar();
    forceRedraw();
}

/* ⭑ THE LANE JUMP (plan 6c2, Josh 2026-09-11: "Shift+automation lane in
 * automation menu top level jumps to the bank/mode with that param on it").
 * Where a lane's parameter lives, by the kind of target:
 *   seq:<t>:<key>          -> that davebox BANK's card (SEQ_AUTO_TARGETS)
 *   <slot>:<comp>:<key>    -> the module editor for <comp>, on the page holding <key>
 *   <slot>:slot:… / move_fx -> SOUND + CONFIG (the track's levels and its Move bus)
 *   cc:N / at / pb         -> MACROS (where MIDI targets are mapped)
 *   mac:<t>:<knob>         -> MACROS (a SnapMorph knob's position)
 * RULED: Back from the destination returns to the AUTOMATION menu, cursor on
 * the lane — once; after that the destination's Back is its own again. */
function autoLaneJump() {
    const j = autoBankJumpTarget();
    if (!j) return;
    const t = S.activeTrack, tgt = String(j.target);
    const soundCard = (macros) => {
        /* The ordinary deferred entry (the bank walk's), which already picks
         * the track's flavour — chain or Move bus — and can land on MACROS.
         * Stamped with the SAME return crumb Shift+Note's hold uses, plus the
         * lane: soundGestureReturn brings you back into the menu. */
        S.genReturn = { track: t, wasActive: false, view: -1, latched: true, autoSel: j.sel };
        autoLanePinJump(tgt, 'sound', -1);   /* the steps keep the lane until the crumb is spent */
        /* Recorded where it lands, like the davebox-bank jump below (2026-09-24). */
        if (soundOpen()) soundExit();
        S.activeBank = macros ? BANK_MACROS : BANK_SOUND;
        S.trackActiveBank[t] = S.activeBank;
        S.globalMenuOpen = false;
        S.lastSentMenuEditValue = null;
        S.pendingSoundEnterTrack = t;
        armBankDisplay();
        writeSidecar();
    };
    if (midiTargetIsMidi(tgt)) { soundCard(true); return; }
    if (tgt.indexOf('seq:') === 0) {
        const st = SEQ_AUTO_TARGETS[tgt.split(':')[2]];
        if (!st) { showActionPopup('NO EDITOR'); return; }
        /* an Audio clip's Dir is its CLIP bank's K7: that bank, as a sequence's knob */
        const jb = (st.bank === AU_AUTO_BANK && st.field === 'dir') ? 0 : st.bank;
        if (auAutoBank(jb)) {
            /* an Audio clip's sound: SAMPLE (ALL SLICES': SLICES), over the
             * AUTOMATION bank — its Back comes back here */
            if (soundOpen()) soundExit();
            if (S.auPanel) closeAudioPanel();
            openWave(t, st.bank === AU_AUTO_BANK ? 'sample' : 'slices');
            /* ...on the page its knob is on */
            if (S.auEditor && isSlicerTrack(t)) S.auEditor.page = slcPageForLane(st.field, st.bank === AU_AUTO_BANK);
            else if (S.auEditor && st.bank === AU_AUTO_BANK) {
                const pg = [0, 1, 2].find((p) => auPageFields(p).includes(st.field));
                if (pg != null) S.auEditor.page = pg;
            }
            forceRedraw();
            return;
        }
        /* A davebox bank is not sound mode: it gets its own one-shot crumb,
         * spent by the next track-view Back (see _handleBack). */
        S.autoReturn = { track: t, bank: jb, sel: j.sel };
        autoLanePinJump(tgt, 'auto', jb);   /* before the reset forgets the lane's page */
        autoBankReset();
        S.activeBank = jb;
        S.trackActiveBank[t] = jb;
        readBankParams(t, jb);
        armBankDisplay();
        return;
    }
    const home = laneHome(tgt, t);
    if (!home) { showActionPopup('NO EDITOR'); return; }
    if (home.kind === 'level' || home.kind === 'macros') { soundCard(home.kind === 'macros'); return; }
    if (soundJumpToParam(t, home.comp, home.key, j.sel)) autoLanePinJump(tgt, 'sound', -1);
    else showActionPopup('NOT LOADED');
}

/* ⭑ THE SHIFT EDGE HAS ONE OWNER.
 *
 * Called by the CC 49 handler and by the tick's stuck-modifier reconcile, which
 * heals a Shift RELEASE that never arrived. Those two must do the SAME work: a
 * heal that only cleared `shiftHeld` would leave the volume claim raised, the
 * pending level unsaved and the pad map suppressed — a subtler wrong state than
 * the stuck LEDs it was fixing.
 *
 * Why a release can go missing: the shim publishes hardware MIDI to us through a
 * 64-slot ring that DROPS SILENTLY when full, and the consumer drains it only
 * between JS callbacks. A volume gesture is the worst case — a CC 79 detent
 * stream plus capacitive touch, with per-detent work on our side. A dropped
 * PRESS is self-healing (press again); a dropped RELEASE latches forever.
 * Reported by Josh 2026-08-25: the Shift+bottom-row track LEDs kept animating
 * after Shift was released. [[schwung-blocked-tick-drops-midi-releases]] had
 * predicted exactly this for the held-modifier flags and was waiting for a repro. */
/* ⭑ ONE line per session, the first time Shift is seen at all.
 *
 * It answers a question nothing else can: the test harness injects CC 49 and
 * NOTHING observable moves, and we cannot tell "dAVEBOx never received it"
 * from "it received it and something downstream ate the chord". The shim's own
 * shift flag is no help — it is written only from the raw hardware buffer, so
 * an injected press can never set it and it reads 0 either way.
 *
 * Once per session, not per press: Shift is pressed constantly in ordinary
 * use, and a per-press line would be noise that buys nothing after the first. */
/* ⚠ held=TRUE only. The first cut logged the first CALL, and the module calls
 * this on ITSELF at startup to clear the flag (ui_tick, ui_corun) — so it fired
 * twice with held=false seven seconds into the session and spent its one shot
 * before any press could arrive. A probe that answers at the wrong moment reads
 * exactly like a probe that answered. Only a PRESS can set held true. */
let _shiftPressSeen = false;
let _sessLoopShiftPress = false;   /* Session View: this Loop press was Shift+Loop (the latch toggle) */

/* Co-run cedes Shift to Move (ui_corun.mjs), so CC 49 no longer reaches us
 * there. Follow the PHYSICAL Shift instead — the shim reads it from the
 * hardware buffer before routing and publishes it in shared memory, so this is
 * a memory read, not a round trip. Called before every incoming message and on
 * every tick while a track co-run is up, so a Shift+step press sees Shift held.
 * Outside co-run it does nothing: CC 49 is ours there and drives the edge. */
export function syncCoRunShift() {
    if (S.moveCoRunTrack < 0) return;
    const phys = !!shadow_get_shift_held();
    if (phys !== !!S.shiftHeld) { S.autoShiftTap = null; applyShiftEdge(phys); }
}

export function applyShiftEdge(held) {
    if (held && !_shiftPressSeen) {
        _shiftPressSeen = true;
        console.log('dbx: SHIFT PRESS reached the module');
    }
    S.shiftHeld = held;
    /* THE SHIFT TAP (Josh, 2026-10-21: "how about hold step, and tapping
     * shift ... toggles between point or punch"): with a step held, Shift
     * pressed and released with nothing else done meanwhile flips what the
     * hold writes. A knob turned while it is down is fine control and a button
     * with it is a chord (ui.js marks either), so neither is a tap. No timer.
     * A release the input ring dropped is healed by a path that clears the
     * tap first — a heal is not a tap. */
    if (held) S.autoShiftTap = S.heldStep >= 0 ? { turned: false } : null;
    else if (S.autoShiftTap) {
        const tap = S.autoShiftTap;
        S.autoShiftTap = null;
        if (!tap.turned && S.heldStep >= 0) automationShiftTap();
    }
    soundShiftEdge(held);      /* sound mode's own copy: it sees the CC only when it is steering */
    S.screenDirty = true;      /* the overview footer names the Shift chords while it is held (2026-09-05) */
        /* Shift IS the volume-knob claim (Josh, 2026-08-24): while held, Move's
         * native main output stands aside and CC 79 becomes the ACTIVE TRACK's
         * volume — in every view. Claimed on the press so the very first detent
         * cannot leak into Move's master; the release ends the gesture: the
         * per-gesture level cache drops (an edit made elsewhere is re-read next
         * time, never assumed) and the save lands once, not per detent. */
        engineVolBlock(S.shiftHeld);
        if (!S.shiftHeld) {
            S.tvSeeded = false;
            S.tvExtWarned = false;
            if (S.tvDirty) S.tvSavePending = true;
            soundVolGestureEnd();
        }
        /* PHASE-1: re-push padmap on Shift transitions so DSP on_midi sees
         * all-0xFF while Shift is held (suppress pad-shortcut notes) and
         * the real map again on release. See computePadNoteMap mute logic. */
        computePadNoteMap();
        /* Shift in Track View is a track-switch modifier (Shift+jog),
         * not a param gesture. Cancel any transient param-bank display on BOTH
         * Shift edges so the OLED stays on the track overview while switching —
         * the usual gesture touches the jog (jogTouched→bank view) before pressing
         * Shift, and Shift-press never cleared it before. Mirrors the jog-release
         * clear in the MoveMainTouch handler. */
        /* ⚠ A teardown on an input edge — see standDownBankDisplay: it declines
         * if this same pass armed the window (the Shift+click latch arms it) or
         * if the card is latched. This site does NOT re-implement either rule. */
        /* …except while a step is held: the readout a lock turn armed must
         * survive a Shift tap. */
        if (!S.sessionView) { S.jogTouched = false; if (S.heldStep < 0) standDownBankDisplay(); }
        /* Arp step editor: Shift flips the Pitch <-> Velocity page — redraw on
         * both edges so the flip is immediate. */
        if (S.stepIntervalMode && !S.sessionView) forceRedraw();
        /* The Shift-RELEASE deferral that used to live here is gone (P8a 1b).
         * It existed because Shift+Note/Session on a Move-routed track went
         * straight into co-run, where the shim starts forwarding Shift to Move
         * firmware — so a still-held Shift leaked. That gesture now opens the
         * Move flavour of SOUND MODE, which forwards nothing, and both routes
         * fire on the PRESS like every other entry. */
        if (!S.sessionView) forceRedraw();
}

function _onCC_buttons(d1, d2) {
    if (d1 === MoveShift) {
        applyShiftEdge(d2 === 127);
    }

    if (d1 === MoveDelete) {
        S.deleteHeld = d2 === 127;
        S.screenDirty = true;     /* a footer may name Delete's gesture (the snapshot layer's STEP CLEAR) */
        /* delete_held now rides as the 34th token in the tN_padmap payload
         * (computePadNoteMap), so it shares the tick-based self-heal and
         * avoids the onMidiMessage coalescing risk the old separate
         * t0_delete_held push had. */
        computePadNoteMap();
    }

    if (d1 === MoveCopy) {
        /* ⚠⚠ In Move co-run, Copy is FORWARDED to Move rather than handled here
         * (Josh, 2026-08-24: "mute + pad works to mute move pads natively. so
         * copy should too, right?").
         *
         * It cannot be ceded through the mask: the framework's legacy carve-out
         * (corun_event_owner) keeps the EDIT group — Copy, Delete, Undo,
         * Capture — with the TOOL regardless of keep_mask, so Move firmware
         * never sees CC 60 no matter what we declare. Mute works today because
         * CC 88 is outside that group and cedes normally, and because pad
         * presses are already injected to Move. So Copy takes the same road as
         * the pads: inject it.
         *
         * ⭑ And stand OUR gesture down while we do — davebox owning Copy AND
         * forwarding it would run both copies off one press, on a surface where
         * the pad taps are already going to Move. */
        if (S.moveCoRunTrack >= 0) {
            move_midi_inject_to_move([0x0B, 0xB0, MoveCopy, d2 & 0x7F]);
            if (S.copyHeld || S.copySrc) {
                S.copyHeld = false;
                S.copySrc = null;
                invalidateLEDCache();
                computePadNoteMap();
            }
        } else {
            S.copyHeld = d2 === 127;
            if (!S.copyHeld) {
                S.copySrc = null;
                invalidateLEDCache();
            }
            computePadNoteMap();
        }
    }

    if (d1 === MoveMute) {
        /* Schwung chain-edit co-run: Mute is the host-side slot-bypass modifier
         * (Mute + jog-click bypasses the focused chain component, handled in
         * shadow_ui). Cede it entirely — dAVEBOx ignores Mute as its own
         * track-mute modifier while chain-edit co-running, so it never holds a
         * muteHeld state that would re-fire its own mute gestures. */
        {
            S.muteHeld = d2 === 127;
            if (d2 === 127) S.muteUsedAsModifier = false;
            if (S.sessionView) invalidateLEDCache();
            computePadNoteMap();
        }
    }

    if (d1 === MoveCapture) {
        if (d2 === 127) {
            S.captureHeld           = true;
            S.captureUsedAsModifier = false;
            S.captureHeldAt         = nowMs();   /* the hold → the snapshot layer (ui_devsnap) */
            /* Press also cancels in-flight bake dialogs — symmetric with
             * Sample's press behavior. (Scene-bake-picker cancel lives in the
             * any-button guard in _onCCMsg; merge-placement cancel is Record.) */
            if (S.confirmBake)            { S.confirmBake            = false; S.captureUsedAsModifier = true;
                                            S.confirmBakeDrumLoopOpen = false; S.confirmBakeWrapPhase = false; }
            if (S.confirmBakeScene)       { S.confirmBakeScene       = false; S.captureUsedAsModifier = true; }
            if (sampleFlowUp())           { closeSampleFlow();                S.captureUsedAsModifier = true; }
            computePadNoteMap();
            forceRedraw();
        } else {
            S.captureHeld = false;
            S.captureHeldAt = -1;
            /* The SNAPSHOT layer (item 18): Capture held past the threshold in
             * session view opened it (ui_tick), and marked Capture used, so the
             * release below does nothing but close the layer. */
            if (devSnapOpen()) devSnapLeave();
            /* Bare-tap release — Capture is CAPTURE-ONLY (bake lives on
             * Sample, Live Merge on Shift+Record):
             *   Shift+Capture          → discard buffered capture input (Move parity)
             *   buffered capture input → retrospective Capture commit into the
             *                            focused clip (Move-style Capture MIDI)
             *   nothing buffered       → hint popup.
             * Suppressed when Capture was used as a modifier (scene capture via
             * Capture+row, drum-lane select via Capture+pad). */
            if (!S.captureUsedAsModifier && S.shiftHeld) {
                if (S.capturePending > 0 || S.paCapturePending > 0) {
                    if (S.capturePending > 0)
                        S.pendingDefaultSetParams.push({
                            key: 't' + S.activeTrack + '_capture_clear', val: '1' });
                    /* Shift+Capture discards the knob sweeps too — one buffer
                     * to the user, so one gesture clears it (plan 6e). */
                    if (S.paCapturePending > 0) automationCaptureClear(S.activeTrack);
                    S.capturePending   = 0;
                    S.paCapturePending = 0;
                    showActionPopup('CAPTURE', 'Input cleared');
                }
                S.captureUsedAsModifier = true;   /* consume the tap */
            }
            if (!S.captureUsedAsModifier) {
                const _ct = S.activeTrack;
                const _fc = S.trackActiveClip[_ct];
                if (S.capturePending <= 0 && S.paCapturePending <= 0) {
                    showActionPopup('CAPTURE', 'Nothing buffered', 'Play pads first');
                } else if (S.playing) {
                    /* Overdub into the focused clip (raw timing, no quantize) —
                     * notes AND the knob sweeps that were heard alongside them,
                     * in one tap (plan 6e, Josh's ruling). Either half may be
                     * empty; only what is buffered is committed. */
                    if (S.capturePending > 0) {
                        S.pendingDefaultSetParams.push({
                            key: 't' + _ct + '_capture_commit', val: String(_fc) });
                        S.captureCommitAwait = 40;
                        if (S.paCapturePending > 0) automationCaptureCommitAfterNotes(_ct, _fc);
                    } else if (S.paCapturePending > 0) {
                        automationCaptureCommit(_ct, _fc);
                    }
                    S.capturePending   = 0;
                    S.paCapturePending = 0;
                } else if (!trackClipHasContent(_ct, _fc)) {
                    /* Stopped, focused clip empty → commit there (empty session =
                     * detect+set tempo; non-empty session = warp to fit tempo;
                     * the DSP picks the mode). */
                    S.pendingDefaultSetParams.push({
                        key: 't' + _ct + '_capture_commit', val: String(_fc) });
                    S.capturePending     = 0;
                    S.captureCommitAwait = 40;
                } else {
                    /* Stopped, focused clip occupied → pick an empty destination
                     * (Session View, empty clips on this track blink). */
                    S.capturePlaceTrack = _ct;
                    if (!S.sessionView) {
                        S.sessionView     = true;
                        S.heldStep        = -1; S.heldStepBtn = -1; S.stepReveal = false;
                        S.heldStepNotes   = []; S.stepWasEmpty = false;
                        S.stepWasHeld     = false;
                    }
                    invalidateLEDCache();
                    S.screenDirty = true;
                }
            }
            computePadNoteMap();
            forceRedraw();
        }
        return;
    }

    /* Move's Menu button (CC 50) is in CORUN_KEEP_DEFAULT so the shim routes
     * it to us during co-run — which makes it the ONLY button dAVEBOx can put an
     * exit on that Move firmware does not need for itself. */


    /* Note/Session view toggle: Shift+press = open global menu (Track View only);
     * tap = switch view; hold = session overview */
    if (d1 === MoveNoteSession) {
        /* ⭑ MOVE CO-RUN: Menu is THE WAY OUT, and it returns you where you came
         * in from (P8a 1d).
         *
         * Back cannot do this. **Move owns Back**, because it needs it to walk
         * its own menus, and there is no way to tell when it is at the top of
         * its structure (Josh, hardware, 2026-08-11) — so a Back intercept would
         * either steal Move's navigation or never fire. Menu is free.
         *
         * This REPLACES Menu-opens-the-FX-bus-picker. That was the buses' only
         * entry point, which is exactly why 1d had to wait for 1b: the Move
         * buses now live in their track's sound mode, which is also where this
         * exit returns you. Nothing is orphaned.
         *
         * Step 3 keeps working as the second exit (ui_input_pads.mjs) — it lands
         * on track view, since it is a step-grid affordance, not a return. */
        /* ⭑ And it lands on SESSION VIEW, like everywhere else (Josh,
         * 2026-09-30: "now that back exits move instrument co-run at the
         * top-level, note/session should switch to session view from co-run
         * like everywhere else"). Leaving co-run is asynchronous (the host
         * returns the screen later), so the press only asks: the cleanup skips
         * its return-to-origin, and the tick lands on Session View once the
         * co-run is over (pendingSessionAfterCoRun). Back at the top of Move's
         * menu keeps returning you where you came in from. */
        if (S.moveCoRunTrack >= 0) {
            if (d2 === 127) { S.pendingSessionAfterCoRun = true; exitMoveNativeCoRun(); }
            return;
        }
        /* Move's own Settings (ui_corun.mjs): the same. */
        if (S.moveSettingsOpen) {
            if (d2 === 127) { S.pendingSessionAfterCoRun = true; exitMoveSettingsCoRun('overview'); }
            return;
        }
        if (d2 === 127) {
            /* Co-run exit is the framework's job now — the shim catches Back
             * during corun_active() and calls shadow_corun_end() itself, and
             * pollDSP picks up target=NONE on the next frame and runs
             * exitMoveNativeCoRun() for the JS cleanup.
             * No Menu intercept needed here. */
            if (S.shiftHeld) {
                /* SONG MODE: Shift + Note/Session moves between the clip world
                 * and the song world, from either view's overview (or the song
                 * world at rest); each world comes back on the view it was
                 * left on. Off an overview the chord still does nothing.
                 * Swallowed with its release, so it cannot fall through to the
                 * view switch. */
                if (S.songView && !noOverviewYet() && atRestUnderSong() && !songModalUp()) {
                    songLeave();
                    S.sessionView = S.clipWorldSession;
                    _switchViewCleanup();
                    invalidateLEDCache();
                    forceRedraw();
                } else if (!S.songView && !noOverviewYet() && atOverview()) {
                    returnToOverview();          /* a Loop / perf state stays behind */
                    songEnter();
                    _switchViewCleanup();
                    invalidateLEDCache();
                    forceRedraw();
                }
                S._modalSwallowCC = MoveNoteSession;
                return;
            }
            /* In the song world the law is the law: Note/Session lands on
             * Session View, whatever is open. The release is swallowed so the
             * tap/hold grammar below cannot flip it straight back. Held with
             * Play it is the back-to-song chord, which returns here. */
            if (S.songView && !noOverviewYet()) {
                songCloseOpen();
                goToSessionOverview();
                S.nsLeftSong = true;
                invalidateLEDCache();
                S._modalSwallowCC = MoveNoteSession;
                return;
            }
            /* ⭑⭑ THE LAW (Josh, 2026-09-30, replacing 2026-09-02's "returns
             * you to the overview"): "note/session should ALWAYS send you to
             * session view." From any menu or screen one press tears everything
             * down and lands on the SESSION overview; where there is no overview
             * yet, it does nothing. Its old grammar — tap switches view, hold
             * peeks — is kept at the overview screens.
             *
             * The plain back-out it used to be now lives on a HELD Back
             * (checkBackHold), in whichever view you were in. */
            if (noOverviewYet()) return;
            if (!atOverview()) {
                goToSessionOverview();
                /* Swallow the release: it would otherwise reach the tap/hold
                 * logic below and flip the view straight back out of the
                 * session view we just landed on. */
                S._modalSwallowCC = MoveNoteSession;
                return;
            }
            /* At the overview: the old grammar, untouched. Switch immediately
             * (like Loop entering perf); tap vs hold resolved on release. */
            S.noteSessionPressedTick = nowMs();
            S.sessionViewMomentary   = true;
            S.nsFlipped              = true;
            S.sessionView            = !S.sessionView;
            _switchViewCleanup();
            /* the region clip editor: held or tapped, it leaves (Session View
             * acts on the Session, not the region) — the release keeps the view */
            if (songClipEdUp() && S.sessionView) { S.sessionViewMomentary = false; songClipEdExit(false); }
            invalidateLEDCache();
            S.screenDirty = true;
        } else if (d2 === 0) {
            if (S.noteSessionPressedTick >= 0 &&
                    (nowMs() - S.noteSessionPressedTick) < NOTE_SESSION_HOLD_MS) {
                /* Tap release: make permanent (don't switch back) */
                S.sessionViewMomentary = false;
            } else if (S.sessionViewMomentary) {
                /* Hold release: switch back to original view */
                S.sessionViewMomentary = false;
                S.sessionView          = !S.sessionView;
                _switchViewCleanup();
                invalidateLEDCache();
                forceRedraw();
            }
            S.noteSessionPressedTick = -1;
        }
    }

    /* Loop button (CC 58, Session View): enter/exit Performance Mode.
     * Pad presses in Perf Mode drive rate capture + modifier engage.
     * Double-tap locks the view after Loop is released. */
    if (d1 === MoveLoop && S.sessionView) {
        if (d2 === 127) {
            if (S.shiftHeld) {
                /* Shift+Loop: toggle perf latch mode (mod pads momentary vs sticky). */
                S.perfLatchMode = !S.perfLatchMode;
                /* The whole gesture is the toggle: its release must not fall
                 * into the hold-release below with the LAST press's time —
                 * that read as a long hold and dropped the held modifiers and
                 * stopped a running loop. */
                _sessLoopShiftPress = true;
                forceRedraw();
                return;
            }
            _sessLoopShiftPress = false;
            S.loopPressTick = nowMs();
            S.loopHeld      = true;
            forceRedraw();
            return;
        }
        if (_sessLoopShiftPress) { _sessLoopShiftPress = false; return; }
        const heldDuration = nowMs() - S.loopPressTick;
        const wasTap       = heldDuration < LOOP_TAP_MS;

        if (S.perfViewLocked) {
            /* Locked + tap → unlock + stop. */
            if (wasTap) {
                S.perfViewLocked    = false;
                S.loopHeld          = false;
                S.loopJogActive     = false;
                S.perfStack         = [];
                S.perfStickyLengths = new Set();
                S.perfHoldPadHeld   = false;
                S.perfModsHeld      = 0;
                sendPerfMods();
                host_module_set_param('looper_stop', '1');
                invalidateLEDCache();
                forceRedraw();
            }
            return;
        }

        if (wasTap) {
            /* Tap → lock Perf Mode; preserve running loop + mods. */
            S.perfViewLocked = true;
            S.loopHeld       = true;
            forceRedraw();
            return;
        }

        /* Hold release: exit Perf Mode. Sticky lengths/hold pad auto-lock if still active. */
        S.loopHeld      = false;
        S.loopJogActive = false;
        S.perfModsHeld = 0;
        if (S.perfStickyLengths.size > 0 || S.perfHoldPadHeld) {
            S.perfViewLocked = true;
            if (!S.perfHoldPadHeld)
                S.perfStack = S.perfStack.filter(function(e) { return S.perfStickyLengths.has(e.idx); });
            if (S.perfStack.length > 0)
                host_module_set_param('looper_arm', String(S.perfStack[S.perfStack.length - 1].ticks));
        } else {
            if (S.perfStack.length > 0)
                host_module_set_param('looper_stop', '1');
            S.perfStack = [];
        }
        sendPerfMods();
        invalidateLEDCache();
        forceRedraw();
        return;
    }

    /* Loop button (CC 58, Track View): hold + step buttons sets clip length.
     * A TAP latches that view instead (loopLatched) until the next Loop press,
     * Back, or another screen; a hold stays momentary. A press while latched
     * ends the latch on its release, whatever its length. */
    if (d1 === MoveLoop && !S.sessionView) {
        S.loopHeld = d2 === 127;
        let _latchNow = false;
        if (S.loopHeld) {
            S.loopUsed = false;
            S.loopLatchEnding = S.loopLatched;
        } else if (S.loopLatchEnding) {
            S.loopLatchEnding = false;
            S.loopTapUnlatchTrack = -1;      /* the closing tap closes, nothing else */
            endLoopLatch();
            invalidateLEDCache();
        } else if (!S.loopLatched && S.loopLatchEligible && !S.loopUsed &&
                   (nowMs() - S.loopPressTick) < LOOP_TAP_MS &&
                   !_loopTapUnlatches()) {
            _latchNow = true;
        }
        S.loopLatchEligible = false;
        /* Releasing Loop ends a page copy; Copy + step is a step copy again. */
        if (!loopViewActive() && !_latchNow &&
                S.copySrc && (S.copySrc.kind === 'page' || S.copySrc.kind === 'cut_page')) {
            S.copySrc = null;
            invalidateLEDCache();
        }
        computePadNoteMap();
        if (_latchNow) {
            S.loopLatched = true;
            S.loopTapUnlatchTrack = -1;
            invalidateLEDCache();
            forceRedraw();
            return;
        }
        /* Arp Steps overlay: Loop is repurposed as a modifier for the pad-column
         * loop-length gesture. Skip every other Loop side-effect (TARP unlatch,
         * drum repeat latch, loop-window gesture) while the overlay is active. */
        if (S.stepIntervalMode) {
            if (!S.loopHeld && S.loopGestureStart >= 0) S.loopGestureStart = -1;
            forceRedraw();
            return;
        }
        if (S.loopHeld) {
            /* Latch or clear drum repeat on the active track */
            const _lrt = S.activeTrack;
            S.loopPressTick = nowMs();
            /* Tap-loop-alone unlatch eligibility (drum tracks only). Snapshot
             * "no fresh physical pad press" at press time so the release path
             * can distinguish a true alone-tap from a tap-while-latching
             * gesture. For Rpt1, drumRepeatHeldPad doubles as the latched-pad
             * reference once latched, so we must allow that case (latched +
             * no fresh press = the unlatch gesture we want). Rpt2 uses two
             * separate sets (held vs latched) so its check is simpler. */
            S.loopTapUnlatchTrack = -1;
            const _rpt1FreshHold = S.drumRepeatHeldPad[_lrt] >= 0 && !S.drumRepeatLatched[_lrt];
            const _rpt2FreshHold = S.drumRepeat2HeldLanes[_lrt].size > 0;
            if (S.trackPadMode[_lrt] === PAD_MODE_DRUM &&
                !_rpt1FreshHold && !_rpt2FreshHold &&
                S.liveActiveNotes.size === 0) {
                S.loopTapUnlatchTrack = _lrt;
            }
            /* May this press latch the loop view if it turns out a tap? Not
             * with a pad held or a modifier down (those taps already mean
             * something), and not when it closes a latch. The TARP buffer
             * clear below revokes it too. */
            S.loopLatchEligible = !S.loopLatchEnding && !S.deleteHeld && !S.shiftHeld &&
                !_rpt1FreshHold && !_rpt2FreshHold && S.liveActiveNotes.size === 0;
            /* Delete+Loop: unconditionally stop active drum repeat latch */
            if (S.deleteHeld && S.trackPadMode[_lrt] === PAD_MODE_DRUM) {
                if (S.drumPerformMode[_lrt] === 1 && S.drumRepeatLatched[_lrt]) {
                    S.drumRepeatLatched[_lrt] = false;
                    S.drumRepeatHeldPad[_lrt] = -1;
                    S.drumRepeatHeldPadsStack[_lrt].length = 0;
                    host_module_set_param('t' + _lrt + '_drum_repeat_stop', '1');
                } else if (S.drumPerformMode[_lrt] === 2 && S.drumRepeat2LatchedLanes[_lrt].size > 0) {
                    host_module_set_param('t' + _lrt + '_drum_repeat2_stop', '1');
                    S.drumRepeat2LatchedLanes[_lrt].clear();
                }
                forceRedraw();
                return;
            }
            /* TARP latch shortcut: Loop press while holding a pad on a melodic track */
            if (S.trackPadMode[_lrt] !== PAD_MODE_DRUM && S.liveActiveNotes.size > 0) {
                const _latchNow = (S.bankParams[_lrt][5][7] | 0) !== 0;
                if (_latchNow) {
                    /* Latch ON: holding any pad + loop turns it off */
                    S.bankParams[_lrt][5][7] = 0;
                    S.pendingDefaultSetParams.push({ key: 't' + _lrt + '_tarp_latch', val: '0' });
                } else if ((S.bankParams[_lrt][5][0] | 0) !== 0) {
                    /* Latch OFF: turn it on (only when TARP style is set) */
                    S.bankParams[_lrt][5][7] = 1;
                    S.pendingDefaultSetParams.push({ key: 't' + _lrt + '_tarp_latch', val: '1' });
                }
            } else if (S.trackPadMode[_lrt] !== PAD_MODE_DRUM &&
                       (S.bankParams[_lrt][5][7] | 0) !== 0 &&
                       S.tarpHeldNotes[_lrt].size > 0) {
                /* Loop press with no pads held + latch on + notes in buffer:
                 * clear the latched buffer without changing tarp_latch. */
                host_module_set_param('t' + _lrt + '_tarp_clear_latched', '1');
                S.tarpHeldNotes[_lrt].clear();
                S.loopLatchEligible = false;   /* this tap cleared the buffer */
            }
            if (S.drumPerformMode[_lrt] === 2) {
                S.rpt2LoopPadUsed = false;
                if (S.drumRepeat2HeldLanes[_lrt].size > 0) {
                    for (const _ll of S.drumRepeat2HeldLanes[_lrt]) {
                        S.drumRepeat2LatchedLanes[_lrt].add(_ll);
                    }
                    /* Phase 1 / Bundle 2C-Rpt2: one atomic DSP push for all
                     * currently-held lanes. A per-lane loop here would coalesce
                     * (same set_param key, different values) — only the last
                     * lane would land. The DSP handler ORs active|pending into
                     * the latched bitmask. */
                    host_module_set_param('t' + _lrt + '_drum_repeat2_latch_held', '1');
                    S.rpt2LoopPadUsed = true;
                }
            } else if (S.drumRepeatHeldPad[_lrt] >= 0) {
                S.drumRepeatLatched[_lrt] = true;
                /* Phase 1 / Bundle 2C-Rpt1: also push DSP-side latched bit
                 * for parity (used by audio-thread unlatch-tap detection in
                 * drum_pad_event). Rpt1's release handler is still JS-driven
                 * so this isn't strictly required, but keeps DSP in sync. */
                S.pendingDefaultSetParams.push({ key: 't' + _lrt + '_drum_repeat_latched', val: '1' });
            }
            S.heldStepBtn        = -1;
            S.heldStep           = -1;
            S.stepReveal         = false;
            S.heldStepNotes      = [];
            S.stepWasEmpty       = false;
            S.stepWasHeld        = false;
            S.stepBtnPressedTick.fill(-1);
        } else {
            S.loopJogActive = false;
            /* Loop released before the held start step — treat as aborted
             * gesture and fire the length-only fallback (single-tap semantics). */
            if (S.loopGestureStart >= 0) {
                _resolveLoopGesture(true);
                S.loopTapUnlatchTrack = -1;
            }
            /* Tap-loop-alone: unlatch all latched repeats on active drum track.
             * Eligibility was snapshotted at press (no pads/lanes held + drum
             * track). A long hold disqualifies (treated like a gesture timeout). */
            if (S.loopTapUnlatchTrack >= 0 &&
                (nowMs() - S.loopPressTick) < LOOP_TAP_MS) {
                const _ut = S.loopTapUnlatchTrack;
                if (S.drumRepeatLatched[_ut]) {
                    S.drumRepeatLatched[_ut] = false;
                    S.drumRepeatHeldPad[_ut] = -1;
                    S.drumRepeatHeldPadsStack[_ut].length = 0;
                    S.pendingDefaultSetParams.push({ key: 't' + _ut + '_drum_repeat_stop', val: '1' });
                }
                if (S.drumRepeat2LatchedLanes[_ut].size > 0) {
                    S.drumRepeat2LatchedLanes[_ut].clear();
                    S.pendingDefaultSetParams.push({ key: 't' + _ut + '_drum_repeat2_stop', val: '1' });
                }
            }
            S.loopTapUnlatchTrack = -1;
        }
        forceRedraw();
    }

}

/* Suspend dAVEBOx to the background (self-managed Back). Mirrors the old
 * Shift+Back path: save first, then call the host suspend one tick later (once
 * the DSP 'save' has reached the buffer) via pendingSuspendManaged. */
function _suspendModule() {
    /* Sound mode is not persisted (its state is a live view onto the chain, not
     * session data). Leaving it active across a suspend means resuming into a
     * bank page whose values were read before the set changed. */
    if (soundOpen()) soundExit();
    saveState();                    /* sets pendingSuspendSave */
    S.pendingSuspendManaged = true; /* drained one tick after save fires → host_suspend_overtake */
}

/* Abort a Live Merge that is still counting in (before any capture). Clears the
 * count-in flash, drops the armed state, and tells DSP to discard. Shared by the
 * Rec-during-count-in path and Back (via _backTap). */
function _cancelMergeCountIn() {
    S.mergeCountingIn = false;
    S.mergeSingleTrack = -1;
    S.pendingMergeArm = false;
    S.actionPopupEndTick = -1;   /* drop the "Count-in…" popup immediately */
    S.pendingDefaultSetParams.push({ key: 'merge_cancel', val: '1' });
    setButtonLED(MoveRec, S.recordArmed ? Red : LED_OFF);
    forceRedraw();
}

/* Back TAP: back out exactly ONE level of UI state, innermost → outermost
 * (ordered to match drawUI's overlay priority). First match consumes the tap.
 * Suspends ONLY at the true home screen (Session view, nothing open); a
 * long-press (checkBackHold) is the suspend-from-anywhere gesture instead.
 * Co-run is intentionally NOT handled here — Back is host/peer-owned during
 * co-run and never reaches us (deferred to a separate pass). */
/* Would a Back TAP do something right now (back out of a dialog / menu / perf
 * lock / Track-view alt-view or non-default bank)? Drives the Back button LED so
 * it's lit only where a tap is functional. MUST stay in sync with _backTap's
 * actionable branches. (Boot modals and the Session/Track home no-ops → false.
 * Hold-to-suspend works regardless and is not reflected here.) */
export function backTapWouldAct() {
    if (S.confirmStateWipe) return false;
    if (miActive()) return true;            /* the MIDI browser: one layer per Back */
    if (S.confirmExit) return true;         /* Back = No */
    if (S.confirmTypeChange) return true;   /* Back = No */
    if (S.confirmModuleChange) return true; /* Back = No */
    if (S.confirmConvertToDrum || S.confirmConvertToConduct) return true;  /* Back = No */
    if (S.projectPadPicker) {
        const _p = S.projectPadPicker;
        /* An open overlay always peels; the bare grid closes unless the
         * session is still awaiting its selection. */
        if (_p.menu || _p.colorPick || _p.confirmNew) return true;
        return !S.awaitingProjectSelect;
    }
    if (S.daveBox) return true;
    if (S.stepRecActive) return true;
    /* Sound mode's own screens (TRACK CONFIG, the editors, MIX / MACROS up):
     * Back always steps out a level there. At rest it is not up. */
    if (soundActive()) return true;
    if (S.globalEnumPick) return true;
    if (autoMenuUp() || doorScreenUp()) return true;     /* AUTOMATION's layers / its screen */
    if (S.confirmMacroClear) return true;
    if (S.snapshotPicker || S.templateManager || S.tempoSelectActive ||
        S.mergeNoticePending || S.mergeCountingIn ||
        S.pendingMergePlacement || S.mergeSoloPlacement >= 0 ||
        S.capturePlaceTrack >= 0 || S.pendingSceneBakePicker || sampleFlowUp() || resampleRunning() ||
        S.confirmBakeScene || S.confirmBakeDrumLoopOpen || S.confirmXpose ||
        S.confirmBake || S.recordBlockedDialog ||
        S.bpmMoveInfo || S.tapTempoOpen || S.globalMenuOpen) return true;
    if (S.sessionView) return S.perfViewLocked;
    /* Track view: the alt views flip back, then a bank page on screen is
     * dismissed. ⚠ NOT `activeBank !== 0`: Back stopped stepping the bank
     * back to CLIP on 2026-08-25 (it only dismisses), and that term kept the
     * LED lit on every overview resting on another bank (Josh, 2026-10-04:
     * "Back button needs to light when it's functional"). */
    return S.loopLatched || S.stepIntervalMode || S.altMode || S.knobAlt !== 0 ||
        autoReturnLive() || S.bankCardLatched || S.bankSelectTick >= 0 || S.jogTouched;
}

/* A lane jump's return crumb is honoured only on the track and bank it sent
 * you to (_backTap). The LED asks the same question, so it never lights for a
 * crumb a tap would only throw away. */
function autoReturnLive() {
    const r = S.autoReturn;
    return !!r && r.track === S.activeTrack && r.bank === S.activeBank;
}

/* ⭑⭑ THE NOTE/SESSION LAW (Josh, 2026-09-02; revised 2026-09-30: Note/Session
 * now always lands on the SESSION overview, and the plain back-out moved to a
 * HELD Back).
 *
 *   "Note/Session returns you to the OVERVIEW; where there is no overview to
 *    return to yet, it does nothing."
 *
 * These two functions are that law, and a held Back uses them too. `noOverviewYet()` names the boot-time
 * modals that have nothing behind them; `atOverview()` decides whether the
 * button means "go home" or keeps its old grammar (tap switches view, hold
 * peeks), which is now constrained to the overview screens.
 *
 * ⚠⚠ THIS IS THE THIRD PARALLEL TEARDOWN LIST in this file — `_backTap`
 * (level-by-level) and `_switchViewCleanup` (view residue) are the others, and
 * they WILL drift. `test_note_session_overview.mjs` pins them against each
 * other: every state `backTapWouldAct` reads must appear here or in an explicit
 * carve-out. Add a screen, add it in all three places.
 *
 * ⚠ Deliberately NOT built by looping `_backTap` until home: Back inside sound
 * mode never reaches `_backTap` at all (soundOnCC consumes CC 51 in ui.js's
 * dispatch), so a loop would spin at a no-progress fixpoint with the sound
 * screen still open — and re-firing per-level side effects designed for single
 * steps is its own hazard. */
function noOverviewYet() {
    /* The incompatible-state confirm must be ANSWERED (its "No" exits the
     * module, preserving the file) and the startup picker IS the session until
     * a project is chosen. Back declines on both for the same reason.
     * ⚠ Note/Session used to exit the module from the state-wipe confirm; Josh
     * ruled that out 2026-09-02 — a button meaning "go home" must not quit. */
    return !!(S.confirmStateWipe || S.confirmExit || S.confirmTypeChange || S.confirmModuleChange || (S.projectPadPicker && S.awaitingProjectSelect));
}

/* Song mode asks the same question of the view underneath it: is anything up
 * over it? (atOverview itself answers no in Song mode.) */
let _askingUnderSong = false;
export function atRestUnderSong() {
    _askingUnderSong = true;
    try { return atOverview(); } finally { _askingUnderSong = false; }
}

export function atOverview() {
    /* Song mode is off the overview, so the law lands it on Session. */
    if (S.songView && !_askingUnderSong) return false;
    if (noOverviewYet()) return false;
    /* ⚠ NOT bankCardVisible()/sessMixerVisible(): those include the KNOB-TOUCH
     * PEEK, and a peek is not a screen you are "in" — treating it as
     * off-overview would turn a tap during a knob hold into a dead swallow.
     * Persistent state only. */
    if (soundActive() || S.moveCoRunTrack >= 0)                     return false;
    if (S.stepRecActive)                                            return false;
    if (S.globalMenuOpen || S.daveBox || S.projectPadPicker)        return false;
    if (miActive())                                                 return false;
    if (S.snapshotPicker || S.templateManager || S.globalEnumPick)  return false;
    if (S.tapTempoOpen || S.tempoSelectActive)                      return false;
    if (S.mergeNoticePending || S.mergeCountingIn ||
        S.pendingMergePlacement || S.mergeSoloPlacement >= 0)       return false;
    if (S.capturePlaceTrack >= 0 || S.pendingSceneBakePicker)       return false;
    if (sampleFlowUp())                                             return false;
    if (S.confirmBakeScene || S.confirmBakeDrumLoopOpen ||
        S.confirmXpose || S.confirmBake ||
        S.recordBlockedDialog || S.bpmMoveInfo)                     return false;
    /* ⚠ The track-TYPE confirms belong here since the Conductor moved to the
     * instrument picker (2026-09-19): they are raised over SOUND MODE now, not
     * just the global menu, so a modal can be up with the menu shut. A modal up
     * is not "at the overview" — Note/Session must close it rather than treat
     * the press as a view switch underneath it. */
    if (S.confirmConvertToDrum || S.confirmConvertToConduct)        return false;
    if (S.bankCardLatched)                                          return false;
    if (S.sessionView) return !S.perfViewLocked;
    return !(S.loopLatched || S.stepIntervalMode || S.altMode || S.knobAlt !== 0);
}

/* Note/Session's destination from anywhere off the overview: every layer torn
 * down, then the SESSION overview. Also run by the tick once a co-run that
 * Note/Session left has handed the screen back (pendingSessionAfterCoRun). */
export function goToSessionOverview() {
    songLeave();
    returnToOverview();
    if (!S.sessionView) {
        S.sessionView = true;
        _switchViewCleanup();
        invalidateLEDCache();
    }
    S.screenDirty = true;
}

/* Tear every layer down in ONE pass and land on the current view's overview.
 * ⚠ Never touches S.sessionView — the law returns you to the overview of the
 * view you are IN; switching is the button's other meaning, and only from rest. */
function returnToOverview() {
    _tearDownToOverview();
    bankMapEnd();                   /* a held map is a layer too */
}
/* Everything returnToOverview closes EXCEPT the bank map itself — the half a
 * pick from a map over a screen needs (bankMapLeaveScreen): the map is still
 * up, and held. */
function _tearDownToOverview() {
    /* ⭑ CO-RUN CARVE-OUT (Josh ruled 2026-09-02, keeping today's behaviour):
     * leaving co-run returns you where you came in from, which may be a sound
     * screen rather than the overview — exitMoveNativeCoRun re-arms
     * pendingSoundEnterTrack for a 'sound' origin and the tick consumes it. A
     * second press then escapes that screen under the normal law. */
    if (S.moveCoRunTrack >= 0) { exitMoveNativeCoRun(); forceRedraw(); return; }

    /* 1. Transient dialogs, pickers and captures. No early returns: this is a
     *    one-press escape, so everything open closes at once. */
    if (S.auChooser) closeAudioChooser();
    if (S.auPanel) closeAudioPanel();                          /* WAVE and the AUDIO editor */
    if (S.snapshotPicker) { S.snapshotPicker.confirm = null; closeSnapshotPicker(false); }
    if (S.templateManager) closeTemplateManager(false);
    if (S.globalEnumPick) closeGlobalEnumPick(false);          /* abandon, never commit */
    /* A Capture's chooser or clip pick is abandoned, as every other picker
     * here is: the capture is cancelled, exactly as Back does. */
    if (S.tempoSelectActive || S.capturePlaceTrack >= 0) captureCancel();
    /* One merge_cancel however many merge states are up — the DSP takes one. */
    let _cancelMerge = false;
    if (S.mergeNoticePending) S.mergeNoticePending = false;
    if (S.mergeCountingIn) {
        S.mergeCountingIn = false; S.mergeSingleTrack = -1; S.pendingMergeArm = false;
        S.actionPopupEndTick = -1;
        setButtonLED(MoveRec, S.recordArmed ? Red : LED_OFF);
        _cancelMerge = true;
    }
    if (S.pendingMergePlacement || S.mergeSoloPlacement >= 0) {
        S.pendingMergePlacement = false; S.mergeSoloPlacement = -1;
        _cancelMerge = true;
    }
    if (_cancelMerge) S.pendingDefaultSetParams.push({ key: 'merge_cancel', val: '1' });
    if (S.pendingSceneBakePicker)  S.pendingSceneBakePicker = false;
    closeSampleFlow();
    if (S.confirmBakeScene)        { S.confirmBakeScene = false; S.confirmBakeSceneCondPhase = false; }
    if (S.confirmBakeDrumLoopOpen) S.confirmBakeDrumLoopOpen = false;
    if (S.confirmXpose) {
        /* ⚠ Cancel the PREVIEW and disarm the edit, or a live transpose is left
         * running and the row keeps a candidate the user never confirmed. */
        xposeCancelPreview(); S.confirmXpose = false;
        if (S.globalMenuState) { S.globalMenuState.editing = false; S.globalMenuState.editValue = null; }
        S.lastSentMenuEditValue = null; S.bpmWasEditing = false;
    }
    if (S.confirmMacroClear)   macroClearConfirmReset();
    if (S.confirmBake)         { S.confirmBake = false; S.confirmBakeWrapPhase = false; }
    if (S.recordBlockedDialog) S.recordBlockedDialog = false;
    if (S.bpmMoveInfo)         S.bpmMoveInfo = false;
    if (S.tapTempoOpen)        closeTapTempo();
    /* ⚠ closeDaveBox WITHOUT the openGlobalMenu Back pairs it with — Back peels
     * back to the menu it came from; this goes home. */
    if (S.daveBox)             closeDaveBox();
    if (miActive())            miClose();
    if (S.projectPadPicker)    closeProjectPadPicker();   /* startup case handled by noOverviewYet */
    /* Going HOME is a destination: nothing left open returns to the Project
     * menu. Cleared after the closes above, which may have asked. */
    S.pendingMenuAt = null; S.confirmExitFromMenu = null;

    /* 2. The global menu and every confirm nested in it, all at once. */
    /* ⚠ OUTSIDE the globalMenuOpen block: these confirms are raised from the
     * sound menu's instrument picker too, and a teardown that only ran with the
     * menu open would leave one live and invisible behind the overview. */
    if (S.confirmConvertToDrum || S.confirmConvertToConduct) closeConvertConfirm();
    if (S.globalMenuOpen) {
        S.confirmClearSession = false; S.confirmSaveState = false;
        S.menuInfoLines = []; S.exportDoneDialog = false;
        S.confirmExportCondPhase = false; S.confirmExport = false;
        S.globalMenuOpen = false; S.lastSentMenuEditValue = null;
    }

    /* 3. Sound mode — a LEAVE, not a close. `{leaving:true}` keeps the track
     *    RECORDED on SOUND + CONFIG, so returning to it returns here; a plain
     *    soundExit() would reset the track's bank place, which Josh retired on
     *    2026-08-25 ("without resetting the track's current bank place") and
     *    `test_shift_note_opens_generator` pins. It is also what this same
     *    button's other meaning already does — `_switchViewCleanup` leaves the
     *    bank view while the remembered bank stays put — so both halves of
     *    Note/Session agree about bank memory.
     *    ⚠ The one thing `leaving` skips is the global-bus resync, so do it
     *    here: escaping a Master/Send FX bus (track −1) can leave the live
     *    mirror reading BANK_SOUND for a track that is NOT recorded there, and
     *    that track's screen would then not come back. Resync from the RECORD,
     *    never by picking a default — a genuine BANK_SOUND memory must survive. */
    if (soundOpen()) {
        soundExit();
        if (isSoundBank(S.activeBank) &&
            !isSoundBank(S.trackActiveBank[S.activeTrack] | 0))
            S.activeBank = S.trackActiveBank[S.activeTrack] | 0;
    }
    stepRecExit();

    /* 4. Perf lock (session view's own non-overview state). */
    if (S.perfViewLocked || S.perfStack.length > 0) {
        S.perfViewLocked    = false;
        S.loopHeld          = false;
        S.loopJogActive     = false;
        S.perfStack         = [];
        S.perfStickyLengths = new Set();
        S.perfHoldPadHeld   = false;
        S.perfModsHeld      = 0;
        sendPerfMods();
        host_module_set_param('looper_stop', '1');
    }

    /* 5. View residue. */
    endLoopLatch();
    S.stepIntervalMode  = false;
    S.altMode           = false;
    S.knobAlt           = 0;
    S.bankCardLatched   = false;
    closeDoorScreen();              /* a door screen gives its borrowed bank back */
    autoBankReset();                /* an open AUTOMATION menu shows itself (Bank Lock off) */
    standDownBankDisplay(true);
    S.jogTouched        = false;

    /* Several of the above own the pad map (arp overlay, picker mutes). */
    computePadNoteMap();
    invalidateLEDCache();
    forceRedraw();
}

function _backTap() {
    /* Boot-time decision modals (incompatible-state wipe, set-inherit picker):
     * leave to their own jog-click flow; Back must not act underneath them. */
    if (S.confirmStateWipe) return;
    /* The exit confirm: Back is No — you stay exactly where you were. */
    if (S.confirmExit) {
        S.confirmExit = null;
        if (S.confirmExitFromMenu) S.pendingMenuAt = S.confirmExitFromMenu;   /* Back = No: to the menu */
        S.confirmExitFromMenu = null;
        S.screenDirty = true; return;
    }
    if (S.confirmTypeChange) { const c = S.confirmTypeChange; S.confirmTypeChange = null; cancelTypeChange(c); S.screenDirty = true; return; }
    if (S.confirmModuleChange) { S.confirmModuleChange = null; cancelModuleChange(); S.screenDirty = true; return; }
    /* ⭐ The TRACK-TYPE conversion confirms answer Back as No WHEREVER they were
     * raised. They used to be closed only inside the `globalMenuOpen` block
     * below, which was true of every caller while `Mode` lived in that menu.
     * Since the Conductor moved to the INSTRUMENT/TYPE picker they also rise
     * over SOUND MODE — and there Back fell past them into sound mode's own
     * chain, stepping a view while the modal stayed up. That is the
     * live-and-invisible shape again ([[wired-is-not-reachable]]). */
    if (S.confirmConvertToDrum || S.confirmConvertToConduct) {
        closeConvertConfirm(); S.screenDirty = true; forceRedraw(); return;
    }

    /* The region clip editor (Track View with nothing over it): back to the song. */
    if (songClipEdUp() && !S.sessionView && atOverview()) {
        songClipEdExit(true);
        _switchViewCleanup();
        return;
    }

    /* 1. Transient dialogs / pickers / modes (one open at a time). */
    if (S.stepRecActive) {
        stepRecExit();
        return;
    }
    if (S.daveBox) {
        /* Back leaves the album for the menu it was opened from. */
        closeDaveBox();
        openGlobalMenuAt('Open Your Dave Box');
        return;
    }
    if (S.projectPadPicker) {
        /* Peel an open overlay (color -> menu -> grid) first. */
        if (projectPadPickerBack()) return;
        /* SELECT-BEFORE-LOAD: nothing is loaded, so Back has nowhere to go —
         * closing would leave an empty session with no picker and no project.
         * The picker is the session until a choice is made. (Shift+Back still
         * exits to stock; that path never reaches here.) */
        if (S.awaitingProjectSelect) return;
        closeProjectPadPicker();
        return;
    }
    if (S.snapshotPicker) {
        if (S.snapshotPicker.confirm) S.snapshotPicker.confirm = null;
        else closeSnapshotPicker();
        forceRedraw(); return;
    }
    if (S.templateManager) {              /* confirm → menu → list → the Project menu */
        if (!templateManagerBack()) closeTemplateManager();
        forceRedraw(); return;
    }
    if (S.globalEnumPick) { closeGlobalEnumPick(false); forceRedraw(); return; }
    /* The AUTOMATION bank's layers (ops → menu → card) close one per press;
     * with none open, Back is davebox's own (out of bank mode). */
    if (autoMenuUp() && autoBankBack()) {
        /* The AUTOMATION door screen: Back at its top level (the menu just
         * closed) dismisses the whole screen. */
        if (doorScreenUp() && !autoBankMenuOpen()) closeDoorScreen();
        S.screenDirty = true; forceRedraw(); return;
    }
    /* Back after a Capture press cancels it: the chooser closes and the take
     * is gone (clip, tempo and transport as they were), and so is what was
     * buffered. Only the jog click keeps a take. */
    if (S.tempoSelectActive) { captureCancel(); forceRedraw(); return; }
    /* Live Merge pre-capture (merge-count-in branch): Back cancels the "Rec to
     * start" notice, and aborts a running count-in. (Guards are inert when the
     * merge-count-in branch isn't integrated — the fields stay undefined.) */
    if (S.mergeNoticePending) { S.mergeNoticePending = false; forceRedraw(); return; }
    if (S.mergeCountingIn) {
        S.mergeCountingIn = false; S.mergeSingleTrack = -1; S.pendingMergeArm = false;
        S.actionPopupEndTick = -1;   /* drop the "Count-in…" popup immediately */
        S.pendingDefaultSetParams.push({ key: 'merge_cancel', val: '1' });
        setButtonLED(MoveRec, S.recordArmed ? Red : LED_OFF);
        forceRedraw(); return;
    }
    if (S.pendingMergePlacement || S.mergeSoloPlacement >= 0) {
        S.pendingMergePlacement = false; S.mergeSoloPlacement = -1;
        S.pendingDefaultSetParams.push({ key: 'merge_cancel', val: '1' });
        forceRedraw(); return;
    }
    if (S.capturePlaceTrack >= 0)  { captureCancel(); forceRedraw(); return; }
    /* The Sample flow steps back a level; a take running is cancelled. */
    if (S.sampleMenu)              { closeSampleFlow(); forceRedraw(); return; }
    if (S.confirmResample)         { resampleOptionsBack(); forceRedraw(); return; }
    if (S.pendingSceneBakePicker && S.sampleFlow) {
        const _for = S.scenePickFor;
        S.pendingSceneBakePicker = false; S.scenePickFor = 'bake';
        reopenSampleMenu(menuIndexOf(_for)); forceRedraw(); return;
    }
    if (S.confirmBakeScene && S.sampleFlow) {
        S.confirmBakeScene = false; S.confirmBakeSceneCondPhase = false; S.confirmBakeSceneWrapPhase = false;
        S.pendingSceneBakePicker = true; S.scenePickFor = 'bake'; forceRedraw(); return;
    }
    if (S.pendingSceneBakePicker)  { S.pendingSceneBakePicker = false; forceRedraw(); return; }
    if (S.confirmBakeScene)        { S.confirmBakeScene = false; S.confirmBakeSceneCondPhase = false; forceRedraw(); return; }
    if (S.confirmBakeDrumLoopOpen) { S.confirmBakeDrumLoopOpen = false; forceRedraw(); return; }
    /* ⚠ Clear the EDIT with the dialog. A cancelled confirm must not leave the
     * row in an edit the user never started — it would show the candidate they
     * just cancelled, and the next jog-click would re-raise the same confirm
     * through the Key/Scale interceptor. Load-bearing since the picker became
     * the way Key/Scale are edited: the confirm branch arms `editing` on
     * purpose (the heal reads it), so only this branch can disarm it. */
    if (S.confirmXpose)            { xposeCancelPreview(); S.confirmXpose = false;
                                     if (S.globalMenuState) {
                                         S.globalMenuState.editing = false;
                                         S.globalMenuState.editValue = null;
                                     }
                                     S.lastSentMenuEditValue = null; S.bpmWasEditing = false;
                                     forceRedraw(); return; }
    if (S.confirmMacroClear)       { macroClearConfirmReset(); forceRedraw(); return; }
    if (S.confirmBake && S.sampleFlow && !S.confirmBakeWrapPhase && !S.confirmBakeDrumLoopOpen) {
        S.confirmBake = false; reopenSampleMenu(menuIndexOf('bake')); forceRedraw(); return;
    }
    if (S.confirmBake)             { S.confirmBake = false; S.confirmBakeWrapPhase = false; forceRedraw(); return; }
    if (S.rmxPresets)              { S.rmxPresets = null; forceRedraw(); return; }
    if (S.recordBlockedDialog)     { S.recordBlockedDialog = false; forceRedraw(); return; }
    if (S.bpmMoveInfo)             { S.bpmMoveInfo = false; forceRedraw(); return; }
    if (S.tapTempoOpen)            { closeTapTempo(); forceRedraw(); return; }

    /* 2. Global menu (+ its nested confirms): a nested confirm closes to the
     *    menu, otherwise the menu itself closes. */
    if (S.globalMenuOpen) {
        if (S.menuAsk)                    { S.menuAsk = null; }
        else if (S.confirmPurge)          { S.confirmPurge = null; }
        else if (S.confirmClearSession)   { S.confirmClearSession = false; }
        else if (S.confirmSaveState)      { S.confirmSaveState = false; }
        else if (S.confirmConvertToDrum)  { closeConvertConfirm(); }
        else if (S.confirmConvertToConduct){ closeConvertConfirm(); }
        else if (S.menuInfoLines.length > 0){ S.menuInfoLines = []; }
        else if (S.exportDoneDialog)      { S.exportDoneDialog = false; }   /* stays in the menu */
        else if (S.confirmExportCondPhase){ S.confirmExportCondPhase = false; }
        else if (S.confirmExport)         { S.confirmExport = false; }
        else { S.globalMenuOpen = false; S.lastSentMenuEditValue = null; }
        forceRedraw(); return;
    }

    /* 3. Session view: exit locked Perf Mode before it would count as home. */
    if (S.sessionView && S.perfViewLocked) {
        S.perfViewLocked    = false;
        S.loopHeld          = false;
        S.loopJogActive     = false;
        S.perfStack         = [];
        S.perfStickyLengths = new Set();
        S.perfHoldPadHeld   = false;
        S.perfModsHeld      = 0;
        sendPerfMods();
        host_module_set_param('looper_stop', '1');
        invalidateLEDCache(); forceRedraw(); return;
    }

    /* 4/5. Track view: exit an alt-view to the bank's default view; else step a
     *      non-default bank back to bank 0 (Clip / Drum Lane / Conduct). At
     *      bank 0 with no alt-view, Back is a no-op (does NOT jump to Session). */
    if (!S.sessionView) {
        /* A latched Loop view draws over everything below, so it goes first. */
        if (endLoopLatch())       { invalidateLEDCache(); forceRedraw(); return; }
        if (S.stepIntervalMode)   { S.stepIntervalMode = false; computePadNoteMap(); forceRedraw(); return; }
        /* An alt shown — the RPT GROOVE page, or knobs flipped by touch +
         * click — Back flips it back first (Josh, 2026-10-03: "it should flip
         * back"). */
        if (S.altMode)            { S.altMode = false; forceRedraw(); return; }
        if (S.knobAlt)            { S.knobAlt = 0; forceRedraw(); return; }
        /* A LANE JUMP landed here (plan 6c2): the first Back returns to the
         * AUTOMATION menu, cursor on the lane. Spent by any track-view Back,
         * and honoured only while you are still on the bank it sent you to. */
        /* A DOOR SCREEN (AUTOMATION): Back dismisses it — exactly where you were. */
        if (closeDoorScreen()) return;
        if (S.autoReturn) {
            const r = S.autoReturn;
            const live = autoReturnLive();
            S.autoReturn = null;
            if (live) {
                S.activeBank = BANK_AUTOMATION;
                S.trackActiveBank[r.track] = BANK_AUTOMATION;
                autoBankRestoreMenu(r.sel);
                armBankDisplay();
                invalidateLEDCache(); forceRedraw(); return;
            }
        }
        /* ⭑ Back DISMISSES the screen: unlatch if latched, stand the bank card
         * down, and show the track overview (Josh, 2026-08-25).
         *
         * ⚠ It used to step the bank back to 0 (CLIP / DRUM LANE / CONDUCT).
         * That made Back a hidden STATE change — you pressed it to get rid of a
         * screen and it silently moved you off the bank you were working on,
         * with no way back except navigating there again. Back now only ever
         * affects what is on screen; where you are is the jog's business. */
        if (S.bankCardLatched || S.bankSelectTick >= 0 || S.jogTouched) {
            S.bankCardLatched = false;
            standDownBankDisplay(true);      /* Back genuinely means "no window" */
            S.jogTouched = false;
            invalidateLEDCache(); forceRedraw(); return;
        }
        return;   /* Track view, nothing on screen to dismiss — stop here. */
    }

    /* 6. Session view home (nothing open) — a Back TAP no longer suspends
     * (Josh's call). Suspend is via a Back HOLD or the "Suspend session" menu item. */
}

/* Route a Back (CC 51) press/release. Plain Back: press starts tap/hold timing
 * (resolved on release by _backTap, or by checkBackHold if held). Shift+Back is
 * a pre-#165-host compatibility path only (a ≥#165 host owns Shift+Back itself
 * and never delivers it here); it suspends immediately like the old behavior. */
/* Cancel a Capture press (Back, or the escape): the engine takes back the
 * chooser's take whole and drops what is still buffered, notes and knob
 * sweeps both. The take's undo step goes with it, so Undo and Redo forget it
 * too, unless another clip edit has opened a step since (then that one is
 * the newest, and the engine leaves the clip alone). A UI-only unit raised
 * since (a chord, a pad mode) stays, as it does not touch the clip. */
function captureCancel() {
    const _t = S.tempoSelectActive ? S.tempoSelectTrack
             : S.capturePlaceTrack >= 0 ? S.capturePlaceTrack : S.activeTrack;
    host_module_set_param('t' + _t + '_capture_cancel', '');
    if (S.paCapturePending > 0) automationCaptureClear(_t);
    S.capturePending = 0;
    S.paCapturePending = 0;
    S.capturePlaceTrack = -1;
    if (S.tempoSelectActive) {
        /* What the engine did is ITS answer (capture_info's cancel field,
         * ui_dsp_bridge): taken back, kept because something was edited since,
         * or nothing to take back because Stop had already kept it. The popup
         * and the Undo button wait for it (review, 2026-12-17). */
        S.tempoSelectActive = false;
        S.captureCancelWait = { from: S.captureCancelSeq < 0 ? 0 : S.captureCancelSeq,
                                own: S.captureUndoSeq === S.undoUnitSeq, ticks: 200 };
    } else showActionPopup('CAPTURE', 'Cancelled');
    S.captureUndoSeq = -1;
    invalidateLEDCache();
    S.screenDirty = true;
}

function _handleBack(d2) {
    if (d2 === 127) {
        if (S.shiftHeld) {
            if (soundOpen()) soundExit();
            saveState();
            S.pendingHideAfterSave = true;
            return;
        }
        S.backPressTick = nowMs();
        S.backHoldFired = false;
    } else if (d2 === 0) {
        if (S.backPressTick >= 0 && !S.backHoldFired) _backTap();
        S.backPressTick = -1;
        S.backHoldFired = false;
    }
}

/* Fire the HOLD-Back suspend once the press crosses BACK_HOLD_TICKS. Called every
 * tick. Clears backPressTick so the subsequent release doesn't also tap. */
/* THE TRACK'S INSTRUMENT — the bank map's INST pad (Josh, 2026-10-04), which
 * took over from Shift + hold Note/Session (retired the same day). The ROUTE
 * test: "edit this track's instrument" means the generator's canvas on a
 * Schwung track, co-run on a Move one, and a MIDI track has neither and says so.
 */
/* The map shortcuts' popup (track and module pads): the header — the slot or
 * TRACK n — in inverse video, set off from the name below it (Josh,
 * 2026-10-15), for BANK_MAP_TRACK_POPUP_MS. */
function shortcutPopup(head, body) {
    showActionPopupFor(BANK_MAP_TRACK_POPUP_MS, head, body);
    S.actionPopupHighlight = 0;
}
/* What a module pad's popup names: the instrument as the track pick names it
 * (the generator's own name, Move n, MIDI Ch n...), else the module loaded in
 * that block on the track's slot — or on its Move bus — else Empty. */
export function bankMapModuleName(t, comp) {
    if (comp === 'synth') return trackInstrName(t);
    if (S.trackRoute[t] === 1 && comp !== 'midi_fx1') {
        const id = moduleIdOf(engineLoadedModule(0, moveBusPrefix(moveBusForChannel(S.trackChannel[t])) + comp));
        return id ? engineModuleName(id, comp) : 'Empty';
    }
    const id = moduleIdOf(engineLoadedModule(slotIndex(t), comp));
    return id ? engineModuleName(id, comp) : 'Empty';
}
/* A MIDI FX / FX module pad, released: that editor, with the return crumb the
 * INST pad stamps, so Back retraces to where the map was held. */
function openTrackModule(comp) {
    const t = S.activeTrack;
    S.genReturn = { track: t, wasActive: soundActive(),
                    view: soundActive() ? soundViewForTest() : -1,
                    latched: !!S.bankCardLatched };
    if (!soundOpenModule(t, comp)) S.genReturn = null;
    forceRedraw();
}
function openTrackInstrument() {
const _gt = S.activeTrack;
/* AUDIO: the instrument door is the AUDIO editor (ui_audio_editor). */
/* ...and WAVE is its editor (Josh, 2026-10-28: "does it make sense for the
 * "instrument" slot on pad map and the place you land when clicking in sound
 * config be the wave editor?" · "make sense"); the AUDIO bank keeps its pad. */
if (isSampledTrack(_gt)) { if (soundOpen()) soundExit(); if (S.auPanel) closeAudioPanel(); openWave(_gt); forceRedraw(); return; }
/*
 * ⭑ STAMP WHERE WE ARE FIRST (Josh, 2026-08-29: "when exiting instrument
 * editor entered from shift hold shortcut, it should go back to where you
 * were, not necessarily the sound+config menu"). Back out of the editor then
 * RETRACES the gesture instead of stepping up into a menu you may never have
 * been on.
 *
 * ⚠ Stamped BEFORE anything opens, because opening is what changes the view
 * this is recording. And `view` is carried, not just `wasActive`: after the
 * respec "where you were" has three answers — a plain bank, the bank's PROMPT,
 * or the menu — and the crumb has to tell the last two apart.
 *
 * ⚠ This crumb is the one the CLOSER used to stamp. Removing the closer left
 * it written by nobody, which I flagged as dead; it was not dead, it was
 * waiting for the gesture that needed it. */
/* ACTIVE, not merely open: a track resting on SOUND+CFG / MACROS holds sound
 * mode open behind the overview, and that is not "already in it" — Back must
 * retrace to the overview (or the card), not to a screen you were not on. */
S.genReturn = { track: _gt,
                wasActive: soundActive(),
                view: soundActive() ? soundViewForTest() : -1,
                latched: !!S.bankCardLatched };   /* the card vs the overview (2026-09-05) */
if (S.trackRoute[_gt] === 1) {
    enterMoveNativeCoRun(_gt);
} else if (S.trackRoute[_gt] === 2) {
    showActionPopup('MIDI TRACK', 'No generator', 'to edit');
} else {
    /* An EMPTY generator opens the module picker itself (Josh, 2026-08-27)
     * with 'SELECT GENERATOR' over it — soundOpenGenerator always succeeds,
     * so there is no failure branch to write. */
    soundOpenGenerator(_gt);
}
forceRedraw();
}

/* Shift + HOLD Step 11 (Josh, 2026-10-03: "i want to have live arp settings
 * pop-up when you shift+hold the 11th step button"; "Stays until Back"). Fires
 * at the threshold from the tick, like Shift + hold Note/Session, and spends
 * Shift the same way so the card it opens is not stood down by a key that is
 * still physically held. Melodic Track View only.
 * Since 2026-10-04 LIVE ARP is an ordinary bank again ("that can stay on the
 * knobs after the page closes like all the other banks"): the hold PICKS it
 * and locks its card; Back closes the card and the knobs stay on LIVE ARP. */
export function checkShiftStep11Hold() {
    if (S.shiftStep11Tick < 0) return;
    if ((S.clockMs - S.shiftStep11Tick) < BACK_HOLD_MS) return;
    S.shiftStep11Tick = -1;
    if (S.sessionView || S.trackPadMode[S.activeTrack] === PAD_MODE_DRUM ||
            S.trackPadMode[S.activeTrack] === PAD_MODE_CONDUCT || isSampledTrack(S.activeTrack) ||
            S.moveCoRunTrack >= 0 || soundModeCovered() || S.awaitingProjectSelect) return;
    if (S.shiftHeld) { S.autoShiftTap = null; applyShiftEdge(false); }
    closeDoorScreen();          /* an AUTOMATION screen up gives its bank back first */
    const t = S.activeTrack;
    if (S.activeBank !== 5) { S.bankPickerSel = bankListFor(t).indexOf(5); applyBankPick(false); }
    S.bankCardLatched = true;
    armBankDisplay();
    invalidateLEDCache();
    forceRedraw();
}

/* ⭑⭑ DOOR SCREENS (Josh, 2026-10-03: "i don't want anything we moved off the
 * bank list to even show up as a bank: i.e., when I go to automation, track
 * config, or live arp, they're just screens that take over the oled and
 * dismiss on back (at top level if menu)"). LIVE ARP has since gone back to
 * being a bank (2026-10-04), so the one borrowing door is AUTOMATION. It
 * draws on its bank's card, so the screen borrows the bank while it is up — and gives
 * it back: S.doorReturn remembers the bank you were on (and whether its card
 * was locked), Back at the screen's top level restores it, and a track or view
 * switch restores it before leaving, so a door is never the bank you are on.
 * (TRACK CONFIG needs no borrowing: it opens the way Shift + Note/Session does,
 * over whatever bank you are on.) */
export function doorScreenUp() {
    return !!(S.doorReturn && S.doorReturn.track === S.activeTrack && S.activeBank === S.doorReturn.door);
}
export function openDoorScreen(door) {
    const t = S.activeTrack;
    /* From one door to another, home stays where it was. */
    const home = doorScreenUp() ? S.doorReturn : { bank: S.activeBank, latched: !!S.bankCardLatched };
    /* An editor over the door's own bank (the map's INSTRUMENT over AUTOMATION):
     * the door is where you are going, so the editor closes. */
    if (S.activeBank === door && soundInEditor()) soundExit();
    if (S.activeBank !== door) { S.bankPickerSel = bankListFor(t).indexOf(door); applyBankPick(false); }
    S.doorReturn = { track: t, door: door, bank: home.bank, latched: home.latched };   /* after the commit, which drops it */
    S.bankCardLatched = true;
    armBankDisplay();
    if (door === BANK_AUTOMATION && !autoBankMenuOpen()) autoBankClick();
    invalidateLEDCache();
    forceRedraw();
}
/* Give the borrowed bank back. True when a door screen was up. */
export function closeDoorScreen() {
    const r = S.doorReturn;
    S.doorReturn = null;
    if (!r || r.track !== S.activeTrack || S.activeBank !== r.door) return false;
    autoBankReset();
    S.stepIntervalMode = false; S.altMode = false; S.knobAlt = 0;
    S.bankPickerSel = bankListFor(r.track).indexOf(r.bank);
    applyBankPick(!r.latched);
    S.bankCardLatched = r.latched;
    if (!r.latched) standDownBankDisplay(true);
    computePadNoteMap();
    invalidateLEDCache();
    forceRedraw();
    return true;
}


/* ⭑ A HELD Back BACKS YOU ALL THE WAY OUT to the overview of the view you are
 * in (Josh, 2026-09-30: "Backing out like note/session used to do should be
 * assigned to holding back."). One hold from three menus deep lands on the
 * overview; a tap still peels one level. Where there is no overview yet (the
 * boot modals) or you are already on it, the hold does nothing. Suspend is not
 * here: it has exactly one door, the global menu's row (2026-09-19).
 *
 * ⚠⚠ THE HOLD IS SWALLOWED. Without it a long press would fall through to the
 * release and TAP as well — one level more than the overview asked for, and
 * from the overview itself a tap that leaves something. Consuming it keeps tap
 * and hold distinct.
 * ⚠ Measured, not assumed: it is `backPressTick = -1` that blocks the tap (the
 * release guard tests it first), so `backHoldFired` is belt-and-braces here — a
 * mutation removing that line alone SURVIVES. Removing the threshold test is
 * caught. Don't "fix" the survivor by deleting the wrong line.
 *
 * 🚫 DO NOT "simplify" this away by deleting the function and its caller. The
 * exit machinery it used to call (raiseExitConfirm / S.confirmExit) is SHARED
 * with 'quit', which is still raised by the host's Shift+Back and must keep
 * working everywhere, the project picker included (Josh: "shift+back should
 * still exit on project manager. exit is distinct from suspend"). */
export function checkBackHold() {
    if (S.backPressTick < 0) return;
    /* Co-run started while Back was held: abandon the pending hold (co-run owns
     * Back) rather than act on/after its exit. */
    if (S.moveCoRunTrack >= 0) {
        S.backPressTick = -1; S.backHoldFired = false; return;
    }
    if ((S.clockMs - S.backPressTick) >= BACK_HOLD_MS) {
        S.backHoldFired = true;
        S.backPressTick = -1;
        if (!noOverviewYet() && !atOverview()) {
            returnToOverview();
            S.screenDirty = true;
        }
    }
}

/* CONFIRM BEFORE EXIT (Josh, 2026-09-05). Every door out of the session comes
 * through here — hold-Back and the menu's Suspend (kind 'suspend'), the menu's
 * Quit and the host's Shift+Back (kind 'quit') — and the exit itself only runs
 * from the modal's Yes (the jog-click handler above). A standalone modal, the
 * `confirmStateWipe` shape, because hold-Back arrives from anywhere and the
 * user must land back exactly where they were on No. Idempotent: a second
 * request while it is up changes nothing. */
export function raiseExitConfirm(kind) {
    if (S.confirmExit) {
        /* POWER outranks a quit or suspend already asking: the stronger intent
         * takes the dialog (back on No), rather than being lost under it. */
        if (kind === 'poweroff' && S.confirmExit !== 'poweroff') {
            S.confirmExit = 'poweroff';
            S.confirmExitSel = 1;
            S.confirmExitFromMenu = null;
            S.screenDirty = true;
            forceRedraw();
        }
        return;
    }
    bankMapEnd();                       /* the confirm must not draw under a map */
    S.confirmExit = kind === 'quit' ? 'quit' : kind === 'poweroff' ? 'poweroff' : 'suspend';
    S.confirmExitSel = 1;               /* opens on No */
    S.globalMenuOpen = false;
    S.screenDirty = true;
    forceRedraw();
}

/* The Quit body, unchanged from what the menu's Quit and the host's Shift+Back
 * used to run directly: save, then leave a tick later so the save lands. In a
 * standalone session this hands the device back to stock; under stock it
 * unloads dAVEBOx (the launcher's marker decides, at exit time). */
export function exitSessionNow() {
    if (S.exitFarewell !== 0 || S.pendingExitAfterSave) return;   /* already leaving */
    /* ⭑ STOP THE TRANSPORT FIRST, exactly as the project switch does
     * (ui_dialogs.mjs, the `pendingStopBeforeSave` comment there carries the
     * reasoning). Quit and Shift+Back used to save and leave with the
     * sequencer still rolling, and nothing after the gesture can release a
     * voice: the shim `_exit`s on SIGTERM. The DSP's own reset paths zero
     * `playing` WITHOUT note-offs — they must not panic — so a chain synth
     * was left holding the last note it was given, flat, until something
     * else panicked. A real transport stop releases every voice on the way
     * out, and under clock-follow asks Move to stop with us.
     *
     * A pending flag, not a call, and for the same reason as the switch: this
     * runs from a MIDI-handler context, where the tick's own `save`
     * set_param would coalesce the stop away (same buffer, last write wins).
     * The tick drain gives the stop a tick of its own, the save fires the
     * tick after, and `pendingExitAfterSave` the tick after that — the
     * else-if chain in ui_tick.mjs already orders them that way. */
    if (S.playing) S.pendingStopBeforeSave = true;
    saveState();                       /* sets pendingSuspendSave */
    S.pendingExitAfterSave = true;     /* drained one tick after the save fires */
    S.globalMenuOpen = false;
}

/* SAVE & POWER OFF (Josh, 2026-10-23: "turn off", "our own" dialog, a hold
 * does NOT skip the confirm). Quit's body exactly — stop, save, the farewell
 * frame — with one difference at the end: the farewell runs power-off.sh,
 * which saves Move's song, leaves the launcher a marker and ends the session
 * the same way; the launcher turns the Move off once everything is down. */
export function powerOffNow() {
    if (S.exitFarewell !== 0 || S.pendingExitAfterSave) return;   /* already leaving */
    S.exitKind = 'poweroff';
    exitSessionNow();
}

/* The Undo button; redo: with Shift. The browser's Undo and Redo come here too
 * when the step is the song's (ui_song_remote). */
export function undoPress(redo) {
    /* The Capture chooser is up: Undo takes the capture back, as Back does
     * (the engine's Undo alone would leave the chooser writing takes with no
     * step to undo them; review, 2026-12-17). Nothing is there to Redo. */
    if (S.tempoSelectActive) {
        if (!redo) captureCancel();
        else showActionPopup('NOTHING TO', 'REDO');
        S.screenDirty = true; return;
    }
    /* A snapshot recall is an undo unit (Josh, 2026-09-05): Undo returns to
     * the hidden before-take, Redo re-applies the slot. The DSP's own
     * undo is not sent — the recall never touched a clip. */
    if (redo && S.redoSnapshot) {
        if (devSnapRedo()) showActionPopup('REDO', 'SNAPSHOT ' + (S.undoSnapshot.n + 1));
        S.screenDirty = true; return;
    }
    if (!redo && S.undoSnapshot) {
        const _n = S.undoSnapshot.n;
        if (devSnapUndo()) showActionPopup('UNDO', 'SNAPSHOT ' + (_n + 1));
        S.screenDirty = true; return;
    }
    /* ⭐⭐ A JS-ONLY UNIT IS HANDLED HERE AND THE DSP IS NOT TOLD — the same
     * short-circuit the snapshot recall above uses, and for the same reason: the
     * gesture never touched a clip, so sending `undo_restore` would revert an
     * unrelated older edit out of the DSP's one-deep slot. Kinds that need this:
     * MACROS, ARP IN, the SOUND + CONFIG level VALUES — none of them
     * lives anywhere a clip snapshot can reach. See markJsUndo. */
    /* a song step made by Merge / Make unique / Flatten waits for the
     * transport (ui_song songUndoRefused): refused before the button
     * turns, so it still holds the step */
    if (redo && S.redoJs && S.redoJs.kind === 'song' && songUndoRefused(true)) { forceRedraw(); return; }
    if (!redo && S.undoJs && S.undoJs.kind === 'song' && songUndoRefused(false)) { forceRedraw(); return; }
    if (redo && S.redoJs) {
        const u = S.redoJs;
        S.redoJs = null;
        if (u.redo) u.redo();
        S.undoJs = u;
        S.undoAvailable = true; S.redoAvailable = false;
        showActionPopup('REDO', u.kind.toUpperCase());
        S.screenDirty = true; forceRedraw(); return;
    }
    if (!redo && S.undoJs) {
        const u = S.undoJs;
        S.undoJs = null;
        if (u.undo) u.undo();
        S.redoJs = u;
        S.redoAvailable = true; S.undoAvailable = false;
        showActionPopup('UNDO', u.kind.toUpperCase());
        S.screenDirty = true; forceRedraw(); return;
    }
    if (redo) {
        if (S.redoAvailable) {
            if (S.redoSeqArpSnapshot) {
                const _t = S.redoSeqArpSnapshot.track;
                S.undoSeqArpSnapshot = { track: _t, params: S.bankParams[_t][4].slice() };
            } else {
                S.undoSeqArpSnapshot = null;
            }
            host_module_set_param('redo_restore', '1');
            if (S.redoJsPatch) {
                const _p = S.redoJsPatch;
                S.redoJsPatch = null;
                if (_p.redo) _p.redo();
                S.undoJsPatch = { kind: _p.kind, undo: _p.undo, redo: _p.redo };
            }
            if (S.redoSeqArpSnapshot) {
                const { track, params } = S.redoSeqArpSnapshot;
                for (let k = 0; k < 8; k++) {
                    const pm = BANKS[4].knobs[k];
                    if (pm) S.bankParams[track][4][k] = params[k];
                }
            }
            S.undoAvailable = true;
            S.redoAvailable = false;
            S.pendingUndoSync = 5;
            showActionPopup('REDO');
        } else {
            showActionPopup('NOTHING TO', 'REDO');
        }
    } else {
        if (S.undoAvailable) {
            if (S.undoSeqArpSnapshot) {
                const _t = S.undoSeqArpSnapshot.track;
                S.redoSeqArpSnapshot = { track: _t, params: S.bankParams[_t][4].slice() };
            } else {
                S.redoSeqArpSnapshot = null;
            }
            host_module_set_param('undo_restore', '1');
            /* A JS patch riding this DSP unit: the half of the gesture that no
             * clip snapshot can reach (per-track params, JS-only state). */
            if (S.undoJsPatch) {
                const _p = S.undoJsPatch;
                S.undoJsPatch = null;
                if (_p.undo) _p.undo();
                S.redoJsPatch = { kind: _p.kind, undo: _p.undo, redo: _p.redo };
            }
            if (S.undoSeqArpSnapshot) {
                const { track, params } = S.undoSeqArpSnapshot;
                for (let k = 0; k < 8; k++) {
                    const pm = BANKS[4].knobs[k];
                    if (pm) S.bankParams[track][4][k] = params[k];
                }
            }
            S.redoAvailable = true;
            S.undoAvailable = false;
            S.pendingUndoSync = 5;
            showActionPopup('UNDO');
        } else {
            showActionPopup('NOTHING TO', 'UNDO');
        }
    }
    S.screenDirty = true;
}

function _onCC_transport(d1, d2) {
    /* SELECT-BEFORE-LOAD: transport is locked until a project is chosen. The
     * instance holds defaults, so Play would start an empty sequencer under the
     * picker — running, recording and undo all imply a project that isn't there
     * yet. One gate for the whole family rather than six at the set_param
     * sites, so a transport verb added later is locked by default. */
    if (S.awaitingProjectSelect) return;
    /* Undo button: press = undo; Shift+Undo = redo */
    if (d1 === MoveUndo && d2 === 127) undoPress(!!S.shiftHeld);

    /* Play: toggle transport; Shift+Play = restart transport; Delete+Play = deactivate_all; Mute+Play = toggle metro */
    if (d1 === MovePlay && d2 === 127) {
        /* Left or Right held + Play toggles Seq Follow (Josh, 2026-09-29) — and
         * does nothing else: the transport is not touched, so step record stays
         * open. FIRST, ahead of every other Play combo. Anywhere but session
         * view, the sound editors included; the popup says what happened. The
         * arrow's own page step (taken on press) stands. */
        if ((S.leftHeld || S.rightHeld) && !S.sessionView) {
            setSeqFollowOn(!seqFollowOn());
            S.followPaused = false;
            showActionPopup('FOLLOW', seqFollowOn() ? 'ON' : 'OFF');
            S.screenDirty = true;
            return;
        }
        /* Hold Note/Session + Play: every track back on the song, from either
         * world. The press already flipped the view (Note/Session switches at
         * once): the chord puts it back and swallows the release. */
        if (songBackChord()) {
            /* the press flipped the view (only at rest): put it back */
            if (S.nsFlipped) {
                S.sessionViewMomentary = false;
                S.noteSessionPressedTick = -1;
                S.sessionView = !S.sessionView;
                _switchViewCleanup();
                S.nsFlipped = false;
            } else if (S.nsLeftSong) {
                /* the press left the song world for Session View: back */
                S.nsLeftSong = false;
                songReturn();
                _switchViewCleanup();
            }
            S._modalSwallowCC = MoveNoteSession;
            invalidateLEDCache();
            forceRedraw();
            return;
        }
        /* Play ends a step-record session (Josh's exit ruling) and then means
         * what it always means — no swallowed press. */
        stepRecExit();
        if (S.deleteHeld) {
            if (!S.playing) {
                /* Stopped: panic clears will_relaunch + all clip state atomically for all tracks. */
                host_module_set_param('transport', 'panic');
                for (let t = 0; t < NUM_TRACKS; t++) {
                    S.trackWillRelaunch[t] = false;
                    S.trackQueuedClip[t]   = -1;
                }
                /* Mirror the playing-branch sweep so LEDs/UI stay in sync with audio panic. */
                unlatchAllTracks();
            } else {
                host_module_set_param('transport', 'deactivate_all');
                /* Unlatch Rpt1/Rpt2/TARP across all tracks — queued one-per-tick via pendingDefaultSetParams to avoid coalescing */
                unlatchAllTracks();
            }
        } else if (S.muteHeld) {
            S.muteUsedAsModifier = true;
            if (S.metronomeOn !== 0) S.metronomeOnLast = S.metronomeOn;
            S.metronomeOn = S.metronomeOn === 0 ? S.metronomeOnLast : 0;
            host_module_set_param('metro_on', String(S.metronomeOn));
            showActionPopup('METRO ' + (S.metronomeOn === 0 ? 'OFF' : 'ON'));
        } else if (songClipEdPlay()) {
            /* the region clip editor: its region, looping, from its start
             * (Loop + Play too: the clip world's page restart is not the song's) */
        } else if (S.loopHeld && !S.sessionView) {
            /* Loop+Play (Track View only): restart with active clip starting at
             * the first step of the visible page; other tracks land at the
             * musically-equivalent offset. Atomic single set_param. */
            const _lpAt   = S.activeTrack;
            const _lpIsDr = S.trackPadMode[_lpAt] === PAD_MODE_DRUM;
            const _lpPage = _lpIsDr ? (S.drumStepPage[_lpAt] | 0) : (S.trackCurrentPage[_lpAt] | 0);
            const _lpLane = _lpIsDr ? (S.activeDrumLane[_lpAt] | 0) : -1;
            host_module_set_param('transport', 'restart_at:' + _lpAt + ':' + _lpPage + ':' + _lpLane);
        } else if (songOnPlay()) {
            /* the song's: it starts from the selected section */
        } else if (S.shiftHeld) {
            /* Restart: atomic DSP-side stop+play. Single set_param avoids
             * coalescing flakiness when stop+play land in same audio block. */
            host_module_set_param('transport', S.playing ? 'restart' : 'play');
        } else {
            if (S.recordCountingIn) {
                disarmRecord();
            } else {
                /* Use the combined `transport=play_focus:T:C` set_param so the
                 * DSP arms the focused track's clip + sets playing=1 in a
                 * single buffer. Sending launch_clip + transport=play as two
                 * separate set_params coalesces (same buffer same channel),
                 * leaving clip_playing=0 on the first cycle after a clip
                 * clear (since clear leaves will_relaunch=0). */
                if (!S.playing && !S.sessionView
                        && !S.trackClipPlaying[S.activeTrack]
                        && !S.trackWillRelaunch[S.activeTrack]) {
                    const _at = S.activeTrack;
                    const _ac = S.trackActiveClip[_at];
                    host_module_set_param('transport', 'play_focus:' + _at + ':' + _ac);
                    S.trackQueuedClip[_at] = _ac;
                } else {
                    host_module_set_param('transport', S.playing ? 'stop' : 'play');
                }
            }
        }
    }

    /* Record button (CC 86): toggle arm/disarm */
    /* Shift+SAMPLE: Live Merge arm/stop (Josh's Front-4 chord shuffle,
     * 2026-08-31: live merge → Shift+Sample, quantized sampler →
     * Shift+Vol+Sample, freeing Shift+Record for step input). The shim only
     * consumes CC 118 under Shift when the volume knob is touched (its
     * sampler chord) or the sampler is engaged, so bare Shift+Sample reaches
     * us. View decides the scope:
     *   Session View → classic all-8-tracks capture; destination scene row
     *     picked post-stop via the placement dialog.
     *   Track View   → SINGLE-CLIP merge: only the active track's output is
     *     captured (DSP merge_arm "tN" solo mode) and on stop it commits
     *     straight into that track's focused clip — no placement dialog.
     * Merge state shows on the Record LED (red armed, green capturing). */
    /* Rec (plain) while the merge count-in is
     * running → CANCEL the merge (nothing is captured; back to idle). Must
     * precede the notice/stop checks below so a mid-count-in press aborts
     * rather than stops. */
    if (d1 === MoveRec && d2 === 127 && songOnRec()) return;
    if (d1 === MoveRec && d2 === 127 && S.mergeCountingIn) {
        _cancelMergeCountIn();
        return;
    }
    /* Plain Rec while the Live Merge NOTICE is up → begin the 1-bar count-in.
     * It reuses the record count-in machinery, then starts the transport and
     * captures from the top. */
    if (d1 === MoveRec && d2 === 127 && !S.shiftHeld && S.mergeNoticePending) {
        S.mergeNoticePending = false;
        if (S.playing) {
            /* Transport was started while the notice was up — merge is a
             * stopped-transport op, so just dismiss the notice. */
            forceRedraw();
            return;
        }
        const _bpm = (S.bpmMirror > 0 && isFinite(S.bpmMirror)) ? S.bpmMirror : 120;
        S.mergeCountingIn      = true;
        S.countInBeatStartMs = nowMs();
        S.countInQuarterMs = 60000 / _bpm;          /* a quarter note, in ms (the name is historical) */
        const _solo = S.mergeNoticeSingleTrack;
        mergeStemsArm(_solo);   /* its Audio tracks record their sound (before merge_arm) */
        if (_solo < 0) {
            S.mergeSingleTrack = -1;
            S.pendingDefaultSetParams.push({ key: 'merge_arm', val: '1' });
            showActionPopup('LIVE MERGE', 'Count-in, then', 'capturing all 8.', 'Rec to stop.');
        } else {
            S.mergeSingleTrack = _solo;
            S.pendingDefaultSetParams.push({ key: 'merge_arm', val: 't' + _solo });
            showActionPopup('LIVE MERGE', 'Count-in, then', 'this track.', 'Rec to stop.');
        }
        S.pendingMergeArm     = true;
        S.actionPopupEndTick  = nowMs() + 3000;
        return;
    }
    /* RECORD while a STEP RECORD session is open: leave it, shifted or not
     * (Josh's ruling). Bare Record used to fall through to the arm/punch
     * block below and start real-time recording with the session still open
     * underneath. This gate is the ONE owner of "Record leaves step record".
     * ⚠ It cannot simply be moved above the merge blocks: a merge count-in
     * already in flight must still cancel on Rec. The invariant that keeps
     * that safe is that no merge can BEGIN over a session — enforced at the
     * Shift+Sample door above and at this block's own entry gate below, not
     * by ordering here. */
    if (d1 === MoveRec && d2 === 127 && S.stepRecActive) {
        stepRecExit();
        return;
    }
    /* Shift+RECORD in Session View: record the clips into the song (Josh,
     * 2026-12-04) — its prompt, or its end. Step record is Track View's. */
    if (d1 === MoveRec && d2 === 127 && S.shiftHeld && S.sessionView && !soundModeCovered()) {
        songSqPress();
        return;
    }
    /* Shift+RECORD: STEP RECORD (SH-101 style; Josh's Front-4 ruling) —
     * the chord Live Merge vacated. Toggle: press again to leave. Only from
     * the resting state of a melodic/MIDI track with the transport stopped;
     * an ineligible press says why instead of dying silently. */
    if (d1 === MoveRec && d2 === 127 && S.shiftHeld) {
        /* ⚠ Not from behind a MODAL: soundModeCovered()'s set draws over
         * everything, so without this gate a session could open INVISIBLY —
         * pads then write real steps while the user answers a dialog, and the
         * one undo checkpoint is burned (review finding). Silent decline: a
         * popup would be as hidden as the session.
         * ⭑ Sound mode is NOT a cover any more (Josh, 2026-09-05: "step record
         * should be available from any place in track view" — including under
         * a module editor; pass-through is the contract, and the pads still
         * reach ui_input_pads under it). The popup and the cursor draw over
         * the editor like every other popup. */
        if (soundModeCovered()) return;
        /* ⚠ dspMergeState is a pollDSP MIRROR of a queued merge_arm (one-per-tick
         * drain + roundtrip), so it reads 0 for several ticks after a count-in
         * starts — the count-in flags are the only timely evidence. */
        if (S.dspMergeState !== 0 || S.mergeNoticePending || S.recordArmed ||
            S.mergeCountingIn || S.pendingMergeArm) return;
        if (!stepRecEligible()) {
            showActionPopup('STEP REC', ...(S.playing ? ['Stop transport', 'first.']
                                                      : ['Melodic tracks only.']));
            return;
        }
        stepRecEnter();
        return;
    }
    /* Plain Record while a Live Merge is armed/capturing STOPS the merge
     * (in addition to Play). Without this, only Shift+Record stopped it. */
    if (d1 === MoveRec && d2 === 127 && !S.shiftHeld && S.dspMergeState !== 0) {
        S.pendingDefaultSetParams.push({ key: 'merge_stop', val: '1' });
        return;
    }
    /* An Audio track records its INPUT (ui_audio_rec): a take running, or Rec
     * on an Audio track with no note take armed. A Slicer records its chops. */
    if (d1 === MoveRec && d2 === 127 && !S.shiftHeld && (S.auRec || !S.recordArmed) && auRecPress()) return;
    if (d1 === MoveRec && d2 === 127) {
        if (S.recordArmed) {
            if (S.recordCountingIn) {
                /* Record pressed during count-in → cancel queued transport+record */
                disarmRecord();
            } else {
            const _recT  = S.recordArmedTrack >= 0 ? S.recordArmedTrack : S.activeTrack;
            const _recAc = S.trackActiveClip[_recT];
            if (S.clipAdaptiveMode[_recT][_recAc] && !S.recordScheduledStop && S.playing) {
                /* Punch OUT — immediately (Josh, 2026-08-31: pressing record
                 * again during playback deactivates at once; it used to wait
                 * for the end of the page). The page-multiple length is kept:
                 * the clip is still locked to the page the playhead is in,
                 * only the recording stops NOW instead of at its edge. The
                 * lock + disarm still ride two ticks (set_param coalescing —
                 * two writes in one buffer lose one), which recordStopNow
                 * makes fire on the very next tick rather than at the page
                 * boundary. */
                const _recDrum = S.trackPadMode[_recT] === PAD_MODE_DRUM;
                const _recStp  = _recDrum ? S.drumCurrentStep[_recT] : S.trackCurrentStep[_recT];
                S.recordScheduledStop       = true;
                S.recordScheduledStopTarget = (Math.floor(_recStp / 16) + 1) * 16;
                /* Instant OUT belongs only to an instant IN. A take armed
                 * from stopped (count-in) keeps the old page-end stop. */
                S.recordStopNow             = S.recordArmedLive;
            } else {
                disarmRecord();
            }
            } /* end else (not counting in) */
        } else {
            /* Arming path. First gate: refuse if the active clip / lane is
             * playing in any non-Forward direction. Recording into Bwd / PPf /
             * PPb is confusing because the visual playhead is captured but
             * next-loop semantics fire the note at a shifted position. RvSt
             * (Step/Audio) is only meaningful during reverse motion, so it's
             * a no-op when Dir=Fwd and doesn't need to gate recording. */
            const _at = S.activeTrack;
            const _aac = S.trackActiveClip[_at];
            const _aIsDrum = S.trackPadMode[_at] === PAD_MODE_DRUM;
            const _apd = _aIsDrum
                ? (S.drumLanePlaybackDir[_at][S.activeDrumLane[_at]] | 0)
                : (S.clipPlaybackDir[_at][_aac] | 0);
            if (_apd !== 0) {
                S.recordBlockedDialog    = true;
                S.recordBlockedDialogSel = 0;  /* default OK */
                forceRedraw();
            } else if (!S.playing) {
            /* Stopped → DSP-side 1-bar count-in; transport+recording fire from render thread */
            /* MIDI-handler context: get_param is null here — use the tick-
             * maintained mirror (audit js-input-3). */
            const bpm = (S.bpmMirror > 0 && isFinite(S.bpmMirror)) ? S.bpmMirror : 120;
            S.recordArmed         = true;
            S.recordArmedLive     = false;      /* count-in take: page-end stop */
            S.recordCountingIn    = true;
            S.recordArmedTrack    = S.activeTrack;
            S.countInStartMs    = nowMs();
            S.countInBeatStartMs = nowMs();
            S.countInQuarterMs = 60000 / bpm;          /* a quarter note, in ms (the name is historical) */
            host_module_set_param('record_count_in', String(S.activeTrack));
            noteUndoUnit(); S.undoSeqArpSnapshot = null;
            setButtonLED(MoveRec, Red);
            /* Adaptive mode: entered when count-in finishes (transport start edge in tick) */
        } else {
            /* Playing → punch IN, immediately (Josh, 2026-08-31: record
             * during playback activates at once — you record from wherever
             * the playhead is). This retires the adaptive-arm DEFER (the old
             * recording=2: wait for the bar boundary + reset the playhead to
             * loop_start), which traded immediacy for a clean page start.
             * Adaptive LENGTH is untouched and orthogonal: an empty clip
             * still enters clipAdaptiveMode, so it grows by pages while you
             * record and locks to a page multiple at stop.
             * ⚠ The DSP still honours rv==2 (unreachable from here now) —
             * kept so a bar-quantized arm can come back as a choice without
             * re-plumbing; delete it only with its own reachability pass. */
            const _at = S.activeTrack, _ac = S.trackActiveClip[_at];
            const _isDrum = S.trackPadMode[_at] === PAD_MODE_DRUM;
            const _adaptive = _isDrum
                ? (!S.drumClipNonEmpty[_at][_ac] && !S.drumLaneLengthManuallySet[_at])
                : (!S.clipNonEmpty[_at][_ac] && !S.clipLengthManuallySet[_at][_ac]);
            S.recordArmed       = true;
            S.recordArmedLive   = true;         /* punch-in: instant disarm too */
            S.recordCountingIn  = false;
            S.recordArmedTrack  = _at;
            S.recordPendingPage = false;
            if (_adaptive && !S.songClipEd) S.clipAdaptiveMode[_at][_ac] = true;   /* (a region's clip never grows past it) */
            setButtonLED(MoveRec, Red);
            host_module_set_param('t' + _at + '_recording', '1');
            noteUndoUnit(); S.undoSeqArpSnapshot = null;
        }
        } /* end arming else (direction-gated) */
    }

    /* Sample press (no modifier): track held state; cancel dialogs/merge immediately on press */
    if (d1 === MoveSample && d2 === 127 && !S.shiftHeld) {
        S.sampleHeld           = true;
        S.sampleUsedAsModifier = false;
        /* A second tap closes whatever of the Sample flow is up. */
        if (sampleFlowUp() || (S.pendingSceneBakePicker && S.sampleFlow)) {
            closeSampleFlow();
            S.pendingSceneBakePicker = false;
            S.sampleUsedAsModifier   = true;
            forceRedraw();
        } else if (S.confirmBakeScene) {
            S.confirmBakeScene     = false;
            S.sampleUsedAsModifier = true;
            forceRedraw();
        } else if (S.confirmBake) {
            S.confirmBake             = false;
            S.confirmBakeDrumLoopOpen = false;
            S.confirmBakeWrapPhase    = false;
            S.sampleUsedAsModifier    = true;
            forceRedraw();
        }
    }
    /* Sample release (no modifier): the SAMPLE MENU (ui_resample.mjs) — Bake /
     * Resample / Live merge in Session View, Bake clip / Live merge track in
     * Track View (Josh, 2026-10-25: "a single short dialog/menu when sample is
     * pressed. pick what you want to do and select how"). It replaced the
     * scene-bake picker on a tap and the Shift+Sample Live Merge chord. */
    if (d1 === MoveSample && d2 === 0) {
        /* ⚠ Only if the PRESS was tracked as a plain press: a Shift+Sample
         * press never sets sampleHeld, so its release opens nothing —
         * including the shift-released-first ordering, where the release
         * itself arrives unshifted. */
        const _sampleWasHeld = S.sampleHeld;
        S.sampleHeld = false;
        if (_sampleWasHeld && !S.shiftHeld && !S.sampleUsedAsModifier) openSampleMenu();
    }

    /* Mute button: Delete+Mute = clear all (both views); toggle mute/solo on active track (Track View only).
     * Press: handle Delete+Mute immediately. Release: toggle mute/solo, but only if Mute was not used as
     * a modifier key (e.g. Mute+Play = metro toggle).
     * Skipped entirely during Schwung chain-edit co-run — Mute is ceded to the host as the slot-bypass
     * modifier there (see the MoveMute press tracker above). */
    if (d1 === MoveMute && d2 === 127) {
        if (S.deleteHeld) {
            if (!S.sessionView && S.trackPadMode[S.activeTrack] === PAD_MODE_DRUM) {
                /* Delete+Mute in drum track view: clear all drum lane mute/solo */
                S.drumLaneMute[S.activeTrack] = 0;
                S.drumLaneSolo[S.activeTrack] = 0;
                host_module_set_param('t' + S.activeTrack + '_drum_mute_all_clear', '1');
                S.muteUsedAsModifier = true;
                forceRedraw();
            } else {
                clearAllMuteSolo();
            }
        }
    }
    if (d1 === MoveMute && d2 === 0) {
        if (!S.muteUsedAsModifier && !S.deleteHeld && !S.sessionView) {
            if (S.shiftHeld) setTrackSolo(S.activeTrack, !S.trackSoloed[S.activeTrack]);
            else           setTrackMute(S.activeTrack, !S.trackMuted[S.activeTrack]);
        }
    }

    /* Left/Right: page nav in Track View — clamp to the loop window so
     * step-edit nav never lands on a page that won't play. */
    if ((d1 === MoveLeft || d1 === MoveRight) && d2 === 127 && !S.sessionView) {
        var _t_lr = S.activeTrack;
        /* STEP RECORD owns the arrows while its session is open: '>' is
         * rest (bare) or tie (pads held); '<' un-ties or backsteps, erasing
         * this session's data as it goes. Paging happens as a side effect of
         * the cursor's page-follow, so the arrows never double-page here. */
        if (S.stepRecActive) {
            stepRecArrow(d1 === MoveRight ? 1 : -1);
            return;
        }
        /* A selected AUTOMATION row owns the arrows: they page ITS cycle, and
         * the pad's/clip's page (and SeqFollow) are left alone. */
        if (autoCyclePageStep(d1 === MoveRight ? 1 : -1)) { S.screenDirty = true; return; }
        var _pageNow;
        if (S.trackPadMode[_t_lr] === PAD_MODE_DRUM) {
            var lsBase = S.drumLaneLoopStart[_t_lr] | 0;
            var startPage = lsBase >> 4;
            var lastPage  = startPage + Math.max(1, Math.ceil(S.drumLaneLength[_t_lr] / 16)) - 1;
            if (d1 === MoveLeft)
                S.drumStepPage[_t_lr] = Math.max(startPage, S.drumStepPage[_t_lr] - 1);
            else
                S.drumStepPage[_t_lr] = Math.min(lastPage, S.drumStepPage[_t_lr] + 1);
            _pageNow = S.drumStepPage[_t_lr];
        } else {
            var ac = effectiveClip(_t_lr);
            var lsBase = S.clipLoopStart[_t_lr][ac] | 0;
            var startPage = lsBase >> 4;
            var lastPage = startPage + Math.max(1, Math.ceil(S.clipLength[_t_lr][ac] / 16)) - 1;
            if (d1 === MoveLeft)
                S.trackCurrentPage[_t_lr] = Math.max(startPage, S.trackCurrentPage[_t_lr] - 1);
            else
                S.trackCurrentPage[_t_lr] = Math.min(lastPage, S.trackCurrentPage[_t_lr] + 1);
            _pageNow = S.trackCurrentPage[_t_lr];
        }
        /* ⭑ A SOUND SCREEN HIDES THE PAGE BAR (Josh, 2026-10-24: "a pop-up
         * when changing sequencer page in a module editor … 'Sequencer Page
         * x/x'"). Only the overview draws drawPositionBar, so over a module
         * editor, its menu or a sound card the arrows paged with nothing on
         * the OLED to say so. Numbered as the bar numbers its segments:
         * window-relative, so it reads the same 1..n the bar shows. Shown at
         * either end too, where the page does not move — that is the press
         * saying "this is the last one". Two lines: "SEQUENCER PAGE 16/16" is
         * wider than the card. Not while the editor's footer IS the page bar
         * (soundPageBarShown, transport running): the bar shows the move. */
        if (soundActive() && !soundPageBarShown())
            showActionPopupFor(SEQ_PAGE_POPUP_MS, 'SEQUENCER PAGE',
                               (_pageNow - startPage + 1) + '/' + (lastPage - startPage + 1));
        /* Paging by hand while the transport runs PAUSES Seq Follow, so the view
         * stays where the user went; the next real stop resumes it (the stop edge
         * in ui_dsp_bridge). The switch itself (ui_prefs) is untouched. */
        if (S.playing) S.followPaused = true;
        S.screenDirty = true;
    }

    /* Up/Down: scene group nav in Session View or while overview held; octave shift in Track View */
    if (d1 === MoveDown && d2 === 127 && (S.sessionView || S.sessionOverlayHeld) && S.sceneRow < NUM_CLIPS - 4) { S.sceneRow = Math.min(NUM_CLIPS - 4, S.sceneRow + 1); forceRedraw(); }
    if (d1 === MoveUp   && d2 === 127 && (S.sessionView || S.sessionOverlayHeld) && S.sceneRow > 0)              { S.sceneRow = Math.max(0, S.sceneRow - 1);              forceRedraw(); }
    if (d1 === MoveUp   && d2 > 0 && !S.sessionView && !S.sessionOverlayHeld) {
        if (isSampledTrack(S.activeTrack)) {
            /* Audio: the next pad page of chops, as a drum track's lane page */
            if (auSetPage(S.activeTrack, (S.auPage[S.activeTrack] | 0) + 1))
                showActionPopup('SLICES', ((S.auPage[S.activeTrack] | 0) * 32 + 1) + '-' + ((S.auPage[S.activeTrack] | 0) * 32 + 32));
            computePadNoteMap();
            forceRedraw();
        } else if (S.trackPadMode[S.activeTrack] === PAD_MODE_DRUM) {
            setDrumLanePage(S.activeTrack, 1);
            syncDrumLanesMeta(S.activeTrack);
            syncDrumLaneSteps(S.activeTrack, S.activeDrumLane[S.activeTrack]);
            computePadNoteMap();  /* PHASE-1: drum page change shifts lane mapping; re-push */
            forceRedraw();
        } else if (S.shiftHeld && _shiftOctavePress(1)) {
            /* Shift + Octave: zone B only (Pad Mode bank). */
        } else if (_customOctavePress(1)) {
            /* The Custom layout: a held chord moves alone. */
        } else {
        for (const p of S.liveActiveNotes) queueLiveNoteOff(S.activeTrack, p);
        S.liveActiveNotes.clear();
        S.trackOctave[S.activeTrack] = Math.min(4, S.trackOctave[S.activeTrack] + 1);
        computePadNoteMap();  /* PHASE-1: re-bake octave offset into DSP padmap */
        S.screenDirty = true;
        if (S.heldStep >= 0) forceRedraw();
        _customPadsOctaveNotice();
        }
    }
    if (d1 === MoveDown && d2 > 0 && !S.sessionView && !S.sessionOverlayHeld) {
        if (isSampledTrack(S.activeTrack)) {
            if (auSetPage(S.activeTrack, (S.auPage[S.activeTrack] | 0) - 1))
                showActionPopup('SLICES', ((S.auPage[S.activeTrack] | 0) * 32 + 1) + '-' + ((S.auPage[S.activeTrack] | 0) * 32 + 32));
            computePadNoteMap();
            forceRedraw();
        } else if (S.trackPadMode[S.activeTrack] === PAD_MODE_DRUM) {
            setDrumLanePage(S.activeTrack, 0);
            syncDrumLanesMeta(S.activeTrack);
            syncDrumLaneSteps(S.activeTrack, S.activeDrumLane[S.activeTrack]);
            computePadNoteMap();  /* PHASE-1: drum page change shifts lane mapping; re-push */
            forceRedraw();
        } else if (S.shiftHeld && _shiftOctavePress(-1)) {
            /* Shift + Octave: zone B only (Pad Mode bank). */
        } else if (_customOctavePress(-1)) {
            /* The Custom layout: a held chord moves alone. */
        } else {
        for (const p of S.liveActiveNotes) queueLiveNoteOff(S.activeTrack, p);
        S.liveActiveNotes.clear();
        S.trackOctave[S.activeTrack] = Math.max(-4, S.trackOctave[S.activeTrack] - 1);
        computePadNoteMap();  /* PHASE-1: re-bake octave offset into DSP padmap */
        S.screenDirty = true;
        if (S.heldStep >= 0) forceRedraw();
        _customPadsOctaveNotice();
        }
    }

}

/* The Sample menu's pick (ui_resample.mjs holds the menu itself). */
function _sampleMenuPick() {
    const id = sampleMenuPick();
    if (id === 'bake') {
        if (S.sessionView) { S.scenePickFor = 'bake'; S.pendingSceneBakePicker = true; }
        else _openClipBake();
    } else if (id === 'resample') {
        if (notPlayingForResample()) { S.scenePickFor = 'resample'; S.pendingSceneBakePicker = true; }
        else closeSampleFlow();
    } else if (id === 'resample_clip') {
        /* Session View: pick the clip on the grid. Track View: the active
         * track's active clip, as Bake clip takes it. */
        if (!notPlayingForResample()) closeSampleFlow();
        else if (S.sessionView) { S.scenePickFor = 'resample_clip'; S.pendingSceneBakePicker = true; }
        else openClipResampleOptions(S.activeTrack, S.trackActiveClip[S.activeTrack], 'menu');
    } else if (id === 'merge') {
        S.sampleFlow = false;
        _raiseMergeNotice();
    }
    forceRedraw();
}

/* Track View's bake: the confirm for the active track's clip. */
function _openClipBake() {
    const _bt = S.activeTrack, _bc = S.trackActiveClip[_bt];
    /* An Audio clip has no sequence to bake: Bake flattens what you hear in
     * the track's own terms (Josh, 2026-11-11: "the idea behind bake is
     * flatten what you hear in the context of the track type") — for an
     * Audio clip a resample IN PLACE, its REMIX and the rest of the clip's
     * settings going with the old sample (the take resets the clip). */
    if (S.trackPadMode[_bt] === PAD_MODE_AUDIO) {
        openClipResampleOptions(_bt, _bc, 'menu');
        if (S.confirmResample) { S.confirmResample.inPlace = true; S.confirmResample.bake = true; }
        return;
    }
    _openBakeConfirm();
}

/* The bake confirm for the active track's clip. A unique region's own copy
 * (a row past the Session's, in the region clip editor) bakes as the region
 * plays it: no loop count and no wrap to ask, its echoes past the end ringing
 * on into what follows. */
function _openBakeConfirm() {
    const _bt = S.activeTrack, _bc = S.trackActiveClip[_bt];
    const _isDrum = S.trackPadMode[_bt] === PAD_MODE_DRUM, _copy = _bc >= CLIP_HID0;
    S.confirmBake             = true;
    S.confirmBakeIsDrum       = _isDrum;
    S.confirmBakeIsMultiLoop  = !_isDrum && !_copy;
    S.confirmBakeSel          = _isDrum ? 2 : _copy ? 0 : 1;
    S.confirmBakeTrack        = _bt;
    S.confirmBakeClip         = _bc;
    S.confirmBakeDrumLoopOpen = false;
    S.confirmBakeWrapPhase    = false;
    S.screenDirty             = true;
}

/* A unique region's copy baked: mode 0 its clip, 1 the active drum lane, 2
 * every drum lane (through the track's MIDI FX module where one is in play). */
function _bakeCopy(t, c, mode) {
    if (mode !== 1 && bakeNeedsPrint(t)) { printStart(t, c, 1); return; }
    bakeSend(t + ' ' + c + ' ' + mode + ' 1 ' + (mode === 1 ? S.activeDrumLane[t] : 0) + ' 0', false, () => {
        noteUndoUnit(); S.undoSeqArpSnapshot = null;
        showActionPopup('BAKED');
        automationNoteListChangedElsewhere();        /* (its effects' automation went into the notes) */
        S.pendingBankRefresh      = t;
        if (mode) { S.pendingDrumResync = 2; S.pendingDrumResyncTrack = t; }
        else { S.pendingStepsReread = 2; S.pendingStepsRereadTrack = t; S.pendingStepsRereadClip = c; }
    });
}

/* Live merge, from the Sample menu (it was Shift+Sample until 2026-10-25).
 * View decides the scope: Session View = all 8 tracks, the destination row
 * picked after; Track View = the active track only. It raises the NOTICE;
 * plain Rec starts the count-in, Back cancels. A running merge is stopped by
 * Rec or Play, which is why the menu never needs to. */
function _raiseMergeNotice() {
    /* ⚠ Not over an open STEP RECORD session. Step record runs with the
     * transport STOPPED — exactly the condition that raises the notice — so
     * without this the notice goes up over the session, plain Rec then hits
     * the notice block ABOVE the step-record gate, and a merge count-in runs
     * while pads still write steps. Declining (rather than exiting for them)
     * keeps the two modes symmetric: step-record entry already refuses while
     * a merge is up. */
    if (S.stepRecActive) { showActionPopup('LIVE MERGE', 'Leave step record', 'first.'); return; }
    if (S.dspMergeState !== 0 || S.mergeNoticePending || S.mergeCountingIn) return;
    if (S.playing) { showActionPopupFor(2500, 'STOP TO MERGE', 'It records from the top'); return; }
    S.mergeNoticePending     = true;
    S.mergeNoticeSingleTrack = S.sessionView ? -1 : S.activeTrack;
}

function _onCC_side(d1, d2) {
    /* Track buttons CC40-43 */
    if (d1 >= 40 && d1 <= 43 && d2 === 127) {
        const idx     = d1 - 40;
        const clipIdx = S.sceneRow + (3 - idx);
        /* Scene-bake picker (set by Session-View Capture tap): row press selects
         * the scene to bake and goes straight to the scene-bake confirm dialog.
         * Picker is consumed before any other gesture so it doesn't double-fire. */
        if (S.pendingSceneBakePicker) {
            /* Picking a CLIP: a scene button picks nothing (the pads do). */
            if (S.scenePickFor === 'resample_clip') return;
            S.pendingSceneBakePicker    = false;
            if (S.scenePickFor === 'resample') { openResampleOptions(clipIdx); return; }
            S.confirmBakeScene          = true;
            S.confirmBakeSceneWrapPhase = false;
            S.confirmBakeSceneCondPhase = false;
            S.confirmBakeSceneSel       = 1;
            S.confirmBakeSceneClip      = clipIdx;
            S.screenDirty               = true;
            return;
        }
        /* Multi-track live merge placement: post-stop, row press picks
         * destination row and commits captured clips (per-track skip when
         * no notes captured — preserves existing clips on those tracks). */
        if (S.pendingMergePlacement) {
            S.pendingMergePlacement = false;
            S.mergePlacing      = true;      /* show "Placing…" until DSP → IDLE */
            S.mergePlacingScene = true;
            S.pendingDefaultSetParams.push({ key: 'merge_place_row', val: String(clipIdx) });
            S.screenDirty = true;
            return;
        }
        /* a unique region's clip editor: its side buttons are dark and do
         * nothing, with a modifier held too (Copy, Delete, Capture, Shift) */
        if (songClipEdSidesOff()) return;
        if (S.copyHeld) {
            if (S.copySrc && (S.copySrc.kind === 'step' || S.copySrc.kind === 'cut_step')) {
                /* step copy/cut in progress: swallow track/scene buttons — don't mix copy types */
            } else if (S.sessionView) {
                /* Copy/Cut: row-to-row gesture */
                if (!S.copySrc) {
                    S.copySrc = S.shiftHeld
                        ? { kind: 'cut_row', row: clipIdx }
                        : { kind: 'row', row: clipIdx };
                    invalidateLEDCache();
                    showActionPopup(S.shiftHeld ? 'CUT' : 'COPIED');
                } else if (S.copySrc.kind === 'row') {
                    if (!songSessionAsk('PASTE', rowSlots(clipIdx))) return;
                    copyRow(S.copySrc.row, clipIdx);
                    invalidateLEDCache();
                    forceRedraw();
                    showActionPopup('PASTED');
                } else if (S.copySrc.kind === 'cut_row') {
                    if (!songSessionAsk('PASTE', rowSlots(clipIdx))) return;    /* (the source's links follow it) */
                    cutRow(S.copySrc.row, clipIdx);
                    S.copySrc = { kind: 'row', row: clipIdx };
                    invalidateLEDCache();
                    forceRedraw();
                    showActionPopup('PASTED');
                }
                /* clip/cut_clip kinds: swallow — don't mix copy types */
            } else if (S.trackPadMode[S.activeTrack] === PAD_MODE_DRUM) {
                /* Track View drum clip copy/cut via track button */
                if (!S.copySrc) {
                    S.copySrc = S.shiftHeld
                        ? { kind: 'cut_drum_clip', track: S.activeTrack, clip: clipIdx }
                        : { kind: 'drum_clip',     track: S.activeTrack, clip: clipIdx };
                    invalidateLEDCache();
                    showActionPopup(S.shiftHeld ? 'CUT' : 'COPIED');
                } else if (S.copySrc.kind === 'drum_clip') {
                    if (!songPasteAsk(S.activeTrack, clipIdx, false)) return;
                    copyDrumClip(S.copySrc.track, S.copySrc.clip, S.activeTrack, clipIdx);
                    invalidateLEDCache();
                    forceRedraw();
                    showActionPopup('PASTED');
                } else if (S.copySrc.kind === 'cut_drum_clip') {
                    if (!songPasteAsk(S.activeTrack, clipIdx, true)) return;
                    cutDrumClip(S.copySrc.track, S.copySrc.clip, S.activeTrack, clipIdx);
                    S.copySrc = { kind: 'drum_clip', track: S.activeTrack, clip: clipIdx };
                    invalidateLEDCache();
                    forceRedraw();
                    showActionPopup('PASTED');
                }
                /* Other kinds: swallow — don't mix copy types */
            } else {
                /* Track View melodic clip copy/cut via track button */
                if (!S.copySrc) {
                    S.copySrc = S.shiftHeld
                        ? { kind: 'cut_clip', track: S.activeTrack, clip: clipIdx }
                        : { kind: 'clip', track: S.activeTrack, clip: clipIdx };
                    invalidateLEDCache();
                    showActionPopup(S.shiftHeld ? 'CUT' : 'COPIED');
                } else if (S.copySrc.kind === 'clip') {
                    if (!songPasteAsk(S.activeTrack, clipIdx, false)) return;
                    if (copyClip(S.copySrc.track, S.copySrc.clip, S.activeTrack, clipIdx) !== false) {
                        invalidateLEDCache();
                        forceRedraw();
                        showActionPopup('PASTED');
                    }
                } else if (S.copySrc.kind === 'cut_clip') {
                    if (!songPasteAsk(S.activeTrack, clipIdx, true)) return;
                    if (cutClip(S.copySrc.track, S.copySrc.clip, S.activeTrack, clipIdx) !== false) {
                        S.copySrc = { kind: 'clip', track: S.activeTrack, clip: clipIdx };
                        invalidateLEDCache();
                        forceRedraw();
                        showActionPopup('PASTED');
                    }
                }
                /* row/cut_row kinds: swallow — don't mix copy types */
            }
        } else if (S.shiftHeld && S.deleteHeld) {
            if (S.sessionView) {
                /* Shift+Delete+scene row (Session View): hard reset all 8 clips in row */
                if (!songSessionAsk('CLEAR', rowSlots(clipIdx))) return;
                for (let t = 0; t < NUM_TRACKS; t++) hardResetClip(t, clipIdx);
                forceRedraw();
                showActionPopup('CLIPS', 'CLEARED');
            } else {
                /* Shift+Delete+clip (Track View): full factory reset */
                if (!songSessionAsk('CLEAR', [[S.activeTrack, clipIdx]])) return;
                hardResetClip(S.activeTrack, clipIdx);
                forceRedraw();
                showActionPopup('CLIP', 'CLEARED');
            }
        } else if (S.deleteHeld) {
            if (S.sessionView) {
                /* Delete + scene row button (Session View): clear all 8 clips in that row */
                if (!songSessionAsk('CLEAR', rowSlots(clipIdx))) return;
                clearRow(clipIdx);
                forceRedraw();
                showActionPopup('SEQUENCES', 'CLEARED');
            } else {
                /* Delete + track button (Track View): clear the clip; keep S.playing if it's currently active */
                if (S.trackPadMode[S.activeTrack] === PAD_MODE_AUDIO) {
                    /* an Audio clip IS its sample: asked first (Josh, 2026-11-10) */
                    if (clipHasContent(S.activeTrack, clipIdx)) askClearAudioClip(S.activeTrack, clipIdx);
                    else showActionPopup('NO', 'SAMPLE');
                    forceRedraw();
                } else {
                    if (!songSessionAsk('CLEAR', [[S.activeTrack, clipIdx]])) return;
                    clearClip(S.activeTrack, clipIdx, true);
                    forceRedraw();
                    showActionPopup('SEQUENCE', 'CLEARED');
                }
            }
        } else if (S.captureHeld) {
            /* Capture + scene row: copy each track's currently *playing* or
             * *queued* clip into this row — a song region's copy (a hidden
             * row) included, so the row gets what the track actually plays.
             * Inactive/focused-but-not-playing clips are skipped — only what's
             * actually live participates in the capture. A row clip regions
             * link is asked first (IN SONG), as a paste over it is. Mark
             * Capture as consumed so the upcoming release doesn't open the
             * scene-bake picker. */
            S.captureUsedAsModifier = true;
            const plan = [];
            for (let t = 0; t < NUM_TRACKS; t++) {
                /* Only tracks whose active clip is *playing* (sequencer running)
                 * OR is currently queued contribute to the scene capture.
                 * Inactive/focused-but-silent tracks don't paint into the row. */
                const isLive = (S.trackClipPlaying[t] && S.trackActiveClip[t] !== clipIdx)
                            || (S.trackQueuedClip[t] >= 0 && S.trackQueuedClip[t] !== clipIdx);
                if (!isLive) continue;
                const srcC = S.trackQueuedClip[t] >= 0 ? S.trackQueuedClip[t] : S.trackActiveClip[t];
                if (srcC === clipIdx) continue;
                if (!trackClipHasContent(t, srcC)) continue;
                plan.push([t, srcC]);
            }
            if (plan.length && !songSessionAsk('CAPTURE', plan.map(([t]) => [t, clipIdx]))) return;
            /* one edit, one Undo step for the row (row_capture) */
            if (plan.length > 0) captureRow(clipIdx, plan);
            else { forceRedraw(); showActionPopup('NOTHING', 'TO CAPTURE'); }
        } else if (!S.sessionView && S.shiftHeld && (idx === 3 || idx === 0)) {
            /* Shift + TOP track button scrolls the clip window up one row,
             * Shift + BOTTOM scrolls it down (Josh, 2026-09-24). The window
             * (S.sceneRow) is shared by every track, so switching tracks keeps
             * you looking through the same rows. Shift+Up/Down stays free for
             * the octave. Nothing launches: a plain press still does that. */
            const _nr = idx === 3 ? S.sceneRow - 1 : S.sceneRow + 1;
            if (_nr >= 0 && _nr <= NUM_CLIPS - 4) { S.sceneRow = _nr; invalidateLEDCache(); forceRedraw(); }
        } else if (S.sessionView) {
            S.sceneBtnFlashTick[idx] = nowMs();
            /* Shift+side-button forces next-bar boundary launch regardless of
             * global launch_quant. Plain press honors launch_quant as before. */
            const _scKey = S.shiftHeld ? 'launch_scene_quant' : 'launch_scene';
            S.pendingDefaultSetParams.push({ key: _scKey, val: String(clipIdx) });
        } else if (songClipEdAssign(clipIdx)) {
            /* the region clip editor: the region's clip for this track (ui_song) */
        } else {
            const t            = S.activeTrack;
            const isActiveClip = S.trackActiveClip[t] === clipIdx;
            if (S.trackClipPlaying[t] && isActiveClip) {
                if (S.trackPendingPageStop[t]) {
                    /* Pending stop → cancel by re-launching legato */
                    host_module_set_param('t' + t + '_launch_clip', String(clipIdx));
                } else {
                    /* Playing → arm stop at next page boundary */
                    host_module_set_param('t' + t + '_stop_at_end', '1');
                }
            } else if (S.trackWillRelaunch[t] && isActiveClip) {
                /* Transport stopped, clip primed to restart → cancel */
                host_module_set_param('t' + t + '_deactivate', '1');
            } else if (S.trackQueuedClip[t] === clipIdx) {
                /* Queued to launch → cancel */
                host_module_set_param('t' + t + '_deactivate', '1');
            } else {
                /* Focus immediately so pads/OLED show the selected clip even
                 * while the prior clip is still playing toward its legato
                 * switch boundary. pollDSP will keep trackActiveClip in sync
                 * when DSP actually crosses the boundary.
                 * Page snaps to the page containing the clip's loop_start so
                 * a clip with a non-zero loop window doesn't briefly render
                 * its OOB region on select. Drum tracks: leave at 0 (drum
                 * loop_start is per-lane and refreshed by pendingDrumResync). */
                S.trackActiveClip[t]  = clipIdx;
                S.trackCurrentPage[t] = S.trackPadMode[t] === PAD_MODE_DRUM
                    ? 0
                    : Math.floor((S.clipLoopStart[t][clipIdx] | 0) / 16);
                refreshPerClipBankParams(t);
                if (S.trackPadMode[t] === PAD_MODE_DRUM) {
                    S.pendingDrumResync      = 2;
                    S.pendingDrumResyncTrack = t;
                }
                host_module_set_param('t' + t + '_launch_clip', String(clipIdx));
            }
        }
    }

}

/* ---- Unified knob response (2026-08-26 — matched to the generated canvas) ----
 *
 * Josh: "the generated canvas ui knobs feel perfect. i want that." So this is a
 * port of the host's own `src/shared/knob_engine.mjs`, not a fresh curve.
 *
 * ⚠⚠ THE PREMISE THE OLD CURVE WAS BUILT ON WAS FALSE AT THIS LAYER. Its comment
 * read: "The Move knobs fire ~2-4 ±1 detent messages per physical click at
 * ~8-35ms apart, so timing can't tell slow from fast." That describes the RAW
 * HARDWARE STREAM. It is not what a tool receives. shadow_ui BATCHES encoder
 * CCs and flushes ONE synthetic message per knob per frame, with the summed
 * detent count in the value — its own comment says so: "Modules using
 * decodeDelta() will get direction; modules reading the raw value get the
 * magnitude for acceleration" (shadow_ui.js, overtake flush).
 *
 * So `ccKnobDelta()` read the SIGN of an already-summed batch and threw the sum
 * away. Spin fast enough to land six detents in one frame and dAVEBOx saw "one
 * event, clockwise" — which is precisely the "slow as hell" Josh reported, and
 * why the generated editors (which DO read the magnitude) feel different on the
 * same hardware. Measured 2026-08-26, one fast flick of knob 3: 48% of detents
 * carried more than 1, up to ±6.
 *
 * Because the delivery is one call per knob per FRAME, the engine's divisor
 * curve transfers directly — same cadence it was tuned against. The rule:
 *
 *   first motion after idle (or a gap > KNOB_STALE_MS) → divisor 1
 *       an immediate ±1 "click", so a single detent still dials exactly.
 *   gap > KNOB_ACCEL_MED_MS  → divisor 16   (fine)
 *   gap > KNOB_ACCEL_FAST_MS → divisor 8
 *   otherwise                → divisor 4    (sweep)
 *
 * Accumulate the signed MAGNITUDE, emit whole units of the divisor, keep the
 * remainder. The accumulator must drain before reversing — that is the engine's
 * anti-jitter behaviour, and Math.trunc (toward zero) preserves it in both
 * directions.
 *
 * Three classes, one feel each:
 *  'cont'  — continuous values: the divisor curve above.
 *  'pick'  — discrete options (enums, octaves, small counts): a FIXED divisor,
 *            never accelerated, so a binary toggle and a 47-option picker feel
 *            the same. KNOB_PICK matches the engine's enum divisor exactly.
 *  'delib' — toggles, one-shot actions, destructive things: the same fixed-
 *            divisor accumulator at KNOB_DELIB, so an accidental brush cannot
 *            fire. Deliberately 2x 'pick'; it has no canvas counterpart.
 * Every knob site routes through ccKnobDelta or knobPick — no private
 * thresholds. */
const KNOB_ACCEL_FAST_MS = 50;    /* pinned against src/shared/knob_engine.mjs */
const KNOB_ACCEL_MED_MS  = 150;
const KNOB_STALE_MS      = 2000;
export const KNOB_PICK = 10, KNOB_DELIB = 20;

/* Gap-based divisor, per knob. Mirrors knob_engine.mjs::tickDivisor, including
 * its self-reset: a long pause makes the next turn a cold start rather than the
 * continuation of a stale curve. */
function knobDivisor(k, now) {
    const last = S.knobAccelLast[k] || 0;
    if (last === 0) return 1;
    const gap = now > last ? now - last : 0;
    if (gap > KNOB_STALE_MS) { S.knobAccelLast[k] = 0; S.knobAccelAcc[k] = 0; return 1; }
    if (gap > KNOB_ACCEL_MED_MS)  return 16;
    if (gap > KNOB_ACCEL_FAST_MS) return 8;
    return 4;
}

/* Fixed-divisor accumulator for the discrete classes. Takes the batch MAGNITUDE
 * like ccKnobDelta, so a fast spin pages through options at the speed of the
 * turn while a slow one still needs `need` detents per step. */
export function knobPick(k, dir, need) {
    if (!dir) return 0;
    if ((dir > 0) !== (S.knobLastDir[k] > 0)) { S.knobAccum[k] = 0; S.knobLastDir[k] = dir > 0 ? 1 : -1; }
    S.knobAccum[k] += dir;
    const steps = Math.trunc(S.knobAccum[k] / need);
    if (steps === 0) return 0;
    S.knobAccum[k] -= steps * need;
    return steps;
}

/* ONE discrete step per fire, at a rate that respects the batch magnitude.
 *
 * The shape 20 knob sites had hand-rolled, each with its own copy:
 *
 *     const dir = (d2 >= 1 && d2 <= 63) ? 1 : -1;   // SIGN ONLY
 *     S.knobAccum[knobIdx]++;                       // one per FRAME
 *     if (S.knobAccum[knobIdx] >= NEED) { S.knobAccum[knobIdx] = 0; ... }
 *
 * Both halves are wrong for the same reason the bank knobs were: a tool receives
 * ONE batched message per knob per frame carrying the frame's whole detent
 * count, so counting frames throws the spin speed away. Those 20 sites paged at
 * a fixed rate however fast you turned, and they spanned conductor, melodic AND
 * drum banks -- this was never a drum problem, it was an "every branch invents
 * its own feel" problem (Josh, 2026-08-26: "there's nothing special about the
 * patterns in those banks that should require special treatment").
 *
 * ⭑ The return is CLAMPED to a single step deliberately. These are discrete,
 * one-shot and destructive controls -- a confirm dialog, a bool toggle, a DSP
 * key that takes a ±1 DIRECTION rather than an amount. Making them faster must
 * not make them fire twice or skip an option, so the magnitude speeds up HOW
 * OFTEN a step fires, never how big it is. Params that genuinely want a
 * proportional jump use ccKnobDelta instead.
 *
 * The sign always matches the caller's own `dir`, so a body written against
 * `dir` keeps working untouched -- which is what made converting 20 sites a
 * mechanical change rather than 20 judgement calls. */
/* Apply legato to the active clip (or, on a drum track, the active lane):
 * every note extends to the next. One undo unit. */
function applyLegato(isDrum) {
    const t = S.activeTrack;
    const ls = isDrum ? (S.drumLaneLoopStart[t] | 0) : (S.clipLoopStart[t][S.trackActiveClip[t]] | 0);
    if (ls > 0) { refuseLoopNotAtOne(); return false; }   /* CROP FIRST, like every transform */
    if (isDrum) {
        const l = S.activeDrumLane[t];
        host_module_set_param('t' + t + '_l' + l + '_lgto_apply', '1');
        S.pendingDrumResync      = 2;
        S.pendingDrumResyncTrack = t;
    } else {
        host_module_set_param('t' + t + '_lgto_apply', '1');
        S.pendingStepsReread      = 2;
        S.pendingStepsRereadTrack = t;
        S.pendingStepsRereadClip  = S.trackActiveClip[t];
    }
    noteUndoUnit(); S.undoSeqArpSnapshot = null;
    showActionPopup('LGTO', 'APPLIED');
    return true;
}

/* CROP: the loop window becomes the whole clip — its steps move to step 1,
 * everything outside is removed, the length stays (the DSP's tN_crop /
 * tN_lL_crop / tN_all_lanes_crop). Undoable, one unit. When the UI can tell
 * there is nothing to crop (the loop already starts at step 1 and nothing
 * lies past its end) it says so and sends nothing; ALL LANES cannot see every
 * lane, so it always sends (the DSP ignores a crop with nothing to do). */
function applyCrop(isDrum, allLanes) {
    const t = S.activeTrack;
    if (allLanes) {
        host_module_set_param('t' + t + '_all_lanes_crop', '1');
        S.drumLaneLoopStart[t] = 0;
        S.drumStepPage[t] = 0;
        S.pendingDrumResync = 2; S.pendingDrumResyncTrack = t;
    } else if (isDrum) {
        const l   = S.activeDrumLane[t];
        const ls  = S.drumLaneLoopStart[t] | 0;
        const len = S.drumLaneLength[t];
        const st  = S.drumLaneSteps[t][l];
        let past = false;
        for (let s = ls + len; s < st.length && !past; s++) if (st[s] !== '0') past = true;
        if (ls === 0 && !past) { showActionPopup('NOTHING TO', 'CROP'); return false; }
        host_module_set_param('t' + t + '_l' + l + '_crop', '1');
        S.drumLaneLoopStart[t] = 0;
        S.drumStepPage[t] = 0;
        S.pendingDrumLaneResync = 2; S.pendingDrumLaneResyncTrack = t; S.pendingDrumLaneResyncLane = l;
    } else {
        const ac    = S.trackActiveClip[t];
        const ls    = S.clipLoopStart[t][ac] | 0;
        const len   = S.clipLength[t][ac];
        const steps = S.clipSteps[t][ac];
        let past = false;
        for (let s = ls + len; s < steps.length && !past; s++) if (steps[s]) past = true;
        if (ls === 0 && !past) { showActionPopup('NOTHING TO', 'CROP'); return false; }
        host_module_set_param('t' + t + '_crop', '1');
        /* Mirror for an instant redraw, then re-read the truth. */
        for (let s = 0; s < len; s++) steps[s] = steps[ls + s] | 0;
        for (let s = len; s < steps.length; s++) steps[s] = 0;
        S.clipLoopStart[t][ac] = 0;
        S.trackCurrentPage[t] = 0;
        S.pendingStepsReread      = 2;
        S.pendingStepsRereadTrack = t;
        S.pendingStepsRereadClip  = ac;
    }
    noteUndoUnit(); S.undoSeqArpSnapshot = null;
    showActionPopup('CROPPED');
    return true;
}

/* Clock Shift, Nudge and Beat Stretch x2 need the loop at step 1: say so, and
 * where to go. Not the deferring popup — the knob is still being touched. */
/* Beat Stretch ×2 would overwrite hits past the loop end (the DSP refuses,
 * stretch_blocked / all_lanes_stretch_result 2). Same CROP FIRST door. */
export function refuseNotesPastEnd() {
    showActionPopupFor(LOOP_NOT_AT_1_MS, 'NOTES PAST', 'THE LOOP END', 'CROP FIRST');
    forceRedraw();
}
function refuseLoopNotAtOne() {
    /* Josh's wording (2026-09-27): "LOOP STARTS AFTER STEP 1 / CROP FIRST".
     * Three lines: the first does not fit the card's width in one. */
    showActionPopupFor(LOOP_NOT_AT_1_MS, 'LOOP STARTS AFTER', 'STEP 1', 'CROP FIRST');
    forceRedraw();
}

/* ALL LANES: how many lanes of the active drum clip loop from past step 1
 * (the DSP's count — the UI mirrors only the active lane's loop). */
function lanesOffGrid(t) {
    return parseInt(host_module_get_param('t' + t + '_lanes_off_grid'), 10) || 0;
}

/* After a slot or CHORD bank edit: re-bake the pads now when asked (the tick
 * does it otherwise). The palette is sidecar state, saved with the rest of it. */
/* ---- the octave buttons on the Custom layout ------------------------------
 * A held chord pad: the buttons move THAT chord an octave. Otherwise Octave
 * moves the whole surface — the chord row's own octave here, the pads' in the
 * caller's path (Josh, 2026-10-22: Octave moves everything, Shift + Octave the
 * pads alone; the old "the region last touched" rule is retired). Returns true
 * when the press was taken here. */
function _octLabel(v) { return v > 0 ? '+' + v : String(v); }
function _customOctavePress(dir) {
    const t = S.activeTrack;
    if (!customLayoutOn(t)) return false;
    const k = customEditTarget(t);
    if (k >= 0) {
        const r = customChordTranspose(t, k, dir);
        if (r.ok) chordApplyRevoice(r.rv, { record: false });
        else if (r.why === 'range') showActionPopup('OUT OF RANGE');
        forceRedraw();
        return true;
    }
    customChordOctaveStep(t, dir);
    return false;
}
function _customPadsOctaveNotice() {
    const t = S.activeTrack;
    if (customLayoutOn(t)) showActionPopup('OCTAVE', _octLabel((S.trackOctave[t] | 0) - DEFAULT_TRACK_OCTAVE));
}
/* Shift + Octave: zone B alone — the B split, Piano's top octave, or the pads
 * above the chords (shiftOctaveZoneB). Where there is no zone B the press is
 * not taken and Octave moves the whole surface. */
function _shiftOctavePress(dir) {
    const t = S.activeTrack;
    if (S.trackPadMode[t] === PAD_MODE_DRUM) return false;
    for (const p of S.liveActiveNotes) queueLiveNoteOff(t, p);
    S.liveActiveNotes.clear();
    const said = shiftOctaveZoneB(t, dir);
    if (!said) return false;
    computePadNoteMap();
    showActionPopup(said[0], said[1]);
    forceRedraw();
    return true;
}

function _chordEdited() {
    /* An edit to a HELD chord re-voiced it: book what it lost and gained. */
    if (S.chordPendingRevoice) { chordApplyRevoice(S.chordPendingRevoice); S.chordPendingRevoice = null; }
    if (S.chordPadmapNow) { S.chordPadmapNow = false; computePadNoteMap(); }
}

function knobStep(k, d2, need) {
    const steps = knobPick(k, decodeDelta(d2), need);
    return steps === 0 ? 0 : (steps > 0 ? 1 : -1);
}

/* BANKS knobDef -> response class (generic bank path). */
const KNOB_PICK_FMTS = [fmtRes, fmtDiq, fmtPlayDir, fmtLen, fmtGateMod,
                        fmtDly, fmtArpStyle, fmtArpRate, fmtArpSteps, fmtArpOct];
function knobClass(pm) {
    if (pm.lock || pm.scope === 'action' || pm.fmt === fmtBool) return 'delib';
    if (KNOB_PICK_FMTS.indexOf(pm.fmt) >= 0 || (pm.max - pm.min) <= 16) return 'pick';
    if ((pm.max - pm.min) <= PAGE_KNOB.midMax) return 'land';
    return 'cont';
}
/* ⭑ A VALUE YOU LAND ON (Josh, 2026-10-07, Note Offset on its bank knob against
 * the macro pointing at it: "i prefer the macro feel"). The band above the
 * picks — transposes, intervals, pitch feedback — is not swept, it is set: the
 * bank knob counts detents flat, at the cost the macro pays (bankMacroTravel in
 * ui_sound.mjs), so the two are one knob. */
function knobLandNeed(pm) {
    return (pm.sens && pm.sens > 1) ? pm.sens : pageIntDetents(pm.min, pm.max);
}

/* ---- Drum NOTE FX (bank 1): the DECLARATIVE half ----------------------------
 *
 * The drum flavour of NOTE FX edits the SAME eight params as the melodic one and
 * writes them to the active LANE instead of the track. That difference is the
 * only thing that was ever special about it — Josh, 2026-08-26: "there's nothing
 * special about the patterns in those banks that should require special
 * treatment." He was right, and this is that claim expressed in code.
 *
 * Each entry says WHERE the value lives; everything else — range, response class,
 * accumulation, scaling, clamping — is read from `BANKS[1].knobs[i]`, the exact
 * metadata the melodic path uses. So the two cannot drift again: there is no
 * second copy of the range to fall out of step, and no second choice of feel.
 *
 * ⚠ That drift is not hypothetical. Both of Josh's drum knob reports came from
 * it — first the whole branch ran unscaled while melodic ran scaled, then its
 * hardcoded clamps sat beside a metadata copy of the same numbers.
 *
 * `get`/`set` stay per-entry because the JS-side mirrors genuinely differ (some
 * params shadow into bankParams, some into a per-lane array, Qnt into both).
 * Those are STORAGE, not feel, which is exactly the split worth making. */
const drumPfx = (t, lane, name, v) =>
    host_module_set_param('t' + t + '_l' + lane + '_pfx_set', name + ' ' + v);

export const DRUM_NOTEFX_SITES = {
    2: { pfx: 'velocity_offset', meta: () => BANKS[1].knobs[2],
         get: (t, lane) => S.bankParams[t][1][1] | 0,
         set: (t, lane, v) => { S.bankParams[t][1][1] = v; drumPfx(t, lane, 'velocity_offset', v); } },
    3: { pfx: 'quantize', meta: () => BANKS[1].knobs[3],
         get: (t, lane) => S.drumLaneQnt[t] | 0,
         set: (t, lane, v) => { S.drumLaneQnt[t] = v; S.bankParams[t][1][2] = v;
                                drumPfx(t, lane, 'quantize', v); } },
    4: { pfx: 'note_length_mode', meta: () => BANKS[1].knobs[4],
         get: (t, lane) => S.drumLaneLenMode[t][lane] | 0,
         set: (t, lane, v) => { S.drumLaneLenMode[t][lane] = v;
                                drumPfx(t, lane, 'note_length_mode', v); } },
    5: { pfx: 'gate_time', meta: () => BANKS[1].knobs[5],
         get: (t, lane) => S.bankParams[t][1][0] | 0,
         set: (t, lane, v) => { S.bankParams[t][1][0] = v; drumPfx(t, lane, 'gate_time', v); } },
};

/* ---- The remaining PURE sites, by bank ---------------------------------------
 *
 * ⚠ These banks publish STUB metadata on purpose (`_X`, `_XR`, `_XQ` in
 * BANKS[0]/BANKS[7]): their labels and their "unset" defaults are drawn by
 * custom render branches, so there is no real range to inherit the way the drum
 * NOTE FX table inherits BANKS[1]. The range is therefore DECLARED here, and
 * this table is its only home — not a second copy of something the metadata
 * already knows. That distinction is why `meta` is optional on a site.
 *
 * Everything else is identical to the NOTE FX table: storage varies, feel does
 * not. Each `cls` below reproduces exactly what its branch had hand-picked, so
 * this is a move, not a retune. */
export const DRUM_CONFIG_SITES = {          /* ALL LANES bank (drum, bank 7) */
    0: { cls: 'pick', min: 0, max: 5,        /* Res — all-lane resolution */
         /* Unset (the cell reads "--" at rest), a turn starts from the selected
          * lane's resolution. It used to start from -1, so the first notch
          * either way clamped to index 0 — every lane jumped to 1/32, and
          * turning DOWN from 1/16 doubled the speed (device, 2026-10-16). */
         get: (t) => {
             if (S.bankParams[t][7][0] >= 0) return S.bankParams[t][7][0];
             const i = TPS_VALUES.indexOf(S.drumLaneTPS[t] || 24);
             return i >= 0 ? i : 1;
         },
         set: (t, lane, v) => {
             S.bankParams[t][7][0] = v;
             S.drumLaneTPS[t] = TPS_VALUES[v];
             host_module_set_param('t' + t + '_all_lanes_clip_resolution', String(v));
             S.pendingDrumResync = 2; S.pendingDrumResyncTrack = t;
         } },
    3: { cls: 'cont', min: 0, max: 100,      /* Qnt — quantize all lanes */
         get: (t) => S.bankParams[t][7][3] < 0 ? 0 : S.bankParams[t][7][3],
         set: (t, lane, v) => {
             S.bankParams[t][7][3] = v; S.drumLaneQnt[t] = v; S.bankParams[t][1][2] = v;
             host_module_set_param('t' + t + '_drum_lanes_qnt', String(v));
         } },
    5: { cls: 'pick', min: 0, max: 8,        /* InQ — per-track input quantize */
         get: (t) => S.drumInpQuant[t] | 0,
         set: (t, lane, v) => {
             S.drumInpQuant[t] = v; S.bankParams[t][7][5] = v;
             host_module_set_param('t' + t + '_diq', String(v));
         } },
    7: { cls: 'delib', min: 0, max: 1,       /* SyncRpt — bool, must resist a brush */
         get: (t) => S.bankParams[t][7][7] | 0,
         set: (t, lane, v) => {
             S.bankParams[t][7][7] = v;
             host_module_set_param('t' + t + '_drum_repeat_sync', String(v));
         } },
};

export const DRUM_LANE_SITES = {            /* per-lane drum config bank (bank 0) */
    4: { cls: 'pick', min: 0,                /* Eucl — Bjorklund hit count */
         /* ⭑ A DYNAMIC ceiling: the hit count cannot exceed the lane's length.
          * Supporting a function here is what let this site join the table at
          * all — the alternative was leaving it bespoke over one expression. */
         max: (t) => S.drumLaneLength[t],
         get: (t, lane) => Math.min(S.drumLaneEuclidN[t][lane] | 0, S.drumLaneLength[t]),
         set: (t, lane, v, prev) => {
             /* Needs the PREVIOUS value: the DSP stamps a transition, not a
              * level. That is why the applier hands `set` the old value too. */
             host_module_set_param('t' + t + '_l' + lane + '_euclid_stamp',
                                   prev + ' ' + v + ' ' + stepEntryVelocity(t, -1, true));
             S.drumLaneEuclidN[t][lane] = v;
             S.bankParams[t][0][4] = v;
             S.pendingDrumLaneResync = 2; S.pendingDrumLaneResyncTrack = t;
             S.pendingDrumLaneResyncLane = lane;
         } },
};

/* Melodic CLIP K5 = InQ. The SAME param as DRUM_CONFIG_SITES[5] — same DSP key,
 * same range, same pace — differing only in which mirror the bank overview
 * reads. Declared beside its twin deliberately: this pairing is exactly the
 * shape that drifted on the NOTE FX banks, and a reader who changes one will
 * now see the other. */
export const CLIP_MELODIC_SITES = {
    4: { cls: 'pick', min: 0, max: 8,
         get: (t) => S.drumInpQuant[t] | 0,
         set: (t, lane, v) => {
             S.drumInpQuant[t] = v; S.bankParams[t][0][4] = v;
             host_module_set_param('t' + t + '_diq', String(v));
         } },
};

/* Apply one TABLE-DRIVEN knob turn. Returns true if the knob is in the table, so
 * the caller can `return` — an unknown knob falls through to whatever bespoke
 * branch follows rather than being silently swallowed.
 *
 * A site declares only what genuinely varies:
 *   meta   — () => a BANKS entry, when the bank publishes a real one. Range and
 *            response class then come from there and CANNOT drift from the UI.
 *   cls / min / max — the same three, declared inline, for banks whose metadata
 *            is a deliberate stub (see DRUM_CONFIG_SITES). `max` may be a
 *            function when the ceiling is dynamic.
 *   get/set — where the value lives, and what applying it entails.
 *
 * Everything else — accumulation, magnitude, scaling, deceleration, clamping —
 * happens here, once, for every site. That is the whole point: a branch can
 * choose its storage, never its feel. */
function applyTableKnob(site, knobIdx, d2, t, lane) {
    if (!site) return false;
    const pm  = site.meta ? site.meta() : site;
    const min = typeof pm.min === 'function' ? pm.min(t, lane) : pm.min;
    const max = typeof pm.max === 'function' ? pm.max(t, lane) : pm.max;
    const cls = site.cls || knobClass(pm);
    const step = cls === 'cont'
        ? ccKnobDelta(d2, knobIdx, bankStep({ min, max }))
        : cls === 'land' ? knobPick(knobIdx, decodeDelta(d2), knobLandNeed({ min, max, sens: pm.sens }))
        : knobStep(knobIdx, d2, cls === 'delib' ? KNOB_DELIB : KNOB_PICK);
    if (step !== 0) {
        const cur = site.get(t, lane);
        const nv  = Math.max(min, Math.min(max, cur + step));
        if (nv !== cur) site.set(t, lane, nv, cur);
        S.screenDirty = true;
    }
    return true;
}

function applyDrumNoteFxKnob(knobIdx, d2, t, lane) {
    return applyTableKnob(DRUM_NOTEFX_SITES[knobIdx], knobIdx, d2, t, lane);
}


/* How much VALUE one detent is worth at full speed, scaled so a sweep costs the
 * same GESTURE whatever the parameter's range — an analog pot's feel, where the
 * distance your fingers travel maps to a proportion of the range rather than to
 * a count of integers (Josh, 2026-08-26).
 *
 * SWEEP_UNITS is the one tunable: the knob units a full-range sweep should cost.
 * 128 is chosen so a 0-127 parameter — the commonest range on the device, and
 * the anchor everything else was tuned against — keeps a step of exactly 1 and
 * feels precisely as it does today. Only WIDER ranges are scaled.
 *
 * ⭑ The host's own hosted-canvas cells already do this (`ui_cells.mjs`:
 * `inc = cell.step || (max - min) / 100`), which is part of why those knobs feel
 * right on wide params and dAVEBOx's did not.
 *
 * ⚠ Floors at 1, never below: a step of 0 would make a knob completely dead.
 *
 * ⚠ pm.step (declared by two params, Quant and Gate) is STILL not read here. It
 * has never been read by anything since the factory gained it, so honouring it
 * now would silently change two params on the strength of a declaration nobody
 * has ever felt. Left as its own decision. */
/* SWEEP_UNITS — the ONE tunable, and now it means something you can measure:
 * a full min-to-max sweep costs about this many encoder counts at normal turning
 * speed. Lower = faster knobs, everywhere.
 *
 * ⚠⚠ Move's encoder sends SEVERAL COUNTS PER PHYSICAL CLICK — measured
 * 2026-08-26, ~2800 counts from a few seconds of flicking one knob, far more
 * than that knob has detents. That is why the first cut felt slow: it treated a
 * count as a click, so 0-127 cost ~508 counts (roughly four revolutions) at full
 * speed. Josh: "i can't do the full travel without breaking my wrist... and i'm
 * testing with delay level, which is only 0-127."
 *
 * The MEASURED canvas figure is 80 — see below. It ships at 100: Josh, having
 * felt 80, asked for "a tad slower", and the same move shrinks the fast-spin
 * leap (a 0-127 param steps +9/+10 at 80, +7/+8 at 100) because both are the
 * same quantity — value-per-count. Slower and smoother are not a trade here.
 *
 * 80 is MEASURED FROM THE THING WE ARE MIMICKING, not guessed. A canvas float
 * param (freeverb room_size: min 0, max 1, step 0.05) is 20 steps across its
 * range, and knob_engine moves step/divisor per count — so a full canvas sweep
 * costs 20 x 4 = 80 counts. dAVEBOx's delay level (0-127, one value per 4
 * counts) was costing 508. That 6x IS the difference Josh could feel.
 *
 * ⭑ This is also what makes the range irrelevant to the FEEL, which is what he
 * asked for: a 0-5 param and a 0-400 param both cross in the same gesture,
 * because the value each count buys is derived from the range rather than being
 * a fixed 1. */
/* SWEEP_UNITS now lives in ui_engine.mjs (imported above) so the TESTS can read
 * the live value instead of hard-coding it. Tuning it must stay a ONE-NUMBER
 * change — Josh, 2026-08-26: "i just want to make sure that we can fine tune
 * knobs that use the general rules without it turning into a big thing." */

/* The divisor the curve uses at normal turning speed. Everything is expressed
 * RELATIVE to it: at speed a count is worth a full unit, and easing off into
 * divisor 8 or 16 makes each count worth a half or a quarter of that. Without
 * this normalisation the fast band was itself divided by 4, which is precisely
 * the four-revolution sweep above. */
const KNOB_FAST_DIVISOR = 4;

/* Value one encoder count buys at normal speed. Deliberately FRACTIONAL — a
 * narrow param is worth a fraction of a value per count, and the accumulator in
 * ccKnobDelta carries the remainder so nothing is lost. Flooring this at 1 (the
 * first cut did) is what pinned narrow params to one-value-per-count and made
 * the feel range-dependent again. */
function bankStep(pm) {
    const range = Math.abs(pm.max - pm.min);
    if (!(range > 0)) return 1;
    return range / SWEEP_UNITS;
}

export function ccKnobDelta(d2, k, stepScale) {
    /* decodeDelta, NOT a sign test: the value carries the whole frame's detent
     * count and discarding it is the bug this replaced. */
    const dir = decodeDelta(d2);
    if (!dir) return 0;
    const now = Date.now();
    const div = knobDivisor(k, now);
    S.knobAccelLast[k] = now;

    /* ---- DECELERATION, which is the actual ask ----
     * A wide param needs a big step to sweep in a human gesture, and a step of
     * ONE to be dialled exactly. Both, from the same knob, chosen by how fast it
     * is turning: the value moved per detent is `step / divisor`, accumulated as
     * a FRACTION and spent when it reaches a whole unit.
     *
     *   turning normally (divisor 4)  → the full range-scaled step: an analog
     *                                   pot, same gesture whatever the range.
     *   turning slowly   (divisor 16) → a QUARTER of it, so the knob decelerates
     *                                   into single-unit precision as you ease off.
     *
     * This is exactly what the host's engine does for FLOAT params — step/divisor
     * per tick — and why those knobs feel right at both ends. Integer params
     * could not express a fractional move, which is why dAVEBOx needed the
     * accumulator to carry the remainder rather than rounding it away.
     *
     * ⚠ The FIRST motion after idle is pinned to one unit of value, never the
     * scaled step. That is the "click" that makes an exact value dialable: tap
     * the knob one detent and the param moves by exactly 1, on any range. */
    if ((dir > 0) !== (S.knobAccelDir[k] > 0)) S.knobAccelDir[k] = dir > 0 ? 1 : -1;
    /* Normalised against the FAST divisor: at normal speed a count is worth a
     * whole unit of `scale`, and easing off divides it down from there.
     *
     * ⚠ The cold-start case is NOT scaled at all — it contributes exactly one
     * unit of value, on any range. Running it through the same expression gave
     * it `1 * 4 / 1` = four, so the deliberate single tap moved by 4 on a narrow
     * param. The test caught that within a minute of the normalisation landing;
     * it is the reason the branch is written out rather than folded in. */
    const scale = (stepScale > 0) ? stepScale : 1;
    let inc = (div === 1) ? dir : dir * scale * KNOB_FAST_DIVISOR / div;

    /* ⭑ THE FINE BANDS NEVER MOVE MORE THAN ONE VALUE PER COUNT. Deceleration
     * is only half the promise — "can be dialed in to a single dent when turning
     * pretty slowly" (Josh) means the slow end must reach the SMALLEST possible
     * increment, on any range. Without this cap a 0-400 param eased right down
     * still moved 1.25 per count, stepping 1,1,1,2,1,1,1,2 — visibly not
     * dialable, and caught by the test rather than by reading the arithmetic.
     * Narrow params are already far below the cap, so it only binds where the
     * range scaling would otherwise overshoot. */
    if (div > KNOB_FAST_DIVISOR) {
        const cap = Math.abs(dir);
        if (Math.abs(inc) > cap) inc = inc > 0 ? cap : -cap;
    }
    S.knobAccelAcc[k] += inc;
    const units = Math.trunc(S.knobAccelAcc[k]);
    if (units === 0) return 0;
    S.knobAccelAcc[k] -= units;
    return units;
}

/* Hold a step + jog turn (spec §2, Josh 2026-09-02): RIGHT reveals the STEP
 * bank's page for the held step, LEFT returns to where you were. Two
 * positions, no cycling — extra right turns at the reveal and extra left
 * turns at the origin do nothing. Called from ui.js AHEAD of sound mode and
 * of the bank walk, so while a step is held the jog belongs to this and to
 * nothing else (Shift+jog included: no track switch mid-hold). A jog turn
 * while a step is down is an edit gesture, so it promotes the press to a
 * hold like a knob turn does. Already ON the STEP bank there is nothing to
 * reveal or return to: both directions do nothing. */
export function heldStepJog(d2) {
    if (S.heldStep < 0) return false;
    if (S.heldStepBtn >= 0 && S.stepBtnPressedTick[S.heldStepBtn] >= 0) S.stepHoldPromote = true;
    if (S.shiftHeld) return true;                 /* Shift+jog is declined while a step is held */
    const delta = decodeDelta(d2);
    if (delta === 0) return true;
    if (nowMs() - S.stepRevealJogTick < STEP_REVEAL_DEBOUNCE_MS) return true;
    if (S.activeBank === BANK_STEP) return true;
    /* Nothing to reveal on an empty step; the hold still owns the jog. */
    if (delta > 0 && !S.stepReveal && !stepRevealAvailable()) return true;
    if (delta > 0 && !S.stepReveal) { S.stepReveal = true;  S.stepRevealJogTick = nowMs(); forceRedraw(); }
    else if (delta < 0 && S.stepReveal) { S.stepReveal = false; S.stepRevealJogTick = nowMs(); forceRedraw(); }
    return true;
}

function _onCC_stepedit(d1, d2) {
    /* ⭑ Any knob turn while a step is DOWN promotes the press to a HOLD — on
     * every bank, before anything else decides what the turn means. A tap on a
     * filled step CLEARS it (release inside ~200 ms), so a fast press-turn-
     * release must never read as a tap: the user meant "edit this step", not
     * "delete it". The editor's lock path has done this since P3 (it sets
     * stepHoldPromote from automationParamEdit); this is the same promotion
     * for the step editor and every other bank. The tick consumes the flag,
     * closes the tap window and reads the step's values — so the FIRST detent
     * is spent on the promotion and the next one edits (spec §2, the held
     * step, "promote-on-first-turn"). */
    if (S.heldStep >= 0 && S.heldStepBtn >= 0 && d1 >= 71 && d1 <= 78 &&
            S.stepBtnPressedTick[S.heldStepBtn] >= 0) {
        S.stepHoldPromote = true;
    }
    /* Drum step edit: K1 Leng, K2 Vel, K3 Nudg, K4 —, K5 Iter, K6 Prob, K7 Ratch, K8 —. */
    if (S.heldStep >= 0 && S.heldStepNotes.length > 0 && d1 >= 71 && d1 <= 78 &&
            S.trackPadMode[S.activeTrack] === PAD_MODE_DRUM && (S.activeBank === BANK_STEP || S.stepReveal)) {
        const knobIdx = d1 - 71;
        stepHoldCheckpoint(S.activeTrack);
        const dir     = (d2 >= 1 && d2 <= 63) ? 1 : -1;
        const t       = S.activeTrack;
        const lane    = S.activeDrumLane[t];
        S.knobTouched          = knobIdx;
        S.knobTurnedTick[knobIdx] = nowMs();
        S.screenDirty = true;
        if (knobIdx === 3 || knobIdx === 7) return;
        if (knobIdx === 0) {
            const _tpsD = S.drumLaneTPS[t] || 24;
            const _gmaxD = Math.min(65535, 256 * _tpsD);
            const _acc = ccKnobDelta(d2, knobIdx);
            if (_acc === 0) return;
            const _steps = S.stepEditGate / _tpsD;
            const _inc = _steps <= 16 ? Math.round(_tpsD / 4)
                       : _steps <= 64 ? _tpsD
                       :                 _tpsD * 8;
            let _nv = S.stepEditGate + _acc * _inc;
            if (_inc > 1) _nv = Math.round(_nv / _inc) * _inc;
            S.stepEditGate = Math.max(1, Math.min(_gmaxD, _nv));
            host_module_set_param('t' + t + '_l' + lane + '_step_' + S.heldStep + '_gate', String(S.stepEditGate));
        } else if (knobIdx === 1) {
            const _sv = ccKnobDelta(d2, knobIdx);   /* unified: cont accel */
            if (_sv === 0) return;
            S.stepEditVel = Math.max(1, Math.min(127, S.stepEditVel + _sv));   /* the engine floors at 1 */
            host_module_set_param('t' + t + '_l' + lane + '_step_' + S.heldStep + '_vel', String(S.stepEditVel));
        } else if (knobIdx === 2) {
            const _sn = ccKnobDelta(d2, knobIdx);   /* unified: cont accel */
            if (_sn !== 0) {
                const _tpsN1 = (S.drumLaneTPS[t] || 24) - 1;
                S.stepEditNudge = Math.max(-_tpsN1, Math.min(_tpsN1, S.stepEditNudge + _sn));
                host_module_set_param('t' + t + '_l' + lane + '_step_' + S.heldStep + '_nudge', String(S.stepEditNudge));
            }
        } else if (knobIdx === 4) {
            /* K5 Iter: one entry per detent (no accel — 36-entry list, ~1 turn end-to-end) */
            S.knobAccum[knobIdx] = (dir === S.knobLastDir[knobIdx]) ? S.knobAccum[knobIdx] + 1 : 1;
            S.knobLastDir[knobIdx] = dir;
            if ((S._iterKd = ccKnobDelta(d2, knobIdx)) !== 0) {   /* unified: cont accel */
                let idx = STEP_ITER_LIST.indexOf(S.stepEditIter);
                if (idx < 0) idx = 0;
                idx = Math.max(0, Math.min(STEP_ITER_LIST.length - 1, idx + S._iterKd));
                S.stepEditIter = STEP_ITER_LIST[idx];
                host_module_set_param('t' + t + '_l' + lane + '_step_' + S.heldStep + '_iter', String(S.stepEditIter));
            }
        } else if (knobIdx === 5) {
            /* K6 Prob: 0..100 with accel */
            const acc = ccKnobDelta(d2, knobIdx);
            if (acc !== 0) {
                {
                    /* raw 0 = unset sentinel = 100%: sweep as a real 1-100 knob,
                     * storing 100 back as the 0 sentinel (DSP semantics unchanged) */
                    const _eff = S.stepEditRand === 0 ? 100 : S.stepEditRand;
                    const _nv = Math.max(1, Math.min(100, _eff + acc));
                    S.stepEditRand = _nv === 100 ? 0 : _nv;
                }
                host_module_set_param('t' + t + '_l' + lane + '_step_' + S.heldStep + '_rand', String(S.stepEditRand));
            }
        } else if (knobIdx === 6) {
            /* K7 Ratch: 0..4, sens=8 (10 detents per step at low gain) */
            S.knobAccum[knobIdx] = (dir === S.knobLastDir[knobIdx]) ? S.knobAccum[knobIdx] + 1 : 1;
            S.knobLastDir[knobIdx] = dir;
            if (S.knobAccum[knobIdx] >= KNOB_PICK) {
                S.knobAccum[knobIdx] = 0;
                S.stepEditRatch = Math.max(0, Math.min(4, S.stepEditRatch + dir));
                host_module_set_param('t' + t + '_l' + lane + '_step_' + S.heldStep + '_ratch', String(S.stepEditRatch));
            }
        }
        return;
    }
    /* Melodic step edit: K1 Note, K2 Oct, K3 Leng, K4 Vel, K5 Nudg, K6 Iter, K7 Prob, K8 Ratch */
    if (S.heldStep >= 0 && S.heldStepNotes.length > 0 && d1 >= 71 && d1 <= 78 && (S.activeBank === BANK_STEP || S.stepReveal)) {
        const knobIdx = d1 - 71;
        stepHoldCheckpoint(S.activeTrack);
        const dir     = (d2 >= 1 && d2 <= 63) ? 1 : -1;
        const t       = S.activeTrack;
        const ac      = effectiveClip(t);
        const pfx     = 't' + t + '_c' + ac + '_step_' + S.heldStep;
        S.knobTouched          = knobIdx;
        S.knobTurnedTick[knobIdx] = nowMs();
        S.screenDirty   = true;
        if (knobIdx === 0) {
            /* K1 Note: shift each note ±1 scale degree (or ±1 semitone if scale-aware off), sens=10 */
            S.knobAccum[knobIdx] = (dir === S.knobLastDir[knobIdx]) ? S.knobAccum[knobIdx] + 1 : 1;
            S.knobLastDir[knobIdx] = dir;
            if (S.knobAccum[knobIdx] >= KNOB_PICK) {
                S.knobAccum[knobIdx] = 0;
                /* AUDIO: the step's slice, one at a time, within the chops the
                 * clip has (to the engine's 128 it could reach one that plays
                 * nothing: review) */
                const _chops = isSampledTrack(t) ? Math.max(1, Math.min(AU_EVEN_MAX, auInfo(t, auClipOf(t)).n | 0)) : 0;
                S.heldStepNotes = isSampledTrack(t)
                    ? S.heldStepNotes.slice(0, 1).map((n) => Math.max(AU_NOTE_BASE, Math.min(AU_NOTE_BASE + _chops - 1, n + dir)))
                    : S.heldStepNotes.map(function(n) {
                    return scaleNudgeNote(n, dir, S.padKey, S.padScale);
                });
                host_module_set_param(pfx + '_set_notes', S.heldStepNotes.join(' '));
            }
        } else if (knobIdx === 1 && isSampledTrack(t)) {
            /* a Slicer step's Pitch, ±24 st: a semitone a pick, as the
             * Sample editor's Pitch (knobStep reads the turn's whole count) */
            const _acc = knobStep(knobIdx, d2, KNOB_PICK);
            if (_acc === 0) return;
            const _v = Math.max(-24, Math.min(24, S.stepEditXsemi + _acc));
            if (_v !== S.stepEditXsemi) { S.stepEditXsemi = _v; host_module_set_param(pfx + '_xsemi', String(_v)); }
        } else if (knobIdx === 1) {
            /* K2 Oct: shift all notes ±12 semitones, sens=12 */
            S.knobAccum[knobIdx] = (dir === S.knobLastDir[knobIdx]) ? S.knobAccum[knobIdx] + 1 : 1;
            S.knobLastDir[knobIdx] = dir;
            if (S.knobAccum[knobIdx] >= KNOB_PICK) {
                S.knobAccum[knobIdx] = 0;
                S.heldStepNotes = S.heldStepNotes.map(function(n) {
                    return Math.max(0, Math.min(127, n + dir * 12));
                });
                host_module_set_param(pfx + '_set_notes', S.heldStepNotes.join(' '));
            }
        } else if (knobIdx === 2 && isSampledTrack(t)) {
            /* a Slicer step's part of its chop: Length %, or (touch + click)
             * Start % — 1 % a detent, faster as it turns */
            const _acc = ccKnobDelta(d2, knobIdx);
            if (_acc === 0) return;
            if (knobAltOn(2)) {
                const _v = Math.max(0, Math.min(99, S.stepEditXstart + _acc));
                if (_v !== S.stepEditXstart) { S.stepEditXstart = _v; host_module_set_param(pfx + '_xstart', String(_v)); }
            } else {
                const _v = Math.max(1, Math.min(100, S.stepEditXlen + _acc));
                if (_v !== S.stepEditXlen) { S.stepEditXlen = _v; host_module_set_param(pfx + '_xlen', String(_v)); }
            }
        } else if (knobIdx === 2) {
            /* K3 Dur: accelerated with breakpoints at 16/64 steps */
            { const _acD = effectiveClip(S.activeTrack);
              const _tpsD = S.clipTPS[S.activeTrack][_acD] || 24;
              const _gmaxD = Math.min(65535, 256 * _tpsD);
              const _acc = ccKnobDelta(d2, knobIdx);
              if (_acc === 0) return;
              const _steps = S.stepEditGate / _tpsD;
              const _inc = _steps <= 16 ? Math.round(_tpsD / 4)
                         : _steps <= 64 ? _tpsD
                         :                 _tpsD * 8;
              let _nv = S.stepEditGate + _acc * _inc;
              if (_inc > 1) _nv = Math.round(_nv / _inc) * _inc;
              S.stepEditGate = Math.max(1, Math.min(_gmaxD, _nv)); }
            host_module_set_param(pfx + '_gate', String(S.stepEditGate));
        } else if (knobIdx === 3 && isSampledTrack(t)) {
            /* a Slicer step's Dir: Slice · Fwd · Rev, turned deliberately */
            const _st = knobStep(knobIdx, d2, KNOB_DELIB);
            if (!_st) return;
            const _v = Math.max(0, Math.min(2, (S.stepEditXrev | 0) + (_st > 0 ? 1 : -1)));
            if (_v !== S.stepEditXrev) { S.stepEditXrev = _v; host_module_set_param(pfx + '_xrev', String(_v)); }
        } else if (knobIdx === 3) {
            /* K4 Vel: velocity 0-127, cont accel */
            const _sv = ccKnobDelta(d2, knobIdx);
            if (_sv === 0) return;
            S.stepEditVel = Math.max(1, Math.min(127, S.stepEditVel + _sv));   /* the engine floors at 1 */
            host_module_set_param(pfx + '_vel', String(S.stepEditVel));
        } else if (knobIdx === 4) {
            /* K5 Nudge: tick offset ±(TPS-1), cont accel */
            const _sn = ccKnobDelta(d2, knobIdx);
            if (_sn !== 0) {
                const _acN = effectiveClip(S.activeTrack);
                const _tpsN1 = (S.clipTPS[S.activeTrack][_acN] || 24) - 1;
                S.stepEditNudge = Math.max(-_tpsN1, Math.min(_tpsN1, S.stepEditNudge + _sn));
                host_module_set_param(pfx + '_nudge', String(S.stepEditNudge));
            }
        } else if (knobIdx === 5) {
            /* K6 Iter: discrete step, sens=3 (no accel) */
            S.knobAccum[knobIdx] = (dir === S.knobLastDir[knobIdx]) ? S.knobAccum[knobIdx] + 1 : 1;
            S.knobLastDir[knobIdx] = dir;
            if ((S._iterKd = ccKnobDelta(d2, knobIdx)) !== 0) {   /* unified: cont accel */
                let idx = STEP_ITER_LIST.indexOf(S.stepEditIter);
                if (idx < 0) idx = 0;
                idx = Math.max(0, Math.min(STEP_ITER_LIST.length - 1, idx + S._iterKd));
                S.stepEditIter = STEP_ITER_LIST[idx];
                host_module_set_param(pfx + '_iter', String(S.stepEditIter));
            }
        } else if (knobIdx === 6) {
            /* K7 Rand: 0..100 with accel */
            const acc = ccKnobDelta(d2, knobIdx);
            if (acc !== 0) {
                {
                    /* raw 0 = unset sentinel = 100%: sweep as a real 1-100 knob,
                     * storing 100 back as the 0 sentinel (DSP semantics unchanged) */
                    const _eff = S.stepEditRand === 0 ? 100 : S.stepEditRand;
                    const _nv = Math.max(1, Math.min(100, _eff + acc));
                    S.stepEditRand = _nv === 100 ? 0 : _nv;
                }
                host_module_set_param(pfx + '_rand', String(S.stepEditRand));
            }
        } else if (knobIdx === 7) {
            /* K8 Ratch: 0..4, sens=8 */
            S.knobAccum[knobIdx] = (dir === S.knobLastDir[knobIdx]) ? S.knobAccum[knobIdx] + 1 : 1;
            S.knobLastDir[knobIdx] = dir;
            if (S.knobAccum[knobIdx] >= KNOB_PICK) {
                S.knobAccum[knobIdx] = 0;
                S.stepEditRatch = Math.max(0, Math.min(4, S.stepEditRatch + dir));
                host_module_set_param(pfx + '_ratch', String(S.stepEditRatch));
            }
        }
        return;
    }

}

/* Adjust one track's slot level. The engine writes happen in tick(): they are
 * synchronous SHM round-trips, which don't belong in a MIDI handler. Here we
 * only move a number and raise a flag. (The slot itself is a direct
 * slot derived from the track index now — no resolution step.) */
/* Raw detents, NOT ccKnobDelta. That helper halves the count (BASE=2) and
 * carries per-knob acceleration state shared with the bank-param path, which
 * made this both slow and inconsistent on device.
 *
 * Step and decode are now IDENTICAL to sound mode's master-knob level
 * (SLOT_LEVEL_STEP) — same law, same feel, one constant. 1/16 was 4x too fast
 * and, against decodeDelta's batched counts, jerky with it. */


function _sessInvalidateAllLevels() {
    S.sessVolLevel.fill(-1);
    S.sessVolSlots.fill(-1);
    S.sessVolBus.fill(-1);
}

function _sessionKnobParam(knobIdx, d2) {
    if (knobIdx >= NUM_TRACKS) return;
    if (S.sessMacros) return;          /* the knobs are the global macros (sound mode's) */
    const mode = SESS_KNOB_MODES[S.sessKnobMode];
    if (S.sessVolBus[knobIdx] <= 0) {
        /* A MIDI track: Volume = CC 7, Pan = CC 10 (spec §2b); the sends are a
         * NO-OP for it, and a MIDI-to-track follower reaches no port. */
        if (S.trackRoute[knobIdx] === 2) {
            if ((S.trackMidiTo[knobIdx] | 0) > 0) return;
            if (mode.key !== 'volume' && mode.key !== 'pan') return;
        } else {
            if (S.trackRoute[knobIdx] !== 0) return;
            if (S.sessVolSlots[knobIdx] === 0) return;
        }
    }
    const lvl = S.sessVolLevel[knobIdx];
    if (lvl < 0) return;
    const d = (d2 >= 1 && d2 <= 63) ? d2 : (d2 >= 65) ? d2 - 128 : 0;
    if (!d) return;
    /* The SAME law as the bank knobs, in each mode's OWN UNITS.
     *
     * ⚠ This used to be a third law — `knobAccumSteps(.., KNOB_SENS)`, a flat
     * two-counts-per-position drain with no speed curve — costing 510 counts a
     * sweep against the bank knobs' tuned 100. It came from copying canvaskit's
     * CONTINUOUS-CELL default rather than what a real param declares, which is
     * the same mistake that made the bank knobs slow before `6ff275a0`.
     * [[mimic-means-read-the-inputs]]
     *
     * ⭑ The unit is the mode's own `units` — the increment its formatter PRINTS
     * (pan a percentage point, a send one percent, volume 0.01). That is what
     * makes ease-off fine tuning mean something: the curve pins a cold detent to
     * exactly ONE unit and caps the fine bands at one unit per count, so a slow
     * turn moves the READOUT by exactly 1. With the old 1/255-of-range unit the
     * same law slid between displayed values instead of landing on them — same
     * rate as a bank knob (measured: 121 counts a sweep against Vel's ~120) with
     * no grain, which is what read as "faster" under the finger.
     *
     * ⭑ Per-knob accumulator state lives in the shared S.knobAccel* arrays, keyed
     * by the same knob index — eight strips still cannot steal each other's
     * partial turns, and a strip cannot be turned as a bank knob at the same
     * time, so there is nothing for the two contexts to fight over. */
    /* ⭐ PAN AND THE SENDS STEP ON THE PAGE LAW (Josh, 2026-09-13: the mixer
     * elements besides volume feel like the module editor's knobs): 0.5 % of
     * the range a detent, the batch magnitude honoured, no speed curve, Shift a
     * tenth. Volume alone keeps ccKnobDelta's curve and its fader throw — "it's
     * great already". Every detent moves here, so the partial-detent branch
     * below is volume's alone. */
    const steps = mode.fader ? ccKnobDelta(d2, knobIdx, mode.units / (mode.sweep || SWEEP_UNITS))
                             : d * (S.shiftHeld ? PAGE_KNOB.fine : 1);
    const acc = { steps };
    if (!acc.steps) {
        /* Partial detent: nothing moves, but the finger is clearly ON this
         * strip, so show its value. Otherwise the first touch of a slow turn
         * reads as a dead knob. */
        S.sessVolLastKnob = knobIdx;
        S.sessVolLastTurn = nowMs();
        armBankDisplay();
        forceRedraw();
        return;
    }
    let v;
    if (mode.strip) {
        /* THE CHANNEL STRIP: its own grid (0.5 dB a detent, Shift a fifth; the
         * gains stop at 0 dB on the way across), in its real units — the cache
         * holds an EQ gain offset (sessLevelStore). */
        v = sessLevelStore(mode, stripStep(mode, sessLevelReal(mode, lvl), d, S.shiftHeld));
        if (mode.eq) { S.sessStripTurnAt = nowMs(); S.sessStripTrack = knobIdx; }
    } else if (mode.fader) {
        /* ⭑ A FADER MOVES IN TRAVEL, NOT IN GAIN. The stored value is gain —
         * that is what the engine and every automation lane speak — so the turn
         * is gain -> travel -> add the detents -> gain. `units` spans the whole
         * throw, so one unit is 1/units of travel, which leaves ccKnobDelta's
         * acceleration and the tuned `sweep` count doing exactly what they did.
         * See THE FADER LAW in ui_engine.mjs for why the old linear-in-gain
         * mapping put unity halfway up the throw. */
        v = faderStep(lvl, acc.steps, mode.units);
        if (v > mode.max) v = mode.max;
    } else {
        v = lvl + acc.steps * pageFloatStep(0, mode.max);
        if (v < 0) v = 0;
        if (v > mode.max) v = mode.max;
    }
    if (mode.snap !== undefined && !mode.strip) {
        /* Snap only on the way IN: from outside the zone to inside it. It used
         * to snap any move that ended inside the zone, so a slow turn LEAVING
         * centre (0.5 % a detent, the zone 2 %) went 1L, C, 1L, C — pan could
         * not be moved off centre one detent at a time. */
        const prev = lvl, next = v;
        const inZone = (x) => x >= mode.snap - mode.snapZone && x <= mode.snap + mode.snapZone;
        if (!inZone(prev) && inZone(next)) v = mode.snap;
    }
    if (v === lvl) return;
    S.sessVolLevel[knobIdx] = v;
    S.sessVolPending[knobIdx] = true;
    /* The strip is an automation gesture too (Josh, 2026-09-04): the owner
     * hears the level in the parameter's own units — a chain slot's or a Move
     * bus's level as written, a MIDI track's as its CC value. */
    {
        const _clip = effectiveClip(knobIdx);
        for (const tg of sessStripTargets(S, knobIdx, mode.key)) {
            if (tg.slot === 'midi') {
                const _mx = mode.max || 1;
                automationParamEdit(knobIdx, _clip, 'midi', tg.fullKey,
                                    String(Math.round((v / _mx) * 127)), String(Math.round((lvl / _mx) * 127)));
            } else {
                automationParamEdit(knobIdx, _clip, tg.slot, tg.fullKey,
                    mode.fader ? faderWire(v) : sessLevelReal(mode, v).toFixed(3),
                    mode.fader ? faderWire(lvl) : sessLevelReal(mode, lvl).toFixed(3));
            }
        }
    }
    S.sessVolSaveOwed = true;
    S.sessVolLastTurn = nowMs();
    S.sessVolLastKnob = knobIdx;       /* this strip's number swaps to its value */
    /* The MIXER PAGE is the read-out now — all 8 tracks in this mode, with the
     * turned knob's cell highlighted and its value in the header. A gauge popup
     * would cover seven of the eight values the page exists to show, and it is
     * the one track you already know about.
     *
     * Stamping bankSelectTick keeps the page up for the usual window after the
     * finger lifts, so a turn made without touching first still shows its
     * result — the same timeout the clip param banks use. */
    armBankDisplay();
    forceRedraw();
}

function _onCC_knobs(d1, d2) {
    /* Knob CCs 71-78: apply delta to active bank parameter.
     * Relative encoder: d2 1-63 = CW (+1), d2 64-127 = CCW (-1).
     * pm.sens > 1 = accumulate that many ticks before firing one unit change.
     * pm.lock = true: fire once then block until touch release (S.knobLocked). */
    if (d1 >= 71 && d1 <= 78) {
        /* Exclusive overlays — knob turns have no visible effect and should be swallowed. */
        /* A HELD STEP: a knob that is an automation target LOCKS at that step
         * (Josh, 2026-09-03 — the bank knob and the macro pointing at it are
         * one parameter); any other bank knob still declines the hold, as
         * the held-step law says (nothing per-step to write). */
        if (S.heldStep >= 0) {
            /* ⚠ Not while the STEP page owns the knobs — the reveal or the STEP
             * bank itself. _onCC_stepedit has already applied the turn to the
             * held step; the bank underneath is hidden, and a lock written on it
             * here changed a parameter the user could not see (found on the
             * device 2026-09-22: drum Ratch on the reveal also locked ALL LANES
             * Dir at that step, and the lock then overrode every manual Dir). */
            /* A turn uses the hold: the jog hint would sit over the cell being set. */
            if (S.actionPopupStepHint) { S.actionPopupStepHint = false; S.actionPopupEndTick = -1; S.screenDirty = true; }
            if (S.stepReveal || S.activeBank === BANK_STEP) return;
            if (!S.sessionView) {
                const _d = decodeDelta(d2);
                if (_d) bankKnobLockTurn(S.activeTrack, S.activeBank, d1 - 71, knobAltOn(d1 - 71), _d);
            }
            return;
        }
        if (S.globalMenuOpen || S.tapTempoOpen || S.confirmBake || sampleFlowUp() || S.confirmClearSession || S.confirmPurge || S.confirmConvertToDrum || S.confirmModuleChange || S.confirmConvertToConduct || S.menuInfoLines.length > 0 || S.confirmExport || S.exportDoneDialog || S.recordBlockedDialog || S.confirmStateWipe || S.confirmExit || S.confirmTypeChange || S.bpmMoveInfo) return;
        const knobIdx = d1 - 71;
        S.knobTouched          = knobIdx;
        S.knobTurnedTick[knobIdx] = nowMs();
        S.screenDirty = true;

        /* SESSION VIEW: knob N is track N's Schwung slot level.
         *
         * This also closes a real hole. S.activeBank stays live across the view
         * switch, so before this every knob turn in the session grid was
         * editing the ACTIVE track's bank params — invisibly, since the grid
         * doesn't draw them. Returning here means the session grid no longer
         * reaches the bank editor at all. */
        if (S.sessionView) { _sessionKnobParam(knobIdx, d2); return; }


        /* The PADMODE bank is contextual (Josh, 2026-09-23, of the CHORD bank it grew from: "we should do all
         * chord edits through the chord bank"): holding a chord slot turns its
         * knobs into that slot's settings; otherwise they are the bank's own.
         * On every OTHER bank a held chord leaves the knobs alone, so sound
         * and sequencer params stay playable while chords are held. One step
         * per detent. */
        /* PAD MODE on an Audio track: K1 Layout, 4 Rows / 16 Pads. */
        if (S.activeBank === BANK_CHORD && isSampledTrack(S.activeTrack)) {
            if (knobIdx === 0) {
                const _st = knobStep(knobIdx, d2, KNOB_DELIB);
                if (_st && auSetLayout(S.activeTrack, _st > 0 ? 1 : 0)) { computePadNoteMap(); S.screenDirty = true; }
            }
            return;
        }
        if (S.activeBank === BANK_CHORD && chordEditSlot() >= 0) {
            S.chordCardSlot = chordEditSlot();
            const _st = knobStep(knobIdx, d2, KNOB_PICK);
            if (_st && chordSlotKnob(S.activeTrack, S.chordCardSlot, knobIdx, _st)) _chordEdited();
            return;
        }
        /* A held Custom chord pad: its assign card (build the chord by name). */
        if (S.activeBank === BANK_CHORD && customCardSlot() >= 0) {
            const _ck = customCardSlot();
            const _st = knobStep(knobIdx, d2, KNOB_PICK);
            if (_st && customCardKnob(S.activeTrack, _ck, knobIdx, _st)) {
                const _rv = revoiceIfSounding(S.activeTrack, _ck);
                if (_rv) chordApplyRevoice(_rv, { record: false });
                computePadNoteMap();
                forceRedraw();
            }
            return;
        }
        if (S.activeBank === BANK_CHORD) {
            /* PADMODE's own page: K1 Mode, then the mode's settings. Mode and
             * the toggles take the deliberate divisor. */
            const _st = knobStep(knobIdx, d2, padModeKnobDeliberate(S.activeTrack, knobIdx) ? KNOB_DELIB : KNOB_PICK);
            const _oct = S.trackOctave[S.activeTrack];
            if (_st && padModeBankKnob(S.activeTrack, knobIdx, _st)) {
                /* Custom's Scale Oct is the track octave: let go of what the
                 * pads were holding first, as the Octave buttons do. */
                if (S.trackOctave[S.activeTrack] !== _oct) {
                    for (const p of S.liveActiveNotes) queueLiveNoteOff(S.activeTrack, p);
                    S.liveActiveNotes.clear();
                }
                _chordEdited();
            }
            return;
        }

        const bank    = S.activeBank;
        /* AUDIO's and a SLICER's banks: an Audio clip's CLIP bank is Strch and
         * Shift (the sound is SAMPLE's); a Slicer's is a MIDI clip's, but
         * Legato (K4) and Import (K8: >Seq there). NOTE FX takes no pitch
         * knobs (its drum form). */
        if (isSampledTrack(S.activeTrack)) {
            const _t = S.activeTrack;
            if (bank === BANK_INPUT) {
                /* INPUT: the choices deliberate (a detent each), Gain a dB a pick */
                if (S.trackPadMode[_t] !== PAD_MODE_AUDIO) return;
                const _st = knobStep(knobIdx, d2, knobIdx === 2 ? KNOB_PICK : KNOB_DELIB);
                if (_st && inputBankKnob(_t, knobIdx, _st)) S.screenDirty = true;
                return;
            }
            if (bank === BANK_REMIX) {
                /* K1 Remix and K6's Vel deliberate (toggles); K2 Type, K3 Preset
                 * K6's Rate and K8 Pitch picks (Pitch as the Sample editor's:
                 * a semitone a pick); the % dials (K4-K7) continuous,
                 * range-scaled like every bank knob */
                const _delib = knobIdx === 0 || (knobIdx === 5 && S.rmxK6 === 2);
                const _pick = knobIdx === 1 || knobIdx === 2 || knobIdx === 7 || (knobIdx === 5 && S.rmxK6 === 1);
                const _st = (_delib || _pick) ? knobStep(knobIdx, d2, _delib ? KNOB_DELIB : KNOB_PICK)
                                              : ccKnobDelta(d2, knobIdx, bankStep({ min: 0, max: 100 }));
                if (_st && rmxBankKnob(_t, knobIdx, _st)) S.screenDirty = true;
                return;
            }
            if (bank === 0 && !audioSliceMode(_t)) {
                /* an Audio clip's CLIP bank: K1 Mode, K2 Strch and K7 Dir,
                 * deliberate (a detent each); the rest is SAMPLE's (2026-11-14) */
                if (knobIdx > 1 && knobIdx !== 6) return;
                const _st = knobStep(knobIdx, d2, KNOB_DELIB);
                if (_st && auClipBankKnob(_t, knobIdx, _st)) S.screenDirty = true;
                return;
            }
            if (bank === 0 && (knobIdx === 3 || knobIdx === 7)) return;   /* a Slicer's: no Legato; K8 >Seq (a trigger) */
            if (bank === 1 && (knobIdx === 0 || knobIdx === 1 || knobIdx === 7)) return;
            /* LIVE ARP's Oct is Step on Audio: a chop per repeat, ±15 (Josh,
             * 2026-10-28: "change octave to "step""). */
            if (bank === 5 && knobIdx === 2) {
                const _st = knobStep(knobIdx, d2, KNOB_PICK);
                if (_st) {
                    const _v = Math.max(-15, Math.min(15, (S.bankParams[_t][5][2] | 0) + _st));
                    if (_v !== (S.bankParams[_t][5][2] | 0)) { S.bankParams[_t][5][2] = _v; applyBankParam(_t, 5, 2, _v); S.screenDirty = true; }
                }
                return;
            }
        }
        /* Arp Steps interval-mode overlay: K1-K8 set per-step scale-degree
         * offset (±24) for SEQ ARP (bank 4, per-clip) or TARP (bank 5, per-track).
         * Sens=2: ~ half-turn covers the full range. */
        if (S.stepIntervalMode && (bank === 4 || bank === 5)) {
            const t   = S.activeTrack;
            const dir = (d2 >= 1 && d2 <= 63) ? 1 : -1;
            if (dir !== S.knobLastDir[knobIdx]) { S.knobAccum[knobIdx] = 0; S.knobLastDir[knobIdx] = dir; }
            const _kd = ccKnobDelta(d2, knobIdx);   /* unified: cont accel */
            if (_kd !== 0) {
                if (S.arpVelPage) {
                    /* page 3: fine ABSOLUTE step velocity, floor 5 so fine
                     * values never collide with legacy 0-4 levels in saved
                     * state (pads handle step-off). Turning a dead (0) step
                     * brings it in at the floor. */
                    if (bank === 4) {
                        const ac = effectiveClip(t);
                        const cur = S.seqArpStepVel[t][ac][knobIdx] | 0;
                        /* 5..127 absolute; past the top = Thru (255) */
                        const nxt = cur === 0 ? (dir > 0 ? 5 : 0)
                                  : cur === 255 ? (dir > 0 ? 255 : 127)
                                  : (cur === 127 && dir > 0) ? 255
                                  : Math.max(5, Math.min(127, cur + _kd));
                        if (nxt !== cur) {
                            S.seqArpStepVel[t][ac][knobIdx] = nxt;
                            host_module_set_param('t' + t + '_seq_arp_step_vel', knobIdx + ' ' + nxt);
                        }
                    } else {
                        const cur = S.tarpStepVel[t][knobIdx] | 0;
                        const nxt = cur === 0 ? (dir > 0 ? 5 : 0)
                                  : cur === 255 ? (dir > 0 ? 255 : 127)
                                  : (cur === 127 && dir > 0) ? 255
                                  : Math.max(5, Math.min(127, cur + _kd));
                        if (nxt !== cur) {
                            S.tarpStepVel[t][knobIdx] = nxt;
                            host_module_set_param('t' + t + '_tarp_step_vel', knobIdx + ' ' + nxt);
                        }
                    }
                } else if (bank === 4) {
                    const ac = effectiveClip(t);
                    const cur = S.seqArpStepInt[t][ac][knobIdx] | 0;
                    const nxt = Math.max(-24, Math.min(24, cur + _kd));
                    if (nxt !== cur) {
                        S.seqArpStepInt[t][ac][knobIdx] = nxt;
                        /* Writes to active-clip pfx_params via pfx_set; matches the
                         * tN_seq_arp_step_vel routing. */
                        host_module_set_param('t' + t + '_seq_arp_step_int', knobIdx + ' ' + nxt);
                    }
                } else {
                    const cur = S.tarpStepInt[t][knobIdx] | 0;
                    const nxt = Math.max(-24, Math.min(24, cur + _kd));
                    if (nxt !== cur) {
                        S.tarpStepInt[t][knobIdx] = nxt;
                        host_module_set_param('t' + t + '_tarp_step_int', knobIdx + ' ' + nxt);
                    }
                }
            }
            return;
        }
        /* Conductor Responder/Octave/When banks: knob k edits track k's per-clip
         * value. Gated strictly on the active track being a Conductor AND one of
         * the three banks, so normal bank editing is untouched. The Move emits
         * MULTIPLE CC msgs per physical detent, so we route through the SAME
         * accumulation siblings use → ONE detent = ONE action:
         *   - Octave: knobAccum threshold (sens=16, matches drum LaneOct/LaneNote
         *     at ~9424) → one ±1 step per detent.
         *   - Responder/When: knobLocked one-action-per-gesture (matches K2 Stch
         *     ~9150 / K4 Lgto ~9196) → one toggle flip per physical turn,
         *     regardless of msg count; lock clears on knob touch-release. */
        if (S.trackPadMode[S.activeTrack] === PAD_MODE_CONDUCT &&
                (bank === BANK_RESPONDER || bank === BANK_OCTAVE || bank === BANK_WHEN)) {
            const dir = (d2 >= 1 && d2 <= 63) ? 1 : -1;
            if (dir !== S.knobLastDir[knobIdx]) { S.knobAccum[knobIdx] = 0; S.knobLastDir[knobIdx] = dir; }
            if (bank === BANK_OCTAVE) {
                /* sens=16 — matches drum NOTE FX LaneOct/LaneNote ±1 stepping */
                if (knobStep(knobIdx, d2, KNOB_PICK) !== 0) {
                    applyConductGridKnob(BANK_OCTAVE, knobIdx, dir);
                }
            } else {
                /* Responder / When: single-fire toggle, locked per gesture */
                if (S.knobLocked[knobIdx]) return;
                if (knobStep(knobIdx, d2, KNOB_DELIB) !== 0) {
                    S.knobLocked[knobIdx] = true;
                    applyConductGridKnob(bank, knobIdx, dir);
                }
            }
            return;
        }
        if (S.trackPadMode[S.activeTrack] === PAD_MODE_DRUM && bank === 0) {
            const t    = S.activeTrack;
            const ac   = effectiveClip(t);
            const lane = S.activeDrumLane[t];
            const dir  = (d2 >= 1 && d2 <= 63) ? 1 : -1;
            if (dir !== S.knobLastDir[knobIdx]) { S.knobAccum[knobIdx] = 0; S.knobLastDir[knobIdx] = dir; }

            if (knobIdx === 0) {
                /* K1 = Res (normal=proportional rescale; alt=zoom, sens=8) */
                if (knobStep(knobIdx, d2, KNOB_PICK) !== 0) {
                    const curIdx = Math.max(0, TPS_VALUES.indexOf(S.drumLaneTPS[t]));
                    const nv = Math.max(0, Math.min(5, curIdx + dir));
                    if (nv !== curIdx) {
                        if (knobAltOn(knobIdx) && (S.drumLaneLoopStart[t] | 0) > 0) {
                            refuseLoopNotAtOne();   /* Zoom: CROP FIRST, like every transform */
                        } else if (knobAltOn(knobIdx)) {
                            const newTps = TPS_VALUES[nv];
                            /* The loop window keeps its time (the engine's rule). */
                            const lsTicks = (S.drumLaneLoopStart[t] | 0) * S.drumLaneTPS[t];
                            const newLs = Math.floor(lsTicks / newTps);
                            const newLen = Math.ceil((lsTicks + S.drumLaneLength[t] * S.drumLaneTPS[t]) / newTps) - newLs;
                            if (newLen < 1 || newLs + newLen > 256) {
                                showActionPopup('NOTES OUT', 'OF RANGE');
                                forceRedraw();
                            } else if (S.heldStep >= 0) {
                                /* blocked during step edit */
                            } else {
                                S.drumLaneTPS[t]    = newTps;
                                S.drumLaneLength[t] = newLen;
                                S.drumLaneLoopStart[t] = newLs;
                                S.bankParams[t][0][knobIdx] = nv;
                                const maxPage = Math.max(0, Math.ceil(newLen / 16) - 1);
                                if (S.drumStepPage[t] > maxPage) S.drumStepPage[t] = maxPage;
                                host_module_set_param('t' + t + '_l' + lane + '_clip_resolution_zoom', String(nv));
                                S.pendingDrumLaneResync = 2; S.pendingDrumLaneResyncTrack = t; S.pendingDrumLaneResyncLane = lane;
                                forceRedraw();
                            }
                        } else {
                            S.drumLaneTPS[t] = TPS_VALUES[nv];
                            S.bankParams[t][0][knobIdx] = nv;
                            host_module_set_param('t' + t + '_l' + lane + '_clip_resolution', String(nv));
                            S.pendingDrumResync = 2; S.pendingDrumResyncTrack = t;
                        }
                    }
                    S.screenDirty = true;
                }
                return;
            }
            if (knobIdx === 1) {
                /* K2 = Stch (beat stretch, lock, sens=16) */
                if (S.knobLocked[knobIdx]) return;
                const len = S.drumLaneLength[t];
                /* x2 doubles the lane's loop window from its start: the DSP
                 * refuses when that passes step 256 (loop start included). */
                const canFire = dir === 1 ? ((S.drumLaneLoopStart[t] | 0) + len * 2 <= 256) : (len >= 2);
                if (!canFire) return;
                if (knobStep(knobIdx, d2, KNOB_DELIB) !== 0) {
                    /* Every clip transform needs the loop at step 1. */
                    if ((S.drumLaneLoopStart[t] | 0) > 0) {
                        S.knobLocked[knobIdx] = true;
                        refuseLoopNotAtOne();
                        return;
                    }
                    host_module_set_param('t' + t + '_l' + lane + '_beat_stretch', String(dir));
                    S.knobLocked[knobIdx] = true;
                    const _sb = host_module_get_param('t' + t + '_beat_stretch_blocked');
                    const blocked = _sb === '1';
                    if (_sb === '2') {
                        refuseNotesPastEnd();          /* nothing moved */
                    } else if (dir === -1 && blocked) {
                        S.stretchBlockedEndTick = nowMs() + STRETCH_BLOCKED_MS;
                    } else {
                        S.drumLaneLength[t] = dir === 1 ? len * 2 : Math.floor(len / 2);
                        const maxPage = Math.max(0, Math.ceil(S.drumLaneLength[t] / 16) - 1);
                        if (S.drumStepPage[t] > maxPage) S.drumStepPage[t] = maxPage;
                        S.bankParams[t][0][1] = dir;
                        S.pendingDrumResync = 2; S.pendingDrumResyncTrack = t;
                    }
                    S.screenDirty = true;
                }
                return;
            }
            if (knobIdx === 2) {
                /* K3 = Shft (clock shift, sens=8). Alt = Nudge (sens=4, faster). */
                if (knobStep(knobIdx, d2, (knobAltOn(knobIdx) ? 4 : 8)) !== 0) {
                    if ((S.drumLaneLoopStart[t] | 0) > 0) { refuseLoopNotAtOne(); return; }
                    if (knobAltOn(knobIdx)) {
                        S.bankParams[t][0][knobIdx] += dir;
                        host_module_set_param('t' + t + '_l' + lane + '_nudge', String(dir));
                    } else {
                        S.clockShiftTouchDelta += dir;
                        S.bankParams[t][0][knobIdx] = S.clockShiftTouchDelta;
                        host_module_set_param('t' + t + '_l' + lane + '_clock_shift', String(dir));
                    }
                    S.pendingDrumLaneResync = 2; S.pendingDrumLaneResyncTrack = t; S.pendingDrumLaneResyncLane = lane;
                    S.screenDirty = true;
                }
                return;
            }
            if (knobIdx === LGTO_KNOB) return;   /* Lgto: a trigger — touch + click, a turn does nothing */
            if (knobIdx === CROP_KNOB) return;   /* Crop: a trigger too */
            if (applyTableKnob(DRUM_LANE_SITES[knobIdx], knobIdx, d2, t, lane)) return;
            if (knobIdx === 6) {
                /* K7 = Dir (per-lane playback direction, sens=16).
                 * AltMode flips this to Step / Audio playback style (sens=4). */
                const _k7Sens = KNOB_PICK;
                if (knobStep(knobIdx, d2, _k7Sens) !== 0) {
                    if (knobAltOn(knobIdx)) {
                        const _cur = S.drumLanePlaybackAudioReverse[t][lane] | 0;
                        const _nv  = Math.max(0, Math.min(1, _cur + dir));
                        if (_nv !== _cur) {
                            S.drumLanePlaybackAudioReverse[t][lane] = _nv;
                            host_module_set_param('t' + t + '_l' + lane + '_playback_audio_reverse', String(_nv));
                        }
                    } else {
                        const _cur = S.drumLanePlaybackDir[t][lane] | 0;
                        const _nv  = Math.max(0, Math.min(3, _cur + dir));
                        if (_nv !== _cur) {
                            S.drumLanePlaybackDir[t][lane] = _nv;
                            S.bankParams[t][0][6] = _nv;
                            host_module_set_param('t' + t + '_l' + lane + '_playback_dir', String(_nv));
                        }
                    }
                    S.screenDirty = true;
                }
                return;
            }
            if (knobIdx === 7) {
                /* K8 = Import MIDI: a trigger — touch + click opens it; a turn does nothing. */
                return;
            }
        }
        /* ALL LANES bank (drum, bank 7): K1=Res K2=Stch K3=Shft K4=Qnt K5=Crop K6=InQ K7=Dir K8=SyncRpt */
        if (S.trackPadMode[S.activeTrack] === PAD_MODE_DRUM && bank === 7) {
            const t   = S.activeTrack;
            /* ⚠⚠ DECLARED HERE, NOT BORROWED. The table call below passes
             * `lane`, and from 2026-08-26 (the knob-sites refactor) until
             * 2026-09-11 nothing in this block declared it — the bank-0 block
             * above has its own. esbuild takes an undeclared name for a host
             * global, so it built clean; at runtime every ALL LANES knob threw
             * a ReferenceError on its first line, the MIDI handler swallowed it
             * into seq8-jserr.log, and Res, Stch, Shft, Qnt, InQ, Dir and
             * SyncRpt all did nothing (Josh, on the device). */
            const lane = S.activeDrumLane[t];
            const dir = (d2 >= 1 && d2 <= 63) ? 1 : -1;
            if (dir !== S.knobLastDir[knobIdx]) { S.knobAccum[knobIdx] = 0; S.knobLastDir[knobIdx] = dir; }
            /* Res · Qnt · InQ · SyncRpt — table-driven; see DRUM_CONFIG_SITES. */
            if (applyTableKnob(DRUM_CONFIG_SITES[knobIdx], knobIdx, d2, t, lane)) return;
            if (knobIdx === 1) {
                /* K2 = Stch: beat stretch all lanes, lock, sens=16 */
                if (S.knobLocked[knobIdx]) return;
                if (knobStep(knobIdx, d2, KNOB_DELIB) !== 0) {
                    /* Needs every lane's loop at step 1 (the DSP refuses too). */
                    if (lanesOffGrid(t) > 0) {
                        S.knobLocked[knobIdx] = true;
                        refuseLoopNotAtOne();
                        return;
                    }
                    host_module_set_param('t' + t + '_all_lanes_beat_stretch', String(dir));
                    S.knobLocked[knobIdx] = true;
                    S.bankParams[t][7][1] += dir;
                    S.pendingAllLanesStretchCheck = t;
                    S.pendingDrumResync = 2; S.pendingDrumResyncTrack = t;
                    S.screenDirty = true;
                }
                return;
            }
            if (knobIdx === 2) {
                /* K3 = Shft: clock shift all lanes, sens=8. Alt = Nudge (sens=1). */
                if (knobStep(knobIdx, d2, (knobAltOn(knobIdx) ? 1 : KNOB_PICK)) !== 0) {
                    if (lanesOffGrid(t) > 0) { refuseLoopNotAtOne(); return; }
                    if (knobAltOn(knobIdx)) {
                        S.bankParams[t][7][2] += dir;
                        host_module_set_param('t' + t + '_all_lanes_nudge', String(dir));
                    } else {
                        S.clockShiftTouchDelta += dir;
                        S.bankParams[t][7][2] = S.clockShiftTouchDelta;
                        host_module_set_param('t' + t + '_all_lanes_clock_shift', String(dir));
                    }
                    S.pendingDrumResync = 2; S.pendingDrumResyncTrack = t;
                    S.screenDirty = true;
                }
                return;
            }
            /* K5 = Crop: a trigger (touch + click) — a turn does nothing. VelIn,
             * which sat here, is on TRACK CONFIG and Shift + Step 10. */
            if (knobIdx === ALL_LANES_CROP_KNOB) return;
            if (knobIdx === 6) {
                /* K7 = Dir: set playback direction on all 32 lanes, sens=16.
                 * Alt = RvSt (audio reverse on all lanes), sens=4. */
                const _k7Sens = KNOB_PICK;
                if (knobStep(knobIdx, d2, _k7Sens) !== 0) {
                    if (knobAltOn(knobIdx)) {
                        const curRv = S.bankParams[t][7][6] < 0 ? -1 : S.bankParams[t][7][6];
                        const nvRv = Math.max(0, Math.min(1, curRv + dir));
                        if (nvRv !== curRv) {
                            S.bankParams[t][7][6] = nvRv;
                            host_module_set_param('t' + t + '_all_lanes_playback_audio_reverse', String(nvRv));
                        }
                    } else {
                        const curDir = S.bankParams[t][7][6] < 0 ? -1 : S.bankParams[t][7][6];
                        const nvDir = Math.max(0, Math.min(3, curDir + dir));
                        if (nvDir !== curDir) {
                            S.bankParams[t][7][6] = nvDir;
                            host_module_set_param('t' + t + '_all_lanes_playback_dir', String(nvDir));
                            seqAutoEdit(t, 7, 6, false, nvDir, curDir < 0 ? 0 : curDir);
                        }
                    }
                    S.screenDirty = true;
                }
                return;
            }
            return;
        }
        /* Drum NOTE FX bank (bank 1): K1=LaneOct K2=LaneNote K3=Vel K4=Qnt K5=Len(placeholder) K6=Gate; K7/K8 blocked */
        if (S.trackPadMode[S.activeTrack] === PAD_MODE_DRUM && bank === 1) {
            if (knobIdx >= 6) return;
            const t    = S.activeTrack;
            const lane = S.activeDrumLane[t];
            const dir  = (d2 >= 1 && d2 <= 63) ? 1 : -1;
            if (dir !== S.knobLastDir[knobIdx]) { S.knobAccum[knobIdx] = 0; S.knobLastDir[knobIdx] = dir; }
            if (knobIdx === 0 || knobIdx === 1) {
                /* K1 = LaneOct (±12 semitones, picker pace), K2 = LaneNote (cont accel) */
                /* knobPick takes the batch MAGNITUDE (decodeDelta), not `dir` —
                 * `dir` above is the SIGN, still used for the reset below and by
                 * the one-way action knobs. A fast spin therefore pages octaves
                 * at the speed of the turn. */
                const delta = knobIdx === 0 ? knobPick(knobIdx, decodeDelta(d2), KNOB_PICK) * 12
                                            : ccKnobDelta(d2, knobIdx);
                if (delta !== 0) {
                    const nv = Math.max(0, Math.min(127, S.drumLaneNote[t][lane] + delta));
                    if (nv !== S.drumLaneNote[t][lane]) {
                        S.drumLaneNote[t][lane] = nv;
                        host_module_set_param('t' + t + '_l' + lane + '_lane_note', String(nv));
                        /* PHASE-1: DSP padmap caches the resolved lane notes; re-push
                         * so on_midi dispatches the new note for this lane's pads. */
                        if (t === S.activeTrack) computePadNoteMap();
                        S.screenDirty = true;
                    }
                }
                return;
            }
            /* K3 Vel · K4 Qnt · K5 Len · K6 Gate — all four are the same shape:
             * take the melodic param's own metadata, write the result to this
             * LANE. See DRUM_NOTEFX_SITES for why they are a table and not four
             * branches: the four hand-written versions carried their own copies
             * of the ranges and their own choice of feel, and both of Josh's
             * drum knob reports came from those copies drifting. */
            if (applyDrumNoteFxKnob(knobIdx, d2, t, lane)) return;
            return;
        }
        /* Repeat Groove bank (bank 6 on drum tracks): vel scale (unshifted) or nudge (Shift) */
        if (S.trackPadMode[S.activeTrack] === PAD_MODE_DRUM && bank === 5) {
            const t    = S.activeTrack;
            const lane = S.activeDrumLane[t];
            const dir  = (d2 >= 1 && d2 <= 63) ? 1 : -1;
            if (dir !== S.knobLastDir[knobIdx]) { S.knobAccum[knobIdx] = 0; S.knobLastDir[knobIdx] = dir; }
            const _kd = ccKnobDelta(d2, knobIdx);   /* unified: cont accel */
            if (_kd !== 0) {
                const step = knobIdx;
                if (S.altMode) {
                    const nv = Math.max(-50, Math.min(50, (S.drumRepeatNudge[t][lane][step] | 0) + _kd));
                    if (nv !== S.drumRepeatNudge[t][lane][step]) {
                        S.drumRepeatNudge[t][lane][step] = nv;
                        host_module_set_param('t' + t + '_l' + lane + '_repeat_nudge', step + ' ' + nv);
                    }
                } else {
                    /* absolute 1-127; past the top = Thru (255 = held-pad vel) */
                    const cv = S.drumRepeatVelScale[t][lane][step] | 0;
                    const nv = cv === 255 ? (dir > 0 ? 255 : 127)
                             : (cv === 127 && dir > 0) ? 255
                             : Math.max(1, Math.min(127, cv + _kd));
                    if (nv !== S.drumRepeatVelScale[t][lane][step]) {
                        S.drumRepeatVelScale[t][lane][step] = nv;
                        host_module_set_param('t' + t + '_l' + lane + '_repeat_vel_scale', step + ' ' + nv);
                    }
                }
                S.screenDirty = true;
            }
            return;
        }
        /* Alt+K8 on NOTE FX (bank 1) or DELAY (bank 3), melodic: cycle random algorithm (Pure/Gaus/Walk) */
        if (knobAltOn(knobIdx) && S.trackPadMode[S.activeTrack] !== PAD_MODE_DRUM &&
                ((bank === 1 && knobIdx === 7) || (bank === 3 && knobIdx === 7))) {
            const dir = (d2 >= 1 && d2 <= 63) ? 1 : -1;
            if (dir !== S.knobLastDir[knobIdx]) { S.knobAccum[knobIdx] = 0; S.knobLastDir[knobIdx] = dir; }
            if (knobStep(knobIdx, d2, KNOB_PICK) !== 0) {
                const t = S.activeTrack;
                const isMidi = bank === 3;
                const cur = isMidi ? (S.midiDlyRandomMode[t] || 0) : (S.noteFXRandomMode[t] || 0);
                const nv = ((cur + dir) % 3 + 3) % 3;
                if (isMidi) { S.midiDlyRandomMode[t] = nv; }
                else        { S.noteFXRandomMode[t]  = nv; }
                /* Must be tN_-prefixed: bare-global module keys are silently
                 * dropped by the Schwung host (see root CLAUDE.md), and the
                 * DSP pfx_set handler is only reachable via the tN_ catch-all
                 * anyway. Sending the bare key meant note_random_mode /
                 * fb_note_random_mode never reached the clip pfx_params, so
                 * the mode reverted on every snapshot resync/reload. */
                host_module_set_param('t' + t + (isMidi ? '_delay_pitch_random_mode' : '_noteFX_random_mode'), String(nv));
                S.screenDirty = true;
            }
            return;
        }
        /* K1 on DELAY (melodic), flipped by touch + click: clock feedback. K7 now hosts
         * delay_retrig (replaces the prior standalone Clk knob); clock_fb
         * folds onto the unused Shift modifier on K1 with a label flip
         * "Rate"↔"ClkF" in the OLED render. Mirror stored in S.delayClockFb
         * since bankParams[t][3][6] now stores retrig. */
        if (knobAltOn(knobIdx) && S.trackPadMode[S.activeTrack] !== PAD_MODE_DRUM &&
                bank === 3 && knobIdx === 0) {
            const t   = S.activeTrack;
            const dir = (d2 >= 1 && d2 <= 63) ? 1 : -1;
            if (dir !== S.knobLastDir[knobIdx]) { S.knobAccum[knobIdx] = 0; S.knobLastDir[knobIdx] = dir; }
            const _q = ccKnobDelta(d2, knobIdx);
            if (_q !== 0) {
                const nv = Math.max(-100, Math.min(100, (S.delayClockFb[t] | 0) + _q));
                if (nv !== S.delayClockFb[t]) {
                    const _cur = S.delayClockFb[t] | 0;
                    S.delayClockFb[t] = nv;
                    host_module_set_param('t' + t + '_delay_clock_fb', String(nv));
                    seqAutoEdit(t, 3, 0, true, nv, _cur);
                }
                S.screenDirty = true;
            }
            return;
        }
        /* Melodic CLIP K6 = InQ — per-track input quantize, mirrors drum
         * ALL LANES K5. Custom path keeps S.drumInpQuant (the shared JS
         * mirror used by both bank-overview render paths) in sync with
         * bankParams[t][0][4]. The DSP field is `tr->drum_inp_quant` —
         * historical name; now per-track-type-agnostic. */
        if (S.trackPadMode[S.activeTrack] !== PAD_MODE_DRUM && bank === 0 && knobIdx === 4) {
            /* Melodic CLIP K5 = InQ — the same param as the drum ALL LANES K6,
             * declared beside it in CLIP_MELODIC_SITES so the pair cannot drift. */
            if (applyTableKnob(CLIP_MELODIC_SITES[knobIdx], knobIdx, d2, S.activeTrack, 0)) return;
        }
        /* Conduct bank (CLIP bank 0 on a Conductor) K6 = CdLk lock toggle.
         * Single-fire per gesture (knobLocked), matching Responder/When.
         * Off=gate-hold, Lock=sample-and-hold. Pushes per-clip cond_lock to
         * DSP (N=conductor track, C=active conductor clip). Melodic/drum CLIP
         * K6 is unassigned and falls through to the generic stub (no-op). */
        if (S.trackPadMode[S.activeTrack] === PAD_MODE_CONDUCT && bank === 0 && knobIdx === 5) {
            if (S.knobLocked[knobIdx]) return;
            const t   = S.activeTrack;
            const ac  = S.trackActiveClip[t] | 0;
            const dir = (d2 >= 1 && d2 <= 63) ? 1 : -1;
            if (dir !== S.knobLastDir[knobIdx]) { S.knobAccum[knobIdx] = 0; S.knobLastDir[knobIdx] = dir; }
            if (knobStep(knobIdx, d2, KNOB_DELIB) !== 0) {
                S.knobLocked[knobIdx] = true;
                S.condLock[ac] = S.condLock[ac] ? 0 : 1;   /* single-fire toggle */
                host_module_set_param('t' + t + '_c' + ac + '_cond_lock', String(S.condLock[ac]));
                S.screenDirty = true;
            }
            return;
        }
        /* Conductor NOTE FX (bank 1) is slimmed: only K1(Oct)/K2(Ofs)/K8(Rnd)
         * + alt-K8 random-mode (handled above) apply. K3-K6 (Vel/Qnt/Len/Gate)
         * are inert — swallow the detent so nothing writes. K1/K2/K8 fall
         * through to the generic param handler (writes per-clip pfx via the
         * tN_noteFX_* → active-clip pfx_set path). */
        if (S.trackPadMode[S.activeTrack] === PAD_MODE_CONDUCT && bank === 1 &&
                (knobIdx === 2 || knobIdx === 3 || knobIdx === 4 || knobIdx === 5)) {
            return;
        }
        const pm      = knobMetaFor(bank, knobIdx, S.trackPadMode[S.activeTrack] === PAD_MODE_DRUM);
        if (pm && pm.abbrev && pm.scope !== 'stub' && !S.knobLocked[knobIdx]) {
            const dir = (d2 >= 1 && d2 <= 63) ? 1 : -1;
            /* Unified response: class decides the feel. Clock Shift (+alt
             * Nudge) fires one discrete step at picker pace — its DSP key
             * takes a ±1 direction, so it can't take accelerated deltas
             * (set_param coalescing forbids bursts). */
            let _cls = knobClass(pm);
            if (pm.dspKey === 'clock_shift') _cls = 'pick';
            let _delta = _cls === 'cont' ? ccKnobDelta(d2, knobIdx, bankStep(pm))
                       : _cls === 'land' ? knobPick(knobIdx, decodeDelta(d2), knobLandNeed(pm))
                       : knobPick(knobIdx, decodeDelta(d2), _cls === 'delib' ? KNOB_DELIB : KNOB_PICK);
            /* ⚠ Two consumers cannot take a multi-step delta, so clamp AFTER the
             * accumulator (the remainder is kept either way — clamping the input
             * would silently slow the knob instead):
             *   'delib'      — toggles and one-shot/destructive actions. Firing
             *                  a confirm dialog twice from one flick is not a
             *                  faster knob, it is a bug.
             *   clock_shift  — its DSP key takes a ±1 DIRECTION, not an amount,
             *                  and set_param coalescing forbids bursts. This is
             *                  why it is forced to 'pick' just above. */
            if (_delta !== 0 && (_cls === 'delib' || pm.dspKey === 'clock_shift'))
                _delta = _delta > 0 ? 1 : -1;
            if (_delta !== 0) {
                S.screenDirty = true;
                if (pm.scope === 'action') {
                    const t   = S.activeTrack;
                    const ac  = S.trackActiveClip[t];
                    const len = S.clipLength[t][ac];
                    /* The loop window is [ls, ls + len): Stretch and Shift act on
                     * it, and S.clipSteps is indexed by ABSOLUTE step. */
                    const ls  = S.clipLoopStart[t][ac] | 0;
                    /* Lgto, Crop and Import: triggers — touch + click fires them; a turn does nothing. */
                    if (pm.dspKey === 'lgto_apply' || pm.dspKey === 'crop' || pm.dspKey === 'midi_import') return;
                    /* Clock Shift, Nudge and Stretch (every clip transform) need
                     * the loop at step 1 — the DSP refuses too. */
                    if (ls > 0 && (pm.dspKey === 'clock_shift' || pm.lock)) {
                        if (pm.lock) S.knobLocked[knobIdx] = true;
                        refuseLoopNotAtOne();
                        return;
                    }
                    if (pm.lock) {
                        /* Beat Stretch: one-shot, then lock until touch release */
                        const canFire = dir === 1 ? (ls + len * 2 <= 256) : (len >= 2);
                        if (canFire) {
                            host_module_set_param('t' + t + '_' + pm.dspKey, String(dir));
                            S.knobLocked[knobIdx] = true;
                            /* For compress: check if DSP blocked due to step collision;
                             * for ×2: hits past the loop end it would overwrite. */
                            const _sb = host_module_get_param('t' + t + '_beat_stretch_blocked');
                            if (_sb === '2') {
                                refuseNotesPastEnd();          /* nothing moved */
                            } else if (dir === -1 && _sb === '1') {
                                S.stretchBlockedEndTick = nowMs() + STRETCH_BLOCKED_MS;
                            } else {
                                /* Mirror DSP step rewrite in JS S.clipSteps */
                                const steps = S.clipSteps[t][ac];
                                if (dir === 1) {
                                    for (let si = len - 1; si >= 1; si--) {
                                        steps[ls + si * 2] = steps[ls + si];
                                        steps[ls + si] = 0;
                                    }
                                    for (let si = 1; si < len * 2; si += 2) steps[ls + si] = 0;
                                    S.clipLength[t][ac] = len * 2;
                                } else {
                                    const halfLen = len >> 1;
                                    const tmp = new Array(halfLen).fill(0);
                                    for (let si = 0; si < len; si++) {
                                        if (steps[ls + si] === 1 && !tmp[si >> 1]) tmp[si >> 1] = 1;
                                    }
                                    for (let si = 0; si < len; si++) {
                                        if (steps[ls + si] === 2 && !tmp[si >> 1]) tmp[si >> 1] = 2;
                                    }
                                    for (let si = 0; si < len; si++) steps[ls + si] = 0;
                                    for (let si = 0; si < halfLen; si++) steps[ls + si] = tmp[si];
                                    S.clipLength[t][ac] = halfLen;
                                }
                                /* Clamp page index to new length */
                                const newPages = Math.max(1, Math.ceil(S.clipLength[t][ac] / 16));
                                if (S.trackCurrentPage[t] >= newPages)
                                    S.trackCurrentPage[t] = newPages - 1;
                                /* Per-touch label: dir +1 → fmtStretch shows 'x2', -1 → '/2' */
                                S.bankParams[t][bank][knobIdx] = dir;
                            }
                        }
                    } else if (pm.dspKey === 'clock_shift') {
                        if (knobAltOn(knobIdx)) {
                            /* alt = Nudge — fire DSP, mirror counter for display, schedule re-read */
                            host_module_set_param('t' + t + '_nudge', String(dir));
                            S.bankParams[t][bank][knobIdx] += dir;
                            S.pendingStepsReread      = 2;
                            S.pendingStepsRereadTrack = t;
                            S.pendingStepsRereadClip  = ac;
                        } else if (len >= 2) {
                            /* Clock Shift: continuous rotation, no lock */
                            host_module_set_param('t' + t + '_' + pm.dspKey, String(dir));
                            /* Mirror the DSP's rotation of the loop window for an
                             * instant redraw, then re-read the truth (as Nudge does). */
                            const steps = S.clipSteps[t][ac];
                            const end = ls + len - 1;
                            if (dir === 1) {
                                const last = steps[end];
                                for (let si = end; si > ls; si--) steps[si] = steps[si - 1];
                                steps[ls] = last;
                            } else {
                                const first = steps[ls];
                                for (let si = ls; si < end; si++) steps[si] = steps[si + 1];
                                steps[end] = first;
                            }
                            S.pendingStepsReread      = 2;
                            S.pendingStepsRereadTrack = t;
                            S.pendingStepsRereadClip  = ac;
                            S.clockShiftTouchDelta += dir;
                            S.bankParams[t][bank][knobIdx] = S.clockShiftTouchDelta;
                        }
                    }
                } else if (knobAltOn(knobIdx) && pm && pm.dspKey === 'clip_playback_dir' &&
                           S.trackPadMode[S.activeTrack] !== PAD_MODE_DRUM) {
                    /* AltMode CLIP K5: toggle Step / Audio playback style on
                     * the active melodic clip. Values 0..1, clamped. */
                    const _t  = S.activeTrack;
                    const _ac = effectiveClip(_t);
                    const _cur = S.clipPlaybackAudioReverse[_t][_ac] | 0;
                    const _nv  = Math.max(0, Math.min(1, _cur + dir));
                    if (_nv !== _cur) {
                        S.clipPlaybackAudioReverse[_t][_ac] = _nv;
                        host_module_set_param('t' + _t + '_clip_playback_audio_reverse', String(_nv));
                    }
                } else {
                    const cur  = S.bankParams[S.activeTrack][bank][knobIdx];
                    /* _delta already carries acceleration for 'cont' knobs;
                     * slow turns are always ±1 so exact values stay dialable
                     * (the old step-2 skips are gone).
                     *
                     * ⭑ ...and one unit is scaled to the param's RANGE. Without
                     * that, a knob unit was always one integer value, so the
                     * detents needed to cross a param were proportional to its
                     * range: Res (0-5) swept in 5, Gate (0-400) needed 400 —
                     * eighty times the travel for the same gesture. Josh,
                     * 2026-08-26: "it feels like larger ranges move slower from
                     * min to max than smaller ranges." They did. */
                    let nv  = Math.max(pm.min, Math.min(pm.max, cur + _delta));
                    if (nv !== cur) {
                        if (knobAltOn(knobIdx) && pm.dspKey === 'clip_resolution') {
                            const _t   = S.activeTrack;
                            const _ac  = effectiveClip(_t);
                            const _old_tps = S.clipTPS[_t][_ac];
                            const _new_tps = TPS_VALUES[nv];
                            /* The loop window keeps its time (Josh, 2026-09-26:
                             * a zoom on a loop that did not start on page one
                             * played past it) — the engine's rule, mirrored:
                             * the start scales (back to the step before, off
                             * the grid) and the length still reaches the old end. */
                            const _ls_ticks = (S.clipLoopStart[_t][_ac] | 0) * _old_tps;
                            const _new_ls = Math.floor(_ls_ticks / _new_tps);
                            const _new_len = Math.ceil((_ls_ticks + S.clipLength[_t][_ac] * _old_tps) / _new_tps) - _new_ls;
                            if (_ls_ticks > 0) {
                                refuseLoopNotAtOne();   /* CROP FIRST, like every transform */
                            } else if (_new_len < 1 || _new_ls + _new_len > 256) {
                                showActionPopup('NOTES OUT', 'OF RANGE');
                                forceRedraw();
                            } else if (S.heldStep >= 0 || (S.recordArmed && !S.recordCountingIn && S.recordArmedTrack === _t)) {
                                /* blocked — do nothing */
                            } else {
                                S.bankParams[S.activeTrack][bank][knobIdx] = nv;
                                S.clipTPS[_t][_ac]    = _new_tps;
                                S.clipLength[_t][_ac] = _new_len;
                                S.clipLoopStart[_t][_ac] = _new_ls;
                                const _maxPage = Math.max(0, Math.ceil(_new_len / 16) - 1);
                                if (S.trackCurrentPage[_t] > _maxPage) S.trackCurrentPage[_t] = _maxPage;
                                host_module_set_param('t' + _t + '_clip_resolution_zoom', String(nv));
                                S.pendingStepsReread      = 2;
                                S.pendingStepsRereadTrack = _t;
                                S.pendingStepsRereadClip  = _ac;
                                refreshPerClipBankParams(_t);
                                forceRedraw();
                            }
                        } else {
                            S.bankParams[S.activeTrack][bank][knobIdx] = nv;
                            applyBankParam(S.activeTrack, bank, knobIdx, nv);
                            if (bank === 5 && knobIdx === 0 && nv !== 0)
                                S.lastTarpStyle[S.activeTrack] = nv;
                            seqAutoEdit(S.activeTrack, bank, knobIdx, false, nv, cur);
                        }
                    }
                }
            }
        }
    }
}

function _switchViewCleanup() {
    /* ⭑ LEAVING A VIEW LEAVES ITS BANK VIEW (Josh, 2026-09-01: "leaving the
     * bank view on session or track should make it so you start back on
     * track/session overview") — a view switch dismisses BOTH latches and the
     * transient window, same as Back, so each view always OPENS on its
     * overview. The remembered bank itself is untouched: the knobs stay keyed
     * to it, and the next click re-opens exactly where you were. */
    closeDoorScreen();             /* a door screen gives its borrowed bank back before the view goes */
    S.bankCardLatched  = false;
    bankMapEnd();                  /* a map belongs to the view it was opened in */
    /* ⚠ The MACROS-clear confirm draws over EVERYTHING (soundModeCovered), so a
     * view switch must drop it or it is painted on top of the view you land on
     * with nothing able to dismiss it. This is the THIRD of the parallel
     * teardown lists this file warns about; the others are _backTap and
     * returnToOverview, plus soundExit in ui_sound.mjs. */
    macroClearConfirmReset();
    autoBankReset();
    autoLanePinClear();
    S.autoReturn = null;           /* a lane jump's Back crumb does not survive a view switch */
    endLoopLatch();                /* a latched Loop view is Track View's; Session's Loop is Perf */
    stepRecExit();
    standDownBankDisplay(true);
    S.heldStepBtn        = -1;
    S.heldStep           = -1;
    S.stepReveal         = false;
    S.heldStepNotes      = [];
    S.stepWasEmpty       = false;
    S.stepWasHeld        = false;
    S.stepBtnPressedTick.fill(-1);
    /* Leaving Session View stops any active loop; mods/latch persist. */
    if (!S.sessionView && (S.perfViewLocked || S.perfStack.length > 0)) {
        const _hadLoop = S.perfStack.length > 0;
        S.perfStack         = [];
        S.perfStickyLengths = new Set();
        S.perfHoldPadHeld   = false;
        S.perfViewLocked    = false;
        S.loopHeld          = false;
        S.loopJogActive     = false;
        S.perfModsHeld      = 0;
        sendPerfMods();
        if (_hadLoop)
            host_module_set_param('looper_stop', '1');
    }
    if (S.sessionView) {
        for (let i = 0; i < 16; i++) setLED(16 + i, LED_OFF);
        for (let t = 0; t < 8; t++) setLED(TRACK_PAD_BASE + t, LED_OFF);
    } else {
        for (let row = 0; row < 4; row++)
            for (let t = 0; t < 8; t++) setLED(92 - row * 8 + t, LED_OFF);
    }
}

export function _onCCMsg(d1, d2) {
    /* Swallow the release of a button whose press was consumed by a modal
     * guard below, so tap-on-release handlers (Capture, Sample, ...) don't
     * fire from a press they never saw. */
    /* Note/Session physically down (the back-to-song chord), whatever the
     * press did — a swallowed release still lets go of it. */
    if (d1 === MoveNoteSession) { S.nsHeld = d2 > 0; if (d2 > 0) { S.nsFlipped = false; S.nsLeftSong = false; } }
    if (S._modalSwallowCC >= 0 && d1 === S._modalSwallowCC) {
        if (d2 === 0) S._modalSwallowCC = -1;
        return;
    }
    /* Self-managed Back button: centralize ALL Back handling here (press/hold/
     * release) BEFORE the press-based modal catch-alls below, so Back never
     * double-fires (cancel on press via a catch-all AND tap on release). See
     * _handleBack. (On a pre-#165 host plain Back is swallowed by the host and
     * never arrives; only Shift+Back reaches us — _handleBack handles that too.)
     * Co-run is excluded: Back there is host/peer-owned (deferred to a later
     * pass), so we don't claim it and never run our back-stack over co-run. */
    /* A PRINT (Bake of a clip with a MIDI FX module in play) holds the
     * surface while it plays: Back cancels it, the rest is swallowed. */
    if (printModalCC(d1, d2)) return;
    if (resampleModalCC(d1, d2)) return;
    if (songOnCC(d1, d2)) return;
    if (d1 === MoveBack && S.moveCoRunTrack < 0) {
        _handleBack(d2); return;
    }
    /* Live Merge NOTICE up (Shift+Rec pressed, count-in not started): modal —
     * only Rec (start the count-in) and Back (cancel) do anything; every other
     * button/knob is swallowed, press + release. Shift passes so its held state
     * stays accurate for the plain-Rec start. */
    if (S.mergeNoticePending && d1 !== MoveRec && d1 !== MoveBack && d1 !== MoveShift &&
            d1 !== MoveNoteSession /* the escape law: it must reach the handler */) {
        /* ⚠ Sample included: letting it through stacked the Sample menu over
         * the notice (review finding, when Shift+Sample raised it). */
        return;
    }
    /* The Sample menu: the jog picks, Back steps out, Note/Session escapes;
     * any other BUTTON closes it and is swallowed, press + release, as the
     * scene picker below does. Shift passes (a plain modifier). */
    if (S.sampleMenu && d2 === 127) {
        const _nonBtn = (d1 >= 71 && d1 <= 78) || (d1 >= 102 && d1 <= 109)
            || d1 === MoveMainKnob || d1 === MoveMainTouch
            || d1 === MoveMainButton || d1 === 79 || d1 === MoveShift;
        if (!_nonBtn && d1 !== MoveNoteSession && d1 !== MoveBack && d1 !== MoveSample) {
            closeSampleFlow();
            S._modalSwallowCC = d1;
            forceRedraw();
            return;
        }
    }
    /* Scene-bake picker: "any other btn cancels". The picking controls are
     * the scene launchers (40-43) and session step buttons (16-31); knobs,
     * knob touches, jog and the master knob aren't buttons. Any OTHER
     * button press (Shift excepted — plain modifier) dismisses the picker
     * and is swallowed, press + release. */
    if (S.pendingSceneBakePicker && d2 === 127) {
        const _pick = (d1 >= 40 && d1 <= 43) || (d1 >= 16 && d1 <= 31);
        const _nonBtn = (d1 >= 71 && d1 <= 78) || (d1 >= 102 && d1 <= 109)
            || d1 === MoveMainKnob || d1 === MoveMainTouch
            || d1 === MoveMainButton || d1 === 79 || d1 === MoveShift;
        /* ⚠ Note/Session is exempt: it must reach the escape, which closes this
         * picker along with anything else open. Dismissing it here too would
         * make the law's behaviour depend on which owner ran first. */
        if (!_pick && !_nonBtn && d1 !== MoveNoteSession) {
            S.pendingSceneBakePicker = false;
            closeSampleFlow();
            S._modalSwallowCC = d1;
            forceRedraw();
            return;
        }
    }
    /* Live-merge placement (scene or single-clip): cancel is BACK now (handled
     * in _backTap → merge_cancel), not Record. Record is inert during placement
     * so a stray press can't discard the take. */
    /* Capture placement: Record cancels the pick (buffered input is kept, so
     * the user can try again or Shift+Capture to discard). */
    if (S.capturePlaceTrack >= 0 && d2 === 127 && d1 === MoveRec) {
        S.capturePlaceTrack = -1;
        S._modalSwallowCC = d1;
        forceRedraw();
        return;
    }
    /* Shift+volume: accumulate here, apply in ONE read-modify-write per tick
     * (ui_tick) — engine reads do not belong in the MIDI handler. Plain CC 79
     * never reaches this function (ui.js drops it; Move native). Sound mode's
     * track flavour consumed the CC before dispatch got here, so this handler
     * covers everywhere else — track view, session view, the session-FX
     * screen — with one meaning. */
    if (d1 === 79) {
        if (S.shiftHeld) { S.tvDeltaAcc += decodeDelta(d2); }
        return;
    }
    _onCC_jog(d1, d2);
    _onCC_buttons(d1, d2);
    _onCC_transport(d1, d2);
    _onCC_side(d1, d2);
    _onCC_stepedit(d1, d2);
    _onCC_knobs(d1, d2);
}
