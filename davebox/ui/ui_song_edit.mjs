/* ui_song_edit.mjs — what the song's gestures do to it: the region
 * menu and its rows, resize, empty regions, delete, insert, split, make
 * unique, merge, flatten, color, copy / cut / paste, links and take-out, copy
 * in, the song loop, Clear Song — each sent as an edit with the mirror moved
 * ahead of its answer. (ui_song.mjs is the front.) */
import { S, songEmptyMirror } from './ui_state.mjs';
import { nowMs } from './ui_clock.mjs';
import { showActionPopup } from './ui_persistence.mjs';
import { invalidateLEDCache } from './ui_leds.mjs';
import { trackClipHasContent } from './ui_scene.mjs';
import { songBakeStart } from './ui_song_bake.mjs';
import { openClipEd } from './ui_song_clipedit.mjs';
import { repaint } from './ui_song_leds.mjs';
import { songSqWaits } from './ui_song_sq.mjs';
import { COPY_CONFIRM_MS, SONG_COLORS, SONG_MAX_STEPS, SR_KEEP, SR_UNIQUE, combineSpan, heldRegion,
         holdAssigned, holdRegion, isUnique, mirrorLen, mirrorShift, posText, regionLabel, songLenText,
         songRegionAt, songRegionName, songReread, songStepPos, spanText, srEnd, stepSpan, stepTarget,
         trackHas } from './ui_song_model.mjs';
import { colorWrite, editBusy, editPending, linkInFlight, linkQ, linkWrite, lockCard, lockOf, songDropQueue,
         songEdit, songWrite } from './ui_song_queue.mjs';

/* ---- region edits: the menu, the dialogs, the mirror kept ahead --------- */

/* The held region's menu: what a held region can do. A unique region has
 * no Make unique; Merge previous / Merge next only where there is a region
 * before / after it (Josh, 2026-12-03: Merge is a menu row, not a gesture).
 * Make unique and Merge only with the transport stopped (Josh, 2026-11-30:
 * not offered while it plays). */
const ROWS_ALL = [{ id: 'edit', label: 'Edit region clips' },
                  { id: 'split', label: 'Split here' }, { id: 'insert', label: 'Insert...' },
                  { id: 'mergeprev', label: 'Merge previous' }, { id: 'mergenext', label: 'Merge next' },
                  { id: 'delete', label: 'Delete' }, { id: 'unique', label: 'Make unique' },
                  { id: 'color', label: 'Color' }];

/* The menu's selection is a row, not a place in the list: rows come and go
 * (the transport starting takes Merge and Make unique away), and a click
 * must never land on the row that slid into the place of one that went. A
 * selected row that went selects nothing: the click does nothing. */
export function menuSel(h, rows) {
    const at = rows.findIndex((r) => r.id === h.menu.id);
    return at >= 0 ? at : h.menu.id ? -1 : Math.min(h.menu.sel, rows.length - 1);
}

export function regionRows(i) {
    const w = S.song.sr[i], n = S.song.sr.length;
    return ROWS_ALL.filter((r) =>
        r.id === 'unique' ? !isUnique(w) && !S.playing
        : r.id === 'mergeprev' ? i > 0 && !S.playing
        : r.id === 'mergenext' ? i >= 0 && i < n - 1 && !S.playing
        : true);
}

/* The held region's menu as it stands: its row ids, and the selected one's
 * place (-1: none) — for the tests, which choose rows by name. */
export function songRegionMenuRows() {
    const h = S.songHeld, i = heldRegion(h);
    if (!h || !h.menu || i < 0) return null;
    const rows = regionRows(i);
    return { ids: rows.map((r) => r.id), sel: menuSel(h, rows) };
}

/* Hold a region's step + tap step k: the region ends where k ends — but a
 * region two steps long, its second step tapped, ends after its first. A step
 * before its start does nothing; the next region's start (or the song's end)
 * stops it, and says so. */
export function resize(k) {
    const h = S.songHeld, m = S.song, i = heldRegion(h);
    h.used = true;
    if (i < 0) { makeEmpty(h, k); return; }
    const w = m.sr[i], [a, b] = stepSpan(k);
    if (b <= w.start) return;
    if (editBusy('CAN NOT RESIZE')) return;
    /* a region two steps long, its second step tapped: down to its first
     * step alone (Josh, 2026-12-03) — else no tap could make it one step */
    const two = b === w.start + w.len && a > w.start && a - S.songZoom <= w.start;
    const { len, cut } = setRegionLen(i, (two ? a : b) - w.start);
    /* cut short before the held step: the menu was that region's, and its
     * Insert would land in the gap */
    if (h.menu && h.pos >= w.start + len) h.menu = null;
    showActionPopup(cut ? 'LENGTH TO NEXT' : 'LENGTH', songLenText(len));
    repaint();
}

