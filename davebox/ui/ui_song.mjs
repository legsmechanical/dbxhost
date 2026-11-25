/* ui_song.mjs — SONG MODE v2: its input, LEDs and screens.
 *
 * A song is one timeline per track, made of REGIONS (dsp/seq8_song.h): clips
 * the song owns, copied in from Session and never linked back. Song mode is a
 * world beside the clips with the same two views:
 *
 *   Shift + Note/Session   between the clip world and the song world (each
 *                          remembers its view)
 *   Note/Session           Song Track View <-> Song Overview (tap; hold peeks)
 *
 *   Song Track View  steps = the active track's bars, pads play the instrument
 *   Song Overview    steps = bars across every track, pads = the Session clips
 *                    to place, the screen = the whole arrangement
 *
 * On the steps (both views): a step is songZoom bars, 16 to a page (< >,
 * Shift + < > zooms). Hold a step (and tap another for a range) + a side button
 * places a scene (Overview) or this track's clip of that row (Track View); + a
 * pad places that clip (Overview). Shift + tap a step opens the region under it
 * in Track View. Copy, a step (range), then a step copies those bars there
 * (Shift: insert). Delete + a step clears it (Track View: the region under it;
 * Overview: those bars on every track); Shift + Delete removes the bars.
 * Holding a region's step in Track View puts its settings on K1-K3 and the jog
 * moves it. Loop + steps sets the song loop; Loop alone toggles it.
 *
 * The store is the DSP's; S.song is its mirror. Positions on the wire are
 * master steps (16 to a bar); everything here works in bars.
 *
 * Imports from the input and render families are cycled: referenced inside
 * function bodies only. */
import { S } from './ui_state.mjs';
import { LED_OFF, MoveLoop, MoveMainButton, MoveMainKnob, MoveNoteSession, PAD_MODE_AUDIO } from './ui_constants.mjs';
import { Blue, DarkBlue, White, DarkGrey, MoveLeft, MoveRight, MoveBack, MoveShift, MoveDelete, MoveCopy, MoveMute }
    from '/data/UserData/schwung/shared/constants.mjs';
import { setLED, decodeDelta } from '/data/UserData/schwung/shared/input_filter.mjs';
import { nowMs } from './ui_clock.mjs';
import { showActionPopup } from './ui_persistence.mjs';
import { forceRedraw, invalidateLEDCache, trackColor, trackDimColor } from './ui_leds.mjs';
import { trackClipHasContent } from './ui_scene.mjs';
import { drawKitHeader, drawKitHeaderParamPages, drawKitList, drawKitPrompt, drawKitHintRow, MV_FOOTER_Y }
    from './ui_movy.mjs';
import { drawSongConfirm } from './ui_dialogs.mjs';
import { fontPrint4x5, fontWidth4x5 } from './ui_fonts_pp.mjs';
import { atRestUnderSong, knobPick } from './ui_input_cc.mjs';
import { _switchActiveTrack } from './ui_editops.mjs';
import { handoffRecordingToTrack } from './ui_record.mjs';
import { refreshPerClipBankParams, syncClipsTargeted } from './ui_dsp_bridge.mjs';

export const SONG_BAR = 16;              /* master steps per bar */
export const SONG_MAX_BARS = 999;
export const SONG_ROWS = 64;             /* regions per track */
const CLIP_HID0 = 17;
const ZOOMS = [1, 2, 4, 8];
/* How long after a local edit a digest is not believed: it may have been read
 * before the write landed, and would put the old song back for a frame. */
const SONG_ECHO_MS = 250;
const JOB_REASONS = { 1: 'SONG FULL', 2: 'NO ROOM - TRY AGAIN', 3: 'TOO MANY AT ONCE', 4: 'CLIP IS EMPTY',
                      5: 'TOO MANY NOTES', 7: 'CLIPS DIFFER' };

/* ---- the mirror ---------------------------------------------------------- */

export function songEmptyMirror() {
    return { rev: -1, len: 0, loopSet: false, loopOn: false, loopA: 0, loopB: 0,
             jobs: 0, jerr: 0, jseq: -1, run: false, pos: 0, off: 0,
             msCount: 0, msFull: false, rec: false, msRev: -1, recSeq: -1,
             rg: [[], [], [], [], [], [], [], []], sceneLen: new Array(16).fill(1) };
}

/* "n|start:len:off:loop:row;…" -> [{ start, len, off, loop, row }] or null */
function parseRegions(txt) {
    const s = String(txt), bar = s.indexOf('|');
    if (bar < 0) return null;
    const n = parseInt(s.slice(0, bar), 10);
    const out = [];
    for (const part of s.slice(bar + 1).split(';')) {
        if (!part) continue;
        const f = part.split(':').map((x) => parseInt(x, 10));
        if (f.length !== 5 || f.some((x) => !(x >= 0))) return null;
        out.push({ start: f[0], len: f[1], off: f[2], loop: f[3] === 1, row: f[4] });
    }
    return out.length === n ? out : null;
}

/* One poll: `get` answers a key. A failed read keeps the mirror and retries. */
export function songPoll(get) {
    if (!songLive()) return;
    readPosition(get);
    const d = get('song_digest');
    if (!d) return;
    const bar = String(d).indexOf('|');
    if (bar < 0) return;
    const h = String(d).slice(0, bar).split(' ').map((x) => parseInt(x, 10));
    if (h.length !== 9 || h.some((x) => !(x >= 0))) return;
    const m = S.song;
    readJobs(h[6], h[7], h[8]);
    const len = String(d).slice(bar + 1).split('.').map((x) => parseInt(x, 10) | 0);
    if (len.length === 16 && len.some((v, i) => v !== m.sceneLen[i])) { m.sceneLen = len; S.screenDirty = true; }
    if (nowMs() - S.songEditMs < SONG_ECHO_MS) return;
    if (h[0] === m.rev) return;
    const rg = [];
    for (let t = 0; t < 8; t++) {
        const txt = get('song_rg_' + t);
        if (txt === null || txt === undefined || txt === '') return;
        const one = parseRegions(txt);
        if (!one) return;
        rg.push(one);
    }
    m.rev = h[0]; m.len = h[1];
    m.loopSet = !!h[2]; m.loopOn = !!h[3]; m.loopA = h[4]; m.loopB = h[5];
    m.rg = rg;
    for (let t = 0; t < 8; t++) if (S.songSel[t] >= rg[t].length) S.songSel[t] = rg[t].length - 1;
    S.screenDirty = true;
    invalidateLEDCache();
    forceRedraw();
}

