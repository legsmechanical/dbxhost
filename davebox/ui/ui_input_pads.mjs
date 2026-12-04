/* ui_input_pads.mjs
 * Pad + step-button input family: track-view/session pad press, plain pad
 * press/release, aftertouch/pressure routing, step-button edit-grid input,
 * and the Loop+step gesture helpers (window-set fire + resolve) shared by
 * both. ui_input_cc (the larger sibling family) extracts next and imports
 * _resolveLoopGesture from here.
 * Extracted from ui.js (Phase 5b, increment 6 of the modularity refactor).
 */

import { songOnPadPress, songOnPadRelease, songOnStepPress, songOnStepRelease, songSessionAsk, pasteSlots } from './ui_song.mjs';
import { askClearAudioClip } from './ui_audio_chooser.mjs';
import {
    NUM_TRACKS, TRACK_PAD_BASE, DRUM_LANES, STEP_SAVE_FLASH_MS,
    PAD_MODE_DRUM, PAD_MODE_CONDUCT, PAD_MODE_AUDIO, BANKS,
    NO_NOTE_FLASH_MS, BANK_PADMODE
} from './ui_constants.mjs';
import { S, loopViewActive, markJsUndo } from './ui_state.mjs';
import { isSampledTrack, audioSliceMode, auMarkStale } from './ui_audio.mjs';
import { auPadTapped } from './ui_audio_editor.mjs';
import { autoHoldJumpBegin, autoHoldJumpEnd } from './ui_automation_bank.mjs';
import { nowMs } from './ui_clock.mjs';
import { automationClearStep, automationExtendPress, automationExtendFromLock } from './ui_automation.mjs';
import { devSnapOpen, devSnapClear, devSnapRecall, devSnapSave } from './ui_devsnap.mjs';
import { drumPadToLane, drumPadToVelZone, drumVelZoneToVelocity, _clipIsEmpty,
    clipHasContent, effectiveVelocity, stepEntryVelocity,
    ARP_VEL_CANON, arpVelLevel, VEL_THRU } from './ui_pure.mjs';
import { showActionPopup, writeSidecar, saveState } from './ui_persistence.mjs';
import { computePadNoteMap, syncDrumLaneSteps, setActiveDrumLane,
    setDrumPerformMode, _padDispatchMutedNow } from './ui_drummodel.mjs';
import { effectiveClip, invalidateLEDCache, forceRedraw, sendPerfMods,
    PERF_MOD_PAD_MAP } from './ui_leds.mjs';
import { openGlobalMenuAt } from './ui_menu.mjs';
import { exitMoveSettingsCoRun, exitMoveNativeCoRun } from './ui_corun.mjs';
import { openProjectPadPicker, projectPadPickerTap } from './ui_dialogs.mjs';
import { applyBankParam, applyTrackConfig, readBankParams,
    refreshPerClipBankParams, refreshDrumLaneBankParams, syncSelectedDrumLane, refreshSeqNotesIfCurrent,
    resyncDrumTrack, liveSendNote,
    pendingDrumNoteOffs, _drumRecNoteOns, _drumRecNoteOffs } from './ui_dsp_bridge.mjs';
/* One-way edge (ui_sound never imports this file), so no cycle to document.
 * Sound mode needs to know a pad press was LIVE — see soundVouchLivePress. */
import { soundVouchLivePress } from './ui_sound.mjs';
import { chordLayoutOn, chordRowOf, chordSlotPress, chordSlotRelease, chordModPress,
    chordModRelease, chordPitchHeld, padPitches, ROW_SLOTS, ROW_MODS,
    chordPadHeld } from './ui_chord_pads.mjs';
import { padModeOf, padModesFor, setPadMode, customCardEnd, PM_CHROM, PM_PIANO, PM_CHORD, PM_CUSTOM } from './ui_pad_mode.mjs';
import { customLayoutOn, customEditTarget, customChordPress, customScalePress,
    customChordPitches, customChordToggle, customChordClear, customChordSet, customChordGet,
    customChordFromHeard, customPlayMode } from './ui_custom_chords.mjs';
import { handoffRecordingToTrack, recordNoteOn, recordNoteOff,
    openTapTempo, registerTapTempo, extNoteOffAll,
    stepRecPadPress, stepRecPadRelease, extHeldNotes } from './ui_record.mjs';
import { setTrackMute, setTrackSolo, clearClip, hardResetClip, copyClip, cutClip,
    copyDrumLane, cutDrumLane, copyDrumClip, cutDrumClip, copyStep, cutStep, clearStep,
    copyPage, pageCopyOk,
    showModePopup, doDoubleFill,
    _switchActiveTrack, stepHoldCheckpoint , noteUndoUnit } from './ui_editops.mjs';
import { openResampleOptions, openClipResampleOptions } from './ui_resample.mjs';

/* Performance Mode state. Session View + Loop held → pad grid shows Perf Mode.
 * S.perfStack: currently-held R0 length pads (same stack semantics as old looper
 * step stack; rate captured at press time). Top = active rate.
 * S.perfModsToggled: latched modifier bitmask (Latch-toggle presses).
 * S.perfModsHeld: momentary bitmask (held mod pads, not Latch-pressed).
 * DSP receives (S.perfModsToggled | S.perfModsHeld) as perf_mods each change. */
const LOOPER_RATES_STRAIGHT = [12, 24, 48, 96, 192];   /* 1/32, 1/16, 1/8, 1/4, 1/2 */
const PERF_MOD_FULL_NAMES = [
    'Octave Up','Octave Down','Scale Up','Scale Down','Fifth','Tritone','Drift','Storm',
    'Decrescendo','Swell','Crescendo','Pulse','Sidechain','Staccato','Legato','Ramp Gate',
    'Half Time','3 Skip','Phantom','Sparse','Glitch','Stagger','Shuffle','Backwards',
];

/* Preset S.snapshots: 16 slots (step buttons 1-16).
 * S.perfRecalledSlot: which slot is active (-1 = none); preset bits are
 * copied into S.perfModsToggled on recall so mod pads can toggle them off.
 * Factory presets populate slots 0-7 (steps 1-8) at init. */
const PERF_MOD_POPUP_MS = 500;

/* Per-pad pitch sent at note-on — ensures matching note-off even if map changes mid-hold. */
const padPitch = new Array(32).fill(-1);
const padPressTick = new Array(32).fill(-1);  /* tick when each pad was pressed, for drum tap-vs-hold detection */
const DRUM_TAP_MS = 106;   /* taps shorter than this suppress the release note-off (10 ticks at the old 94 Hz) */

/* ---- the Chord layout's slot and modifier rows ----------------------------
 * Rows 3-4 (strum, scale) are ordinary one-note pads and take the normal path;
 * these two rows are handled here. The engine plays a slot's chord itself
 * (its padmap token carries every note); JS keeps the books. */

/* Is pitch p still held by some other pad? Then its release must not drop it
 * from the held notes: the engine keeps it sounding until the last pad lets go. */
function _pitchHeldElsewhere(p, exceptPad) {
    if (chordPitchHeld(p, exceptPad)) return true;
    for (let i = 0; i < 32; i++) if (i !== exceptPad && padPitch[i] === p) return true;
    return false;
}

/* A held chord was re-voiced: the notes it lost and gained, in the books —
 * held notes, the recorder and step record. The engine stamped both edges
 * itself (pad_revoice), so the recorder finds them. Exported for the slot
 * card's knobs, which re-voice a held chord too. */
export function chordApplyRevoice(rv, opts) {
    if (!rv) return;
    const t = S.activeTrack;
    /* record: false — an EDIT of the chord (the Custom layout), not playing:
     * the held notes follow it, the recorders do not. */
    const rec = !(opts && opts.record === false);
    for (const p of rv.before) {
        if (rv.after.indexOf(p) >= 0 || _pitchHeldElsewhere(p, rv.pad)) continue;
        S.liveActiveNotes.delete(p);
        if (!rec) continue;
        if (S.stepRecActive) stepRecPadRelease(p);
        if (S.recordArmed) recordNoteOff(p);
    }
    for (const p of rv.after) {
        if (rv.before.indexOf(p) >= 0) continue;
        const had = S.liveActiveNotes.has(p);
        S.liveActiveNotes.add(p);
        if (had || !rec) continue;
        if (S.stepRecActive) stepRecPadPress(p, stepEntryVelocity(t, S.lastPadVelocity, false));
        if (S.recordArmed && t === S.recordArmedTrack) recordNoteOn(p, S.lastPadVelocity, S.recordArmedTrack);
    }
}
const _chordApplyRevoice = chordApplyRevoice;

function _chordPushNow() {
    if (S.chordPadmapNow) { S.chordPadmapNow = false; computePadNoteMap(); }
}

/* A press on the slot or modifier row. Returns true when handled. */
function _chordPadPress(padIdx, d2) {
    const t = S.activeTrack;
    const row = chordRowOf(padIdx);
    if (row === ROW_MODS) {
        _chordApplyRevoice(chordModPress(t, padIdx - 8));
        _chordPushNow();
        forceRedraw();
        return true;
    }
    if (row !== ROW_SLOTS) return false;
    const vel = effectiveVelocity(d2);
    if (S.heldStep >= 0) {
        /* Hold a step + tap a slot: the chord goes into the step (the same
         * two-tick write as holding a chord and pressing a step). */
        const pitches = padPitches(padIdx, (S.trackOctave[t] | 0) * 12);
        if (!pitches.length) return true;
        const ac = effectiveClip(t);
        S.heldLockLast = null;
        S.pendingChordToStep = { t, ac, step: S.heldStep,
            wasEmpty: S.clipSteps[t][ac][S.heldStep] === 0, pitches,
            vel: stepEntryVelocity(t, vel, false) };
        S.stepBtnPressedTick[S.heldStepBtn] = -1;
        S.stepWasHeld = true;
        forceRedraw();
        return true;
    }
    const pitches = chordSlotPress(t, padIdx);
    for (const p of pitches) {
        S.liveActiveNotes.add(p);
        /* The engine already sounded the chord from the pad map; the JS
         * live-note path is only the fallback for a map that never landed. */
        if (!S.dspInboundEnabled) liveSendNote(t, 0x90, p, vel);
        if (S.stepRecActive) stepRecPadPress(p, stepEntryVelocity(t, vel, false));
        if (S.recordArmed && t === S.recordArmedTrack) recordNoteOn(p, vel, S.recordArmedTrack);
    }
    if (pitches.length) { S.lastPlayedNote = pitches[0]; S.lastPadVelocity = vel; }
    forceRedraw();
    return true;
}

/* A release on the slot or modifier row. Returns true when handled. */
function _chordPadRelease(padIdx, slot) {
    const t = S.activeTrack;
    const row = slot ? ROW_SLOTS : chordRowOf(padIdx);
    if (row === ROW_MODS) {
        _chordApplyRevoice(chordModRelease(t, padIdx - 8));
        _chordPushNow();
        forceRedraw();
        return true;
    }
    if (row !== ROW_SLOTS) return false;
    /* A Custom chord let go ends its assign card: the next hold is a new
     * card, with its own Undo. */
    customCardEnd();
    const pitches = chordSlotRelease(t, padIdx);
    for (const p of pitches) {
        if (_pitchHeldElsewhere(p, padIdx)) continue;
        S.liveActiveNotes.delete(p);
        if (!S.dspInboundEnabled) liveSendNote(t, 0x80, p, 0);
        if (S.stepRecActive) stepRecPadRelease(p);
        if (S.recordArmed) recordNoteOff(p);
    }
    forceRedraw();
    return true;
}


/* Pitch `heard` goes into held chord k, or comes out of it: one tap of the
 * hold-a-chord gesture, from a pad or a key. Re-voices the chord if it sounds;
 * the recorders never see an edit. */
function _customChordEdit(t, k, heard) {
    const r = customChordToggle(t, k, heard);
    if (!r.ok) {
        if (r.why === 'full') showActionPopup('CHORD FULL', '6 NOTES MAX');
        else showActionPopup('OUT OF RANGE');
    }
    chordApplyRevoice(r.rv, { record: false });
    forceRedraw();
}

/* A key on an external keyboard while a Custom chord pad is held: the same
 * edit as tapping a scale pad — toggle, six at most, as the pads do. The key
 * sounds through its own path; the caller keeps it out of Record and Capture.
 * Returns true when the key was an edit. */
export function customChordKeyEdit(t, pitch) {
    if (S.heldStep >= 0 || S.sessionView) return false;
    const k = customEditTarget(t);
    if (k < 0) return false;
    _customChordEdit(t, k, pitch);
    return true;
}

/* ---- the Custom layout's chord row ----------------------------------------
 * The bottom row plays the user's chords from the engine, like a Chord-layout
 * slot. Holding one turns a tap on the scale rows into an edit of that chord
 * (the held-step gesture). Returns true when the press was handled; the scale
 * rows otherwise take the normal one-note paths. */
function _customPadPress(padIdx, d2) {
    const t = S.activeTrack;
    const vel = effectiveVelocity(d2);
    if (padIdx >= 8) {
        const k = S.heldStep < 0 ? customEditTarget(t) : -1;
        if (k < 0) { if (S.heldStep < 0) customScalePress(t); return false; }
        /* Hold a chord + tap a note: add it to the chord, or take it out. */
        const base = S.padNoteMap[padIdx];
        if (base === 0xFF) return true;
        const pitch = base + S.trackOctave[t] * 12;
        if (pitch < 0 || pitch > 127) return true;
        /* The tapped pad sounds itself (the engine plays it from the pad
         * map) — a preview, as for a held step: booked, never recorded. */
        padPitch[padIdx] = pitch;
        S.liveActiveNotes.add(pitch);
        if (!S.dspInboundEnabled) liveSendNote(t, 0x90, pitch, vel);
        _customChordEdit(t, k, pitch);
        return true;
    }
    if (S.copyHeld) {
        /* Copy + chord pad, then another: the first is the source, each later
         * one takes its notes. Shift + Copy moves it instead (the source
         * empties, and the pad it landed on becomes the source). One Undo. */
        const src = S.copySrc;
        if (!src) {
            if (!customChordGet(t, padIdx).length) {
                showActionPopup('EMPTY CHORD');
            } else {
                S.copySrc = { kind: S.shiftHeld ? 'cut_custom_chord' : 'custom_chord', track: t, slot: padIdx };
                showActionPopup(S.shiftHeld ? 'CUT' : 'COPIED');
            }
        } else if ((src.kind === 'custom_chord' || src.kind === 'cut_custom_chord') &&
                   src.track === t && src.slot !== padIdx) {
            const from = src.slot, cut = src.kind === 'cut_custom_chord';
            const notes = customChordGet(t, from), was = customChordGet(t, padIdx);
            customChordSet(t, padIdx, notes);
            if (cut) customChordSet(t, from, []);
            markJsUndo('chord',
                function () { customChordSet(t, padIdx, was); if (cut) customChordSet(t, from, notes); },
                function () { customChordSet(t, padIdx, notes); if (cut) customChordSet(t, from, []); });
            if (cut) S.copySrc = { kind: 'custom_chord', track: t, slot: padIdx };
            showActionPopup('PASTED');
        }
        /* other copy kinds: swallow — don't mix copy types */
        invalidateLEDCache();
        forceRedraw();
        return true;
    }
    if (S.deleteHeld) {
        /* Delete + chord pad: clear it. One Undo brings it back. */
        const was = customChordClear(t, padIdx);
        if (was) {
            markJsUndo('chord',
                function () { customChordSet(t, padIdx, was); },
                function () { customChordClear(t, padIdx); });
            showActionPopup('CHORD CLEARED');
        }
        forceRedraw();
        return true;
    }
    if (S.heldStep >= 0) {
        /* Hold a step + tap a chord: the chord goes into the step. */
        const pitches = customChordPitches(t, padIdx);
        if (!pitches.length) return true;
        const ac = effectiveClip(t);
        S.heldLockLast = null;
        S.pendingChordToStep = { t, ac, step: S.heldStep,
            wasEmpty: S.clipSteps[t][ac][S.heldStep] === 0, pitches,
            vel: stepEntryVelocity(t, vel, false) };
        S.stepBtnPressedTick[S.heldStepBtn] = -1;
        S.stepWasHeld = true;
        forceRedraw();
        return true;
    }
    /* Notes held on the upper rows + an EMPTY chord pad: the pad takes them
     * (as holding notes and pressing a step does). A pad that already has a
     * chord just plays, so a melody held over the chords never overwrites
     * one. The notes are sounding from their own pads; the chord's first
     * sound is its next press. */
    /* PADMODE Hold: Play — holding notes never fills a chord either. */
    if (!customPlayMode(t) && !customChordGet(t, padIdx).length) {
        const heldNotes = [];
        for (let i = 8; i < 32; i++) if (padPitch[i] >= 0) heldNotes.push(padPitch[i]);
        /* ...and keys held on an external keyboard, the same way. */
        for (const [p, info] of extHeldNotes) if (info.track === t) heldNotes.push(p);
        if (heldNotes.length) {
            /* Booked first, while still empty: held and silent, which is
             * how the engine pressed it. */
            customChordPress(t, padIdx);
            customChordFromHeard(t, padIdx, heldNotes);
            forceRedraw();
            return true;
        }
    }
    const pitches = customChordPress(t, padIdx);
    for (const p of pitches) {
        S.liveActiveNotes.add(p);
        if (!S.dspInboundEnabled) liveSendNote(t, 0x90, p, vel);
        if (S.stepRecActive) stepRecPadPress(p, stepEntryVelocity(t, vel, false));
        if (S.recordArmed && t === S.recordArmedTrack) recordNoteOn(p, vel, S.recordArmedTrack);
    }
    if (pitches.length) { S.lastPlayedNote = pitches[0]; S.lastPadVelocity = vel; }
    /* On PADMODE the knobs build it too (the assign card). */
    else if (S.activeBank === BANK_PADMODE) showActionPopup('EMPTY CHORD', 'HOLD + TAP NOTES', 'OR TURN A KNOB');
    else showActionPopup('EMPTY CHORD', 'HOLD + TAP NOTES');
    forceRedraw();
    return true;
}

