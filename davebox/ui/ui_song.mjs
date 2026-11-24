/* ui_song.mjs — SONG MODE: its input, LEDs and screen.
 *
 * Entered with Shift + Note/Session; a plain Note/Session leaves to Session
 * View. S.sessionView stays true underneath, so the mixer banks and Up/Down
 * work as they do in Session; this module takes the steps, the pads, the side
 * buttons and the arrows while nothing else is on the screen.
 *
 *   OLED   the section list: number, scene, length; the position in the header
 *   pads   the selected (or held) section, one lit cell per track
 *   steps  sections 1-16 of the page
 *   sides  the scene rows
 *
 * The store is the DSP's (dsp/seq8_song.c); S.song is its mirror. An edit is
 * applied to the mirror at once, so a run of taps inside one poll sees its own
 * result, and the next digest confirms it.
 *
 * Imports from the input and render families are cycled: referenced inside
 * function bodies only. */
import { S } from './ui_state.mjs';
import { LED_OFF, MoveLoop, MoveMainButton, MoveMainKnob, MoveNoteSession } from './ui_constants.mjs';
import { Blue, DarkBlue, Purple, White, DarkGrey, MoveLeft, MoveRight, MoveBack, MoveShift, MoveDelete, MoveCopy, MoveMute }
    from '/data/UserData/schwung/shared/constants.mjs';
import { setLED, decodeDelta } from '/data/UserData/schwung/shared/input_filter.mjs';
import { nowMs } from './ui_clock.mjs';
import { showActionPopup } from './ui_persistence.mjs';
import { forceRedraw, invalidateLEDCache, trackColor, trackDimColor } from './ui_leds.mjs';
import { trackClipHasContent } from './ui_scene.mjs';
import { drawKitHeader, drawKitHeaderParamPages, drawKitList, drawKitPrompt } from './ui_movy.mjs';
import { drawSongConfirm } from './ui_dialogs.mjs';
import { atRestUnderSong, knobPick } from './ui_input_cc.mjs';
import { _switchActiveTrack } from './ui_editops.mjs';
import { handoffRecordingToTrack, disarmRecord } from './ui_record.mjs';
import { refreshPerClipBankParams, syncClipsTargeted } from './ui_dsp_bridge.mjs';

export const SONG_MAX_SECTIONS = 64;
export const SONG_PAGE_SECTIONS = 16;
const FOLLOW = -1;
const SILENT = -2;
/* How long after a local edit a digest is not believed: it may have been read
 * before the write landed, and would put the old song back for a frame. */
const SONG_ECHO_MS = 250;

/* ---- the mirror ---------------------------------------------------------- */

export function songEmptyMirror() {
    return { rev: -1, count: 0, sel: 0, loopSet: false, loopOn: false, loopA: 0, loopB: 0,
             sec: [], sceneLen: new Array(16).fill(1),
             /* where the song is playing (song_pos); never saved */
             run: false, ended: false, resuming: false, cur: 0, bar: 0, bars: 0, jump: -1,
             msCount: 0, msFull: false, rec: false, msRev: -1,
             /* a make-unique on its way (song_uniq_state) */
             uqWant: -1, uqTries: 0, uqSeq: -1,
             /* a take the song refused or cut (song_ms fields 5-6) */
             recSeq: -1 };
}

function parseSection(txt) {
    const f = txt.split(':');
    if (f.length !== 4) return null;
    const cells = f[3].split('.');
    if (cells.length !== 8) return null;
    return { scene: parseInt(f[0], 10) | 0, bars: parseInt(f[1], 10) | 0, uniq: parseInt(f[2], 10) | 0,
             cell: cells.map((c) => (c === 'x' ? FOLLOW : c === '-' ? SILENT : parseInt(c, 10) | 0)) };
}

