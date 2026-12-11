/* ui_song_clipedit.mjs — the region clip editor (Edit region clips): a
 * region's clip for the active track, opened in Track View, the engine
 * keeping the track on it; the linked-clip prompt, a track change, a side
 * button's switch to a Session clip, and the way out. (ui_song.mjs is the
 * front.) */
import { S } from './ui_state.mjs';
import { clipLetter } from './ui_constants.mjs';
import { MoveBack } from '/data/UserData/schwung/shared/constants.mjs';
import { showActionPopup } from './ui_persistence.mjs';
import { forceRedraw } from './ui_leds.mjs';
import { drawKitPrompt } from './ui_movy.mjs';
import { dget, refreshPerClipBankParams } from './ui_dsp_bridge.mjs';
import { disarmRecord } from './ui_record.mjs';
import { _switchActiveTrack } from './ui_editops.mjs';
import { doUnique } from './ui_song_edit.mjs';
import { songResetHolds, songReturn } from './ui_song_input.mjs';
import { repaint } from './ui_song_leds.mjs';
import { SESSION_ROWS, isUnique, regionLabel, sideRow, songReread, trackHas } from './ui_song_model.mjs';
import { editBusy, editPending, linkWrite, lockCard, lockOf } from './ui_song_queue.mjs';
import { songSqWaits } from './ui_song_sq.mjs';

/* ---- the region clip editor ------------------------------------------------
 * Edit region clips (Josh, 2026-12-01): the region menu's first row opens the
 * selected track's clip in that region in Track View — the Session clip a
 * linked region plays (after asking: it is the same clip everywhere it is
 * linked, or Make unique first), or the region's own copy. Play there plays
 * the region on a loop, always from its start (the engine's song_aud loop,
 * in place of the song loop, which is kept); started while the song plays it
 * jumps there. Another track: its clip in the same region. Back (Track View
 * with nothing open over it), or Shift + Note/Session, returns to the song
 * screen, still playing if it was; Note/Session goes to Session View as everywhere. Record
 * there overdubs (Track View's own: count-in or punch-in). The
 * engine keeps the track on that clip while the editor is open (song_edit),
 * also after a stop, when the song otherwise hands it back. */
const EDIT_SYNC_POLLS = 8;               /* polls the UI reads the track's clip after a change */

export function openClipEd(i) {
    const w = S.song.sr[i], t = S.activeTrack, name = regionLabel(w, i);
    /* a region an edit just made or moved is the engine's answer away from
     * having its id: not opened blind (tap again once it is in) */
    if (editPending() || !(w.id > 0)) { showActionPopup('CAN NOT EDIT', 'TAP AGAIN'); return; }
    if (!trackHas(w, t)) {
        /* a unique region: the track gets an empty clip of its own there, as
         * long as the region, and the editor opens on it (Josh, 2026-12-02:
         * an empty region filled from here) — not an Audio track's, which
         * Record never fills */
        if (blankable(w, t)) { blankClip(w, name, t); return; }
        showActionPopup('NO CLIP IN REGION');
        return;
    }
    if (!isUnique(w) && w.slot[t] >= 0) {
        /* (Make unique waits for the transport, as in the menu) */
        S.songDlg = { kind: 'editlink', sel: 0, start: w.start, name, t, n: S.playing ? 1 : 2 };
        return;
    }
    clipEdEnter(w, name, t);
}

/* A track with no clip in unique region w gets an empty one of its own
 * there — not an Audio track or a Slicer, whose clips Record never fills. */
