/* ui_song_draw.mjs — the song screen: the overview of the regions on
 * the page, a held step's screens (assigning, the region menu, copy in, a
 * take-out asked), the loop hold. (ui_song.mjs is the front.) */
import { S } from './ui_state.mjs';
import { hudScreen } from './hud/hud_frame.mjs';
import { clipLetter } from './ui_constants.mjs';
import { trackClipHasContent } from './ui_scene.mjs';
import { HINT_MENU_KEY, MV_FOOTER_Y, drawKitHeader, drawKitHeaderParamPages, drawKitHintRow, drawKitList,
         drawKitPrompt, kitHudTap } from './ui_movy.mjs';
import { fontPrint4x5, fontWidth4x5 } from './ui_fonts_pp.mjs';
import { seqFollowOn } from './ui_prefs.mjs';
import { FOLLOW_GLYPH_W, drawFollowGlyph } from './ui_render.mjs';
import { drawSongModal, songDlgShown } from './ui_song_dialog.mjs';
import { copyArmed, copyRegion, menuSel, outArmed, regionRows } from './ui_song_edit.mjs';
import { loopSpan } from './ui_song_leds.mjs';
import { SONG_BAR, clipSteps, headerRight, heldRegion, holdAssigned, holdRegion, isUnique, posText,
         regionLabel, songColorName, songLenText, songRegionAt, songRegionName, songStepPos, songTitle,
         spanText, srEnd } from './ui_song_model.mjs';

/* The overview draws into a shadow of the screen too, so the playhead can
 * invert what is under it (the display has no read-back). */
const SW = 128, SH = 64;

const shadow = new Uint8Array(SW * SH);

function px(x, y, v) {
    if (x < 0 || x >= SW || y < 0 || y >= SH) return;
    shadow[y * SW + x] = v ? 1 : 0;
    set_pixel(x, y, v);
}

function rect(x, y, w, h, v) {
    fill_rect(x, y, w, h, v);
    for (let j = Math.max(0, y); j < Math.min(SH, y + h); j++)
        for (let i = Math.max(0, x); i < Math.min(SW, x + w); i++) shadow[j * SW + i] = v ? 1 : 0;
}

function box(x, y, w, h) { rect(x, y, w, 1, 1); rect(x, y + h - 1, w, 1, 1); rect(x, y, 1, h, 1); rect(x + w - 1, y, 1, h, 1); }

function dither(x, y, w, h) { for (let j = 0; j < h; j++) for (let i = 0; i < w; i++) if (((x + i) + (y + j)) % 2 === 0) px(x + i, y + j, 1); }

/* The 4x5 face the kit's headers use. */
function print4(x, y, s, c) { fontPrint4x5(x, y, String(s).toUpperCase(), c === undefined ? 1 : c); }

function textW4(s) { return fontWidth4x5(String(s).toUpperCase()); }

export const SONG_STRIP_Y = 10, SONG_LANE_Y = 19, SONG_LANE_H = 5;
/* The Song menu: [Shift] + a jog click (ui_song_input) */
const SONG_MENU_HINT = ['SHFT+CLK', 'MENU'];

const SONG_LOOP_Y = 63;               /* the loop line, under the step ticks (59, 60) */

/* The page the steps show, at the zoom (Josh, 2026-12-01: the whole song
 * squeezed into 128 px could not be read past a few pages): its 16 steps
 * across the screen, 8 px each — the regions' names on a strip, a lane per
 * track (linked solid, notched where its clip loops; unique dithered), a
 * region running on past the page left open at that side, a tick at each
 * step, the playhead. `held`: a region drawn filled. */
