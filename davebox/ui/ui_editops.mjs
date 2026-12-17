/* ui_editops.mjs
 * Clip/row/step/drum-lane copy·cut·clear + fills, plus the handler-invoked
 * track/mute/reset grab-bag: track mute/solo, active-track switch, FX/TARP
 * bank resets, and the Conductor grid knob. All handler-called mutators that
 * route through DSP writes + JS mirror updates; no shared module-scope state.
 * Extracted from ui.js (Phase 5b prep, increment 4 of the modularity refactor).
 */

import { resetChordTransient } from './ui_chord_pads.mjs';
import {
    NUM_TRACKS, NUM_STEPS, DRUM_LANES,
    PAD_MODE_DRUM, PAD_MODE_CONDUCT, PAD_MODE_MELODIC_SCALE, BANKS, ACTION_POPUP_MS,
    BANK_RESPONDER, BANK_OCTAVE, BANK_WHEN, BANK_SOUND, BANK_MACROS, BANK_STEP, BANK_PADMODE, isSoundBank
} from './ui_constants.mjs';
import { S, noteUndoUnit, markJsUndo } from './ui_state.mjs';
import { isSampledTrack, isAudioTrack, isSlicerTrack, auMarkStale, auInfo, AU_SLC, AU_SLICE_MAX_SEC } from './ui_audio.mjs';

/* Which kind a track is for pasting: 'audio', 'slicer' or '' (anything else). */
function pasteKind(t) { return isAudioTrack(t) ? 'audio' : isSlicerTrack(t) ? 'slicer' : ''; }

/* PASTE between the kinds (Josh, 2026-11-02): Audio and Slicer clips paste
 * onto their own kind; an Audio clip onto a Slicer with NO sample becomes its
 * sample, cut in 16 chops laid on the steps ("Don't allow an audio clip to
 * pasted into a slucercgrack that already has a sample loaded."); a Slicer's
 * clip onto an Audio clip gives it the sample; nothing crosses with a MIDI
 * track, and a cut stays in its kind. The engine refuses the same; this says
 * why instead of mirroring a paste that did not happen. */
function audioPasteRefused(srcT, srcC, dstT, cut) {
    const sk = pasteKind(srcT), dk = pasteKind(dstT);
    if (sk === dk) return false;
    const no = (a, b) => { showActionPopup("CAN'T PASTE", a, b); return true; };
    if (!sk || !dk) return no(sk ? 'Audio clips go on' : 'Notes cannot go on', 'Audio or Slicer tracks only');
    if (cut) return no('A cut stays on', sk === 'audio' ? 'Audio tracks' : 'Slicer tracks');
    if (sk === 'audio') {
        const i = auInfo(srcT, srcC), slc = auInfo(dstT, AU_SLC);
        if (slc.name) return no('The Slicer has', 'a sample already');
        if (i.state !== 2) return no('The clip has', i.name ? 'no sample loaded' : 'no sample');
        if (i.rate > 0 && i.nframes > i.rate * AU_SLICE_MAX_SEC) return no('TOO LONG TO CHOP', 'Slicer: 4 minutes');
        return false;
    }
    if (auInfo(srcT, AU_SLC).state !== 2) return no('The Slicer has', 'no sample');
    return false;
}
/* The Audio mirror follows a copy (the engine copied the sample, or moved it
 * between the kinds — the destination's steps then come back from it). */
function audioCopyMirror(srcT, srcC, dstT, dstC, move) {
    const sk = pasteKind(srcT), dk = pasteKind(dstT);
    if (dk === 'audio' && sk === 'audio') {
        S.auInfo[dstT][dstC] = S.auInfo[srcT][srcC] ? Object.assign({}, S.auInfo[srcT][srcC]) : null;
        auMarkStale(dstT, dstC);
        if (move) { S.auInfo[srcT][srcC] = null; auMarkStale(srcT, srcC); }
        return;
    }
    if (sk === dk) return;                    /* Slicer to Slicer: steps only */
    if (dk === 'slicer') auMarkStale(dstT, AU_SLC);
    else if (dk === 'audio') auMarkStale(dstT, dstC);
    else return;
    S.pendingStepsReread = 2; S.pendingStepsRereadTrack = dstT; S.pendingStepsRereadClip = dstC;
}
import { nowMs } from './ui_clock.mjs';
import { soundActive, soundOpen, soundExit, soundIsGlobal, soundInEditor, soundFollowTrack, soundOnCard, soundGlobalMacros } from './ui_sound.mjs';
import { isTextEntryActive } from '/data/UserData/schwung/shared/text_entry.mjs';
import { stepRecExit } from './ui_record.mjs';
import { clipHasContent, bankDisplayName, soundBankOnTrack } from './ui_pure.mjs';
import { showActionPopup, showActionPopupFor } from './ui_persistence.mjs';
import { effectiveClip, invalidateLEDCache, forceRedraw } from './ui_leds.mjs';
import { refreshPerClipBankParams, resetPerClipBankParamsToDefault,
    refreshSeqNotesIfCurrent, _focusedClipIsEmpty, applyBankParam } from './ui_dsp_bridge.mjs';
/* Automation follows what it automates (Josh, 2026-09-12). The *Queued forms
 * append to S.pendingDefaultSetParams so the automation clear lands AFTER the
 * clear that took the undo snapshot — see their banner in ui_automation.mjs. */
import { automationClearClipQueued, automationClearBanksQueued,
         automationNoteListChangedElsewhere, automationCarryFilter } from './ui_automation.mjs';
import { autoBankReset, autoLanePinClear } from './ui_automation_bank.mjs';
import { resetPadModeBank } from './ui_pad_mode.mjs';

/* Record a MELODIC clip whose automation mirror (clipAtHas) the editop cannot
 * fill purely in JS — pollDSP's local-rev path
 * re-reads exactly these clips (automation fields only) once the DSP applies the
 * edit. Drum clips are skipped: their content is re-synced via pendingDrumResync.
 * This, together with the `_local: true` flag on the queued command, replaces the
 * old reliance on pollDSP's full syncClipsFromDsp() self-resync (the ~4.3s freeze). */
function _markLocalTouch(t, c) {
    if (S.trackPadMode[t] === PAD_MODE_DRUM) return;
    S.localEditTouched.push({ t, c });
}

/* ONE place marks "there is something to undo" (2026-09-05): every edit that
 * the DSP checkpoints, and — since snapshots — a recall. A DSP unit forgets a
 * pending SNAPSHOT undo (the snapshot's before-state is older than the edit
 * now on top of it); the recall registers itself through markSnapshotUndo. */
/* ⭑ MOVED to ui_state.mjs (2026-09-13) and re-exported here so the ~20 callers
 * in this file are unchanged. It is three assignments on S, and putting it at
 * the bottom layer lets ui_sound and ui_automation_bank raise an undo unit
 * WITHOUT importing this file — which would have created a new import cycle,
 * since ui_editops imports ui_sound. */
/* ⚠⚠ IMPORTED **AND** re-exported, and the distinction cost a debugging round:
 * `export { x } from './y.mjs'` re-exports for IMPORTERS but does NOT bind `x`
 * in THIS file's scope — so the ~20 internal calls below became undefined
 * globals. esbuild treats those as host globals (no build error) and
 * `globalThis.tick` swallows the throw, so every gesture silently did nothing.
 * → the two traps in davebox/CLAUDE.md, back to back. */
export { noteUndoUnit };
export function markSnapshotUndo(before, after, n, track) {
    S.undoSnapshot = { before, after, n, track: (track === undefined) ? -1 : track }; S.redoSnapshot = null;
    S.undoAvailable = true; S.redoAvailable = false; S.undoSeqArpSnapshot = null;
}

export function setTrackMute(t, on) {
    S.trackMuted[t] = on;
    if (on && S.trackSoloed[t]) {
        S.trackSoloed[t] = false;
        host_module_set_param('t' + t + '_solo', '0');
    }
    host_module_set_param('t' + t + '_mute', on ? '1' : '0');
    S.screenDirty = true;
}

export function setTrackSolo(t, on) {
    /* Solo is disabled on the Conductor track — the control is inert. (It emits
     * no MIDI, and soloing it would wrongly silence every other track.) Mute
     * stays functional via setTrackMute. */
    if (S.trackPadMode[t] === PAD_MODE_CONDUCT) return;
    /* Track solo is exclusive (the DSP un-solos the others; mirror it). */
    if (on) S.trackSoloed.fill(false);
    S.trackSoloed[t] = on;
    if (on && S.trackMuted[t]) {
        S.trackMuted[t] = false;
        host_module_set_param('t' + t + '_mute', '0');
    }
    host_module_set_param('t' + t + '_solo', on ? '1' : '0');
    S.screenDirty = true;
}

export function clearAllMuteSolo() {
    for (let _t = 0; _t < NUM_TRACKS; _t++) {
        S.trackMuted[_t]  = false;
        S.trackSoloed[_t] = false;
    }
    host_module_set_param('mute_all_clear', '1');
    S.screenDirty = true;
}

/* Clear all notes from a step and deactivate it (atomic DSP write). */
/* ONE undo unit per held-step session (spec §2, Josh 2026-09-02). Called
 * ahead of every write a hold makes — the knobs on the STEP bank, a pad
 * press while held, gate-drag, a note-in — and it fires ONCE per hold: the
 * DSP snapshots the clip (drum: every lane of the active drum clip), and the
 * step ops that follow take no snapshot of their own, so Undo removes "what I
 * did to that step", not one detent of it. Same shape as step record. */