function blankable(w, t) {
    return isUnique(w) && S.trackPadMode[t] !== 3 && S.trackPadMode[t] !== 4;
}
/* Track t's empty clip in unique region w (song_blank), then the editor on it. */
function blankClip(w, name, t) {
    const id = w.id;
    const then = () => {
        const v = S.song.sr.find((x) => x.id === id);
        if (!v) return;
        v.tracks |= 1 << t; v.slot[t] = -1;
        songReread();                            /* (read the song again) */
        const e = S.songClipEd;
        if (e) {
            /* made from inside the editor (a track change): the editor goes
             * onto it, if it is still on this region and this track */
            if (e.id === id && e.t === t && !S.sessionView) { clipEdOpenTrack(e, t); e.sync = EDIT_SYNC_POLLS; }
            return;
        }
        if (!S.songView || S.activeTrack !== t) return;   /* (left meanwhile) */
        clipEdEnter(v, name, t);
    };
    S.song.jseq = -1;                            /* (a fresh answer count: as the editor's switch) */
    linkWrite('song_blank', w.start + ' ' + t,
              { edit: 'CAN NOT EDIT', then, lock: lockOf('NEW CLIP', 'T' + (t + 1) + ' NEW CLIP', 'CAN NOT EDIT', 'IN REGION ' + name) });
    lockCard();
}

/* The prompt's answer, for the track it asked about. */
export function clipEdChoose(g) {
    const i = S.song.sr.findIndex((x) => x.start === g.start);
    if (i < 0) { showActionPopup('CAN NOT EDIT', 'REGION MOVED'); return; }
    const w = S.song.sr[i];
    if (!(w.id > 0) || !trackHas(w, g.t)) { showActionPopup('CAN NOT EDIT', 'REGION CHANGED'); return; }
    if (g.sel === 0) { clipEdEnter(w, g.name, g.t); return; }
    if (S.playing) { showActionPopup('CAN NOT MAKE UNIQUE', 'TRANSPORT RUNNING'); return; }
    const id = w.id;
    doUnique(i, () => {
        const v = S.song.sr.find((x) => x.id === id);
        if (v) clipEdEnter(v, g.name, g.t);
    });
}

function clipEdEnter(w, name, t) {
    if (songSqWaits('CAN NOT EDIT')) return;
    songResetHolds();
    S.songClipEd = { id: w.id, start: w.start, len: w.len, t, name, sync: EDIT_SYNC_POLLS, was: S.playing, page: false,
                     ok: [t],            /* tracks whose linked clip was agreed to (the prompt) */
                     rev: -1 };          /* the regions' revision it follows from (ui_song_poll clipEdRev) */
    S.songView = false;
    S.sessionView = false;
    host_module_set_param('song_aud', w.start + ' ' + (w.start + w.len));
    host_module_set_param('song_edit', t + ' ' + w.id);
    if (S.playing) host_module_set_param('song_play', String(w.start));   /* it always jumps */
    showActionPopup('EDIT ' + name, 'T' + (t + 1) + (isUnique(w) ? '' : ' LINKED'));
    repaint();
}

export function songClipEdUp() { return !!S.songClipEd; }

/* Bake, Print and Resample take Session clips only: on a unique region's own
 * copy (the editor's clip, a row past the Session's) the engine does nothing,
 * so the Sample menu's Bake clip... and Resample clip... say so instead.
 * true: refused. */
export function songCopyRefused(verb) {
    if (S.sessionView || !(S.trackActiveClip[S.activeTrack] >= SESSION_ROWS)) return false;
    showActionPopup('CAN NOT ' + verb, 'IN A UNIQUE REGION');
    return true;
}

/* The editor's region, live (an edit elsewhere can renumber it), and its index. */
function clipEdRegion() {
    const e = S.songClipEd;
    if (!e) return null;
    const i = S.song.sr.findIndex((x) => x.id === e.id);
    return i < 0 ? null : { w: S.song.sr[i], i };
}

/* The editor's header names the region in place of the instrument (Josh,
 * 2026-12-02): U2 for a region with its own copies, S1 LINKED for a linked
 * one. null outside the editor. */
export function songClipEdLabel() {
    const e = S.songClipEd;
    if (!e || S.sessionView) return null;
    const r = clipEdRegion();
    if (!r) return e.name;
    return regionLabel(r.w, r.i) + (isUnique(r.w) ? '' : ' LINKED');
}