function drawOverview(held) {
    const m = S.song;
    shadow.fill(0);
    /* held: a region linked to empty clips says so where the place is (a
     * region's strip is often too narrow for it) */
    const tag = held >= 0 && m.sr[held] ? emptyTag(m.sr[held]) : '';
    const right = tag ? songRegionName(m.sr[held], held) + tag : headerRight();
    /* Seq Follow's glyph, as on Track View's overview (steady: following;
     * blinking: paused by [<] [>]; none: off), in the header's ink left of
     * its right-hand text — the title gives way for it */
    const gx = drawKitHeaderParamPages(songTitle('SONG T' + (S.activeTrack + 1)), right, true,
                                       seqFollowOn() ? FOLLOW_GLYPH_W : 0);
    if (gx >= 0) drawFollowGlyph(gx, 1, 0);
    const p0 = songStepPos(0), p1 = songStepPos(16), span = p1 - p0;
    const top = SONG_LANE_Y, rowH = SONG_LANE_H, bot = top + 8 * rowH - 1;
    const bx = (p) => Math.floor((p - p0) * SW / span);
    const hud = { regions: [], lanes: [[], [], [], [], [], [], [], []], page: { start: p0, end: p1 }, playhead: -1, right,
                  track: S.activeTrack, loop: null,
                  follow: !seqFollowOn() ? 'off' : S.followPaused ? 'paused' : 'on' };
    /* an outline, open on a side that runs on past the page */
    const frameBox = (x, y, w, h, openL, openR) => {
        rect(x, y, w, 1, 1); rect(x, y + h - 1, w, 1, 1);
        if (!openL) rect(x, y, 1, h, 1);
        if (!openR) rect(x + w - 1, y, 1, h, 1);
    };
    m.sr.forEach((w, i) => {
        const e = srEnd(w);
        if (e <= p0 || w.start >= p1) return;      /* (off the page) */
        const openL = w.start < p0, openR = e > p1;
        const xa = openL ? 0 : bx(w.start) + 1, xb = openR ? SW : bx(e);
        const x = xa, wd = Math.max(2, xb - xa);
        const name = songRegionName(w, i), on = i === held;
        if (on) rect(x, SONG_STRIP_Y, wd, 8, 1); else frameBox(x, SONG_STRIP_Y, wd, 8, openL, openR);
        const named = wd > textW4(name) + 3;
        if (named) print4(x + 2, SONG_STRIP_Y + 2, name, on ? 0 : 1);
        hud.regions.push({ name, start: w.start, len: w.len, x, w: wd, held: on, named, openL, openR });
        const unique = isUnique(w);
        for (let t = 0; t < 8; t++) {
            if (!((w.tracks >> t) & 1)) continue;
            const y = top + t * rowH;
            if (unique || w.slot[t] < 0) {
                dither(x, y, wd, rowH - 1); frameBox(x, y, wd, rowH - 1, openL, openR);
                hud.lanes[t].push({ kind: 'unique', x, w: wd, notches: [] });
                continue;
            }
            if (!trackClipHasContent(t, w.slot[t])) {
                /* a link to an empty clip: an outline, so it does not read as one that plays */
                frameBox(x, y, wd, rowH - 1, openL, openR);
                hud.lanes[t].push({ kind: 'empty', x, w: wd, slot: w.slot[t], notches: [] });
                continue;
            }
            rect(x, y, wd, rowH - 1, 1);
            const cb = clipSteps(t, w.slot[t]), notches = [];
            if (cb > 0) {
                /* where its clip loops, on the page (from the first loop past the page's start) */
                let p = w.start + cb;
                if (p < p0) p += Math.ceil((p0 - p) / cb) * cb;
                for (let n = 0; p < Math.min(e, p1) && n < 128; p += cb, n++) {
                    if (p <= p0) continue;
                    const rx = bx(p);
                    px(rx, y + 1, 0); px(rx, y + 2, 0);
                    notches.push(rx);
                }
            }
            hud.lanes[t].push({ kind: 'linked', x, w: wd, slot: w.slot[t], notches });
        }
    });
    /* a tick under each step, taller on the bar */
    for (let k = 0; k <= 16; k++) {
        const x = Math.min(SW - 1, k * 8), bar = (songStepPos(k) % SONG_BAR) === 0;
        px(x, bot + 1, 1); if (bar) px(x, bot + 2, 1);
    }
    /* the active track (the pads play it): a mark at the left end of its
     * row, the pixels under it inverted so it shows on a region too */
    {
        const y = top + S.activeTrack * rowH;
        for (let j = 0; j < rowH - 1; j++) for (let i = 0; i < 2; i++) px(i, y + j, shadow[(y + j) * SW + i] ? 0 : 1);
    }
    /* the song loop on the page: a line under the ticks, solid while it is
     * on, dotted while it is set but off; an end on the page gets a tick up */
    if (m.loopSet && m.loopB > p0 && m.loopA < p1) {
        const xa = m.loopA <= p0 ? 0 : bx(m.loopA), xb = m.loopB >= p1 ? SW - 1 : Math.min(SW - 1, bx(m.loopB) - 1);   /* (its last pixel) */
        const y = SONG_LOOP_Y;
        for (let x = xa; x <= xb; x++) if (m.loopOn || x % 2 === 0) px(x, y, 1);
        if (m.loopA >= p0) px(xa, y - 1, 1);
        if (m.loopB <= p1) px(xb, y - 1, 1);
        hud.loop = { x0: xa, x1: xb, on: !!m.loopOn };
    }
    if (m.run && m.pos >= p0 && m.pos < p1) {
        const ph = bx(m.pos);
        for (let y = SONG_STRIP_Y; y < bot; y++) px(ph, y, shadow[y * SW + ph] ? 0 : 1);
        hud.playhead = ph;
    }
    /* Shift held: the Song menu's chord (Josh 2026-12-11, "keep it, add
     * hint"), over the lanes' foot — the overview has no footer row */
    if (S.shiftHeld) drawKitHintRow(MV_FOOTER_Y, [SONG_MENU_HINT]);
    kitHudTap('SongOverview', hud);
}

