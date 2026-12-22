/* ui_audio_convert.mjs — PICK AUDIO, RESAMPLING THE CLIPS FIRST.
 *
 * Josh, 2026-10-26: "changing an instrument track to audio asks whether you
 * want to resample the clips there and loads the resulting clips in the
 * corresponding slots as audio clips" · capture: "Instrument before effects."
 * · "It becomes a Loop-mode audio clip, and its notes are replaced".
 *
 * Audio picked in Instmt/Dest on a track that plays an instrument and has
 * clips asks RESAMPLE THE CLIPS? Yes records every clip with notes, one after another, in
 * real time, each ALONE (the clip-resample engine, resample_clip): the
 * instrument before its FX (src 2 — a Schwung slot's instrument output, a
 * Move instrument's track before its Move FX bus), and the FX stay live on
 * the Audio track, so it sounds the same (a Move bus's or a followed track's
 * FX and levels are copied onto it: ui_flatten_undo). Each take is written
 * straight into the project's samples/ folder. When every take is in, the
 * track converts (Audio, its notes cleared, the instrument removed, FX kept)
 * and each clip loads its take as a Loop clip. No answers the plain
 * conversion (the notes are cleared — Q2). Back on the question cancels; Back
 * while recording cancels the whole conversion (what was recorded is
 * removed, nothing converts).
 *
 * The surface is held as for any resample (ui_resample resampleModalCC reads
 * S.resampleTake, which this sets with `convert: true` so resampleTick leaves
 * it to auConvertTick). */

import * as os from 'os';
import * as std from 'std';
import { S } from './ui_state.mjs';
import { NUM_CLIPS, SCENE_LETTERS, clipLetter, PAD_MODE_DRUM, PAD_MODE_AUDIO, PAD_MODE_SLICER, padSampled, rtLines } from './ui_constants.mjs';
import { clipHasContent } from './ui_pure.mjs';
import { hardResetClip } from './ui_editops.mjs';
import { auPick, auUndoClips, dspAnswer } from './ui_audio.mjs';
import { showActionPopupFor } from './ui_persistence.mjs';
import { sanitizeName } from './ui_export.mjs';
import { nowMs } from './ui_clock.mjs';
import { engineLoadedModule, engineSet, slotIndex } from './ui_engine.mjs';
/* a cycle (ui_sound imports this module): used only inside a function body */
import { soundTrackTypeChanged } from './ui_sound.mjs';

const RS_IDLE = 0, RS_ARMED = 1, RS_STARTING = 2, RS_RECORDING = 3,
      RS_DONE = 4, RS_CANCELLED = 5, RS_FAILED = 6;
export const AU_SRC_WET = 0;      /* the mix: a Move instrument as heard */
export const AU_SRC_DRY = 1;      /* one slot's own output, through its FX */
export const AU_SRC_PRE = 2;      /* the instrument, before its FX */
export const AU_SRC_FX  = 3;      /* after its FX at unity (the track's fader is still ahead) */

/* A clip that sounds: one with notes, or an Audio clip with a sample (a Loop
 * clip has no steps and still plays). */
function clipHasNotes(t, c) {
    if (padSampled(S.trackPadMode[t])) return clipHasContent(t, c);
    return S.trackPadMode[t] === PAD_MODE_DRUM ? !!S.drumClipNonEmpty[t][c] : !!S.clipNonEmpty[t][c];
}

/* What a take of track t records (resample_clip's src), or -1 when it plays
 * nothing that can be recorded. The instrument before its FX (`post` false —
 * they stay on the Audio track and go on sounding) or through them, at unity
 * (`post`: the Audio track's own fader is still ahead, so the take must not
 * carry it too). A Schwung instrument's FX are its slot's; a Move
 * instrument's, its Move FX bus's (the engine taps the bus). A MIDI track that
 * follows another: that track's instrument, the same two ways. External MIDI:
 * -1. `hasSynth` is the caller's read of t's own slot. */
