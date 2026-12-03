/* ui_song_frame.mjs — SONG MODE'S FRAME (Josh, 2026-12-02: "hanging rails").
 *
 * While you are in song mode — the song screen, or a region's clip editor in
 * Track View — every frame wears a frame of its own: a 1-pixel rail down each
 * edge of the screen, hanging from the header band, which then runs edge to
 * edge, so header and rails read as one frame. A 1-pixel gap keeps each rail
 * off the content.
 *
 * The rails need the screen's two outer columns on each side, and dAVEBOx
 * screens draw to all 128. So the frame is drawn 4 columns narrower: every
 * draw call of the frame is RECORDED rather than drawn; at the end, 4 columns
 * that are exact copies of the column to their left (blank space, the inside
 * of a band or a rule) are dropped, and the calls are replayed with their x
 * moved to fit columns 2..125. A column is only dropped when every call of
 * the frame either covers it AND its left neighbour the same way (a fill or a
 * horizontal line across both) or neither — so no letter, icon or box loses
 * a column. They are chosen spread across the screen, preferring wide blank
 * runs, so the layout shrinks evenly instead of shifting one side.
 *
 * ⚠ A frame with fewer than 4 such columns (none was found on any song-mode
 * screen) drops what it has and clips the rest off its right edge.
 *
 * The display has no read-back, which is why this works on the calls, not
 * the pixels. Draw calls are global functions (the host's), so the recorder
 * swaps them for the frame, as the Screen view's muted pass does. */
import { S } from './ui_state.mjs';

const PRIMS = ['clear_screen', 'fill_rect', 'draw_rect', 'set_pixel', 'print', 'draw_line',
               'stipple_rect', 'fill_circle', 'draw_circle', 'draw_arc', 'draw_image'];
const CLEAR = 0, FILL = 1, RECT = 2, PIXEL = 3, PRINT = 4, LINE = 5, STIPPLE = 6, IMAGE = 10;
const SLOTS = 7;                            /* per recorded call: op, then up to 6 arguments */
export const SONG_FRAME_DROP = 4;           /* columns dropped: 2 a side */
const W = 128, H = 64, WORDS = 5;           /* 129 columns of bits per row */

/* In song mode: the song screen, or the region editor (not Session View from it). */
export function songFrameOn() {
    return !!(S.songView || (S.songClipEd && !S.sessionView));
}

/* The recording is flat — no array per call — because a frame is hundreds of
 * calls and this runs on every drawn frame in song mode. */
let rec = null, saved = null, last = null, frames = 0;
/* the last song-mode frame, as [name, args] pairs, and its plan (for the test) */
export function songFrameLast() {
    if (!last) return null;
    const calls = [];
    for (let k = 0; k < last.rec.length; k += SLOTS) calls.push(PRIMS[last.rec[k]], last.rec.slice(k + 1, k + SLOTS));
    return { calls, plan: last.plan, seq: last.seq };
}

/* How many calls the frame being recorded holds so far (-1: not recording) —
 * a test tags the recorded calls with the kit call drawing them by it. */
export function songFrameDepth() { return rec ? rec.length / SLOTS : -1; }

/* Start recording the frame. Returns true when it did (song mode). */
export function songFrameBegin() {
    if (rec || !songFrameOn()) return false;
    const g = globalThis;
    saved = new Array(PRIMS.length);
    const r = rec = [];
    for (let i = 0; i < PRIMS.length; i++) {
        const f = g[PRIMS[i]];
        if (typeof f !== 'function') continue;
        saved[i] = f;
        g[PRIMS[i]] = (a, b, c, d, e, h) => { r.push(i, a, b, c, d, e, h); };
    }
    return true;
}

/* Put the draw calls back, then draw the recorded frame narrowed, and the rails. */
export function songFrameEnd() {
    if (!rec) return;
    const r = rec, prim = saved;
    rec = null; saved = null;
    for (let i = 0; i < PRIMS.length; i++) if (prim[i]) globalThis[PRIMS[i]] = prim[i];
    const plan = planFlat(r, (s) => (typeof text_width === 'function' ? text_width(s) : String(s).length * 6));
    last = { rec: r, plan, seq: ++frames };
    try { replay(r, prim, plan); }
    finally { drawRails(prim, plan); }
}

/* ---- which columns go --------------------------------------------------- */

/* The test's entry: [name, args] pairs in, the plan out. */
export function songFramePlan(calls, textWidth) {
    const r = [];
    for (let k = 0; k < calls.length; k += 2) {
        const a = calls[k + 1];
        r.push(PRIMS.indexOf(calls[k]), a[0], a[1], a[2], a[3], a[4], a[5]);
    }
    return planFlat(r, textWidth);
}