/* A region copy runs over a few audio blocks; a refusal says why. */
function readJobs(jobs, err, seq) {
    const m = S.song;
    m.jobs = jobs;
    if (m.jseq < 0) { m.jseq = seq; return; }
    if (seq === m.jseq) return;
    m.jseq = seq;
    if (S.songFlattening) {
        /* Flatten (Song: one job a track) answers once its last job is done,
         * with the worst of them */
        if (jobs) return;
        S.songFlattening = false;
        if (err) showActionPopup('CAN NOT FLATTEN', JOB_REASONS[err] || 'REFUSED');
        else showActionPopup('FLATTEN', 'DONE');
    } else if (err) showActionPopup('CAN NOT PLACE', JOB_REASONS[err] || 'REFUSED');
    S.songEditMs = -1e9;             /* the engine has moved on: believe the next digest */
}

/* Recorded mutes: read in every view, because the song plays on outside Song
 * mode and changes what the knobs and the screen show. */
export function songPollMs(txt) {
    songSyncHidden();
    if (!txt) return;
    const f = String(txt).split(' ').map((x) => parseInt(x, 10));
    if (f.length < 4 || f.some((x) => isNaN(x))) return;
    const m = S.song, full = f[1] === 1;
    if (full && !m.msFull) showActionPopup('MUTE RECORDING', 'FULL');
    if (f[0] !== m.msCount || full !== m.msFull || (f[2] === 1) !== m.rec) S.screenDirty = true;
    m.msCount = f[0]; m.msFull = full; m.rec = f[2] === 1;
    if (f[3] === m.msRev) return;
    const first = m.msRev < 0;
    m.msRev = f[3];
    if (first) return;
    const mu = host_module_get_param('mute_state'), so = host_module_get_param('solo_state');
    for (let t = 0; t < 8; t++) {
        if (mu) S.trackMuted[t] = mu[t] === '1';
        if (so) S.trackSoloed[t] = so[t] === '1';
    }
    invalidateLEDCache();
    forceRedraw();
}

/* The Session sync never reads a hidden row, so the UI holds what it shows of
 * one only from here: the clip the active track is on, when that clip or the
 * song changes. And a row released while stopped moves its track off it in the
 * engine, which the transport poll reports only while playing. */
function songSyncHidden() {
    if (!S.playing) {
        for (let t = 0; t < 8; t++) {
            if (S.trackActiveClip[t] < CLIP_HID0) continue;
            const v = host_module_get_param('t' + t + '_active_clip');
            if (v === null || v === undefined || v === '') continue;
            const c = parseInt(v, 10) | 0;
            if (c !== S.trackActiveClip[t]) {
                S.trackActiveClip[t] = c;
                S.lastDspActiveClip[t] = c;
                refreshPerClipBankParams(t);
                forceRedraw();
            }
        }
    }
    const t = S.activeTrack, c = S.trackActiveClip[t];
    if (c < CLIP_HID0) { S.songHidKey = ''; return; }
    const key = t + ':' + c + ':' + S.song.rev;
    if (key === S.songHidKey) return;
    S.songHidKey = key;
    songLoadHidden(t, c);
}

function songLoadHidden(t, c) {
    if (S.trackPadMode[t] === 1) {       /* its lanes are read through the active clip */
        S.pendingDrumResync = 2;
        S.pendingDrumResyncTrack = t;
        return;
    }
    syncClipsTargeted('m ' + t + ' ' + c);
    const ls = host_module_get_param('t' + t + '_c' + c + '_loop_start');
    if (ls !== null && ls !== undefined && ls !== '') S.clipLoopStart[t][c] = parseInt(ls, 10) | 0;
    S.screenDirty = true;
}

/* Outside the song world the position is still read: the song plays on there,
 * and hold Note/Session + Play (back to the song) needs to know it is. */
export function songPollPos(get) {
    if (!S.songView) readPosition(get);
}

/* The playing position: "run pos off". Read before the echo guard: it is the
 * engine's own, and no local edit predicts it. */
function readPosition(get) {
    const p = get('song_pos');
    if (!p) return;
    const f = String(p).split(' ').map((x) => parseInt(x, 10));
    if (f.length !== 3 || f.some((x) => isNaN(x))) return;
    const m = S.song, run = f[0] === 1;
    if (run === m.run && f[1] === m.pos && f[2] === m.off) return;
    const stepMoved = Math.floor(f[1] / (SONG_BAR * S.songZoom)) !== Math.floor(m.pos / (SONG_BAR * S.songZoom));
    m.run = run; m.pos = f[1]; m.off = f[2];
    S.screenDirty = true;
    if (stepMoved) invalidateLEDCache();
    /* Follow: the step page keeps the playhead on it */
    if (run && S.songFollow !== false && !S.songHeld && !S.songLoopHold && !S.copyHeld) {
        const p = Math.floor(barOf(m.pos) / (16 * S.songZoom));
        if (p !== S.songPage) { S.songPage = p; invalidateLEDCache(); }
    }
}

function songWrite(key, val) {
    S.songEditMs = nowMs();
    host_module_set_param(key, String(val));
}

/* ---- the timeline -------------------------------------------------------- */

const barOf = (step) => Math.floor(step / SONG_BAR);
/* The first bar a step button shows. */
export function songStepBar(k) { return (S.songPage * 16 + k) * S.songZoom; }
/* A step button's bars, in master steps: [a, b). */
function stepSpan(k) { const b = songStepBar(k); return [b * SONG_BAR, (b + S.songZoom) * SONG_BAR]; }
/* The steps a held step (and the second one tapped) cover. */
function heldSpan(held) {
    const h = held || S.songHeld;
    const k0 = h.k2 >= 0 ? Math.min(h.btn, h.k2) : h.btn, k1 = h.k2 >= 0 ? Math.max(h.btn, h.k2) : h.btn;
    return [stepSpan(k0)[0], stepSpan(k1)[1]];
}
function rgEnd(r) { return r.start + r.len; }
/* The region of track t over step position `pos`, or -1. */
export function songRegionAt(t, pos) {
    const rg = S.song.rg[t];
    for (let i = 0; i < rg.length; i++) {
        if (pos < rg[i].start) return -1;
        if (pos < rgEnd(rg[i])) return i;
    }
    return -1;
}
/* The region under step button k on track t: the one at its first bar, else
 * the first that starts inside it. */