/* A pad picked a track: a track pad on the bank map. Everything the switch
 * entails, in one place.
 * ⭑ In co-run it LEAVES co-run first (Josh, 2026-09-28): switching only ours
 * used to split the two — "it shifts tracks on the ui but leaves the move
 * track on the oled and jog". Lands on the new track's view, never back in the
 * old track's sound screen (the 'track' origin). */
export function selectTrackFromPad(padIdx) {
    if (S.moveCoRunTrack >= 0) {
        S.moveCoRunOrigin = 'track';
        exitMoveNativeCoRun();
    }
    extNoteOffAll();
    handoffRecordingToTrack(padIdx);
    _switchActiveTrack(padIdx);
    refreshPerClipBankParams(padIdx);
    computePadNoteMap();
    S.seqActiveNotes.clear();
    S.seqLastStep = -1;
    S.seqLastClip = -1;
    /* Sync drum lane metadata for the new track */
    if (S.trackPadMode[padIdx] === PAD_MODE_DRUM) {
        /* Fall back from banks hidden on drum tracks */
        if (S.activeBank === 2 || S.activeBank === 4) S.activeBank = 0;
        resyncDrumTrack(padIdx);
    } else {
        if (S.activeBank === 7) S.activeBank = 0;
    }
    S.screenDirty = true;
}