/* One poll: `get` answers a key. A failed read keeps the mirror and retries. */
export function songPoll(get) {
    if (!songLive()) return;
    readPosition(get);
    readUnique(get);
    if (nowMs() - S.songEditMs < SONG_ECHO_MS) return;
    const d = get('song_digest');
    if (!d) return;
    const bar = String(d).indexOf('|');
    if (bar < 0) return;
    const h = String(d).slice(0, bar).split(' ').map((x) => parseInt(x, 10));
    if (h.length !== 7 || h.some((x) => !(x >= 0))) return;
    const m = S.song;
    const len = String(d).slice(bar + 1).split('.').map((x) => parseInt(x, 10) | 0);
    if (len.length === 16 && len.some((v, i) => v !== m.sceneLen[i])) { m.sceneLen = len; S.screenDirty = true; }
    if (h[0] === m.rev) return;
    const sec = [];
    for (let p = 0; p * SONG_PAGE_SECTIONS < h[1]; p++) {
        const txt = get('song_page_' + p);
        if (txt === null || txt === undefined) return;
        for (const part of String(txt).split(';')) {
            if (!part) continue;
            const one = parseSection(part);
            if (!one) return;
            sec.push(one);
        }
    }
    if (sec.length !== h[1]) return;
    m.rev = h[0]; m.count = h[1]; m.sel = h[2];
    m.loopSet = !!h[3]; m.loopOn = !!h[4]; m.loopA = h[5]; m.loopB = h[6];
    m.sec = sec;
    if (S.songPage > songLastPage()) S.songPage = songLastPage();
    S.screenDirty = true;
    if (S.songView) forceRedraw();
}

/* Recorded mutes: read in every view, because the song plays on outside Song
 * mode and changes what the knobs and the screen show. */
