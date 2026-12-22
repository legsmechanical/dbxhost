/* ui_song_model.mjs — the song's timeline: constants, the regions as the
 * mirror holds them (S.song.sr), positions on the steps, names, text and
 * colors, and the mirror moved ahead of an edit's answer. Reads S; draws,
 * writes and lights nothing. (ui_song.mjs is the front.) */
import { S } from './ui_state.mjs';
import { DarkGrey2 as DarkGrey, White } from '/data/UserData/schwung/shared/constants.mjs';

export const SONG_BAR = 16;              /* song steps per bar */

export const SONG_MAX_BARS = 999;

export const SONG_MAX_STEPS = SONG_MAX_BARS * SONG_BAR;

export const SESSION_ROWS = 16;

export const CLIP_HID0 = 17;

export const SR_UNIQUE = 1, SR_BAKED = 2, SR_KEEP = 4;   /* SR_KEEP: made empty (song_new), kept with no track */

/* Song steps per step button: 1/4 note, 1/2 bar, 1, 2, 4, 8 bars. */
export const SONG_ZOOMS = [4, 8, 16, 32, 64, 128];

const ZOOM_NAMES = { 4: '1/4', 8: '1/2', 16: '1 BAR', 32: '2 BARS', 64: '4 BARS', 128: '8 BARS' };

/* The zoom as a unit, for "JOG: 2-BAR STEPS". */
export const ZOOM_UNITS = { 4: '1/4-NOTE', 8: '1/2-BAR', 16: '1-BAR', 32: '2-BAR', 64: '4-BAR', 128: '8-BAR' };

/* A reason of two lines is SONG FULL and which of the song's limits (Josh,
 * 2026-12-03): its memory, a track's 64 regions, 999 bars, 128 regions. */
export const JOB_REASONS = { 1: ['SONG FULL', 'NO MEMORY'], 2: ['SONG FULL', 'TRACK HAS 64 REGIONS'], 3: 'TOO MANY AT ONCE', 4: 'CLIP IS EMPTY',
                      5: 'TOO MANY NOTES', 8: 'REGION IS LINKED',
                      9: 'REGION CHANGED',
                      11: 'NO ROOM FOR A COPY',
                      /* a Merge's own (dsp/seq8_song.h SONG_JOB_PROGRAM ..) */
                      12: 'PROGRAMS DIFFER', 13: 'CONDUCTOR DIFFERS',
                      15: 'TOO MANY DRUM NOTES', 17: 'TOO MANY PARTS', 18: 'TRANSPORT RUNNING',
                      /* Undo / Redo (SONG_JOB_BUSY ..) */
                      19: 'TRY AGAIN', 20: 'NOTHING LEFT', 21: 'SONG CHANGED',
                      /* the song's limits (SONG_JOB_BARS ..) */
                      22: ['SONG FULL', '999 BARS'], 23: ['SONG FULL', '128 REGIONS'],
                      /* a take's or a Capture's, read from song_ms (recAnswer) */
                      24: 'END OF REGION', 25: 'REGION NOT PLAYING' };

export const JOB_LINKED = 8, JOB_TAKE_END = 24, JOB_COPY_IDLE = 25;

export const reasonLines = (err) => [].concat(JOB_REASONS[err] || 'REFUSED');

/* song_sr: "n|id:start:len:flags:tracks:s0.s1.….s7:color;…" -> [{ id, start,
 * len, flags, tracks, slot[8], color }] or null. slot: the linked Session
 * slot, -1 none; color: the region's step color, 0 its kind's default. */
