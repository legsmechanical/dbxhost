/* ui_audio_rec.mjs — Rec on an Audio track records the Move's INPUT into its
 * clip (the engine: dsp/seq8_audio_rec.c; Josh's model, 2026-11-12).
 *
 *   - an empty clip records until Rec again, to the next bar; a clip with a
 *     sample records a LAYER its length (the clip as heard + the input), and
 *     Rec again punches out;
 *   - stopped: the count-in (MIDI's), then the top; playing: it waits for the
 *     clip's next loop (the next bar on an empty clip) — WAIT on the screen;
 *   - the input is heard through the track while the take runs;
 *   - when the host has written the file it becomes the clip's sample, one undo
 *     step. A cancelled or failed take's file is removed;
 *   - in a song region (the region clip editor, or Track View while the song
 *     plays a unique one) the take is the region's: the engine says whose the
 *     clip is, or why not (au_rec_ask), waits for the region to come round, and
 *     a unique region's copy takes one pass of it and loads it as Resample In
 *     place does (song_comps answers).
 *
 * A Slicer keeps Rec for its chops (Josh: "Audio tracks only"). */

import * as os from 'os';
import { S, noteUndoUnit } from './ui_state.mjs';
import { showActionPopup, showActionPopupFor } from './ui_persistence.mjs';
import { CLIP_HID0, clipLetter } from './ui_constants.mjs';
import { isAudioTrack, auInfo, auMarkStale, dspAnswer, auSeqClipOf } from './ui_audio.mjs';
import { sanitizeName } from './ui_export.mjs';
import { nowMs } from './ui_clock.mjs';
import { disarmRecord } from './ui_record.mjs';
import { forceRedraw, invalidateLEDCache } from './ui_leds.mjs';
import { auIn, auInRead } from './ui_audio_input.mjs';
import { songClipEdLabel } from './ui_song.mjs';
import { parseSongComps } from './ui_song_bake.mjs';
import { automationNoteListChangedElsewhere } from './ui_automation.mjs';
import { confirmLineInput, feedbackGateActive, feedbackGateDraw, feedbackGateInput }
    from '/data/UserData/schwung/shared/feedback_gate.mjs';

/* the engine's states (seq8_audio_rec.c) */
const AR_ARMED = 1, AR_RECORDING = 2, AR_ENDING = 3, AR_DONE = 4, AR_CANCELLED = 5, AR_FAILED = 6;
const AR_ERR_TRACK = 1, AR_ERR_BUSY = 2, AR_ERR_LOADING = 3, AR_ERR_SAMPLER = 4, AR_ERR_SILENT = 6, AR_ERR_CAP = 7,
      AR_ERR_GONE = 12;
/* a song region's refusals, after CAN NOT RECORD */
const REGION_ERR = { 8: 'REGION IS LINKED', 9: 'MERGE NOT RENDERED', 10: 'REGION TOO LONG', 11: 'REGION TOO SHORT', 12: 'TRY AGAIN' };
const RG_OWN = 1;                /* SONG_AR_OWN: a unique region's own copy */
const LOAD_MS = 20000;           /* the take loading into its region */

/* Frames from feeding the slot to reading it back at the input: the engine
 * reads the take's input that much later. MEASURED on a Move, 2026-11-12, with
 * a cable from the headphone out to the line in: a click fed at the take's top
 * came back 599 frames later (13.6 ms) on every beat of 7 takes, at 120 and
 * 90 bpm, to the frame; with 599 set, every click lands on its beat. */
export const AU_REC_LATENCY = 599;

const POLL_MS = 60;

/* 3B; a unique region's copy by its region, 3 U2 (ui_resample's) */
function clipName(t, c) { return (t + 1) + (c >= CLIP_HID0 ? ' ' + (songClipEdLabel() || 'U') : clipLetter(c)); }

/* Whose clip Rec would record into: { err, kind (0: a Session clip, as ever),
 * bars (a region's take, rounded up) }. */