function regionUnderStep(t, k) {
    const [a, b] = stepSpan(k);
    const at = songRegionAt(t, a);
    if (at >= 0) return at;
    const rg = S.song.rg[t];
    for (let i = 0; i < rg.length; i++) if (rg[i].start >= a && rg[i].start < b) return i;
    return -1;
}
/* The content length of a region's clip, in bars, when known. */
function contentBars(t, r) {
    const c = CLIP_HID0 + r.row;
    const len = S.clipLength && S.clipLength[t] ? S.clipLength[t][c] : 0;
    return len ? Math.max(1, Math.round(len / 16)) : 0;
}
function lastPage() {
    const bars = Math.max(barOf(S.song.len) + 1, 16 * S.songZoom);
    return Math.max(0, Math.min(Math.floor(SONG_MAX_BARS / (16 * S.songZoom)), Math.ceil(bars / (16 * S.songZoom)) - 1 + 1));
}
const plural = (n) => n + (n === 1 ? ' BAR' : ' BARS');
const barsText = (a, b) => (b - a <= SONG_BAR ? 'BAR ' + (barOf(a) + 1) : 'BARS ' + (barOf(a) + 1) + '-' + barOf(b));

/* ---- entering and leaving ------------------------------------------------ */

/* Into the song world, on the view it was last left on. The caller has the
 * clip world's view in S.sessionView and switches the view after. */
export function songEnter() {
    S.clipWorldSession = S.sessionView;
    S.songView = true;
    S.songTrack = !!S.songLastTrack;
    S.sessionView = !S.songTrack;
    songResetHolds();
    S.songEditMs = -1e9;
    S.song.rev = -1;                        /* whatever the DSP holds, read it */
    songPoll((k) => host_module_get_param(k));
}

/* Out of the song world. The caller puts the clip world's view back. */
export function songLeave() {
    if (S.songView) S.songLastTrack = S.songTrack;
    S.songView = false;
    songResetHolds();
    if (S.copySrc && S.copySrc.kind === 'song_bars') S.copySrc = null;
}

function songResetHolds() {
    S.songHeld = null;
    S.songMenu = false;
    S.songConfirm = null;
    S.songLoopHold = null;
}

/* Note/Session with something open in the song world: it all closes. */
export function songCloseOpen() {
    songResetHolds();
    if (S.copySrc && S.copySrc.kind === 'song_bars') S.copySrc = null;
}

/* Note/Session inside the song world: the other song view. */
export function songFlipView() {
    S.songTrack = !S.songTrack;
    S.sessionView = !S.songTrack;
    S.songHeld = null;
}

/* The song world's views sit on the clip views: anything that moved the view
 * away without passing through Note/Session ends it. */
function songLive() {
    if (!S.songView) return false;
    if (S.sessionView === S.songTrack) { songLeave(); return false; }
    return true;
}
function songAtRest() {
    return atRestUnderSong() && !S.bankMapUp;
}

/* ---- LEDs ---------------------------------------------------------------- */

function loopSpan() {
    const l = S.songLoopHold, m = S.song;
    if (l && l.a >= 0) {
        const b = l.b >= 0 ? l.b : l.a;
        return [stepSpan(Math.min(l.a, b))[0], stepSpan(Math.max(l.a, b))[1]];
    }
    return m.loopSet && m.loopOn ? [m.loopA, m.loopB] : null;
}

const blink = () => Math.floor(S.clockMs / 220) % 2 === 1;

export function songStepColor(k) {
    const m = S.song, [a, b] = stepSpan(k);
    const c = S.copySrc;
    if (c && c.kind === 'song_bars' && a < c.b && b > c.a) return blink() ? White : LED_OFF;
    const h = S.songHeld;
    if (h && !h.del) {
        const [ha, hb] = heldSpan();
        if (a >= ha && b <= hb) return blink() ? White : LED_OFF;
    }
    if (m.run && m.pos >= a && m.pos < b) return White;
    const l = S.songLoopHold;
    if (l && l.a >= 0) {
        const r = loopSpan();
        if (a >= r[0] && b <= r[1]) return White;
    }
    if (S.songTrack) {
        const t = S.activeTrack, rg = m.rg[t];
        let start = false, cont = null;
        for (const r of rg) {
            if (r.start >= b || rgEnd(r) <= a) continue;
            if (r.start >= a) start = true;
            else cont = r;
        }
        if (start) return trackColor(t);
        if (cont) {
            /* a looping region pulses where it continues */
            if (cont.loop && Math.floor(S.clockMs / 440) % 2) return LED_OFF;
            return trackDimColor(t);
        }
        return LED_OFF;
    }
    let start = false, cont = false;
    for (let t = 0; t < 8; t++)
        for (const r of m.rg[t]) {
            if (r.start >= b || rgEnd(r) <= a) continue;
            if (r.start >= a) start = true; else cont = true;
        }
    return start ? Blue : cont ? DarkBlue : LED_OFF;
}

/* Are the steps the song's right now? Not while something is open over the
 * song (its handler owns them) or the shortcut chord is down (its hints). */
export function songStepsOwned() {
    return S.songView && !(S.shiftHeld && S.volTouchHeld) && songAtRest();
}

export function paintSongSteps() {
    for (let k = 0; k < 16; k++) setLED(16 + k, songStepColor(k));
}

/* Song Overview's pads: the Session clips, the sources a held step places. */
export function paintSongPads() {
    for (let row = 0; row < 4; row++) {
        const r = S.sceneRow + row;
        for (let t = 0; t < 8; t++) {
            const has = trackClipHasContent(t, r);
            setLED(92 - row * 8 + t, has ? (t === S.activeTrack ? trackColor(t) : trackDimColor(t)) : LED_OFF);
        }
    }
}

export function songSideColor(sceneIdx) {
    if (S.songTrack) {
        const t = S.activeTrack;
        return trackClipHasContent(t, sceneIdx) ? trackDimColor(t) : LED_OFF;
    }
    for (let t = 0; t < 8; t++) if (trackClipHasContent(t, sceneIdx)) return DarkGrey;
    return LED_OFF;
}

/* ---- the screens ---------------------------------------------------------- */

export function songModalUp() {
    return !!(S.songMenu || S.songConfirm);
}