/* Region i `len` steps long: a beat at least, up to the next region or the
 * song's end. Answers the length it got, and whether that cut it short. */
export function setRegionLen(i, len) {
    const m = S.song, w = m.sr[i], next = m.sr[i + 1];
    len = Math.max(4, len);
    const room = Math.min(next ? next.start - w.start : Infinity, SONG_MAX_STEPS - w.start);
    const cut = len > room;
    if (cut) len = room;
    if (len !== w.len) {
        songEdit('CAN NOT RESIZE', 'song_len', w.start + ' ' + len);
        w.len = len;
        mirrorLen();
    }
    return { len, cut };
}

/* Hold an empty step + tap a later step (Josh, 2026-12-02: "a way to create
 * empty unique regions"): an EMPTY unique region from the held step to where
 * k ends, a beat at least, never into the next region (LENGTH TO NEXT). Not
 * once a clip went in with this hold (that region is being made). From here
 * the hold is that region's: another tap resizes it, its menu opens (a
 * unique region takes no Session clip: Edit region clips fills it). */
function makeEmpty(h, k) {
    const m = S.song;
    if (!h.isNew) return;
    const start = h.pos, b = stepSpan(k)[1];
    if (b <= start) return;
    /* a clip went in with this hold: that region is being made, and its
     * length is set once it is (hold its step again) */
    if (holdAssigned(h) || h.linked) { showActionPopup('CAN NOT RESIZE', 'HOLD THE STEP AGAIN'); return; }
    if (songRegionAt(start) >= 0) return;
    if (editBusy('CAN NOT MAKE')) return;
    let len = Math.max(4, b - start);
    const next = m.sr.find((x) => x.start > start);
    const room = Math.min(next ? next.start - start : Infinity, SONG_MAX_STEPS - start);
    const cut = len > room;
    if (cut) len = room;                         /* (stops at the next region) */
    if (len < 1) return;
    songEdit('CAN NOT MAKE', 'song_new', start + ' ' + len);
    const at = m.sr.findIndex((x) => x.start > start);
    m.sr.splice(at < 0 ? m.sr.length : at, 0, { id: -1, start, len, flags: SR_UNIQUE | SR_KEEP, tracks: 0,
                                                slot: new Array(8).fill(-1), color: 0 });
    mirrorLen();
    h.rs = start; h.isNew = false;
    showActionPopup(cut ? 'EMPTY TO NEXT' : 'EMPTY REGION', songLenText(len));
    repaint();
}

/* Delete region i: at once when nothing follows it, else ask about the gap. */
export function startDelete(i) {
    /* whether a region follows is the DSP's answer while an edit is on its
     * way (that edit may yet be refused): a Delete meanwhile — two steps of
     * one chord — is not taken */
    if (editBusy('CAN NOT DELETE')) return;
    const m = S.song, w = m.sr[i], name = regionLabel(w, i);
    if (i + 1 < m.sr.length) {
        S.songDlg = { kind: 'gap', sel: 0, start: w.start, name };
        repaint();
        return;
    }
    deleteRegion(w.start, w.len, false);
    showActionPopup('DELETED', name);
}

/* Close the gap = the region's steps removed from the song (everything after
 * moves left, the loop with it); leave it = only the region cleared. Scenes
 * and Session clips are never touched. */
export function deleteRegion(start, len, ripple) {
    if (ripple) {
        songEdit('CAN NOT DELETE', 'song_rm', '-1 ' + start + ' ' + len);
        mirrorShift(start, -len);
    } else {
        songEdit('CAN NOT DELETE', 'song_clr', '-1 ' + start + ' ' + (start + len));
        S.song.sr = S.song.sr.filter((w) => w.start !== start);
        mirrorLen();
    }
    repaint();
}

/* Insert...: a length on the jog in steps of the zoom, from one step, up to
 * what the song has room for. */