/* The editor's track row: what track t plays in the region — its Session
 * clip's letter when linked, the region's letter (U) for a
 * copy of its own, '' for no clip there. null outside the editor. */
export function songClipEdTrackMark(t) {
    if (!S.songClipEd || S.sessionView) return null;
    const r = clipEdRegion();
    if (!r || !trackHas(r.w, t)) return '';
    const slot = r.w.slot[t];
    if (slot >= 0) return clipLetter(slot);
    return 'U';
}

/* The region clip editor on a unique region: the side buttons (Session clips
 * to switch to) are dark — it takes none once it is made. */
export function songClipEdSidesOff() {
    const e = S.songClipEd;
    return !!(e && !S.sessionView && isUnique(S.song.sr.find((x) => x.id === e.id)));
}

/* Out of the editor: the engine lets go. Playing, it keeps playing (Josh,
 * 2026-12-03): the region's loop ends and the song plays on from where it
 * is; the tracks the editor moved go back at the song's own stop. Back to
 * the song screen when `toSong`; the caller puts any other view up. */
export function songClipEdExit(toSong) {
    const e = S.songClipEd;
    if (!e) return;
    S.songClipEd = null;
    if (S.songDlg && S.songDlg.inEd) S.songDlg = null;
    disarmRecord();                        /* a take (or its count-in) was the editor's */
    host_module_set_param('song_edit', e.t + ' 0');
    host_module_set_param('song_aud', '-1');
    if (toSong) songReturn();
    repaint();
}

/* Play in the editor: the region from its start, looping (Shift or Loop +
 * Play while it plays: from its start again). Playing, a plain press is the
 * ordinary Stop. Returns true when it took the press. */
export function songClipEdPlay() {
    const e = S.songClipEd;
    if (!e || S.sessionView) return false;
    if (S.playing && !S.shiftHeld && !S.loopHeld) return false;
    host_module_set_param('song_play', String(e.start));
    return true;
}

/* Every poll, in every view: a track change opens that track's clip in the
 * region; after a change (or a stop) the clip the engine put the track on is
 * read for a few polls — stopped, nothing else reads it. */
export function clipEdPoll() {
    const e = S.songClipEd;
    if (!e) return;
    /* the view moved to Session (Note/Session, tapped or held): it is over */
    if (S.sessionView) { songClipEdExit(false); return; }
    if (S.songDlg) return;                 /* (the linked prompt answers first) */
    if (S.activeTrack !== e.t) {
        const prev = e.t, t = S.activeTrack;
        e.t = t;
        const w = S.song.sr.find((x) => x.id === e.id);
        if (!trackHas(w, t)) {
            /* a unique region: an empty clip of its own, as on opening the
             * editor (Josh, 2026-12-03: "empty clip to match"); not Audio */
            if (blankable(w, t)) blankClip(w, e.name, t);
            else showActionPopup('NO CLIP IN REGION');
        } else if (!isUnique(w) && w.slot[t] >= 0 && e.ok.indexOf(t) < 0) {
            /* a linked clip is the Session clip everywhere it is linked: asked,
             * as on opening (only Edit linked clip here — Make unique waits
             * for the song screen); Back goes back to the track before */
            S.songDlg = { kind: 'editlink', sel: 0, start: w.start, name: e.name, t, n: 1, inEd: true, prev };
            S.screenDirty = true;
            forceRedraw();
            return;
        } else clipEdOpenTrack(e, t);
        e.sync = EDIT_SYNC_POLLS;
    }
    if (S.playing !== e.was) { e.was = S.playing; if (!S.playing) e.sync = EDIT_SYNC_POLLS; }
    if (S.playing || e.sync <= 0) return;
    e.sync--;
    /* the engine's clip on t, from this poll's snapshot: it rides the same
     * prefetch as song_ms, whose poll runs this, so it costs no read */
    const t = e.t, snap = dget('state_snapshot'), f = snap ? String(snap).split(' ') : null;
    const v = f && f.length >= 53 ? f[9 + t] : null;
    if (v === null || v === undefined || v === '') return;
    const c = parseInt(v, 10) | 0;
    if (c === S.trackActiveClip[t]) return;
    S.trackActiveClip[t] = c;
    S.lastDspActiveClip[t] = c;
    refreshPerClipBankParams(t);
    if (S.trackPadMode[t] === 1) { S.pendingDrumResync = 2; S.pendingDrumResyncTrack = t; S.trackCurrentPage[t] = 0; }
    else e.page = true;                  /* the page its loop starts on, once that is read */
    forceRedraw();
}