export function parseSongRegions(txt) {
    const s = String(txt), bar = s.indexOf('|');
    if (bar < 0) return null;
    const n = parseInt(s.slice(0, bar), 10);
    const out = [];
    for (const part of s.slice(bar + 1).split(';')) {
        if (!part) continue;
        const f = part.split(':');
        if (f.length !== 6 && f.length !== 7) return null;
        const v = f.slice(0, 5).map((x) => parseInt(x, 10));
        const slot = f[5].split('.').map((x) => parseInt(x, 10));
        const color = f.length === 7 ? parseInt(f[6], 10) : 0;
        if (v.some((x) => !(x >= 0)) || slot.length !== 8 || slot.some((x) => isNaN(x)) || !(color >= 0 && color <= 127)) return null;
        out.push({ id: v[0], start: v[1], len: v[2], flags: v[3], tracks: v[4], slot, color });
    }
    return out.length === n ? out : null;
}

/* ---- the timeline -------------------------------------------------------- */

/* The mirror is not believed: the next digest reads the regions again. */
export function songReread() { S.song.rev = -1; }

/* The first song step a step button shows. */
export function songStepPos(k) { return (S.songPage * 16 + k) * S.songZoom; }

/* A step button's song steps: [a, b). */
export function stepSpan(k) { const a = songStepPos(k); return [a, a + S.songZoom]; }

export const srEnd = (w) => w.start + w.len;

/* The region over song step `pos`, or -1. */
export function songRegionAt(pos) {
    const sr = S.song.sr;
    for (let i = 0; i < sr.length; i++) {
        if (pos < sr[i].start) return -1;
        if (pos < srEnd(sr[i])) return i;
    }
    return -1;
}

/* Where a step points: the region its LED shows (stepRegion — one that
 * starts inside the step first, at 2-, 4- and 8-bar zoom too), at that
 * region's start; else the step's first song step. So the step a gesture
 * acts on is the one it lights. */
export function stepTarget(k) {
    const [a, b] = stepSpan(k);
    const r = stepRegion(a, b);
    return r && r.start ? r.w.start : a;
}

export function lastPage() {
    const span = 16 * S.songZoom;
    return Math.max(0, Math.min(Math.floor((SONG_MAX_STEPS - 1) / span), Math.ceil(Math.max(1, S.song.len) / span)));
}

/* The song is recording (Record into it: mutes, solos, lanes). */
export function songRecording() { return !!S.song.rec; }
/* ...and playing: a lane moved now is written into it. */
export function songLaneRecording() { return !!(S.song.run && S.song.rec); }

/* The Session row a side button (CC 40-43, bottom to top) stands for. */
export function sideRow(d1) { return S.sceneRow + (3 - (d1 - 40)); }

/* A region's name: S<row> when its links all come from one Session row, MIX
 * when they do not; U<n> unique (a merged region too, and one saved
 * while a Merge still baked: one kind of region now), n its place in the song. */
export function songRegionName(w, i) {
    if (isUnique(w)) return 'U' + (i + 1);
    let row = -1;
    for (let t = 0; t < 8; t++) {
        if (!((w.tracks >> t) & 1) || w.slot[t] < 0) continue;
        if (row < 0) row = w.slot[t];
        else if (row !== w.slot[t]) return 'MIX';
    }
    return row < 0 ? '' : 'S' + (row + 1);
}

/* 'BAR 17', or 'BAR 17.3' off the bar line. */
export function posText(p) {
    const beat = Math.floor((p % SONG_BAR) / 4);
    return 'BAR ' + (Math.floor(p / SONG_BAR) + 1) + (p % SONG_BAR ? '.' + (beat + 1) : '');
}

const barBeat = (p) => (Math.floor(p / SONG_BAR) + 1) + '.' + (Math.floor((p % SONG_BAR) / 4) + 1);

/* [a, b) as words: BAR 9, BARS 9-16, or 9.1-10.4 off the bar lines. */
export function spanText(a, b) {
    if (a % SONG_BAR === 0 && b % SONG_BAR === 0)
        return b - a <= SONG_BAR ? 'BAR ' + (a / SONG_BAR + 1) : 'BARS ' + (a / SONG_BAR + 1) + '-' + b / SONG_BAR;
    return barBeat(a) + '-' + barBeat(b - 1);
}