export function stepHoldCheckpoint(t) {
    S.heldLockLast = null;            /* a note edit: the next later step stretches the NOTE */
    S.heldExtend = null;
    if (S.stepHoldCkpt || S.heldStep < 0) return;
    S.stepHoldCkpt = true;
    if (S.trackPadMode[t] === PAD_MODE_DRUM)
        host_module_set_param('t' + t + '_drum_undo_checkpoint', '1');
    else
        host_module_set_param('t' + t + '_c' + effectiveClip(t) + '_undo_checkpoint', '1');
    noteUndoUnit(); S.undoSeqArpSnapshot = null;
}

export function clearStep(t, ac, absIdx) {
    noteUndoUnit(); S.undoSeqArpSnapshot = null;
    S.pendingDefaultSetParams.push({ key: 't' + t + '_c' + ac + '_step_' + absIdx + '_clear', val: '1', _local: true });
    S.clipSteps[t][ac][absIdx] = 0;
    if (S.clipNonEmpty[t][ac]) S.clipNonEmpty[t][ac] = clipHasContent(t, ac);
    refreshSeqNotesIfCurrent(t, ac, absIdx);
}

export function showModePopup(title, items, activeIdx) {
    S.actionPopupLines     = [title, ...items];
    S.actionPopupHighlight = activeIdx + 1;
    S.actionPopupEndTick   = nowMs() + ACTION_POPUP_MS;
    S.actionPopupGauge     = -1;
    S.actionPopupCard      = true;    /* a card like every notice — ui_persistence */
    S.actionPopupDefers    = true;
    S.screenDirty = true;
}

/* Clear all steps in a clip. clearClip runs in on_midi context and schedules
 * its tN_cC_clear via pendingDefaultSetParams. The drain at tick() bottom
 * fires on the SAME audio buffer as the synchronous set_param fan-out from
 * resetPerClipBankParamsToDefault below — and the host coalesces all of them
 * down to a single survivor, eating the queued _clear. clearDrainHold defers
 * the drain by one tick so _clear lands in a clean buffer. */
export function clearClip(t, ac, keepPlaying) {
    noteUndoUnit(); S.undoSeqArpSnapshot = null;
    /* Clip CLEAR semantics: wipe step note data AND reset length + loop window
     * to the fresh-clip default so the emptied clip returns to ADAPTIVE mode for
     * the next recording (adaptive = empty + length-not-manually-set). Preserve
     * ticks_per_step, the destructive CLIP-bank params (stretch_exp /
     * clock_shift_pos / nudge_pos), and per-clip pfx (NOTE FX / HARMONY / DELAY /
     * SEQUENCE ARP). Hard Reset (Shift+Delete) additionally wipes those. */
    if (S.trackPadMode[t] === PAD_MODE_DRUM) {
        const keep = (keepPlaying && S.trackClipPlaying[t] && ac === S.trackActiveClip[t]) ? '1' : '0';
        S.pendingDefaultSetParams.unshift({ key: 't' + t + '_c' + ac + '_drum_clear', val: keep, _local: true });
        S.clearDrainHold = 1;
        for (let l = 0; l < DRUM_LANES; l++) {
            for (let s = 0; s < 256; s++) S.drumLaneSteps[t][l][s] = '0';
            S.drumLaneHasNotes[t][l] = false;
        }
        S.drumClipNonEmpty[t][ac] = false;
        /* Reset lane length → adaptive (mirrors DSP drum_clear; drum adaptivity =
         * !drumClipNonEmpty && !drumLaneLengthManuallySet). */
        S.drumLaneLengthManuallySet[t] = false;
        if (ac === S.trackActiveClip[t]) {
            S.drumLaneLength[t]    = 16;
            S.drumLaneLoopStart[t] = 0;
            S.seqActiveNotes.clear();
        }
        /* The whole drum clip is being emptied — every lane — so its one
         * automation timeline goes with it. (A per-LANE clear must not: see
         * automationClearClipQueued.) */
        automationClearClipQueued(S.pendingDefaultSetParams, t, ac);
        return;
    }
    const cmd = (keepPlaying && S.trackClipPlaying[t] && ac === S.trackActiveClip[t])
        ? 't' + t + '_c' + ac + '_clear_keep'
        : 't' + t + '_c' + ac + '_clear';
    /* An Audio clip keeps its sample, settings and length: only the sequence
     * goes (Josh, 2026-10-28; Shift + Delete is the full reset). A Slicer's
     * clip is a sequence like any (its sample is the track's). */
    const _au = isAudioTrack(t);
    S.pendingDefaultSetParams.unshift({ key: cmd, val: '1', _local: true });
    /* Defer drain 1 tick to keep _clear out of the same audio buffer as any
     * sync set_param fan-out that might still be in flight. */
    S.clearDrainHold = 1;
    const len = S.clipLength[t][ac];
    for (let s = 0; s < len; s++) S.clipSteps[t][ac][s] = 0;
    S.clipNonEmpty[t][ac] = _au ? !!(S.auInfo[t][ac] && S.auInfo[t][ac].name) : false;
    /* Reset length + loop window → adaptive re-record (mirrors DSP _clear). */
    if (!_au) {
        S.clipLength[t][ac]           = 16;
        S.clipLoopStart[t][ac]        = 0;
        S.clipLengthManuallySet[t][ac] = false;
    }
    S.clipAdaptiveMode[t][ac]      = false;
    /* ⚠ AFTERTOUCH ONLY. `tN_cC_clear` calls at_auto_reset and nothing else —
     * it does NOT touch the per-parameter pool (no pa_ call anywhere in
     * sp_track_clip.c), which is why the clear below is needed and why this
     * comment used to read "all automation" and was wrong. clipAtHas is the
     * aftertouch indicator; the pa mirror is stateByKey, cleared with it. */
    S.clipAtHas[t][ac] = false;
    /* The clip's notes are gone, so its automation goes too (Josh, 09-12). */
    automationClearClipQueued(S.pendingDefaultSetParams, t, ac);
    invalidateLEDCache();
    /* Re-read steps from DSP 2 ticks later so step LEDs catch up after _clear
     * has drained. Belt-and-suspenders against any state that still reads from
     * DSP after the synchronous JS mirror wipe. */
    S.pendingStepsReread      = 2;
    S.pendingStepsRereadTrack = t;
    S.pendingStepsRereadClip  = ac;
    if (ac === S.trackActiveClip[t]) {
        S.seqActiveNotes.clear(); S.seqLastStep = -1; S.seqNoteOnClipTick = -1;
        /* Focused-clip-by-default: after clearing the focused clip, ensure it
         * stays playing so the track doesn't go silent. If trackClipPlaying
         * was true we used _clear_keep (DSP preserves playback). If it was
         * false (e.g. clip hadn't auto-launched yet), re-launch now while
         * transport is playing so the cleared clip ticks through empty steps. */
        if (S.playing && !S.trackClipPlaying[t]
                && !S.trackWillRelaunch[t]
                && S.trackQueuedClip[t] === -1) {
            S.pendingDefaultSetParams.push({ key: 't' + t + '_launch_keep', val: String(ac) });
            S.trackQueuedClip[t] = ac;
        }
    }
}

/* Full factory reset: clip_init on DSP + JS mirror cleared. Track View only. */
export function hardResetClip(t, ac, join) {
    noteUndoUnit(); S.undoSeqArpSnapshot = null;
    if (isAudioTrack(t)) { S.auInfo[t][ac] = null; auMarkStale(t, ac); }   /* its sample goes too (a Slicer's stays: the track's) */
    if (S.trackPadMode[t] === PAD_MODE_DRUM) {
        /* Drum clip reset: clip_init all 32 lanes; lane notes are the track's, untouched */
        S.pendingDefaultSetParams.unshift({ key: 't' + t + '_c' + ac + '_drum_reset', val: '1', _local: true });
        S.clearDrainHold = 1;
        for (let l = 0; l < DRUM_LANES; l++) {
            for (let s = 0; s < 256; s++) S.drumLaneSteps[t][l][s] = '0';
            S.drumLaneHasNotes[t][l] = false;
        }
        S.drumClipNonEmpty[t][ac] = false;
        S.clipLengthManuallySet[t][ac] = false;
        S.drumLaneLengthManuallySet[t]  = false;
        if (ac === S.trackActiveClip[t]) {
            S.drumLaneLength[t] = 16;
            S.drumLaneLoopStart[t] = 0;
            S.drumLaneTPS[t]    = 24;
            S.drumStepPage[t]   = 0;
            S.trackCurrentPage[t] = 0;
            S.seqActiveNotes.clear();
        }
        automationClearClipQueued(S.pendingDefaultSetParams, t, ac);
        return;
    }
    /* join: the undo step was taken already (auUndoClips) */
    S.pendingDefaultSetParams.unshift({ key: 't' + t + '_c' + ac + '_hard_reset', val: join ? 'j' : '1', _local: true });
    S.clearDrainHold = 1;
    _markLocalTouch(t, ac);   /* aftertouch wiped DSP-side; re-read to mirror */
    /* ⚠ `_hard_reset` is clip_init + at_auto_reset — it does NOT clear the
     * per-parameter pool either, so a factory reset needs this as much as an
     * ordinary clear does. */
    automationClearClipQueued(S.pendingDefaultSetParams, t, ac);
    const defaultLen = 16;
    for (let s = 0; s < NUM_STEPS; s++) S.clipSteps[t][ac][s] = 0;
    S.clipLength[t][ac] = defaultLen;
    S.clipLoopStart[t][ac] = 0;
    S.clipNonEmpty[t][ac] = false;
    S.clipTPS[t][ac] = 24;
    S.clipLengthManuallySet[t][ac] = false;
    if (ac === S.trackActiveClip[t]) {
        S.trackCurrentPage[t] = 0;
        S.seqActiveNotes.clear(); S.seqLastStep = -1; S.seqNoteOnClipTick = -1;
        resetPerClipBankParamsToDefault(t);
    }
}