/* The regions changed while the editor is open (songPollJobs): an edit that
 * landed late (one the song screen gave up waiting for) rewrote its region.
 * The editor names its region by id, so it follows it: the region's span
 * (a Split shortens it) becomes the editor's loop, and the clip the engine
 * moved the track onto (a Make unique's or a Split's new copy) is read back.
 * Its region gone, the engine has closed the editor; so does the screen,
 * back to the song. */
export function clipEdFollow() {
    const e = S.songClipEd;
    if (!e) return;
    const i = S.song.sr.findIndex((x) => x.id === e.id);
    if (i < 0) {
        songClipEdExit(true);
        showActionPopup('EDIT ' + e.name, 'REGION CHANGED');
        return;
    }
    const w = S.song.sr[i];
    e.name = regionLabel(w, i);
    if (w.start !== e.start || w.len !== e.len) {
        e.start = w.start; e.len = w.len;
        host_module_set_param('song_aud', w.start + ' ' + (w.start + w.len));
    }
    e.sync = EDIT_SYNC_POLLS;
    S.screenDirty = true;
    repaint();
}

/* The editor onto track t's clip in its region; a take armed on t is armed
 * again after it, so the engine (which refuses a linked clip until it knows
 * the editor is on it) takes it. */
function clipEdOpenTrack(e, t) {
    host_module_set_param('song_edit', t + ' ' + e.id);
    if (S.recordArmed && S.recordArmedTrack === t && !S.recordCountingIn) host_module_set_param('t' + t + '_recording', '1');
}

/* The linked prompt over the editor, answered. */
export function clipEdLinkAnswer(g, yes) {
    const e = S.songClipEd;
    if (!e) return;
    if (yes) { e.ok.push(g.t); clipEdOpenTrack(e, g.t); e.sync = EDIT_SYNC_POLLS; return; }
    /* not agreed: back to the track before */
    e.t = g.prev;
    if (S.activeTrack !== g.prev) _switchActiveTrack(g.prev);
    repaint();
}

export function clipEdPage() {
    const e = S.songClipEd;
    if (!e || !e.page) return;
    e.page = false;
    const t = e.t, c = S.trackActiveClip[t];
    S.trackCurrentPage[t] = Math.floor((S.clipLoopStart[t][c] | 0) / 16);
}

/* A side button in the editor (Josh, 2026-12-02): the track's clip in this
 * region becomes Session clip `row` — the song screen's held step + pad, from
 * inside the region — but only once asked: the first press puts up what the
 * switch means (the clip is shared with Session), the same button again
 * switches, Back cancels, another side button asks about its clip instead
 * ("the safest most consistent thing"). Linked regions only: a unique region
 * takes no Session clip. The editor then edits what the region now plays; it
 * is the clip asked for, so it is not asked about again.
 * Returns true when it took the press. */