/* A length in song steps: 4 BARS, 3 BEATS, 2 STEPS. */
export function songLenText(n) {
    if (n > 0 && n % SONG_BAR === 0) { const b = n / SONG_BAR; return b + (b === 1 ? ' BAR' : ' BARS'); }
    if (n > 0 && n % 4 === 0) { const b = n / 4; return b + (b === 1 ? ' BEAT' : ' BEATS'); }
    return n + (n === 1 ? ' STEP' : ' STEPS');
}

/* ---- LEDs ---------------------------------------------------------------- */

/* A region's step color: one of the pad palette's colors that has a dim
 * twin (the palette's bright 1..26, dim at 64 + 2i), or White (dim: the dark
 * grey). 0 is the region's kind's default: a unique region white, a linked
 * one green. Brightness says start (bright) or continuation (dim). */
export const SONG_LINKED_GREEN = 11;

export const SONG_COLORS = [
    { c: 0, name: 'Default' }, { c: White, name: 'White' },
    { c: 1, name: 'Red' }, { c: 2, name: 'Deep Red' }, { c: 3, name: 'Orange' }, { c: 4, name: 'Rust' },
    { c: 5, name: 'Amber' }, { c: 6, name: 'Brown' }, { c: 7, name: 'Yellow' }, { c: 8, name: 'Gold' },
    { c: 9, name: 'Lime' }, { c: 10, name: 'Spring' }, { c: 11, name: 'Green' }, { c: 12, name: 'Olive' },
    { c: 13, name: 'Mint' }, { c: 14, name: 'Sea Green' }, { c: 15, name: 'Teal' }, { c: 16, name: 'Sky' },
    { c: 17, name: 'Blue' }, { c: 18, name: 'Deep Blue' }, { c: 19, name: 'Indigo' }, { c: 20, name: 'Navy' },
    { c: 21, name: 'Periwinkle' }, { c: 22, name: 'Violet' }, { c: 23, name: 'Purple' }, { c: 24, name: 'Plum' },
    { c: 25, name: 'Crimson' }, { c: 26, name: 'Magenta' },
];

export function songColorName(c) {
    const e = SONG_COLORS.find((x) => x.c === (c | 0));
    return e ? e.name : String(c);
}

/* The color a region shows (bright). */
export function songRegionColor(w) {
    const c = w.color | 0;
    if (c) return c;
    return isUnique(w) ? White : SONG_LINKED_GREEN;
}

/* A bright color's dim twin: the palette's darkest one (about a tenth of
 * the bright color, as the track dims), not its middle one at 63 + 2i (about
 * a third), which on a step button reads too close to the bright start. */
export function songDimColor(c) {
    if (c === White) return DarkGrey;
    if (c >= 1 && c <= 26) return 64 + 2 * c;
    return c;
}

/* The region a step shows: one starting in it first, else one continuing
 * through it. { w, start } or null. */
export function stepRegion(a, b) {
    let cont = null;
    for (const w of S.song.sr) {
        if (w.start >= b || srEnd(w) <= a) continue;
        if (w.start >= a) return { w, start: true };
        if (!cont) cont = { w, start: false };
    }
    return cont;
}

/* A song screen's title: LOOP after it while the song loop is on. */
export function songTitle(base) {
    const m = S.song;
    return m.loopSet && m.loopOn ? base + '  LOOP' : base;
}

/* Where the song is: the playhead while it plays, else where Play starts it. */
export function headerRight() {
    const m = S.song;
    const pos = m.run ? m.pos : (m.loopSet && m.loopOn ? m.loopA : 0);
    if (S.songZoom === SONG_BAR) return 'BAR ' + (Math.floor(pos / SONG_BAR) + 1) + '/' + Math.max(1, Math.ceil(m.len / SONG_BAR));
    return ZOOM_NAMES[S.songZoom] + '  ' + barBeat(pos);
}