function openInsert(at) {
    if (editBusy('CAN NOT INSERT', 'CLICK AGAIN')) return;
    const z = S.songZoom, cap = Math.floor((SONG_MAX_STEPS - S.song.len) / z) * z;
    if (cap < z) { showActionPopup('CAN NOT INSERT', 'SONG FULL', '999 BARS'); return; }
    S.songDlg = { kind: 'insert', at, z, n: z, cap };
    repaint();
}

/* Empty steps in at `at`; a region across it splits there and the gap opens
 * between its halves, both still linked (the engine's song_ins). */
export function doInsert(g) {
    songEdit('CAN NOT INSERT', 'song_ins', '-1 ' + g.at + ' ' + g.n);
    mirrorShift(g.at, g.n);
    showActionPopup('INSERTED', songLenText(g.n));
    repaint();
}

/* Split here: the region in two at the held step (on the beat — a step is a
 * beat at the finest zoom); the first half stays as it was. A linked
 * region's second half stays linked to the same clips (Josh, 2026-12-03, as
 * Insert keeps links); a unique region's is unique. At the region's start or
 * end there is nothing to split. */
export function doSplit(i, pos) {
    const m = S.song, w = m.sr[i], cut = pos - pos % 4;
    if (cut <= w.start || cut >= srEnd(w)) { showActionPopup('CAN NOT SPLIT', 'AT THE START'); return; }
    if (editBusy('CAN NOT SPLIT', 'CLICK AGAIN')) return;
    songEdit('CAN NOT SPLIT', 'song_split', String(cut));
    const end = srEnd(w);
    w.len = cut - w.start;
    const linked = !isUnique(w);
    m.sr.splice(i + 1, 0, { id: -1, start: cut, len: end - cut, flags: linked ? w.flags : SR_UNIQUE,
                            tracks: w.tracks, slot: linked ? w.slot.slice() : new Array(8).fill(-1), color: w.color | 0 });
    showActionPopup('SPLIT', posText(cut));
}

/* Make unique: every track of the linked region a copy of its own. Only
 * with the transport stopped (Josh, 2026-11-30): the menu has no Make unique
 * while it plays; every input waits until it is in (songJobLock). */
export function doUnique(i, then) {
    if (S.playing) return;
    const w = S.song.sr[i];
    const l = lockOf('MAKING UNIQUE', 'MADE UNIQUE', 'CAN NOT MAKE UNIQUE');
    linkWrite('song_unique', String(w.start), { edit: 'CAN NOT MAKE UNIQUE', lock: l, then: then || null, job: true });
    w.flags |= SR_UNIQUE;
    w.slot = new Array(8).fill(-1);
    l.name = songRegionName(w, i);         /* (said once it is in: MAKING UNIQUE until then) */
    lockCard();
}

/* Merge previous / Merge next: the held region and the one before or after
 * it, with any gap between, one unique region; its color the held one's.
 * Only stopped (the menu has no Merge while it plays). The hold ends here. */
export function doMerge(i, j) {
    if (i < 0 || j < 0 || i === j || S.playing) return;
    if (editBusy('CAN NOT MERGE', 'CLICK AGAIN')) return;
    combineRange(i, j, lockOf('MERGING', 'MERGED', 'CAN NOT MERGE'));
}

/* Regions i and j (the first one's color) and everything between them, one
 * unique region: the engine's song_combine, the mirror ahead of it. */
function combineRange(i, j, w0) {
    const m = S.song;
    const lo = Math.min(i, j), hi = Math.max(i, j), [a, b] = combineSpan(i, j);
    /* once it is in, an Audio track's merged region is rendered to one
     * file (ui_song_bake) */
    linkWrite('song_combine', m.sr[i].start + ' ' + m.sr[j].start,
              { edit: w0.fail, lock: w0, then: () => songBakeStart(a, b, w0.done, w0.name), job: true });
    let tracks = 0;
    for (let x = lo; x <= hi; x++) tracks |= m.sr[x].tracks;
    const w = { id: -1, start: a, len: b - a, flags: SR_UNIQUE, tracks,   /* (as the engine makes it) */
                slot: new Array(8).fill(-1), color: m.sr[i].color | 0 };
    m.sr.splice(lo, hi - lo + 1, w);
    mirrorLen();
    w0.name = songRegionName(w, lo);       /* (said once it is in: MERGING until then) */
    lockCard();
}