/* What of a held region is linked to empty clips: EMPTY when all of it,
 * else how many of its tracks. A unique region's clips are its own. */
function emptyTag(w) {
    if (isUnique(w)) return '';
    let n = 0, k = 0;
    for (let t = 0; t < 8; t++) {
        if (!((w.tracks >> t) & 1) || w.slot[t] < 0) continue;
        k++; if (!trackClipHasContent(t, w.slot[t])) n++;
    }
    if (!n) return '';
    return n === k ? ' EMPTY' : ' ' + n + ' EMPTY';
}

/* A held step after clips were tapped: what went in, and the region's length. */
function drawAssigning(h, start) {
    const m = S.song, i = songRegionAt(start);
    const title = (h.isNew || i < 0 ? 'NEW REGION' : songRegionName(m.sr[i], i)) + '  ' + posText(start);
    const tracks = [];
    for (let t = 0; t < 8; t++) if (h.assigned[t] >= 0) tracks.push(t);
    const row = (t) => ({ label: 'T' + (t + 1) + '  Clip ' + clipLetter(h.assigned[t]), hdr: true,
                          value: clipSteps(t, h.assigned[t]) ? songLenText(clipSteps(t, h.assigned[t])) : '' });
    /* three tracks and the length fit above the hint */
    const rows = tracks.length <= 3 ? tracks.map(row)
        : [row(tracks[0]), row(tracks[1]), { label: '+' + (tracks.length - 2) + ' more tracks', hdr: true }];
    /* a new region: the longest clip, up to the next region (the DSP's rule;
     * its own length once the mirror has it) */
    let longest = 0;
    for (const t of tracks) longest = Math.max(longest, clipSteps(t, h.assigned[t]));
    const next = m.sr.find((w) => w.start > start);
    const room = next ? next.start - start : Infinity;
    const len = i >= 0 ? m.sr[i].len : Math.min(longest, room);
    const cut = h.isNew && longest > len && len === room;
    rows.push({ label: cut ? 'Length to next' : 'Length', hdr: true, value: len > 0 ? songLenText(len) : '' });
    drawKitHeader(title, false);
    drawKitList(rows, -1, {});
    drawKitHintRow(MV_FOOTER_Y, [['STEP', 'LET GO']]);
}

function drawRegionMenu(i, sel) {
    const w = S.song.sr[i], rows = regionRows(i);
    /* a link to an empty clip says so here too, in LINKED's place (only a
     * linked region has one, and the header has no room for both) */
    const kind = emptyTag(w).trim() || (isUnique(w) ? 'UNIQUE' : 'LINKED');
    drawKitHeader(regionLabel(w, i) + '  ' + spanText(w.start, srEnd(w)) + '  ' + kind, false);
    const h = S.songHeld, edit = !!(h && h.menu && h.menu.edit);
    /* four rows clear the hint row (a fifth would draw over it): the window
     * scrolls with the selection, as every list over a footer does */
    /* the row marks (Josh, 2026-12-03): Edit region clips opens the editor
     * (a chevron), Insert... asks a length; Delete asks only when a region
     * follows, so it carries neither */
    drawKitList(rows.map((r) => r.id === 'color'
        ? { label: r.label, hdr: true, value: songColorName(w.color), editing: edit }
        : { label: r.label, hdr: true, chevron: r.id === 'edit' }), sel, { visible: 4 });
    /* a unique region's hold also takes [Note/Session] (Copy in) and a lit
     * top-row pad (take that track out), which nothing else on the screen
     * says: those two, under the button's own ≡ (Josh, 2026-12-03). STEP
     * LENGTH does not fit beside them. No CLICK DO: a click doing the row is
     * how every menu works (Josh). */
    drawKitHintRow(MV_FOOTER_Y, edit ? [['JOG', 'COLOR'], ['CLK', 'DONE']]
        : isUnique(w) ? [[HINT_MENU_KEY, 'COPY IN'], ['PAD', 'TAKE OUT']]
        : [['STEP', 'LENGTH']]);
}