/* ASKED AHEAD (copy_prep): a copy, cut or clear of a clip grown past 16 bars,
 * a drum lane grown so, or an automation lane past 512 points needs room the
 * engine makes off the audio thread — the destination grown as far, and Undo
 * room for every clip of the step. One read says whether an edit needs it
 * (copy_need_*); if so the room is asked for (copy_prep) and waited for on
 * the tick (copyWaitTick), and the edit — engine and mirror both — runs once
 * it is in. Refused (the song's memory) or 8 s: said on a card, given back
 * (copy_cancel), nothing changed. An edit of ordinary clips reads once and
 * goes straight through; an unknown answer (null) goes through too, as
 * before (the engine refuses what it cannot hold, so the mirror is the only
 * thing that could be wrong).
 * req: [op, cut, a, b, c, d] — op 1 clip, 2 row, 3 drum clip, 4 row clear,
 * 5 drum lane (sp_globals_edit.c CP_*). */
const COPY_WAIT_MS = 8000;
let _copyGo = false;      /* the edit the wait was for, running now */
let _copySeq = 0;
function copyAskedAhead(req, verb, run) {
    if (_copyGo) return false;
    const v = host_module_get_param('copy_need_' + req.join('_'));
    if (v === null || v === undefined || String(v).trim() !== '1') return false;
    if (S.copyWait) host_module_set_param('copy_cancel', '1');   /* another edit's: given back */
    _copySeq = (_copySeq + 1) % 1000000;
    host_module_set_param('copy_prep', _copySeq + ' ' + req.join(' '));
    S.copyWait = { seq: _copySeq, verb, run, ms: nowMs() };
    return true;
}
/* Each tick: the edit asked ahead runs once its room is in. */
export function copyWaitTick() {
    const w = S.copyWait;
    if (!w) return;
    const v = host_module_get_param('copy_ready');
    const m = typeof v === 'string' ? v.trim().split(/\s+/) : [];
    const state = m.length === 2 && +m[0] === w.seq ? parseInt(m[1], 10) : 0;
    if (state === 1) {
        S.copyWait = null;
        _copyGo = true;
        try { w.run(); } finally { _copyGo = false; }
        return;
    }
    if (state < 0 || nowMs() - w.ms > COPY_WAIT_MS) {
        S.copyWait = null;
        host_module_set_param('copy_cancel', '1');
        showActionPopupFor(2500, 'CAN NOT ' + w.verb, 'NOT ENOUGH MEMORY');
    }
}

/* BAKE: every bake carries a sequence number and is waited for on the tick
 * (bakeWaitTick) — the engine bakes a clip grown past 16 bars as a job, off
 * the audio thread (seq8_bake.c), a few blocks later; any other bake answers
 * at once. `done` (the popup, the mirror re-read) runs once bake_ready says
 * it is done. Refused (the song's memory, or the clip changing under it) or
 * 8 s: said on a card, the job ended (bake_cancel), nothing changed.
 * `val`: the bake key's "T C M N L W" (or bake_scene's "C N W A", `key`);
 * `direct`: sent now rather than queued. */
let _bakeSeq = 0;
export function bakeSend(val, direct, done, key = 'bake') {
    if (S.bakeWait) host_module_set_param('bake_cancel', '1');
    _bakeSeq = (_bakeSeq % 999999) + 1;
    const v = val + ' ' + _bakeSeq;
    if (direct) host_module_set_param(key, v);
    else S.pendingDefaultSetParams.push({ key, val: v });
    S.bakeWait = { seq: _bakeSeq, done, ms: nowMs() };
}
export function bakeWaitTick() {
    const w = S.bakeWait;
    if (!w) return;
    const v = host_module_get_param('bake_ready');
    const m = typeof v === 'string' ? v.trim().split(/\s+/) : [];
    const state = m.length === 2 && +m[0] === w.seq ? parseInt(m[1], 10) : 0;
    if (state === 1) { S.bakeWait = null; w.done(); return; }
    if (state < 0 || nowMs() - w.ms > COPY_WAIT_MS) {
        S.bakeWait = null;
        if (state === 0) host_module_set_param('bake_cancel', '1');
        showActionPopupFor(2500, 'CAN NOT BAKE', state === -2 ? 'CLIP CHANGING' : state === -3 ? 'TOO MANY NOTES' : 'NOT ENOUGH MEMORY');
    }
}

/* Copy clip src→dst (single atomic DSP write, JS mirror update). */
export function copyClip(srcT, srcC, dstT, dstC) {
    if (srcT === dstT && srcC === dstC) return;
    if (audioPasteRefused(srcT, srcC, dstT, false)) return false;
    if (copyAskedAhead([1, 0, srcT, srcC, dstT, dstC], 'COPY', () => copyClip(srcT, srcC, dstT, dstC))) return;
    noteUndoUnit(); S.undoSeqArpSnapshot = null;
    S.pendingDefaultSetParams.push({ key: 'clip_copy', val: `${srcT} ${srcC} ${dstT} ${dstC}`, _local: true });
    copyClipMirror(srcT, srcC, dstT, dstC);
}
/* What a clip copy changes in this module's mirrors (the DSP's own write is
 * the caller's: clip_copy, or row_capture). */
function copyClipMirror(srcT, srcC, dstT, dstC) {
    /* The clip's program / bank travels with it (DSP clip_copy_program). */
    S.clipProgram[dstT][dstC] = S.clipProgram[srcT][srcC].slice();
    /* The DSP moved LANES (pa_copy_clip); this module's mirror is fed only
     * by pa_list, so ask for a re-read — otherwise the copy PLAYS automation
     * the bank cannot see, and any gesture that checks the mirror first
     * silently does nothing. ⚠ _markLocalTouch refreshes the AFTERTOUCH
     * mirror, which is a different store wearing the same word. */
    automationCarryFilter(srcT, srcC, dstT, dstC);   /* across tracks: drop lanes the dst module cannot play */
    automationNoteListChangedElsewhere();
    _markLocalTouch(dstT, dstC);   /* dst automation copied DSP-side; re-read to mirror */
    S.clipSteps[dstT][dstC] = Array.from(S.clipSteps[srcT][srcC]);   /* (a hidden row's is a byte array) */
    S.clipLength[dstT][dstC] = S.clipLength[srcT][srcC];
    S.clipLoopStart[dstT][dstC] = S.clipLoopStart[srcT][srcC];
    S.clipNonEmpty[dstT][dstC] = S.clipNonEmpty[srcT][srcC];
    S.clipTPS[dstT][dstC] = S.clipTPS[srcT][srcC];
    audioCopyMirror(srcT, srcC, dstT, dstC, false);
    if (dstC === S.trackActiveClip[dstT]) {
        S.seqActiveNotes.clear(); S.seqLastStep = -1;
        refreshPerClipBankParams(dstT);
    }
}

/* Cut clip: copy src→dst then hard-reset src (single atomic DSP write, JS mirror update). */
export function cutClip(srcT, srcC, dstT, dstC) {
    if (srcT === dstT && srcC === dstC) return;
    if (audioPasteRefused(srcT, srcC, dstT, true)) return false;
    if (copyAskedAhead([1, 1, srcT, srcC, dstT, dstC], 'CUT', () => cutClip(srcT, srcC, dstT, dstC))) return;
    noteUndoUnit(); S.undoSeqArpSnapshot = null;
    S.pendingDefaultSetParams.push({ key: 'clip_cut', val: `${srcT} ${srcC} ${dstT} ${dstC}`, _local: true });
    /* The clip's program / bank travels with it (DSP clip_copy_program). */
    S.clipProgram[dstT][dstC] = S.clipProgram[srcT][srcC].slice();
    S.clipProgram[srcT][srcC] = [-1, -1, -1];
    /* The DSP moved LANES (pa_copy_clip); this module's mirror is fed only
     * by pa_list, so ask for a re-read — otherwise the copy PLAYS automation
     * the bank cannot see, and any gesture that checks the mirror first
     * silently does nothing. ⚠ _markLocalTouch refreshes the AFTERTOUCH
     * mirror, which is a different store wearing the same word. */
    automationCarryFilter(srcT, srcC, dstT, dstC);   /* see copyClip */
    automationNoteListChangedElsewhere();
    _markLocalTouch(dstT, dstC);   /* dst gets src's automation, src cleared — re-read both */
    _markLocalTouch(srcT, srcC);
    S.clipSteps[dstT][dstC] = S.clipSteps[srcT][srcC].slice();
    S.clipLength[dstT][dstC] = S.clipLength[srcT][srcC];
    S.clipLoopStart[dstT][dstC] = S.clipLoopStart[srcT][srcC];
    S.clipNonEmpty[dstT][dstC] = S.clipNonEmpty[srcT][srcC];
    S.clipTPS[dstT][dstC] = S.clipTPS[srcT][srcC];
    audioCopyMirror(srcT, srcC, dstT, dstC, true);
    if (dstC === S.trackActiveClip[dstT]) {
        S.seqActiveNotes.clear(); S.seqLastStep = -1;
        refreshPerClipBankParams(dstT);
    }
    for (let s = 0; s < NUM_STEPS; s++) S.clipSteps[srcT][srcC][s] = 0;
    S.clipLength[srcT][srcC] = 16;
    S.clipLoopStart[srcT][srcC] = 0;
    S.clipNonEmpty[srcT][srcC] = false;
    S.clipTPS[srcT][srcC] = 24;
    if (srcC === S.trackActiveClip[srcT]) {
        S.seqActiveNotes.clear(); S.seqLastStep = -1; S.seqNoteOnClipTick = -1;
        resetPerClipBankParamsToDefault(srcT);
    }
}

