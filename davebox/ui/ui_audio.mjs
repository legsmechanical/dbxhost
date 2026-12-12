/* ui_audio.mjs — AUDIO, the UI half (the engine is dsp/seq8_audio.c).
 *
 * Audio is picked in Instmt/Dest like the Conductor (Josh, 2026-10-27: "audio
 * should be an instrument rather than type" · "it shouldn't have a track
 * type. just like conductor doesn't"): S.trackPadMode[t] === PAD_MODE_AUDIO,
 * melodic clips whose notes are SLICES (pitch 36 + slice). Each clip has its
 * own sample (copied into the project), one set of CHOPS over its Start..End,
 * and a Mode on the CLIP bank that says how the sequencer plays them (Josh,
 * 2026-10-28: "it basically tells the sequencer how to handle the slices"):
 *   - Loop: the sample plays straight through, set and forget; the pads show
 *     where it is (a progress bar), taps do nothing; the steps only show
 *     where it is (Q7: "just show playback").
 *   - Slice: the chops on the steps; one sequence per clip, a step holds one
 *     slice.
 * The pads are the chops in time order, 8 a row from the bottom-left, in both
 * modes (Josh: "8 a row timeline").
 * The AUDIO editor (ui_audio_editor.mjs) is the clip's SOUND, at the
 * instrument door; its pages and knobs live here.
 *
 * Slicing: chops are CREATED (Lazy, Manual) and then EDITED in one waveform
 * editor; Even is an override over that hand set, which it keeps (Josh,
 * 2026-10-27, the chop design). Every position is a sample frame.
 *
 * Values are the DSP's, read through tN_au_info_C / tN_au_sl_C_L / tN_au_all_C
 * / tN_au_marks_C / tN_au_wave_C_A_B and cached (a read costs a frame, so input handlers never read: they use
 * the cache and write; the tick refreshes what changed).
 *
 * No host_* call happens at module init. */

import { S, noteUndoUnit } from './ui_state.mjs';
import { showActionPopupFor } from './ui_persistence.mjs';
import { dspGet } from './ui_dsp_get.mjs';
/* a cycle (ui_audio_editor imports this module): used only inside a function body */
import { lazyFinish } from './ui_audio_editor.mjs';
import { PAD_MODE_AUDIO, PAD_MODE_SLICER, padSampled, NUM_CLIPS, BANK_STEP, TPS_VALUES, knobAltFor, seqAutoTargetForKnob, auAutoKey, auSlicesAutoKey, SEQ_AUTO_TARGETS, AU_AUTO_BANK, auAutoBank } from './ui_constants.mjs';
import { automationParamEdit, automationParamTouch, automationClearKey } from './ui_automation.mjs';
import { bankListForMode, AU_MODE_LOOP, AU_MODE_SLICE, auIsSlice, auIsLoop } from './ui_pure.mjs';

export { AU_MODE_LOOP, AU_MODE_SLICE, auIsSlice, auIsLoop } from './ui_pure.mjs';
/* Sync: how a Loop clip keeps to the tempo, every one at the sample's own
 * Tempo (Josh, 2026-10-29: Free left — "orig" sets the Tempo to the
 * project's instead — and "leave it as sync. and make warp the default."):
 * Vintage cut on the clock, each piece on its place · Pitch retuned ·
 * Warp stretched at its own pitch. The DSP's values: Warp 0, Vintage 1,
 * Pitch 2. */
export const AU_SYNC_NAMES = ['Vintage', 'Pitch', 'Warp'];
const AU_SYNC_VALS = [1, 2, 0];
/* the knob's square holds four letters on one line, as Mode's Loop / Slce (found
 * on the device: "Vintage" broke into VIN / TAG) */
const AU_SYNC_SQ = ['Vint', 'Ptch', 'Warp'];
export function auSyncIdx(i) { const k = AU_SYNC_VALS.indexOf(i.sync | 0); return k < 0 ? 2 : k; }
/* A Slicer's Sync (Josh, 2026-11-02): Off — its chops at their own speed —
 * or Pitch, retuned by the project's tempo over the sample's own. The
 * engine's values are the indexes. (Snap is parked.) */
/* A Slicer's Sync (Josh, 2026-11-14: "off/PITCH/warp" · "it should be named
 * sync, not follow"): its slices at their own speed, retuned by the tempo, or
 * stretched to it at their own pitch — Warp pre-stretches the whole sample,
 * offered up to AU_SLC_WARP_MAX_SEC. Engine values 0 / 1 / 3 (2 is Snap's). */
export const AU_SLC_SYNC_NAMES = ['Off', 'Pitch', 'Warp'];
export const AU_SLC_SYNC_VALS = [0, 1, 3];
const AU_SLC_SYNC_SQ = ['Off', 'Ptch', 'Warp'];
export const AU_SLC_WARP_MAX_SEC = 60;
export function auSlcSyncIdx(i) { const k = AU_SLC_SYNC_VALS.indexOf(i.sync | 0); return k < 0 ? 0 : k; }
/* Warp is offered for a sample up to a minute (Josh, 2026-11-15) */
export function auSlcWarpOk(i) { return !!i && (i.nframes | 0) > 0 && (i.nframes | 0) <= (i.rate || 44100) * AU_SLC_WARP_MAX_SEC; }
export function auSlcSyncCell(i) {
    const k = auSlcSyncIdx(i), ok = auSlcWarpOk(i);
    const opts = ok ? AU_SLC_SYNC_NAMES : AU_SLC_SYNC_NAMES.slice(0, 2);
    return { kind: 'enumsq', label: 'Sync', name: 'Sync: Off · Pitch · Warp', text: AU_SLC_SYNC_NAMES[k], sq: AU_SLC_SYNC_SQ[k],
             options: opts, sel: Math.min(k, opts.length - 1) };
}
/* A turn on the Slicer's Sync: Off · Pitch · Warp (Warp only where offered). */
export function auSlcSyncTurn(t, c, steps) {
    const i = auInfo(t, c);
    if (i.state !== 2 || !steps) return false;
    const top = auSlcWarpOk(i) ? 2 : 1;
    const k = Math.max(0, Math.min(top, auSlcSyncIdx(i) + (steps > 0 ? 1 : -1)));
    const v = AU_SLC_SYNC_VALS[k];
    if (v === (i.sync | 0)) return false;
    auSet(t, c, 'sync', v);
    S.auInfo[t][c] = Object.assign({}, i, { sync: v });
    S.auStartsRev = (S.auStartsRev | 0) + 1;
    return true;
}
/* The Sync cell for clip c of track t: the Slicer's three, Audio's three. */
function syncCell(t, i) {
    if (isSlicerTrack(t)) return auSlcSyncCell(i);
    return { kind: 'enumsq', label: 'Warp', name: 'Warp: Vintage · Pitch · Warp',
             text: AU_SYNC_NAMES[auSyncIdx(i)], sq: AU_SYNC_SQ[auSyncIdx(i)], options: AU_SYNC_NAMES, sel: auSyncIdx(i) };
}
/* The sample's own Tempo, BPM (0 until it is known), and its bounds x10 */
export const AU_BPM10_MIN = 1, AU_BPM10_MAX = 9999;   /* 0.1 .. 999.9 BPM, as the engine's */
export function auBpm(i) { const f = auFitFpt(i); return f > 0 ? Math.round((i.rate || 44100) * 600 / (f * 96)) / 10 : (i.bpm10 | 0) / 10; }
/* A Loop clip's Bars (Josh, 2026-11-13: "bars should describe how long the
 * original clip is BETWEEN the start and end points" · "hold bars."):
 * Start..End — or Start to the file's end — lasts `span` ticks, the Tempo
 * following, exactly (the engine's au_fit_fpt). Frames a tick; 0: no Bars. */
export function auFitFpt(i) {
    if (!(i.span > 0) || auIsSlice(i) || !i.nframes) return 0;
    const e = i.cut > 0 ? Math.min(i.cut, i.nframes) : i.nframes;
    if (e <= (i.rstart | 0)) return 0;
    const r = i.rate || 44100;
    return Math.max(r * 600 / (AU_BPM10_MAX * 96), Math.min(r * 600 / (AU_BPM10_MIN * 96), (e - (i.rstart | 0)) / i.span));
}
/* BARS: a bar in ticks, and the most a clip holds */
export const AU_BAR_TICKS = 384, AU_SPAN_MAX = 256 * AU_BAR_TICKS;
/* How many bars Start..End (or to the file's end) spans at the Tempo it
 * plays at: the Bars where set, else what the Tempo makes of it (1.7). */
export function auBarsOf(i) {
    if (i.span > 0) return i.span / AU_BAR_TICKS;
    if (i.state !== 2 || !i.nframes) return 0;
    const e = i.cut > 0 ? Math.min(i.cut, i.nframes) : i.nframes;
    return Math.max(0, e - (i.rstart | 0)) / auFpt(i) / AU_BAR_TICKS;
}
/* Bars as shown: 2 · 1.5 · 1.75 (the Tempo's, or Fit to clip's, can be a part bar) */
export function auBarsText(b) {
    if (!(b > 0)) return '--';
    const r = Math.round(b * 100) / 100;
    if (Number.isInteger(r)) return String(r);
    return b < 10 ? String(r) : r.toFixed(1);
}
/* The Bars knob (SAMPLE page 2, beside Tempo): whole bars a detent, odd ones
 * too — from a part bar (the Tempo's, or Fit to clip's) the first detent
 * lands on the whole bar that way. Start..End then lasts them, the Tempo
 * following; held when End or Start moves. True when it moved. */
export function auBarsTurn(t, c, steps) {
    const i = auInfo(t, c);
    if (i.state !== 2 || !auIsLoop(i) || auIsFree(i) || !steps || !i.nframes) return false;
    const cur = auBarsOf(i);
    let b = steps > 0 ? Math.floor(cur + 1e-6) + steps : Math.ceil(cur - 1e-6) + steps;
    b = Math.max(1, Math.min(AU_SPAN_MAX / AU_BAR_TICKS, b));
    const v = b * AU_BAR_TICKS;
    if (v === (i.span | 0)) return false;
    const e = i.cut > 0 ? Math.min(i.cut, i.nframes) : i.nframes;
    const bpm10 = Math.round(600 * (i.rate || 44100) * v / (Math.max(1, e - (i.rstart | 0)) * 96));
    if (bpm10 < AU_BPM10_MIN || bpm10 > AU_BPM10_MAX) return false;   /* past the Tempo's range */
    auSet(t, c, 'bars', v);
    const loc = Object.assign({}, i, { span: v });
    loc.rend = auPlayedEnd(t, c, loc);
    S.auInfo[t][c] = loc;
    S.auStartsRev = (S.auStartsRev | 0) + 1;
    return true;
}
/* Frames of the sample per tick at its Tempo (120 until known): the ticks,
 * steps and bars everything on screen is measured in */
export function auFpt(i) { const f = auFitFpt(i); return f > 0 ? f : (i.rate || 44100) * 60 / ((i.bpm10 ? i.bpm10 / 10 : 120) * 96); }
/* A Loop clip's pads: the CLIP in even sections, one a pad (Josh,
 * 2026-10-29: "chops should just be completely invisible in loop mode") —
 * the clip's window, Start for its length at the sample's Tempo, as SAMPLE
 * shows it zoomed out; sections past the file's end are never played. With no
 * track (t < 0): the whole sample. */
export const AU_LOOP_SECTIONS = 32;
export function auLoopMarks(i, t = -1, c = 0) {
    const out = [];
    let a = 0, n = i.nframes | 0;
    if (t >= 0 && i.state === 2) { a = i.rstart | 0; n = Math.max(AU_LOOP_SECTIONS, Math.round(auLenTicks(t, c, i) * auFpt(i))); }
    for (let k = 0; k < AU_LOOP_SECTIONS; k++)
        out.push([a + Math.floor(n * k / AU_LOOP_SECTIONS), a + Math.floor(n * (k + 1) / AU_LOOP_SECTIONS)]);
    /* Offset: the pads are the clip's time, so section k holds the audio
     * from the Offset point on — pad 1 plays from it */
    const L = t >= 0 ? auLenTicks(t, c, i) : 0, r = L > 0 ? Math.round(((i.rot | 0) % L) / L * AU_LOOP_SECTIONS) % AU_LOOP_SECTIONS : 0;
    return r ? out.map((_, k) => out[(k + r) % AU_LOOP_SECTIONS]) : out;
}
/* Where a Loop or Shot clip's step 1 plays from in its sample: Start plus the
 * Offset (Josh, 2026-11-13: "offset shouldn't reorder the wave ... it should
 * have a playhead resting at offset point and start playback from there"); -1
 * where there is none (Free, a Slicer, no sample). */
export function auOffsetFrame(t, c, i) {
    if (!i || i.state !== 2 || !auIsLoop(i) || isSlicerTrack(t)) return -1;
    const L = auLenTicks(t, c, i);
    const off = (L > 0 ? ((i.rot | 0) % L) : 0) * auFpt(i);
    if (!auIsFree(i)) return (i.rstart | 0) + off;
    /* Free: inside its own region, wrapping, as the engine starts it (au_free_ph0) */
    const R = Math.max(1, auPlayedEnd(t, c, i) - (i.rstart | 0));
    return (i.rstart | 0) + (off % R);
}
/* Chop k is note k (Josh, 2026-10-28: "might as well do 128"), 32 to a pad
 * page; external MIDI reaches chop 1 at note 36 (ui.js). */
export const AU_NOTE_BASE = 0, AU_PAGE = 32, AU_EXT_BASE = 36;
export const AU_LAYOUT_NAMES = ['4 Rows', '16 Pads'];
export const AU_LAZY_NONE = 0, AU_LAZY_ARMED = 1, AU_LAZY_RUN = 2, AU_LAZY_ENDED = 3;
export const AU_PLAY_NAMES = ['One', 'Gate', 'Thru'];   /* the engine's three (AU_PLAY_*): Thru plays on to the range's End */
export const AU_ERR_TEXT = ['', "Can't read file", 'Not WAV / AIFF', 'Too long', 'Out of memory', "Can't copy", 'Nothing to raise'];
export const AU_SLICE_MAX_SEC = 240;      /* the engine's Slice limit (seq8_audio.h): 4 minutes */

/* A sample too long to chop: Slice, Transient and Lazy are refused, and said
 * so — the engine refused them silently (found by review). */
export function auTooLongToChop(t, c) {
    const i = auInfo(t, c);
    if (i.state !== 2 || !(i.rate > 0) || i.nframes <= i.rate * AU_SLICE_MAX_SEC) return false;
    showActionPopupFor(2500, 'TOO LONG TO CHOP', 'Slices: 4 minutes', 'at most');
    return true;
}

/* The two instruments (Josh, 2026-11-02: "two instruments "audio" and
 * "slicer""): AUDIO — a sample per clip, played with the clip (the engine's
 * Loop mode); SLICER — one sample and its chops for the track, its clips
 * sequences of chops (Slice mode), held in the engine's slot AU_SLC. The UI
 * reads either through auClipOf: an Audio clip's own info, or the Slicer's
 * slot whichever clip is current. */
export const AU_SLC = 16;
export function isSampledTrack(t) {
    return t >= 0 && t < 8 && padSampled(S.trackPadMode[t]);
}
export function isAudioTrack(t) {
    return t >= 0 && t < 8 && S.trackPadMode[t] === PAD_MODE_AUDIO;
}
export function isSlicerTrack(t) {
    return t >= 0 && t < 8 && S.trackPadMode[t] === PAD_MODE_SLICER;
}

/* The sequencer clip that is current on track t: a queued one while stopped,
 * as everywhere in Track View. Its steps, length, resolution. */
export function auSeqClipOf(t) {
    const qc = S.trackQueuedClip[t];
    return (!S.playing && qc >= 0) ? qc : (S.trackActiveClip[t] | 0);
}
/* The sample the AUDIO editor edits: the current clip's (Audio), or the
 * Slicer's slot (every clip plays it). */