/* "n|target,count;…" (song_pa) -> [{ target, count }] */
function readSongLanes() {
    const txt = host_module_get_param('song_pa');
    const out = [];
    if (!txt) return out;
    const bar = String(txt).indexOf('|');
    for (const part of String(txt).slice(bar + 1).split(';')) {
        const comma = part.lastIndexOf(',');
        if (comma > 0) out.push({ target: part.slice(0, comma), count: parseInt(part.slice(comma + 1), 10) | 0 });
    }
    return out;
}

/* "0:master_fx:fx1:cutoff" -> "MST FX1 CUTOFF" */
export function songLaneLabel(target) {
    const f = String(target).split(':').slice(1);
    let bus = 'BUS';
    if (f[0] === 'master_fx') { bus = 'MST'; f.shift(); }
    else if (f[0] === 'send_fx') { bus = 'SN' + String(f[1] || '').toUpperCase(); f.splice(0, 2); }
    else if (f[0] === 'move_fx') { bus = 'MV' + (f[1] || ''); f.splice(0, 2); }
    return (bus + ' ' + f.join(' ')).toUpperCase();
}

const MENU_MAIN = ['lanes', 'follow', 'flat_track', 'flat_song', 'clear'];
function songMenuRows() {
    const m = S.songMenu;
    if (m.page === 'lanes') {
        const rows = m.lanes.map((l) => ({ label: songLaneLabel(l.target), hdr: true, value: String(l.count) }));
        if (m.lanes.length) rows.push({ label: 'Clear All Lanes', hdr: true });
        return rows;
    }
    return [{ label: 'Song Lanes', hdr: true, value: String(m.lanes.length), chevron: true },
            { label: 'Follow', hdr: true, value: S.songFollow === false ? 'Off' : 'On' },
            { label: 'Flatten Track', hdr: true },
            { label: 'Flatten Song', hdr: true },
            { label: 'Clear Song', hdr: true }];
}

export function drawSongModal() {
    if (S.songConfirm) {
        const c = S.songConfirm;
        drawSongConfirm(c.title, c.lines, c.sel);
        return;
    }
    const m = S.songMenu;
    clear_screen();
    drawKitHeader(m.page === 'lanes' ? 'SONG LANES' : 'SONG MENU');
    drawKitList(songMenuRows(), m.sel, { emptyMsg: 'RECORD A BUS KNOB' });
}

/* Playing: where it is. Stopped: where Play starts it (the step last tapped). */
function headerRight() {
    const m = S.song, total = Math.max(1, Math.ceil(m.len / SONG_BAR));
    if (m.run) return 'BAR ' + (barOf(m.pos) + 1) + '/' + total;
    if (!m.len) return 'EMPTY';
    const from = (S.songCursor | 0) * SONG_BAR < m.len ? (S.songCursor | 0) : 0;
    return 'FROM ' + (from + 1) + '/' + total;
}

function px(x, y, v) { set_pixel(x, y, v); }
function box(x, y, w, h) { fill_rect(x, y, w, 1, 1); fill_rect(x, y + h - 1, w, 1, 1); fill_rect(x, y, 1, h, 1); fill_rect(x + w - 1, y, 1, h, 1); }

/* Song Overview: every track, the whole song. */
function drawOverview() {
    const m = S.song;
    drawKitHeaderParamPages('SONG', headerRight(), true);
    const bars = Math.max(barOf(m.len) + (m.len % SONG_BAR ? 1 : 0), songStepBar(16), 16);
    const X0 = 8, X1 = 127, top = 10, rowH = 6;
    const bx = (bar) => X0 + Math.round(bar * (X1 - X0) / bars);
    for (let t = 0; t < 8; t++) {
        const y = top + t * rowH, off = (m.off >> t) & 1;
        if (t === S.activeTrack) { fill_rect(0, y - 1, 6, rowH, 1); print4(1, y, String(t + 1), 0); }
        else print4(1, y, String(t + 1), 1);
        for (const r of m.rg[t]) {
            const x = bx(r.start / SONG_BAR) + 1, w = Math.max(2, bx(rgEnd(r) / SONG_BAR) - bx(r.start / SONG_BAR) - 1);
            if (off) box(x, y, w, rowH - 1); else fill_rect(x, y, w, rowH - 1, 1);
        }
    }
    /* the bars on the step buttons: a dotted frame */
    const fx = bx(songStepBar(0)), fw = Math.max(2, bx(songStepBar(16)) - fx + 1);
    for (let x = fx; x < fx + fw && x < 128; x += 2) { px(x, top - 2, 1); px(x, top + 8 * rowH - 1, 1); }
    for (let y = top - 2; y < top + 8 * rowH; y += 2) { px(fx, y, 1); if (fx + fw - 1 < 128) px(fx + fw - 1, y, 1); }
    if (m.run) {
        const ph = bx(m.pos / SONG_BAR);
        for (let y = top - 1; y < top + 8 * rowH - 1; y++) px(ph, y, 1);
    }
}