export function auConvertSource(t, hasSynth, post) {
    /* an Audio track: its clips' samples, fed to its own slot */
    if (padSampled(S.trackPadMode[t])) return post ? AU_SRC_FX : AU_SRC_PRE;
    let r = S.trackRoute[t] | 0;
    if (r === 0 && !hasSynth) return -1;
    if (r === 2) {
        const to = S.trackMidiTo[t] | 0;
        if (to <= 0) return -1;
        r = S.trackRoute[to - 1] | 0;
        if (r === 2) return -1;
    }
    return post ? AU_SRC_FX : AU_SRC_PRE;
}

/* Does track t play a Move instrument (its own, or the track it follows)? */
function playsMove(t) {
    let r = S.trackRoute[t] | 0;
    if (r === 2) { const to = S.trackMidiTo[t] | 0; r = to > 0 ? S.trackRoute[to - 1] | 0 : -1; }
    return r === 1;
}

export function auConvertHasNotes(t) {
    for (let c = 0; c < NUM_CLIPS; c++) if (clipHasNotes(t, c)) return true;
    return false;
}

/* Should picking Audio ask? A track that plays an instrument and has a clip
 * with notes. */
export function auConvertOffered(t, hasSynth) {
    return auConvertSource(t, hasSynth, false) >= 0 && auConvertHasNotes(t);
}

/* FLATTEN TRACK (a TRACK CONFIG row, named Freeze track until Josh, 2026-10-30:
 * "let's rename \"freeze track\" to \"flatten track\""; Josh, 2026-10-30: "freeze track (convert
 * track to resampled audio)" · "freeze track should have pre or post effect
 * option. pre leaves the track insert effects in place after. post mutes them
 * after" · "freeze track lives on track config" · "Freeze track needs warm up
 * option"): the same conversion, asked for on its own. The refusals come
 * first; then its options, on the Resample options screen (ui_resample,
 * `flatten`): Effects Pre / Post (Pre first — a Move instrument's are its
 * Move FX bus's, Josh 2026-11-02: "move instruments feed track buses with
 * schwung effects"), Warm-up (on for a Move instrument, as Resample clip's),
 * and Flatten. Back cancels. */
export function freezeTrackRequest(t, hasSynth) {
    const name = 'Track ' + (t + 1);
    if (S.playing) { showActionPopupFor(2500, 'STOP TO FLATTEN', 'It plays from the top'); return; }
    if (S.clockFollowOn) { showActionPopupFor(2500, 'NOT FLATTENED', 'Clock Follow is on'); return; }
    const pre = auConvertSource(t, hasSynth, false);
    if (pre < 0) {
        showActionPopupFor(2500, 'NOTHING TO FLATTEN', S.trackRoute[t] === 0 ? name + ' has no instrument' : name + ' plays MIDI out');
        return;
    }
    const anySolo = S.trackSoloed.some((v) => v);
    if (S.trackMuted[t] || (anySolo && !S.trackSoloed[t])) { showActionPopupFor(2500, 'NOTHING TO FLATTEN', name + ' is muted'); return; }
    if (!auConvertHasNotes(t)) {
        showActionPopupFor(2500, 'NOTHING TO FLATTEN', name + (S.trackPadMode[t] === PAD_MODE_AUDIO ? ' has no samples'
                                                             : S.trackPadMode[t] === PAD_MODE_SLICER ? ' has no steps' : ' has no notes'));
        return;
    }
    S.confirmResample = { flatten: true, track: t, clip: -1, hasSynth, post: false,
                          warm: playsMove(t) && !padSampled(S.trackPadMode[t]), sel: 2, editing: false };
    S.screenDirty = true;
}

/* Its options' Flatten (input context): the takes start from the tick. */
export function flattenStart(r) {
    S.auConvertSrc = auConvertSource(r.track, r.hasSynth, r.post);
    S.auConvertBypass = !!r.post;
    S.auConvertWarm = !!r.warm;
    S.pendingAuConvertStart = r.track;
}

function sampling() {
    try { return !!host_sampler_is_recording(); } catch (e) { return false; }
}