/* What the song puts over every other screen (true: drawn): its dialog where
 * it shows, then a held step or Loop's song screen, over a knob's bank card. */
export function songScreenOver() {
    if (songDlgShown()) { hudScreen('song.dialog'); drawSongModal(); return true; }
    if (S.songView && !S.sessionView && (S.songHeld || S.songLoopHold)) {
        hudScreen('song.held'); drawSongScreen(); return true;
    }
    return false;
}

export function drawSongScreen() {
    const m = S.song, h = S.songHeld;
    if (S.songLoopHold) {
        const l = S.songLoopHold, r = loopSpan();
        let lines;
        /* (a fired hold whose loop the engine dropped or refused: no loop) */
        if (l.a && !r) lines = ['NO LOOP', 'TAP THE LAST STEP'];
        else if (l.a) lines = [spanText(r[0], r[1]), l.fired ? 'TAP TO MOVE THE END' : 'TAP THE LAST STEP'];
        else if (!l.swallow && !l.used) lines = ['TAP THE FIRST STEP', 'THEN THE LAST'];
        else lines = m.loopSet ? [spanText(m.loopA, m.loopB), m.loopOn ? 'ON' : 'OFF'] : ['NO LOOP'];
        drawKitPrompt('SONG LOOP', lines, null);
        return;
    }
    if (h) {
        const start = h.pos;
        if (h.copy) { drawCopy(h); return; }
        if (outArmed(h)) { drawOutAsk(h); return; }
        if (holdAssigned(h) && !h.copied) { drawAssigning(h, start); return; }   /* (copies: the region, below) */
        if (h.menu && heldRegion(h) >= 0) { drawRegionMenu(heldRegion(h), menuSel(h, regionRows(heldRegion(h)))); return; }
        const i = songRegionAt(start);
        if (i >= 0) { drawOverview(i); return; }
        drawKitPrompt(posText(start), ['EMPTY STEP', 'TAP CLIPS OR A SCENE,', 'OR A STEP: EMPTY REGION'], [['PAD', 'CLIP'], ['SIDE', 'SCENE']]);
        return;
    }
    if (!m.sr.length) { drawKitPrompt('SONG', ['EMPTY', 'HOLD A STEP, TAP A CLIP'], [SONG_MENU_HINT]); return; }
    drawOverview(-1);
}

function drawOutAsk(h) {
    const i = holdRegion(h), w = i >= 0 ? S.song.sr[i] : null;
    const name = w ? regionLabel(w, i) : 'REGION';
    const lines = h.out.last ? [name + ' IS DELETED', 'TAP AGAIN TO TAKE OUT']
                             : ['ITS NOTES IN ' + name + ' GO', 'TAP AGAIN TO TAKE OUT'];
    drawKitPrompt('TAKE OUT T' + (h.out.t + 1), lines, [['PAD', 'TAKE OUT']]);
}

function drawCopy(h) {
    const i = copyRegion(h), w = i >= 0 ? S.song.sr[i] : null;
    const name = w ? regionLabel(w, i) : 'REGION';
    let lines;
    if (copyArmed(h)) {
        const a = h.arm;
        lines = a.t >= 0 ? ['T' + (a.t + 1) + ' HAS A CLIP IN ' + name, 'TAP AGAIN TO REPLACE']
                         : ['ROW ' + clipLetter(a.row) + ' REPLACES CLIPS', 'PRESS AGAIN TO REPLACE'];
    } else {
        const done = [];
        for (let t = 0; t < 8; t++) if (h.assigned[t] >= 0) done.push('T' + (t + 1) + clipLetter(h.assigned[t]));
        lines = done.length ? ['COPIED IN: ' + done.slice(0, 4).join(' ') + (done.length > 4 ? ' +' : ''), 'TAP ANOTHER CLIP']
                            : ['TAP A CLIP TO COPY IT', 'INTO THE REGION'];
    }
    drawKitPrompt('COPY TO ' + name, lines, [['PAD', 'COPY'], ['SIDE', 'ROW']]);
}