function askRegion(t, c) {
    const v = dspAnswer('t' + t + '_au_rec_ask_' + c);
    const a = v ? v.split(' ').map((x) => parseInt(x, 10)) : [];
    if (a.length !== 3 || a.some((x) => !(x >= 0))) return { err: S.songClipEd || c >= CLIP_HID0 ? AR_ERR_GONE : 0, kind: 0, bars: 0 };
    return { err: a[0], kind: a[1], bars: Math.ceil(a[2] / 384) };
}

function freePath(base, dir) {
    for (let n = 1; n <= 99; n++) {
        const p = dir + '/' + base + (n > 1 ? ' ' + n : '') + '.wav';
        const [st] = os.stat(p);
        if (!st) return p;
    }
    return null;
}
function samplerBusy() { try { return !!host_sampler_is_recording(); } catch (e) { return false; } }
function removeFile(p) { try { os.remove(p); } catch (e) { /* never written */ } }

/* Is a take running (armed, counting in, recording, or waiting to land)? */
export function auRecActive() { return !!S.auRec; }

/* The engine's answer: [state, track, clip, done, total, peak, err, ticks]. */
function readStatus() {
    const v = dspAnswer('t0_au_rec');
    if (!v) return null;
    return v.split(' ').map((x) => parseInt(x, 10) | 0);
}

/* The Rec button. True when it was this take's (or an Audio track's). */
export function auRecPress() {
    if (S.auRec) {
        const r = S.auRec;
        if (r.phase === 'landing') return true;
        if (S.recordCountingIn) {
            disarmRecord();                               /* the count-in's cancel cancels the take */
            host_module_set_param('t' + r.t + '_au_rec_cancel', '1');
        } else {
            host_module_set_param('t' + r.t + '_au_rec_stop', '1');
            r.stopAsked = true;
        }
        forceRedraw();
        return true;
    }
    const t = S.activeTrack;
    if (!isAudioTrack(t)) return false;
    /* the clip on screen: stopped, the queued one (as the editor shows it, and
     * as a MIDI take picks it) — the active one would be replaced at Play,
     * and the take dropped with it */
    const c = auSeqClipOf(t);
    if (auInfo(t, c).state === 1) { showActionPopupFor(2000, 'RECORD', 'Sample loading'); return true; }
    const rg = askRegion(t, c);
    if (rg.err) { showActionPopup('CAN NOT RECORD', REGION_ERR[rg.err] || 'TRY AGAIN'); return true; }
    confirmLineInput('Record', (ok) => { if (ok) armTake(t, c, rg); forceRedraw(); });
    forceRedraw();
    return true;
}

function armTake(t, c, rg) {
    const dir = dspAnswer('t' + t + '_au_dir') || '';
    if (!dir) { showActionPopupFor(2500, 'RECORD', 'No project'); return; }
    const bpm = (S.bpmMirror > 0 && isFinite(S.bpmMirror)) ? S.bpmMirror : 120;
    const path = freePath(sanitizeName(S.currentSetName) + ' ' + clipName(t, c) + ' rec ' + Math.round(bpm) + 'bpm', dir);
    if (!path) { showActionPopupFor(2500, 'RECORD', 'No free name'); return; }
    host_module_set_param('t' + t + '_au_rec_arm', c + ' ' + AU_REC_LATENCY + ' |' + path);
    const layer = !!auInfo(t, c).name;
    /* the bars an empty clip's pads count: its Length, or its region's */
    const len = layer || rg.kind === RG_OWN ? 0 : [0, 1, 2, 4, 8][(auIn(t).len ?? (auInRead(t) || { len: 0 }).len) % 5];
    S.auRec = { t, c, path, phase: 'armed', layer, at: nowMs(), polled: 0, stopAsked: false, name: clipName(t, c),
                region: rg.kind,
                lenBars: layer ? 0 : rg.kind ? Math.min(len || rg.bars, rg.bars) : len };
    if (!S.playing) {
        /* MIDI's count-in: its screen, its click; the engine starts the clip */
        S.recordArmed        = true;
        S.recordArmedLive    = false;
        S.recordCountingIn   = true;
        S.recordArmedTrack   = t;
        S.countInStartMs     = nowMs();
        S.countInBeatStartMs = nowMs();
        S.countInQuarterMs   = 60000 / bpm;
        S.pendingDefaultSetParams.push({ key: 'record_count_in', val: String(t) });
    } else if (!rg.kind && !S.trackClipPlaying[t] && S.trackQueuedClip[t] !== c) {
        /* the take is the clip's while it plays: start it */
        S.pendingDefaultSetParams.push({ key: 't' + t + '_launch_keep', val: String(c) });
        S.trackQueuedClip[t] = c;
    }
}