/* Tick context (reads the clips' lengths and the project folder). */
export function auConvertStart(t) {
    const dir = dspAnswer('t' + t + '_au_dir') || '';
    if (!dir) { showActionPopupFor(2500, 'NOT RESAMPLED', 'No project'); return false; }
    const list = [];
    const bpm = (S.bpmMirror > 0 && isFinite(S.bpmMirror)) ? Math.round(S.bpmMirror) : 120;
    const proj = sanitizeName(S.currentSetName || 'Project');
    for (let c = 0; c < NUM_CLIPS; c++) {
        if (!clipHasNotes(t, c)) continue;
        const bars = parseInt(dspAnswer('resample_bars_t' + t + '_c' + c), 10) | 0;
        if (bars <= 0) continue;
        const base = proj + ' ' + (t + 1) + clipLetter(c) + ' ' + bars + 'bar ' + bpm + 'bpm';
        let path = null;
        for (let n = 1; n <= 99 && !path; n++) {
            const p = dir + '/' + base + (n > 1 ? ' ' + n : '') + '.wav';
            const [st] = os.stat(p);
            if (!st) path = p;
        }
        if (path) list.push({ c, bars, path, ok: false });
    }
    if (!list.length) { showActionPopupFor(2500, 'NOTHING TO RESAMPLE'); return false; }
    /* the source as the question read it (the slot's instrument is not read
     * here); a follower's or a Move track's needs no slot read */
    const src = S.auConvertSrc >= 0 ? S.auConvertSrc : auConvertSource(t, true, false);
    const bypass = !!S.auConvertBypass, warm = !!S.auConvertWarm;
    S.auConvertSrc = -1; S.auConvertBypass = false; S.auConvertWarm = false;
    if (src < 0) { showActionPopupFor(2500, 'NOT RESAMPLED', 'Nothing to record'); return false; }
    const inPlace = S.trackPadMode[t] === PAD_MODE_AUDIO;
    S.auConvert = { t, list, i: 0, src, bypass, warm, inPlace, phase: 'send', at: 0, seen: false, stopSent: false };
    S.resampleTake = { convert: true };
    return true;
}

function status(cv, line2) {
    cv.line2 = line2;
    cv.shownWhy = S.resampleRtWhy | 0;
    showActionPopupFor(60000, (cv.inPlace ? 'FLATTEN ' : 'TO AUDIO ') + (cv.i + 1) + '/' + cv.list.length,
                      (cv.t + 1) + clipLetter(cv.list[cv.i].c) + (line2 ? ', ' + line2 : ''),
                      ...rtLines(cv.shownWhy), 'Back cancels');
}

function abort(cv, ...lines) {
    for (const e of cv.list) { try { os.remove(e.path); } catch (er) { /* never written */ } }
    S.pendingDefaultSetParams.push({ key: 'resample_clear', val: '1' });
    S.auConvert = null;
    S.resampleTake = null;
    showActionPopupFor(2500, ...lines);
}

/* IS A TAKE SILENT? A Move drum kit left quiet for ten seconds or more can
 * miss its next notes, or play them seconds late, and the take of a clip with
 * notes is then empty. The file is read back, a chunk a tick, up to the first
 * sample that sounds: at once for nearly every take, about a second for a long
 * silent one. 16-bit stereo behind a 44-byte header (the host's sampler).
 * 0 = still reading, 1 = it sounds, 2 = silent. A file that cannot be read
 * counts as sounding: the check never fails a take it did not hear. */
/* A silent take is recorded again, TAKE_AGAIN times at most, each with a
 * warm-up pass and WAKE_MS after the last. The kit comes back by itself:
 * measured on the Move after 16 quiet seconds, 8 first takes of 8 were silent
 * and 8 second ones whole, but once it was still silent 8 seconds in. The
 * wait is for that, and so a take does not start as it comes back and miss
 * its first hits. */