export function auClipOf(t) {
    return isSlicerTrack(t) ? AU_SLC : auSeqClipOf(t);
}

/* A Slicer (the pads are chops). Kept by its old name: every caller asked
 * "are the pads slices?", which is now the track's kind. */
export function audioSliceMode(t) {
    return isSlicerTrack(t);
}

/* The slice the SLICE n page edits: the last pad tapped while the editor is
 * up (or on the track at all — a pad tap is a pad tap). */
export function auSelSlice(t) { return S.auSelSlice[t] | 0; }
export function auSetSelSlice(t, k) { S.auSelSlice[t] = k; S.screenDirty = true; }

/* ---- the cache ---- */

const _sl = new Map();         /* "t_c_l" -> slice record */
const _all = new Map();        /* "t_c" -> ALL SLICES: 6 values, null where the slices differ */
const _peaks = new Map();      /* "t_c" -> { name, amp: [128 numbers 0..1] } */
const _stale = new Set();      /* "t_c" whose info must be re-read */
const _loading = new Set();    /* "t_c" read as loading: re-read until it lands */
const _prog = new Map();       /* "t_c" -> percent read, while the loader reads that clip's file */
const _editWatch = new Map();  /* "t_c" -> 'TRIM' / 'NORMALIZE': a Trim / Normalize waiting for its answer */
let _pos = { t: -1, on: 0, frame: 0, slice: -1, rev: 0 };
let _lazy = { state: 0, n: 0, frame: 0 };
let _padKey = '';
let _marks = { key: '', t: -1, c: -1, v: [], at: -1 };   /* every slice as it plays: [[a, b], ...] frames */
let _waves = [];                                          /* the zoomed windows read, newest first: [{ key, amp }] —
                                                           * two, so a Shifted Loop clip's two pieces both stay */
let _waveWant = [];                                       /* [{ t, c, A, B, key }] the screen asks for */
const WAVE_KEEP = 2;
let _waveLast = null;                                     /* the last window read: drawn from while the next one loads */

export function auParseInfo(raw) {
    if (raw === null || raw === undefined || raw === '') return null;
    const bar = String(raw).indexOf('|');
    const head = (bar >= 0 ? String(raw).slice(0, bar) : String(raw)).trim().split(/\s+/).map((x) => parseInt(x, 10));
    if (head.length < 17 || head.some((x) => isNaN(x))) return null;   /* detune (18th) came later */
    /* even: 0 = Off, else Even's count; hand: the hand set's slices; n: what
     * plays (Even's count or the hand set's); rstart / rend: frames */
    return {
        /* head[5] and head[15]: the retired jump / jmpq, kept in the format, read by nothing */
        state: head[0], err: head[1], mode: head[2], even: head[3], hand: head[4],
        rstart: head[6], rend: head[7], pitch: head[8], gain: head[9],
        nframes: head[10], rate: head[11], ch: head[12],
        dir: head[13] | 0, nudge: head[14], n: head[16], detune: head[17] | 0, sync: head[18] | 0,
        /* how much of Start..End sounds before the clip comes round (-1 unknown) */
        reach: head.length > 19 ? head[19] : -1,
        /* the sample's own Tempo x10 (0 not known yet) */
        bpm10: head.length > 20 ? head[20] : 0,
        /* Transient's chops in Start..End at the clip's Sens (0..100) */
        hits: head.length > 21 ? head[21] : 0,
        sens: head.length > 22 ? head[22] : 50,
        trans: head.length > 23 ? head[23] : 0,
        /* Slice's Length from Start, ticks at the Tempo (0 = to the end) */
        slen: head.length > 24 ? head[24] : 0,
        /* Loop's Shift: the audio rotated this many ticks later inside the clip */
        rot: head.length > 25 ? head[25] : 0,
        /* One-shot: the clip plays its length once per launch, then stops */
        shot: head.length > 26 ? head[26] : 0,
        /* a Loop clip's End as set (0 = none: the window's or the file's end) */
        cut: head.length > 27 ? head[27] : 0,
        /* a Loop clip's Bars, ticks: Start..End (or the file's end) lasts
         * this long, the Tempo following (0 = none: the Tempo rules) */
        span: head.length > 28 ? head[28] : 0,
        /* FREE (a Mode, beside Loop and Shot): Start..End on its own loop,
         * off the clip's timing, at Speed (per mille of the sample's own) */
        free: head.length > 29 ? head[29] : 0,
        speed: head.length > 30 ? head[30] : 1000,
        /* a Slicer not chopped yet: its one slice is the range, Start..End */
        whole: head.length > 31 ? head[31] : 0,
        name: bar >= 0 ? String(raw).slice(bar + 1) : '',
    };
}

const DEFAULT_INFO = { state: 0, err: 0, mode: 0, even: 16, hand: 1, n: 16, rstart: 0, rend: 0,
                       pitch: 0, detune: 0, gain: 0, nframes: 0, rate: 0, ch: 0, dir: 0, nudge: 0, sync: 0, reach: -1, bpm10: 0, hits: 0, sens: 50, trans: 0, slen: 0, shot: 0, cut: 0, span: 0, free: 0, speed: 1000, whole: 0, name: '' };
const DEFAULT_SLICE = { a: 0, b: 0, pinned: 0, pitch: 0, detune: 0, gain: 0, rev: 0, play: 0, atk: 0, dec: 0, heard: 1 };

/* A Free clip (Josh, 2026-11-13: "a mode ... irrespective of the sequencer's
 * timing" · "why not keep sync? it'd basically allow pitch and time to work
 * independently" · "yep"): Start..End loops on its own from the launch at
 * Speed; Sync's Pitch is Tape there (speed and pitch together), anything else
 * Warp (time alone). Tempo, Bars and the clip's length do not reach it;
 * Offset and Nudge set where in Start..End it starts. */
export function auIsFree(i) { return !!i && auIsLoop(i) && (i.free | 0) === 1; }
export const AU_SPEED_MIN = 10, AU_SPEED_MAX = 4000;    /* per mille, as the engine's: 1 % .. 400 % */
export function auSpeedText(pm) {
    const v = (pm || 1000) / 10;
    return (Number.isInteger(v) ? String(v) : v.toFixed(1)) + '%';
}

/* Free's Speed by `steps`: 1 % a detent, 0.1 % with Shift. True when it moved. */
export function auSpeedTurn(t, c, steps) {
    const i = auInfo(t, c);
    if (i.state !== 2 || !auIsFree(i) || !steps) return false;
    const cur = i.speed || 1000;
    const v = Math.max(AU_SPEED_MIN, Math.min(AU_SPEED_MAX, cur + steps * (S.shiftHeld ? 1 : 10)));
    if (v === cur) return false;
    auSet(t, c, 'speed', v);
    S.auInfo[t][c] = Object.assign({}, i, { speed: v });
    S.auStartsRev = (S.auStartsRev | 0) + 1;
    return true;
}
/* Free's Warp knob: Pitch (speed and pitch together, as a tape) or Warp
 * (time alone) — the same two as on the grid; Vintage cuts on the clock, which
 * a Free clip has none of, so it reads as Warp (Josh, 2026-11-14: one knob,
 * "warp for sync") */
export const AU_FREE_SYNC_NAMES = ['Pitch', 'Warp'];
function freeSyncCell(i) {
    const k = (i.sync | 0) === 2 ? 0 : 1;
    return { kind: 'enumsq', label: 'Warp', name: 'Warp: Pitch · Warp', text: AU_FREE_SYNC_NAMES[k],
             options: AU_FREE_SYNC_NAMES, sel: k };
}
/* SYNC: whether the clip keeps to the sequencer (Grid) or runs at its own
 * Speed (Free) — a Loop or a Shot alike (Josh, 2026-11-14: "free isn't really
 * a clip mode. it should be available in both loop and one shot" · "sync for
 * clock") */
export const AU_CLOCK_NAMES = ['Grid', 'Free'];
function clockCell(i) {
    const k = auIsFree(i) ? 1 : 0;
    return { kind: 'enumsq', label: 'Sync', name: 'Sync: Grid · Free', text: AU_CLOCK_NAMES[k], options: AU_CLOCK_NAMES, sel: k };
}
/* Sync turned: Grid or Free. True when it changed. */
export function auFreeTurn(t, c, steps) {
    const i = auInfo(t, c);
    if (i.state !== 2 || !auIsLoop(i) || isSlicerTrack(t) || !steps) return false;
    const v = steps > 0 ? 1 : 0;
    if (v === (auIsFree(i) ? 1 : 0)) return false;
    auSet(t, c, 'free', v);
    const loc = Object.assign({}, i, { free: v });
    loc.rend = auPlayedEnd(t, c, loc);
    S.auInfo[t][c] = loc;
    S.auStartsRev = (S.auStartsRev | 0) + 1;
    return true;
}
function speedCell(i) {
    const sp = i.speed || 1000;
    return { kind: 'valsq', label: 'Speed', name: 'Speed (of the sample\'s own)', text: auSpeedText(sp),
             norm: (sp - AU_SPEED_MIN) / (AU_SPEED_MAX - AU_SPEED_MIN) };
}

export function auInfo(t, c) {
    const i = S.auInfo[t] && S.auInfo[t][c];
    return i || DEFAULT_INFO;
}

/* A read that must be an ANSWER: an empty one (a timed-out mailbox round
 * trip — CLAUDE.md: null is "unknown", never a value) is asked again, twice;
 * still nothing gives null, for the caller to say so rather than read it as 0
 * or "" (found by review: "Clip 3B is empty", "No project"). */
export function dspAnswer(key) {
    for (let i = 0; i < 3; i++) {
        const v = host_module_get_param(key);
        if (v !== null && v !== undefined && v !== '') return String(v);
    }
    return null;
}

/* Re-read clip (t,c) now (tick context only). */
export function auRead(t, c) {
    /* dspGet: inside a bulk read (a project load) the track's digest carries it */
    const i = auParseInfo(dspGet('t' + t + '_au_info_' + c));
    if (!i) return null;                          /* no answer (a timed-out read): still stale, read again */
    const prev = S.auInfo[t][c];
    i._t = t; i._c = c;                           /* its clip */
    S.auInfo[t][c] = i;
    /* a sample that has just landed: a Loop clip takes its Bars there
     * (au_clip_set_bars), behind the screen's back — Flatten's reset had left
     * it at 1 bar, and the loop length and waveform showed the first bar of a
     * clip that played all of them */
    if (prev && prev.state === 1 && i.state !== 1 && c < NUM_CLIPS) auReadClipLength(t, c);
    /* An Audio clip with a sample has content (Session View, launching); a
     * Slicer's clips have their steps */
    if (i.name && c < NUM_CLIPS && isAudioTrack(t) && S.clipNonEmpty && S.clipNonEmpty[t]) S.clipNonEmpty[t][c] = true;
    _stale.delete(t + '_' + c);
    if (i.state === 1) _loading.add(t + '_' + c); else _loading.delete(t + '_' + c);
    /* a Trim / Normalize answered: one that failed keeps the old sample (state
     * 2, err set) — say so, or it reads as nothing happening */
    const ew = _editWatch.get(t + '_' + c);
    if (ew && i.state !== 1) {
        _editWatch.delete(t + '_' + c);
        if (i.err) showActionPopupFor(2500, 'NOT ' + (ew === 'TRIM' ? 'TRIMMED' : 'NORMALIZED'), AU_ERR_TEXT[i.err] || 'Failed');
    }
    return i;
}

function auReadClipLength(t, c) {
    const len = parseInt(dspGet('t' + t + '_c' + c + '_length'), 10);
    const tps = parseInt(dspGet('t' + t + '_c' + c + '_tps'), 10);
    if (len > 0) S.clipLength[t][c] = len;
    if (TPS_VALUES.indexOf(tps) >= 0) S.clipTPS[t][c] = tps;
    S.screenDirty = true;
}

export function auMarkStale(t, c) {
    _stale.add(t + '_' + c);
    _all.delete(t + '_' + c);
    for (const k of _sl.keys()) if (k.startsWith(t + '_' + c + '_')) _sl.delete(k);
}

export function auSlice(t, c, l) {
    return _sl.get(t + '_' + c + '_' + l) || null;
}
/* Slice l's fields read now (tick context): Convert to kit reads every slice */
export function auReadSliceNow(t, c, l) { return auReadSlice(t, c, l); }
function auReadSlice(t, c, l) {
    const raw = dspGet('t' + t + '_au_sl_' + c + '_' + l);
    const v = String(raw || '').trim().split(/\s+/).map((x) => parseInt(x, 10));
    if (v.length < 9 || v.some((x) => isNaN(x))) return null;
    const r = { a: v[0], b: v[1], pinned: v[2], pitch: v[3], gain: v[4], rev: v[5], play: v[6], atk: v[7], dec: v[8], detune: v[9] | 0,
                heard: v.length > 10 ? v[10] : 1 };   /* a b: where it lies; heard 0: the range hides it */
    _sl.set(t + '_' + c + '_' + l, r);
    return r;
}
/* ALL SLICES: the sound fields in the engine's `all_C` order (Josh chose
 * "Sound only": the chop editor places the slices), each a number or null. */
export const ALL_FIELDS = ['pitch', 'gain', 'rev', 'atk', 'dec', 'play', 'detune'];
/* SLICE n's knobs: Detune beside Pitch (Josh, 2026-10-28: "if we're going to
 * have a coarse pitch knob, we also need a detune knob. goes for both "clip"
 * and slice n"). */
const SLICE_FIELDS = ['pitch', 'detune', 'gain', 'rev', 'atk', 'dec', 'play'];
export function auAll(t, c) { return _all.get(t + '_' + c) || null; }
function auReadAll(t, c) {
    const v = String(host_module_get_param('t' + t + '_au_all_' + c) || '').trim().split(/\s+/);
    if (v.length < 6) return null;
    const r = ALL_FIELDS.map((f, k) => (v[k] === undefined ? 0 : v[k] === 'x' ? null : parseInt(v[k], 10)));
    _all.set(t + '_' + c, r);
    return r;
}

/* Waveform: 128 columns as 0..1 amplitudes. */
export function auPeaks(t, c) {
    const p = _peaks.get(t + '_' + c);
    const i = auInfo(t, c);
    return p && p.name === i.name && p.nframes === i.nframes ? p.amp : null;
}
function auReadPeaks(t, c) {
    const raw = String(host_module_get_param('t' + t + '_au_peaks_' + c) || '');
    if (raw.length < 512) { _peaks.delete(t + '_' + c); return; }
    const amp = parseCols(raw);
    const i = auInfo(t, c);
    _peaks.set(t + '_' + c, { name: i.name, nframes: i.nframes, amp });
}

/* Every slice as it plays, [[a, b], ...] in frames: read when the clip's
 * slicing changed (or S.auStartsRev was bumped), cached otherwise. The chop
 * editor moves points in this cache as it writes them (auMarksLocal), so a
 * fast turn never steps from a stale value; the re-read waits for a pause. */
function marksKey(t, c) {
    const i = auInfo(t, c);
    return [t, c, i.name, i.nframes, i.n, i.even, i.hand, i.rstart, i.rend, i.trans, i.sens, S.auStartsRev | 0].join('_');
}
function auReadMarks(t, c) {
    const raw = String(host_module_get_param('t' + t + '_au_marks_' + c) || '').trim();
    const n = raw ? raw.split(/\s+/).map((x) => parseInt(x, 10)) : [];
    const v = [];
    for (let k = 0; k + 1 < n.length; k += 2) v.push([n[k], n[k + 1]]);
    _marks = { key: marksKey(t, c), t, c, v, at: -1 };
    return v;
}
export function auMarks(t, c) {
    if (_marks.t === t && _marks.c === c && (_marks.at >= 0 || _marks.key === marksKey(t, c))) return _marks.v;
    return auReadMarks(t, c);
}
/* The editor wrote a point: the cache takes it now; a fresh read follows a
 * moment after the last edit. */