/* Song Track View: one track's lane. */
function drawTrackLane() {
    const m = S.song, t = S.activeTrack, rg = m.rg[t];
    drawKitHeaderParamPages('SONG  TRACK ' + (t + 1), headerRight(), true);
    const bars = Math.max(barOf(m.len) + (m.len % SONG_BAR ? 1 : 0), songStepBar(16), 16);
    const X0 = 2, X1 = 125, yS = 10;
    const bx = (bar) => X0 + Math.round(bar * (X1 - X0) / bars);
    fill_rect(X0, yS + 2, X1 - X0, 1, 1);
    for (const r of rg) fill_rect(bx(r.start / SONG_BAR) + 1, yS, Math.max(2, bx(rgEnd(r) / SONG_BAR) - bx(r.start / SONG_BAR) - 1), 5, 1);
    { const fx = bx(songStepBar(0)), fw = bx(songStepBar(16)) - fx;
      fill_rect(fx, yS + 6, fw + 1, 1, 1); fill_rect(fx, yS + 5, 1, 2, 1); fill_rect(Math.min(127, fx + fw), yS + 5, 1, 2, 1); }
    /* the step page: one cell per step button */
    const yL = 21, cw = 8, first = songStepBar(0) * SONG_BAR, span = 16 * S.songZoom * SONG_BAR;
    const sx = (pos) => Math.round((pos - first) * cw * 16 / span);
    for (let k = 0; k < 16; k++) { px(k * cw, yL + 12, 1); px(k * cw, yL + 13, 1); }
    if (m.run && m.pos >= first && m.pos < first + span) {
        const k = Math.floor((m.pos - first) / (S.songZoom * SONG_BAR));
        fill_rect(k * cw + 1, yL + 13, cw - 1, 1, 1);
    }
    const sel = S.songSel[t];
    rg.forEach((r, i) => {
        const a = Math.max(r.start, first), e = Math.min(rgEnd(r), first + span);
        if (e <= a) return;
        const x = sx(a) + 1, w = Math.max(2, sx(e) - sx(a) - 1), on = i === sel;
        if (on) fill_rect(x, yL, w, 11, 1); else box(x, yL, w, 11);
        const lbl = 'R' + (i + 1);
        const labelled = w > textW4(lbl) + 3, clear = labelled ? x + 2 + textW4(lbl) + 2 : x;
        if (labelled) print4(x + 2, yL + 3, lbl, on ? 0 : 1);
        /* where a looping region's content repeats — never through its label */
        const cb = contentBars(t, r) * SONG_BAR;
        if (r.loop && cb > 0) for (let p = r.start + cb; p < rgEnd(r); p += cb) {
            if (p <= a || p >= e || sx(p) <= clear) continue;
            for (let y = yL + 2; y < yL + 10; y += 2) px(sx(p), y, on ? 0 : 1);
        }
    });
    if (sel >= 0 && sel < rg.length) {
        const r = rg[sel], cb = contentBars(t, r);
        print4(2, 39, 'R' + (sel + 1) + '  ' + barsText(r.start, rgEnd(r)));
        print4(2, 48, (r.loop ? 'LOOP' + (cb ? ' ' + cb + '-BAR CLIP' : '') : 'PLAYS ONCE') + '  FROM ' + offText(r.off));
    } else {
        print4(2, 39, rg.length ? 'TAP A REGION' : 'NO REGIONS');
        print4(2, 48, 'HOLD A STEP + SIDE');
    }
    drawKitHintRow(MV_FOOTER_Y, [['SHIFT+STEP', 'OPEN']]);
}

function offText(off) { return (barOf(off) + 1) + '.' + (Math.floor((off % SONG_BAR) / 4) + 1); }

/* The 4x5 face the kit's headers use. */
function print4(x, y, s, c) { fontPrint4x5(x, y, String(s).toUpperCase(), c === undefined ? 1 : c); }
function textW4(s) { return fontWidth4x5(String(s).toUpperCase()); }

export function drawSongScreen() {
    const m = S.song, h = S.songHeld;
    if (S.copyHeld) {
        const src = S.copySrc && S.copySrc.kind === 'song_bars' ? S.copySrc : null;
        drawKitPrompt(src ? 'COPY ' + barsText(src.a, src.b) : 'COPY BARS',
                      [src ? (src.t < 0 ? 'ALL TRACKS' : 'TRACK ' + (src.t + 1)) : 'TAP A STEP OR TWO',
                       src ? 'TAP WHERE THEY GO' : ''], src ? [['SHIFT', 'INSERT']] : null);
        return;
    }
    if (S.songLoopHold) {
        const l = S.songLoopHold, r = loopSpan();
        drawKitPrompt('SONG LOOP', l.a < 0 ? ['TAP FIRST STEP', 'THEN THE LAST']
                                           : [barsText(r[0], r[1]), 'RELEASE TO SET'], null);
        return;
    }
    if (h && h.del) {
        const [a, b] = heldSpan();
        const ri = S.songTrack && h.k2 < 0 && !S.shiftHeld ? regionUnderStep(S.activeTrack, h.btn) : -1;
        drawKitPrompt(ri >= 0 ? 'DELETE R' + (ri + 1) : S.shiftHeld ? 'REMOVE ' + barsText(a, b) : 'CLEAR ' + barsText(a, b),
                      [S.songTrack ? 'TRACK ' + (S.activeTrack + 1) : 'ALL TRACKS', 'RELEASE TO DO IT'], null);
        return;
    }
    if (h) {
        const [a, b] = heldSpan();
        const t = S.activeTrack, i = heldRegion();
        if (i >= 0) { drawRegionPanel(t, i); return; }
        drawKitPrompt(barsText(a, b), ['PLACE ' + (S.songTrack ? 'A CLIP' : 'A CLIP OR SCENE')],
                      S.songTrack ? [['SIDE', 'CLIP']] : [['SIDE', 'SCENE'], ['PAD', 'CLIP']]);
        return;
    }
    if (S.songTrack) { drawTrackLane(); return; }
    if (!m.len) { drawKitPrompt('SONG', ['EMPTY', 'HOLD A STEP + SCENE'], null); return; }
    drawOverview();
}

function drawRegionPanel(t, i) {
    const r = S.song.rg[t][i], cb = contentBars(t, r);
    drawKitHeaderParamPages('R' + (i + 1) + '  ' + barsText(r.start, rgEnd(r)), 'T' + (t + 1), true);
    drawKitList([
        { label: 'Loop', hdr: true, value: r.loop ? 'On' : 'Off' },
        { label: 'Length', hdr: true, value: plural(Math.ceil(r.len / SONG_BAR)) },
        { label: 'Starts at', hdr: true, value: 'BAR ' + offText(r.off) },
        { label: 'Content', hdr: true, value: cb ? plural(cb) : '-' },
    ], -1, {});
    drawKitHintRow(MV_FOOTER_Y, [['K1', 'LOOP'], ['K2', 'LEN'], ['K3', 'START']]);
}

/* ---- input ---------------------------------------------------------------- */

function page(dir) {
    const p = Math.max(0, Math.min(lastPage(), S.songPage + dir));
    S.songPage = p;
    const a = songStepBar(0) + 1;
    showActionPopup('BARS ' + a + '-' + (a + 16 * S.songZoom - 1));
}

function zoom(dir) {
    const i = Math.max(0, Math.min(ZOOMS.length - 1, ZOOMS.indexOf(S.songZoom) + dir));
    const keepBar = songStepBar(0);
    S.songZoom = ZOOMS[i];
    S.songPage = Math.floor(keepBar / (16 * S.songZoom));
    showActionPopup('ZOOM', plural(S.songZoom) + ' A STEP');
}