/* Copy all 8 tracks for a scene row (single atomic DSP write, JS mirror update). */
export function copyRow(srcRow, dstRow) {
    if (srcRow === dstRow) return;
    if (copyAskedAhead([2, 0, srcRow, dstRow], 'COPY', () => copyRow(srcRow, dstRow))) return;
    noteUndoUnit(); S.undoSeqArpSnapshot = null;
    S.pendingDefaultSetParams.push({ key: 'row_copy', val: `${srcRow} ${dstRow}`, _local: true });
    /* Each track's clip program / bank travels with its row. */
    for (let _t = 0; _t < 8; _t++) S.clipProgram[_t][dstRow] = S.clipProgram[_t][srcRow].slice();
    for (let t = 0; t < 8; t++) audioCopyMirror(t, srcRow, t, dstRow, false);
    /* The DSP moved LANES (pa_copy_clip); this module's mirror is fed only
     * by pa_list, so ask for a re-read — otherwise the copy PLAYS automation
     * the bank cannot see, and any gesture that checks the mirror first
     * silently does nothing. ⚠ _markLocalTouch refreshes the AFTERTOUCH
     * mirror, which is a different store wearing the same word. */
    automationNoteListChangedElsewhere();
    for (let t = 0; t < NUM_TRACKS; t++) {
        _markLocalTouch(t, dstRow);   /* dst automation copied DSP-side; re-read to mirror */
        S.clipSteps[t][dstRow] = S.clipSteps[t][srcRow].slice();
        S.clipLength[t][dstRow] = S.clipLength[t][srcRow];
        S.clipLoopStart[t][dstRow] = S.clipLoopStart[t][srcRow];
        S.clipNonEmpty[t][dstRow] = S.clipNonEmpty[t][srcRow];
        S.clipTPS[t][dstRow] = S.clipTPS[t][srcRow];
        S.drumClipNonEmpty[t][dstRow] = S.drumClipNonEmpty[t][srcRow];
        if (dstRow === S.trackActiveClip[t]) {
            S.seqActiveNotes.clear(); S.seqLastStep = -1;
            refreshPerClipBankParams(t);
            if (S.trackPadMode[t] === PAD_MODE_DRUM) {
                S.pendingDrumResync = 2; S.pendingDrumResyncTrack = t;
            }
        }
    }
}

/* Cut row: copy all tracks src→dst then hard-reset src (single atomic DSP write, JS mirror update). */
export function cutRow(srcRow, dstRow) {
    if (srcRow === dstRow) return;
    if (copyAskedAhead([2, 1, srcRow, dstRow], 'CUT', () => cutRow(srcRow, dstRow))) return;
    noteUndoUnit(); S.undoSeqArpSnapshot = null;
    S.pendingDefaultSetParams.push({ key: 'row_cut', val: `${srcRow} ${dstRow}`, _local: true });
    /* Each track's clip program / bank travels with its row. */
    for (let _t = 0; _t < 8; _t++) S.clipProgram[_t][dstRow] = S.clipProgram[_t][srcRow].slice();
    for (let _t = 0; _t < 8; _t++) S.clipProgram[_t][srcRow] = [-1, -1, -1];
    for (let t = 0; t < 8; t++) audioCopyMirror(t, srcRow, t, dstRow, true);
    /* The DSP moved LANES (pa_copy_clip); this module's mirror is fed only
     * by pa_list, so ask for a re-read — otherwise the copy PLAYS automation
     * the bank cannot see, and any gesture that checks the mirror first
     * silently does nothing. ⚠ _markLocalTouch refreshes the AFTERTOUCH
     * mirror, which is a different store wearing the same word. */
    automationNoteListChangedElsewhere();
    for (let t = 0; t < NUM_TRACKS; t++) {
        _markLocalTouch(t, dstRow);   /* dst gets src's automation, src cleared — re-read both */
        _markLocalTouch(t, srcRow);
        S.clipSteps[t][dstRow] = S.clipSteps[t][srcRow].slice();
        S.clipLength[t][dstRow] = S.clipLength[t][srcRow];
        S.clipLoopStart[t][dstRow] = S.clipLoopStart[t][srcRow];
        S.clipNonEmpty[t][dstRow] = S.clipNonEmpty[t][srcRow];
        S.clipTPS[t][dstRow] = S.clipTPS[t][srcRow];
        S.drumClipNonEmpty[t][dstRow] = S.drumClipNonEmpty[t][srcRow];
        if (dstRow === S.trackActiveClip[t]) {
            S.seqActiveNotes.clear(); S.seqLastStep = -1;
            refreshPerClipBankParams(t);
            if (S.trackPadMode[t] === PAD_MODE_DRUM) {
                S.pendingDrumResync = 2; S.pendingDrumResyncTrack = t;
            }
        }
        for (let s = 0; s < NUM_STEPS; s++) S.clipSteps[t][srcRow][s] = 0;
        S.clipLength[t][srcRow] = 16;
        S.clipLoopStart[t][srcRow] = 0;
        S.clipNonEmpty[t][srcRow] = false;
        S.clipTPS[t][srcRow] = 24;
        S.drumClipNonEmpty[t][srcRow] = false;
        if (srcRow === S.trackActiveClip[t]) {
            S.seqActiveNotes.clear(); S.seqLastStep = -1; S.seqNoteOnClipTick = -1;
            resetPerClipBankParamsToDefault(t);
            if (S.trackPadMode[t] === PAD_MODE_DRUM) {
                S.pendingDrumResync = 2; S.pendingDrumResyncTrack = t;
            }
        }
    }
}

/* Copy step src→dst within same clip (single atomic DSP write, JS mirror update). */
export function copyStep(t, ac, srcAbs, dstAbs) {
    noteUndoUnit(); S.undoSeqArpSnapshot = null;
    if (S.trackPadMode[t] === PAD_MODE_DRUM) {
        const lane = S.activeDrumLane[t];
        S.pendingDefaultSetParams.push({ key: 't' + t + '_l' + lane + '_step_' + srcAbs + '_copy_to', val: String(dstAbs), _local: true });
        S.drumLaneSteps[t][lane][dstAbs] = S.drumLaneSteps[t][lane][srcAbs];
        if (S.drumLaneSteps[t][lane][srcAbs] !== '0') S.drumLaneHasNotes[t][lane] = true;
        S.pendingDrumLaneResync      = 2;
        S.pendingDrumLaneResyncTrack = t;
        S.pendingDrumLaneResyncLane  = lane;
    } else {
        S.pendingDefaultSetParams.push({ key: 't' + t + '_c' + ac + '_step_' + srcAbs + '_copy_to', val: String(dstAbs), _local: true });
        S.clipSteps[t][ac][dstAbs] = S.clipSteps[t][ac][srcAbs];
        if (S.clipSteps[t][ac][srcAbs] !== 0) S.clipNonEmpty[t][ac] = true;
        S.pendingStepsReread      = 2;
        S.pendingStepsRereadTrack = t;
        S.pendingStepsRereadClip  = ac;
    }
}

/* Cut step src→dst within same clip: copy src→dst, then clear the source step
 * (melodic clip step or the active drum lane's step). Composes copyStep +
 * step_clear — no new DSP key. The copy_to drains before the clear (both queued),
 * so dst holds the content and src is wiped. Mirrors cutRow/cutClip. */
export function cutStep(t, ac, srcAbs, dstAbs) {
    copyStep(t, ac, srcAbs, dstAbs);
    if (S.trackPadMode[t] === PAD_MODE_DRUM) {
        const lane = S.activeDrumLane[t];
        S.pendingDefaultSetParams.push({ key: 't' + t + '_l' + lane + '_step_' + srcAbs + '_clear', val: '1', _local: true });
        S.drumLaneSteps[t][lane][srcAbs] = '0';
        S.drumLaneHasNotes[t][lane] = S.drumLaneSteps[t][lane].some(c => c !== '0');
        /* pendingDrumLaneResync already armed by copyStep above. */
    } else {
        S.pendingDefaultSetParams.push({ key: 't' + t + '_c' + ac + '_step_' + srcAbs + '_clear', val: '1', _local: true });
        S.clipSteps[t][ac][srcAbs] = 0;
        if (S.clipNonEmpty[t][ac]) S.clipNonEmpty[t][ac] = clipHasContent(t, ac);
        /* pendingStepsReread already armed by copyStep above. */
    }
}

/* PAGE COPY (hold Loop + Copy, tap a page, tap another). `ctx` is the Loop
 * gesture's: 0 = melodic clip `where`, 1 = drum lane `where` (the active
 * lane), 2 = ALL LANES. One atomic DSP write per paste (clip_page_copy in
 * seq8.c holds the rules); the mirror below applies the same rules to what JS
 * knows and the reread settles the rest.
 * pageCopyOk: can this page be a source? It must overlap the loop window — a
 * lit page in the Loop view. */
