/* ui_song_leds.mjs — the song's lights: the steps (the regions, the
 * held step, the loop, the playhead, a copy source), the pads under a held
 * step, the side buttons, the Loop button. (ui_song.mjs is the front.) */
import { S } from './ui_state.mjs';
import { LED_OFF, NUM_TRACKS } from './ui_constants.mjs';
import { DarkGrey2 as DarkGrey, LightGrey, White } from '/data/UserData/schwung/shared/constants.mjs';
import { setLED } from '/data/UserData/schwung/shared/input_filter.mjs';
import { trackClipHasContent } from './ui_scene.mjs';
import { cachedSetLED, forceRedraw, invalidateLEDCache, trackColor, trackDimColor } from './ui_leds.mjs';
import { isSongCopy } from './ui_song_edit.mjs';
import { songAtRest } from './ui_song_input.mjs';
import { holdRegion, isUnique, songDimColor, songRegionColor, stepRegion, stepSpan,
         trackHas } from './ui_song_model.mjs';

/* After a change the song shows: the screen, and every LED sent again. */
export function repaint() {
    S.screenDirty = true;
    invalidateLEDCache();
    forceRedraw();
}

/* What the Loop view shows: while a first step is held and nothing tapped
 * yet, what its release would set; otherwise the song's loop (on or off). */
export function loopSpan() {
    const l = S.songLoopHold, m = S.song;
    if (l && l.a && !l.fired) return l.a;
    return m.loopSet ? [m.loopA, m.loopB] : null;
}

/* The held step blinks at this rate; the steps inside the song loop at rest
 * blink at half of it, so the two never read as one. */
const HOLD_BLINK_MS = 220, LOOP_BLINK_MS = 2 * HOLD_BLINK_MS;

const blink = () => Math.floor(S.clockMs / HOLD_BLINK_MS) % 2 === 1;

const loopBlink = () => Math.floor(S.clockMs / LOOP_BLINK_MS) % 2 === 1;

/* A step.
 *   Loop held: the loop's steps lit in their regions' colors at full
 *   brightness (a gap inside it dim white), every other step dark; the held
 *   step blinks.
 *   At rest: a region's color, bright where it starts, dim through it, a gap
 *   dark. With the loop on, the steps inside it blink (that color and dark,
 *   a gap dark grey, a white region's dim, and dark). The held step blinks faster; the playhead is
 *   White, steady — on a white step it shows as the step dark. */
export function songStepColor(k) {
    const m = S.song, [a, b] = stepSpan(k);
    const r = stepRegion(a, b);
    const bright = r ? songRegionColor(r.w) : LED_OFF;
    const own = r ? (r.start ? bright : songDimColor(bright)) : LED_OFF;
    const h = S.songHeld, l = S.songLoopHold;
    const held = (h && h.pos >= a && h.pos < b) || (l && l.a && !l.fired && l.a[0] === a);   /* (the first step, until the last is tapped) */
    if (held) return blink() ? (r ? bright : White) : LED_OFF;
    /* the copy source: White and off, as every copy source blinks
     * (UI_LANGUAGE §7) — on the step that lights its start */
    const c = S.copySrc;
    if (S.copyHeld && isSongCopy(c) && c.start >= a && c.start < b) return blink() ? White : LED_OFF;
    if (l) {
        const s = loopSpan();
        if (!s || b <= s[0] || a >= s[1]) return LED_OFF;
        return r ? bright : LightGrey;
    }
    if (m.run && m.pos >= a && m.pos < b) return bright === White ? LED_OFF : White;
    if (m.loopSet && m.loopOn && a < m.loopB && b > m.loopA)
        return loopBlink() ? (r ? own : songDimColor(White)) : LED_OFF;
    return own;
}

/* The Loop button in the song world: blinks with the loop's steps (white /
 * the button's dim grey) while the song loop is on, dim while it is off
 * (Josh, 2026-12-01: "when song loop is on, loop button needs to blink"). */
const LOOP_BTN_DIM = 60;                 /* Loop's own dim grey (drainLedInit) */

export function songLoopButtonColor() {
    return S.song.loopSet && S.song.loopOn && loopBlink() ? White : LOOP_BTN_DIM;
}

/* Are the steps the song's right now? Not while something is open over the
 * song (its handler owns them) or Shift is down (the step shortcuts). */
export function songStepsOwned() {
    return S.songView && !S.sessionView && !S.shiftHeld && songAtRest();
}

export function paintSongSteps() {
    for (let k = 0; k < 16; k++) setLED(16 + k, songStepColor(k));
}

/* While a step is held the pads show the held region (songHeldGrid, painted
 * by ui_leds); otherwise they are the instrument's. */
export function songGridUp() {
    return !!(S.songView && !S.sessionView && S.songHeld);
}

/* The pads under a held step in Song mode (songHeldGrid): a unique region's
 * copies on the top row, the rows below grey; otherwise the Session grid with
 * the region's clips bright, the other clips dim, an empty slot off. */
export function paintSongPads() {
    const g = songHeldGrid();
    /* what is in the region blinks, its track color and its dim color
     * (Josh, 2026-12-03), on the copy source's clock */
    const on = Math.floor(S.clockMs / 220) % 2;
    for (let row = 0; row < 4; row++) {
        const sceneIdx = S.sceneRow + row;
        for (let t = 0; t < 8; t++) {
            const note = 92 - row * 8 + t;
            let color;
            if (t >= NUM_TRACKS) color = LED_OFF;
            else if (g.uq) color = row > 0 ? DarkGrey : !g.has(t, sceneIdx) ? LED_OFF : on ? trackColor(t) : trackDimColor(t);
            else if (g.has(t, sceneIdx)) color = on ? trackColor(t) : trackDimColor(t);
            else color = trackClipHasContent(t, sceneIdx) ? trackDimColor(t) : LED_OFF;
            cachedSetLED(note, color);
        }
    }
}

/* What the pads show under a held step (Josh, 2026-12-02): in a unique
 * region its copies on the top row — a track in it in its color, one not in
 * it off — the rows below grey (a unique region takes no Session clip after
 * it is made); otherwise the Session grid, each track's clip in the region
 * bright and the other clips dim. `uq`, and `has(t, row)`: track t's clip of
 * Session row `row` is in the region (any row, in a unique one). */
export function songHeldGrid() {
    const h = S.songHeld;
    if (!h) return null;
    /* Copy in (Note/Session on a unique region's hold): the Session grid,
     * what this hold copied bright, every other clip dim */
    if (h.copy) return { uq: false, copy: true, has: (t, row) => h.assigned[t] === row };
    const i = holdRegion(h), w = i >= 0 ? S.song.sr[i] : null;
    const uq = isUnique(w);
    return { uq, has: (t, row) => uq ? trackHas(w, t) : (trackHas(w, t) && w.slot[t] === row) || h.assigned[t] === row };
}

/* The side buttons: the scenes a held step can link (a row with a clip);
 * none in a unique region. */
export function songSideColor(sceneIdx) {
    if (!S.songHeld || songHeldGrid().uq) return LED_OFF;
    for (let t = 0; t < 8; t++) if (trackClipHasContent(t, sceneIdx)) return DarkGrey;
    return LED_OFF;
}