/* The take of a region's own copy, its file written: into the region (the
 * engine answers the ask, then the load: song_comps, as a Bake's). */
function landRegion(r, now) {
    if (now - r.at > LOAD_MS) {                  /* (its load may yet land: the file stays) */
        S.auRec = null; invalidateLEDCache();
        showActionPopupFor(2500, 'RECORD', 'No response');
        forceRedraw();
        return;
    }
    const a = parseSongComps(dspAnswer('song_comps'));
    if (!a) return;
    if (r.seq < 0) {                             /* the last one's answer: what follows it is this one's */
        r.seq = a.seq;
        host_module_set_param('t' + r.t + '_au_rec_land', String(r.c));
        return;
    }
    if (a.seq === r.seq || a.ok === 1) return;
    S.auRec = null; invalidateLEDCache();
    if (a.ok !== 2) {
        removeFile(r.path);
        showActionPopupFor(2500, 'RECORD', a.ok === 0 ? 'Region changed' : 'The take did not load');
        forceRedraw();
        return;
    }
    noteUndoUnit(); S.undoSeqArpSnapshot = null;
    S.auInfo[r.t][r.c] = null;
    auMarkStale(r.t, r.c);
    automationNoteListChangedElsewhere();        /* (its own lanes went with the settings the take holds) */
    S.pendingBankRefresh = r.t;
    S.pendingStepsReread = 2; S.pendingStepsRereadTrack = r.t; S.pendingStepsRereadClip = r.c;
    showActionPopupFor(2000, 'RECORDED', r.name);
    forceRedraw();
}

/* A project switch: a take still landing belonged to the last one (one armed
 * or recording the engine cancels itself, and the tick says so). */
export function auRecProjectReset() {
    if (S.auRec && S.auRec.phase === 'landing') { S.auRec = null; invalidateLEDCache(); }
}

/* Every tick: the take's progress, its end, its landing. */
export function auRecTick() {
    const r = S.auRec;
    if (!r) return;
    /* the count-in is over: the take is the engine's now, not MIDI's record */
    if (S.recordArmed && !S.recordCountingIn && S.recordArmedTrack === r.t) {
        S.recordArmed = false;
        S.recordArmedTrack = -1;
    }
    const now = nowMs();
    if (now - r.polled < POLL_MS) return;
    r.polled = now;
    if (r.phase === 'landing' && r.seq !== undefined) { landRegion(r, now); return; }
    const a = readStatus();
    if (!a) return;
    const st = a[0], err = a[6];
    r.state = st; r.done = a[3]; r.total = a[4]; r.ticks = a[7];
    if (r.ledSt !== st) { r.ledSt = st; invalidateLEDCache(); }
    if (st === AR_ARMED || st === AR_RECORDING || st === AR_ENDING) { r.phase = st === AR_ARMED ? 'armed' : 'recording'; S.screenDirty = true; return; }
    if (S.recordCountingIn && st !== AR_DONE) { S.screenDirty = true; return; }   /* not armed in the engine yet */
    if (st === AR_DONE) {
        /* the host writes the file on its own thread: land it when written */
        if (r.phase !== 'landing') { r.phase = 'landing'; r.at = now; }
        const [f] = os.stat(r.path);
        if ((samplerBusy() || !f) && now - r.at < 10000) return;
        if (f && r.region === RG_OWN) { r.seq = -1; r.at = now; landRegion(r, now); return; }
        S.auRec = null; invalidateLEDCache();      /* the pads leave the take's red */
        if (!f) { showActionPopupFor(2500, 'RECORD', 'Not recorded'); forceRedraw(); return; }
        noteUndoUnit();
        host_module_set_param('t' + r.t + '_au_rec_land', String(r.c));
        S.auInfo[r.t][r.c] = Object.assign({}, auInfo(r.t, r.c), { state: 1, err: 0, name: '' });
        auMarkStale(r.t, r.c);
        showActionPopupFor(2000, 'RECORDED', r.name + (err === AR_ERR_CAP ? ' · stopped at 64 bars' : ''));
        forceRedraw();
        return;
    }
    /* CANCELLED / FAILED / IDLE: nothing lands; the file (if any) goes once written */
    if (samplerBusy() && now - r.at < 10000) return;
    S.auRec = null; invalidateLEDCache();          /* the pads leave the take's red */
    removeFile(r.path);
    const why = err === AR_ERR_SILENT ? 'No input heard'
        : err === AR_ERR_SAMPLER ? 'Sampler busy'
        : err === AR_ERR_BUSY ? 'Finish the resample first'
        : err === AR_ERR_LOADING ? 'Sample loading'
        : err === AR_ERR_TRACK ? 'No output for the track'
        : REGION_ERR[err] ? 'Region changed'
        : 'Take cancelled';
    showActionPopupFor(2500, 'RECORD', why);
    forceRedraw();
}