export function songClipEdAssign(row) {
    const e = S.songClipEd;
    if (!e || S.sessionView) return false;
    const t = e.t, w = S.song.sr.find((x) => x.id === e.id);
    /* a unique region takes no Session clip once it is made (Josh,
     * 2026-12-02): its buttons are dark and do nothing (songClipEdSidesOff) */
    if (isUnique(w)) return true;
    if (S.songDlg) return true;                    /* (the prompt first) */
    if (editBusy('CAN NOT SWITCH')) return true;   /* (one edit at a time) */
    /* (a take, or its count-in, is on the clip it has) */
    if (S.recordArmed || S.recordCountingIn) { showActionPopup('NOT WHILE RECORDING'); return true; }
    if (!w) { showActionPopup('REGION CHANGED'); return true; }
    if (trackHas(w, t) && w.slot[t] === row) return true;   /* (the clip it has: nothing to do) */
    /* an empty clip too: the region's length is fixed, so it is one to fill here */
    S.songDlg = { kind: 'assign', inEd: true, t, row, id: e.id };
    repaint();
    return true;
}

/* The switch prompt's input: the same side button switches, another asks
 * about its own clip, Back cancels; the rest waits under it. */
export function assignCC(g, d1, d2) {
    if (d1 === MoveBack) {
        if (d2 === 0) { S.songDlg = null; repaint(); }
        return true;
    }
    if (d1 >= 40 && d1 <= 43 && d2 > 0) {
        S.songDlg = null;
        repaint();
        if (S.sessionView) return true;          /* (Session View: these are scene buttons there) */
        /* a press with a modifier held is not an answer: it cancels */
        if (S.deleteHeld || S.copyHeld || S.captureHeld || S.muteHeld || S.loopHeld) return true;
        if (S.shiftHeld && (d1 === 40 || d1 === 43)) {   /* Shift + top or bottom: the rows scroll, as in Track View */
            const nr = d1 === 43 ? S.sceneRow - 1 : S.sceneRow + 1;
            if (nr >= 0 && nr <= SESSION_ROWS - 4) S.sceneRow = nr;
            return true;
        }
        const row = sideRow(d1);
        if (row === g.row) assignDo(g);
        else songClipEdAssign(row);
    }
    return true;
}

function assignDo(g) {
    const e = S.songClipEd;
    if (!e || e.id !== g.id || e.t !== g.t) return;
    const t = g.t, row = g.row, id = g.id, L = clipLetter(row);
    if (!S.song.sr.some((x) => x.id === id)) { showActionPopup('REGION CHANGED'); return; }
    const then = () => {
        const v = S.song.sr.find((x) => x.id === id);
        if (v) { v.tracks |= 1 << t; v.slot[t] = row; }
        songReread();                            /* (read the song again) */
        const d = S.songClipEd;
        if (!d || d.id !== id || d.t !== t) return;   /* (left it, or another track, meanwhile) */
        if (d.ok.indexOf(t) < 0) d.ok.push(t);
        clipEdOpenTrack(d, t);
        d.sync = EDIT_SYNC_POLLS;
        repaint();
    };
    /* the editor does not read the song while nothing is asked: the answer
     * count it last saw may be old, and a move it missed would pass for this
     * edit's answer — read afresh first (songFlush waits for it) */
    S.song.jseq = -1;
    linkWrite('song_link', e.start + ' ' + t + ' ' + row + ' 1',      /* (1: an empty clip is linked too) */
              { edit: 'CAN NOT SWITCH', then,
                lock: lockOf('SWITCHING', 'T' + (t + 1) + ' -> CLIP ' + L, 'CAN NOT SWITCH', 'IN REGION ' + e.name) });
    lockCard();
}

/* The switch prompt: the header says what changes, the body what it means. */
export function drawAssignDialog(g) {
    drawKitPrompt('T' + (g.t + 1) + ' -> CLIP ' + clipLetter(g.row), ['SHARED WITH SESSION', 'PRESS AGAIN TO SWITCH'], [['BACK', 'OUT']]);
}

/* The side button the prompt is about blinks. */
export function songAssignRow() {
    const g = S.songDlg;
    return S.songClipEd && !S.sessionView && g && g.kind === 'assign' ? g.row : -1;
}
