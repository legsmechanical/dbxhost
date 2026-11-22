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
import { LED_OFF, MoveLoop } from './ui_constants.mjs';
import { Blue, White, DarkGrey, MoveLeft, MoveRight }
    from '/data/UserData/schwung/shared/constants.mjs';
import { setLED } from '/data/UserData/schwung/shared/input_filter.mjs';
import { nowMs } from './ui_clock.mjs';
import { forceRedraw, trackColor } from './ui_leds.mjs';
import { trackClipHasContent } from './ui_scene.mjs';
import { drawKitHeaderParamPages, drawKitList } from './ui_movy.mjs';
import { atRestUnderSong } from './ui_input_cc.mjs';

export const SONG_MAX_SECTIONS = 64;
export const SONG_PAGE_SECTIONS = 16;
const FOLLOW = -1;
/* How long after a local edit a digest is not believed: it may have been read
 * before the write landed, and would put the old song back for a frame. */
const SONG_ECHO_MS = 250;

/* ---- the mirror ---------------------------------------------------------- */

export function songEmptyMirror() {
    return { rev: -1, count: 0, sel: 0, loopSet: false, loopOn: false, loopA: 0, loopB: 0,
             sec: [], sceneLen: new Array(16).fill(1) };
}

function parseSection(txt) {
    const f = txt.split(':');
    if (f.length !== 4) return null;
    const cells = f[3].split('.');
    if (cells.length !== 8) return null;
    return { scene: parseInt(f[0], 10) | 0, bars: parseInt(f[1], 10) | 0, uniq: parseInt(f[2], 10) | 0,
             cell: cells.map((c) => (c === 'x' ? FOLLOW : parseInt(c, 10) | 0)) };
}

/* One poll: `get` answers a key. A failed read keeps the mirror and retries. */
export function songPoll(get) {
    if (!songLive()) return;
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

/* ---- entering and leaving ------------------------------------------------ */

export function songEnter() {
    S.songView = true;
    S.songHeld = null;
    S.songMenu = false;
    S.songConfirm = null;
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

/* A step's state. Playing, unique, outside-the-loop and "where an ended song
 * would be" join this list with their slices; the colour comes from the table. */
export function songStepState(i) {
    return i < S.song.count ? 'linked' : 'empty';
}
export const SONG_STEP_COLORS = { empty: LED_OFF, linked: Blue };

export function songStepColor(i) {
    const c = S.copySrc;
    if (c && c.kind === 'song_section' && c.idx === i)
        return Math.floor(S.clockMs / 220) % 2 ? White : LED_OFF;
    return SONG_STEP_COLORS[songStepState(i)];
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
            const lit = sec && cellRow(sec, t) === r && trackClipHasContent(t, r);
            setLED(92 - row * 8 + t, lit ? trackColor(t) : LED_OFF);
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

export function songModalUp() { return false; }
export function drawSongModal() {}

export function drawSongScreen() {
    const m = S.song;
    const first = S.songPage * SONG_PAGE_SECTIONS;
    const last = first + SONG_PAGE_SECTIONS - 1;
    drawKitHeaderParamPages('SECTIONS ' + (first + 1) + '-' + (last + 1),
                            m.count ? (m.sel + 1) + '/' + m.count : 'EMPTY', true);
    const rows = [];
    for (let i = first; i <= last && i < m.count; i++) {
        const sc = m.sec[i];
        const picked = sc.cell.some((c) => c !== FOLLOW);
        rows.push({ label: String(i + 1).padStart(2, '0') + '  ' + songSceneName(sc.scene) + (picked ? '*' : ''),
                    hdr: true, value: songSectionBars(i) + ' BAR' });
    }
    drawKitList(rows, m.sel >= first && m.sel <= last ? m.sel - first : -1, {
        emptyMsg: m.count ? 'NO SECTIONS HERE' : 'HOLD A STEP + SCENE' });
}

/* ---- input --------------------------------------------------------------- */

export function songOnStepPress() {
    if (!songLive()) return false;
    return songAtRest();
}
export function songOnStepRelease() {
    if (!songLive()) return false;
    return songAtRest();
}
export function songOnPadPress(d1) {
    if (d1 < 68 || d1 > 99 || !songLive()) return false;
    if (!songAtRest()) return false;
    S.songPadsDown.add(d1);
    return true;
}
export function songOnPadRelease(d1) {
    return S.songPadsDown.delete(d1);
}

/* Returns true when the CC is Song mode's. */
export function songOnCC(d1, d2) {
    if (!songLive()) return false;
    /* Performance Mode is Session View's. */
    if (d1 === MoveLoop && !S.loopHeld) return true;
    if (!songAtRest()) return false;
    if (d1 >= 40 && d1 <= 43) return true;
    if (d1 === MoveLeft || d1 === MoveRight) return true;
    return false;
}
