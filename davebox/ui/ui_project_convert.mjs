/* ui_project_convert.mjs — CONVERT THIS PROJECT: with Move, or without it.
 *
 * Josh, 2026-12-05: a project's mode is fixed when it is made, and the Project
 * menu "converts either way" — on purpose, never as a side effect.
 *
 * To Move: the tag changes and the session starts again. Nothing else does.
 *
 * To native: a track that plays a Move instrument (its own, or the one of a
 * track it follows) has nothing to play it there, so it is asked about first:
 *   Freeze   each of those tracks' clips is recorded and the track becomes
 *            Audio — Flatten (ui_audio_convert), its effects copied and live;
 *   Drop     the track becomes a Schwung track with nothing loaded, and KEEPS
 *            its notes. A track that follows it goes on following it.
 * Every take is recorded before anything changes, so Back (or a take that
 * fails) leaves the project as it was. Then a Save state snapshot, so that
 * converting back to Move and loading it brings back what this replaced: a
 * native session never touches the Move song or the Move effects' files.
 * Then the tracks, one at a time, the tag, and the restart. The tag comes
 * LAST: stopped anywhere before it, this is still a project that opens with
 * Move.
 *
 * Followers are converted before the tracks they follow: Flatten copies the
 * effects of what a track plays, and reads them off the followed track.
 *
 * The engine refuses to record a muted track, and refuses under Clock Follow,
 * so both are lifted for the takes and put back after them. */

import * as os from 'os';
import { S } from './ui_state.mjs';
import { NUM_TRACKS, INSTR_NONE, PAD_MODE_AUDIO, PAD_MODE_CONDUCT, padSampled } from './ui_constants.mjs';
import { auConvertStart, auConvertHasNotes, auConvertSource, playsMove } from './ui_audio_convert.mjs';
import { applyInstrChoice, applyTrackConfig } from './ui_dsp_bridge.mjs';
import { projectIdOfEntry, saveState, snapshotLabel, showActionPopupFor } from './ui_persistence.mjs';
import { reopenInMode, showMenuInfo } from './ui_dialogs.mjs';
import { dropForRoute } from './ui_sound.mjs';
import { engineSaveState } from './ui_engine.mjs';
import { songOwnClipsOn } from './ui_song.mjs';

export const CONVERT_ROW = () => (S.nativeMode ? 'Convert to Move...' : 'Convert to Native...');

/* What leaving Move means here: `move`, the tracks routed to it; `play`, the
 * tracks with notes that a Move instrument sounds, followers first; `regions`,
 * whether a unique song region holds its own copy of one of those. */
export function convertPlan() {
    const move = [], follow = [], own = [];
    for (let t = 0; t < NUM_TRACKS; t++) {
        const r = S.trackRoute[t] | 0, pm = S.trackPadMode[t];
        if (r === 1) move.push(t);
        if (pm === PAD_MODE_CONDUCT || padSampled(pm) || !playsMove(t)) continue;
        if (auConvertSource(t, true, false) < 0 || !auConvertHasNotes(t)) continue;
        (r === 1 ? own : follow).push(t);
    }
    const play = follow.concat(own);
    return { move, play, regions: songOwnClipsOn(play) };
}

const names = (list) => (list.length === 1 ? 'Track ' : 'Tracks ') +
                        list.slice().sort((a, b) => a - b).map((t) => t + 1).join(' ');

function ask(title, lines, yes) { S.menuAsk = { title, lines, yes }; S.menuAskSel = 1; S.screenDirty = true; }

/* The menu row. */
export function requestProjectConvert() {
    if (S.projectConvert) return;
    if (S.playing || S.recordArmed || S.recordCountingIn) { showMenuInfo('Stop playback', 'to convert the', 'project.'); return; }
    if (S.resampleTake || S.pendingTrackConvert || S.auApply || S.exportFlatten) { showMenuInfo('Something is still', 'recording.'); return; }
    if (S.nativeMode) {
        ask('CONVERT TO MOVE', ['Run this project with Move?', 'dAVEBOx restarts.'], () => begin('move', false));
        return;
    }
    const plan = convertPlan();
    if (!plan.play.length) {
        ask('CONVERT TO NATIVE', ['Run it without Move?',
            plan.move.length ? names(plan.move) + ' will have no instrument.' : 'dAVEBOx restarts.'], () => begin('native', false));
        return;
    }
    S.menuAsk = { title: 'CONVERT TO NATIVE',
                  lines: ['Move plays ' + names(plan.play) + '.', 'Freeze to audio, or drop the instruments?'],
                  buttons: ['Freeze', 'Drop', 'Cancel'],
                  pick: (i) => { if (i === 0) askFreeze(plan); else if (i === 1) begin('native', false); } };
    S.menuAskSel = 2;                              /* opens on Cancel */
    S.screenDirty = true;
}

/* What Freeze cannot carry, said before it starts. */
function askFreeze(plan) {
    const go = () => begin('native', true);
    if (plan.regions) ask('SONG REGIONS', ['Regions with clips of their own lose ' + names(plan.play) + '.', 'Freeze anyway?'], go);
    else go();
}

function begin(to, freeze) {
    /* asked again here: a dialog can stay up while the project moves on */
    if (S.playing || S.resampleTake || S.projectConvert) { showMenuInfo('Stop playback', 'to convert the', 'project.'); return; }
    const plan = to === 'native' ? convertPlan() : { move: [], play: [] };
    /* Drop leaves a follower following: only the Move tracks change */
    const todo = freeze ? plan.play.concat(plan.move.filter((t) => plan.play.indexOf(t) < 0)) : plan.move;
    S.projectConvert = { to, project: projectIdOfEntry(S.currentSetUuid), todo, i: 0, takes: {}, record: freeze ? plan.play.slice() : [],
                         phase: to === 'move' ? 'reopen' : freeze ? 'lift' : 'snapshot', was: null, gap: 0 };
    S.globalMenuOpen = false;
    hold();
}
/* The surface is held as for any take (ui_resample resampleModalCC). */
function hold() { if (!S.resampleTake) S.resampleTake = { convert: true, projectConvert: true }; }