function _onPadPressTrackView(status, d1, d2) {

    if (d1 >= TRACK_PAD_BASE && d1 < TRACK_PAD_BASE + 32) {
        const padIdx = d1 - TRACK_PAD_BASE;

        /* AUDIO, Loop mode: the pads only show where the loop is (Josh,
         * 2026-10-28: "show where the loop is"; the jumps went: "no reason
         * to preserve jump") — a tap does nothing. Modifier gestures go on. */
        if (isSampledTrack(S.activeTrack) && !audioSliceMode(S.activeTrack) &&
                !S.shiftHeld && !S.deleteHeld && !S.copyHeld && !S.muteHeld) return;
        /* AUDIO, Slice mode: a tap picks the slice SLICE n edits (and plays). */
        if (isSampledTrack(S.activeTrack)) auPadTapped(S.activeTrack, padIdx);


        /* Drum lane RESET: Shift+Delete+lane pad — full factory reset (length,
         * loop, pfx, Rpt groove all wiped). midi_note is preserved (lane
         * identity). */
        if (S.trackPadMode[S.activeTrack] === PAD_MODE_DRUM && S.shiftHeld && S.deleteHeld) {
            const t    = S.activeTrack;
            const lane = drumPadToLane(padIdx);
            if (lane >= 0 && lane < DRUM_LANES) {
                noteUndoUnit(); S.undoSeqArpSnapshot = null;
                host_module_set_param('t' + t + '_l' + lane + '_hard_reset', '1');
                setActiveDrumLane(t, lane);
                S.drumLaneLength[t]     = 16;
                for (let s = 0; s < 256; s++) S.drumLaneSteps[t][lane][s] = '0';
                S.drumLaneHasNotes[t][lane] = false;
                /* Per-lane Rpt1 + Rpt2 groove reset to fresh-session defaults
                 * (matches drum_repeat_init_defaults + doClearSession). */
                S.drumRepeatGate[t][lane] = 0xFF;
                for (let _s = 0; _s < 8; _s++) {
                    S.drumRepeatVelScale[t][lane][_s] = 100;
                    S.drumRepeatNudge[t][lane][_s]    = 0;
                }
                S.drumRepeat2RatePerLane[t][lane] = 0;
                const ac = S.trackActiveClip[t];
                S.drumClipNonEmpty[t][ac] = false;
                for (let ol = 0; ol < DRUM_LANES; ol++) {
                    if (S.drumLaneHasNotes[t][ol]) { S.drumClipNonEmpty[t][ac] = true; break; }
                }
                /* Defer refreshDrumLaneBankParams via pendingDrumLaneResync so it
                 * runs AFTER DSP _hard_reset has drained (2 ticks). Synchronous
                 * refresh was reading pre-reset DSP values, leaving NOTE FX /
                 * DELAY mirrors un-defaulted. */
                S.pendingDrumLaneResync      = 2;
                S.pendingDrumLaneResyncTrack = t;
                S.pendingDrumLaneResyncLane  = lane;
                showActionPopup('LANE', 'RESET');
                forceRedraw();
            }
            return;
        }

        /* Drum lane CLEAR: Delete+lane pad (no shift) — notes-only clear,
         * preserves length, loop window, pfx params, midi_note. Undoable. */
        if (S.trackPadMode[S.activeTrack] === PAD_MODE_DRUM && !S.shiftHeld && S.deleteHeld) {
            const t    = S.activeTrack;
            const lane = drumPadToLane(padIdx);
            if (lane >= 0 && lane < DRUM_LANES) {
                noteUndoUnit(); S.undoSeqArpSnapshot = null;
                host_module_set_param('t' + t + '_l' + lane + '_clear', '1');
                setActiveDrumLane(t, lane);
                for (let s = 0; s < 256; s++) S.drumLaneSteps[t][lane][s] = '0';
                S.drumLaneHasNotes[t][lane] = false;
                const ac = S.trackActiveClip[t];
                S.drumClipNonEmpty[t][ac] = false;
                for (let ol = 0; ol < DRUM_LANES; ol++) {
                    if (S.drumLaneHasNotes[t][ol]) { S.drumClipNonEmpty[t][ac] = true; break; }
                }
                showActionPopup('LANE', 'CLEARED');
                forceRedraw();
            }
            return;
        }
        /* Drum Repeat mode pad handling (intercepts left 4 cols when S.drumPerformMode===1) */
        if (S.trackPadMode[S.activeTrack] === PAD_MODE_DRUM && S.drumPerformMode[S.activeTrack] === 1 &&
                !S.shiftHeld && !S.copyHeld && !S.muteHeld) {
            const t   = S.activeTrack;
            const col = padIdx % 8;
            const row = Math.floor(padIdx / 8);
            if (col >= 4 && row < 2) {
                /* Rate pad (right side, bottom 2 rows): start/retrigger repeat */
                const rateIdx = row * 4 + (col - 4);
                const lane    = S.activeDrumLane[t];
                const vel     = d2;
                if (S.drumRepeatLatched[t] && S.drumRepeatHeldPad[t] === padIdx) {
                    /* Same latched pad pressed again: unlatch and stop.
                     * Phase 1 / Bundle 2C-Rpt1: on patched Schwung, DSP
                     * drum_pad_event detects the same gesture synchronously
                     * on the audio thread (reads tr->drum_repeat_latched
                     * mirror) and calls drum_repeat_stop_internal — closes
                     * the JS-tick race that would otherwise fire one extra
                     * repeat at fast rates. The set_param below stays as
                     * idempotent backstop + stock-Schwung path. */
                    S.drumRepeatLatched[t]  = false;
                    S.drumRepeatHeldPad[t]  = -1;
                    S.drumRepeatHeldPadsStack[t].length = 0;
                    host_module_set_param('t' + t + '_drum_repeat_stop', '1');
                } else {
                    /* New rate or held: push previous held pad so release can resume it */
                    if (S.drumRepeatHeldPad[t] >= 0 && !S.drumRepeatLatched[t]) {
                        const _pp = S.drumRepeatHeldPad[t];
                        const _pr = Math.floor(_pp / 8) * 4 + (_pp % 8) - 4;
                        S.drumRepeatHeldPadsStack[t].push({ padIdx: _pp, rateIdx: _pr, vel: S.drumRepeatHeldPadVel[t] });
                    }
                    S.drumRepeatHeldPad[t]    = padIdx;
                    S.drumRepeatHeldPadVel[t] = vel;
                    S.drumRepeatLatched[t]    = S.loopHeld;
                    /* A Loop press that latched is not the lone Loop tap that
                     * unlatches: a quick Loop + rate pad undid its own latch. */
                    if (S.loopHeld) S.loopTapUnlatchTrack = -1;
                    /* Phase 1 / Bundle 2C-Rpt1: on patched Schwung the
                     * audio-thread drum_pad_event has already called
                     * drum_repeat_start_internal for this press. Firing
                     * the set_param here too would re-prime phase=0
                     * after the first hit has already played, producing
                     * an audible double-trigger. Gate to stock-only.
                     * The release-side stack-resume drum_repeat_start
                     * push (elsewhere in this file) is NOT gated — DSP
                     * doesn't classify release events, so JS owns that
                     * path on both stock and patched. */
                    /* ⚠ Unless the engine never saw the press: a held Loop
                     * mutes pad dispatch (_padDispatchMutedNow), so Loop +
                     * rate pad — THE latch gesture — reached only this
                     * handler, which marked the latch and started nothing. */
                    if (!S.dspInboundEnabled || _padDispatchMutedNow())
                        host_module_set_param('t' + t + '_drum_repeat_start', lane + ' ' + rateIdx + ' ' + vel);
                    /* Latched flag — JS is authoritative DSP-side after
                     * the 2C-Rpt2 fix removed the defensive clear in
                     * drum_repeat_start_internal. Push BOTH 0 and 1 so
                     * a rate-switch-while-latched-without-Loop (JS sets
                     * drumRepeatLatched=false) correctly clears the bit.
                     * Lets drum_pad_event detect re-tap-to-unlatch on
                     * the audio thread with zero JS-tick race. */
                    host_module_set_param('t' + t + '_drum_repeat_latched', S.loopHeld ? '1' : '0');
                }
                S.screenDirty = true;
                return;
            } else if (col >= 4 && row >= 2) {
                /* Gate mask pad (right side, top 2 rows) */
                const lane = S.activeDrumLane[t];
                const step = (row - 2) * 4 + (col - 4);
                if (S.deleteHeld) {
                    /* Delete + gate pad: reset vel_scale and nudge for this step */
                    S.drumRepeatVelScale[t][lane][step] = 100;
                    S.drumRepeatNudge[t][lane][step]    = 0;
                    host_module_set_param('t' + t + '_l' + lane + '_repeat_defaults', String(step));
                } else if (S.loopHeld) {
                    /* Loop + gate pad: set gate cycle length and fill mask to steps 0..step */
                    const gLen = step + 1;
                    const fillMask = (1 << gLen) - 1;
                    S.drumRepeatGate[t][lane] = fillMask;
                    S.drumRepeatGateLen[t][lane] = gLen;
                    host_module_set_param('t' + t + '_l' + lane + '_repeat_gate_and_len', fillMask + ' ' + gLen);
                } else {
                    /* Tap: toggle gate bit */
                    S.drumRepeatGate[t][lane] = (S.drumRepeatGate[t][lane] ^ (1 << step)) & 0xFF;
                    host_module_set_param('t' + t + '_l' + lane + '_repeat_gate_toggle', String(step));
                }
                forceRedraw();
                return;
            }
        }
        /* Drum Repeat 2 mode pad handling (multi-lane simultaneous repeat) */
        if (S.trackPadMode[S.activeTrack] === PAD_MODE_DRUM && S.drumPerformMode[S.activeTrack] === 2 &&
                !S.shiftHeld && !S.copyHeld && !S.muteHeld) {
            const t   = S.activeTrack;
            const col = padIdx % 8;
            const row = Math.floor(padIdx / 8);
            if (col >= 4 && row < 2) {
                /* Rate pad: assign rate to active lane.
                 * Phase 1 / Bundle 2C-Rpt2: on patched Schwung drum_pad_event
                 * already called drum_repeat2_rate_internal on the audio
                 * thread; firing the set_param here would be redundant. */
                const rateIdx = row * 4 + (col - 4);
                const lane = S.activeDrumLane[t];
                S.drumRepeat2RatePerLane[t][lane] = rateIdx;
                if (!S.dspInboundEnabled)
                    host_module_set_param('t' + t + '_drum_repeat2_rate', lane + ' ' + rateIdx);
                S.screenDirty = true;
                return;
            } else if (col >= 4 && row >= 2) {
                /* Gate mask: same as Rpt mode */
                const lane = S.activeDrumLane[t];
                const step = (row - 2) * 4 + (col - 4);
                if (S.deleteHeld) {
                    S.drumRepeatVelScale[t][lane][step] = 100;
                    S.drumRepeatNudge[t][lane][step]    = 0;
                    host_module_set_param('t' + t + '_l' + lane + '_repeat_defaults', String(step));
                } else if (S.loopHeld) {
                    /* Loop + gate pad: set gate cycle length and fill mask to steps 0..step */
                    const gLen = step + 1;
                    const fillMask = (1 << gLen) - 1;
                    S.drumRepeatGate[t][lane] = fillMask;
                    S.drumRepeatGateLen[t][lane] = gLen;
                    host_module_set_param('t' + t + '_l' + lane + '_repeat_gate_and_len', fillMask + ' ' + gLen);
                } else {
                    S.drumRepeatGate[t][lane] = (S.drumRepeatGate[t][lane] ^ (1 << step)) & 0xFF;
                    host_module_set_param('t' + t + '_l' + lane + '_repeat_gate_toggle', String(step));
                }
                forceRedraw();
                return;
            } else if (col < 4 && !S.deleteHeld) {
                /* Lane pad: add/unlatch multi-lane repeat.
                 * Phase 1 / Bundle 2C-Rpt2: on patched Schwung drum_pad_event
                 * already toggled the lane via drum_repeat2_lane_on/off_internal
                 * on the audio thread. The set_params here stay as the stock
                 * Schwung path. JS-side bookkeeping (HeldLanes/LatchedLanes
                 * Sets) is parallel state for OLED display — stays correct
                 * because JS and DSP run the same toggle logic. */
                const lane = drumPadToLane(padIdx);
                if (lane >= 0 && lane < DRUM_LANES) {
                    setActiveDrumLane(t, lane);
                    syncSelectedDrumLane(t, lane);
                    if (S.drumRepeat2LatchedLanes[t].has(lane)) {
                        S.drumRepeat2LatchedLanes[t].delete(lane);
                        /* As for Rpt1: Loop + lane pad never reaches the engine. */
                        if (!S.dspInboundEnabled || _padDispatchMutedNow())
                            host_module_set_param('t' + t + '_drum_repeat2_lane_off', String(lane));
                        if (S.loopHeld) S.rpt2LoopPadUsed = true;
                    } else {
                        S.drumRepeat2HeldLanes[t].add(lane);
                        if (S.loopHeld) { S.drumRepeat2LatchedLanes[t].add(lane); S.rpt2LoopPadUsed = true;
                                          S.loopTapUnlatchTrack = -1; }   /* as for Rpt1 */
                        padPitch[padIdx] = -1;
                        if (!S.dspInboundEnabled || _padDispatchMutedNow())
                            host_module_set_param('t' + t + '_drum_repeat2_lane_on', lane + ' ' + d2);
                        /* Phase 1 / Bundle 2C-Rpt2: Loop-held latch via
                         * the atomic latch_held set_param (handler ORs
                         * active|pending into latched). Avoids the
                         * coalescing trap of per-lane edge pushes: when
                         * multiple lanes are pressed simultaneously with
                         * Loop held, each press would push the same
                         * set_param key with a different lane payload
                         * → only the last lane would land. Non-Loop
                         * engagement needs no push (latched bit is 0
                         * by invariant: previously-latched lanes go
                         * through the unlatch path, not the engage path). */
                        if (S.loopHeld)
                            host_module_set_param('t' + t + '_drum_repeat2_latch_held', '1');
                    }
                    forceRedraw();
                }
                return;
            }
        }
        /* (Capture + drum pad silent lane select removed 2026-07-18 — Capture
         * is capture-only now. The gesture is PARKED pending a new home.) */
        /* Drum mode pad handling */
        if (S.trackPadMode[S.activeTrack] === PAD_MODE_DRUM && (!S.shiftHeld || S.muteHeld || S.copyHeld)) {
            const t = S.activeTrack;
            const lane = drumPadToLane(padIdx);
            const velZone = drumPadToVelZone(padIdx);
            if (velZone >= 0) {
                /* Velocity pad: which pad determines the zone; zone determines velocity.
                 * Pad pressure is ignored — zone vel used for monitoring, step-edit, recording. */
                S.drumLastVelZone[t] = velZone;
                S.drumVelZoneArmed[t] = true;
                const zoneVel  = drumVelZoneToVelocity(velZone);
                const lane_vp  = S.activeDrumLane[t];
                const laneNote = S.drumLaneNote[t][lane_vp];
                liveSendNote(t, 0x90, laneNote, zoneVel, true);
                soundVouchLivePress(t, laneNote, d1);
                padPitch[padIdx] = laneNote;
                padPressTick[padIdx] = nowMs();
                S.liveActiveNotes.add(laneNote);
                if (S.heldStep >= 0 && S.heldStepNotes.length > 0) {
                    /* Active vel-pad press while step held → zone wins (beats VelIn) */
                    stepHoldCheckpoint(t);
                    const _heldWriteVel = stepEntryVelocity(t, zoneVel, true);
                    S.stepEditVel = _heldWriteVel;
                    host_module_set_param('t' + t + '_l' + lane_vp + '_step_' + S.heldStep + '_vel', String(_heldWriteVel));
                    S.stepBtnPressedTick[S.heldStepBtn] = -1;
                } else if (S.heldStep >= 0 && S.stepWasEmpty && !S.shiftHeld) {
                    /* ⭑ An EMPTY held drum step + a velocity pad CREATES the hit at
                     * that velocity (spec §2: "a hold never creates; a pad press
                     * while held does" — the drum reading, since the pads are
                     * lanes, not pitches). The press is thereby a hold: close
                     * the tap window so the release cannot toggle it again. */
                    const _newVel = stepEntryVelocity(t, zoneVel, true);
                    stepHoldCheckpoint(t);
                    host_module_set_param('t' + t + '_l' + lane_vp + '_step_' + S.heldStep + '_toggle', String(_newVel));
                    S.drumLaneSteps[t][lane_vp][S.heldStep] = '1';
                    S.drumLaneHasNotes[t][lane_vp] = true;
                    S.heldStepNotes = [laneNote];
                    S.stepEditVel   = _newVel;
                    S.stepEditGate  = S.drumLaneTPS[t] || 24;
                    S.stepWasEmpty  = false;
                    S.stepWasHeld   = true;
                    S.stepBtnPressedTick[S.heldStepBtn] = -1;
                }
                /* Record hit at zone velocity if armed */
                if (S.recordArmed && !S.recordCountingIn && t === S.recordArmedTrack) {
                    _drumRecNoteOns.push({ track: t, laneNote: laneNote, vel: zoneVel });
                    /* Monitor: DSP drum_record_note_on inline-fires live_note_on for
                     * ROUTE_MOVE, so a separate live_notes set_param here would just
                     * coalesce with the record payload. Mirrors melodic recording. */
                    S.pendingDrumLaneResync      = 3;
                    S.pendingDrumLaneResyncTrack = t;
                    S.pendingDrumLaneResyncLane  = lane_vp;
                }
                S.screenDirty = true;
            } else if (lane >= 0 && lane < DRUM_LANES && S.copyHeld && !S.muteHeld) {
                /* Copy+lane pad: drum lane copy/cut gesture (same track, active clip) */
                if (!S.copySrc) {
                    S.copySrc = S.shiftHeld
                        ? { kind: 'cut_drum_lane', track: t, lane: lane }
                        : { kind: 'drum_lane',     track: t, lane: lane };
                    invalidateLEDCache();
                    showActionPopup(S.shiftHeld ? 'CUT' : 'COPIED');
                } else if (S.copySrc.kind === 'drum_lane' && S.copySrc.track === t) {
                    copyDrumLane(t, S.copySrc.lane, lane);
                    setActiveDrumLane(t, lane);
                    refreshDrumLaneBankParams(t, lane);
                    invalidateLEDCache();
                    forceRedraw();
                    showActionPopup('PASTED');
                } else if (S.copySrc.kind === 'cut_drum_lane' && S.copySrc.track === t) {
                    cutDrumLane(t, S.copySrc.lane, lane);
                    S.copySrc = { kind: 'drum_lane', track: t, lane: lane };
                    setActiveDrumLane(t, lane);
                    refreshDrumLaneBankParams(t, lane);
                    invalidateLEDCache();
                    forceRedraw();
                    showActionPopup('PASTED');
                }
                /* Other S.copySrc kinds or cross-track: swallow */
            } else if (lane >= 0 && lane < DRUM_LANES && S.muteHeld) {
                /* Mute+pad: toggle lane mute; Shift+Mute+pad: toggle lane solo */
                S.muteUsedAsModifier = true;
                const bit = 1 << lane;
                if (S.shiftHeld) {
                    const wasOn = !!(S.drumLaneSolo[t] & bit);
                    if (wasOn) { S.drumLaneSolo[t] &= ~bit; }
                    else {
                        S.drumLaneSolo[t] |= bit;
                        if (S.drumLaneMute[t] & bit) {
                            S.drumLaneMute[t] &= ~bit;
                            host_module_set_param('t' + t + '_l' + lane + '_mute', '0');
                        }
                    }
                    host_module_set_param('t' + t + '_l' + lane + '_solo', wasOn ? '0' : '1');
                } else {
                    const wasOn = !!(S.drumLaneMute[t] & bit);
                    if (wasOn) { S.drumLaneMute[t] &= ~bit; }
                    else {
                        S.drumLaneMute[t] |= bit;
                        if (S.drumLaneSolo[t] & bit) {
                            S.drumLaneSolo[t] &= ~bit;
                            host_module_set_param('t' + t + '_l' + lane + '_solo', '0');
                        }
                    }
                    host_module_set_param('t' + t + '_l' + lane + '_mute', wasOn ? '0' : '1');
                }
                forceRedraw();
            } else if (lane >= 0 && lane < DRUM_LANES) {
                if (S.deleteHeld) {
                    /* Delete + lane pad: clear all steps in this lane */
                    host_module_set_param('t' + t + '_l' + lane + '_clear', '1');
                    setActiveDrumLane(t, lane);
                    for (let s = 0; s < 256; s++) S.drumLaneSteps[t][lane][s] = '0';
                    S.drumLaneHasNotes[t][lane] = false;
                    const ac = S.trackActiveClip[t];
                    S.drumClipNonEmpty[t][ac] = false;
                    for (let ol = 0; ol < DRUM_LANES; ol++) {
                        if (S.drumLaneHasNotes[t][ol]) { S.drumClipNonEmpty[t][ac] = true; break; }
                    }
                    refreshDrumLaneBankParams(t, lane);
                    showActionPopup('LANE CLEARED');
                    forceRedraw();
                } else {
                    /* Lane pad: select lane, sync its steps and bank params.
                     * On the AUTO bank (6) the pads are play-only (gray, parity with
                     * melodic) — skip lane-selection so a pad press auditions the drum
                     * sound without changing which lane the editor is on. */
                    if (S.activeBank !== 6) {
                        setActiveDrumLane(t, lane);
                        syncSelectedDrumLane(t, lane);
                    }
                    if (S.moveCoRunTrack >= 0) {
                        /* Move co-run: the plain pad-on injected to Move (in _onPadPress)
                         * both sounds and selects this drum cell for editing. Suppress
                         * dAVEBOx's own monitor note + record so the tap is one Move-native
                         * hit, not a double. padPitch=0xFF makes _onPadRelease skip the
                         * dAVEBOx note-off too (same sentinel the Capture+pad select uses).
                         * Lane selection/sync above still runs so dAVEBOx state stays in
                         * sync; the held pad-off to Move is sent from _onPadRelease. */
                        padPitch[padIdx] = 0xFF;
                        forceRedraw();
                    } else {
                    /* Preview lane note at actual pad velocity */
                    const vel = effectiveVelocity(d2);
                    const laneNote = S.drumLaneNote[t][lane];
                    liveSendNote(t, 0x90, laneNote, vel);
                    soundVouchLivePress(t, laneNote, d1);
                    padPitch[padIdx] = laneNote;
                    padPressTick[padIdx] = nowMs();
                    S.liveActiveNotes.add(laneNote);
                    /* Record step hit if armed */
                    if (S.recordArmed && !S.recordCountingIn && t === S.recordArmedTrack) {
                        const tvo = S.trackVelOverride[t];
                        const recVel = tvo > 0 ? tvo : vel;
                        _drumRecNoteOns.push({ track: t, laneNote: laneNote, vel: recVel });
                        /* Monitor: DSP drum_record_note_on inline-fires live_note_on for
                         * ROUTE_MOVE; explicit queueLiveNoteOn here would coalesce. */
                        S.pendingDrumLaneResync      = 3;
                        S.pendingDrumLaneResyncTrack = t;
                        S.pendingDrumLaneResyncLane  = lane;
                    }
                    /* Pre-roll capture: any press during count-in → deferred to step 0 after transport starts */
                    if (S.recordArmed && S.recordCountingIn && t === S.recordArmedTrack) {
                        const tvo = S.trackVelOverride[t];
                        const recVel = tvo > 0 ? tvo : vel;
                        S.pendingPrerollNote = { track: t, lane: lane, laneNote: laneNote,
                                                 vel: recVel, isDrum: true,
                                                 pressedAtMs: nowMs(), countInStart: S.countInStartMs };
                    }
                    /* Phase 1 / Bundle 2C-Rpt1+Rpt2: lane-swap-while-holding-a-rate-pad.
                     * On patched Schwung drum_pad_event has called
                     * drum_repeat_lane_internal on the audio thread (folded
                     * into Bundle 2C-Rpt2 once drum_lane_page mirror was
                     * available). Set_param push kept as the stock fallback. */
                    if (S.drumPerformMode[t] === 1 && (S.drumRepeatHeldPad[t] >= 0 || S.drumRepeatLatched[t])) {
                        if (!S.dspInboundEnabled)
                            host_module_set_param('t' + t + '_drum_repeat_lane', String(lane));
                    }
                    forceRedraw();
                    }
                }
            }
        } else if (!S.shiftHeld && padIdx < 16 && chordLayoutOn(S.activeTrack) &&
                   _chordPadPress(padIdx, d2)) {
            /* The Chord layout's slot and modifier rows (handled above). */
        } else if ((!S.shiftHeld || S.copyHeld) && customLayoutOn(S.activeTrack) && _customPadPress(padIdx, d2)) {
            /* The Custom layout's chord row, and a tap that edits a held chord. */
        } else if (S.heldStep >= 0 && !S.shiftHeld) {
            /* Step edit: tap pad to toggle note assignment for held step */
            if (S.padNoteMap[padIdx] === 0xFF) return; /* OOB pad — no note to toggle */
            const ac    = effectiveClip(S.activeTrack);
            /* (an Audio track's note is a slice: no octave) */
            const _pitchRaw = S.padNoteMap[padIdx] + (isSampledTrack(S.activeTrack) ? 0 : S.trackOctave[S.activeTrack] * 12);
            if (_pitchRaw < 0 || _pitchRaw > 127) return; /* OOB after track-octave shift */
            const pitch = _pitchRaw;
            stepHoldCheckpoint(S.activeTrack);
            host_module_set_param('t' + S.activeTrack + '_c' + ac + '_step_' + S.heldStep + '_toggle', pitch + ' ' + stepEntryVelocity(S.activeTrack, effectiveVelocity(d2), false));
            /* ⭑ A pad press while a step is down is an EDIT of that step — it
             * promotes the press to a hold (closes the tap window), so the
             * release cannot tap-assign the last note over it, or clear it. On
             * an empty step this press IS the creation (spec §2). */
            S.stepBtnPressedTick[S.heldStepBtn] = -1;
            S.stepWasHeld = true;
            /* Read back authoritative note list */
            const raw = host_module_get_param('t' + S.activeTrack + '_c' + ac + '_step_' + S.heldStep + '_notes');
            S.heldStepNotes = (raw && raw.trim().length > 0)
                ? raw.trim().split(' ').map(Number).filter(n => n >= 0 && n <= 127)
                : [];
            /* Mirror step active state in JS */
            S.clipSteps[S.activeTrack][ac][S.heldStep] = S.heldStepNotes.length > 0 ? 1 : 0;
            if (S.heldStepNotes.length > 0) {
                S.clipNonEmpty[S.activeTrack][ac] = true;
            } else if (S.clipNonEmpty[S.activeTrack][ac]) {
                S.clipNonEmpty[S.activeTrack][ac] = clipHasContent(S.activeTrack, ac);
            }
            refreshSeqNotesIfCurrent(S.activeTrack, ac, S.heldStep);
            /* Preview note */
            padPitch[padIdx] = pitch;
            S.liveActiveNotes.add(pitch);
            liveSendNote(S.activeTrack, 0x90, pitch, effectiveVelocity(d2));
            forceRedraw();
        } else if (S.shiftHeld && padIdx >= 24 && padIdx <= 31) {
            /* ⚠⚠ RETIRED 2026-08-25 (Josh): Shift + a top-row pad used to jump
             * straight to a bank. The jog IS the bank picker now — a turn opens
             * a list of the track's banks by name and the touch release commits
             * — so this was a second, silent door to the same place, addressed
             * by pad POSITION rather than by name, with three parallel pad maps
             * (melodic / DRUM_PAD_MAP / CONDUCT_PAD_MAP) that had to be kept in
             * lockstep with the jog cycles by hand.
             *
             * Deliberately an EMPTY branch rather than a deletion: pads are
             * suppressed while Shift is held (computePadNoteMap pushes all-0xFF),
             * so falling through would reach the note path with a map that says
             * nothing is there. Swallowing here says so once, out loud. */
        } else if (S.shiftHeld && padIdx < NUM_TRACKS) {
            /* ⚠ RETIRED 2026-10-08 (Josh: "take the pad track change shortcuts
             * off shift+bottom row now that we have them on the jog pad map"):
             * Shift + a bottom-row pad used to select that track. The bank
             * map's track pads do it now (bankMapPadTap), and Shift + jog
             * still walks tracks. An EMPTY branch for the same reason as the
             * one above: the pads are silent while Shift is held. */
        } else if (!S.shiftHeld) {
            /* Live note — apply per-track octave shift; skip OOB to avoid ghost
             * dispatches of clamped note 0 (or 127) when multiple pads' shifted
             * pitches land outside [0,127]. */
            const basePitch = S.padNoteMap[padIdx];
            if (basePitch === 0xFF) return; /* OOB base */
            const _pitchRaw = basePitch + (isSampledTrack(S.activeTrack) ? 0 : S.trackOctave[S.activeTrack] * 12);
            if (_pitchRaw < 0 || _pitchRaw > 127) return; /* OOB after track-octave shift */
            const pitch = _pitchRaw;
            padPitch[padIdx] = pitch;
            S.atLastSent[padIdx] = -1;   /* fresh press → next aftertouch always sends */
            S.lastPlayedNote  = pitch;
            S.lastPadVelocity = effectiveVelocity(d2);
            S.liveActiveNotes.add(pitch);
            liveSendNote(S.activeTrack, 0x90, pitch, effectiveVelocity(d2));
            /* A melodic pad is still a physical pad, and a drum module in a
             * melodic track maps the note the same way it maps any other. The
             * STEP-HELD preview above deliberately does not vouch: that finger
             * is aiming at a step, not at a sound, and moving the editor under
             * it would be a surprise rather than a shortcut. */
            soundVouchLivePress(S.activeTrack, pitch, d1);
            /* STEP RECORD: the pad still previews (above), and also writes at
             * the cursor. ui_record owns the entry/advance state machine. */
            if (S.stepRecActive)
                stepRecPadPress(pitch, stepEntryVelocity(S.activeTrack, effectiveVelocity(d2), false));
            /* Record capture: queue into _recNoteOns regardless of count-in
             * state. Flush is gated on !S.recordCountingIn so events accumulate
             * during count-in and drain at the count-in→recording transition.
             * DSP authoritatively filters: on patched Schwung, presses without
             * an active on_midi slot are dropped (early count-in window etc.),
             * so JS doesn't need its own (rate-mismatched) timing filter. */
            if (S.recordArmed && S.activeTrack === S.recordArmedTrack)
                recordNoteOn(pitch, effectiveVelocity(d2), S.recordArmedTrack);
        }
    }
}