const TAKE_AGAIN = 2, WAKE_MS = 5000;
const WAV_HEAD = 44, CHECK_BYTES = 65536, SILENT_LSB = 8;      /* about -72 dBFS */
function takeCheck(cv, path) {
    if (!cv.check) {
        const f = std.open(path, 'rb');
        if (!f) return 1;
        f.seek(WAV_HEAD, std.SEEK_SET);
        cv.check = { f, buf: new ArrayBuffer(CHECK_BYTES), any: false };
    }
    const k = cv.check, n = k.f.read(k.buf, 0, CHECK_BYTES) & ~1;
    const x = new Int16Array(k.buf, 0, n >> 1);
    for (let i = 0; i < x.length; i++) if (x[i] > SILENT_LSB || x[i] < -SILENT_LSB) { checkClose(cv); return 1; }
    if (n > 0) k.any = true;
    if (n === CHECK_BYTES) return 0;
    checkClose(cv);
    return k.any ? 2 : 1;
}
function checkClose(cv) {
    if (cv.check) { cv.check.f.close(); cv.check = null; }
}

/* The take at cv.i is good: the next one, or the conversion. */
function takeIn(cv) {
    cv.list[cv.i].ok = true;
    cv.i++;
    if (cv.i < cv.list.length) { cv.phase = 'send'; return; }
    /* Every take is in: convert, then each clip takes its recording. An
     * Audio track is audio already: each clip takes its recording IN
     * PLACE, at default settings (Josh, 2026-10-30: "audio tracks ought to
     * be able to be frozen (essentially resampling every clip in place)"). */
    S.resampleTake = null;
    S.auConvert = null;
    const takes = cv.list.map((x) => ({ c: x.c, path: x.path }));
    const n = cv.list.length + ' clip' + (cv.list.length === 1 ? '' : 's') + ' resampled';
    if (cv.inPlace) {
        S.auApply = { t: cv.t, takes, i: 0, bypassFx: cv.bypass, inPlace: true, reset: -1 };
        showActionPopupFor(2500, 'FLATTENED', n);
    } else {
        S.pendingTrackConvert = { t: cv.t, toAudio: true, bypassFx: cv.bypass, takes };
        showActionPopupFor(2500, 'TO AUDIO', n);
    }
}

/* The take in e, read back: on, or once more, or not at all. */
function checkTick(cv, e) {
    if (S.resampleTake && S.resampleTake.cancel) { checkClose(cv); abort(cv, 'NOT CONVERTED', 'Cancelled'); return; }
    const heard = takeCheck(cv, e.path);
    if (heard === 0) return;
    if (heard === 1) { takeIn(cv); return; }
    /* Again, after a wait; silent every time, the track stays as it is. */
    if (e.again === TAKE_AGAIN) { abort(cv, 'NOT CONVERTED', (cv.t + 1) + clipLetter(e.c) + ' records silent', 'Track not changed'); return; }
    e.again = (e.again | 0) + 1;
    os.remove(e.path);
    cv.phase = 'send'; cv.at = nowMs();
    status(cv, 'silent, again');
}