/* Which columns go. A bit per pixel says it may differ from the pixel on its
 * left; kept per pixel (a row of 129 bits in 5 words), so whatever a later
 * opaque fill covers — a card over the page — stops pinning its columns. A
 * column goes only when no row of it may differ. */
const diff = new Int32Array(WORDS * H);
function bits(lo, hi, y, h, on) {
    if (lo < 0) lo = 0;
    if (hi > W) hi = W;
    if (hi < lo) return;
    const y0 = y < 0 ? 0 : y, y1 = y + h > H ? H : y + h;
    const k0 = lo >> 5, ke = hi >> 5;
    for (let k = k0; k <= ke; k++) {
        const a = k === k0 ? lo & 31 : 0, b = k === ke ? hi & 31 : 31;
        const m = (b - a === 31 ? -1 : ((1 << (b - a + 1)) - 1)) << a;
        if (on) for (let r = y0; r < y1; r++) diff[r * WORDS + k] |= m;
        else { const nm = ~m; for (let r = y0; r < y1; r++) diff[r * WORDS + k] &= nm; }
    }
}
/* columns a..b drawn the same in each row: inside, each pixel now equals its
 * left neighbour; its two edges may differ */
function even(a, b, y, h) {
    if (b < a) return;
    if (b > a) bits(a + 1, b, y, h, false);
    bits(a, a, y, h, true);
    bits(b + 1, b + 1, y, h, true);
}
/* a..b drawn in some pattern: any of it may differ */
function uneven(a, b, y, h) { if (b >= a) bits(a, b + 1, y, h, true); }
/* the 1-pixel notch an inverted header band wears on its top corners */
function isNotch(r, k) {
    const x = r[k + 1] | 0;
    return (r[k + 2] | 0) === 0 && (r[k + 3] | 0) === 1 && (r[k + 4] | 0) === 1 && !r[k + 5] && (x === 0 || x === 127);
}
function planFlat(r, textWidth) {
    diff.fill(0);
    let band = 0, notch = false;
    for (let k = 0; k < r.length; k += SLOTS) {
        const x = r[k + 1] | 0, y = r[k + 2] | 0;
        switch (r[k]) {
        case CLEAR: diff.fill(0); break;
        case FILL: {
            const w = r[k + 3] | 0, h = r[k + 4] | 0;
            if (w <= 0 || h <= 0) break;
            if (isNotch(r, k)) { notch = true; break; }
            even(x, x + w - 1, y, h);
            /* the header band: full width from the top */
            if (x <= 0 && x + w >= W && y <= 0 && h >= 5 && h <= 12 && r[k + 5]) band = h + y;
            break;
        }
        case RECT: {
            const w = r[k + 3] | 0, h = r[k + 4] | 0;
            if (w <= 0 || h <= 0) break;
            even(x, x + w - 1, y, 1); even(x, x + w - 1, y + h - 1, 1);
            uneven(x, x, y, h); uneven(x + w - 1, x + w - 1, y, h);
            break;
        }
        case LINE: {
            const x1 = r[k + 3] | 0, y1 = r[k + 4] | 0;
            if (y === y1) even(Math.min(x, x1), Math.max(x, x1), y, 1);
            else uneven(Math.min(x, x1), Math.max(x, x1), Math.min(y, y1), Math.abs(y1 - y) + 1);
            break;
        }
        case PIXEL: uneven(x, x, y, 1); break;
        /* (a glyph cell is 7 rows; a margin either side, for any font) */
        case PRINT: uneven(x, x + Math.max(1, textWidth(String(r[k + 3] == null ? '' : r[k + 3]))) - 1, y - 2, 12); break;
        /* a dim (checkerboard) is drawn again over the narrowed span, so it
         * dims what is left rather than pinning every column it covers */
        case STIPPLE: even(x, x + (r[k + 3] | 0) - 1, y, r[k + 4] | 0); break;
        case IMAGE: uneven(r[k + 2] | 0, W - 1, 0, H); break;    /* (path, x, y: size unknown) */
        default: {                                                 /* the circles and arcs */
            const rr = Math.abs(r[k + 3] | 0);
            uneven(x - rr, x + rr, y - rr, 2 * rr + 1);
        }
        }
    }
    let c0 = 0, c1 = 0, c2 = 0, c3 = 0, c4 = 0;
    for (let o = 0; o < diff.length; o += WORDS) { c0 |= diff[o]; c1 |= diff[o + 1]; c2 |= diff[o + 2]; c3 |= diff[o + 3]; c4 |= diff[o + 4]; }
    const col = [c0, c1, c2, c3, c4];
    const ok = (c) => c >= 1 && c < W && !((col[c >> 5] >>> (c & 31)) & 1);
    /* candidates: columns 1..127 equal to their left neighbour; strong ones sit
     * inside a run (their neighbours too), so a 1-pixel gap is never closed */
    const strong = [], weak = [];
    for (let c = 1; c < W; c++) {
        if (!ok(c)) continue;
        (ok(c - 1) && ok(c + 1) ? strong : weak).push(c);
    }
    const drop = [];
    const pick = (list, target) => {
        let best = -1;
        for (const c of list) {
            if (drop.indexOf(c) >= 0) continue;
            if (best < 0 || Math.abs(c - target) < Math.abs(best - target)) best = c;
        }
        return best;
    };
    for (let i = 0; i < SONG_FRAME_DROP; i++) {
        const target = Math.round((i + 0.5) * W / SONG_FRAME_DROP);
        let c = pick(strong, target);
        if (c < 0) c = pick(weak, target);
        if (c < 0) break;
        drop.push(c);
    }
    drop.sort((p, q) => p - q);
    return { drop, band, notch };
}