/* Flatten Song (Josh, 2026-12-02): the whole song, first region to last, one
 * unique region — a Merge over all of it, so its rules are Merge's (effects
 * live, a track baked only where its regions' settings differ; stopped only).
 * One linked region alone: made unique. Asked first; one Undo step, as a Merge.
 * Its refusals (said; true: refused): the menu asks them before its confirm too. */
export function flattenRefused() {
    const sr = S.song.sr;
    if (S.playing) { showActionPopup('CAN NOT FLATTEN', 'TRANSPORT RUNNING'); return true; }
    if (!sr.length) { showActionPopup('FLATTEN SONG', 'THE SONG IS EMPTY'); return true; }
    if (sr.length === 1 && isUnique(sr[0])) { showActionPopup('FLATTEN SONG', 'ALREADY ONE REGION'); return true; }
    return false;
}
export function flattenSong() {
    const m = S.song, n = m.sr.length;
    if (flattenRefused()) return;
    if (editBusy('CAN NOT FLATTEN', 'CLICK AGAIN')) return;
    if (n === 1) { doUnique(0); return; }
    combineRange(0, n - 1, lockOf('FLATTENING', 'FLATTENED', 'CAN NOT FLATTEN'));
    repaint();
}

export function colorTurn(i, d) {
    const w = S.song.sr[i];
    /* a turn behind another edit is dropped, and says so: the next one goes */
    if (editPending('song_color')) { showActionPopup('CAN NOT COLOR', 'TURN AGAIN'); return; }
    let at = SONG_COLORS.findIndex((x) => x.c === (w.color | 0));
    if (at < 0) at = 0;
    const nx = Math.max(0, Math.min(SONG_COLORS.length - 1, at + (d > 0 ? 1 : -1)));
    if (nx === at) return;
    w.color = SONG_COLORS[nx].c;
    colorWrite(w.start, w.color);
    repaint();
}

/* The menu's choice. The hold ends here: what it opens outlives the step —
 * except Color, which a click starts and ends on the held step. */
export function regionDo() {
    const h = S.songHeld, i = heldRegion(h);
    if (i < 0) return;
    const rows = regionRows(i);
    const at = menuSel(h, rows);
    if (at < 0) return;                    /* (the selected row went) */
    const row = rows[at].id;
    if (row === 'color') {
        h.menu.edit = !h.menu.edit;
        S.screenDirty = true;
        return;
    }
    S.songHeld = null;                     /* (its release is still swallowed: songStepsDown) */
    if (h.linked) linkWrite('song_link_done', '');
    if (row === 'insert') openInsert(h.pos);
    else if (row === 'split') doSplit(i, h.pos);
    else if (row === 'unique') doUnique(i);
    else if (row === 'mergeprev') doMerge(i, i - 1);
    else if (row === 'mergenext') doMerge(i, i + 1);
    else if (row === 'edit') openClipEd(i);
    else startDelete(i);
    repaint();
}

/* ---- copy / cut / paste ---------------------------------------------------
 * dAVEBOx's Copy: hold Copy, tap the source, tap where it goes. The source
 * lives in S.copySrc, which letting go of Copy clears. A paste lands at the
 * step tapped. */
export const isSongCopy = (c) => !!c && (c.kind === 'song_region' || c.kind === 'cut_song_region');

export function copyStep(k) {
    const src = S.copySrc;
    if (src && !isSongCopy(src)) { showActionPopup('CAN NOT COPY', 'ANOTHER COPY HELD'); return; }   /* (not mixed) */
    if (!src) {
        const i = songRegionAt(stepTarget(k));
        if (i < 0) { showActionPopup('COPY', 'NO REGION HERE'); return; }
        const w = S.song.sr[i], cut = !!S.shiftHeld;
        S.copySrc = { kind: cut ? 'cut_song_region' : 'song_region', start: w.start };
        showActionPopup(cut ? 'CUT' : 'COPIED', regionLabel(w, i));
        return;
    }
    startPaste(src, songStepPos(k));
}