function _pageWindow(t, ctx, where) {
    return ctx === 0
        ? { ls: S.clipLoopStart[t][where] | 0, len: S.clipLength[t][where] | 0 }
        : { ls: S.drumLaneLoopStart[t] | 0,    len: S.drumLaneLength[t] | 0 };
}
export function pageCopyOk(t, ctx, where, page) {
    const w = _pageWindow(t, ctx, where);
    return page * 16 < w.ls + w.len && page * 16 + 16 > w.ls;
}
/* Returns the window length after the paste (the popup names a grown clip). */
export function copyPage(t, ctx, where, src, dst, cut) {
    noteUndoUnit(); S.undoSeqArpSnapshot = null;
    const val = src + ' ' + dst + ' ' + (cut ? 1 : 0);
    const key = ctx === 0 ? 't' + t + '_c' + where + '_page_copy'
              : ctx === 1 ? 't' + t + '_l' + where + '_page_copy'
              :             't' + t + '_all_lanes_page_copy';
    S.pendingDefaultSetParams.push({ key: key, val: val, _local: true });
    /* ALL LANES: each lane pastes against its own window, which JS does not
     * mirror — the whole drum clip is reread. */
    if (ctx === 2) { S.pendingDrumResync = 2; S.pendingDrumResyncTrack = t; }
    const w = _pageWindow(t, ctx, where);
    if (!pageCopyOk(t, ctx, where, src)) return w.len;   /* ALL LANES: the active lane's window misses it */
    const le = w.ls + w.len;
    const steps = ctx === 0 ? S.clipSteps[t][where] : S.drumLaneSteps[t][S.activeDrumLane[t]];
    const empty = ctx === 0 ? 0 : '0';
    for (let i = 0; i < 16; i++) {
        const s = src * 16 + i;
        steps[dst * 16 + i] = (s >= w.ls && s < le) ? steps[s] : empty;
    }
    if (cut) for (let i = 0; i < 16; i++) {
        const s = src * 16 + i;
        if (s >= w.ls && s < le) steps[s] = empty;
    }
    const nls = Math.min(w.ls, dst * 16), nlen = Math.max(le, dst * 16 + 16) - nls;
    if (ctx === 0) {
        S.clipLoopStart[t][where] = nls;
        S.clipLength[t][where]    = nlen;
        if (nls !== w.ls || nlen !== w.len) S.clipLengthManuallySet[t][where] = true;
        S.clipNonEmpty[t][where]  = clipHasContent(t, where);
        S.pendingStepsReread      = 2;
        S.pendingStepsRereadTrack = t;
        S.pendingStepsRereadClip  = where;
    } else {
        const lane = S.activeDrumLane[t];
        S.drumLaneLoopStart[t] = nls;
        S.drumLaneLength[t]    = nlen;
        if (nls !== w.ls || nlen !== w.len) S.drumLaneLengthManuallySet[t] = true;
        S.drumLaneHasNotes[t][lane] = steps.some(c => c !== '0');
        if (ctx === 1) {
            S.pendingDrumLaneResync      = 2;
            S.pendingDrumLaneResyncTrack = t;
            S.pendingDrumLaneResyncLane  = lane;
        }
    }
    return nlen;
}

/* Copy active clip's lane srcLane to dstLane (same track, the lane notes are the track's, untouched). */
export function copyDrumLane(t, srcLane, dstLane) {
    if (srcLane === dstLane) return;
    if (copyAskedAhead([5, 0, t, S.trackActiveClip[t], srcLane, dstLane], 'COPY', () => copyDrumLane(t, srcLane, dstLane))) return;
    noteUndoUnit(); S.undoSeqArpSnapshot = null;
    S.pendingDefaultSetParams.push({ key: 't' + t + '_l' + srcLane + '_copy_to', val: String(dstLane), _local: true });
    const steps = S.drumLaneSteps[t];
    for (let s = 0; s < 256; s++) steps[dstLane][s] = steps[srcLane][s];
    S.drumLaneHasNotes[t][dstLane] = S.drumLaneHasNotes[t][srcLane];
    if (S.drumLaneHasNotes[t][srcLane]) S.drumClipNonEmpty[t][S.trackActiveClip[t]] = true;
    /* Copy repeat groove JS state */
    S.drumRepeatGate[t][dstLane]    = S.drumRepeatGate[t][srcLane];
    S.drumRepeatGateLen[t][dstLane] = S.drumRepeatGateLen[t][srcLane];
    for (let s = 0; s < 8; s++) {
        S.drumRepeatVelScale[t][dstLane][s] = S.drumRepeatVelScale[t][srcLane][s];
        S.drumRepeatNudge[t][dstLane][s]    = S.drumRepeatNudge[t][srcLane][s];
    }
    S.pendingDrumLaneResync = 2; S.pendingDrumLaneResyncTrack = t; S.pendingDrumLaneResyncLane = dstLane;
}

/* Cut active clip's lane srcLane into dstLane (copy then clear src). */
export function cutDrumLane(t, srcLane, dstLane) {
    if (srcLane === dstLane) return;
    if (copyAskedAhead([5, 1, t, S.trackActiveClip[t], srcLane, dstLane], 'CUT', () => cutDrumLane(t, srcLane, dstLane))) return;
    noteUndoUnit(); S.undoSeqArpSnapshot = null;
    S.pendingDefaultSetParams.push({ key: 't' + t + '_l' + srcLane + '_cut_to', val: String(dstLane), _local: true });
    const steps = S.drumLaneSteps[t];
    for (let s = 0; s < 256; s++) { steps[dstLane][s] = steps[srcLane][s]; steps[srcLane][s] = '0'; }
    S.drumLaneHasNotes[t][dstLane] = S.drumLaneHasNotes[t][srcLane];
    S.drumLaneHasNotes[t][srcLane] = false;
    let anyHits = false;
    for (let l = 0; l < DRUM_LANES; l++) if (S.drumLaneHasNotes[t][l]) { anyHits = true; break; }
    S.drumClipNonEmpty[t][S.trackActiveClip[t]] = anyHits;
    /* Move repeat groove JS state */
    S.drumRepeatGate[t][dstLane]    = S.drumRepeatGate[t][srcLane];
    S.drumRepeatGateLen[t][dstLane] = S.drumRepeatGateLen[t][srcLane];
    for (let s = 0; s < 8; s++) {
        S.drumRepeatVelScale[t][dstLane][s] = S.drumRepeatVelScale[t][srcLane][s];
        S.drumRepeatNudge[t][dstLane][s]    = S.drumRepeatNudge[t][srcLane][s];
    }
    S.drumRepeatGate[t][srcLane]    = 0xFF;
    S.drumRepeatGateLen[t][srcLane] = 8;
    for (let s = 0; s < 8; s++) { S.drumRepeatVelScale[t][srcLane][s] = 100; S.drumRepeatNudge[t][srcLane][s] = 0; }
    S.pendingDrumLaneResync = 2; S.pendingDrumLaneResyncTrack = t; S.pendingDrumLaneResyncLane = dstLane;
}

/* Capture + a scene button: each [track, clip] of `plan` copied into `row`
 * as ONE edit — one DSP write (row_capture), one Undo step for the row —
 * its room (grown clips) asked ahead as one. Says what it did. */
export function captureRow(row, plan) {
    const src = [];
    for (let t = 0; t < 8; t++) src.push(row);
    for (const [t, c] of plan) src[t] = c;
    if (copyAskedAhead([6, 0, row, ...src], 'CAPTURE', () => captureRow(row, plan))) return;
    noteUndoUnit(); S.undoSeqArpSnapshot = null;
    S.pendingDefaultSetParams.push({ key: 'row_capture', val: row + ' ' + src.join(' '), _local: true });
    for (const [t, c] of plan) {
        if (S.trackPadMode[t] === PAD_MODE_DRUM) copyDrumClipMirror(t, c, t, row);
        else copyClipMirror(t, c, t, row);
    }
    invalidateLEDCache();
    forceRedraw();
    showActionPopup('CAPTURED', 'TO ROW ' + (row + 1));
}

/* Copy all 32 lanes of drum_clips[srcC] on srcT to drum_clips[dstC] on dstT; they play on dstT's lane notes. */
export function copyDrumClip(srcT, srcC, dstT, dstC) {
    if (srcT === dstT && srcC === dstC) return;
    if (copyAskedAhead([3, 0, srcT, srcC, dstT, dstC], 'COPY', () => copyDrumClip(srcT, srcC, dstT, dstC))) return;
    noteUndoUnit(); S.undoSeqArpSnapshot = null;
    S.pendingDefaultSetParams.push({ key: 'drum_clip_copy', val: `${srcT} ${srcC} ${dstT} ${dstC}`, _local: true });
    copyDrumClipMirror(srcT, srcC, dstT, dstC);
}
/* copyClipMirror's drum twin. */
function copyDrumClipMirror(srcT, srcC, dstT, dstC) {
    /* The clip's program / bank travels with it (DSP clip_copy_program). */
    S.clipProgram[dstT][dstC] = S.clipProgram[srcT][srcC].slice();
    /* The DSP copies the automation with the lanes (pa_copy_clip, each with
     * its cycle); this module's mirror is fed only by pa_list, so ask for a
     * re-read — otherwise the copy PLAYS automation the bank cannot see, and
     * any gesture that checks the mirror first silently does nothing. Across
     * tracks, module lanes the destination cannot play are cleared after
     * (automationCarryFilter). ⚠ _markLocalTouch refreshes the AFTERTOUCH
     * mirror, which is a different store wearing the same word. */
    automationCarryFilter(srcT, srcC, dstT, dstC);
    automationNoteListChangedElsewhere();
    S.drumClipNonEmpty[dstT][dstC] = S.drumClipNonEmpty[srcT][srcC];
    if (dstC === S.trackActiveClip[dstT]) { S.pendingDrumResync = 2; S.pendingDrumResyncTrack = dstT; }
}