/* Place: a held step (range) + a side button or a pad. */
function placeFrom(row, t) {
    const [a, b] = heldSpan(), h = S.songHeld;
    const len = h.k2 >= 0 ? b - a : 0;
    h.used = true;
    let any = false;
    for (let u = 0; u < 8; u++) if ((t < 0 || u === t) && trackClipHasContent(u, row)) any = true;
    if (!any) { showActionPopup('NOTHING TO PLACE', t < 0 ? 'THAT ROW IS EMPTY' : 'THAT CLIP IS EMPTY'); return; }
    if (t < 0) songWrite('song_scene', row + ' ' + a + ' ' + len);
    else songWrite('song_put', t + ' ' + row + ' ' + a + ' ' + len + ' 1');
    showActionPopup(t < 0 ? 'SCENE ' + String.fromCharCode(65 + row) : 'CLIP ' + String.fromCharCode(65 + row),
                    'AT BAR ' + (barOf(a) + 1));
}

/* Shift + tap a step: the region under it opens in Track View. While playing,
 * only the region that is playing (Track View follows the playing clip). */
function openRegion(k) {
    const t = S.activeTrack, i = regionUnderStep(t, k), m = S.song;
    if (i < 0) { showActionPopup('NO REGION', 'ON TRACK ' + (t + 1)); return; }
    if (S.playing && !(m.run && songRegionAt(t, m.pos) === i && !((m.off >> t) & 1))) {
        showActionPopup('R' + (i + 1), 'IS NOT PLAYING');
        return;
    }
    const clip = CLIP_HID0 + m.rg[t][i].row;
    if (!S.playing) host_module_set_param('song_focus', t + ' ' + i);
    S.songSel[t] = i;
    S.trackActiveClip[t] = clip;
    handoffRecordingToTrack(t);
    _switchActiveTrack(t);
    refreshPerClipBankParams(t);
    S.songHidKey = t + ':' + clip + ':' + m.rev;
    songLoadHidden(t, clip);
    S.trackCurrentPage[t] = S.trackPadMode[t] === 1 ? 0 : Math.floor((S.clipLoopStart[t][clip] | 0) / 16);
    /* the clip world's Track View; Shift + Note/Session comes back */
    songLeave();
    S.songLastTrack = true;
    S.sessionView = false;
    S.clipWorldSession = false;
    invalidateLEDCache();
    forceRedraw();
}

/* Copy: tap a step (hold it and tap another for a range), then tap where the
 * bars go; Shift on that tap inserts instead of overwriting. */
function copyTap(k) {
    const src = S.copySrc && S.copySrc.kind === 'song_bars' ? S.copySrc : null;
    const [a, b] = stepSpan(k);
    if (!src) {
        S.copySrc = { kind: 'song_bars', t: S.songTrack ? S.activeTrack : -1, a, b, anchor: k, anchorDown: true };
        return;
    }
    if (src.anchorDown && k !== src.anchor) {
        src.a = Math.min(src.a, a); src.b = Math.max(src.b, b);
        return;
    }
    songWrite('song_copy', src.t + ' ' + src.a + ' ' + src.b + ' ' + a + ' ' + (S.shiftHeld ? 1 : 0));
    showActionPopup(S.shiftHeld ? 'INSERTED' : 'PASTED', 'AT BAR ' + (barOf(a) + 1));
}

function doDelete(h) {
    const [a, b] = heldSpan(h), t = S.songTrack ? S.activeTrack : -1;
    if (S.shiftHeld) {
        songWrite('song_rm', t + ' ' + a + ' ' + (b - a));
        showActionPopup('REMOVED', barsText(a, b));
        return;
    }
    if (t >= 0 && h.k2 < 0) {
        const i = regionUnderStep(t, h.btn);
        if (i < 0) return;
        songWrite('song_rgdel', t + ' ' + i);
        S.song.rg[t].splice(i, 1);
        showActionPopup('REGION', 'DELETED');
        return;
    }
    songWrite('song_clr', t + ' ' + a + ' ' + b);
    showActionPopup('CLEARED', barsText(a, b));
}

export function songOnStepPress(k) {
    if (!songLive()) return false;
    if (songModalUp()) return true;
    if (!songAtRest()) return false;
    if (S.shiftHeld && S.volTouchHeld && !S.songHeld) return false;   /* the step shortcuts */
    if (S.songLoopHold) {
        const l = S.songLoopHold;
        if (!l.swallow) { if (l.a < 0) l.a = k; else l.b = k; }
    } else if (S.copyHeld) {
        copyTap(k);
    } else if (S.songHeld) {
        if (k !== S.songHeld.btn) S.songHeld.k2 = k;
    } else if (S.shiftHeld && !S.volTouchHeld && !S.deleteHeld) {
        openRegion(k);
        return true;
    } else {
        S.songHeld = { btn: k, k2: -1, used: false, del: !!S.deleteHeld };
    }
    invalidateLEDCache();
    forceRedraw();
    return true;
}

export function songOnStepRelease(k) {
    if (!songLive()) return false;
    const src = S.copySrc && S.copySrc.kind === 'song_bars' ? S.copySrc : null;
    if (src && src.anchor === k) src.anchorDown = false;
    const h = S.songHeld;
    if (h && h.btn === k) {
        S.songHeld = null;
        if (h.del) doDelete(h);
        else if (!h.used) {
            /* a tap: Play starts here; in Track View it selects the region */
            S.songCursor = songStepBar(k);
            if (S.songTrack) S.songSel[S.activeTrack] = regionUnderStep(S.activeTrack, k);
        }
        invalidateLEDCache();
        forceRedraw();
        return true;
    }
    if (S.shiftHeld && S.volTouchHeld) return false;                 /* a shortcut's release */
    return songAtRest() || songModalUp();
}

/* Play in Song mode: from the step last tapped. Shift + Play restarts from it
 * while playing; a plain press while playing is the ordinary Stop. Returns true
 * when it was the song's. An empty song leaves Play to the transport. */
export function songOnPlay() {
    if (!songLive() || !S.song.len || S.recordCountingIn) return false;
    if (S.playing && !S.shiftHeld) return false;
    /* a start past the end (the song got shorter) starts at the top */
    if ((S.songCursor | 0) * SONG_BAR >= S.song.len) S.songCursor = 0;
    host_module_set_param('song_play', String((S.songCursor | 0) * SONG_BAR));
    return true;
}

/* Hold Note/Session + Play: every track back on the song (from either world).
 * Returns true when it took the press. */
export function songBackChord() {
    if (!S.nsHeld || !S.song.run || !S.song.off) return false;
    host_module_set_param('song_back', '1');
    showActionPopup('BACK TO SONG');
    return true;
}