export function _onPadPress(status, d1, d2) {
        if (S.mergeNoticePending) return;   /* Live Merge notice is modal (Rec/Back only) */
        /* PROJECTS pad picker is modal: pads are project slots. */
        if (S.projectPadPicker && d1 >= 68 && d1 <= 99) {
            if ((status & 0xF0) === 0x90 && d2 > 0) projectPadPickerTap(d1 - 68);
            return;
        }
        /* SELECT-BEFORE-LOAD, picker not up yet (LED init still settling, or it
         * is being re-armed). The screen says LOADING, but without this the
         * normal sequencer path would run against the unloaded default
         * instance — set_params pushed into a DSP whose contents the pending
         * selection is about to discard. To the user the presses simply do
         * nothing, which is the right outcome; this makes it true. */
        if (S.awaitingProjectSelect) return;
        if (songOnPadPress(d1)) return;
        /* The Chord layout's explainer does NOT hold the pads: they play the
         * chords under it, so you can try the layout while reading it (Josh,
         * 2026-09-24). Only the jog click / Back belong to the explainer. */
        /* Move-native co-run + drum-mode active track: inject a PLAIN pad-on
         * (cable-0, no Shift) so Move firmware both plays the drum AND focuses
         * that cell for editing — a plain tap selects on Move. dAVEBOx then
         * SUPPRESSES its own monitor note for this pad (see the moveCoRunTrack
         * branch in _onPadPressTrackView), so the tap is a single Move-native
         * hit, not a double. No Shift injection anywhere → nothing for Move to
         * latch (an earlier Shift-based scheme double-tap-latched Move's Shift).
         * Mask: left 4 columns of each pad row, where notes 68-99 are laid out
         * bottom-to-top as 68-75 / 76-83 / 84-91 / 92-99 — left-4x4 is
         * (d1 - 68) % 8 < 4. Note-on (status 0x9_) with d2 > 0 only. Pass the
         * actual pad velocity (d2) through so Move plays at the hit velocity,
         * just like a real physical pad press. The pad stays open until physical
         * release (_onPadRelease sends the matching pad-off). */
        if (S.moveCoRunTrack >= 0 &&
                S.trackPadMode[S.activeTrack] === PAD_MODE_DRUM &&
                d1 >= 68 && d1 <= 99 && ((d1 - 68) % 8) < 4 &&
                (status & 0xF0) === 0x90 && d2 > 0) {
            move_midi_inject_to_move([0x09, 0x90, d1, d2 & 0x7F]);  /* plain pad on at hit velocity — held until release */
            S.moveCoRunDrumHeld.add(d1);
        }
        if (S.tapTempoOpen && d1 >= 68 && d1 <= 99) {
            registerTapTempo(d1);
            return;
        }
        /* Arp Steps interval mode (jog-clicked into bank 4): pad press = step vel level edit.
         * Column = step (0..7); row sets level (1=bottom..4=top). Bottom-row
         * press when already at level 1 → level 0 (step off). Persistent (no Steps Mode gate).
         * Loop-held: pad column sets step pattern loop length (1..8). */
        if (!S.sessionView && S.stepIntervalMode && S.activeBank === 4 &&
                d1 >= 68 && d1 <= 99) {
            const idx = d1 - 68;
            const col = idx % 8;
            const t   = S.activeTrack;
            const ac  = effectiveClip(t);
            if (S.loopHeld) {
                const newLen = col + 1;
                if (S.seqArpStepLoopLen[t][ac] !== newLen) {
                    S.seqArpStepLoopLen[t][ac] = newLen;
                    host_module_set_param('t' + t + '_seq_arp_step_loop_len', String(newLen));
                    forceRedraw();
                }
                return;
            }
            /* Pads write the coarse canonical velocities; knobs (Shift page)
             * write fine values that display as the nearest pad level. */
            const row = Math.floor(idx / 8);
            const cur = S.seqArpStepVel[t][ac][col] | 0;
            const curLvl = arpVelLevel(cur);
            const newVel = S.deleteHeld ? VEL_THRU
                : (row === 0 && curLvl === 1) ? 0 : ARP_VEL_CANON[row + 1];
            if (newVel !== cur) {
                S.seqArpStepVel[t][ac][col] = newVel;
                host_module_set_param('t' + t + '_seq_arp_step_vel', col + ' ' + newVel);
                forceRedraw();
            }
            return;
        }
        /* Arp Steps interval mode (jog-clicked into bank 5 = TARP): pad press = step vel level edit.
         * Loop-held: pad column sets step pattern loop length (1..8). */
        if (!S.sessionView && S.stepIntervalMode && S.activeBank === 5 &&
                d1 >= 68 && d1 <= 99) {
            const idx = d1 - 68;
            const col = idx % 8;
            const t   = S.activeTrack;
            if (S.loopHeld) {
                const newLen = col + 1;
                if (S.tarpStepLoopLen[t] !== newLen) {
                    S.tarpStepLoopLen[t] = newLen;
                    host_module_set_param('t' + t + '_tarp_step_loop_len', String(newLen));
                    forceRedraw();
                }
                return;
            }
            /* Coarse canonical velocities (see the SEQ ARP branch above). */
            const row = Math.floor(idx / 8);
            const cur = S.tarpStepVel[t][col] | 0;
            const curLvl = arpVelLevel(cur);
            const newVel = S.deleteHeld ? VEL_THRU
                : (row === 0 && curLvl === 1) ? 0 : ARP_VEL_CANON[row + 1];
            if (newVel !== cur) {
                S.tarpStepVel[t][col] = newVel;
                host_module_set_param('t' + t + '_tarp_step_vel', col + ' ' + newVel);
                forceRedraw();
            }
            return;
        }
        /* Performance Mode pad intercept: absorb all pad presses when Perf Mode is active. */
        if (S.sessionView && (S.loopHeld || S.perfViewLocked) && d1 >= 68 && d1 <= 99) {
            if (d1 >= 68 && d1 <= 75) {
                /* R0: rate pads 0-4 (arm/stack), hold (5), sync (6), latch (7) */
                const subIdx = d1 - 68;
                if (subIdx === 7) {
                    S.perfLatchPressedTick = S.tickCount;
                } else if (subIdx === 6) {
                    S.perfSync = !S.perfSync;
                    host_module_set_param('looper_sync', S.perfSync ? '1' : '0');
                } else if (subIdx === 5) {
                    /* Hold pad: in sticky mode → cancel sticky + stop loop.
                     * Otherwise → momentary hold (length releases don't pop while held). */
                    if (S.perfStickyLengths.size > 0) {
                        S.perfStickyLengths = new Set();
                        S.perfStack         = [];
                        if (!S.loopHeld) S.perfViewLocked = false;
                        host_module_set_param('looper_stop', '1');
                    } else {
                        S.perfHoldPadHeld = true;
                    }
                } else {
                    const ticks = LOOPER_RATES_STRAIGHT[subIdx];
                    if (S.shiftHeld) {
                        /* Shift+length toggles sticky hold for that length */
                        if (S.perfStickyLengths.has(subIdx)) {
                            /* Remove sticky + pop from stack */
                            S.perfStickyLengths.delete(subIdx);
                            const sIdx = S.perfStack.findIndex(function(e) { return e.idx === subIdx; });
                            if (sIdx >= 0) S.perfStack.splice(sIdx, 1);
                            if (S.perfStack.length === 0) host_module_set_param('looper_stop', '1');
                            else host_module_set_param('looper_arm', String(S.perfStack[S.perfStack.length - 1].ticks));
                            if (S.perfStickyLengths.size === 0 && !S.loopHeld) S.perfViewLocked = false;
                        } else {
                            /* Add sticky + ensure on stack + lock view */
                            S.perfStickyLengths.add(subIdx);
                            if (S.perfStack.findIndex(function(e) { return e.idx === subIdx; }) < 0) {
                                S.perfStack.push({ idx: subIdx, ticks: ticks });
                                host_module_set_param('looper_arm', String(ticks));
                            }
                            S.perfViewLocked = true;
                        }
                    } else {
                        const inStack = S.perfStack.findIndex(function(e) { return e.idx === subIdx; }) >= 0;
                        const inHeld  = S.perfStickyLengths.has(subIdx) || S.perfHoldPadHeld;
                        if (!inStack) {
                            S.perfStack.push({ idx: subIdx, ticks: ticks });
                            host_module_set_param('looper_arm', String(ticks));
                        } else if (inHeld) {
                            /* Re-trigger capture for a held loop: atomic stop + arm */
                            host_module_set_param('looper_retrigger', String(ticks));
                        }
                    }
                }
            } else {
                const modIdx = PERF_MOD_PAD_MAP[d1];
                if (modIdx !== undefined) {
                    const bit = (1 << modIdx);
                    if (S.perfLatchMode) {
                        S.perfModsToggled ^= bit;
                    } else if (S.perfModsToggled & bit) {
                        /* Non-latch press on an already-on bit (e.g. from preset recall):
                         * clear it instead of stacking a momentary held bit on top. */
                        S.perfModsToggled &= ~bit;
                    } else {
                        S.perfModsHeld |= bit;
                    }
                    S.perfModPopupName    = PERF_MOD_FULL_NAMES[modIdx] || '';
                    S.perfModPopupEndTick = nowMs() + PERF_MOD_POPUP_MS;
                    sendPerfMods();
                }
            }
            forceRedraw();
            return;
        }
        if (S.sessionView) {
            for (let row = 0; row < 4; row++) {
                const rowBase = 92 - row * 8;
                if (d1 >= rowBase && d1 < rowBase + NUM_TRACKS) {
                    const t = d1 - rowBase;
                    /* Resample clip's picker: this pad's clip. */
                    if (S.pendingSceneBakePicker && S.scenePickFor === 'resample_clip') {
                        S.pendingSceneBakePicker = false;
                        openClipResampleOptions(t, S.sceneRow + row, 'picker');
                        forceRedraw();
                        return;
                    }
                    /* Single-clip merge placement: pick a destination clip on
                     * the merge track. Only an empty clip on that track commits;
                     * any other clip-pad press is swallowed (Back cancels). */
                    if (S.mergeSoloPlacement >= 0) {
                        const clipIdx = S.sceneRow + row;
                        if (t === S.mergeSoloPlacement && !clipHasContent(t, clipIdx)) {
                            S.mergePlacing      = true;   /* "Placing…" until DSP → IDLE */
                            S.mergePlacingScene = false;
                            S.pendingDefaultSetParams.push(
                                { key: 'merge_place_row', val: String(clipIdx) });
                            /* mode + LEDs cleared when DSP → IDLE (pollDSP). */
                        }
                        forceRedraw();
                        return;
                    }
                    /* Capture placement: pick an empty destination clip on the
                     * capture track for a stopped warp/tempo commit. */
                    if (S.capturePlaceTrack >= 0) {
                        const clipIdx = S.sceneRow + row;
                        if (t === S.capturePlaceTrack && !clipHasContent(t, clipIdx)) {
                            S.pendingDefaultSetParams.push(
                                { key: 't' + t + '_capture_commit', val: String(clipIdx) });
                            S.captureCommitAwait = 40;
                            S.capturePending     = 0;
                            S.capturePlaceTrack  = -1;
                        }
                        forceRedraw();
                        return;
                    }
                    if (S.copyHeld) {
                        /* Copy + clip pad (Session View): clip-to-clip copy */
                        const clipIdx = S.sceneRow + row;
                        const isDrumT = S.trackPadMode[t] === PAD_MODE_DRUM;
                        if (S.copySrc && (S.copySrc.kind === 'step' || S.copySrc.kind === 'cut_step')) {
                            /* step copy/cut in progress: swallow */
                        } else if (!S.copySrc) {
                            if (isDrumT) {
                                S.copySrc = S.shiftHeld
                                    ? { kind: 'cut_drum_clip', track: t, clip: clipIdx }
                                    : { kind: 'drum_clip',     track: t, clip: clipIdx };
                            } else {
                                S.copySrc = S.shiftHeld
                                    ? { kind: 'cut_clip', track: t, clip: clipIdx }
                                    : { kind: 'clip',     track: t, clip: clipIdx };
                            }
                            invalidateLEDCache();
                            showActionPopup(S.shiftHeld ? 'CUT' : 'COPIED');
                        } else if (S.copySrc.kind === 'clip') {
                            if (!songSessionAsk('PASTE', pasteSlots(S.copySrc.track, S.copySrc.clip, t, clipIdx, false))) { /* asked */ }
                            else if (copyClip(S.copySrc.track, S.copySrc.clip, t, clipIdx) !== false) {
                                invalidateLEDCache();
                                forceRedraw();
                                showActionPopup('PASTED');
                            }
                        } else if (S.copySrc.kind === 'cut_clip') {
                            if (!songSessionAsk('PASTE', pasteSlots(S.copySrc.track, S.copySrc.clip, t, clipIdx, true))) { /* asked */ }
                            else if (cutClip(S.copySrc.track, S.copySrc.clip, t, clipIdx) !== false) {
                                S.copySrc = { kind: 'clip', track: t, clip: clipIdx };
                                invalidateLEDCache();
                                forceRedraw();
                                showActionPopup('PASTED');
                            }
                        } else if (S.copySrc.kind === 'drum_clip' && isDrumT
                                   && songSessionAsk('PASTE', pasteSlots(S.copySrc.track, S.copySrc.clip, t, clipIdx, false))) {
                            copyDrumClip(S.copySrc.track, S.copySrc.clip, t, clipIdx);
                            invalidateLEDCache();
                            forceRedraw();
                            showActionPopup('PASTED');
                        } else if (S.copySrc.kind === 'cut_drum_clip' && isDrumT
                                   && songSessionAsk('PASTE', pasteSlots(S.copySrc.track, S.copySrc.clip, t, clipIdx, true))) {
                            cutDrumClip(S.copySrc.track, S.copySrc.clip, t, clipIdx);
                            S.copySrc = { kind: 'drum_clip', track: t, clip: clipIdx };
                            invalidateLEDCache();
                            forceRedraw();
                            showActionPopup('PASTED');
                        }
                        /* row/cut_row kinds, drum→melodic or melodic→drum mismatch: swallow */
                    } else if (S.shiftHeld && S.deleteHeld) {
                        /* Shift+Delete + clip pad (Session View): hard reset that clip */
                        const clipIdx = S.sceneRow + row;
                        if (!songSessionAsk('CLEAR', [[t, clipIdx]])) break;
                        hardResetClip(t, clipIdx);
                        forceRedraw();
                        showActionPopup('CLIP', 'CLEARED');
                    } else if (S.deleteHeld) {
                        /* Delete + clip pad (Session View): clear that clip, keep transport */
                        const clipIdx = S.sceneRow + row;
                        /* an Audio clip IS its sample: asked first, then the sample
                         * goes (Josh, 2026-11-10); an empty one has nothing to clear */
                        if (S.trackPadMode[t] === PAD_MODE_AUDIO) {
                            if (clipHasContent(t, clipIdx)) askClearAudioClip(t, clipIdx);
                            else showActionPopup('NO', 'SAMPLE');
                            forceRedraw();
                            break;
                        }
                        if (!songSessionAsk('CLEAR', [[t, clipIdx]])) break;
                        clearClip(t, clipIdx, true);
                        forceRedraw();
                        showActionPopup('SEQUENCE', 'CLEARED');
                    } else {
                        const clipIdx      = S.sceneRow + row;
                        const isActiveClip = S.trackActiveClip[t] === clipIdx;
                        if (S.shiftHeld) {
                            /* Shift+pad: open clip for editing (focus + jump to
                             * Track View). It must NOT turn on a stopped clip
                             * that has notes — "off until I turn it on". So the
                             * actual launch fires only when playing (the engine
                             * can only show/edit the DSP's active clip while
                             * running — pollDSP re-syncs trackActiveClip each
                             * tick) or when the clip is empty (harmless). */
                            const isPlaying = S.trackClipPlaying[t] && isActiveClip;
                            const isWR      = S.trackWillRelaunch[t] && isActiveClip;
                            const isQueued  = S.trackQueuedClip[t] === clipIdx;
                            if (!isPlaying && !isWR && !isQueued) {
                                if (!S.playing) {
                                    const prevClip = S.trackActiveClip[t];
                                    S.trackActiveClip[t]  = clipIdx;
                                    /* Snap to page containing loop_start so
                                     * non-zero-start clips don't show OOB
                                     * region on initial select. */
                                    S.trackCurrentPage[t] = S.trackPadMode[t] === PAD_MODE_DRUM
                                        ? 0
                                        : Math.floor((S.clipLoopStart[t][clipIdx] | 0) / 16);
                                    refreshPerClipBankParams(t);
                                    if (S.trackPadMode[t] === PAD_MODE_DRUM && prevClip !== clipIdx) {
                                        S.pendingDrumResync      = 2;
                                        S.pendingDrumResyncTrack = t;
                                    }
                                }
                                if (S.playing || _clipIsEmpty(t, clipIdx))
                                    host_module_set_param('t' + t + '_launch_clip', String(clipIdx));
                            }
                            handoffRecordingToTrack(t);
                            _switchActiveTrack(t);
                            refreshPerClipBankParams(t);
                            S.sessionView = false;
                            invalidateLEDCache();
                            forceRedraw();
                        } else if (S.trackClipPlaying[t] && isActiveClip) {
                            handoffRecordingToTrack(t);
                            _switchActiveTrack(t);
                            refreshPerClipBankParams(t);
                            if (S.trackPendingPageStop[t]) {
                                /* Pending stop → cancel by re-launching */
                                host_module_set_param('t' + t + '_launch_clip', String(clipIdx));
                            } else {
                                /* Playing → arm stop at next page boundary */
                                host_module_set_param('t' + t + '_stop_at_end', '1');
                            }
                        } else if (S.trackWillRelaunch[t] && isActiveClip) {
                            /* Transport stopped, clip primed to restart → cancel */
                            handoffRecordingToTrack(t);
                            _switchActiveTrack(t);
                            refreshPerClipBankParams(t);
                            host_module_set_param('t' + t + '_deactivate', '1');
                        } else if (S.trackQueuedClip[t] === clipIdx) {
                            /* Queued to launch → cancel */
                            handoffRecordingToTrack(t);
                            _switchActiveTrack(t);
                            refreshPerClipBankParams(t);
                            host_module_set_param('t' + t + '_deactivate', '1');
                        } else {
                            /* Launch clip for this track */
                            handoffRecordingToTrack(t);
                            _switchActiveTrack(t);
                            if (!S.playing) {
                                const prevClip = S.trackActiveClip[t];
                                S.trackActiveClip[t]  = clipIdx;
                                S.trackCurrentPage[t] = 0;
                                if (S.trackPadMode[t] === PAD_MODE_DRUM && prevClip !== clipIdx) {
                                    S.pendingDrumResync      = 2;
                                    S.pendingDrumResyncTrack = t;
                                }
                            }
                            refreshPerClipBankParams(t);
                            host_module_set_param('t' + t + '_launch_clip', String(clipIdx));
                        }
                    }
                    break;
                }
            }
        } else {
            _onPadPressTrackView(status, d1, d2);
        }
}