/* A Session clip's length in song steps, as the DSP makes a region from it
 * (song_cs); until that is read, the clip's length at its resolution. */
export function clipSteps(t, slot) {
    const cs = S.song.cs;
    if (cs) return cs[t * SESSION_ROWS + slot] | 0;
    const len = S.clipLength && S.clipLength[t] ? S.clipLength[t][slot] | 0 : 0;
    const tps = S.clipTPS && S.clipTPS[t] ? S.clipTPS[t][slot] || 24 : 24;
    return len > 0 ? Math.ceil(len * tps / 24) : 0;
}

export const isUnique = (w) => !!(w && (w.flags & (SR_UNIQUE | SR_BAKED)));
/* Does any region hold clips of its own on one of these tracks? */
export function songOwnClipsOn(tracks) {
    return (S.song.sr || []).some((w) => isUnique(w) && tracks.some((t) => (w.tracks >> t) & 1));
}

export const holdAssigned = (h) => h.assigned.some((x) => x >= 0);

/* The region a hold is on: the one that started where it did when the step
 * went down (a resize keeps its start), or -1. */
export function heldRegion(h) {
    return h && h.rs >= 0 ? S.song.sr.findIndex((w) => w.start === h.rs) : -1;
}

/* The region a held step's clips go into: the one over its place, as a link
 * goes there (a new hold's once its first clip made it and the song shows
 * it; none after a resize cut the region short of the step). */
export function holdRegion(h) {
    return songRegionAt(h.pos);
}

export const regionLabel = (w, i) => songRegionName(w, i) || 'REGION';

export function combineSpan(i, j) {
    const m = S.song, lo = Math.min(i, j), hi = Math.max(i, j);
    return [m.sr[lo].start, srEnd(m.sr[hi])];
}

/* The mirror, ahead of the DSP's answer (the echo guard keeps it until the
 * digest has the edit): each mirrors the engine's own rule. */
export function mirrorLen() {
    const sr = S.song.sr;
    S.song.len = sr.length ? srEnd(sr[sr.length - 1]) : 0;
}

/* A place after `by` steps were inserted (by > 0) or removed (by < 0) at `at`. */
function posAfter(x, at, by) {
    if (x < at) return x;
    if (by < 0 && x < at - by) return at;
    return x + by;
}

export function mirrorShift(at, by) {
    const m = S.song, out = [];
    for (const w of m.sr) {
        const e = srEnd(w);
        if (by > 0 && w.start < at && e > at) {
            out.push(Object.assign({}, w, { len: at - w.start }));
            out.push(Object.assign({}, w, { id: -1, start: at + by, len: e - at, slot: w.slot.slice() }));
            continue;
        }
        const a = posAfter(w.start, at, by), b = posAfter(e, at, by);
        if (b > a) out.push(Object.assign({}, w, { start: a, len: b - a }));
    }
    m.sr = out;
    if (m.loopSet) {
        m.loopA = posAfter(m.loopA, at, by); m.loopB = posAfter(m.loopB, at, by);
        if (m.loopB <= m.loopA) { m.loopSet = m.loopOn = false; m.loopA = m.loopB = 0; }
    }
    mirrorLen();
}

export const trackHas = (w, t) => !!(w && ((w.tracks >> t) & 1));

/* ---- Copy in (Josh, 2026-12-03) --------------------------------------------
 * Note/Session while a unique region's step is held turns the pads to the
 * Session grid (Note/Session again turns them back; letting go of the step
 * ends it). A tap COPIES that clip into the region as the track's own (the
 * engine's song_link on a unique region: written out to the region's length,
 * the region stays unique); a side button copies the row. A track that
 * already has a clip in the region keeps it until the SAME pad is tapped
 * again within COPY_CONFIRM_MS, the screen saying so ("tap replaces, but
 * double tap is required to confirm and oled directs users"). */
export const COPY_CONFIRM_MS = 1500;