export function auMarksLocal(t, c, v) {
    _marks = { key: marksKey(t, c), t, c, v, at: (S.tickCount | 0) + 12 };
    S.screenDirty = true;
}

/* The zoomed waveform: frames A..B as 128 columns 0..1, or null until the
 * tick has read it (one read per window). */
export function auWave(t, c, A, B) {
    const key = t + '_' + c + '_' + A + '_' + B + '_' + auInfo(t, c).name;
    const got = _waves.find((w) => w.key === key);
    if (got) return got.amp;
    if (!_waveWant.some((w) => w.key === key)) {
        _waveWant.push({ t, c, A, B, key });
        if (_waveWant.length > WAVE_KEEP) _waveWant.shift();   /* only what the screen still asks for */
    }
    return null;
}
function parseCols(raw) {
    const amp = [];
    for (let k = 0; k < 128; k++) {
        let lo = parseInt(raw.substr(k * 4, 2), 16), hi = parseInt(raw.substr(k * 4 + 2, 2), 16);
        if (lo > 127) lo -= 256;
        if (hi > 127) hi -= 256;
        amp.push(Math.min(1, Math.max(Math.abs(lo), Math.abs(hi)) / 127));
    }
    return amp;
}

export function auPos() { return _pos; }

/* Tick: keep the active Audio track's current clip fresh — a loading clip
 * until it lands, a stale one at once, the playhead every few ticks. */
export function auTick() {
    auTickOthers();
    /* Strch's x2 / /2 is the turn in hand: let go, and a later bare touch reads 1x */
    if (S.auStrchDir && S.knobTouched !== 1) S.auStrchDir = null;
    const t = S.activeTrack;
    if (!isSampledTrack(t)) { _pos.on = 0; return; }
    const c = auClipOf(t);
    const key = t + '_' + c;
    const i = S.auInfo[t][c];
    /* ...and every ~0.3 s regardless: the engine is the one writer, and a
     * change that did not come through this UI (an undo, a remote edit) must
     * not leave the pads in the wrong layout. */
    if (!i || _stale.has(key) || (i.state === 1 && (S.tickCount % 8) === 0) || (S.tickCount % 30) === 0) {
        const was = i ? i.state : -1;
        const n = auRead(t, c);
        if (n && n.state !== was) S.screenDirty = true;
    }
    const cur = auInfo(t, c);
    /* a long file: how far the loader has read it */
    if (cur.state === 1 && (S.tickCount % 8) === 4) {
        const pr = String(host_module_get_param('t' + t + '_au_progress_' + c) || '').split(' ').map((x) => parseInt(x, 10));
        const pct = pr[1] > 0 ? Math.floor(pr[0] * 100 / pr[1]) : 0;
        if (pct !== (_prog.get(key) | 0)) { _prog.set(key, pct); S.screenDirty = true; }
    } else if (cur.state !== 1) _prog.delete(key);
    /* The pads follow the clip's Mode (play the chops / show the loop). */
    const pk = t + '_' + c + '_' + cur.mode + '_' + cur.n + '_' + (auLazyOpen() ? 1 : 0);
    if (pk !== _padKey) { _padKey = pk; S.pendingPadNoteMapRecompute = true; S.ledsDirtyAudio = true; }
    if (cur.state === 2 && !auPeaks(t, c) && (S.tickCount % 8) === 0) { auReadPeaks(t, c); S.screenDirty = true; }
    /* the editor reads what its page shows */
    const ed = S.auPanel && S.auPanel.t === t ? S.auPanel : null;
    if (ed || S.auEditor) {
        const l = auSelSlice(t);
        if (!auSlice(t, c, l)) { auReadSlice(t, c, l); S.screenDirty = true; }
        if (ed && auPanelPageName(ed) === 'CLIP' && auIsSlice(cur) && !auAll(t, c)) { auReadAll(t, c); S.screenDirty = true; }
    }
    /* The pad page: within the chops there are (a Loop clip has one page,
     * its sections: auPages); a Lazy chop follows its next pad. */
    if ((S.auPage[t] | 0) >= auPages(t)) auSetPage(t, auPages(t) - 1);
    if (auLazyOpen()) {
        const lz = auLazyState();
        const next = lz.state === AU_LAZY_RUN ? lz.n : 0;
        if (Math.floor(next / AU_PAGE) !== (S.auPage[t] | 0) && next < AU_EVEN_MAX) {
            S.auPage[t] = Math.floor(next / AU_PAGE);
            S.pendingPadNoteMapRecompute = true;
            S.ledsDirtyAudio = true;
        }
    }
    /* A bank the track no longer has — STEP and NOTE FX when the clip turns
     * Loop, DELAY that left Audio tracks (a project's remembered bank: found
     * on the device) — goes back to CLIP. */
    if (bankListForMode(S.trackPadMode[t], t).indexOf(S.activeBank) < 0) {
        S.activeBank = 0;
        S.trackActiveBank[t] = 0;
        S.screenDirty = true;
    }
    /* the chop editor's points, re-read a moment after its last edit */
    if (_marks.at >= 0 && (S.tickCount | 0) >= _marks.at) { auMarkStale(t, c); _marks.at = -1; _marks.key = ''; S.screenDirty = true; }
    /* the zoomed waveform the editor asked for (one read per window) */
    if (_waveWant.length) {
        const w = _waveWant.shift();
        if (!_waves.some((x) => x.key === w.key)) {
            const raw = String(host_module_get_param('t' + w.t + '_au_wave_' + w.c + '_' + w.A + '_' + w.B) || '');
            const amp = raw.length >= 512 ? parseCols(raw) : null;
            _waves = [{ key: w.key, amp }].concat(_waves).slice(0, WAVE_KEEP);
            if (amp) _waveLast = { t: w.t, c: w.c, A: w.A, B: w.B, amp, name: auInfo(w.t, w.c).name };
            S.screenDirty = true;
        }
    }
    /* the playhead: only while something can sound — playing, a pad down, a
     * Lazy chop, an editor auditioning — and until the last read says it has
     * stopped (it cost ~9 % of the tick stopped and silent: review) */
    const _sounding = S.playing || _pos.on || auLazyOpen() || !!S.auEditor || S.auPadDown.some((x) => x);
    if ((S.tickCount % 3) === 0 && _sounding) {
        const raw = String(host_module_get_param('t' + t + '_au_pos') || '').trim().split(/\s+/).map((x) => parseInt(x, 10));
        const np = { t, on: raw[0] | 0, frame: raw[1] | 0, slice: isNaN(raw[2]) ? -1 : raw[2], rev: raw[3] | 0 };
        if (np.on !== _pos.on || np.frame !== _pos.frame || np.slice !== _pos.slice || np.rev !== _pos.rev) { S.screenDirty = true; S.ledsDirtyAudio = true; }
        _pos = np;
        const se = S.auEditor;
        if (auLazyOpen()) {
            const lzRaw = host_module_get_param('t' + t + '_au_lazy');
            const lz = String(lzRaw || '').trim().split(/\s+/).map((x) => parseInt(x, 10));
            /* no answer (a timed-out read) is not "never armed": keep what we had */
            const nl = (lzRaw === null || lzRaw === undefined || lzRaw === '' || isNaN(lz[0]))
                ? _lazy : { state: lz[0] | 0, n: lz[1] | 0, frame: lz[2] | 0 };
            if (nl.state !== _lazy.state || nl.n !== _lazy.n) {
                S.auStartsRev = (S.auStartsRev | 0) + 1; auMarkStale(t, c);
                S.ledsDirtyAudio = true;
            }
            _lazy = nl;
            /* played out: what it chopped is kept, no question (Josh, 2026-10-30) */
            if (nl.state === AU_LAZY_ENDED && se.mode === 'lazy') lazyFinish(se);
            /* the engine never armed it (no sample, too long): nothing to show */
            if (nl.state === AU_LAZY_NONE && !se.ask && (S.clockMs | 0) - (se.lazyAt | 0) > 1500) {
                se.mode = 'wave';
                S.pendingPadNoteMapRecompute = true;
            }
            S.screenDirty = true;
        }
    }
}

/* Every other Audio clip a change left stale or loading — a Flatten's or a
 * conversion's picks, an Undo's reloads — one read every few ticks, so Session
 * View and the clip lists see them land without each being selected (found by
 * review: only the current clip was ever re-read). */
function auTickOthers() {
    if ((S.tickCount % 4) !== 0) return;
    const cur = S.activeTrack + '_' + auClipOf(S.activeTrack);
    /* a key on a track that is not Audio (auForgetTrack marks its clips) goes */
    const pick = (set) => {
        for (const k of set) {
            if (k === cur) continue;
            if (isSampledTrack(parseInt(k, 10))) return k;
            set.delete(k);
        }
        return null;
    };
    const key = pick(_stale) || ((S.tickCount % 8) === 0 ? pick(_loading) : null);
    if (!key) return;
    const [t, c] = key.split('_').map((x) => parseInt(x, 10));
    const was = auInfo(t, c).state;
    const n = auRead(t, c);
    if (n && n.state !== was) S.screenDirty = true;
}

/* A Lazy chop is up in the editor (armed, running, or asking to keep). */
export function auLazyOpen() { return !!(S.auEditor && S.auEditor.mode === 'lazy'); }

/* Every clip of track t, re-read (a project load, a conversion), and its
 * PAD MODE Layout. */
export function auReadTrack(t) {
    /* an Audio track's clips each; a Slicer's slot alone (a clip index on a
     * Slicer reads the slot too — read as a clip's, every clip would seem to
     * hold the sample) */
    if (isSlicerTrack(t)) {
        auRead(t, AU_SLC);
        const lay = dspGet('t' + t + '_au_layout');
        if (lay !== null && lay !== undefined && lay !== '') S.auLayout[t] = parseInt(lay, 10) ? 1 : 0;   /* no answer: keep it */
    } else {
        for (let c = 0; c < NUM_CLIPS; c++) auRead(t, c);
        S.auLayout[t] = 0;
    }
    S.auPage[t] = 0;
}
/* A track that is no longer Audio / a Slicer forgets its clips and its slot. */
export function auForgetTrack(t) {
    for (let c = 0; c <= AU_SLC; c++) { S.auInfo[t][c] = null; auMarkStale(t, c); }
}

/* Session View / clip content: an Audio clip with a sample has content (a
 * Slicer's clips have their steps; the sample is the track's). */
export function auClipHasSample(t, c) {
    if (!isAudioTrack(t)) return false;
    const i = S.auInfo[t] && S.auInfo[t][c];
    return !!(i && i.name);
}

/* ---- writes (any context) ---- */

function setKey(t, sub, val) { host_module_set_param('t' + t + '_au_' + sub, String(val)); }

/* A pick is one undo step; `join`: part of a step already taken (In place
 * and Flatten: auUndoClips, then the clip's reset, then this), or of none
 * (a track's conversion to Audio). */
export function auPick(t, c, path, join) {
    if (!join) noteUndoUnit();
    setKey(t, join ? 'pick_join' : 'pick', c + '|' + path);
    S.auInfo[t][c] = Object.assign({}, auInfo(t, c), { state: 1, err: 0, name: '' });
    auMarkStale(t, c);
}

/* One undo step over clips `cs` of track t, before they are replaced (their
 * resets and picks then join it; the first reset marks Undo available) */
export function auUndoClips(t, cs) {
    setKey(t, 'undo', cs.join(' '));
}
/* A bank reset is one undo step (Josh, 2026-09-13: "it should be undoable on
 * every bank"), taken before its writes: an Audio clip's own, or a Slicer's
 * clips and slot. */
function auResetUndo(t, c) {
    noteUndoUnit();
    if (isSlicerTrack(t)) setKey(t, 'undo_slc', '');
    else auUndoClips(t, [c]);
}
/* ...and the lanes of what it reset go with it, as the MIDI banks' do: a lane
 * left in place would take the value back at its next point. The undo step
 * above holds them. */
function auResetLanes(t, c, keys) {
    for (const k of keys) automationClearKey(t, c, 'seq:' + t + ':' + k, false);
}

export function auClear(t, c) {
    noteUndoUnit();
    setKey(t, 'clear', c);
    S.auInfo[t][c] = Object.assign({}, auInfo(t, c), { state: 0, name: '', nframes: 0 });
    auMarkStale(t, c);
}

/* A key per field (see the engine): two fields on one key in one frame keep
 * only the second. */
export function auSet(t, c, field, v) {
    setKey(t, 'set_' + field, c + ' ' + v);
    auMarkStale(t, c);
}
/* AUTOMATION (Josh, 2026-10-31: Pitch, Detune, Gain, Revrs as a switch, and
 * Tempo). A hand on one of them — `field` is the info's name: gain, pitch,
 * detune, bpm10, dir — is heard as its `seq:<t>:au_*` target, as a bank
 * knob's turn is: Record takes it, a held step locks it, a plain turn is a
 * plain turn. The engine holds a playing lane's value live over the clip's
 * setting and the hand's write takes over from it (sp_track_audio set_). */
/* A lane lives on a sequencer clip: a Slicer's slot is heard through the
 * clip that is current. */
const laneClip = (t, c) => (c === AU_SLC ? auSeqClipOf(t) : c);
export function auAutoEdit(t, c, field, nv, cur) {
    const key = auAutoKey(field);
    if (key) automationParamEdit(t, laneClip(t, c), 'seq', t + ':' + key, String(nv), String(cur));
}
export function auAutoTouch(t, c, field, down) {
    const key = auAutoKey(field);
    if (key) automationParamTouch(t, laneClip(t, c), 'seq', t + ':' + key, down);
}
/* ALL SLICES' (SLICES with Shift): `field` atk, dec, gain, pitch, detune, rev,
 * play. Decay's lane value for Full (0) is 5001, the dial's top. */
const auDecWire = (f, v) => (f === 'dec' && (v | 0) === 0 ? 5001 : v | 0);
export function auSlicesAutoEdit(t, c, field, nv, cur) {
    const key = auSlicesAutoKey(field);
    if (key) automationParamEdit(t, laneClip(t, c), 'seq', t + ':' + key, String(auDecWire(field, nv)), String(auDecWire(field, cur)));
}
export function auSlicesAutoTouch(t, c, field, down) {
    const key = auSlicesAutoKey(field);
    if (key) automationParamTouch(t, laneClip(t, c), 'seq', t + ':' + key, down);
}
/* THE SCREEN'S COPY of a playing ALL SLICES lane: every chop's cached record
 * and the ALL SLICES row take the value the engine holds them at. */
export function auSlicesAutoMirror(t, field, val) {
    const c = isSlicerTrack(t) ? AU_SLC : (S.trackActiveClip[t] | 0);
    const v = field === 'dec' && val >= 5001 ? 0 : val;
    const fi = ALL_FIELDS.indexOf(field);
    if (fi < 0) return false;
    const a = _all.get(t + '_' + c);
    if (a && a[fi] === v) return true;
    const na = a ? a.slice() : new Array(ALL_FIELDS.length).fill(null);
    na[fi] = v;
    _all.set(t + '_' + c, na);
    for (const [k, r] of _sl) if (k.startsWith(t + '_' + c + '_') && r) r[field] = v;
    S.screenDirty = true;
    return true;
}
/* THE SCREEN'S COPY of a playing lane (soundSeqMirror hands it over): the
 * value the engine holds track t's playing clip at, into the info the SAMPLE
 * editor draws from. Writes nothing to the engine. */