function _jumpToMenuLabel(label) {
    openGlobalMenuAt(label);
}

/* Companion to the shift probe in ui_input_cc.mjs: does a STEP press reach the
 * module at all? The two together separate "the chord never arrived" from "the
 * chord arrived and the branch did not fire", which no screen or LED read can
 * distinguish — an injected step that lands but does nothing visible looks
 * identical to one that was never delivered. */
let _stepPressSeen = false;

function _doShiftStepCommon(idx) {
    if (!_stepPressSeen) {
        _stepPressSeen = true;
        console.log('dbx: STEP press reached the module (idx=' + idx +
                    ', shiftHeld=' + S.shiftHeld + ')');
    }
    if (idx === 0) {
        /* Shift+Step1: back to the project picker (the host's boot set-select
         * gate) — same visibility as the Shift+Step2 menu shortcut, same
         * save-then-drain sequencing as the menu's Projects... entry. */
        openProjectPadPicker();
    }
    else if (idx === 1) _jumpToMenuLabel('Global');
    /* Shift+Step3 (idx 2) was the second door into "edit this track's sound".
     * RETIRED 2026-07-27 — the gesture is Shift+Note/Session now. Two doors to
     * the same room is harder to hold in your head than one. */
    else if (idx === 4) {
        if (S.clockFollowOn) { S.bpmMoveInfo = true; forceRedraw(); }
        else openTapTempo();
    }
    else if (idx === 5) {
        S.metronomeOn = (S.metronomeOn === 1) ? 3 : 1;
        host_module_set_param('metro_on', String(S.metronomeOn));
        showActionPopup(['Off', 'Cnt-In', 'Play', 'Always'][S.metronomeOn]);
    }
    else if (idx === 6) _jumpToMenuLabel('Groove Amt');
    else if (idx === 8) _jumpToMenuLabel('Scale');
    /* NOTE: Shift+Step 13 is NOT a dAVEBOx shortcut — the Schwung host reserves it
     * (opens the Tools menu; the shim consumes it before the module sees it). Suspend
     * is via hold-Back or the "Suspend session" menu item. */
}

/* Loop+step gesture fire helpers — both the deferred fallback (length-only,
 * loop_start=0) and the active range gesture (loop_start=a*16, length=(b-a+1)*16)
 * route through the new atomic `*_loop_set` DSP keys so there is exactly one
 * DSP write path. Packed encoding mirrors seq8_set_param.c: ls<<16 | length. */
function _fireLoopWindowSet(track, ctx, startStep, lenSteps) {
    const packed = (startStep << 16) | (lenSteps & 0xFFFF);
    if (ctx === 0) {
        /* Melodic per-active-clip */
        const ac = effectiveClip(track);
        S.clipLength[track][ac]     = lenSteps;
        S.clipLoopStart[track][ac]  = startStep;
        S.clipLengthManuallySet[track][ac] = true;
        const startPage = startStep >> 4;
        const lastPage  = startPage + ((lenSteps + 15) >> 4) - 1;
        if (S.trackCurrentPage[track] < startPage) S.trackCurrentPage[track] = startPage;
        else if (S.trackCurrentPage[track] > lastPage) S.trackCurrentPage[track] = lastPage;
        host_module_set_param('t' + track + '_c' + ac + '_loop_set', String(packed));
        /* an Audio Loop clip: the DSP moves Start..End with the window */
        if (isSampledTrack(track) && !audioSliceMode(track)) auMarkStale(track, ac);
    } else if (ctx === 1) {
        /* Drum lane (active lane on this track) */
        const lane = S.activeDrumLane[track];
        S.drumLaneLength[track]    = lenSteps;
        S.drumLaneLoopStart[track] = startStep;
        S.drumLaneLengthManuallySet[track] = true;
        const startPage = startStep >> 4;
        const lastPage  = startPage + ((lenSteps + 15) >> 4) - 1;
        if (S.drumStepPage[track] < startPage) S.drumStepPage[track] = startPage;
        else if (S.drumStepPage[track] > lastPage) S.drumStepPage[track] = lastPage;
        host_module_set_param('t' + track + '_l' + lane + '_loop_set', String(packed));
    } else {
        /* ALL LANES: all 32 drum lanes of the active drum clip get the same window */
        S.drumLaneLength[track]    = lenSteps;
        S.drumLaneLoopStart[track] = startStep;
        S.drumLaneLengthManuallySet[track] = true;
        const startPage = startStep >> 4;
        const lastPage  = startPage + ((lenSteps + 15) >> 4) - 1;
        if (S.drumStepPage[track] < startPage) S.drumStepPage[track] = startPage;
        else if (S.drumStepPage[track] > lastPage) S.drumStepPage[track] = lastPage;
        S.pendingDrumResync = 2; S.pendingDrumResyncTrack = track;
        host_module_set_param('t' + track + '_all_lanes_loop_set', String(packed));
    }
}

/* PAGE COPY (hold Loop + Copy): the first page tapped is the source, every
 * later one a paste — sticky, as every copy is, until Copy or Loop is
 * released. Shift + Copy cuts: after the paste the source page is cleared and
 * the pasted page becomes the new source (as cutting a step or a clip). The
 * scope is the Loop gesture's — the clip, the active drum lane, or ALL LANES.
 * A paste past the end grows the clip, and one before
 * the loop start moves the start back (copyPage / clip_page_copy). */
function _pageCopyPress(idx) {
    const t   = S.activeTrack;
    const ctx = _loopGestureCtxFor(t);
    S.loopTapUnlatchTrack = -1;          /* a Loop tap that copied is not an unlatch */
    const where = ctx === 0 ? effectiveClip(t) : ctx === 1 ? S.activeDrumLane[t] : -1;
    const src = S.copySrc;
    if (!src) {
        if (!pageCopyOk(t, ctx, where, idx)) return;    /* an unlit page holds nothing to copy */
        S.copySrc = { kind: S.shiftHeld ? 'cut_page' : 'page', track: t, ctx: ctx, where: where, page: idx };
        showActionPopup(S.shiftHeld ? 'CUT' : 'COPIED');
        invalidateLEDCache();
        forceRedraw();
        return;
    }
    /* another kind of copy, or the scope moved under it: swallow */
    if (src.kind !== 'page' && src.kind !== 'cut_page') return;
    if (src.track !== t || src.ctx !== ctx || src.where !== where || idx === src.page) return;
    const w0  = ctx === 0 ? S.clipLength[t][where] | 0 : S.drumLaneLength[t] | 0;
    const len = copyPage(t, ctx, where, src.page, idx, src.kind === 'cut_page');
    if (src.kind === 'cut_page') S.copySrc = { kind: 'page', track: t, ctx: ctx, where: where, page: idx };
    if (len !== w0) showActionPopup('PASTED', len + ' steps');
    else showActionPopup('PASTED');
    invalidateLEDCache();
    forceRedraw();
}

/* Snapshot the gesture context at press-time so a later release fires in the
 * same context the user started in (immune to track/lane/bank flips). */
function _loopGestureCtxFor(track) {
    if (S.trackPadMode[track] !== PAD_MODE_DRUM) return 0;
    return S.activeBank === 7 ? 2 : 1;
}

/* Drop any partial Loop+step gesture, optionally firing the length-only
 * fallback if a B-tap never landed. Called on step release of the held
 * start page AND on Loop button release.
 *
 * Fallback semantics:
 *   loop_start == 0 → length = (a+1)*16, loop_start stays 0 (the original
 *                     pre-window single-tap behavior, preserved).
 *   loop_start > 0  → if a >= startPage: length = (a - startPage + 1)*16,
 *                     loop_start unchanged ("set END at page a, keep start").
 *                     if a < startPage: tap is below the window — re-anchor
 *                     by resetting to loop_start=0, length=(a+1)*16. */
export function _resolveLoopGesture(fireFallback) {
    const a = S.loopGestureStart;
    if (a < 0) return;
    const ctx   = S.loopGestureCtx;
    const trk   = S.loopGestureTrack;
    const clip  = S.loopGestureClip;
    const fired = S.loopGestureFired;
    S.loopGestureStart = -1;
    S.loopGestureFired = false;
    S.loopGestureTrack = -1;
    S.loopGestureClip  = -1;
    S.loopGestureLane  = -1;
    if (fired) { forceRedraw(); return; }
    if (fireFallback) {
        var currentLs, currentLen;
        if (ctx === 0) {
            currentLs  = S.clipLoopStart[trk][clip] | 0;
            currentLen = S.clipLength[trk][clip] | 0;
        } else {
            currentLs  = S.drumLaneLoopStart[trk] | 0;
            currentLen = S.drumLaneLength[trk] | 0;
        }
        const startPage = currentLs >> 4;
        let newLs, newLen;
        if (currentLs === 0 || a < startPage) {
            newLs  = 0;
            newLen = (a + 1) * 16;
        } else {
            newLs  = currentLs;
            newLen = (a - startPage + 1) * 16;
        }
        if (newLen === currentLen && currentLen === 32) {
            newLen = 16;
        }
        _fireLoopWindowSet(trk, ctx, newLs, newLen);
    }
    forceRedraw();
}

/* ── THE STEP-SLOT GRAMMAR (Josh, 2026-09-06) ────────────────────────────────
 * Every surface where the 16 steps are SLOTS now reads the same way:
 *
 *     plain step   RECALL, on the PRESS
 *     Shift+step   SAVE
 *     Delete+step  CLEAR      (already true, and what the rest follows)
 *
 * It replaced tap-vs-hold, and the reason is latency, not tidiness. Tap/hold
 * cannot commit on the press — it has to wait to learn which gesture it was —
 * so a recall could only fire on the RELEASE, and the work then started after
 * your finger left the button. Josh, on device: "recall on note on is a must."
 * A comfortable tap is 60-120 ms, so that wait was most of what a recall felt
 * like even after the capture itself came down to ~85 ms.
 *
 * Shift is free in each of these contexts for the same structural reason:
 * every one of them is entered under its own held modifier (Capture for the
 * snapshot layer, Mute for these), and that guard runs BEFORE session view's
 * generic `else if (S.shiftHeld)` — so Shift inside them was never spoken for.
 *
 * ⚠ This deliberately diverges from the tap/hold "mute-snapshot grammar" the
 * old comment named. Josh ruled the divergence away by moving the mute
 * snapshots too: "we should make the mute snapshot gestures match as well for
 * consistency." One grammar, or the exception teaches the wrong rule. */
function muteSnapSave(idx) {
    /* The EFFECTIVE drum mute: a lane that is not soloed while any lane is
     * soloed is silent, and a snapshot has to record what you HEAR, not the
     * two masks that produced it. */
    const drumEffMutes = [];
    for (let _t = 0; _t < NUM_TRACKS; _t++) {
        const mMask = S.drumLaneMute[_t];
        const sMask = S.drumLaneSolo[_t];
        let effMask = mMask;
        if (sMask) {
            let notSoloed = 0;
            for (let _l = 0; _l < DRUM_LANES; _l++) {
                if (!(sMask & (1 << _l))) notSoloed |= (1 << _l);
            }
            effMask = (mMask | notSoloed) >>> 0;
        }
        drumEffMutes.push(effMask >>> 0);
    }
    S.snapshots[idx] = { mute: S.trackMuted.slice(), solo: S.trackSoloed.slice(), drumEffMute: drumEffMutes };
    const mStr = S.trackMuted.map(function(m) { return m ? '1' : '0'; }).join(' ');
    const sStr = S.trackSoloed.map(function(s) { return s ? '1' : '0'; }).join(' ');
    host_module_set_param('snap_save', idx + ' ' + mStr + ' ' + sStr + ' ' + drumEffMutes.join(' '));
    showActionPopup('MUTE STATE', 'SAVED');
    S.stepSaveFlashStartTick = S.clockMs;
    S.stepSaveFlashEndTick   = S.clockMs + STEP_SAVE_FLASH_MS;
}
function perfPresetSave(idx) {
    S.perfSnapshots[idx] = S.perfModsToggled | S.perfModsHeld;
    showActionPopup('PERF PRESET', 'SAVED');
    S.stepSaveFlashStartTick = S.clockMs;
    S.stepSaveFlashEndTick   = S.clockMs + STEP_SAVE_FLASH_MS;
}
/* Perf recall is a TOGGLE: pressing the slot you are already on clears it.
 * That was true on the release and stays true on the press — the gesture moved,
 * the meaning did not. */