/* Cut all 32 lanes of drum_clips[srcC] on srcT into drum_clips[dstC] on dstT; undo dst only. */
export function cutDrumClip(srcT, srcC, dstT, dstC) {
    if (srcT === dstT && srcC === dstC) return;
    if (copyAskedAhead([3, 1, srcT, srcC, dstT, dstC], 'CUT', () => cutDrumClip(srcT, srcC, dstT, dstC))) return;
    noteUndoUnit(); S.undoSeqArpSnapshot = null;
    S.pendingDefaultSetParams.push({ key: 'drum_clip_cut', val: `${srcT} ${srcC} ${dstT} ${dstC}`, _local: true });
    /* The clip's program / bank travels with it (DSP clip_copy_program). */
    S.clipProgram[dstT][dstC] = S.clipProgram[srcT][srcC].slice();
    S.clipProgram[srcT][srcC] = [-1, -1, -1];
    /* The DSP MOVES the automation with the lanes (pa_move_clip); see
     * copyDrumClip for the re-read and the carry filter. */
    automationCarryFilter(srcT, srcC, dstT, dstC);
    automationNoteListChangedElsewhere();
    S.drumClipNonEmpty[dstT][dstC] = S.drumClipNonEmpty[srcT][srcC];
    S.drumClipNonEmpty[srcT][srcC] = false;
    if (srcC === S.trackActiveClip[srcT]) {
        for (let l = 0; l < DRUM_LANES; l++) {
            for (let s = 0; s < 256; s++) S.drumLaneSteps[srcT][l][s] = '0';
            S.drumLaneHasNotes[srcT][l] = false;
        }
        S.drumLaneLength[srcT] = 16;
        S.drumLaneTPS[srcT]    = 24;
    }
    if (dstC === S.trackActiveClip[dstT]) { S.pendingDrumResync = 2; S.pendingDrumResyncTrack = dstT; }
}

/* Clear all 8 tracks for a scene row (single atomic DSP write, JS mirror update). */
export function clearRow(rowIdx) {
    if (copyAskedAhead([4, 0, rowIdx], 'CLEAR', () => clearRow(rowIdx))) return;
    noteUndoUnit(); S.undoSeqArpSnapshot = null;
    S.pendingDefaultSetParams.push({ key: 'row_clear', val: String(rowIdx), _local: true });
    for (let t = 0; t < NUM_TRACKS; t++) {
        _markLocalTouch(t, rowIdx);   /* aftertouch wiped DSP-side; re-read to mirror */
        /* Every track's clip in this row is emptied, so every one's automation
         * goes. Safe for undo: `row_clear`'s undo_begin_row captures pa for
         * ALL NUM_TRACKS before this lands. */
        automationClearClipQueued(S.pendingDefaultSetParams, t, rowIdx);
        const len = S.clipLength[t][rowIdx];
        for (let s = 0; s < len; s++) S.clipSteps[t][rowIdx][s] = 0;
        /* an Audio clip keeps its sample and its length (row_clear) */
        const _au = isAudioTrack(t);
        S.clipNonEmpty[t][rowIdx] = _au ? !!(S.auInfo[t][rowIdx] && S.auInfo[t][rowIdx].name) : false;
        S.drumClipNonEmpty[t][rowIdx] = false;
        if (!_au) S.clipLoopStart[t][rowIdx] = 0;
        if (rowIdx === S.trackActiveClip[t]) {
            S.seqActiveNotes.clear(); S.seqLastStep = -1;
            S.trackCurrentPage[t] = 0;
            if (S.trackPadMode[t] === PAD_MODE_DRUM) S.drumLaneLoopStart[t] = 0;
            resetPerClipBankParamsToDefault(t);
            if (S.trackPadMode[t] === PAD_MODE_DRUM) {
                S.pendingDrumResync = 2; S.pendingDrumResyncTrack = t;
            }
        }
    }
}

/* Save the current S.activeBank into the outgoing track's per-track slot,
 * switch to newT, then restore the new track's stored bank into S.activeBank.
 * Existing post-switch validity checks (e.g. drum-track hidden banks → 0)
 * still apply to the loaded value. Use at every site that assigns S.activeTrack. */
export function _switchActiveTrack(newT) {
    /* A step-record session is bound to the track it was opened on — the
     * cursor, journal and checkpoint are all per-clip. Any track switch ends
     * it (the ONE owner is ui_record; this is a dispatch, not a writer). */
    stepRecExit();
    /* Held chord slots and modifiers belong to the track they were pressed on. */
    resetChordTransient();
    /* A track switch used to LEAVE sound mode from every screen (Josh,
     * 2026-08-24); since 2026-09-05 it FOLLOWS — see _follow below. SOUND +
     * CONFIG is a BANK and a bank is per-track, so the new
     * track lands on ITS bank; and because the bank RECORDS ITSELF in
     * trackActiveBank like every other one (Josh, 2026-08-25), "the new track
     * was left on SOUND + CONFIG" is just its stored bank reading BANK_SOUND —
     * no separate bit, and the screen is re-entered to draw it.
     *
     * ⭑ That memory is what retired the old FOLLOW. The follow existed so you
     * could switch tracks mid-edit and compare two sounds — but with the bank
     * remembered per track you get the same thing by putting both tracks on it,
     * and now Shift+pad, Shift+jog, the session launchers and the remote UI all
     * mean the same thing. Josh, ruling it: "if 2 sounds mid-edit need
     * comparing, both can just be set to the sound+config bank and they'll land
     * there from shift+pad just like they would from shift+scroll."
     *
     * Here rather than at the switch SITES because there are six of them, and
     * spreading this across them is what produced the earlier bugs of this
     * shape. ⚠ A GLOBAL bus (Master/Send FX) is excluded: it is not a track's
     * sound, so a track switch has nothing to say about it.
     *
     * LEAVING remembers, CLOSING forgets — hence the `leaving` exit, which
     * keeps the outgoing track's bank on BANK_SOUND instead of handing it back.
     * Before the switch, so sound mode's queued writes flush while the outgoing
     * track is still their target. */
    /* ⭑ THE FOLLOW (item 20, Josh, 2026-09-05: "Yes, follow into the editor",
     * then, from the batch pass: "tracks should switch under everything except
     * where it just doesn't make any sense, would cause problems, or isn't
     * feasible"): from EVERY sound-mode screen the switch FOLLOWS onto the
     * same kind of screen on the new track — see soundFollowTrack's plan. The
     * 08-24 close survives in exactly three places: a GLOBAL bus (not a
     * track's sound), a Conduct target (no sound to follow into), and while
     * the on-screen keyboard is up (an uncommitted name would be lost). The
     * "every track scrolled onto reports SOUND + CONFIG" worry that the 08-24
     * close answered is accepted with the ruling: the bank is recorded per
     * track, and that IS where those tracks were left. */
    /* ⚠ ACTIVE, not merely OPEN (device, 2026-09-05: "if I hold shift and
     * scroll quickly through tracks I get kicked into the sound menu … doesn't
     * happen if I scroll slowly"). Both sound banks open AT REST — a track
     * recorded on SOUND + CONFIG shows its gateway silently when you arrive
     * (soundResting). A fast scroll crosses such a track, the resting gateway
     * lands, and the NEXT detent then read "sound is open" and FOLLOWED — into
     * the following track's menu, active. Resting is not a screen you are in;
     * the follow is only for a screen you are in. */
    /* ⭑ A CARD does not follow (2026-09-24): the SOUND+CFG card and the MACROS
     * page are the track's BANK, and a track switch shows the new track's own
     * bank, as for every bank. Only a screen you are IN — the menu, an editor —
     * follows (09-05), and it changes no bank. */
    /* (Neither follows nor closes the GLOBAL macros: they belong to no track.) */
    const _follow = soundActive() && !soundOnCard() && !soundIsGlobal() && !soundGlobalMacros() && !isTextEntryActive() &&
                    S.trackPadMode[newT | 0] !== PAD_MODE_CONDUCT;
    if (soundOpen() && !soundIsGlobal() && !soundGlobalMacros() && !_follow) soundExit();
    /* The outgoing track remembers its bank, whatever it is. */
    S.trackActiveBank[S.activeTrack] = S.activeBank;
    /* Leaving a track leaves the AUTOMATION menu (Josh, 2026-09-25): coming
     * back shows the AUTOMATION card, one click from the list — never the
     * previous track's cursor, ops or lane still open on the steps. */
    if ((newT | 0) !== S.activeTrack) {
        autoBankReset(); autoLanePinClear();
        /* A door screen gives the track it borrowed from its bank back. */
        const r = S.doorReturn;
        if (r && r.track === S.activeTrack && S.activeBank === r.door) {
            S.trackActiveBank[r.track] = r.bank;
            S.bankCardLatched = r.latched;
            S.stepIntervalMode = false; S.altMode = false; S.knobAlt = 0;
        }
        S.doorReturn = null;
    }
    S.activeTrack = newT | 0;
    S.instrAbbrevAt = 0;                  /* the header's [instrument] follows the track */
    S.activeBank = S.trackActiveBank[S.activeTrack] | 0;
    /* IN BANK MODE ONLY: a track recorded on SOUND + CONFIG needs its gateway
     * card re-opened — sound mode standing at its prompt (BANKS[11] is a stub,
     * so the bank number alone draws nothing). At rest the bank arrives and
     * the overview shows, like every other bank (Josh, 2026-09-01, THE ONE
     * LAW) — holding the screen open at rest is what defeated the jog click's
     * `!soundActive()` gate. Same latch scope as ui_tick's invariant, which
     * would queue this itself a tick later; queued here too so the card never
     * shows a one-tick overview flash mid-switch.
     * Queued rather than opened here:
     * entry drives shadow_get/set_param traffic that must run on the tick
     * budget, which is what pendingSoundEnterTrack exists for — and tick's
     * handler already declines when sound mode is still open, so the routes
     * that FOLLOW the track (Shift+pad, launchers, remote UI) are unaffected.
     * SILENT: arriving is not a bank gesture, so the display window stays shut. */
    if (_follow) {
        /* The screen follows; the bank is the new track's own (2026-09-24). */
        soundFollowTrack(S.activeTrack);
    } else if (soundBankOnTrack(S.trackPadMode[S.activeTrack], S.activeBank, S.activeTrack)) {
        S.pendingSoundEnterTrack = S.activeTrack;
        S.pendingSoundEnterSilent = true;
    }
    /* Focused-clip-by-default: ONLY while transport is running — entering a track
     * launches its focused clip so it's live. While stopped we do NOT arm (passive
     * track-scrolling must not queue clips for the next transport start); the
     * displayed clip is instead armed at transport start (see _onCC_transport).
     * Skip if already live, in Session View, or if the focused clip has note
     * data (a clip intentionally left off must not be re-launched by scroll). */
    if (S.playing && !S.sessionView
            && !S.trackClipPlaying[S.activeTrack]
            && !S.trackWillRelaunch[S.activeTrack]
            && S.trackQueuedClip[S.activeTrack] === -1
            && _focusedClipIsEmpty(S.activeTrack)) {
        const _ac = S.trackActiveClip[S.activeTrack];
        host_module_set_param('t' + S.activeTrack + '_launch_keep', String(_ac));
        S.trackQueuedClip[S.activeTrack] = _ac;
    }
}