export function auAutoMirror(t, field, val) {
    const c = isSlicerTrack(t) ? AU_SLC : (S.trackActiveClip[t] | 0);
    const i = S.auInfo[t] && S.auInfo[t][c];
    if (!i || i.state !== 2) return false;
    if ((i[field] | 0) === val) return true;
    const loc = Object.assign({}, i, { [field]: val });
    if (field === 'bpm10') { loc.rend = auPlayedEnd(t, c, loc); S.auStartsRev = (S.auStartsRev | 0) + 1; }
    if (field === 'dir') S.auStartsRev = (S.auStartsRev | 0) + 1;
    S.auInfo[t][c] = loc;
    S.screenDirty = true;
    return true;
}
/* A MACRO on an Audio clip's sound: `key` is one of the `seq:` keys above
 * (au_* or au_s_*), its value on track t's current clip in lane units
 * (Decay's Full is 5001), or null where there is nothing to drive — no
 * sample yet, ALL SLICES on a Loop clip, or the Tempo of a Free clip. `read` (tick context only): an
 * ALL SLICES row not yet read is read now. */
export function auMacroValue(t, key, read) {
    const st = SEQ_AUTO_TARGETS[key];
    if (!st || !auAutoBank(st.bank) || !isSampledTrack(t)) return null;
    const c = auClipOf(t), i = auInfo(t, c);
    if (i.state !== 2) return null;
    if (st.bank === AU_AUTO_BANK && st.field === 'bpm10' && auIsFree(i)) return null;   /* Free has no Tempo to drive: its knob is Speed */
    if (st.bank === AU_AUTO_BANK) return st.field === 'bpm10' ? (Math.round(auBpm(i) * 10) || 1200) : (i[st.field] | 0);
    if (!auIsSlice(i)) return null;
    let a = auAll(t, c);
    if (!a && read) a = auReadAll(t, c);
    if (!a) return null;                            /* not read yet: unknown, never a default to turn from */
    let v = a[ALL_FIELDS.indexOf(st.field)];        /* null: the slices differ */
    if (v == null) { const s1 = auSlice(t, c, 0); v = s1 ? s1[st.field] : DEFAULT_SLICE[st.field]; }
    return auDecWire(st.field, v);
}
/* ...and its write, as the SAMPLE / SLICES knob makes it: the clip's own
 * setting, heard by automation as that knob's turn. True when it moved. */
export function auMacroWrite(t, key, nv) {
    const st = SEQ_AUTO_TARGETS[key];
    const cur = auMacroValue(t, key, false);
    if (cur == null) return false;
    nv = Math.max(st.min, Math.min(st.max, nv | 0));
    if (nv === cur) return false;
    const c = auClipOf(t), f = st.field;
    if (st.bank === AU_AUTO_BANK) {
        const loc = Object.assign({}, auInfo(t, c), { [f]: nv });
        if (f === 'bpm10') loc.span = 0;                   /* a Tempo set: Bars give way */
        auSet(t, c, f === 'bpm10' ? 'bpm' : f, nv);
        auAutoEdit(t, c, f, nv, cur);
        if (f === 'bpm10') loc.rend = auPlayedEnd(t, c, loc);
        if (f === 'bpm10' || f === 'dir') S.auStartsRev = (S.auStartsRev | 0) + 1;
        S.auInfo[t][c] = loc;
    } else {
        const fv = f === 'dec' && nv >= 5001 ? 0 : nv;
        const a = auAll(t, c);
        auSetAll(t, c, f, fv);
        auSlicesAutoEdit(t, c, f, fv, f === 'dec' && cur >= 5001 ? 0 : cur);
        const na = a ? a.slice() : new Array(ALL_FIELDS.length).fill(null);
        na[ALL_FIELDS.indexOf(f)] = fv;
        _all.set(t + '_' + c, na);
    }
    S.screenDirty = true;
    return true;
}
function auSetSlice(t, c, l, field, v) {
    setKey(t, 'slice_' + field, c + ' ' + l + ' ' + v);
    _sl.delete(t + '_' + c + '_' + l);
    _all.delete(t + '_' + c);
    _stale.add(t + '_' + c);
}
function auSetAll(t, c, field, v) {
    setKey(t, 'all_' + field, c + ' ' + v);
    for (const k of _sl.keys()) if (k.startsWith(t + '_' + c + '_')) _sl.delete(k);
    _stale.add(t + '_' + c);
}

/* >Seq. A clip whose length was never set by hand (adaptive) grows to the
 * sample's Bars; a set length stays, the chops past it out of bounds (Josh,
 * 2026-10-28). The steps, length and resolution are read back after. */
export function auChop(t, c) {
    if (c === AU_SLC) c = auSeqClipOf(t);                      /* the steps are a clip's */
    setKey(t, 'chop', c + ' ' + (S.clipLengthManuallySet[t] && S.clipLengthManuallySet[t][c] ? 0 : 1));
    auMarkStale(t, AU_SLC);
    S.pendingStepsReread = 2; S.pendingStepsRereadTrack = t; S.pendingStepsRereadClip = c;
}
export function auLazyStart(t, c) { setKey(t, 'lazy', c + ' 1'); _lazy = { state: AU_LAZY_ARMED, n: 0, frame: 0 }; }
export function auLazyStop(t, c) { setKey(t, 'lazy', c + ' 0'); auMarkStale(t, c); }
export function auLazyTap(t) { setKey(t, 'lazy_tap', 1); }
export function auLazyKeep(t, c, keep) { setKey(t, 'lazy_keep', keep ? 1 : 0); _lazy = { state: 0, n: 0, frame: 0 }; auMarkStale(t, c); }
export function auLazyState() { return _lazy; }
/* The chop editor's writes (frames; an end of 0 = home). */
export function auSliceStart(t, c, l, frame) { auSetSlice(t, c, l, 'start', frame); }
export function auSliceEnd(t, c, l, frame) { auSetSlice(t, c, l, 'end', frame); }
export function auMarkAdd(t, c, frame) { setKey(t, 'mark_add', c + ' ' + frame); auMarkStale(t, c); }
export function auMarkDel(t, c, l) { setKey(t, 'mark_del', c + ' ' + l); auMarkStale(t, c); }
export function auManual(t, c) { setKey(t, 'manual', c); auMarkStale(t, c); }
/* Even's slices become the clip's own chops (Even Off). */
export function auEvenBake(t, c) { setKey(t, 'even_bake', c); auMarkStale(t, c); }
/* Transient chops: on (Even Off) or cancelled — the hand set untouched — and
 * baked into the hand set. */
export function auTrans(t, c, on) { setKey(t, 'set_trans', c + ' ' + (on ? 1 : 0)); auMarkStale(t, c); }
export function auTransBake(t, c) { setKey(t, 'trans_bake', c); auMarkStale(t, c); }

/* ---- formatting ---- */

function shortName(name) {
    const n = String(name || '').replace(/\.(wav|aif|aiff)$/i, '');
    return n.length > 14 ? n.slice(0, 13) + '~' : n;
}
/* "Missing: <name>" when the project's copy is gone (v1 default, Josh
 * 2026-10-27: "all sounds good"). */
export function auSampleName(t, c) {
    const i = auInfo(t, c);
    if (i.state === 1) {
        const p = _prog.get(t + '_' + c);
        return p > 0 && p < 100 ? 'Loading ' + p + '%' : 'Loading...';
    }
    if (i.state === 3) return i.err === 1 && i.name ? 'Missing: ' + shortName(i.name) : (AU_ERR_TEXT[i.err] || 'Failed');
    return i.name ? shortName(i.name) : 'No sample';
}
/* Pitch as a number in its box, as SHIFT is (Josh, 2026-10-28: the pitch knob
 * "doesn't read out any values" — an arc moved 1/24 a semitone). */
const pitchCell = (name, v) => ({ kind: 'valsq', label: 'Pitch', name: name + ' (semitones)',
                                  text: v == null ? '--' : (v >= 0 ? '+' : '') + v,
                                  ringNorm: ((v | 0) + 24) / 48 });
/* Detune as a knob (Josh, 2026-10-28: "detune should be a knob"): a centred
 * arc, the cents read out while it is touched. */
const detuneCell = (name, v) => ({ kind: 'arcbip', label: 'Detune', name: name + ' (cents)',
                                   text: v == null ? '--' : (v >= 0 ? '+' : '') + v,
                                   signed: (v | 0) / 50 });
const fmtDb = (v) => (v === 0 ? '0 dB' : (v > 0 ? '+' : '') + v + ' dB');
const fmtMs = (v) => (v > 0 ? '+' : '') + v + 'ms';
/* A frame as time: "1.234s", "1:02.35" past a minute. */
export function auFmtTime(frames, rate) {
    const s = (frames | 0) / (rate || 44100);
    if (s < 60) return s.toFixed(2) + 's';           /* 2 decimals, rounded (Josh, 2026-10-28) */
    const m = Math.floor(s / 60);
    const r = s - m * 60;
    return m + ':' + (r < 10 ? '0' : '') + r.toFixed(2);
}
/* The clip's real End: 0 in the engine means the sample's end. */
export function auEnd(i) { return i.rend > 0 ? i.rend : i.nframes; }

/* Even: Off, 2..128. */
export const AU_EVEN_MAX = 128;
const fmtEven = (v) => (v ? String(v) : 'Off');

/* ---- the AUDIO editor's pages ---- */

/* The editor's pages: SAMPLE's one, or on a Slice clip's SLICES the ALL
 * SLICES page (named CLIP) and SLICE n (Josh, 2026-10-28: SLICE n "only show
 * when sliice mode is active"). Mode is the CLIP bank's. */
/* The Track View sound bank's pages FOLLOW THE LAST EDITOR ENTERED (Josh,
 * 2026-10-29: "if the last thing you entered was slice, then knobs in
 * overview should be page-able, with one page for all slices and one for
 * current slice ... if it was sample, it should have the sample params
 * exposed"; "sample and slices pads are the doors"): after SLICES, ALL
 * SLICES ('CLIP') and SLICE n; after SAMPLE — or on a clip with no slices —
 * the sample's one page. Always a plain param grid, never the waveform. */
export function auPanelPages(t) {
    return (S.auSrc[t] === 'slices' && auIsSlice(auInfo(t, auClipOf(t)))) ? ['CLIP', 'SLICE'] : ['SAMPLE'];
}
/* There is no Track View sound bank: the sample's params are its editors'
 * alone, as an instrument's are (Josh, 2026-10-30: "putting the params on
 * track overview is a mistake ... just fall back to the last regular knob
 * bank"). Macros and automation reach them as any instrument's. */

export function auPanelPageName(ed) {
    const p = auPanelPages(ed.t);
    return p[Math.min(ed.page | 0, p.length - 1)];
}
export function auPanelTitle(ed) {
    const name = auPanelPageName(ed);
    const i = auInfo(ed.t, auClipOf(ed.t));
    if (name === 'SLICE') return 'SLICE ' + (auSelSlice(ed.t) + 1) + '/' + i.n;
    /* the first page says what it sets (Josh, 2026-10-28: "the "audio" bank
     * header should read "All slices" on the first page, and "Loop" when not
     * in slice mode") */
    if (name === 'CLIP') return 'ALL SLICES';
    return name;
}

/* a knob with nothing to set here (no sample, no such slice, a Free clip's REMIX): `na` keeps its ring dark */
const dash = (x) => Object.assign({}, x, { text: '--', na: true });
const BLANK = { kind: 'blank', label: '' };

const nudgeCell = (i) => ({ kind: 'arcbip', label: 'Nudge', name: 'Nudge (start vs the bar)', text: fmtMs(i.nudge), signed: i.nudge / 500 });

/* The sound fields, as cells (SLICE n: one slice; CLIP in Slice mode: every
 * slice, `--` while they differ). */
const soundCell = {
    pitch: (r) => pitchCell('Slice Pitch', r.pitch),
    detune: (r) => detuneCell('Slice Detune', r.detune),
    gain: (r) => ({ kind: 'arc', label: 'Gain', name: 'Slice Gain', text: r.gain == null ? '--' : fmtDb(r.gain), norm: ((r.gain | 0) + 40) / 52 }),
    rev: (r) => ({ kind: 'enumsq', label: 'Revrs', name: 'Reverse', text: r.rev == null ? '--' : (r.rev ? 'On' : 'Off'), options: ['Off', 'On'], sel: r.rev | 0 }),
    atk: (r) => ({ kind: 'arc', label: 'Attk', name: 'Attack', text: r.atk == null ? '--' : r.atk + 'ms', norm: Math.min(1, (r.atk | 0) / 2000) }),
    dec: (r) => ({ kind: 'arc', label: 'Decay', name: 'Decay', text: r.dec == null ? '--' : (r.dec ? r.dec + 'ms' : 'Full'),
                   norm: r.dec == null ? 0 : decayNorm(r.dec) }),   /* Full (0): the top */
    play: (r) => ({ kind: 'enumsq', label: 'Play', name: 'Play Mode', text: r.play == null ? '--' : AU_PLAY_NAMES[r.play], options: AU_PLAY_NAMES, sel: r.play | 0 }),
};
/* CLIP, Slice mode: knob k -> the ALL SLICES field it sets, into every slice's
 * own value: Pitch · Detune · Gain · Revrs · Attk · Decay · Play. SAMPLE's
 * Pitch / Detune / Gain are the base the slices add to (Josh, 2026-10-30:
 * "all slice params should ... set them all directly. sample params, however,
 * should be a base from which everything else is offset").
 * >Seq moved to the CLIP bank (Josh, 2026-10-28: "since it's about the
 * sequence, maybe we should put >seq in the clip BANK"), and Mode with it. */
/* The slice knobs, on SLICES' two pages and the ALL SLICES / SLICE n pages:
 * K4-K8 the same on both editor pages (Josh, 2026-10-30: the slice params
 * "duplicate of slice p2 params"; one knob, one param on both pages), Attk and
 * Decay on page 2's K1 / K2 where page 1 has Start and Zoom. */
export const SLICE_GRID = ['atk', 'dec', null, 'gain', 'pitch', 'detune', 'rev', 'play'];
/* ALL SLICES' automation lanes (ui_constants AU_SLICES_KEYS), cleared by its reset */
const AU_SLICES_LANES = ['au_s_atk', 'au_s_dec', 'au_s_rev', 'au_s_play'];

export function auPanelCells(ed) {
    const t = ed.t, c = auClipOf(t), i = auInfo(t, c);
    const has = i.state === 2;
    const page = auPanelPageName(ed);
    const live = (x) => (has || x === BLANK) ? x : dash(x);
    const pitch = pitchCell('Pitch', i.pitch);
    const detune = detuneCell('Detune', i.detune);
    const gain = { kind: 'arc', label: 'Gain', name: 'Gain', text: fmtDb(i.gain), norm: (i.gain + 40) / 52 };
    if (page === 'SAMPLE') {
        /* the sample's page (Josh, 2026-10-29: "automatable and performance
         * oriented params exposed on the knobs in track overview"); Sync is a
         * Loop clip's */
        {
            const fr = i.nframes || 1;
            const start = { kind: 'arc', label: 'Start', name: 'Start', text: auFmtTime(i.rstart, i.rate), norm: i.rstart / fr };
            const sync = syncCell(t, i);
            const bpm = auBpm(i);
            const tempo = { kind: 'valsq', label: 'Tempo', name: 'Tempo (the sample\'s own)',
                            text: bpm ? String(Number.isInteger(bpm) ? bpm : bpm.toFixed(1)) : '--',
                            norm: ((Math.round(auBpm(i) * 10) || 1200) - AU_BPM10_MIN) / (AU_BPM10_MAX - AU_BPM10_MIN) };
            /* a Slicer has no Start or Nudge: what plays is its chops */
            const slc = isSlicerTrack(t);
            /* Free: Speed mode and Speed for Sync and Tempo, no Nudge */
            if (auIsFree(i)) return [start, pitch, detune, gain, BLANK, BLANK, freeSyncCell(i), speedCell(i)].map(live);
            return [slc ? BLANK : start, pitch, detune, gain, BLANK, slc ? BLANK : nudgeCell(i), sync, tempo].map(live);
        }
    }
    if (page === 'CLIP') {
        /* every slice's sound here (Josh: "merge the "all slices" items to
         * this bank"): `--` while the slices differ, a turn sets them all */
        const a = auAll(t, c);
        const all = {};
        ALL_FIELDS.forEach((f, k) => { all[f] = a ? a[k] : null; });
        return SLICE_GRID.map((f) => {
            if (!f) return BLANK;
            const cell = soundCell[f](all);
            cell.name = 'All Slices: ' + cell.name.replace(/^Slice /, '');   /* "All Slices: Slice Detune" ran off the screen */
            return cell;
        }).map(live);
    }
    /* SLICE n */
    const l = auSelSlice(t);
    const r = auSlice(t, c, l) || DEFAULT_SLICE;
    const cells = SLICE_GRID.map((f) => (f ? soundCell[f](r) : BLANK));
    return (!has || l >= i.n) ? cells.map((x) => (x === BLANK ? x : dash(x))) : cells;
}