export function songPollMs(txt) {
    songSyncHidden();
    if (!txt) return;
    const f = String(txt).split(' ').map((x) => parseInt(x, 10));
    if (f.length < 4 || f.some((x) => isNaN(x))) return;
    const m = S.song, full = f[1] === 1;
    if (f.length >= 6) {
        if (m.recSeq >= 0 && f[4] !== m.recSeq) {
            /* the engine refused or ended the take: the button follows */
            if (S.recordArmed) disarmRecord();
            showActionPopup('RECORD STOPPED', 'SECTION ' + (UQ_REASONS_REC[f[5]] || 'NOT COPIED'));
        }
        m.recSeq = f[4];
    }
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
            if (S.trackActiveClip[t] < 17) continue;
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
    if (c < 17) { S.songHidKey = ''; return; }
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

/* The playing position. Read before the echo guard: it is the engine's own,
 * and no local edit predicts it. */
function readPosition(get) {
    const p = get('song_pos');
    if (!p) return;
    const f = String(p).split(' ').map((x) => parseInt(x, 10));
    if (f.length !== 5 || f.some((x) => isNaN(x))) return;
    const m = S.song, run = f[0] === 1, ended = f[0] >= 2, resuming = f[0] === 3;
    if (run === m.run && ended === m.ended && resuming === m.resuming && f[1] === m.cur
        && f[2] === m.bar && f[3] === m.bars && f[4] === m.jump) return;
    m.run = run; m.ended = ended; m.resuming = resuming;
    m.cur = f[1]; m.bar = f[2]; m.bars = f[3]; m.jump = f[4];
    S.screenDirty = true;
}

const UQ_PREPARING = 5;
const UQ_REASONS_REC = { 1: 'OVER 256 STEPS', 2: 'HAS TOO MANY NOTES', 3: 'HAS TOO MANY POINTS', 4: 'AUTOMATION FULL', 5: 'NOT READY', 6: 'BUSY' };
const UQ_REASONS = { 1: 'OVER 256 STEPS', 2: 'TOO MANY NOTES', 3: 'TOO MANY POINTS', 4: 'AUTOMATION FULL', 5: 'TRY AGAIN', 6: 'BUSY' };

/* A make-unique runs over a few audio blocks. A row not ready yet is retried. */
function readUnique(get) {
    const m = S.song, txt = get('song_uniq_state');
    if (!txt) return;
    const f = String(txt).split(' ').map((x) => parseInt(x, 10));
    if (f.length !== 3 || f.some((x) => isNaN(x))) return;
    if (m.uqWant < 0) { m.uqSeq = f[2]; return; }
    if (f[0] || f[2] === m.uqSeq) return;
    m.uqSeq = f[2];
    const i = m.uqWant;
    if (f[1] === UQ_PREPARING && m.uqTries++ < 40) { host_module_set_param('song_uniq' + i, '1'); return; }
    m.uqWant = -1;
    if (f[1]) showActionPopup('CAN NOT COPY', UQ_REASONS[f[1]] || 'REFUSED');
    else showActionPopup('SECTION ' + (i + 1), 'UNIQUE');
    invalidateLEDCache();
    forceRedraw();
}

/* The bar before the playing section gives way: its last, or a jump waiting. */
function songChangeComing() {
    const m = S.song;
    return m.run && (m.jump >= 0 || m.bar + 1 >= m.bars);
}

function songWrite(key, val) {
    S.songEditMs = nowMs();
    host_module_set_param(key, String(val));
}

/* The mirror's copy of the store's own rules (seq8_song.c). */
function localInsert(at, section) {
    const m = S.song;
    m.sec.splice(at, 0, { scene: section.scene, bars: section.bars, uniq: 0, cell: section.cell.slice() });
    m.count = m.sec.length;
}
function localDelete(at) {
    const m = S.song;
    m.sec.splice(at, 1);
    m.count = m.sec.length;
    if (m.sel > at) m.sel--;
    m.sel = m.count ? Math.min(m.sel, m.count - 1) : 0;
}
function localMove(from, to) {
    const m = S.song, at = to > from ? to - 1 : to;
    const [x] = m.sec.splice(from, 1);
    m.sec.splice(at, 0, x);
    m.sel = at;
    return at;
}

/* ---- entering and leaving ------------------------------------------------ */

export function songEnter() {
    S.songView = true;
    S.songHeld = null;
    S.songMenu = false;
    S.songConfirm = null;
    S.songLoopHold = null;
    S.songEditMs = -1e9;
    S.song.rev = -1;                        /* whatever the DSP holds, read it */
    songPoll((k) => host_module_get_param(k));
    S.songPage = Math.min(songLastPage(), Math.floor((S.song.sel | 0) / SONG_PAGE_SECTIONS));
    showSceneOf(shownSection());
}

export function songLeave() {
    S.songView = false;
    S.songHeld = null;
    S.songMenu = false;
    S.songConfirm = null;
    S.songLoopHold = null;
    if (S.copySrc && S.copySrc.kind === 'song_section') S.copySrc = null;
}

/* Song mode lives on top of Session View. Anything that moved the view away
 * without passing through Note/Session ends it. */
function songLive() {
    if (!S.songView) return false;
    if (!S.sessionView) { songLeave(); return false; }
    return true;
}

/* ---- what is on the surface ---------------------------------------------- */

export function songLastPage() {
    return Math.min(3, Math.floor(S.song.count / SONG_PAGE_SECTIONS));
}

function shownIndex() {
    const h = S.songHeld;
    return h ? (h.lastSet >= 0 ? h.lastSet : h.target) : S.song.sel;
}
function shownSection() {
    const i = shownIndex();
    return i < S.song.count ? S.song.sec[i] : null;
}
function cellRow(sec, t) {
    return sec.cell[t] === FOLLOW ? sec.scene : sec.cell[t];
}
function showSceneOf(sec) {
    if (!sec) return;
    if (sec.scene < S.sceneRow) S.sceneRow = sec.scene;
    else if (sec.scene > S.sceneRow + 3) S.sceneRow = Math.min(12, sec.scene);
}
function songAtRest() {
    return atRestUnderSong() && !S.bankMapUp;
}

export function songSectionBars(i) {
    const sc = S.song.sec[i];
    if (!sc) return 0;
    return sc.bars || S.song.sceneLen[sc.scene] || 1;
}
export function songSceneName(r) {
    return String.fromCharCode(65 + (r | 0));
}

/* ---- LEDs ---------------------------------------------------------------- */

/* The range the steps mark: the one being set while Loop is held, else the
 * active loop. */
function loopRange() {
    const l = S.songLoopHold, m = S.song;
    if (l && l.a >= 0) {
        const b = l.b >= 0 ? l.b : l.a;
        return [Math.min(l.a, b), Math.max(l.a, b)];
    }
    return m.loopSet && m.loopOn ? [m.loopA, m.loopB] : null;
}

/* A step's state; the colour comes from the table. */
export function songStepState(i) {
    if (i >= S.song.count) return 'empty';
    if (S.song.run && S.song.cur === i) return 'playing';
    if (S.song.ended && S.song.cur === i) return 'would';
    const r = loopRange();
    if (r && (i < r[0] || i > r[1])) return 'outside';
    return S.song.sec[i].uniq ? 'unique' : 'linked';
}
export const SONG_STEP_COLORS = { empty: LED_OFF, linked: Blue, unique: Purple, outside: DarkBlue, playing: White, would: White };

export function songStepColor(i) {
    const c = S.copySrc;
    if (c && c.kind === 'song_section' && c.idx === i)
        return Math.floor(S.clockMs / 220) % 2 ? White : LED_OFF;
    const state = songStepState(i);
    /* Where an ended song would be: white and dark. Tapped, it waits for the
     * bar blinking as a section about to change does. */
    if (state === 'would' && !S.song.resuming)
        return Math.floor(S.clockMs / 220) % 2 ? White : LED_OFF;
    if ((state === 'playing' && songChangeComing()) || state === 'would')
        return Math.floor(S.clockMs / 220) % 2 ? White : (S.song.sec[i].uniq ? Purple : Blue);
    return SONG_STEP_COLORS[state];
}

export function paintSongSteps() {
    const base = S.songPage * SONG_PAGE_SECTIONS;
    for (let k = 0; k < SONG_PAGE_SECTIONS; k++) setLED(16 + k, songStepColor(base + k));
}

export function paintSongPads() {
    const sec = shownSection();
    for (let row = 0; row < 4; row++) {
        const r = S.sceneRow + row;
        for (let t = 0; t < 8; t++) {
            /* As Session shows clips: dim = has content, bright = in this
             * section, grey = in this section but empty. */
            const has = trackClipHasContent(t, r);
            const inSection = !!sec && cellRow(sec, t) === r;
            const color = inSection ? (sec.uniq ? Purple : has ? trackColor(t) : DarkGrey)
                                    : (has ? trackDimColor(t) : LED_OFF);
            setLED(92 - row * 8 + t, color);
        }
    }
}

export function songSideColor(sceneIdx) {
    const sec = shownSection();
    if (sec && sec.scene === sceneIdx) return White;
    for (let t = 0; t < 8; t++) if (trackClipHasContent(t, sceneIdx)) return DarkGrey;
    return LED_OFF;
}

/* ---- the screen ---------------------------------------------------------- */

export function songModalUp() {
    return !!(S.songMenu || S.songConfirm);
}

/* ---- the Song menu (Shift + jog click): Clear Song, and the song lanes ---- */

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

function songMenuRows() {
    const m = S.songMenu;
    if (m.page === 'lanes') {
        const rows = m.lanes.map((l) => ({ label: songLaneLabel(l.target), hdr: true, value: String(l.count) }));
        if (m.lanes.length) rows.push({ label: 'Clear All Lanes', hdr: true });
        return rows;
    }
    return [{ label: 'Clear Song', hdr: true },
            { label: 'Song Lanes', hdr: true, value: String(m.lanes.length) }];
}

export function drawSongModal() {
    if (S.songConfirm) {
        const c = S.songConfirm;
        drawSongConfirm(c.title, c.lines, c.sel);
        return;
    }
    const m = S.songMenu;
    clear_screen();
    drawKitHeader(m.page === 'lanes' ? 'SONG LANES' : 'SONG');
    drawKitList(songMenuRows(), m.sel, { emptyMsg: 'RECORD A BUS KNOB' });
}

export function drawSongScreen() {
    const m = S.song, h = S.songHeld;
    if (S.copyHeld) {
        const src = S.copySrc && S.copySrc.kind === 'song_section' ? S.copySrc : null;
        const cut = src ? src.cut : S.shiftHeld;
        drawKitPrompt(cut ? 'MOVE SECTION' : 'COPY SECTION',
                      [src ? 'SECTION ' + (src.idx + 1) : 'TAP A SECTION',
                       src ? 'TAP WHERE IT GOES' : (cut ? '' : 'SHIFT TO MOVE')], null);
        return;
    }
    if (S.songLoopHold) {
        const l = S.songLoopHold, r = loopRange();
        drawKitPrompt('SONG LOOP',
                      l.a < 0 ? ['TAP FIRST SECTION', 'THEN THE LAST']
                              : ['SECTIONS ' + (r[0] + 1) + '-' + (r[1] + 1), 'RELEASE TO SET'], null);
        return;
    }
    if (h && h.target >= SONG_MAX_SECTIONS) {
        drawKitPrompt('SONG FULL', [SONG_MAX_SECTIONS + ' SECTIONS'], null);
        return;
    }
    if (h) {
        const filled = h.target < m.count;
        const uq = filled && !!m.sec[h.target].uniq;
        drawKitPrompt('SECTION ' + (h.target + 1),
                      filled ? [(uq ? 'UNIQUE ' : 'SCENE ') + songSceneName(m.sec[h.target].scene), 'K1 ' + sectionBarsText(h.target)]
                             : ['EMPTY', 'SIDE BUTTON = SCENE'],
                      S.shiftHeld && filled ? [['SIDE', uq ? 'RELINK' : 'UNIQUE']]
                                            : uq ? [['SHIFT+SIDE', 'RELINK']] : [['SIDE', 'SCENE'], ['PAD', 'TRACK']]);
        return;
    }
    const first = S.songPage * SONG_PAGE_SECTIONS;
    const last = first + SONG_PAGE_SECTIONS - 1;
    drawKitHeaderParamPages('SECTIONS ' + (first + 1) + '-' + (last + 1),
                            m.run ? 'S' + (m.cur + 1) + ' B' + (m.bar + 1) + '/' + m.bars
                                  : m.ended ? (m.resuming ? 'RESUME' : 'END') + ' S' + (m.cur + 1)
                                  : (m.count ? (m.sel + 1) + '/' + m.count : 'EMPTY'), true);
    const rows = [];
    for (let i = first; i <= last && i < m.count; i++) {
        const sc = m.sec[i];
        const picked = sc.cell.some((c) => c !== FOLLOW);
        const mark = m.run && m.cur === i ? '>' : ' ';
        rows.push({ label: String(i + 1).padStart(2, '0') + mark + ' ' + songSceneName(sc.scene) + (sc.uniq ? ' U' : picked ? '*' : ''),
                    hdr: true, value: songSectionBars(i) + ' BAR' });
    }
    drawKitList(rows, m.sel >= first && m.sel <= last ? m.sel - first : -1, {
        emptyMsg: m.count ? 'NO SECTIONS HERE' : 'HOLD A STEP + SCENE' });
}

/* ---- input --------------------------------------------------------------- */

const plural = (n) => n + (n === 1 ? ' BAR' : ' BARS');
function sectionBarsText(i) {
    const sc = S.song.sec[i];
    return (sc.bars ? '' : 'AUTO ') + plural(songSectionBars(i));
}

const BARS_MAX = 999;
/* AUTO is below 1 bar. Leaving it starts from the length it was giving. */
function nextBars(set, auto, delta) {
    if (!set) return delta < 0 && auto <= 1 ? 0 : Math.max(1, Math.min(BARS_MAX, auto + delta));
    const v = set + delta;
    return v < 1 ? 0 : Math.min(BARS_MAX, v);
}

/* K1 while a step is held: that section's length. */
function barsKnob(d2) {
    const delta = knobPick(0, decodeDelta(d2), 4);
    if (!delta) return;
    const m = S.song, h = S.songHeld;
    const i = h.lastSet >= 0 ? h.lastSet : h.target;
    h.used = true;
    if (i >= m.count) { showActionPopup('EMPTY SECTION', 'PICK A SCENE FIRST'); return; }
    const sc = m.sec[i];
    const v = nextBars(sc.bars, m.sceneLen[sc.scene] || 1, delta);
    if (v !== sc.bars) { sc.bars = v; songWrite('song_b' + i, v); }
    forceRedraw();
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
                const b = l.b >= 0 ? l.b : l.a, lo = Math.min(l.a, b), hi = Math.max(l.a, b);
                songWrite('song_loop', lo + ' ' + hi);
                if (!m.loopOn) songWrite('song_loop_on', '1');
                m.loopSet = m.loopOn = true; m.loopA = lo; m.loopB = hi;
                showActionPopup('SONG LOOP', 'SECTIONS ' + (lo + 1) + '-' + (hi + 1));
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

function refuseUnique() { showActionPopup('RELINK FIRST', 'SHIFT + SIDE'); }
function refuseFull() { showActionPopup('SONG FULL', SONG_MAX_SECTIONS + ' SECTIONS'); }
function refuseHole() { showActionPopup('NO GAPS', 'NEXT IS SECTION ' + (S.song.count + 1)); }

function assignScene(row) {
    const h = S.songHeld, m = S.song, i = h.target;
    h.used = true;
    if (i >= SONG_MAX_SECTIONS) { refuseFull(); return; }
    if (i > m.count) { refuseHole(); return; }
    if (i < m.count && m.sec[i].uniq) { refuseUnique(); return; }
    songWrite('song_s' + i, row);
    if (i === m.count) localInsert(i, { scene: row, bars: 0, cell: new Array(8).fill(FOLLOW) });
    else { m.sec[i].scene = row; m.sec[i].cell = new Array(8).fill(FOLLOW); }
    h.target = i + 1;
    h.lastSet = i;
}

function assignCell(t, row) {
    const h = S.songHeld, m = S.song;
    /* the section the last side tap set, while the hold is filling */
    const i = h.lastSet >= 0 ? h.lastSet : h.target;
    h.used = true;
    if (i >= m.count) { showActionPopup('EMPTY SECTION', 'PICK A SCENE FIRST'); return; }
    if (m.sec[i].uniq) { refuseUnique(); return; }
    /* The clip already in the section: a tap takes the track out of it. */
    const next = cellRow(m.sec[i], t) === row ? SILENT
               : row === m.sec[i].scene ? FOLLOW : row;
    songWrite('song_c' + i + '_' + t, next === SILENT ? '-' : next === FOLLOW ? 'x' : next);
    m.sec[i].cell[t] = next;
}

/* Held step + Shift + a side button, in either order. */
function uniqueChord() {
    const h = S.songHeld, m = S.song, i = h.lastSet >= 0 ? h.lastSet : h.idx;
    h.used = true;
    if (i >= m.count) { showActionPopup('EMPTY SECTION', 'PICK A SCENE FIRST'); return; }
    if (m.sec[i].uniq) {
        S.songConfirm = { kind: 'relink', idx: i, sel: 1, title: 'RELINK SECTION ' + (i + 1),
                          lines: ['Back to its scene.', 'Its own clips are lost.'] };
        S.screenDirty = true;
        return;
    }
    if (m.uqWant >= 0) return;
    m.uqWant = i;
    m.uqTries = 0;
    songWrite('song_uniq' + i, '1');
}

/* A pad with no step held opens that clip of the section in Track View. While
 * playing, only the section that is playing. */
function openSectionClip(t, row) {
    const m = S.song, i = m.sel, sec = m.sec[i];
    if (!sec || cellRow(sec, t) !== row) return;
    if (S.playing && !(m.run && m.cur === i)) {
        showActionPopup('SECTION ' + (i + 1), 'IS NOT PLAYING');
        return;
    }
    const clip = sec.uniq ? 16 + sec.uniq : row;
    if (!S.playing) host_module_set_param('song_focus', i + ' ' + t);
    S.trackActiveClip[t] = clip;
    handoffRecordingToTrack(t);
    _switchActiveTrack(t);
    refreshPerClipBankParams(t);
    S.songHidKey = t + ':' + clip + ':' + m.rev;
    songLoadHidden(t, clip);
    /* The page the track last followed may be past this clip's end: a step tap
     * would land outside it. Open it at its start, as a Session launch does. */
    S.trackCurrentPage[t] = S.trackPadMode[t] === 1 ? 0 : Math.floor((S.clipLoopStart[t][clip] | 0) / 16);
    songLeave();
    S.sessionView = false;
    invalidateLEDCache();
    forceRedraw();
}

function insertBeside(dir) {
    const h = S.songHeld, m = S.song, i = h.idx;
    h.used = true;
    if (i >= m.count) { showActionPopup('EMPTY SECTION', 'NOTHING TO COPY'); return; }
    if (m.count >= SONG_MAX_SECTIONS) { refuseFull(); return; }
    const at = dir < 0 ? i : i + 1;
    songWrite('song_ins' + at, i);
    localInsert(at, m.sec[i]);
    m.sel = at;
    h.idx = dir < 0 ? i + 1 : i;      /* the section under the finger */
    h.target = at;                    /* still held, a side button sets the new one */
    h.lastSet = -1;
    showActionPopup('SECTION ' + (at + 1), 'INSERTED');
}

function page(dir) {
    const p = Math.max(0, Math.min(songLastPage(), S.songPage + dir));
    if (p !== S.songPage) S.songPage = p;
    const first = p * SONG_PAGE_SECTIONS + 1;
    showActionPopup('SECTIONS ' + first + '-' + (first + SONG_PAGE_SECTIONS - 1));
}

function askDelete(i) {
    S.songConfirm = { kind: 'delete', idx: i, sel: 1, title: 'DELETE SECTION',
                      lines: ['Section ' + (i + 1) + ' is unique.', 'Its own clips are lost.'] };
}

function doDelete(i) {
    songWrite('song_del' + i, '');
    localDelete(i);
    if (S.songPage > songLastPage()) S.songPage = songLastPage();
    showActionPopup('SECTION ' + (i + 1), 'DELETED');
}

function doClear() {
    songWrite('song_clear', '');
    const rev = S.song.rev;
    S.song = songEmptyMirror();
    S.song.rev = rev;
    S.songPage = 0;
    showActionPopup('SONG', 'CLEARED');
}

function copyTap(i) {
    const m = S.song;
    const src = S.copySrc && S.copySrc.kind === 'song_section' ? S.copySrc : null;
    if (!src) {
        if (i >= m.count) return;
        S.copySrc = { kind: 'song_section', idx: i, cut: !!S.shiftHeld };
        showActionPopup(S.shiftHeld ? 'CUT' : 'COPIED');
        return;
    }
    if (i > m.count) { showActionPopup('NO GAPS', 'NEXT IS SECTION ' + (m.count + 1)); return; }
    if (src.cut) {
        songWrite('song_mv' + src.idx, i);
        const at = localMove(src.idx, i);
        S.copySrc = { kind: 'song_section', idx: at, cut: false };
        showActionPopup('MOVED');
        return;
    }
    if (m.count >= SONG_MAX_SECTIONS) { refuseFull(); return; }
    songWrite('song_ins' + i, src.idx);
    localInsert(i, m.sec[src.idx]);
    m.sel = i;
    if (i <= src.idx) src.idx++;
    showActionPopup('PASTED');
}

export function songOnStepPress(stepIdx) {
    if (!songLive()) return false;
    if (songModalUp()) return true;
    if (!songAtRest()) return false;
    const i = S.songPage * SONG_PAGE_SECTIONS + stepIdx;
    if (S.songLoopHold) {
        const l = S.songLoopHold;
        if (!l.swallow && i < S.song.count) { if (l.a < 0) l.a = i; else l.b = i; }
    } else if (S.deleteHeld) {
        if (i < S.song.count) {
            if (S.song.sec[i].uniq) askDelete(i);
            else doDelete(i);
        }
    } else if (S.copyHeld) {
        copyTap(i);
    } else if (!S.songHeld) {
        /* With Shift it can only be the unique chord: nothing on release. */
        S.songHeld = { btn: stepIdx, idx: i, target: i, lastSet: -1, used: false, shift: !!S.shiftHeld };
    }
    invalidateLEDCache();
    forceRedraw();
    return true;
}

export function songOnStepRelease(stepIdx) {
    if (!songLive()) return false;
    const h = S.songHeld;
    if (h && h.btn === stepIdx) {
        S.songHeld = null;
        if (!h.used && !h.shift && !S.shiftHeld && h.idx < S.song.count) {
            /* Decided on release, so a hold can still assign while it plays. */
            const m = S.song, live = S.playing && (m.run || m.ended);
            m.sel = h.idx;
            if (live && m.ended && h.idx === m.cur) {
                songWrite('song_resume', h.idx);      /* the blinking step */
                m.resuming = true;
                m.jump = -1;
            } else {
                songWrite(live ? 'song_jump' : 'song_sel', h.idx);
                if (live) { m.jump = h.idx; m.resuming = false; }
            }
            showSceneOf(S.song.sec[h.idx]);
        }
        forceRedraw();
        return true;
    }
    return songAtRest() || songModalUp();
}

/* Play in Song mode: from the selected section; Shift + Play restarts from it
 * while playing. A plain press while playing is the ordinary Stop. Returns true
 * when it was the song's. An empty song leaves Play to the transport. */
export function songOnPlay() {
    if (!songLive() || !S.song.count || S.recordCountingIn) return false;
    if (S.playing && !S.shiftHeld) return false;
    host_module_set_param('song_play', String(S.song.sel | 0));
    return true;
}

/* Record in Song mode: mute and solo presses go into the song while it plays.
 * Stopping turns it off. */
export function songOnRec() {
    if (!songLive() || songModalUp() || !songAtRest() || S.shiftHeld) return false;
    const m = S.song;
    m.rec = !m.rec;
    host_module_set_param('song_rec', m.rec ? '1' : '0');
    showActionPopup('RECORD MUTES', m.rec ? 'ON' : 'OFF');
    forceRedraw();
    return true;
}

/* Delete + Mute: the song's recorded mutes, after a confirm. With none it is
 * the ordinary clear of every mute and solo. */
export function songOnDeleteMute() {
    if (!songLive()) return false;
    if (songModalUp()) return true;
    if (!S.song.msCount) return false;
    S.songConfirm = { kind: 'ms', sel: 1, title: 'CLEAR MUTES',
                      lines: ['Remove recorded mutes', 'and solos from the song.'] };
    S.screenDirty = true;
    return true;
}

/* Pads. A press with a step held sets that track's clip in the section. */
export function songOnPadPress(d1) {
    if (d1 < 68 || d1 > 99 || !songLive()) return false;
    if (songModalUp()) return true;
    if (!songAtRest()) return false;
    S.songPadsDown.add(d1);
    if (S.songHeld) {
        const off = d1 - 68;
        assignCell(off % 8, S.sceneRow + 3 - Math.floor(off / 8));
        forceRedraw();
    } else if (!S.shiftHeld) {
        const off = d1 - 68;
        openSectionClip(off % 8, S.sceneRow + 3 - Math.floor(off / 8));
    }
    return true;
}
export function songOnPadRelease(d1) {
    return S.songPadsDown.delete(d1);
}

/* Returns true when the CC is Song mode's. */
export function songOnCC(d1, d2) {
    if (!songLive()) return false;
    if (S.songConfirm) return confirmCC(d1, d2);
    if (S.songMenu) return menuCC(d1, d2);
    /* Performance Mode is Session View's; Loop here is the song's loop. */
    if (d1 === MoveLoop && !S.loopHeld) { loopCC(d2); return true; }
    if (!songAtRest()) return false;
    if (d1 >= 40 && d1 <= 43) {
        if (d2 === 127 && S.songHeld) {
            if (S.shiftHeld) uniqueChord();
            else assignScene(S.sceneRow + (3 - (d1 - 40)));
            forceRedraw();
        }
        return true;
    }
    if (d1 >= 71 && d1 <= 78 && S.songHeld) {
        if (d1 === 71) barsKnob(d2);
        return true;
    }
    if (d1 === MoveLeft || d1 === MoveRight) {
        if (d2 === 127) {
            if (S.songHeld) insertBeside(d1 === MoveRight ? 1 : -1);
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
            if (m.page === 'lanes') { m.page = 'main'; m.sel = 1; }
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
            if (m.sel === 1) { m.page = 'lanes'; m.sel = 0; m.lanes = readSongLanes(); S.screenDirty = true; return true; }
            S.songMenu = false;
            S.songConfirm = { kind: 'clear', sel: 1, title: 'CLEAR SONG',
                              lines: ['Remove every section.', 'Scenes and clips stay.'] };
        } else if (m.sel < m.lanes.length) {
            const l = m.lanes[m.sel];
            S.songConfirm = { kind: 'lane', target: l.target, sel: 1, title: 'CLEAR LANE',
                              lines: [songLaneLabel(l.target), 'Its recording is lost.'] };
        } else if (m.lanes.length) {
            S.songConfirm = { kind: 'lanes', sel: 1, title: 'CLEAR SONG LANES',
                              lines: ['Remove every song lane.', 'Sections stay.'] };
        }
        S.screenDirty = true;
    }
    return true;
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
            else if (c.kind === 'delete') doDelete(c.idx);
            else if (c.kind === 'lane' || c.kind === 'lanes') {
                host_module_set_param(c.kind === 'lane' ? 'song_pa_del' : 'song_pa_clear', c.kind === 'lane' ? c.target : '1');
                if (S.songMenu) {
                    S.songMenu.lanes = c.kind === 'lane' ? S.songMenu.lanes.filter((l) => l.target !== c.target) : [];
                    S.songMenu.sel = 0;
                }
                showActionPopup(c.kind === 'lane' ? 'LANE' : 'SONG LANES', 'CLEARED');
            }
            else if (c.kind === 'relink') {
                songWrite('song_link' + c.idx, '1');
                S.song.sec[c.idx].uniq = 0;
                showActionPopup('SECTION ' + (c.idx + 1), 'RELINKED');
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