function perfPresetRecall(idx) {
    if (S.perfRecalledSlot === idx) {
        S.perfRecalledSlot = -1;
        S.perfModsToggled  = 0;
    } else {
        S.perfRecalledSlot = idx;
        S.perfModsToggled  = S.perfSnapshots[idx];
    }
    sendPerfMods();
}
function muteSnapRecall(idx) {
    if (S.snapshots[idx] === null || S.snapshots[idx] === undefined) return;
    const snap = S.snapshots[idx];
    for (let _t = 0; _t < NUM_TRACKS; _t++) {
        S.trackMuted[_t]  = snap.mute[_t];
        S.trackSoloed[_t] = snap.solo[_t];
        if (snap.drumEffMute) {
            S.drumLaneMute[_t] = snap.drumEffMute[_t];
            S.drumLaneSolo[_t] = 0;
        }
    }
    S.pendingDefaultSetParams.push({ key: 'snap_load', val: String(idx) });
}

/* ⚠⚠ THESE LIVE AT MODULE SCOPE, AND THAT IS THE POINT. They were first
 * written just above the step-RELEASE handler, which put them inside
 * _onPadRelease's body — hoisted only into that body, and therefore invisible
 * to _onStepButtons, which is what calls them. Every Mute+step and Loop+step
 * press would have thrown ReferenceError: both gestures dead, silently, with
 * the whole MIDI dispatch for that event abandoned.
 *
 * Nothing caught it. `node --check` parses a nested declaration happily, the
 * bundler is fine with it, and no JS test drives Mute+step or Loop+step — the
 * snapshot tests exercise the Capture layer, which uses properly imported
 * functions. It was found by review. Check the brace DEPTH of a new
 * declaration, not just that the file parses. */

export function _onStepButtons(d1, d2) {
    if (S.mergeNoticePending) return;   /* Live Merge notice is modal (Rec/Back only) */
    /* SELECT-BEFORE-LOAD: the step grid edits a clip, and there is no project
     * to edit yet. Shift+Step 1 (open Projects) is swallowed too — the picker
     * is already the session, and openProjectPadPicker TOGGLES, so letting it
     * through would CLOSE the picker the user is standing in. */
    if (S.awaitingProjectSelect) return;
    /* ⚠ NO co-run gate here any more (Josh, 2026-08-24). This swallowed EVERY
     * step press in co-run and mapped Step 3 to "exit" — which is why the step
     * row did nothing at all: no sequencing, no editing, one dead button. Both
     * halves are retired. MENU is the canonical exit and does the job alone, so
     * the affordance had nothing left to advertise; and steps are KEPT by the
     * co-run mask, so swallowing them here contradicted the mask. Steps
     * sequence in co-run exactly as they do outside it. */
    if (S.tapTempoOpen) return;
    const idx = d1 - 16;
    /* MOVE'S SETTINGS are on the screen (ui_corun.mjs): Shift+Step 2 closes
     * them — the same combo Move opens them with — and lands back in Project
     * Settings. Every other Shift+step would open a dAVEBOx screen hidden under
     * Move's, so it waits; plain steps keep sequencing, as in any co-run. */
    if (S.moveSettingsOpen && S.shiftHeld) {
        if (d2 > 0 && idx === 1) { exitMoveSettingsCoRun('menu'); forceRedraw(); }
        return;
    }
    /* THE SNAPSHOT LAYER, either view: the 16 steps are the 16 snapshots.
     * Delete+step clears, Shift+step saves, a bare press RECALLS — and it
     * recalls on the press rather than deferring to the release, which is the
     * whole point. See the grammar note above muteSnapSave. */
    if (devSnapOpen()) {
        if (S.deleteHeld) { devSnapClear(idx); forceRedraw(); return; }
        if (S.shiftHeld)  { devSnapSave(idx);  forceRedraw(); return; }
        devSnapRecall(idx);            /* on the PRESS — see the grammar note below */
        forceRedraw();
        return;
    }
    if (songOnStepPress(idx)) return;
    /* AUDIO, a Loop clip: the step buttons only show where the loop is
     * (Q7, Josh 2026-10-27: "just show playback") — holding or tapping one
     * does nothing. Shift and the other modifiers keep their shortcuts. */
    if (!S.sessionView && isSampledTrack(S.activeTrack) && !audioSliceMode(S.activeTrack) &&
            !S.shiftHeld && !S.deleteHeld && !S.copyHeld && !S.loopHeld && !S.muteHeld) return;
    /* Delete+step in session view: clear perf preset or mute snapshot slot immediately. */
    if (S.sessionView && S.deleteHeld) {
        if (S.loopHeld || S.perfViewLocked) {
            S.perfSnapshots[idx] = 0;
            if (S.perfRecalledSlot === idx) { S.perfRecalledSlot = -1; S.perfModsToggled = 0; sendPerfMods(); }
            showActionPopup('PERF PRESET', 'CLEARED');
        } else if (S.muteHeld) {
            S.snapshots[idx] = null;
            S.pendingDefaultSetParams.push({ key: 'snap_delete', val: String(idx) });
            showActionPopup('MUTE STATE', 'CLEARED');
        }
        forceRedraw();
        return;
    }
    /* Perf Mode: step buttons are preset snapshot slots — defer to release for
     * tap/hold decision. */
    if (S.sessionView && (S.loopHeld || S.perfViewLocked)) {
        if (S.shiftHeld) { perfPresetSave(idx); forceRedraw(); return; }
        perfPresetRecall(idx);
        forceRedraw();
        return;
    }
    if (S.sessionView) {
        /* Scene-bake picker active (set by Session-View Capture tap): step
         * press selects scene → straight to scene-bake confirm. */
        if (S.pendingSceneBakePicker) {
            /* Picking a CLIP: a scene step picks nothing (the pads do). */
            if (S.scenePickFor === 'resample_clip') return;
            S.pendingSceneBakePicker = false;
            if (S.scenePickFor === 'resample') { openResampleOptions(idx); return; }
            S.confirmBakeScene          = true;
            S.confirmBakeSceneWrapPhase = false;
            S.confirmBakeSceneCondPhase = false;
            S.confirmBakeSceneSel    = 1;
            S.confirmBakeSceneClip   = idx;
            S.screenDirty            = true;
            return;
        }
        /* Multi-track live merge placement: step press picks destination row. */
        if (S.pendingMergePlacement) {
            S.pendingMergePlacement = false;
            S.mergePlacing      = true;      /* show "Placing…" until DSP → IDLE */
            S.mergePlacingScene = true;
            S.pendingDefaultSetParams.push({ key: 'merge_place_row', val: String(idx) });
            S.screenDirty = true;
            return;
        }
        if (S.muteHeld) {
            /* All 16 step buttons are snapshot slots — same grammar as the
             * snapshot layer: Shift saves, a bare press recalls immediately. */
            if (S.shiftHeld) { muteSnapSave(idx); forceRedraw(); return; }
            muteSnapRecall(idx);
            forceRedraw();
            return;
        } else if (S.shiftHeld) {
            _doShiftStepCommon(idx);
            forceRedraw();
        } else if (!S.deleteHeld) {
            S.pendingDefaultSetParams.push({ key: 'launch_scene', val: String(idx) });
        }
        /* S.deleteHeld (non-mute/shift) in Session View: swallow */
    } else if (loopViewActive()) {
        if (S.recordArmed && !S.recordCountingIn) {
            /* Block length changes during active recording */
        } else if (S.copyHeld && !S.stepIntervalMode && S.loopGestureStart < 0) {
            /* Loop + Copy + step: PAGE copy. Never arms the length gesture,
             * so neither this step's release nor Loop's fires a length. */
            _pageCopyPress(idx);
        } else if (S.loopGestureStart < 0) {
            /* First press: arm the gesture. Defer the actual DSP write to
             * either a B-tap (range) or this step's release (length-only
             * fallback) so a single tap retains its existing semantics. */
            const t = S.activeTrack;
            S.loopGestureStart = idx;
            S.loopGestureFired = false;
            S.loopGestureCtx   = _loopGestureCtxFor(t);
            S.loopGestureTrack = t;
            S.loopGestureClip  = (S.loopGestureCtx === 0) ? effectiveClip(t) : -1;
            S.loopGestureLane  = (S.loopGestureCtx === 1) ? S.activeDrumLane[t] : -1;
            forceRedraw();
        } else if (idx !== S.loopGestureStart) {
            /* Second tap while holding start — fire the range. B<A swaps so
             * the window is always [min, max]. Multiple B taps re-fire (last
             * tap wins, allowing scrub without releasing the start page). */
            const a = Math.min(S.loopGestureStart, idx);
            const b = Math.max(S.loopGestureStart, idx);
            const startStep = a * 16;
            const lenSteps  = (b - a + 1) * 16;
            _fireLoopWindowSet(S.loopGestureTrack, S.loopGestureCtx, startStep, lenSteps);
            S.loopGestureFired = true;
            forceRedraw();
        }
        /* idx === loopGestureStart while held: ignore (same-page tap is a no-op) */
    } else if (S.copyHeld) {
        /* Copy + step button (Track View): step-to-step copy within active clip.
         * Shift held = CUT (paste then clear the source), mirroring the row/clip
         * Copy+Shift gesture. After a cut-paste the destination becomes the new
         * source, so the cut content can be pasted onto further steps. */
        const ac     = effectiveClip(S.activeTrack);
        /* A drum track pages with drumStepPage (Left/Right), not the melodic
         * page — the same choice Delete + step makes below. */
        const absIdx = (S.trackPadMode[S.activeTrack] === PAD_MODE_DRUM
            ? S.drumStepPage[S.activeTrack]
            : S.trackCurrentPage[S.activeTrack]) * 16 + idx;
        if (!S.copySrc) {
            S.copySrc = S.shiftHeld
                ? { kind: 'cut_step', absStep: absIdx }
                : { kind: 'step',     absStep: absIdx };
            if (S.shiftHeld) showActionPopup('CUT STEP');
            invalidateLEDCache();
        } else if (S.copySrc.kind === 'step') {
            if (S.copySrc.absStep !== absIdx) copyStep(S.activeTrack, ac, S.copySrc.absStep, absIdx);
            invalidateLEDCache();
            forceRedraw();
        } else if (S.copySrc.kind === 'cut_step') {
            if (S.copySrc.absStep !== absIdx) {
                cutStep(S.activeTrack, ac, S.copySrc.absStep, absIdx);
                S.copySrc = { kind: 'step', absStep: absIdx };   /* dst becomes new source */
            }
            invalidateLEDCache();
            forceRedraw();
        }
        /* other S.copySrc kinds: swallow — don't mix copy types */
    } else if (S.deleteHeld) {
        /* Delete + step button (Track View): clear all notes from that step,
         * and every parameter's automation LOCK at that step (spec §6.3) —
         * automation is per clip, not per bank. */
        /* ⚠ The automation lock clear goes AFTER the note clear that takes the
         * undo snapshot — see automationClearStep. */
        if (S.trackPadMode[S.activeTrack] === PAD_MODE_DRUM) {
            /* Drum mode: clear step in active lane */
            const t       = S.activeTrack;
            const lane    = S.activeDrumLane[t];
            const absStep = S.drumStepPage[t] * 16 + idx;
            noteUndoUnit(); S.undoSeqArpSnapshot = null;   /* the DSP snapshots it now (as clearStep, melodic) */
            host_module_set_param('t' + t + '_l' + lane + '_step_' + absStep + '_clear', '1');
            automationClearStep(t, effectiveClip(t), absStep);   /* the clear above is already sent */
            S.drumLaneSteps[t][lane][absStep] = '0';
            S.drumLaneHasNotes[t][lane] = S.drumLaneSteps[t][lane].some(c => c !== '0');
            forceRedraw();
        } else {
        const ac     = effectiveClip(S.activeTrack);
        const absIdx = S.trackCurrentPage[S.activeTrack] * 16 + idx;
        clearStep(S.activeTrack, ac, absIdx);
        automationClearStep(S.activeTrack, ac, absIdx, S.pendingDefaultSetParams);   /* behind it */
        forceRedraw();
        }
    } else if (S.shiftHeld) {
        /* Shift + Step shortcuts */
        _doShiftStepCommon(idx);
        const t      = S.activeTrack;
        const isDrum = S.trackPadMode[t] === PAD_MODE_DRUM;
        if (idx === 7) {
            /* Step 8 (Track View only): drum=cycle perform mode; melodic=cycle the pad layout */
            if (isDrum) {
                if (S.drumPerformMode[t] === 1) {
                    host_module_set_param('t' + t + '_drum_repeat_stop', '1');
                    S.drumRepeatHeldPad[t] = -1;
                    S.drumRepeatHeldPadsStack[t].length = 0;
                }
                if (S.drumPerformMode[t] === 2) {
                    S.drumRepeat2HeldLanes[t].clear();
                    S.drumRepeat2LatchedLanes[t].clear();
                    host_module_set_param('t' + t + '_drum_repeat2_stop', '1');
                }
                S.drumRepeatLatched[t] = false;
                setDrumPerformMode(t, (S.drumPerformMode[t] + 1) % 3);
                if (S.drumPerformMode[t] > 0) S.activeBank = 5;
                showModePopup('PERFORMANCE PADS',
                    ['Velocity', 'Repeat Play (Rpt1)', 'Repeat Set (Rpt2)'],
                    S.drumPerformMode[t]);
            } else {
                /* Scale → Chrom → Piano → Chord → Custom → Scale (a
                 * Conductor: Scale ↔ Chrom), through the PADMODE bank's one
                 * writer. Landing on Chord raises its explainer instead of
                 * the one-word popup. */
                const _list = padModesFor(t);
                const _i = _list.indexOf(padModeOf(t));
                setPadMode(t, _list[(_i + 1) % _list.length]);
                const _m = padModeOf(t);
                if (_m !== PM_CHORD)
                    showActionPopup(_m === PM_CUSTOM ? 'CUSTOM CHORDS' : _m === PM_PIANO ? 'PIANO' : _m === PM_CHROM ? 'CHROMATIC' : 'IN-SCALE');
            }
        } else if (idx === 9) {
            /* Step 10: toggle VelIn between Live and 100 */
            const curVel = S.trackVelOverride[t];
            const nextVel = curVel === 0 ? 100 : 0;
            applyTrackConfig(t, 'track_vel_override', nextVel);
        } else if (idx === 10 && !isDrum) {
            /* Step 11 (melodic): a TAP toggles LIVE ARP on the RELEASE; a HOLD
             * opens its settings (checkShiftStep11Hold, from the tick). The
             * press only starts the clock — the hold decides. */
            S.shiftStep11Tick = nowMs();
        } else if (idx === 14) {
            /* Step 15: double-and-fill: doubles the clip/drum-lane window. */
            doDoubleFill();
        } else if (idx === 15) {
            /* Step 16: set quantize to 100% */
            if (isDrum) {
                if (S.activeBank === 7) {
                    /* ALL LANES: quantize all drum lanes */
                    host_module_set_param('t' + t + '_drum_lanes_qnt', '100');
                    S.bankParams[t][7][3] = 100;
                    S.drumLaneQnt[t] = 100;
                    S.bankParams[t][1][2] = 100;
                } else {
                    const lane = S.activeDrumLane[t];
                    host_module_set_param('t' + t + '_l' + lane + '_pfx_set', 'quantize 100');
                    S.drumLaneQnt[t] = 100;
                    S.bankParams[t][1][2] = 100;
                }
            } else {
                host_module_set_param('t' + t + '_quantize', '100');
            }
            if (!isDrum) S.bankParams[t][1][3] = 100;  /* K4 = Qnt (melodic NOTE FX) */
            showActionPopup('QUANT 100%');
        }
        forceRedraw();
    } else if (!S.shiftHeld && S.autoCycle && S.autoCycle.t === S.activeTrack) {
        /* ⭐ AN AUTOMATION HOLD (Josh, 2026-09-24): while a lane is selected on
         * the AUTOMATION bank the step buttons are ITS cycle, so a press holds
         * that step of the lane — and never toggles, creates or clears a note
         * (the notes are not even shown). The held step is in the lane's own
         * steps (automationStepTicks), which is what a lock is written in. A
         * press outside the cycle (a dark step) does nothing. */
        const cy = S.autoCycle;
        const absStep = ((cy.off >> 4) + cy.page) * 16 + idx;
        S.stepBtnPressedTick[idx] = nowMs();
        if (S.heldStep < 0 && absStep >= cy.off && absStep < cy.off + cy.len) {
            S.heldStepBtn   = idx;
            S.stepHoldCkpt  = false;
            S.heldStep      = absStep;
            S.heldStepAuto  = true;
            S.heldExtend    = null;
            S.heldWrite     = { type: 1 };       /* every hold starts as a PUNCH */
            S.stepWasEmpty  = true;              /* nothing for the tick to read */
            S.heldStepNotes = [];
            S.drumHeldReadPending = false;
            /* Any step of the lane jumps to where the parameter is edited
             * for as long as it is held — a point to change, or a new one. */
            autoHoldJumpBegin(absStep);
            forceRedraw();
        } else if (S.heldStepAuto && S.heldStep >= 0 && idx !== S.heldStepBtn &&
                   absStep !== S.heldStep && absStep >= cy.off && absStep < cy.off + cy.len) {
            /* EXTEND: a later step of the lane, pressed while one is held,
             * carries the held step's value through it — the note-length
             * gesture's twin (an earlier step wraps round the cycle). Any
             * page: the arrows page the lane while the step stays down. */
            S.stepBtnPressedTick[idx] = -1;
            automationExtendPress(cy.t, cy.c, cy.target, absStep, cy.off, cy.len, cy.tps);
            forceRedraw();
        }
    } else if (!S.shiftHeld && S.trackPadMode[S.activeTrack] === PAD_MODE_DRUM && S.activeBank !== 6) {
        /* Drum mode: tap toggles hit; hold enters step edit (Leng/Vel).
         * Press records time and state; toggle/clear deferred to release. */
        const t       = S.activeTrack;
        const lane    = S.activeDrumLane[t];
        const absStep = S.drumStepPage[t] * 16 + idx;
        S.stepBtnPressedTick[idx] = nowMs();
        if (S.heldStep < 0) {
            S.heldStepBtn = idx;
            S.stepHoldCkpt = false;
            S.heldStepAuto = false;
            S.heldLockLast = null;
            S.heldExtend   = null;
            S.heldWrite    = { type: 1 };        /* every hold starts as a PUNCH */
            S.heldStep    = absStep;
            const cur   = S.drumLaneSteps[t][lane][absStep];
            if (cur !== '0') {
                S.stepWasEmpty  = false;
                S.heldStepNotes = [S.drumLaneNote[t][lane]];
                /* Press runs in MIDI context where get_param returns null —
                 * reading vel/gate/etc. here silently yielded the defaults
                 * (vel=100) and the confirm-at-release write then clobbered
                 * the step's real velocity (audit js-input-2). Defer the real
                 * read to the tick hold-threshold block (mirrors melodic);
                 * these are placeholders until it runs. */
                S.drumHeldReadPending = true;
                S.stepEditVel   = 100;
                S.stepEditGate  = S.drumLaneTPS[t] || 24;
                S.stepEditNudge = 0;
                S.stepEditIter  = 0;
                S.stepEditRand  = 0;
                S.stepEditRatch = 0;
            } else {
                S.stepWasEmpty  = true;
                S.drumHeldReadPending = false;
                S.heldStepNotes = [];
                S.stepEditVel   = stepEntryVelocity(t, -1, true);
                S.stepEditGate  = S.drumLaneTPS[t] || 24;
                S.stepEditNudge = 0;
                S.stepEditIter  = 0;
                S.stepEditRand  = 0;
                S.stepEditRatch = 0;
            }
            forceRedraw();
        } else if (automationExtendFromLock(t, S.drumStepPage[t] * 16 + idx,
                                            S.drumLaneLoopStart[t] | 0, S.drumLaneLength[t])) {
            /* The hold's last gesture was a lock: the later step extends it. */
            S.stepBtnPressedTick[idx] = -1;
            S.stepBtnPressedTick[S.heldStepBtn] = -1;
            S.stepWasHeld = true;
            forceRedraw();
        } else if (S.stepBtnPressedTick[S.heldStepBtn] >= 0) {
            /* Primary still in tap window: multi-toggle this step immediately */
            const absStep2 = S.drumStepPage[t] * 16 + idx;
            const cur2     = S.drumLaneSteps[t][lane][absStep2];
            if (cur2 !== '1') {
                host_module_set_param('t' + t + '_l' + lane + '_step_' + absStep2 + '_toggle', String(stepEntryVelocity(t, -1, true)));
                S.drumLaneSteps[t][lane][absStep2] = '1';
                S.drumLaneHasNotes[t][lane] = true;
            } else {
                host_module_set_param('t' + t + '_l' + lane + '_step_' + absStep2 + '_clear', '1');
                S.drumLaneSteps[t][lane][absStep2] = '0';
                S.drumLaneHasNotes[t][lane] = S.drumLaneSteps[t][lane].some(c => c !== '0');
            }
            S.stepBtnPressedTick[idx] = -1;
            forceRedraw();
        } else if (S.heldStepNotes.length > 0) {
            /* Primary in step edit (past tap threshold): tap sets gate span */
            S.stepBtnPressedTick[S.heldStepBtn] = -1;
            S.stepWasHeld = true;
            const tappedStep = S.drumStepPage[t] * 16 + idx;
            if (tappedStep !== S.heldStep) {
                const len     = S.drumLaneLength[t];
                const tps     = S.drumLaneTPS[t] || 24;
                /* Extend THROUGH the tapped step: gate spans up to the start
                 * of (tappedStep + 1), not just up to tappedStep. */
                const dist    = tappedStep > S.heldStep
                    ? tappedStep - S.heldStep + 1
                    : len - S.heldStep + tappedStep + 1;
                const newGate = Math.max(1, Math.min(dist * tps, 65535));
                stepHoldCheckpoint(t);
                host_module_set_param('t' + t + '_l' + lane + '_step_' + S.heldStep + '_gate', String(newGate));
                S.stepEditGate = newGate;
                forceRedraw();
            }
        }
    } else if (!S.shiftHeld) {
        /* Record press time for tap detection on release.
         * Enter step edit immediately — tap vs hold decided on release. */
        S.stepBtnPressedTick[idx] = nowMs();
        if (S.heldStep < 0) {
            const ac_p   = effectiveClip(S.activeTrack);
            const absP   = S.trackCurrentPage[S.activeTrack] * 16 + idx;
            S.heldStepBtn  = idx;
            S.stepHoldCkpt = false;
            S.heldStepAuto = false;
            S.heldLockLast = null;
            S.heldExtend   = null;
            S.heldWrite    = { type: 1 };        /* every hold starts as a PUNCH */
            S.heldStep     = absP;
            const pref_p = 't' + S.activeTrack + '_c' + ac_p + '_step_' + absP;
            /* get_param returns null in MIDI context — use clipSteps mirror to detect
             * truly empty (0) vs has-data (1=active, 2=inactive). Notes/vel/gate
             * are deferred to hold threshold where get_param works. */
            const _stepState = S.clipSteps[S.activeTrack][ac_p][absP];
            if (_stepState === 0) {
                S.stepWasEmpty  = true;
                S.heldStepNotes = [];
                S.stepEditVel   = 100;
                S.stepEditGate  = 12;
                S.stepEditNudge = 0;
                S.stepEditIter  = 0;
                S.stepEditRand  = 0;
                S.stepEditRatch = 0;
            } else {
                S.stepWasEmpty  = false;
                S.heldStepNotes = [];   /* populated at hold threshold from tick context */
                S.stepEditVel   = 100;
                S.stepEditGate  = 12;
                S.stepEditNudge = 0;
                S.stepEditIter  = 0;
                S.stepEditRand  = 0;
                S.stepEditRatch = 0;
            }
            /* Chord-first: pads were held before this step was pressed.
             * Store full context now — tick() may run after heldStep is cleared on quick release. */
            if (S.liveActiveNotes.size > 0 &&
                    S.trackPadMode[S.activeTrack] !== PAD_MODE_DRUM) {
                S.pendingChordToStep  = {
                    t:       S.activeTrack,
                    ac:      ac_p,
                    step:    absP,
                    wasEmpty: _stepState === 0,
                    pitches: [...S.liveActiveNotes].sort(function(a, b) { return a - b; }),
                    vel:     stepEntryVelocity(S.activeTrack, effectiveVelocity(S.lastPadVelocity), false)
                };
                S.stepBtnPressedTick[idx] = -1;   /* bypass tap-toggle on release */
                S.stepWasHeld = true;
            }
            forceRedraw();
        } else if (S.activeBank !== 6 &&
                   automationExtendFromLock(S.activeTrack, S.trackCurrentPage[S.activeTrack] * 16 + idx,
                                            S.clipLoopStart[S.activeTrack][effectiveClip(S.activeTrack)] | 0,
                                            S.clipLength[S.activeTrack][effectiveClip(S.activeTrack)])) {
            /* The hold's last gesture was a lock: the later step extends it. */
            S.stepBtnPressedTick[idx] = -1;
            S.stepBtnPressedTick[S.heldStepBtn] = -1;
            S.stepWasHeld = true;
            forceRedraw();
        } else if (S.stepBtnPressedTick[S.heldStepBtn] >= 0 && S.activeBank !== 6) {
            /* Primary still in tap window: multi-toggle this step immediately.
             * Use S.clipSteps for state — get_param is unreliable from onMidiMessage context. */
            const ac_mp    = effectiveClip(S.activeTrack);
            const absStep2 = S.trackCurrentPage[S.activeTrack] * 16 + idx;
            const pref_mp  = 't' + S.activeTrack + '_c' + ac_mp + '_step_' + absStep2;
            const state_mp = S.clipSteps[S.activeTrack][ac_mp][absStep2]; // 0=empty, 1=active, 2=inactive-with-notes
            if (state_mp === 0) {
                const assignNote3 = S.lastPlayedNote >= 0 ? S.lastPlayedNote : -1;
                if (assignNote3 >= 0) {
                    host_module_set_param(pref_mp + '_toggle', assignNote3 + ' ' + stepEntryVelocity(S.activeTrack, -1, false));
                    S.clipSteps[S.activeTrack][ac_mp][absStep2] = 1;
                    S.clipNonEmpty[S.activeTrack][ac_mp] = true;
                    refreshSeqNotesIfCurrent(S.activeTrack, ac_mp, absStep2);
                }
            } else if (state_mp === 1) {
                host_module_set_param(pref_mp, '0');
                S.clipSteps[S.activeTrack][ac_mp][absStep2] = 2;
                if (S.clipNonEmpty[S.activeTrack][ac_mp]) S.clipNonEmpty[S.activeTrack][ac_mp] = clipHasContent(S.activeTrack, ac_mp);
                refreshSeqNotesIfCurrent(S.activeTrack, ac_mp, absStep2);
            } else {
                host_module_set_param(pref_mp, '1');
                S.clipSteps[S.activeTrack][ac_mp][absStep2] = 1;
                S.clipNonEmpty[S.activeTrack][ac_mp] = true;
                refreshSeqNotesIfCurrent(S.activeTrack, ac_mp, absStep2);
            }
            S.stepBtnPressedTick[idx] = -1;
            forceRedraw();
        } else if (S.heldStepNotes.length > 0 && S.activeBank !== 6) {
            /* Primary in step edit (past tap threshold): tap sets gate span.
             * Clear S.heldStepBtn press-tick so the first step's release doesn't also tap-toggle. */
            S.stepBtnPressedTick[S.heldStepBtn] = -1;
            S.stepWasHeld = true;
            const ac_tap     = effectiveClip(S.activeTrack);
            const tappedStep = S.trackCurrentPage[S.activeTrack] * 16 + idx;
            if (tappedStep !== S.heldStep) {
                const len     = S.clipLength[S.activeTrack][ac_tap];
                const tps     = S.clipTPS[S.activeTrack][ac_tap] || 24;
                /* Extend THROUGH the tapped step; shrink if already at that span.
                 * A song section's own clip does not wrap: the section ends at its
                 * last step, and only the Length knob goes past it. */
                const dist    = tappedStep > S.heldStep
                    ? tappedStep - S.heldStep + 1
                    : ac_tap >= 17 ? len - S.heldStep
                    : len - S.heldStep + tappedStep + 1;
                const spanGate = dist * tps;
                const newGate = Math.max(1, Math.min(
                    S.stepEditGate >= spanGate ? (dist - 1) * tps : spanGate, 65535));
                stepHoldCheckpoint(S.activeTrack);
                host_module_set_param('t' + S.activeTrack + '_c' + ac_tap + '_step_' + S.heldStep + '_gate', String(newGate));
                S.stepEditGate = newGate;
                forceRedraw();
            }
        }
    }
}