/* The AUDIO editor's knob rings: the cells it draws, every working knob
 * bound (a `--` that a turn sets still lights its floor), dark where a knob
 * does nothing — a page with no sample, a slice past the count, a blank. */
export function auPanelRingCells(ed) {
    const i = auInfo(ed.t, auClipOf(ed.t));
    const has = i.state === 2;
    const page = auPanelPageName(ed);
    const off = page === 'SLICE' && (!has || auSelSlice(ed.t) >= i.n);
    return auPanelCells(ed).map((x) => {
        if (!x || x.kind === 'blank' || off || !has) return null;
        return Object.assign({}, x, { ringBound: true });
    });
}

/* How a knob steps (ui_input_cc's classes): '' sweeps; 'pick' a step per
 * detent run — Pitch, a semitone at a time (Josh, 2026-10-28: the pitch
 * knob "is very touchy"); 'delib' for toggles and the rest that pick. */
export function auPanelKnobClass(ed, k) {
    const page = auPanelPageName(ed);
    if (page === 'SAMPLE') return k === 6 ? 'delib' : (k === 1 ? 'pick' : '');   /* Sync deliberate; Pitch picks */
    /* ALL SLICES / SLICE n: Pitch picks; Revrs and Play are deliberate */
    if (k === 4) return 'pick';
    return (k === 6 || k === 7) ? 'delib' : '';
}

/* Decay along the dial: shortest at the bottom, 5000 ms, then Full (0, no
 * decay) one step past it at the top (Josh, 2026-10-28: it "snaps to full at
 * the max dial position ... when it's turned all the way down. it should be
 * max at max when it's turned all the way up"). */
/* ...and along it LOGARITHMICALLY, ~7 % a detent and never less than 1 ms, so
 * the short end — where a small change is heard most — is as fine as the knob
 * allows (Josh, 2026-11-12: "it's really hard to dial in decays near the
 * minimum level, which is where subtle control is most important"; it was 5 ms
 * a detent there) */
const DEC_MIN = 5, DEC_MAX = 5000, DEC_RATIO = 1.07;
function stepDecay(v, steps) {
    if (v === 0) return steps < 0 ? (steps === -1 ? DEC_MAX : stepDecay(DEC_MAX, steps + 1)) : 0;
    let n = Math.round(v * Math.pow(DEC_RATIO, steps));
    if (n === v) n = v + (steps > 0 ? 1 : -1);
    if (n > DEC_MAX) return v === DEC_MAX ? 0 : DEC_MAX;
    return Math.max(DEC_MIN, n);
}
/* where a Decay sits along the dial (the arc): log, as the knob steps it */
export function decayNorm(ms) {
    return ms ? Math.max(0, Math.min(1, Math.log(ms / DEC_MIN) / Math.log(DEC_MAX / DEC_MIN))) * 0.95 : 1;
}

/* One field stepped: the next value, clamped. */
function stepSliceField(f, v, steps) {
    const dir = steps > 0 ? 1 : -1;
    if (f === 'pitch') return Math.max(-24, Math.min(24, v + dir));
    if (f === 'detune') return Math.max(-50, Math.min(50, v + steps));
    if (f === 'gain') return Math.max(-40, Math.min(12, v + dir));
    if (f === 'rev') return dir > 0 ? 1 : 0;
    if (f === 'play') return Math.max(0, Math.min(AU_PLAY_NAMES.length - 1, v + dir));
    if (f === 'atk') return Math.max(0, Math.min(2000, v + steps * (v < 100 ? 2 : 20)));
    if (f === 'dec') return stepDecay(v, steps);
    return v;
}

/* Delete + click on an Audio clip's CLIP bank: Mode back to Loop, Dir back to
 * Fwd. Strch is an action with nothing stored, and the MIDI CLIP bank's
 * settings (Res, InQ) are not on this bank, so a reset leaves them alone.
 * True when it changed. */
export function auClipReset(t, c) {
    const i = auInfo(t, c);
    if (i.state !== 2 || (!i.shot && !(i.dir | 0))) return false;
    auResetUndo(t, c);
    if (i.shot) auSet(t, c, 'shot', 0);
    if (i.dir | 0) auSet(t, c, 'dir', 0);
    auResetLanes(t, c, ['au_dir']);
    S.auInfo[t][c] = Object.assign({}, i, { shot: 0, dir: 0 });
    S.auStartsRev = (S.auStartsRev | 0) + 1;
    return true;
}
/* Dir (Josh, 2026-11-14: "make reverse a clip param since it's essentially
 * there for midi with sequence direction ... forward, reverse, pingpong,
 * reverse pingpong"), the MIDI clip's names. A Shot plays one pass, so it
 * offers Fwd and Bwd alone ("no sense in having those options when shot is
 * selected"), and a ping-pong set before shows as its first way. */
export const AU_DIR_NAMES = ['Fwd', 'Bwd', 'PPf', 'PPb'];
/* ...and as the MIDI clip's Dir widget lists them (ui_render KIT_DIR_NAMES):
 * the cell is the same arrow square (Josh, 2026-11-14: "direction should show
 * the arrows on the widget for consistency ... like on midi tracks") */
const AU_DIR_FULL = ['Forward', 'Backward', 'Ping Pong', 'Rev Ping Pong'];
export function auDirShown(i) { const d = i.dir | 0; return (i.shot && d >= 2) ? d - 2 : d; }
/* the clip plays backwards now: the engine's word while it sounds (a
 * ping-pong's pass), else its first pass's way */
export function auPlayRev(t) {
    if (_pos.t === t && _pos.on) return !!_pos.rev;
    const d = auDirShown(auInfo(t, auClipOf(t)));
    return d === 1 || d === 3;
}
/* An Audio clip's CLIP bank knobs: K1 Mode, K2 Strch — everything else is
 * SAMPLE's, on the pages after its waveform (Josh, 2026-11-14: "aside from
 * clip bank mode and stretch, let's figure out a way to put everything on
 * multiple audio editor pages"). Returns true when something changed. */
export function auClipBankKnob(t, k, steps) {
    const c = auClipOf(t), i = auInfo(t, c);
    const loc = Object.assign({}, i);
    if (!auIsLoop(i) || i.state !== 2) {
        return false;
    } else if (k === 6) {
        /* Dir: a detent a choice; a Shot's runs Fwd · Bwd */
        const cur = auDirShown(i), hi = i.shot ? 1 : 3;
        const v = Math.max(0, Math.min(hi, cur + (steps > 0 ? 1 : -1)));
        if (v === cur) return false;
        loc.dir = v; auSet(t, c, 'dir', v); auAutoEdit(t, c, 'dir', v, i.dir | 0);
    } else if (k === 0) {
        /* Mode: Loop · Shot — Shot plays the clip's length once per launch, then
         * the clip stops (Josh, 2026-10-29: "a one-shot mode ... fired off and stop
         * at their end"; 2026-11-10: "it should be a clip bank setting"). Every
         * other setting stays what it was ("settings should persist across loop
         * and one-shot"). Free is SAMPLE's Sync, with either (2026-11-14). */
        const v = steps > 0 ? 1 : 0;
        if (v === (i.shot ? 1 : 0)) return false;
        loc.shot = v; auSet(t, c, 'shot', v);
    } else if (k === 1 && auIsFree(i)) {
        /* Strch on a Free clip: x2 plays it twice as long — half the Speed —
         * /2 the reverse; the clip's length does not hold it */
        const up = steps > 0, sp = i.speed || 1000, ns = up ? Math.round(sp / 2) : sp * 2;
        if (ns < AU_SPEED_MIN || ns > AU_SPEED_MAX) {
            showActionPopupFor(1500, 'BEAT STRETCH', up ? 'EXPAND LIMIT' : 'COMPRESS LIMIT');
            return false;
        }
        loc.speed = ns; auSet(t, c, 'speed', ns);
        S.auStrchDir = { t, dir: up ? 1 : -1 };
    } else if (k === 1) {
        /* Strch (Josh, 2026-10-30: "an audio-based analog of what they do with
         * midi"): x2 doubles the Length AND the sample's Tempo — the Tempo says
         * how many bars the audio spans, so twice it spans twice the bars and,
         * synced, plays at half speed, filling the doubled clip as a MIDI x2
         * does — /2 the reverse; the Shift keeps its place. (It halved the
         * Tempo until Josh, 2026-10-30: "it seems like stretch on loop (x2) is
         * halving the tempo ... resulting in no change in sample playback,
         * just empty space after it".) */
        const ls = S.clipLoopStart[t][c] | 0;
        const len = S.clipLength[t][c] | 0 || 16, up = steps > 0;
        /* an odd Length halves down, as a MIDI clip's /2 does (it refused
         * here, and a Loop clip's Length is its sample's, often odd — Josh,
         * 2026-10-30: "doesn't want to /2 at all") */
        const nl = up ? len * 2 : Math.floor(len / 2), nb = up ? (i.bpm10 || 1200) * 2 : Math.round((i.bpm10 || 1200) / 2);
        /* with Bars set they double (or halve) instead: the Tempo they make
         * moves with them, and its limit is the one that counts */
        const bars = i.span > 0, ns = bars ? (up ? i.span * 2 : Math.round(i.span / 2)) : 0;
        const fb = bars ? Math.round(auBpm(i) * 10) * ns / i.span : nb;
        if (nl < 1 || ls + nl > 256 || fb < AU_BPM10_MIN || fb > AU_BPM10_MAX ||
            (bars && (ns < 1 || ns > AU_SPAN_MAX))) {
            /* at its limit: said, as a MIDI clip's Strch says it (it was silent: review) */
            showActionPopupFor(1500, 'BEAT STRETCH', up ? 'EXPAND LIMIT' : 'COMPRESS LIMIT');
            return false;
        }
        S.clipLength[t][c] = nl;
        S.clipLengthManuallySet[t][c] = true;
        host_module_set_param('t' + t + '_c' + c + '_loop_set', String((ls << 16) | nl));
        if (bars) { loc.span = ns; auSet(t, c, 'bars', ns); }
        else { loc.bpm10 = nb; auSet(t, c, 'bpm', nb); }
        if (i.rot) { loc.rot = up ? i.rot * 2 : Math.floor(i.rot / 2); auSet(t, c, 'rot', loc.rot); }
        S.auStrchDir = { t, dir: up ? 1 : -1 };
    } else return false;
    S.auInfo[t][c] = loc;
    S.auStartsRev = (S.auStartsRev | 0) + 1;
    return true;
}

/* Offset: the audio a step later (or earlier) inside the clip, wrapping
 * round, as Shift moves a sequence's notes. A Loop or Shot clip's, on the
 * grid or Free (where it is how far into Start..End a launch starts — Josh,
 * 2026-11-14); a Slicer's chops have none. True when it moved. */
export function auOffsetStep(t, c, steps) {
    const i = auInfo(t, c);
    if (i.state !== 2 || !auIsLoop(i) || isSlicerTrack(t) || !steps) return false;
    const tps = S.clipTPS[t][c] || 24, L = (S.clipLength[t][c] | 0 || 16) * tps;
    const v = (((i.rot | 0) % L + (steps > 0 ? tps : -tps)) % L + L) % L;
    if (v === (i.rot | 0)) return false;
    auSet(t, c, 'rot', v);
    S.auInfo[t][c] = Object.assign({}, i, { rot: v });
    S.auStartsRev = (S.auStartsRev | 0) + 1;
    return true;
}
/* The sample's Tempo by `steps` (1 BPM, Shift 0.1), from the Tempo it plays
 * at: Bars, where set, give way to it. Free's knob is Speed. True when it
 * changed. */
export function auTempoStep(t, c, steps) {
    const i = auInfo(t, c);
    if (i.state !== 2 || !steps) return false;
    if (auIsFree(i)) return auSpeedTurn(t, c, steps);
    const cur = Math.round(auBpm(i) * 10) || 1200;
    const v = Math.max(AU_BPM10_MIN, Math.min(AU_BPM10_MAX, cur + (steps > 0 ? 1 : -1) * (S.shiftHeld ? 1 : 10)));
    if (v === cur && !(i.span > 0)) return false;
    auSet(t, c, 'bpm', v);
    auAutoEdit(t, c, 'bpm10', v, cur);
    const loc = Object.assign({}, i, { bpm10: v, span: 0 });
    loc.rend = auPlayedEnd(t, c, loc);
    S.auInfo[t][c] = loc;
    S.auStartsRev = (S.auStartsRev | 0) + 1;
    return true;
}
/* The automation target a bank knob writes on track t, for the Track View's
 * touch gestures and its marks: an Audio clip's CLIP bank automates its Dir
 * (K7, au_dir) and nothing else (Mode, Strch) — not a sequence's knobs
 * either; every other bank, the table's. (The sample's own lanes are SAMPLE's
 * knobs'.) */
export function bankAutoTarget(t, bank, k, altMode) {
    if (bank === 0 && isSampledTrack(t) && !isSlicerTrack(t)) return k === 6 ? 'seq:' + t + ':au_dir' : null;
    return seqAutoTargetForKnob(t, bank, k, altMode);
}

/* The clip's Start by `steps` (frames: 1/500 of the sample a step, Shift
 * 1/5000), or its Length by `steps` steps — no End anywhere (Josh,
 * 2026-10-29: "having end available in one mode but not the other feels like
 * it's going to be confusing"). A Loop clip's Length is the clip's own (its
 * loop window, from where it starts); Slice's is how much of the sample is
 * chopped, in ticks at the Tempo, 0 = to the end. Returns true when it moved. */