/* Every tick while a conversion records. */
export function auConvertTick() {
    if (applyTick()) return;
    const cv = S.auConvert;
    if (!cv) return;
    const e = cv.list[cv.i];
    const st = S.resampleState | 0;
    if (cv.phase === 'send') {
        /* The previous take's clear must have landed (the engine is idle). */
        if (st !== RS_IDLE || sampling()) return;
        /* Back between two takes: nothing ran for the stop to end */
        if (S.resampleTake && S.resampleTake.cancel) { abort(cv, cv.inPlace ? 'NOT FLATTENED' : 'NOT CONVERTED', 'Cancelled'); return; }
        if (e.again && nowMs() - cv.at < WAKE_MS) return;
        S.pendingDefaultSetParams.push({ key: 'resample_clip',
            val: cv.t + ' ' + e.c + ' ' + e.bars + ' ' + (cv.warm || e.again ? 1 : 0) + ' 0 ' + cv.src + ' |' + e.path });
        cv.phase = 'run'; cv.at = nowMs(); cv.seen = false; cv.stopSent = false; cv.shown = -1;
        status(cv, e.again ? 'again' : 'starting');
        return;
    }
    if (cv.phase === 'check') { checkTick(cv, e); return; }
    if (cv.phase !== 'run') return;
    if (st === RS_IDLE) {
        if (!cv.seen && nowMs() - cv.at > 3000) abort(cv, 'NOT RESAMPLED', 'No response');
        return;
    }
    cv.seen = true;
    if ((S.resampleRtWhy | 0) !== (cv.shownWhy | 0) && st >= RS_ARMED && st <= RS_RECORDING) status(cv, cv.line2);
    if (st === RS_ARMED || st === RS_STARTING) return;
    if (st === RS_RECORDING) {
        const frames = S.resampleFrames >>> 0, done = S.resampleDone >>> 0;
        if (frames) {
            const bar = Math.min(e.bars, Math.floor(done * e.bars / frames) + 1);
            if (bar !== cv.shown) { cv.shown = bar; status(cv, 'bar ' + bar + '/' + e.bars); }
        }
        return;
    }
    if (st === RS_DONE) {
        if (!cv.stopSent) { cv.stopSent = true; S.pendingDefaultSetParams.push({ key: 'transport', val: 'stop' }); }
        if (sampling()) return;
        const [s] = os.stat(e.path);
        if (!s) { abort(cv, 'NOT RESAMPLED', 'A take was not saved'); return; }
        S.pendingDefaultSetParams.push({ key: 'resample_clear', val: '1' });
        /* (a sample may be silent on purpose: Audio and Slicer are not checked) */
        if (padSampled(S.trackPadMode[cv.t])) takeIn(cv);
        else { cv.phase = 'check'; checkTick(cv, e); }
        return;
    }
    if (st === RS_CANCELLED) {
        if (sampling()) return;
        abort(cv, cv.inPlace ? 'NOT FLATTENED' : 'NOT CONVERTED', 'Cancelled');
        return;
    }
    if (st === RS_FAILED) {
        if (S.playing) S.pendingDefaultSetParams.push({ key: 'transport', val: 'stop' });
        abort(cv, 'NOT RESAMPLED', 'Could not record');
    }
}

/* After the conversion (tick, from pendingTrackConvert): each clip loads its
 * take (the conversion already cleared the notes). The take is already in
 * samples/, so the pick takes it as it is (no copy). ONE CLIP PER TICK: every
 * clip writes the same key, and one key written twice before it drains keeps
 * only the second. */
export function auConvertApply(t, takes, bypassFx) {
    S.auApply = { t, takes: takes.slice(), i: 0, bypassFx: !!bypassFx };
}
/* Flatten Post: the takes hold the track's insert FX, so they are bypassed —
 * kept, not removed, as a bake leaves its MIDI FX. TRACK CONFIG, where Flatten
 * was asked for, re-reads its rows: it rebuilt them at the conversion, before
 * this, and went on reading the FX as playing (found on the device). */
const FX_BLOCKS = ['fx1', 'fx2', 'fx3', 'fx4'];
function bypassInserts(t) {
    const slot = slotIndex(t);
    for (const b of FX_BLOCKS)
        if (engineLoadedModule(slot, b)) engineSet(slot, b, 'bypassed', '1');
    soundTrackTypeChanged(t);
}
function applyTick() {
    const a = S.auApply;
    if (!a) return false;
    if (a.i >= a.takes.length) {
        S.auApply = null; S.screenDirty = true;
        if (a.bypassFx) bypassInserts(a.t);
        return true;
    }
    const k = a.takes[a.i];
    if (a.inPlace) {
        /* the clip starts over (sample, steps, settings: Shift + Delete's
         * reset), then picks; the pick goes straight to the engine and the
         * reset through the queue, so the pick waits for the reset to go */
        /* one undo step brings back every clip it replaces */
        if (a.reset < 0) auUndoClips(a.t, a.takes.map((x) => x.c));
        if (a.reset !== a.i) { hardResetClip(a.t, k.c, true); a.reset = a.i; return true; }
        if (S.clearDrainHold || S.pendingDefaultSetParams.some((e) => e.key === 't' + a.t + '_c' + k.c + '_hard_reset'))
            return true;
    }
    a.i++;
    auPick(a.t, k.c, k.path, true);
    return true;
}