/* LIVE ARP on/off with its last style — Shift + Step 11's tap. */
export function toggleLiveArp(t) {
    const curStyle = S.bankParams[t][5][0] | 0;
    const nextStyle = curStyle !== 0 ? 0 : S.lastTarpStyle[t];
    S.bankParams[t][5][0] = nextStyle;
    applyBankParam(t, 5, 0, nextStyle);
}

export function _onPadRelease(status, d1, d2) {
    /* a Slice pad let go: no longer white (ui_leds) */
    if (d1 >= TRACK_PAD_BASE && d1 < TRACK_PAD_BASE + 32 && S.auPadDown[d1 - TRACK_PAD_BASE]) {
        S.auPadDown[d1 - TRACK_PAD_BASE] = false; S.ledsDirtyAudio = true;
    }
    if (S.projectPadPicker && d1 >= 68 && d1 <= 99) return;
    if (S.mergeNoticePending) return;   /* Live Merge notice is modal (Rec/Back only) */
    if (S.tapTempoOpen && d1 >= 68 && d1 <= 99) return;
    if (songOnPadRelease(d1)) return;
    if (d1 >= 16 && d1 <= 31 && songOnStepRelease(d1 - 16)) return;
    /* Co-run drum hold release: if the hold-threshold inject fired, send note-off
     * to close the held note in Move firmware. Always clear hold state on any
     * release of the tracked pad, even if the threshold hadn't fired yet.
     * Per-pad Set (not a scalar) so releasing one held drum pad doesn't clobber
     * or drop the note-off for a second, still-held pad (js-input-1). */
    if (S.moveCoRunTrack >= 0 && S.moveCoRunDrumHeld.has(d1)) {
        move_midi_inject_to_move([0x08, 0x80, d1, 0]);    /* plain pad off (no Shift was sent) */
        S.moveCoRunDrumHeld.delete(d1);
    }
    /* Step buttons (notes 16-31): if a Loop+step gesture is in flight and
     * the released step is the held start, resolve the gesture — fire the
     * length-only fallback when no B-tap landed, or just clear state when
     * the range already fired on the B-tap. */
    if (d1 >= 16 && d1 <= 31 && S.loopGestureStart >= 0) {
        const idx = d1 - 16;
        if (idx === S.loopGestureStart) _resolveLoopGesture(true);
        return;
    }
    /* Swallow pad releases while SEQ ARP step-level editor is open. */
    if (!S.sessionView && S.activeBank === 4 && S.knobTouched === 4 &&
            (S.bankParams[S.activeTrack][4][4] | 0) !== 0 &&
            d1 >= 68 && d1 <= 99) {
        const _pi = d1 - TRACK_PAD_BASE;
        if (_pi >= 0 && _pi < 32 && padPitch[_pi] >= 0) {
            liveSendNote(S.activeTrack, 0x80, padPitch[_pi], 0);
            S.liveActiveNotes.delete(padPitch[_pi]);
            padPitch[_pi] = -1;
        }
        return;
    }
    /* Swallow pad releases while TRACK ARP step-level editor is open. */
    if (!S.sessionView && S.activeBank === 5 && S.knobTouched === 4 &&
            (S.bankParams[S.activeTrack][5][4] | 0) !== 0 &&
            d1 >= 68 && d1 <= 99) {
        const _pi = d1 - TRACK_PAD_BASE;
        if (_pi >= 0 && _pi < 32 && padPitch[_pi] >= 0) {
            liveSendNote(S.activeTrack, 0x80, padPitch[_pi], 0);
            S.liveActiveNotes.delete(padPitch[_pi]);
            padPitch[_pi] = -1;
        }
        return;
    }
    /* Perf Mode pad release: handle R0 rate pad pop + mod pad release. */
    if (S.sessionView && (S.loopHeld || S.perfViewLocked) && d1 >= 68 && d1 <= 99) {
        if (d1 >= 68 && d1 <= 75) {
            const subIdx = d1 - 68;
            if (subIdx === 7) {
                /* Latch release: toggle latch mode (mod pads momentary vs sticky). */
                S.perfLatchMode = !S.perfLatchMode;
            } else if (subIdx === 5) {
                /* Hold pad release: drop momentary state + stop all loops it was holding */
                if (S.perfHoldPadHeld) {
                    S.perfHoldPadHeld = false;
                    if (S.perfStack.length > 0) {
                        S.perfStack = [];
                        host_module_set_param('looper_stop', '1');
                    }
                }
            } else if (subIdx < 5) {
                /* Rate pad release: pop from stack — unless sticky-held or hold-pad held */
                if (!S.perfStickyLengths.has(subIdx) && !S.perfHoldPadHeld) {
                    const sIdx = S.perfStack.findIndex(function(e) { return e.idx === subIdx; });
                    if (sIdx >= 0) {
                        S.perfStack.splice(sIdx, 1);
                        if (S.perfStack.length === 0) {
                            host_module_set_param('looper_stop', '1');
                        } else {
                            const top = S.perfStack[S.perfStack.length - 1];
                            host_module_set_param('looper_arm', String(top.ticks));
                        }
                    }
                }
            }
        } else {
            /* Modifier pad release: clear momentary held bit */
            const modIdx = PERF_MOD_PAD_MAP[d1];
            if (modIdx !== undefined) {
                S.perfModsHeld &= ~(1 << modIdx);
                sendPerfMods();
            }
        }
        forceRedraw();
        return;
    }
    /* Step button release: tap-toggle if within threshold, always exit step edit */
    if (d1 >= 16 && d1 <= 31) {
        const btn = d1 - 16;
        /* Shift + Step 11 let go before the hold fired: the TAP — toggle LIVE
         * ARP. Read off the recorded press, not S.shiftHeld (Shift may be up). */
        if (btn === 10 && S.shiftStep11Tick >= 0) {
            S.shiftStep11Tick = -1;
            /* not on an Audio track: it has no LIVE ARP (Josh, 2026-11-20) */
            if (!S.sessionView && S.trackPadMode[S.activeTrack] !== PAD_MODE_DRUM &&
                    S.trackPadMode[S.activeTrack] !== PAD_MODE_AUDIO) toggleLiveArp(S.activeTrack);
            forceRedraw();
            return;
        }
        /* ⭐ NOTHING defers to the release any more. All three step-slot
         * surfaces — the snapshot layer, the mute states and the perf presets —
         * commit on the PRESS (see the grammar note above), so the
         * sessionStepHeld / sessionStepHeldCtx deferral this block used to
         * service has no writer left. Removing the reader with it, rather than
         * leaving a branch that can never be taken. */
        if (btn === S.heldStepBtn) {
            if (S.heldStepAuto) {
                /* An automation hold: nothing to commit on release — no note
                 * toggles, clears or reassigns — and a jump comes back. */
                S.stepBtnPressedTick[btn] = -1;
                autoHoldJumpEnd();
            } else if (S.trackPadMode[S.activeTrack] === PAD_MODE_DRUM && S.activeBank !== 6) {
                /* Drum step release: tap toggles, hold-release exits + vel confirm */
                const t    = S.activeTrack;
                const lane = S.activeDrumLane[t];
                let drumStepCleared = false;
                if (S.stepBtnPressedTick[btn] >= 0) {
                    S.stepBtnPressedTick[btn] = -1;
                    if (S.stepWasEmpty) {
                        /* Empty step tapped: assign now with current velocity */
                        const _writeVel = stepEntryVelocity(t, -1, true);
                        S.stepEditVel = _writeVel;
                        host_module_set_param('t' + t + '_l' + lane + '_step_' + S.heldStep + '_toggle', String(_writeVel));
                        S.drumLaneSteps[t][lane][S.heldStep] = '1';
                        S.drumLaneHasNotes[t][lane] = true;
                    } else {
                        /* Occupied step tapped: clear it */
                        host_module_set_param('t' + t + '_l' + lane + '_step_' + S.heldStep + '_clear', '1');
                        S.drumLaneSteps[t][lane][S.heldStep] = '0';
                        S.drumLaneHasNotes[t][lane] = S.drumLaneSteps[t][lane].some(c => c !== '0');
                        drumStepCleared = true;
                    }
                    const ac = S.trackActiveClip[t];
                    const hcRaw = host_module_get_param('t' + t + '_c' + ac + '_drum_has_content');
                    S.drumClipNonEmpty[t][ac] = hcRaw === '1';
                }
                /* Hold release: reassign to adjacent step if nudge crossed midpoint */
                let drumDidReassign = false;
                if (S.stepWasHeld && S.heldStepNotes.length > 0) {
                    const _tpsMid = Math.floor((S.drumLaneTPS[t] || 24) / 2);
                    let dstStep = -1;
                    if (S.stepEditNudge >= _tpsMid)
                        dstStep = (S.heldStep + 1) % S.drumLaneLength[t];
                    else if (S.stepEditNudge < -_tpsMid)
                        dstStep = (S.heldStep - 1 + S.drumLaneLength[t]) % S.drumLaneLength[t];
                    if (dstStep >= 0) {
                        host_module_set_param('t' + t + '_l' + lane + '_step_' + S.heldStep + '_reassign', String(dstStep));
                        S.drumLaneSteps[t][lane][S.heldStep] = '0';
                        S.pendingDrumLaneResync      = 3;
                        S.pendingDrumLaneResyncTrack = t;
                        S.pendingDrumLaneResyncLane  = lane;
                        drumDidReassign = true;
                    }
                }
                /* Confirm vel at release — ensures it sticks even if mid-hold send was
                 * coalesced. Skipped while drumHeldReadPending: the real velocity was
                 * never read (released before the tick hold-threshold block ran), so
                 * S.stepEditVel is still the placeholder — writing it would clobber
                 * the step's stored velocity (audit js-input-2). */
                if (!drumStepCleared && !drumDidReassign && S.heldStepNotes.length > 0 &&
                        !S.drumHeldReadPending) {
                    host_module_set_param('t' + t + '_l' + lane + '_step_' + S.heldStep + '_vel', String(S.stepEditVel));
                }
                S.drumHeldReadPending = false;
            } else {
            if (S.stepBtnPressedTick[btn] >= 0 && S.activeBank !== 6) {
                /* Quick release within threshold — commit as tap toggle */
                const ac_t   = effectiveClip(S.activeTrack);
                const absIdx = S.heldStep;
                S.stepBtnPressedTick[btn] = -1;
                if (S.stepWasEmpty) {
                    /* Tap on empty step: assign lastPlayedNote now */
                    if (S.lastPlayedNote >= 0) {
                        const assignNote_t = S.lastPlayedNote;
                        const assignVel_t  = stepEntryVelocity(S.activeTrack, -1, false);
                        host_module_set_param('t' + S.activeTrack + '_c' + ac_t + '_step_' + absIdx + '_toggle', assignNote_t + ' ' + assignVel_t);
                        S.clipSteps[S.activeTrack][ac_t][absIdx] = 1;
                        S.clipNonEmpty[S.activeTrack][ac_t] = true;
                        refreshSeqNotesIfCurrent(S.activeTrack, ac_t, absIdx);
                    } else {
                        S.noNoteFlashEndTick = nowMs() + NO_NOTE_FLASH_MS;
                        S.screenDirty = true;
                    }
                } else {
                    /* Step had data — tap clears it entirely */
                    clearStep(S.activeTrack, ac_t, absIdx);
                    refreshSeqNotesIfCurrent(S.activeTrack, ac_t, absIdx);
                }
            }
            /* On long-hold release: if nudge moved notes past the step midpoint,
             * reassign them to the adjacent step slot so it's editable from there. */
            if (S.stepWasHeld && S.heldStep >= 0 && S.heldStepNotes.length > 0 && S.activeBank !== 6) {
                const ac_ra = effectiveClip(S.activeTrack);
                const lenRa = S.clipLength[S.activeTrack][ac_ra];
                let dstStep = -1;
                if (S.stepEditNudge >= 12)
                    dstStep = (S.heldStep + 1) % lenRa;
                else if (S.stepEditNudge <= -13)
                    dstStep = (S.heldStep - 1 + lenRa) % lenRa;
                if (dstStep >= 0) {
                    host_module_set_param('t' + S.activeTrack + '_c' + ac_ra + '_step_' + S.heldStep + '_reassign', String(dstStep));
                    S.clipSteps[S.activeTrack][ac_ra][S.heldStep] = 0;
                }
                /* Always re-read after hold release: poll may have set a neighbor lit */
                S.pendingStepsReread = 2;
                S.pendingStepsRereadTrack = S.activeTrack;
                S.pendingStepsRereadClip  = ac_ra;
            }
            } /* end melodic branch */
            /* Always exit step edit on release of the held button */
            S.heldStepBtn   = -1;
            S.stepReveal    = false;
            S.heldStepAuto  = false;
            S.heldStep      = -1;
            S.heldStepNotes = [];
            S.stepWasEmpty  = false;
            S.stepWasHeld   = false;
            forceRedraw();
        }
    }
    if (d1 >= TRACK_PAD_BASE && d1 < TRACK_PAD_BASE + 32) {
        const padIdx = d1 - TRACK_PAD_BASE;
        const t = S.activeTrack;
        /* Repeat mode: swallow all right-grid (col 4-7) releases; stop or resume prior rate */
        if (S.trackPadMode[t] === PAD_MODE_DRUM && S.drumPerformMode[t] === 1 &&
                (padIdx % 8) >= 4) {
            if (S.drumRepeatHeldPad[t] === padIdx && !S.drumRepeatLatched[t]) {
                const _prev = S.drumRepeatHeldPadsStack[t].length > 0
                    ? S.drumRepeatHeldPadsStack[t].pop() : null;
                if (_prev) {
                    /* Resume the previously held rate pad */
                    S.drumRepeatHeldPad[t] = _prev.padIdx;
                    host_module_set_param('t' + t + '_drum_repeat_start',
                        S.activeDrumLane[t] + ' ' + _prev.rateIdx + ' ' + _prev.vel);
                } else {
                    S.drumRepeatHeldPad[t] = -1;
                    host_module_set_param('t' + t + '_drum_repeat_stop', '1');
                }
            } else if (S.drumRepeatHeldPad[t] !== padIdx) {
                /* A queued-but-not-yet-active pad released — remove from stack */
                const _si = S.drumRepeatHeldPadsStack[t].findIndex(e => e.padIdx === padIdx);
                if (_si >= 0) S.drumRepeatHeldPadsStack[t].splice(_si, 1);
            }
            S.screenDirty = true;
            return;
        }
        /* Rpt2 mode: lane pad release — stop only if not latched */
        if (S.trackPadMode[t] === PAD_MODE_DRUM && S.drumPerformMode[t] === 2 &&
                (padIdx % 8) < 4) {
            const lane = drumPadToLane(padIdx);
            if (lane >= 0 && lane < DRUM_LANES && S.drumRepeat2HeldLanes[t].has(lane)) {
                S.drumRepeat2HeldLanes[t].delete(lane);
                if (!S.drumRepeat2LatchedLanes[t].has(lane)) {
                    host_module_set_param('t' + t + '_drum_repeat2_lane_off', String(lane));
                }
                S.screenDirty = true;
            }
            return;
        }
        /* Rpt2 mode: swallow all right-grid releases */
        if (S.trackPadMode[t] === PAD_MODE_DRUM && S.drumPerformMode[t] === 2 &&
                (padIdx % 8) >= 4) {
            S.screenDirty = true;
            return;
        }
        /* A held chord slot releases through the chord books even if the
         * track or the layout changed under the finger. */
        if (padIdx < 8 && chordPadHeld(padIdx)) { _chordPadRelease(padIdx, true); return; }
        if (padIdx < 16 && !S.sessionView && chordLayoutOn(S.activeTrack) && _chordPadRelease(padIdx)) return;
        /* A Custom-layout chord pad that booked nothing (a clear, a step
         * entry) has nothing to release. */
        if (padIdx < 8 && !S.sessionView && padPitch[padIdx] < 0 && customLayoutOn(S.activeTrack)) return;
        const pitch = padPitch[padIdx] >= 0 ? padPitch[padIdx] : S.padNoteMap[padIdx];
        if (pitch === 0xFF) return; /* OOB pad — press was skipped, nothing to release */
        /* A strum pad re-strikes a note a held chord slot also holds; that
         * note stays held (and sounding) until the slot lets go too. */
        if (!_pitchHeldElsewhere(pitch, padIdx)) S.liveActiveNotes.delete(pitch);
        if (S.pendingPrerollNote !== null) {
            const _prRelPitch = S.pendingPrerollNote.laneNote;
            if (_prRelPitch === pitch)
                S.pendingPrerollNote.releasedAtMs = nowMs();
        }
        padPitch[padIdx] = -1;
        if (!S.sessionView) {
            const t = S.activeTrack;
            if (S.trackPadMode[t] === PAD_MODE_DRUM &&
                    (nowMs() - padPressTick[padIdx]) < DRUM_TAP_MS)
                pendingDrumNoteOffs[t].push(pitch);
            else
                liveSendNote(t, 0x80, pitch, 0);
        }
        padPressTick[padIdx] = -1;
        /* STEP RECORD: the last release commits the chord and advances. */
        /* A pitch another held pad still holds keeps sounding (the engine
         * ends it with the LAST holder), so it keeps recording too. */
        const _stillHeld = S.trackPadMode[S.activeTrack] !== PAD_MODE_DRUM && _pitchHeldElsewhere(pitch, padIdx);
        if (S.stepRecActive && !S.sessionView && !_stillHeld &&
                S.trackPadMode[S.activeTrack] !== PAD_MODE_DRUM)
            stepRecPadRelease(pitch);
        if (S.recordArmed && !_stillHeld) {
            const _t = S.activeTrack;
            if (S.trackPadMode[_t] === PAD_MODE_DRUM) {
                if (_t === S.recordArmedTrack)
                    _drumRecNoteOffs.push({ track: _t, laneNote: pitch });
            } else {
                recordNoteOff(pitch);
            }
        }
    }
}