/* x on the narrowed screen: 2 in, minus the dropped columns left of it */
export function songFrameX(drop, x) {
    let n = 0;
    for (let i = 0; i < drop.length; i++) if (drop[i] < x) n++;
    return x + 2 - n;
}

/* ---- the replay ---------------------------------------------------------- */
const CLIP_R = 126;                          /* nothing past column 125: the rail's gap */
function replay(r, prim, plan) {
    const drop = plan.drop;
    /* before[x] = dropped columns left of x, for x in 0..129 */
    const before = new Int16Array(W + 2);
    for (let x = 1; x <= W + 1; x++) before[x] = before[x - 1] + (drop.indexOf(x - 1) >= 0 ? 1 : 0);
    const nb = (x) => (x <= 0 ? 0 : x > W + 1 ? drop.length : before[x]);
    const X = (x) => x + 2 - nb(x);
    for (let k = 0; k < r.length; k += SLOTS) {
        const op = r[k], f = prim[op];
        if (!f) continue;
        const a0 = r[k + 1], a1 = r[k + 2], a2 = r[k + 3], a3 = r[k + 4], a4 = r[k + 5];
        switch (op) {
        case CLEAR: f(); break;
        case FILL: case RECT: case STIPPLE: {
            if (op === FILL && isNotch(r, k)) break;   /* (the rails put it on the screen's corners) */
            const x = a0 | 0, w = a2 | 0;
            let nx = X(x), nw = w - (nb(x + w) - nb(x));
            if (nx < 2) { nw -= 2 - nx; nx = 2; }
            if (nx + nw > CLIP_R) nw = CLIP_R - nx;
            if (nw > 0) { if (op === STIPPLE) f(nx, a1, nw, a3, a4, r[k + 6]); else f(nx, a1, nw, a3, a4); }
            break;
        }
        case LINE: {
            const x0 = a0 | 0, x1 = a2 | 0;
            if ((a1 | 0) === (a3 | 0)) {
                const lo = Math.min(x0, x1), hi = Math.max(x0, x1);
                let nx = X(lo), nw = hi - lo + 1 - (nb(hi + 1) - nb(lo));
                if (nx < 2) { nw -= 2 - nx; nx = 2; }
                if (nx + nw > CLIP_R) nw = CLIP_R - nx;
                if (nw > 0) f(nx, a1, nx + nw - 1, a3, a4);
            } else f(X(x0), a1, X(x1), a3, a4);
            break;
        }
        case PIXEL: {
            const x = X(a0 | 0);
            if (x >= 2 && x < CLIP_R) f(x, a1, a2);
            break;
        }
        case PRINT: f(X(a0 | 0), a1, a2, a3); break;
        case IMAGE: f(a0, X(a1 | 0), a2, a3, a4); break;
        default: f(X(a0 | 0), a1, a2, a3, a4, r[k + 6]);
        }
    }
}

/* The rails: columns 0 and 127 lit, 1 and 126 dark — except across the
 * header band, which they extend to the screen's edges. */
function drawRails(prim, plan) {
    const f = prim[FILL];
    if (!f) return;
    const top = plan.band || 0;
    if (top) { f(0, 0, 2, top, 1); f(126, 0, 2, top, 1); }
    if (top && plan.notch) { f(0, 0, 1, 1, 0); f(127, 0, 1, 1, 0); }
    f(0, top, 1, 64 - top, 1);
    f(127, top, 1, 64 - top, 1);
    f(1, top, 1, 64 - top, 0);
    f(126, top, 1, 64 - top, 0);
}