export function auRangeStep(t, c, which, steps, per) {
    const i = auInfo(t, c);
    if (i.state !== 2 || !i.nframes) return false;
    const loc = Object.assign({}, i);
    const G = 16;
    if (which === 'start') {
        const st = per != null ? per : Math.max(1, Math.round(i.nframes / (S.shiftHeld ? 5000 : 500)));
        const hiS = (!auIsSlice(i) && i.cut > 0 ? Math.min(i.cut, i.nframes) : i.nframes) - G;   /* short of End */
        const v = Math.max(0, Math.min(hiS, i.rstart + steps * st));
        if (v === i.rstart) return false;
        loc.rstart = v; auSet(t, c, 'start', v);
        loc._t = t; loc._c = c;
        loc.rend = auPlayedEnd(t, c, loc);
    } else if (which === 'end') {
        /* a Loop clip's End (Josh, 2026-11-12: "i need it fine like start.
         * and maybe that should just BE knob 3 and we let the loop button
         * gestures handle per bar / per step"): `per` frames a detent, from
         * the end that plays; at the clip's or the file's end it is none */
        if (auIsSlice(i)) return false;
        const st = per != null ? per : Math.max(1, Math.round(i.nframes / 500));
        const fr = i.nframes | 0, on = i.cut > 0;
        /* from none, it starts where the clip ends now; up to the file's own
         * end (an End: the whole file looped), one detent past it none */
        const cur = on ? Math.min(i.cut, fr) : auPlayedEnd(t, c, Object.assign({}, i, { cut: 0 }));
        if (!on && steps > 0) return false;
        let v = Math.max(i.rstart + G, cur + steps * st), cut;
        if (v > fr) cut = cur >= fr ? 0 : fr;
        else cut = v;
        if (on ? cut === i.cut : cut === cur) return false;
        loc.cut = cut; auSet(t, c, 'end', cut);
        loc._t = t; loc._c = c;
        loc.rend = cut > 0 ? Math.min(cut, fr) : auPlayedEnd(t, c, loc);
    } else if (auIsSlice(i)) {
        /* a bar a detent, a step with Shift (Josh, 2026-10-30: "we need to be
         * able to fine adjust with shift modifier tempo ... and length") */
        const tps = S.clipTPS[t][c] || 24, fpt = auFpt(i), per = S.shiftHeld ? tps : 384;
        const toEnd = Math.floor((i.nframes - i.rstart) / fpt);
        const cur = i.slen > 0 ? i.slen : Math.ceil(toEnd / tps) * tps;
        let v = Math.max(tps, cur + steps * per);
        if (v >= toEnd) v = 0;
        if (v === (i.slen | 0)) return false;
        loc.slen = v; auSet(t, c, 'slen', v);
        loc.rend = v ? Math.min(i.nframes, Math.round(i.rstart + v * fpt)) : i.nframes;
    } else {
        const len = S.clipLength[t][c] | 0 || 16, ls = S.clipLoopStart[t][c] | 0;
        const per = S.shiftHeld ? 1 : Math.max(1, Math.round(384 / (S.clipTPS[t][c] || 24)));
        const v = Math.max(1, Math.min(256 - ls, len + steps * per));
        if (v === len) return false;
        S.clipLength[t][c] = v;
        S.clipLengthManuallySet[t][c] = true;
        host_module_set_param('t' + t + '_c' + c + '_loop_set', String((ls << 16) | v));
        loc.rend = Math.min(i.nframes, Math.round(i.rstart + v * (S.clipTPS[t][c] || 24) * auFpt(i)));
    }
    S.auInfo[t][c] = loc;
    S.auStartsRev = (S.auStartsRev | 0) + 1;
    return true;
}

/* A length in ticks as the screen says it: whole bars, else bars + 16ths
 * (Move's "1 + 0/16"). */
export function auFmtLen(ticks) {
    const bar = 384, st = 24;
    const b = Math.floor(ticks / bar), r = Math.round((ticks - b * bar) / st);
    if (!r) return b + (b === 1 ? ' BAR' : ' BARS');
    return b + ' + ' + r + '/16';
}
/* Where the clip ends in the file at its Tempo (the engine re-reads it; this is
 * the screen's until then). */
export function auPlayedEnd(t, c, i) {
    /* a Slicer: its range's End (frames; 0 = the file's end) */
    if (auIsSlice(i)) return i.cut > 0 ? Math.min(i.cut, i.nframes) : i.nframes;
    if (auIsFree(i)) return i.cut > 0 ? Math.min(i.cut, i.nframes) : i.nframes;   /* all of Start..End */
    const e = Math.min(i.nframes, Math.round(i.rstart + auLenTicks(t, c, i) * auFpt(i)));
    return !auIsSlice(i) && i.cut > 0 ? Math.min(e, i.cut) : e;
}
/* A clip's Length in ticks: a Loop clip's own, Slice's slen (0 = to the end) */
export function auLenTicks(t, c, i) {
    if (!auIsSlice(i)) return (S.clipLength[t][c] | 0 || 16) * (S.clipTPS[t][c] || 24);
    return Math.max(0, Math.round((auPlayedEnd(t, c, i) - i.rstart) / auFpt(i)));
}

/* One knob step on the AUDIO editor. Returns true when something changed. */
/* Delete + jog click (Josh, 2026-10-28: "can we have delete+click reset all
 * params on the page we're on in "audio"?"), as on every bank: CLIP — the
 * clip's Pitch, Detune and Gain in Loop or every slice's Revrs,
 * Attk, Decay and Play in Slice; SLICE n — that slice's sound. Returns true
 * when it ran. */
export function auPanelReset(ed) {
    const t = ed.t, c = auClipOf(t), i = auInfo(t, c);
    if (i.state !== 2) return false;
    const pn = auPanelPageName(ed);
    if (pn === 'CLIP' && auIsSlice(i)) {
        auResetUndo(t, c);
        for (const f of SLICE_GRID) if (f) auSetAll(t, c, f, DEFAULT_SLICE[f]);
        auResetLanes(t, c, AU_SLICES_LANES);
        _all.delete(t + '_' + c);
        for (const k of _sl.keys()) if (k.startsWith(t + '_' + c + '_')) _sl.delete(k);
        return true;
    }
    if (pn === 'SAMPLE') {
        const loc = Object.assign({}, i, { pitch: 0, detune: 0, gain: 0, nudge: 0 });
        auSet(t, c, 'pitch', 0); auSet(t, c, 'detune', 0); auSet(t, c, 'gain', 0);
        auSet(t, c, 'nudge', 0);
        S.auInfo[t][c] = loc;
        S.auStartsRev = (S.auStartsRev | 0) + 1;
        return true;
    }
    const l = auSelSlice(t);
    if (l >= i.n) return false;
    auResetUndo(t, c);
    for (const f of SLICE_FIELDS) auSetSlice(t, c, l, f, DEFAULT_SLICE[f]);
    return true;
}

export function auPanelKnob(ed, k, steps) {
    const t = ed.t, c = auClipOf(t), i = auInfo(t, c);
    const dir = steps > 0 ? 1 : -1;
    const page = auPanelPageName(ed);
    const loc = Object.assign({}, i);
    if (page === 'CLIP' || page === 'SAMPLE') {
        if (i.state !== 2) {
            return false;
        } else if (page === 'SAMPLE') {
            /* Start · Pitch · Detune · Gain · - · Nudge · Sync · Tempo (Dir is the CLIP bank's) */
            if (k === 0) return auRangeStep(t, c, 'start', steps);
            if (k === 1) { const v = Math.max(-24, Math.min(24, i.pitch + dir)); if (v === i.pitch) return false; loc.pitch = v; auSet(t, c, 'pitch', v); auAutoEdit(t, c, 'pitch', v, i.pitch); }
            else if (k === 2) { const v = Math.max(-50, Math.min(50, (i.detune | 0) + steps)); if (v === (i.detune | 0)) return false; loc.detune = v; auSet(t, c, 'detune', v); auAutoEdit(t, c, 'detune', v, i.detune | 0); }
            else if (k === 3) { const v = Math.max(-40, Math.min(12, i.gain + dir)); if (v === i.gain) return false; loc.gain = v; auSet(t, c, 'gain', v); auAutoEdit(t, c, 'gain', v, i.gain); }
            else if (k === 5) return !auIsFree(i) && auNudgeStep(t, c, steps);
            else if (k === 6) return auIsLoop(i) && auSampleP2Knob(t, c, 1, steps);
            else if (k === 7 && auIsFree(i)) return auSpeedTurn(t, c, steps);
            else if (k === 7) {
                /* from the Tempo it plays at: Bars, where set, give way to it */
                const cur = Math.round(auBpm(i) * 10) || 1200;
                const v = Math.max(AU_BPM10_MIN, Math.min(AU_BPM10_MAX, cur + steps * (S.shiftHeld ? 1 : 10)));
                if (v === cur && !(i.span > 0)) return false;
                loc.bpm10 = v; loc.span = 0; auSet(t, c, 'bpm', v); auAutoEdit(t, c, 'bpm10', v, cur);
            } else return false;
        } else {
            /* CLIP: a Slice clip's ALL SLICES (auPanelPages: the page is a Slice clip's alone) */
            const f = SLICE_GRID[k];
            if (!f) return false;
            const fi = ALL_FIELDS.indexOf(f);
            const a = auAll(t, c) || [];
            let base = a[fi];
            if (base == null) {
                const s1 = auSlice(t, c, 0);
                base = s1 ? s1[f] : DEFAULT_SLICE[f];
            }
            const v = stepSliceField(f, base, steps);
            if (v === a[fi]) return false;
            auSetAll(t, c, f, v);
            auSlicesAutoEdit(t, c, f, v, base);
            const na = a.length ? a.slice() : new Array(ALL_FIELDS.length).fill(null);
            na[fi] = v;
            _all.set(t + '_' + c, na);
            return true;
        }
    } else {
        const l = auSelSlice(t);
        if (i.state !== 2 || l >= i.n || !SLICE_GRID[k]) return false;
        const r = Object.assign({}, DEFAULT_SLICE, auSlice(t, c, l) || {});
        const f = SLICE_GRID[k];
        const v = stepSliceField(f, r[f], steps);
        if (v === r[f]) return false;
        r[f] = v;
        auSetSlice(t, c, l, f, v);
        _sl.set(t + '_' + c + '_' + l, r);
        return true;
    }
    S.auInfo[t][c] = loc;
    S.auStartsRev = (S.auStartsRev | 0) + 1;
    return true;
}

/* A knob's click alternate on track t's bank (ui_constants' table), but none
 * on a Loop clip's CLIP bank: its knobs are Nudge and Mode, not the melodic
 * clip's Res / Shift / Dir. */
export function knobAltOnTrack(t, padMode, bank, k) {
    /* a held step's page revealed over another bank (hold + jog right) is the
     * STEP page whatever the bank under it (device pass 2026-11-11: a Slicer
     * step's Start was unreachable from LIVE ARP) */
    if (S.stepReveal && S.heldStep >= 0) bank = BANK_STEP;
    if (bank === 0 && isSampledTrack(t) && auIsLoop(auInfo(t, auClipOf(t)))) return null;   /* Mode and Strch: no alts */
    /* a Slicer step: K3 Length, Start behind it (Josh, 2026-11-11: "why not
     * have start be the alt to length") */
    if (bank === BANK_STEP && padMode === PAD_MODE_SLICER) return k === 2 ? ['Length', 'Start'] : null;
    return knobAltFor(padMode, bank, k);
}

/* ---- the CLIP bank of an Audio clip: K1 Mode (Loop · Shot), K2 Strch; the
 * rest is SAMPLE's (Josh, 2026-11-14). Strch moves the waveform's grid, so
 * touching it shows the waveform. ---- */
export const AU_MODE_NAMES = ['Loop', 'Shot'];
/* the knobs whose turn moves the waveform: the card shows it while touched */
export function auClipWaveKnob(t, k) {
    if (!isSampledTrack(t) || isSlicerTrack(t)) return false;
    const i = auInfo(t, auClipOf(t));
    if (i.state !== 2 || !auIsLoop(i) || auIsFree(i)) return false;
    return k === 1;
}
export function auLoopBankCells(t) {
    const c = auClipOf(t), i = auInfo(t, c), has = i.state === 2;
    const live = (x) => (has ? x : dash(x));
    /* the header reads `name` while the knob is in hand: short, as the MIDI
     * bank's (a long one ran off the screen: found on the device) */
    const strch = { kind: 'valsq', label: 'Strch', name: 'Stretch',
                    text: (S.auStrchDir && S.auStrchDir.t === t && S.knobTouched === 1) ? (S.auStrchDir.dir > 0 ? 'x2' : '/2') : '1x' };
    const msel = i.shot ? 1 : 0;
    const mode = { kind: 'enumsq', label: 'Mode', name: 'Mode', text: AU_MODE_NAMES[msel],
                   options: AU_MODE_NAMES, sel: msel };
    const dsel = auDirShown(i), dopts = i.shot ? AU_DIR_FULL.slice(0, 2) : AU_DIR_FULL;
    const dir = { kind: 'dirsq', label: 'Dir', name: 'Playback Dir', text: AU_DIR_NAMES[dsel], options: dopts, sel: dsel };
    return [live(mode), live(strch), BLANK, BLANK, BLANK, BLANK, live(dir), BLANK];
}
/* ---- REMIX (Josh, 2026-11-10: "replacing midi effects banks on audio tracks
 * with loop remix effects like those on the yamaha rs7000"; 2026-11-11: "i
 * don't want to be slavish to the rs7k necessarily. is there a better way to
 * present the params to users that's more intuitive?") — per clip, on Audio
 * and Slicer alike: K1 Remix, K2 Chop (how the bar is cut, coarse -> fine),
 * K3 Order (where the pieces go, subtle -> wild; touch + click: Presets…,
 * the RS7000's 80 remixes), K4 Shuffle, K5 Reverse, K6 Stutter (touch +
 * click: Rate, then Vel), K7 Gaps (touch + click: Depth), K8 Pitch ±24. Every
 * % is how much of the bar it touches. The engine takes a change at the next
 * bar line. ---- */
export const RMX_TABLES_FOR_TEST = () => ({ rev: RMX_REV_COUNT, pmax: RMX_PITCH_MAX, chops: RMX_CHOPS });
export const RMX_FAMILIES = ['Normal', 'Reverse', 'Roll', 'Break', 'Pitch'];
const RMX_FAM_SHORT = ['Norm', 'Rev', 'Roll', 'Brk', 'Pitch'];
const RMX_RATES = ['Orig', '1/32', '1/64'];
/* the Chops, coarse -> fine: the engine's TYPE, its pieces in 1/16s (name
 * when short), and in full (test_remix_bank checks both against
 * dsp/seq8_remix_data.h's rmx_type_start) */
export const RMX_CHOPS = [
    { type: 0,  name: '10+6',    full: '10+6' },
    { type: 2,  name: '6+6+4',   full: '6+6+4' },
    { type: 1,  name: '2+6+2+6', full: '2+6+2+6' },
    { type: 6,  name: '5+5+5+1', full: '5+5+5+1' },
    { type: 3,  name: '5 pcs A', full: '2+4+4+4+2' },
    { type: 4,  name: '5 pcs B', full: '6+2+3+3+2' },
    { type: 5,  name: '5 pcs C', full: '2+6+2+3+3' },
    { type: 9,  name: '6 pcs A', full: '4+2+4+2+2+2' },
    { type: 10, name: '6 pcs B', full: '2+2+4+2+4+2' },
    { type: 8,  name: '8ths',    full: '8ths' },
    { type: 11, name: '8 pcs',   full: '4+4+2+2+1+1+1+1' },
    { type: 7,  name: '9 pcs',   full: '1+1+4+1+1+4+1+1+2' },
    { type: 13, name: '11 pcs',  full: '1+1+1+1+2+2+2+1+1+2+2' },
    { type: 12, name: '12 pcs',  full: '2+2+2+2+1+1+1+1+1+1+1+1' },
    { type: 14, name: '14 pcs',  full: '2+1+1+1+1+2+1+1+1+1+1+1+1+1' },
    { type: 15, name: '16ths',   full: '16ths' },
];
export function rmxChopIndex(type) { const i = RMX_CHOPS.findIndex((c) => c.type === (type | 0)); return i < 0 ? 0 : i; }
/* a preset's own dials (seq8_remix.h rmx_dials_of): shuffle reverse roll break pitch */
export function rmxPresetDials(set) {
    const fam = (set / 16) | 0, v = set % 16;
    const revN = RMX_REV_COUNT[v] | 0, pmax = RMX_PITCH_MAX[v] | 0;
    return [100, fam === 1 ? Math.floor((revN * 100 + 8) / 16) : 0, fam === 2 ? 100 : 0, fam === 3 ? 100 : 0, fam === 4 ? pmax : 0];
}
/* (per variation, from the engine's tables: reverse-flagged slots, the pitch shape's largest step —
 * test_remix_bank checks them against dsp/seq8_remix_data.h) */