/* Pad pressure (poly aftertouch). On drum tracks: routes continuous pressure to
 * the held drum-repeat pad's velocity (Rpt1) or the held repeat lanes (Rpt2). On
 * melodic tracks: forwards pad pressure as aftertouch to the track output per the
 * track's AftTch mode (Off/Poly/Channel). Called from the top of
 * _onMidiInternalImpl, before isNoiseMessage would drop the 0xA0. */
export function _onPadAftertouch(d1, d2) {
    if (S.mergeNoticePending) return;   /* Live Merge notice is modal (Rec/Back only) */
    const t      = S.activeTrack;
    const padIdx = d1 - TRACK_PAD_BASE;

    /* Melodic aftertouch send (Phase 1: live). DSP tN_live_at routes via pfx_send
     * for the track's route (Move inject / Schwung internal / External USB). Poly
     * carries the sounded pitch (padPitch[]); Channel is track-wide. Deduped per
     * pad so a steady press doesn't spam the set_param channel. */
    if (S.trackPadMode[t] !== PAD_MODE_DRUM) {
        let mode = S.trackAtMode[t] | 0;
        if (mode === 0) return;                       /* Off — send nothing */
        if (S.trackRoute[t] === 1 && mode === 2) mode = 1;  /* Move = poly only */
        if (padIdx < 0 || padIdx >= 32) return;
        const pitch = padPitch[padIdx];
        if (pitch < 0) return;                        /* no live note on this pad */
        if (S.atLastSent[padIdx] === d2) return;      /* unchanged — skip */
        S.atLastSent[padIdx] = d2;
        host_module_set_param('t' + t + '_live_at', pitch + ' ' + d2 + ' ' + mode);
        return;
    }

    if (S.trackPadMode[t] === PAD_MODE_DRUM && S.drumPerformMode[t] === 1 &&
            S.drumRepeatHeldPad[t] === padIdx && d2 > 0) {
        S.drumRepeatHeldPadVel[t] = d2;
        host_module_set_param('t' + t + '_drum_repeat_vel', String(d2));
    }
    if (S.trackPadMode[t] === PAD_MODE_DRUM && S.drumPerformMode[t] === 2 && d2 > 0) {
        const col2 = padIdx % 8;
        if (col2 < 4) {
            const lane = drumPadToLane(padIdx);
            if (lane >= 0 && S.drumRepeat2HeldLanes[t].has(lane)) {
                host_module_set_param('t' + t + '_drum_repeat2_vel', lane + ' ' + d2);
            }
        }
    }
}