/* Record in Song mode: mute and solo presses go into the song while it plays. */
export function songOnRec() {
    if (!songLive() || songModalUp() || !songAtRest() || S.shiftHeld) return false;
    const m = S.song;
    m.rec = !m.rec;
    host_module_set_param('song_rec', m.rec ? '1' : '0');
    showActionPopup('RECORD MUTES', m.rec ? 'ON' : 'OFF');
    forceRedraw();
    return true;
}

/* Delete + Mute: the song's recorded mutes, after a confirm. */
export function songOnDeleteMute() {
    if (!songLive()) return false;
    if (songModalUp()) return true;
    if (!S.song.msCount) return false;
    S.songConfirm = { kind: 'ms', sel: 1, title: 'CLEAR MUTES',
                      lines: ['Remove recorded mutes', 'and solos from the song.'] };
    S.screenDirty = true;
    return true;
}

/* Pads. Song Track View: the instrument's (not ours). Song Overview: with a
 * step held a pad places that clip; without, it picks the track. */
export function songOnPadPress(d1) {
    if (d1 < 68 || d1 > 99 || !songLive() || S.songTrack) return false;
    if (songModalUp()) return true;
    if (!songAtRest()) return false;
    S.songPadsDown.add(d1);
    const off = d1 - 68, t = off % 8, row = S.sceneRow + 3 - Math.floor(off / 8);
    if (S.songHeld && !S.songHeld.del) placeFrom(row, t);
    else if (!S.songHeld) { _switchActiveTrack(t); invalidateLEDCache(); }
    forceRedraw();
    return true;
}
export function songOnPadRelease(d1) {
    return S.songPadsDown.delete(d1);
}

/* The region a held step is editing: pinned by its row at the press, so a move
 * that carries it off the held step (or past a neighbour) keeps editing it. */
function heldRegion() {
    const h = S.songHeld, t = S.activeTrack;
    if (!h || h.del || h.k2 >= 0 || !S.songTrack) return -1;
    if (h.row === undefined) {
        const i = regionUnderStep(t, h.btn);
        h.row = i >= 0 ? S.song.rg[t][i].row : -1;
    }
    if (h.row < 0) return -1;
    return S.song.rg[t].findIndex((r) => r.row === h.row);
}

/* K1-K3 and the jog while a region's step is held (Song Track View). While the
 * panel is up they are the region's, whatever they do: none falls through to
 * the track's bank underneath. */
function regionKnob(d1, d2) {
    const h = S.songHeld, t = S.activeTrack;
    const i = heldRegion();
    if (i < 0) return false;
    const r = S.song.rg[t][i], d = decodeDelta(d2);
    if (!d) return true;
    h.used = true;
    if (d1 === 71) {
        const delta = knobPick(0, d, 4);
        if (!delta) return true;
        r.loop = delta > 0;
        songWrite('song_rgloop', t + ' ' + i + ' ' + (r.loop ? 1 : 0));
    } else if (d1 === 72) {
        const delta = knobPick(1, d, 4);
        if (!delta) return true;
        const bars = Math.max(1, Math.min(SONG_MAX_BARS, Math.ceil(r.len / SONG_BAR) + delta));
        r.len = bars * SONG_BAR;
        songWrite('song_rglen', t + ' ' + i + ' ' + r.len);
    } else if (d1 === 73) {
        const delta = knobPick(2, d, 4);
        if (!delta) return true;
        const unit = S.shiftHeld ? 1 : SONG_BAR;
        r.off = Math.max(0, r.off + delta * unit);
        songWrite('song_rgoff', t + ' ' + i + ' ' + r.off);
    } else if (d1 === MoveMainKnob) {
        const to = Math.max(0, r.start + (d > 0 ? 1 : -1) * S.songZoom * SONG_BAR);
        songWrite('song_rgmv', t + ' ' + i + ' ' + to);
        /* the store re-sorts: keep the mirror in step (the echo guard holds
         * the digest back while you turn) */
        r.start = to;
        S.song.rg[t].sort((x, y) => x.start - y.start);
    }
    S.screenDirty = true;
    return true;
}

/* Returns true when the CC is Song mode's. */
export function songOnCC(d1, d2) {
    if (!songLive()) return false;
    if (S.songConfirm) return confirmCC(d1, d2);
    if (S.songMenu) return menuCC(d1, d2);
    if (!songAtRest()) return false;
    if (d1 === MoveLoop && !S.loopHeld) { loopCC(d2); return true; }
    if ((d1 >= 71 && d1 <= 78) || d1 === MoveMainKnob) {
        if (regionKnob(d1, d2)) return true;
        if (heldRegion() >= 0) return true;      /* K4-K8 on the panel: nothing */
    }
    if (d1 >= 40 && d1 <= 43) {
        if (d2 === 127 && S.songHeld && !S.songHeld.del) {
            const row = S.sceneRow + (3 - (d1 - 40));
            placeFrom(row, S.songTrack ? S.activeTrack : -1);
            forceRedraw();
            return true;
        }
        /* a side button alone is nothing here: launching is the clip world's */
        return true;
    }
    if (d1 === MoveLeft || d1 === MoveRight) {
        if (d2 === 127) {
            if (S.shiftHeld) zoom(d1 === MoveRight ? -1 : 1);
            else page(d1 === MoveRight ? 1 : -1);
            invalidateLEDCache();
            forceRedraw();
        }
        return true;
    }
    if (d1 === MoveMainButton && d2 === 127 && S.shiftHeld) {
        S.songMenu = { page: 'main', sel: 0, lanes: readSongLanes() };
        S.screenDirty = true;
        return true;
    }
    return false;
}

/* Hold Loop + first and last step = the range, set on release. A tap toggles,
 * Delete + Loop clears. */