const RMX_REV_COUNT = [4, 4, 4, 4, 8, 8, 8, 8, 8, 8, 8, 8, 8, 8, 11, 16];
const RMX_PITCH_MAX = [1, 2, 4, 5, 7, 5, 3, 6, 3, 7, 12, 24, 24, 19, 24, 24];
export function rmxPresetName(set) { return RMX_FAM_SHORT[(set / 16) | 0] + ' ' + ((set % 16) + 1); }
export function rmxPresetLongName(set) { return RMX_FAMILIES[(set / 16) | 0] + ' ' + ((set % 16) + 1); }
const RMX_DEF = [0, 0, 0, 1, 100, 0, 0, 0, 0, 0, 100];
function rmxGet(t) { const r = S.rmxSet[t]; return r ? (r.length >= 11 ? r : r.concat(RMX_DEF.slice(r.length))) : RMX_DEF.slice(); }
/* The Order list for the clip's Chop (the engine's tN_remix_orders): every
 * distinct bar the arrangements make, subtle -> wild, each { s: the setting,
 * mv: 1/16s moved, rev: the bar backwards }; cur where the clip's sits (-1 =
 * the bar as written). Re-read when the track, Chop or arrangement changes. */
export function rmxOrdersPoll(t) {
    const r = rmxGet(t), key = t + ':' + r[1] + ':' + r[2];
    if (S.rmxOrders && S.rmxOrders.key === key) return;
    const raw = dspGet('t' + t + '_remix_orders');
    if (raw == null) return;                          /* a mailbox miss: next tick */
    const p = String(raw).trim().split(' ');
    const list = p.slice(2).filter((x) => x.indexOf('.') > 0).map((x) => { const q = x.split('.'); return { s: q[0] | 0, mv: q[1] | 0, rev: (q[2] | 0) === 1 }; });
    const cur = p[0] | 0;                              /* a short or garbled reply: as written */
    S.rmxOrders = { key, cur: (cur >= 0 && cur < list.length) ? cur : -1, list };
}
function rmxOrdersFor(t) {
    const r = rmxGet(t);
    return (S.rmxOrders && S.rmxOrders.key === t + ':' + r[1] + ':' + r[2]) ? S.rmxOrders : null;
}
export function rmxOrderText(t) {
    const o = rmxOrdersFor(t);
    if (!o) return '..';
    if (o.cur < 0) return '--';
    return o.list[o.cur].rev ? 'Rev' : String(o.cur + 1);
}
/* how much of the bar the Order moves, for the pop-up: "6/16 MOVED" */
export function rmxOrderMoved(t) {
    const o = rmxOrdersFor(t);
    return (o && o.cur >= 0) ? o.list[o.cur].mv : 0;
}
export function rmxBankCells(t) {
    const r = rmxGet(t), o = rmxOrdersFor(t);
    const pct = (label, name, v) => ({ kind: 'valsq', label, name, text: (v | 0) + '%', ringNorm: (v | 0) / 100 });
    const on = { kind: 'enumsq', label: 'Remix', name: 'Remix', text: r[0] ? 'On' : 'Off', options: ['Off', 'On'], sel: r[0] ? 1 : 0 };
    const ch = RMX_CHOPS[rmxChopIndex(r[1])];
    const chop = { kind: 'valsq', label: 'Chop', name: 'Chop', text: ch.name, cardText: ch.full,
                   ringNorm: rmxChopIndex(r[1]) / (RMX_CHOPS.length - 1) };
    const ot = rmxOrderText(t);
    const order = { kind: 'valsq', label: 'Order', name: 'Order', text: ot,
                    cardText: (o && o.cur >= 0 && !o.list[o.cur].rev) ? ot + '/' + o.list.length : ot,
                    ringNorm: (o && o.list.length > 1 && o.cur >= 0) ? o.cur / (o.list.length - 1) : 0 };
    let k6;
    if (S.rmxK6 === 1) k6 = { kind: 'enumsq', label: 'Rate', name: 'Stutter Rate', text: RMX_RATES[r[9] | 0], options: RMX_RATES, sel: r[9] | 0 };
    else if (S.rmxK6 === 2) k6 = { kind: 'enumsq', label: 'Vel', name: 'Stutter Vel', text: r[3] === 0 ? 'Off' : 'On', options: ['Off', 'On'], sel: r[3] === 0 ? 0 : 1 };
    else k6 = pct('Stutr', 'Stutter', r[6]);
    const k7 = S.rmxK7 ? pct('Depth', 'Gap Depth', r[10]) : pct('Gaps', 'Gaps', r[7]);
    const cells = [on, chop, order, pct('Shufl', 'Shuffle', r[4]), pct('Revrs', 'Reverse', r[5]), k6, k7,
            { kind: 'valsq', label: 'Pitch', name: 'Pitch', text: ((r[8] | 0) > 0 ? '+' : '') + (r[8] | 0) + 'st',
              ringNorm: ((r[8] | 0) + 24) / 48 }];
    /* a Free clip has no bars to remix: the setting is kept, unheard, dashed */
    return rmxOffFree(t) ? cells.map(dash) : cells;
}
function rmxOffFree(t) { return !isSlicerTrack(t) && auIsFree(auInfo(t, auClipOf(t))); }
/* The bar's picture (the engine's tN_remix_map): per 1/16 { src, fl, pit } —
 * fl 1 reversed, 2 rolled, 4 cut short, 8 silent, 16 a piece starts. Read
 * while a REMIX knob is in hand, again after each change (rmxMapPoll, from
 * the tick). */
export function rmxMapPoll(t) {
    if (!(S.rmxMapDirty || S.rmxMapT !== t)) return;
    const raw = dspGet('t' + t + '_remix_map');
    if (raw == null) return;                          /* a mailbox miss: next tick */
    S.rmxMap = String(raw).split(' ').map((x) => { const p = x.split('.'); return { src: p[0] | 0, fl: p[1] | 0, pit: p[2] | 0 }; });
    S.rmxMapT = t;
    S.rmxMapDirty = false;
}
/* a preset (Presets…): the arrangement and its own dials, as the engine's remix_var */
export function rmxApplyPreset(t, set) {
    const r = rmxGet(t).slice(), d = rmxPresetDials(set);
    r[2] = set; r[4] = d[0]; r[5] = d[1]; r[6] = d[2]; r[7] = d[3]; r[8] = d[4]; r[9] = 0; r[10] = 100;
    S.rmxSet[t] = r;
    host_module_set_param('t' + t + '_remix_var', String(set));
    S.rmxMapDirty = true;
}
/* Delete + click on REMIX: the clip's REMIX back to a fresh clip's (Off, the
 * first Chop and arrangement, its dials, Vel On). One undo step. True when it
 * changed. */
export function rmxBankReset(t) {
    const r = rmxGet(t), c = auClipOf(t);
    if (r.every((v, i) => (v | 0) === RMX_DEF[i])) return false;
    auResetUndo(t, c);
    const send = (key, v) => host_module_set_param('t' + t + '_' + key, String(v));
    send('remix_on', 0); send('remix_type', 0);
    send('remix_var', 0);                                /* the arrangement and its own dials */
    send('remix_rvel', 1);
    S.rmxSet[t] = RMX_DEF.slice();
    S.rmxMapDirty = true;
    return true;
}
/* a REMIX knob moved by `steps`: detents for the pick knobs (Chop, Order,
 * Rate) and the toggles, a value delta for the amounts (1 % a unit; the
 * input side paces them like any continuous knob). Returns true when it
 * changed. */
export function rmxBankKnob(t, k, steps) {
    if (rmxOffFree(t)) return false;
    const r = rmxGet(t).slice();
    const send = (key, v) => host_module_set_param('t' + t + '_' + key, String(v));
    const done = () => { S.rmxSet[t] = r; S.rmxMapDirty = true; S.rmxCard = true; return true; };
    const dial = (i, key, max, per, min) => {
        const v = Math.max(min | 0, Math.min(max, (r[i] | 0) + steps * per));
        if (v === (r[i] | 0)) return false;
        r[i] = v; send(key, v); return done();
    };
    if (k === 0) { const v = steps > 0 ? 1 : 0; if (v === r[0]) return false; r[0] = v; send('remix_on', v); return done(); }
    if (k === 1) {
        const i = Math.max(0, Math.min(RMX_CHOPS.length - 1, rmxChopIndex(r[1]) + steps));
        if (RMX_CHOPS[i].type === r[1]) return false;
        r[1] = RMX_CHOPS[i].type; send('remix_type', r[1]); return done();
    }
    if (k === 2) {
        const o = rmxOrdersFor(t);
        if (!o || !o.list.length) return false;
        const from = o.cur >= 0 ? o.cur : (steps > 0 ? -1 : o.list.length);
        const i = Math.max(0, Math.min(o.list.length - 1, from + steps));
        if (i === o.cur) return false;
        r[2] = o.list[i].s; send('remix_ord', r[2]);
        S.rmxOrders = { key: t + ':' + r[1] + ':' + r[2], cur: i, list: o.list };
        return done();
    }
    if (k === 3) return dial(4, 'remix_shuf', 100, 1);
    if (k === 4) return dial(5, 'remix_rev', 100, 1);
    if (k === 5) {
        if (S.rmxK6 === 1) return dial(9, 'remix_rate', 2, 1);
        if (S.rmxK6 === 2) {
            const v = steps > 0 ? 1 : 0; if (v === (r[3] === 0 ? 0 : 1)) return false;
            r[3] = v; send('remix_rvel', v); return done();
        }
        return dial(6, 'remix_roll', 100, 1);
    }
    if (k === 6) return S.rmxK7 ? dial(10, 'remix_bdep', 100, 1) : dial(7, 'remix_brk', 100, 1);
    if (k === 7) return dial(8, 'remix_pit', 24, 1, -24);     /* bipolar: negative mirrors the shape */
    return false;
}

/* Loop's Shift in the clip's steps, 0 .. its length - 1 */
function auShiftSteps(t, c, i) {
    const tps = S.clipTPS[t][c] || 24, L = (S.clipLength[t][c] | 0 || 16) * tps;
    return Math.round(((i.rot | 0) % L) / tps);
}
/* Offset as a note value: steps of the clip's resolution, so 3/16 at 1/16
 * steps, 3/8 at 1/8 (Josh, 2026-11-12: "shift param should be labeled offset
 * and work in 1/16ths ... it needs to display as such" · "if it's tied to
 * track resolution that's fine") — a bar is 384 ticks */
export function auOffsetText(t, c, i) {
    const tps = S.clipTPS[t][c] || 24, n = auShiftSteps(t, c, i);
    return (384 % tps === 0) ? n + '/' + (384 / tps) : '+' + n;
}
/* How far round the clip Offset has turned it, 0..1 */
export function auShiftNorm(t, c, i) {
    return Math.min(1, auShiftSteps(t, c, i) / Math.max(1, (S.clipLength[t][c] | 0) || 16));
}
/* Offset's cell: its ring how far round the clip it has turned */
export function offsetCell(t, c, i) {
    return { kind: 'valsq', label: 'Offst', name: 'Offset', text: auOffsetText(t, c, i),
             norm: auShiftNorm(t, c, i), ringNorm: auShiftNorm(t, c, i) };
}
/* Tempo's cell: the sample's own, as it plays (`opens`: touch + click, the
 * SAMPLE editor's menu) */
function tempoCell(i, opens) {
    const bpm = auBpm(i);
    const cell = { kind: 'valsq', label: 'Tempo', name: 'Tempo (the sample\'s own)',
                   text: bpm ? String(Number.isInteger(bpm) ? bpm : bpm.toFixed(1)) : '--',
                   norm: ((Math.round(bpm * 10) || 1200) - AU_BPM10_MIN) / (AU_BPM10_MAX - AU_BPM10_MIN) };
    cell.ringNorm = cell.norm;           /* the LED ring where it sits */
    if (opens) cell.opens = true;
    return cell;
}
/* The alt bit a physical knob flips and reads. On a Slice clip's CLIP bank Res
 * (and its Zoom) sits on K4, Mode having taken K1; it keeps Res's own bit 0,
 * which the CLIP cells and the knob it turns read. Every other knob: its own. */
export function auAltBit(t, bank, k) {
    return k;            /* (Res sat on K4 while a Slice clip's Mode had K1; it is K1 again) */
}

/* ---- SAMPLE's second page: what needs no waveform (Josh, 2026-10-29) —
 * K1 Sync (a Loop clip's), K2 Pitch, K3 Detune, K4 Gain, K5 Tempo, K6 Revrs
 * (Josh, 2026-11-02: "move knob order: 1: sync, 2 pitch, 3 detune, 4 gain,
 * 5 tempo, 6 reverse" · "page 2 only"). Orig left its knob for Tempo's menu
 * (touch Tempo + click: Fit to clip · Original tempo). ---- */
/* SAMPLE's pages after its waveform (Josh, 2026-11-14: "keep waveform view
 * the way it is. those params and all others not in clip get put on
 * thoughtfully organized pages that follow the waveform page" · "think about
 * knob organization as the oled displays it: 2 rows of 4"). Each setting sits
 * on the knob page 1 gives it, where page 1 has it:
 *   page 2 TIME   Sync  Warp  Nudge Offset      (Free: Speed on Tempo's knob,
 *                  -     -    Tempo Bars          no Bars)
 *   page 3 SOUND   -     -     -     -
 *                 Pitch Detune -     Gain
 * A knob that does nothing on this clip reads `--` (a Slicer: Sync, Nudge,
 * Offset; Free: Bars). */
export const AU_P2_FIELDS = ['free', 'sync', 'nudge', 'offset', null, null, 'tempo', 'bars'];
export const AU_P3_FIELDS = [null, null, null, null, 'pitch', 'detune', null, 'gain'];
export const AU_P2_OFFSET = 3, AU_P2_TEMPO = 6, AU_P2_BARS = 7;
export const AU_SAMPLE_PAGES = 3;
/* The fields on SAMPLE page `page` (0 the waveform's, 1 TIME, 2 SOUND). */
export function auPageFields(page) {
    return page === 2 ? AU_P3_FIELDS : page === 1 ? AU_P2_FIELDS : [null, null, null, 'offset', 'pitch', 'detune', 'tempo', 'gain'];
}
/* Setting f of clip c on track t, as its knob's cell. */
export function auSampleFieldCell(t, c, f) {
    const i = auInfo(t, c), slc = isSlicerTrack(t), free = auIsFree(i), loop = auIsLoop(i) && !slc;
    const live = (x) => (i.state === 2 ? x : dash(x));
    const off = (x) => dash(x);   /* does nothing on this clip */
    if (f === 'free') return loop ? live(clockCell(i)) : off(clockCell(i));
    if (f === 'sync') return live(free ? freeSyncCell(i) : syncCell(t, i));
    if (f === 'nudge') return slc ? off(nudgeCell(i)) : live(nudgeCell(i));
    if (f === 'offset') return loop ? live(offsetCell(t, c, i)) : off(offsetCell(t, c, i));
    /* the corner brackets: touch + click opens Tempo's menu (Josh, 2026-11-02:
     * "tempo needs the corner indicators to show it's touch click") */
    if (f === 'tempo') return live(free ? speedCell(i) : tempoCell(i, true));
    if (f === 'bars') {
        const b = auBarsOf(i);
        const bars = { kind: 'valsq', label: 'Bars', name: 'Bars (the sample\'s own)', text: auBarsText(b),
                       norm: Math.min(1, b / 16), ringNorm: Math.min(1, b / 16) };
        return auIsLoop(i) && !free ? live(bars) : off(bars);
    }
    if (f === 'pitch') return live(pitchCell('Pitch', i.pitch));
    if (f === 'detune') return live(detuneCell('Detune', i.detune));
    if (f === 'gain') return live({ kind: 'arc', label: 'Gain', name: 'Gain', text: fmtDb(i.gain), norm: (i.gain + 40) / 52 });
    return BLANK;
}
/* Page 2 (TIME) and page 3 (SOUND) as cells. */
export function auSamplePageCells(t, c, page) { return auPageFields(page).map((f) => (f ? auSampleFieldCell(t, c, f) : BLANK)); }
export function auSampleP2Cells(t, c) { return auSamplePageCells(t, c, 1); }
export function auSampleP3Cells(t, c) { return auSamplePageCells(t, c, 2); }
/* A cell's LED ring: its place, or dark where the knob does nothing. */
export function auCellRing(cell) {
    if (!cell || cell.kind === 'blank' || cell.na) return null;
    const at = (n) => ({ kind: 'arc', norm: Math.max(0, Math.min(1, n)) });
    if (cell.options && cell.options.length > 1) return at((cell.sel | 0) / (cell.options.length - 1));
    if (cell.signed != null) return at((cell.signed + 1) / 2);
    if (cell.ringNorm != null) return at(cell.ringNorm);
    if (cell.norm != null) return at(cell.norm);
    return null;
}
/* the knobs on SAMPLE's later pages whose turn moves the waveform: the card
 * shows it while touched (Offset, the Tempo, Bars; on Free, Offset alone) */