export function doDoubleFill() {
    const _t = S.activeTrack;
    if (S.trackPadMode[_t] === PAD_MODE_DRUM && S.activeBank === 7) {
        noteUndoUnit(); S.undoSeqArpSnapshot = null;
        host_module_set_param('t' + _t + '_all_lanes_double_fill', '1');
        S.pendingDrumResync = 2; S.pendingDrumResyncTrack = _t;
        showActionPopup('LOOP', 'DOUBLED');
        forceRedraw();
    } else if (S.trackPadMode[_t] === PAD_MODE_DRUM) {
        const _l   = S.activeDrumLane[_t];
        const _len = S.drumLaneLength[_t];
        /* MIRROR the DSP's guard, loop_start included: the DSP refuses
         * `ls + len*2 > 256` SILENTLY (sp_track_drum), so a JS check that
         * ignores the loop window pops LOOP DOUBLED and doubles the local
         * length while the engine kept the old one — a UI/DSP desync that
         * reads as "loop double not working" (found 2026-08-24 while chasing
         * exactly that report). Same fix on the melodic branch below. */
        if ((S.drumLaneLoopStart[_t] | 0) + _len * 2 > 256) {
            showActionPopup('CLIP FULL');
        } else {
            noteUndoUnit(); S.undoSeqArpSnapshot = null;
            host_module_set_param('t' + _t + '_l' + _l + '_loop_double_fill', '1');
            S.drumLaneLength[_t] = _len * 2;
            S.pendingDrumResync      = 2;
            S.pendingDrumResyncTrack = _t;
            showActionPopup('LOOP', 'DOUBLED');
            forceRedraw();
        }
    } else {
        const _ac  = effectiveClip(_t);
        const _len = S.clipLength[_t][_ac];
        /* loop_start included — see the drum branch's note. */
        if ((S.clipLoopStart[_t][_ac] | 0) + _len * 2 > 256) {
            showActionPopup('CLIP FULL');
        } else {
            noteUndoUnit(); S.undoSeqArpSnapshot = null;
            host_module_set_param('t' + _t + '_loop_double_fill', '1');
            S.clipLength[_t][_ac] = _len * 2;
            S.pendingStepsReread      = 2;
            S.pendingStepsRereadTrack = _t;
            S.pendingStepsRereadClip  = _ac;
            refreshPerClipBankParams(_t);
            showActionPopup('LOOP', 'DOUBLED');
            forceRedraw();
        }
    }
}

/* Reset NOTE FX, HARMZ, and MIDI DLY banks to DSP defaults for track t.
 * The pfx_reset push itself is deferred via pendingDefaultSetParams — when
 * called from a MIDI handler (jog click), a synchronous push competes with
 * the same-buffer MIDI delivery and is silently coalesced away, leaving DSP
 * with no reset despite the OLED reporting success. The delay_level=127
 * override is queued after the reset so it lands on a later tick (DSP zeros
 * delay_level during the reset). */
export function resetFxBanks(t) {
    noteUndoUnit();
    if (S.trackPadMode[t] === PAD_MODE_DRUM) {
        const lane = S.activeDrumLane[t];
        S.pendingDefaultSetParams.push({ key: 't' + t + '_l' + lane + '_pfx_reset', val: '1' });
        S.pendingDefaultSetParams.push({
            key: 't' + t + '_l' + lane + '_pfx_set',
            val: 'delay_level 127'
        });
    } else {
        S.pendingDefaultSetParams.push({ key: 't' + t + '_pfx_reset', val: '1' });
        const _ac = S.trackActiveClip[t];
        S.pendingDefaultSetParams.push({
            key: 't' + t + '_c' + _ac + '_pfx_set',
            val: 'delay_level 127'
        });
        /* Reset SEQ ARP step params (step vel levels, per-step intervals,
         * loop length) — DSP-side clip_pfx_params_init handles these on
         * pfx_reset; mirror in JS so the overlay reflects defaults. */
        for (let s = 0; s < 8; s++) {
            S.seqArpStepVel[t][_ac][s] = 4;
            S.seqArpStepInt[t][_ac][s] = 0;
        }
        S.seqArpStepLoopLen[t][_ac] = 8;
    }
    const targets = [1, 2, 3, 4];
    for (let bi = 0; bi < targets.length; bi++) {
        const b = targets[bi];
        for (let k = 0; k < 8; k++) {
            const pm = BANKS[b].knobs[k];
            if (!pm) continue;
            S.bankParams[t][b][k] = pm.def;
        }
    }
    /* ⭐ THE GENERAL RULE (Josh, 2026-09-12): automation follows the thing it
     * automates, so resetting these banks' params takes THEIR automation —
     * and only theirs. The same `targets` list drives both, so a bank added
     * to the reset cannot be forgotten here. `pfx_reset` above already took
     * the undo snapshot (sp_track_misc.c), which is why this books none. */
    automationClearBanksQueued(S.pendingDefaultSetParams, t, effectiveClip(t), targets);
    S.screenDirty = true;
}

/* Reset ARP IN (TARP, bank 5) for a melodic track to DSP defaults.
 * Issues a single tN_tarp_reset which the DSP handler resolves via
 * arp_init_defaults + held-buffer clear + silence. JS mirrors are
 * zeroed in parallel so the bank overview reflects defaults immediately. */
export function resetTarp(t) {
    /* ⭐ UNDOABLE, and it was WORSE than un-undoable before (Josh, 2026-09-13).
     * This used to call noteUndoUnit() while taking NO DSP snapshot — ARP IN lives
     * in `tr->tarp*`, per TRACK, outside every clip — so pressing Undo reverted
     * whatever unrelated clip edit still sat in the DSP's one-deep slot. A JS unit
     * fixes both halves at once: Undo restores these values and does not touch the
     * DSP. ⓘ ARP IN is not automatable (BANK_AUTOMATION_DENY), so the clear below
     * finds nothing and books no checkpoint — which is why a pure JS unit is right
     * here and a patch is not. */
    const _before = {
        params: S.bankParams[t][5].slice(),
        vel: S.tarpStepVel[t].slice(),
        int: S.tarpStepInt[t].slice(),
        loop: S.tarpStepLoopLen[t],
    };
    /* Redo resets the DSP too: resetTarpValues is the UI's half alone, so a
     * Redo of it once showed the defaults while the arp kept the old values. */
    markJsUndo('arp in',
        function () { tarpApplyValues(t, _before); },
        function () {
            S.pendingDefaultSetParams.push({ key: 't' + t + '_tarp_reset', val: '1' });
            resetTarpValues(t);
            S.tarpHeldNotes[t].clear();   /* the engine's reset drops its latched notes too */
            S.screenDirty = true;
        });
    S.pendingDefaultSetParams.push({ key: 't' + t + '_tarp_reset', val: '1' });
    resetTarpValues(t);
    S.tarpHeldNotes[t].clear();      /* transient: not captured, not restored */
    /* ARP IN's own params, so ARP IN's own automation. */
    automationClearBanksQueued(S.pendingDefaultSetParams, t, effectiveClip(t), [5]);
    S.screenDirty = true;
}

/* The value half of the reset, so undo's REDO is the same code the gesture ran. */
function resetTarpValues(t) {
    for (let k = 0; k < 8; k++) {
        const pm = BANKS[5].knobs[k];
        if (pm) S.bankParams[t][5][k] = pm.def;
    }
    for (let s = 0; s < 8; s++) {
        S.tarpStepVel[t][s] = 4;
        S.tarpStepInt[t][s] = 0;
    }
    S.tarpStepLoopLen[t] = 8;
}

/* Put captured ARP IN values back — through the SAME set_param keys a knob turn
 * uses, because nothing in the DSP holds a snapshot of them. */
function tarpApplyValues(t, b) {
    for (let k = 0; k < 8; k++) {
        const pm = BANKS[5].knobs[k];
        if (!pm) continue;
        S.bankParams[t][5][k] = b.params[k];
        applyBankParam(t, 5, k, b.params[k]);
    }
    for (let s = 0; s < 8; s++) {
        S.tarpStepVel[t][s] = b.vel[s];
        S.tarpStepInt[t][s] = b.int[s];
        S.pendingDefaultSetParams.push({ key: 't' + t + '_tarp_step_vel', val: s + ' ' + b.vel[s] });
        S.pendingDefaultSetParams.push({ key: 't' + t + '_tarp_step_int', val: s + ' ' + b.int[s] });
    }
    S.tarpStepLoopLen[t] = b.loop;
    S.pendingDefaultSetParams.push({ key: 't' + t + '_tarp_step_loop_len', val: String(b.loop) });
    S.screenDirty = true;
}