function loopCC(d2) {
    const m = S.song;
    if (d2 === 127) {
        if (!songAtRest() || S.songLoopHold) return;
        if (S.deleteHeld) {
            S.songLoopHold = { a: -1, b: -1, swallow: true };
            if (m.loopSet) {
                songWrite('song_loop_clear', '');
                m.loopSet = m.loopOn = false; m.loopA = m.loopB = 0;
                showActionPopup('SONG LOOP', 'CLEARED');
            }
        } else {
            S.songLoopHold = { a: -1, b: -1, swallow: false };
        }
    } else {
        const l = S.songLoopHold;
        S.songLoopHold = null;
        if (l && !l.swallow) {
            if (l.a >= 0) {
                const b = l.b >= 0 ? l.b : l.a;
                const lo = stepSpan(Math.min(l.a, b))[0], hi = stepSpan(Math.max(l.a, b))[1];
                songWrite('song_loop', lo + ' ' + hi);
                if (!m.loopOn) songWrite('song_loop_on', '1');
                m.loopSet = m.loopOn = true; m.loopA = lo; m.loopB = hi;
                showActionPopup('SONG LOOP', barsText(lo, hi));
            } else if (m.loopSet) {
                m.loopOn = !m.loopOn;
                songWrite('song_loop_on', m.loopOn ? '1' : '0');
                showActionPopup('SONG LOOP', m.loopOn ? 'ON' : 'OFF');
            } else {
                showActionPopup('NO LOOP', 'HOLD LOOP + STEPS');
            }
        }
    }
    invalidateLEDCache();
    forceRedraw();
}

/* Modifiers keep their held state under a dialog (a swallowed release would
 * leave Delete stuck down), and Note/Session is the escape. */
function passesDialog(d1) {
    return d1 === MoveShift || d1 === MoveDelete || d1 === MoveCopy || d1 === MoveMute || d1 === MoveNoteSession;
}

function menuCC(d1, d2) {
    if (passesDialog(d1)) return false;
    const m = S.songMenu;
    if (d1 === MoveBack) {
        if (d2 === 0) {
            if (m.page === 'lanes') { m.page = 'main'; m.sel = 0; }
            else S.songMenu = false;
            S.screenDirty = true;
        }
        return true;
    }
    if (d1 === MoveMainKnob) {
        const d = decodeDelta(d2), n = songMenuRows().length;
        if (d && n) { m.sel = Math.max(0, Math.min(n - 1, m.sel + (d > 0 ? 1 : -1))); S.screenDirty = true; }
        return true;
    }
    if (d1 === MoveMainButton && d2 === 127) {
        if (m.page === 'main') {
            const row = MENU_MAIN[m.sel];
            if (row === 'lanes') { m.page = 'lanes'; m.sel = 0; m.lanes = readSongLanes(); S.screenDirty = true; return true; }
            if (row === 'follow') { S.songFollow = S.songFollow === false; S.screenDirty = true; return true; }
            if (row === 'flat_track' || row === 'flat_song') {
                const c = flattenConfirm(row === 'flat_song');
                if (!c) { showActionPopup('FLATTEN', 'NO REGIONS'); S.screenDirty = true; return true; }
                S.songMenu = false;
                S.songConfirm = c;
                S.screenDirty = true;
                return true;
            }
            S.songMenu = false;
            S.songConfirm = { kind: 'clear', sel: 1, title: 'CLEAR SONG',
                                  lines: ['Remove every region.', 'Scenes and clips stay.'] };
        } else if (m.sel < m.lanes.length) {
            const l = m.lanes[m.sel];
            S.songConfirm = { kind: 'lane', target: l.target, sel: 1, title: 'CLEAR LANE',
                              lines: [songLaneLabel(l.target), 'Its recording is lost.'] };
        } else if (m.lanes.length) {
            S.songConfirm = { kind: 'lanes', sel: 1, title: 'CLEAR SONG LANES',
                              lines: ['Remove every song lane.', 'Regions stay.'] };
        }
        S.screenDirty = true;
    }
    return true;
}

/* Flatten asks first, and cannot be undone: how many regions become one, over
 * how many bars. null = nothing to flatten (no regions; Audio tracks stay). */
function flattenConfirm(song) {
    const m = S.song;
    const span = (rg) => rg.length ? Math.ceil((rg[rg.length - 1].start + rg[rg.length - 1].len - rg[0].start) / SONG_BAR) : 0;
    if (!song) {
        const t = S.activeTrack, rg = m.rg[t] || [];
        if (!rg.length || S.trackPadMode[t] === PAD_MODE_AUDIO) return null;   /* Audio tracks stay as they are */
        return { kind: 'flatten', track: t, sel: 1, title: 'FLATTEN TRACK ' + (t + 1) + '?',
                 lines: [rg.length + (rg.length === 1 ? ' region becomes one' : ' regions become one'),
                         'of ' + span(rg) + ' bars. No Undo.'] };
    }
    if (!m.rg.some((rg) => rg.length)) return null;
    return { kind: 'flatten', track: -1, sel: 1, title: 'FLATTEN SONG?',
             lines: ['Each track: one region', 'of ' + Math.max(1, Math.ceil(m.len / SONG_BAR)) + ' bars. No Undo.'] };
}

function doClear() {
    songWrite('song_clear', '');
    const rev = S.song.rev;
    S.song = songEmptyMirror();
    S.song.rev = rev;
    S.songPage = 0;
    S.songSel.fill(-1);
    showActionPopup('SONG', 'CLEARED');
}

function confirmCC(d1, d2) {
    if (passesDialog(d1)) return false;
    const c = S.songConfirm;
    if (d1 === MoveMainKnob) {
        if (decodeDelta(d2) !== 0) { c.sel = c.sel === 0 ? 1 : 0; S.screenDirty = true; }
        return true;
    }
    if (d1 === MoveBack) { if (d2 === 0) { S.songConfirm = null; S.screenDirty = true; } return true; }
    if (d1 === MoveMainButton && d2 === 127) {
        S.songConfirm = null;
        if (c.sel === 0) {
            if (c.kind === 'clear') doClear();
            else if (c.kind === 'flatten') {
                S.songFlattening = true;
                songWrite('song_flatten', String(c.track));
            }
            else if (c.kind === 'lane' || c.kind === 'lanes') {
                host_module_set_param(c.kind === 'lane' ? 'song_pa_del' : 'song_pa_clear', c.kind === 'lane' ? c.target : '1');
                if (S.songMenu) {
                    S.songMenu.lanes = c.kind === 'lane' ? S.songMenu.lanes.filter((l) => l.target !== c.target) : [];
                    S.songMenu.sel = 0;
                }
                showActionPopup(c.kind === 'lane' ? 'LANE' : 'SONG LANES', 'CLEARED');
            }
            else if (c.kind === 'ms') {
                host_module_set_param('song_ms_clear', '1');
                S.song.msCount = 0;
                S.song.msFull = false;
                showActionPopup('MUTE RECORDING', 'CLEARED');
            }
        }
        invalidateLEDCache();
        forceRedraw();
    }
    return true;
}