/* Where it would land on or run into a region: ask; else paste. */
function startPaste(src, at) {
    /* where the source is, is the DSP's answer while an edit is on its way:
     * not taken blind, and said so (tap again once it is in) */
    if (editBusy('CAN NOT PASTE')) return;
    const m = S.song, i = m.sr.findIndex((x) => x.start === src.start);
    if (i < 0) { S.copySrc = null; showActionPopup('CAN NOT PASTE', 'REGION MOVED'); return; }
    const w = m.sr[i], cut = src.kind === 'cut_song_region';
    if (at + w.len > SONG_MAX_STEPS) { showActionPopup('CAN NOT PASTE', 'PAST THE END'); return; }
    if (cut && at === w.start) { showActionPopup('CAN NOT PASTE', 'SAME PLACE'); return; }   /* (moved onto itself) */
    const g = { kind: 'paste', sel: 1, src: w.start, at, len: w.len, cut, name: regionLabel(w, i) };
    if (m.sr.some((x) => !(cut && x === w) && x.start < at + w.len && srEnd(x) > at)) {
        S.songDlg = g;                                   /* Extend is the default (the mockup's) */
        repaint();
        return;
    }
    doPaste(g, 0);
}

/* mode 0 Overwrite, 1 Extend. The song is read again once the engine has it. */
export function doPaste(g, mode) {
    /* a refusal takes back what the paste did to the source (below), while
     * Copy is still held and nothing has moved it since */
    const was = S.copySrc ? Object.assign({}, S.copySrc) : null;
    let now = null, nowStart = -1;
    songEdit('CAN NOT PASTE', 'song_paste', g.src + ' ' + g.at + ' ' + mode + ' ' + (g.cut ? 1 : 0), (err) => {
        if (err === undefined || !S.copyHeld) return;
        if (now ? S.copySrc === now && now.start === nowStart : S.copySrc === null) { S.copySrc = was; repaint(); }
    });
    songReread();
    showActionPopup('PASTED', g.name);
    /* Copy still held: a cut's paste is the source now (as a cut step's is);
     * a copy's source moves with an Extend before it; one the paste cut into
     * (an Overwrite over it, an Extend inside it) is no longer the region
     * that was copied, so the copy ends there */
    const c = S.copySrc;
    if (isSongCopy(c) && c.start === g.src) {
        const srcEnd = g.src + g.len;
        if (g.cut) S.copySrc = { kind: 'song_region', start: g.at };
        else if (mode === 1 && g.src >= g.at) c.start = g.src + g.len;
        else if (mode === 1 ? g.at < srcEnd : (g.at < srcEnd && g.at + g.len > g.src)) S.copySrc = null;
    }
    now = S.copySrc;
    nowStart = now ? now.start : -1;
    repaint();
}

export function copyRegion(h) {
    const i = holdRegion(h);
    return i >= 0 && isUnique(S.song.sr[i]) ? i : -1;
}

export function copyToggle(h) {
    h.copy = !h.copy;
    h.copied = true;
    h.arm = null;
    h.used = true;                       /* (no region menu after it) */
    h.menu = null;
    repaint();
}

/* t < 0: the whole row */
export function copyTap(t, row) {
    const h = S.songHeld, i = copyRegion(h);
    if (i < 0) { h.copy = false; h.arm = null; return; }
    const w = S.song.sr[i];
    const has = (u) => trackClipHasContent(u, row);
    if (t >= 0 ? !has(t) || h.assigned[t] === row : ![0, 1, 2, 3, 4, 5, 6, 7].some(has)) return;   /* (an empty slot / row, or the clip just copied) */
    const replaces = t >= 0 ? trackHas(w, t) : [0, 1, 2, 3, 4, 5, 6, 7].some((u) => has(u) && trackHas(w, u));
    const a = h.arm;
    if (replaces && !(a && a.t === t && a.row === row && nowMs() - a.ms < COPY_CONFIRM_MS)) {
        h.arm = { t, row, ms: nowMs() };
        S.screenDirty = true;
        return;
    }
    h.arm = null;
    link(t, row);
}

export function copyArmed(h) {
    return !!(h && h.arm && nowMs() - h.arm.ms < COPY_CONFIRM_MS);
}

/* A take-out asked about, waiting for its second tap. */
export function outArmed(h) {
    return !!(h && h.out && nowMs() - h.out.ms < COPY_CONFIRM_MS);
}

export function link(t, row) {
    const h = S.songHeld, start = h.pos;
    h.used = true;
    if (start >= SONG_MAX_STEPS) { showActionPopup('CAN NOT ASSIGN', 'PAST THE END'); return; }
    const undo = [];
    for (let u = 0; u < 8; u++)
        if ((t < 0 || u === t) && trackClipHasContent(u, row)) { undo.push([u, row, h.assigned[u]]); h.assigned[u] = row; }
    const flight = { hold: h, undo };
    if (t < 0) linkWrite('song_link_row', start + ' ' + row, flight);
    else linkWrite('song_link', start + ' ' + t + ' ' + row, flight);
    h.linked = true;
    S.screenDirty = true;
}