export function auSampleWaveKnob(t, c, page, k) {
    if (!isSampledTrack(t) || isSlicerTrack(t) || page !== 1) return false;
    const i = auInfo(t, c);
    if (i.state !== 2 || !auIsLoop(i)) return false;
    if (auIsFree(i)) return k === AU_P2_OFFSET;
    return k === AU_P2_OFFSET || k === AU_P2_TEMPO || k === AU_P2_BARS;
}
/* A turn on SAMPLE's second page. Returns true when something changed. */
export function auSampleP2Knob(t, c, k, steps) {
    const i = auInfo(t, c);
    if (i.state !== 2 || !steps) return false;
    const loc = Object.assign({}, i);
    if (k === 1 && isSlicerTrack(t)) return auSlcSyncTurn(t, c, steps);
    else if (k === 1 && auIsFree(i)) {
        /* Free: Pitch · Warp */
        const v = steps > 0 ? 0 : 2;
        if (v === ((i.sync | 0) === 2 ? 2 : 0)) return false;
        loc.sync = v; auSet(t, c, 'sync', v);
    } else if (k === 1) {
        const ti = Math.max(0, Math.min(AU_SYNC_NAMES.length - 1, auSyncIdx(i) + (steps > 0 ? 1 : -1)));
        if (AU_SYNC_VALS[ti] === (i.sync | 0)) return false;
        loc.sync = AU_SYNC_VALS[ti]; auSet(t, c, 'sync', loc.sync);
    } else return false;
    S.auInfo[t][c] = loc;
    S.auStartsRev = (S.auStartsRev | 0) + 1;
    return true;
}
/* Trim (op 0) / Normalize (op 1) the clip's sample: a new sample for this
 * clip, or `ow` the project's copy (every clip on it). The engine does it off
 * the audio thread; the clip reads as loading until it lands. */
export function auEdit(t, c, op, ow) {
    const i = auInfo(t, c);
    if (i.state !== 2) return false;
    if (!ow) noteUndoUnit();   /* Overwrite cannot be undone (the engine drops a step on that file) */
    _editWatch.set(t + '_' + c, op ? 'NORMALIZE' : 'TRIM');   /* its answer: a refusal is said (auRead) */
    setKey(t, 'edit', c + ' ' + (op ? 1 : 0) + ' ' + (ow ? 1 : 0));
    S.auInfo[t][c] = Object.assign({}, i, { state: 1 });
    auMarkStale(t, c);
    return true;
}
/* Whether Trim would cut anything: the clip plays less than the whole file */
export function auTrimCuts(t, c) {
    const i = auInfo(t, c);
    if (i.state !== 2 || !i.nframes) return false;
    return (i.rstart | 0) > 0 || auPlayedEnd(t, c, i) < i.nframes;
}
/* Delete + click on SAMPLE's page 2: Gain, Pitch and Detune back to
 * their defaults (Tempo and Sync are the sample's, not a sound to reset). */
export function auSampleReset(t, c) {
    const i = auInfo(t, c);
    if (i.state !== 2) return false;
    auResetUndo(t, c);
    for (const f of ['gain', 'pitch', 'detune']) auSet(t, c, f, 0);
    auResetLanes(t, c, ['au_gain', 'au_pitch', 'au_detune']);
    S.auInfo[t][c] = Object.assign({}, i, { gain: 0, pitch: 0, detune: 0 });
    S.auStartsRev = (S.auStartsRev | 0) + 1;
    return true;
}
/* A Slicer page's Delete + click: `fields` of the picked slice — or, `all`,
 * of every slice — back to their defaults. True when something was set. */
export function auSlicerReset(t, c, fields, all) {
    const i = auInfo(t, c);
    if (i.state !== 2 || !fields.length) return false;
    const l = auSelSlice(t);
    if (!all && l >= i.n) return false;
    auResetUndo(t, c);
    for (const f of fields) {
        if (all) auSetAll(t, c, f, DEFAULT_SLICE[f]);
        else auSetSlice(t, c, l, f, DEFAULT_SLICE[f]);
    }
    _all.delete(t + '_' + c);
    for (const k of _sl.keys()) if (k.startsWith(t + '_' + c + '_')) _sl.delete(k);
    S.screenDirty = true;
    return true;
}
/* Whether slice k of a Slicer is heard: inside the range (a hard edge — Josh,
 * 2026-11-15), from where it lies (auMarks) and the range. */
export function auSliceHeard(i, m) {
    if (!m) return false;
    const rs = i.rstart | 0, re = auPlayedEnd(-1, -1, i);
    return m[1] > rs && m[0] < re;
}

/* TIME back to its defaults: Sync Grid, Warp Warp (a Slicer's Off), Nudge 0,
 * Offset 0. Tempo and Bars are the sample's own, not settings with a default:
 * they stay. True when anything changed. */
export function auTimeReset(t, c) {
    const i = auInfo(t, c);
    if (i.state !== 2) return false;
    const slc = isSlicerTrack(t), loc = Object.assign({}, i);
    const todo = [['sync', 'sync']].concat(slc ? [] : [['free', 'free'], ['nudge', 'nudge'], ['rot', 'rot']])
        .filter(([f]) => (i[f] | 0) !== 0);
    if (!todo.length) return false;
    auResetUndo(t, c);
    for (const [f, key] of todo) { auSet(t, c, key, 0); loc[f] = 0; }
    loc.rend = auPlayedEnd(t, c, loc);
    S.auInfo[t][c] = loc;
    S.auStartsRev = (S.auStartsRev | 0) + 1;
    return true;
}
/* Orig: the sample's Tempo becomes the project's */
export function auOrig(t, c) {
    const i = auInfo(t, c);
    if (i.state !== 2) return false;
    auResetUndo(t, c);                                  /* one undo step, as Fit is */
    auSet(t, c, 'orig', 0);
    const bpm = S.bpmMirror > 0 ? S.bpmMirror : 120;   /* the DSP sets the same from its own */
    S.auInfo[t][c] = Object.assign({}, i, { bpm10: Math.round(bpm * 10), span: 0 });   /* a Tempo set: Bars give way */
    S.auStartsRev = (S.auStartsRev | 0) + 1;
    return true;
}
/* Fit to clip (Josh, 2026-11-02: Fit stretches the sample to fill the clip's
 * length whatever its tempo — "once"): the Bars set to the clip's length up
 * to its loop's end (the loop's window lies over the sample from Start), so
 * Start..End — or Start to the file's end — fills it; the Tempo follows.
 * Changing the clip's length later does not fit again (Josh, 2026-11-13: the
 * loop length "changes how much of that loop plays back"). One undo step.
 * Returns the Tempo x10 it makes, 0 if nothing changed, -1 past the Tempo's
 * range. */
export function auFit(t, c) {
    const i = auInfo(t, c);
    if (i.state !== 2 || !auIsLoop(i) || !i.nframes) return 0;
    const ticks = Math.min(AU_SPAN_MAX, Math.round(((S.clipLoopStart[t][c] | 0) + (S.clipLength[t][c] | 0 || 16)) * (S.clipTPS[t][c] || 24)));
    const frames = (i.cut > 0 ? Math.min(i.cut, i.nframes | 0) : (i.nframes | 0)) - (i.rstart | 0);
    if (frames <= 0 || ticks <= 0) return 0;
    const v = Math.round(600 * (i.rate || 44100) * ticks / (frames * 96));
    if (v < AU_BPM10_MIN || v > AU_BPM10_MAX) return -1;
    if (ticks === (i.span | 0)) return v;
    noteUndoUnit();
    auUndoClips(t, [c]);
    auSet(t, c, 'bars', ticks);
    const loc = Object.assign({}, i, { span: ticks });
    loc.rend = auPlayedEnd(t, c, loc);
    S.auInfo[t][c] = loc;
    S.auStartsRev = (S.auStartsRev | 0) + 1;
    return v;
}
/* Nudge (SAMPLE's K8): the sample against the bar, 5 ms a detent (Shift 1) */
export function auNudgeStep(t, c, steps) {
    const i = auInfo(t, c);
    if (i.state !== 2 || !steps) return false;
    const v = Math.max(-500, Math.min(500, (i.nudge | 0) + steps * (S.shiftHeld ? 1 : 5)));
    if (v === (i.nudge | 0)) return false;
    auSet(t, c, 'nudge', v);
    S.auInfo[t][c] = Object.assign({}, i, { nudge: v });
    S.auStartsRev = (S.auStartsRev | 0) + 1;
    return true;
}

/* ---- PAD MODE on an Audio track: K1 Layout ---- */
export function auPadModeCells(t) {
    const v = S.auLayout[t] | 0;
    return [{ kind: 'enumsq', label: 'Layout', name: 'Pad Layout', text: AU_LAYOUT_NAMES[v], sq: v ? '16' : '4R',
              options: AU_LAYOUT_NAMES, sel: v }, BLANK, BLANK, BLANK, BLANK, BLANK, BLANK, BLANK];
}

/* ---- pads ---- */

/* The chop under a pad, both modes, on the track's pad page (Octave Up /
 * Down; 32 chops a page). PAD MODE's Layout (Josh, 2026-10-28: "[4 rows/16
 * pads] for the 2 modes"): 4 Rows, the timeline, row by row from the
 * bottom-left, 8 a row; 16 Pads, the left 4x4 then the right 4x4. */
/* PAD MODE's Layout is a Slice clip's: a Loop clip's pads are always 4 Rows
 * (Josh, 2026-10-30: "pad mode should only change how slices are played and
 * displayed. loop mode should always be 4 rows"). */
export function auLayoutOn(t) { return !!(S.auLayout[t] | 0) && auIsSlice(auInfo(t, auClipOf(t))); }
export function auPadToSlice(padIdx, t = S.activeTrack) {
    let k = padIdx;
    if (auLayoutOn(t)) {
        const col = padIdx % 8, row = Math.floor(padIdx / 8);
        k = col < 4 ? row * 4 + col : 16 + row * 4 + (col - 4);
    }
    return (S.auPage[t] | 0) * AU_PAGE + k;
}
/* The pad of chop k (auPadToSlice's inverse); -1 off the page showing. */
export function auSliceToPad(k, t = S.activeTrack) {
    const page = Math.floor(k / AU_PAGE), j = k % AU_PAGE;
    if (page !== (S.auPage[t] | 0)) return -1;
    if (!auLayoutOn(t)) return j;
    return j < 16 ? Math.floor(j / 4) * 8 + (j % 4) : Math.floor((j - 16) / 4) * 8 + 4 + ((j - 16) % 4);
}
/* How many pad pages the clip's chops fill (at least one). */
export function auPages(t) {
    const i = auInfo(t, auClipOf(t));
    return auIsSlice(i) ? Math.max(1, Math.ceil(i.n / AU_PAGE)) : 1;   /* Loop: its sections fill one */
}
/* Show pad page p of track t (clamped). Returns true when it moved. */
export function auSetPage(t, p) {
    const np = Math.max(0, Math.min(auPages(t) - 1, p | 0));
    if (np === (S.auPage[t] | 0)) return false;
    S.auPage[t] = np;
    S.pendingPadNoteMapRecompute = true;
    S.ledsDirtyAudio = true;
    S.screenDirty = true;
    return true;
}
/* PAD MODE's Layout, kept by the engine with the project. */
export function auSetLayout(t, v) {
    v = v ? 1 : 0;
    if (v === (S.auLayout[t] | 0)) return false;
    S.auLayout[t] = v;
    setKey(t, 'layout', v);
    S.pendingPadNoteMapRecompute = true;
    S.ledsDirtyAudio = true;
    return true;
}
/* The section (auLoopMarks) the Loop's playhead is in, or -1 (not
 * sounding, not Loop). */
export function auPlayheadChop(t) {
    const c = auClipOf(t), i = auInfo(t, c);
    if (!auIsLoop(i)) return -1;
    if (_pos.t === t && _pos.on) {
        const mk = auLoopMarks(i, t, c);
        for (let k = 0; k < mk.length; k++) if (_pos.frame >= mk[k][0] && _pos.frame < mk[k][1]) return k;
    }
    /* nothing sounding while the clip plays — it has run past its file: the
     * sequence's own place, as the step buttons follow it (Josh, 2026-10-30:
     * "loop pad playhead should continue to follow the SEQUENCE on the pads
     * even when it's going beyond the audio") */
    if (!S.playing || !S.trackClipPlaying[t]) return -1;
    const cs = S.trackCurrentStep[t], len = S.clipLength[t][c] | 0, ls = S.clipLoopStart[t][c] | 0;
    if (cs < 0 || len <= 0) return -1;
    const ks = Math.max(0, Math.min(AU_LOOP_SECTIONS - 1, Math.floor((cs - ls) * AU_LOOP_SECTIONS / len)));
    return auPlayRev(t) ? AU_LOOP_SECTIONS - 1 - ks : ks;
}

/* ---- the waveform ---- */

/* Columns 0..1 for a w-pixel span of the sample, frames A..B. Each column
 * comes from the best source that covers it:
 *   1. the zoomed read of exactly this window;
 *   2. the last zoomed read, wherever it overlaps (a scroll or a zoom step
 *      redraws from it at once instead of waiting a tick for the new read);
 *   3. the whole sample's 128 columns — only where a pixel spans at least
 *      half of one, so it is never stretched (stretched, one loud column
 *      filled the screen: found by Josh, "the whole screen turns white while
 *      adjusting start/end/cursor rapidly");
 *   4. else nothing (the centre line).
 * null only when there is no sample or no waveform yet. */
function fromWindow(win, f0, f1) {
    if (!win || !win.amp || f1 <= win.A || f0 >= win.B) return null;
    const span = win.B - win.A;
    const i0 = Math.max(0, Math.floor((f0 - win.A) / span * 128));
    const i1 = Math.min(128, Math.max(i0 + 1, Math.ceil((f1 - win.A) / span * 128)));
    let m = 0;
    for (let k = i0; k < i1; k++) if (win.amp[k] > m) m = win.amp[k];
    return m;
}
export function auWaveColumns(t, c, w, A, B) {
    const i = auInfo(t, c);
    const fr = i.nframes;
    if (!fr || B <= A) return null;
    const peaks = auPeaks(t, c);
    if (!peaks) return null;
    const whole = { A: 0, B: fr, amp: peaks };
    const zoom = (A <= 0 && B >= fr) ? null : auWave(t, c, A, B);
    const exact = zoom ? { A, B, amp: zoom } : (A <= 0 && B >= fr ? whole : null);
    const last = (_waveLast && _waveLast.t === t && _waveLast.c === c && _waveLast.name === i.name) ? _waveLast : null;
    const coarseOk = (B - A) / w >= fr / 128 / 2;
    const out = [];
    for (let x = 0; x < w; x++) {
        const f0 = A + (B - A) * x / w, f1 = A + (B - A) * (x + 1) / w;
        let m = exact ? fromWindow(exact, f0, f1) : null;
        if (m === null) m = fromWindow(last, f0, f1);
        if (m === null && coarseOk) m = fromWindow(whole, f0, f1);
        out.push(m === null ? 0 : m);
    }
    return out;
}