const push = (key, val) => S.pendingDefaultSetParams.push({ key, val });
const quiet = () => !S.pendingDefaultSetParams.length && !S.clearDrainHold;

function lift(j) {
    j.was = { muted: S.trackMuted.slice(), soloed: S.trackSoloed.slice(), follow: !!S.clockFollowOn };
    if (j.was.muted.some((v) => v) || j.was.soloed.some((v) => v)) {
        S.trackMuted.fill(false); S.trackSoloed.fill(false);
        push('mute_all_clear', '1');
    }
    if (j.was.follow) { S.clockFollowOn = false; push('clock_follow_on', '0'); }
}
function putBack(j) {
    const w = j.was;
    if (!w) return;
    j.was = null;
    for (let t = 0; t < NUM_TRACKS; t++) {
        if (w.muted[t])  { S.trackMuted[t] = true;  push('t' + t + '_mute', '1'); }
        if (w.soloed[t]) { S.trackSoloed[t] = true; push('t' + t + '_solo', '1'); }
    }
    if (w.follow) { S.clockFollowOn = true; push('clock_follow_on', '1'); }
}

/* Before a track has changed: as it was. After: the snapshot has it. */
function stop(j, ...lines) {
    putBack(j);
    if (j.phase !== 'tracks' && j.phase !== 'reopen')
        for (const t of Object.keys(j.takes))
            for (const k of j.takes[t]) { try { os.remove(k.path); } catch (e) { /* never written */ } }
    S.projectConvert = null;
    S.resampleTake = null;
    console.log('[project] not converted (' + j.phase + '): ' + lines.join(' / '));
    showActionPopupFor(4000, 'NOT CONVERTED', ...lines);
}

function takesOf(j, t) {
    /* Warm-up on, as Flatten's own default for a Move instrument */
    S.auConvertSrc = -1; S.auConvertBypass = false; S.auConvertWarm = true;
    auConvertStart(t, (takes, ...lines) => {
        if (S.projectConvert !== j) return;
        if (!takes) { stop(j, ...lines); return; }
        j.takes[t] = takes;
        j.phase = 'record';
        hold();
    });
}

function leaveMove(t) {
    if (S.trackPadMode[t] === PAD_MODE_CONDUCT || padSampled(S.trackPadMode[t])) applyTrackConfig(t, 'route', 0);
    else applyInstrChoice(t, INSTR_NONE);
    dropForRoute(t, 0);
}

/* Every tick while a project converts. */
export function projectConvertTick() {
    const j = S.projectConvert;
    if (!j) return;
    /* the project went away under it (the open entry is a slot: resolve it) */
    const open = projectIdOfEntry(S.currentSetUuid);
    if (!open || open !== j.project || S.awaitingProjectSelect) {
        S.projectConvert = null; S.resampleTake = null;
        return;
    }
    switch (j.phase) {
    case 'lift':
        lift(j);
        j.phase = 'record';
        return;
    case 'record': {
        if (!quiet()) return;
        if (S.resampleTake && S.resampleTake.cancel) { stop(j, 'Cancelled'); return; }
        const t = j.record.shift();
        if (t === undefined) { putBack(j); j.phase = 'snapshot'; return; }
        j.phase = 'taking';
        S.resampleTake = null;
        takesOf(j, t);
        return;
    }
    case 'snapshot':
        if (!quiet() || S.pendingSuspendSave || S.pendingSnapshotCopy) return;
        showActionPopupFor(60000, 'CONVERTING', 'Saving a snapshot');
        j.phase = 'snapshotting';
        S.pendingSnapshotCopy = { id: String(Date.now()), label: snapshotLabel() + ' Move',
                                  done: (ok) => {
                                      if (S.projectConvert !== j) return;
                                      if (ok) j.phase = 'tracks'; else stop(j, 'No snapshot saved');
                                  } };
        saveState();
        return;
    case 'tracks': {
        /* one track at a time: each lands, its clips load their takes and its
         * copied effects their state, before the next */
        if (!quiet() || S.pendingTrackConvert || S.auApply || S.auPicks.length || S.flatPending.length || S.pendingSuspendSave) { j.gap = 2; return; }
        if (j.gap > 0) { j.gap--; return; }
        if (j.freezing !== undefined) {
            const t = j.freezing;
            if (S.trackPadMode[t] !== PAD_MODE_AUDIO) { stop(j, names([t]) + ' did not freeze.', 'Load state has it all.'); return; }
            dropForRoute(t, 0);
            j.freezing = undefined;
            j.gap = 2;
            return;
        }
        if (j.i >= j.todo.length) { j.phase = 'reopen'; return; }
        const t = j.todo[j.i++];
        showActionPopupFor(60000, 'CONVERTING', names([t]));
        const takes = j.takes[t];
        if (takes && takes.length) {
            j.freezing = t;
            S.pendingTrackConvert = { t, toAudio: true, bypassFx: false, takes };
        } else if ((S.trackRoute[t] | 0) === 1) leaveMove(t);
        j.gap = 2;
        return;
    }
    case 'reopen':
        engineSaveState();
        if (!reopenInMode(j.to)) { stop(j, 'Could not restart it.', 'It still opens as before.'); return; }
        S.projectConvert = null;
        S.resampleTake = null;
    }
}