/* Track t out of the held step's region (Josh, 2026-12-02: tap the clip it
 * has again): song_out "pos t" — the engine finds the region and its span,
 * the track is silent there and a unique copy's row is freed; a region left
 * with no track goes (an empty one made so stays), and the hold is then a new
 * one at its start, so the clip tapped back goes where it was. While any link
 * or edit is unanswered the screen may be a link behind: tap again. */
export function takeOut(t) {
    const h = S.songHeld, i = holdRegion(h);
    h.used = true;
    if (i < 0) return;
    if (editPending() || linkInFlight || linkQ.length) { showActionPopup('CAN NOT TAKE OUT', 'TAP AGAIN'); return; }
    const w = S.song.sr[i], name = regionLabel(w, i);
    /* what loses work asks first (Josh, 2026-12-03): a unique region's track
     * (its own copy goes) and a region's last track (the region goes) — a
     * second tap of the same pad within COPY_CONFIRM_MS, the screen saying so */
    const last = !(w.tracks & ~(1 << t)) && !(w.flags & SR_KEEP);
    if ((isUnique(w) || last) && !(outArmed(h) && h.out.t === t)) {
        h.out = { t, ms: nowMs(), last };
        S.screenDirty = true;
        return;
    }
    h.out = null;
    const was = { rs: h.rs, pos: h.pos, isNew: h.isNew, linked: h.linked };
    w.tracks &= ~(1 << t);
    w.slot[t] = -1;
    if (h.assigned[t] >= 0) h.assigned[t] = -1;
    const gone = !w.tracks && !(w.flags & SR_KEEP);
    if (gone) {
        S.song.sr.splice(i, 1); mirrorLen();
        h.rs = -1; h.pos = w.start; h.isNew = true; h.linked = false;   /* (a new hold: a step tap makes it empty, a clip remakes it) */
    }
    /* refused (rare: nothing is split): the song is read again; the hold
     * gets its place back */
    const refused = () => { if (S.songHeld === h) { h.rs = was.rs; h.pos = was.pos; h.isNew = was.isNew; h.linked = was.linked; } };
    linkWrite('song_out', w.start + ' ' + t, { edit: 'CAN NOT TAKE OUT', refused });
    showActionPopup('T' + (t + 1) + ' TAKEN OUT', gone ? name + ' DELETED' : 'OF ' + name);
    S.screenDirty = true;
}

/* The song loop set to [lo, hi) and on: the engine told, the mirror ahead
 * of it, the span said. */
export function setLoop(lo, hi) {
    const m = S.song;
    if (songSqWaits('CAN NOT LOOP')) return;
    hi = Math.min(hi, SONG_MAX_STEPS);       /* (a zoomed last step runs past bar 999: the engine takes no loop past it) */
    songWrite('song_loop', lo + ' ' + hi);
    if (!m.loopOn) songWrite('song_loop_on', '1');
    m.loopSet = m.loopOn = true; m.loopA = lo; m.loopB = hi;
    showActionPopup('SONG LOOP', spanText(lo, hi));
    invalidateLEDCache();
}

/* Loop let go after one step tapped and no second: that step alone. */
export function loopOneStep(l) {
    if (!l.fired) setLoop(l.a[0], l.a[1]);
}

export function doClear() {
    if (songSqWaits('CAN NOT CLEAR SONG')) return;
    /* edits still queued name regions of the song being cleared: they go
     * (one already sent is answered after the clear: the engine's answer
     * counter runs on across it) */
    songDropQueue();
    songWrite('song_clear', '');
    /* Clear Song is not undoable (it asks first): a song step on the Undo
     * button goes with the song it would have put back */
    if (S.undoJs && S.undoJs.kind === 'song') { S.undoJs = null; S.undoAvailable = false; }
    if (S.redoJs && S.redoJs.kind === 'song') { S.redoJs = null; S.redoAvailable = false; }
    const rev = S.song.rev;
    S.song = songEmptyMirror();
    S.song.rev = rev;
    S.songPage = 0;
    showActionPopup('SONG', 'CLEARED');
}