/* ⭐ SEQ ARP (bank 4) IS HERE, and its absence is why melodic drifted.
 * `pfx_seq_arp_reset` has always existed (dsp/seq8_set_param.c) — it resets
 * style, rate, octaves, gate, steps mode, retrigger, sync and the 8 step
 * velocities, then silences the arp and re-inits it. Without bank 4 in this
 * map, the only thing that would reset SEQ ARP was the whole-chain
 * `pfx_reset`, so the melodic Delete + jog click reached for resetFxBanks and
 * quietly reset FOUR banks whatever bank you were on — doing Shift's job and
 * contradicting the manual. [[bank-reset-resets-the-bank-you-are-on]] */
export function resetSingleFxBank(t, bankIdx) {
    const dspCmd = { 1: 'pfx_noteFx_reset', 2: 'pfx_harm_reset', 3: 'pfx_delay_reset',
                     4: 'pfx_seq_arp_reset' }[bankIdx];
    if (!dspCmd) return;
    noteUndoUnit();
    if (S.trackPadMode[t] === PAD_MODE_DRUM) {
        const lane = S.activeDrumLane[t];
        /* Defer the reset push (same coalescing concern as resetFxBanks). */
        S.pendingDefaultSetParams.push({ key: 't' + t + '_l' + lane + '_pfx_set', val: dspCmd + ' 1' });
        if (bankIdx === 3) {
            S.pendingDefaultSetParams.push({
                key: 't' + t + '_l' + lane + '_pfx_set',
                val: 'delay_level 127'
            });
        }
    } else {
        S.pendingDefaultSetParams.push({ key: 't' + t + '_' + dspCmd, val: '1' });
        if (bankIdx === 3) {
            const _ac = S.trackActiveClip[t];
            S.pendingDefaultSetParams.push({
                key: 't' + t + '_c' + _ac + '_pfx_set',
                val: 'delay_level 127'
            });
        }
    }
    for (let k = 0; k < 8; k++) {
        const pm = BANKS[bankIdx].knobs[k];
        if (!pm) continue;
        S.bankParams[t][bankIdx][k] = pm.def;
    }
    /* ONE bank reset takes ONE bank's automation — the control that the rule
     * is "the params THAT BANK owns" and not "everything". */
    automationClearBanksQueued(S.pendingDefaultSetParams, t, effectiveClip(t), [bankIdx]);
    S.screenDirty = true;
}

/* ==========================================================================
 * RESETTING A BANK — the ONE owner of "what does resetting this bank mean"
 *
 * ⭐ THE MODEL (Josh, 2026-09-12): `Delete + jog click` resets THE BANK YOU ARE
 * ON, and its automation goes with it. `Shift + Delete + jog click` puts the
 * sequencer's MIDI FX chain back to a baseline — banks 1..4 — and nothing that
 * defines the clip itself.
 *
 * ⚠⚠ WHY THIS EXISTS RATHER THAN A CALL AT EACH GESTURE SITE. The melodic
 * `Delete + jog click` used to call resetFxBanks(), which resets banks 1-4
 * WHATEVER bank you were on — doing Shift's job, contradicting the manual
 * ("Reset every parameter in the active bank"), and silently taking three other
 * banks' automation with it once automation started following. It drifted
 * because the answer lived at four call sites; it lives here now.
 * [[schwung-give-recurring-state-an-owner]]
 *
 * ⛔ STEP IS NEVER RESET. Josh, 2026-09-12: "step bank IS the sequencer data, so
 * we shouldn't ever clear anything there." Clearing notes has its own gestures,
 * with the blast radius to match.
 * ⏸ ALL LANES (7) is left exactly as it was — it is mainly macro controls across
 * 32 lanes, several reading a -1 sentinel rather than a value, so "default" is
 * not a thing it has (Josh, 2026-09-12).
 * ⛔ ARP IN (5) resets here but is NOT automatable at all — its params are
 * per-TRACK while a lane is per-CLIP (see BANK_MACRO_ALLOW).
 *
 * Returns the bank's own name for the popup, or null when nothing was reset.
 * ⭑ The popup NAMES the bank on purpose: a generic "BANK RESET" is exactly how
 * the four-bank bug hid for months — it told the user nothing about scope.
 */
export function resetBankParams(t, bank) {
    /* ⛔ STEP first, and explicitly. ⚠ HONEST NOTE: with the dispatcher as it
     * stands this line is REDUNDANT — STEP is bank 12, so it falls past the
     * ranges below and returns null anyway, and mutating this line away does
     * NOT fail the suite (checked 2026-09-12). It is here for the slice that
     * adds SOUND / MACROS / AUTOMATION, where a generic path could otherwise
     * reach STEP. The test drives the gesture on STEP and pins the BEHAVIOUR;
     * do not read it as proving this guard. */
    if (bank === BANK_STEP) return null;             /* the sequence itself */
    if (bank >= 1 && bank <= 4) { resetSingleFxBank(t, bank); return BANKS[bank].name; }
    /* Bank 5 is a different bank on a drum track: RPT GROOVE, not LIVE ARP.
     * ⚠ It used to reset the drum track's live arp — which no drum screen
     * shows — and pop "LIVE ARP RESET" while the groove on screen stayed put. */
    if (bank === 5 && S.trackPadMode[t] === PAD_MODE_DRUM) {
        resetRptGroove(t, S.activeDrumLane[t]);
        return bankDisplayName(PAD_MODE_DRUM, 5);
    }
    if (bank === 5)             { resetTarp(t);             return BANKS[5].name; }
    /* PAD MODE: the current mode's settings; not a DSP bank, so no automation. */
    if (bank === BANK_PADMODE && S.trackPadMode[t] === PAD_MODE_MELODIC_SCALE) return resetPadModeBank(t);
    return null;                                     /* 0, 7, SOUND, MACROS, AUTOMATION: own paths */
}

/* RPT GROOVE: one drum lane's repeat groove (gate mask, its length, and the
 * per-step velocity and nudge) back to the defaults. Not automatable, so there
 * is no automation to follow it. The DSP write is queued, not sent: this runs
 * from the jog handler, where a synchronous set_param would coalesce. */
export function resetRptGroove(t, lane) {
    S.drumRepeatGate[t][lane]    = 0xFF;
    S.drumRepeatGateLen[t][lane] = 8;
    for (let s = 0; s < 8; s++) {
        S.drumRepeatVelScale[t][lane][s] = 255;
        S.drumRepeatNudge[t][lane][s]    = 0;
    }
    S.pendingDefaultSetParams.push({ key: 't' + t + '_l' + lane + '_repeat_groove_reset', val: '1' });
    S.screenDirty = true;
}

/* Shift + Delete + jog click: the sequencer's MIDI FX chain, and only that.
 * Banks 1-4 come back as one whole-chain `pfx_reset` (cheaper than four verbs,
 * and it is exactly those four), with their automation following.
 * ⛔ NOT bank 0 / drum lane / ALL LANES (they define the clip, not the MIDI
 * processing), NOT ARP IN (not automatable; reset it from its own bank), and
 * NOT SOUND / MACROS / AUTOMATION (those can affect SOUND, not just MIDI out).
 * All four exclusions are Josh's, 2026-09-12. */
export function resetMidiFxChain(t) {
    resetFxBanks(t);
    return 'FX CHAIN';
}

/* Conductor bank knob: knob k edits dAVEBOx track k's per-Conductor-clip value.
 * The Conductor's own track cell is inert. `delta` is signed knob detents.
 * RESPONDER/WHEN are single-fire toggles (any nonzero turn flips the value once);
 * OCTAVE increments/decrements by 1 per detent, clamped -4..+4. The JS mirror is
 * authoritative; we push the absolute new value per-Conductor-clip (tN_* key,
 * reaches DSP reliably; last-wins-per-buffer is correct since we push the final
 * value the mirror tracks). */
export function applyConductGridKnob(bank, k, delta) {
    if (delta === 0) return;
    /* While these banks are active, S.activeTrack IS the Conductor (the bank is
     * gated on trackPadMode[activeTrack]===CONDUCT). Use it + its live active
     * clip directly, rather than the S.conductorTrack / S.condActiveClip mirrors
     * which can be stale or -1 (e.g. a flaky single-tick load readback). */
    const N = S.activeTrack, c = S.trackActiveClip[N] | 0;
    if (N < 0 || S.trackPadMode[N] !== PAD_MODE_CONDUCT) return;
    if (k === N) return;                          /* own cell inert */
    /* Drum tracks never respond to the Conductor — all three per-track banks
     * (Responder/Octave/When) are non-editable ("--") for them. */
    if (S.trackPadMode[k] === PAD_MODE_DRUM) return;
    if (bank === BANK_RESPONDER) {
        S.condResp[c][k] = S.condResp[c][k] ? 0 : 1;     /* single-fire toggle */
        host_module_set_param('t' + N + '_c' + c + '_cond_resp', k + ' ' + S.condResp[c][k]);
    } else if (bank === BANK_OCTAVE) {
        const nv = Math.max(-4, Math.min(4, (S.condOct[c][k] | 0) + (delta > 0 ? 1 : -1)));
        S.condOct[c][k] = nv;
        host_module_set_param('t' + N + '_c' + c + '_cond_oct', k + ' ' + nv);
    } else if (bank === BANK_WHEN) {
        S.condWhen[c][k] = S.condWhen[c][k] ? 0 : 1;     /* single-fire toggle */
        host_module_set_param('t' + N + '_c' + c + '_cond_when', k + ' ' + S.condWhen[c][k]);
    }
    S.screenDirty = true;
    forceRedraw();
}