/* The heading's tag for track t: ' WAIT' / ' REC 1.2' — or null. */
export function auRecTag(t) {
    const r = S.auRec;
    if (!r || r.t !== t || S.recordCountingIn) return null;
    if (r.phase === 'armed') return (Math.floor(S.clockMs / 440) % 2 === 0) ? ' WAIT' : '     ';
    if (r.phase === 'recording') {
        const bars = Math.floor((r.done || 0) / ((60 / ((S.bpmMirror > 0) ? S.bpmMirror : 120)) * 4 * 44100));
        return ' REC ' + (bars + 1);
    }
    return null;
}

/* Session view's top bar during a take: "REC 2B · 3" / "WAIT 2B" — or null. */
export function auRecBarText() {
    const r = S.auRec;
    if (!r || r.phase === 'landing') return null;
    if (r.phase === 'armed' || S.recordCountingIn) return (Math.floor(S.clockMs / 440) % 2 === 0) ? 'WAIT ' + r.name : ' ';
    const bars = Math.floor((r.done || 0) / ((60 / ((S.bpmMirror > 0) ? S.bpmMirror : 120)) * 4 * 44100));
    return 'REC ' + r.name + ' BAR ' + (bars + 1);
}

/* For the LEDs: 'wait' (armed / counting in), 'rec', or null — and whose clip. */
export function auRecLedState() {
    const r = S.auRec;
    if (!r || r.phase === 'landing') return null;
    return (r.phase === 'armed' || S.recordCountingIn) ? 'wait' : 'rec';
}
export function auRecClip() { return S.auRec ? [S.auRec.t, S.auRec.c] : null; }

/* Track view's pads during a take into an empty clip, pad k (0..31): one pad
 * a BAR — the bars recorded lit, the one recording pulsing, the rest of a set
 * Length dim, past it dark; while it waits, pad 1 blinks. A clip with a
 * sample keeps its sections (ui_leds). Returns 'wait' / 'done' / 'now' /
 * 'todo' / null. */
export function auRecBarPad(k) {
    const r = S.auRec;
    if (!r || r.phase === 'landing') return null;
    if (auRecLedState() === 'wait') return k === 0 ? 'wait' : null;
    const bars = Math.floor((r.done || 0) / ((60 / ((S.bpmMirror > 0) ? S.bpmMirror : 120)) * 4 * 44100));
    const cur = Math.min(31, bars);
    if (k < cur) return 'done';
    if (k === cur) return 'now';
    return k < (r.lenBars | 0) ? 'todo' : null;
}

/* The speaker-feedback gate's modal: its input, and drawing it. */
export function auRecModalCC(d1, d2) { return feedbackGateActive() ? feedbackGateInput(d1, d2) : false; }
export function auRecDrawModal() { if (feedbackGateActive()) { feedbackGateDraw(); return true; } return false; }
