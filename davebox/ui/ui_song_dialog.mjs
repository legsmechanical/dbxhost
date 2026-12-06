/* ui_song_dialog.mjs — the song's dialogs: a region edit's (insert,
 * delete gap, paste, linked clip, the editor's switch), the song menu and its
 * confirms — what they draw and the controls they take. (ui_song.mjs is the
 * front.) */
import { S } from './ui_state.mjs';
import { MoveLoop, MoveMainButton, MoveMainKnob, MoveNoteSession } from './ui_constants.mjs';
import { MoveBack, MoveCopy, MoveDelete, MoveMute,
         MoveShift } from '/data/UserData/schwung/shared/constants.mjs';
import { decodeDelta } from '/data/UserData/schwung/shared/input_filter.mjs';
import { showActionPopup } from './ui_persistence.mjs';
import { forceRedraw, invalidateLEDCache } from './ui_leds.mjs';
import { MV_FOOTER_Y, drawKitHeader, drawKitHintRow, drawKitList, drawKitPrompt } from './ui_movy.mjs';
import { drawSongConfirm } from './ui_dialogs.mjs';
import { seqFollowOn, setSeqFollowOn } from './ui_prefs.mjs';
import { assignCC, clipEdChoose, clipEdLinkAnswer, drawAssignDialog } from './ui_song_clipedit.mjs';
import { deleteRegion, doClear, doInsert, doPaste, edited, flattenSong } from './ui_song_edit.mjs';
import { ZOOM_UNITS, isUnique, posText, songLenText, songTitle } from './ui_song_model.mjs';
import { editPending } from './ui_song_queue.mjs';

/* ---- the screens ---------------------------------------------------------- */

export function songModalUp() {
    return !!(S.songMenu || S.songConfirm || S.songDlg);
}

/* A jog click the song world takes (the bank map must not arm on it): a
 * menu or dialog, or anything while a step or Loop is held (the held
 * region's menu takes it; otherwise it is swallowed, see songOnCC). */
export function songOwnsClick() {
    return songModalUp() || !!(S.songView && (S.songHeld || S.songLoopHold));
}

const MENU_MAIN = ['follow', 'flatten', 'clear'];

function songMenuRows() {
    return [{ label: 'Follow', hdr: true, value: seqFollowOn() ? 'On' : 'Off' },
            { label: 'Flatten Song...', hdr: true },          /* (both ask first: "...") */
            { label: 'Clear Song...', hdr: true }];
}

export function drawSongModal() {
    if (S.songDlg) { drawEditDialog(S.songDlg); return; }
    if (S.songConfirm) {
        const c = S.songConfirm;
        drawSongConfirm(c.title, c.lines, c.sel);
        return;
    }
    clear_screen();
    drawKitHeader(songTitle('SONG MENU'));
    drawKitList(songMenuRows(), S.songMenu.sel, {});
}

function drawEditDialog(g) {
    clear_screen();
    if (g.kind === 'assign') { drawAssignDialog(g); return; }
    if (g.kind === 'insert') {
        drawKitPrompt('INSERT AT ' + posText(g.at), [songLenText(g.n), 'JOG: ' + ZOOM_UNITS[g.z] + ' STEPS'],
                      [['CLICK', 'INSERT'], ['BACK', 'CANCEL']]);
        return;
    }
    if (g.kind === 'paste') {
        drawKitHeader('PASTE ' + g.name + ' AT ' + posText(g.at), false);
        drawKitList([{ label: 'Overwrite', hdr: true }, { label: 'Extend', hdr: true, value: 'RIPPLE' }], g.sel, {});
        drawKitHintRow(MV_FOOTER_Y, [['CLICK', 'OK'], ['BACK', 'CANCEL']]);
        return;
    }
    if (g.kind === 'editlink') {
        drawKitHeader('T' + (g.t + 1) + ' CLIP IS LINKED', false);
        const rows = [{ label: 'Edit linked clip', hdr: true }, { label: 'Make unique first', hdr: true }];
        drawKitList(rows.slice(0, g.n), g.sel, {});
        drawKitHintRow(MV_FOOTER_Y, [['CLICK', 'OK'], ['BACK', 'CANCEL']]);
        return;
    }
    drawKitHeader('DELETE ' + g.name, false);
    drawKitList([{ label: 'Close the gap', hdr: true, value: 'RIPPLE' }, { label: 'Leave the gap', hdr: true }], g.sel, {});
    drawKitHintRow(MV_FOOTER_Y, [['CLICK', 'OK'], ['BACK', 'CANCEL']]);
}

export function dlgCC(d1, d2) {
    if (passesDialog(d1)) return false;
    /* over the editor Loop is Track View's: its release must reach it, or
     * Loop stays held under the prompt (and after it) */
    if (S.songClipEd && d1 === MoveLoop && d2 === 0) return false;
    if (dialogLoop(d1, d2)) return true;
    const g = S.songDlg;
    if (g.kind === 'assign') return assignCC(g, d1, d2);
    if (d1 === MoveBack) {
        if (d2 === 0) { S.songDlg = null; edited(); if (g.inEd) clipEdLinkAnswer(g, false); }
        return true;
    }
    if (d1 === MoveMainKnob) {
        const d = decodeDelta(d2);
        if (!d) return true;
        if (g.kind === 'insert') g.n = Math.max(g.z, Math.min(g.cap, g.n + d * g.z));
        else g.sel = Math.max(0, Math.min((g.n || 2) - 1, g.sel + (d > 0 ? 1 : -1)));
        S.screenDirty = true;
        return true;
    }
    if (d1 === MoveMainButton && d2 === 127) {
        /* (behind an unanswered edit: the dialog stays, click again) */
        if (g.kind === 'insert' && editPending()) { showActionPopup('CAN NOT INSERT', 'CLICK AGAIN'); return true; }
        S.songDlg = null;
        if (g.kind === 'insert') doInsert(g);
        else if (g.kind === 'paste') doPaste(g, g.sel);
        else if (g.kind === 'editlink' && g.inEd) clipEdLinkAnswer(g, true);
        else if (g.kind === 'editlink') clipEdChoose(g);
        else {
            /* the region as the song holds it now (an earlier edit may have
             * been refused and the song read again), never as it was when
             * the prompt opened */
            const w = S.song.sr.find((x) => x.start === g.start);
            if (!w) showActionPopup('NOT DELETED', 'REGION MOVED');
            else {
                deleteRegion(w.start, w.len, g.sel === 0);
                showActionPopup('DELETED', g.sel === 0 ? 'GAP CLOSED' : g.name);
            }
        }
        edited();
    }
    return true;
}

/* Modifiers keep their held state under a dialog (a swallowed release would
 * leave Delete stuck down), and Note/Session is the escape. */
function passesDialog(d1) {
    return d1 === MoveShift || d1 === MoveDelete || d1 === MoveCopy || d1 === MoveMute || d1 === MoveNoteSession;
}

/* Loop let go under a dialog: no loop hold outlives it. */
function dialogLoop(d1, d2) {
    if (d1 !== MoveLoop) return false;
    if (d2 === 0) S.songLoopHold = null;
    return true;
}

export function menuCC(d1, d2) {
    if (passesDialog(d1)) return false;
    if (dialogLoop(d1, d2)) return true;
    const m = S.songMenu;
    if (d1 === MoveBack) {
        if (d2 === 0) { S.songMenu = false; S.screenDirty = true; }
        return true;
    }
    if (d1 === MoveMainKnob) {
        const d = decodeDelta(d2), n = songMenuRows().length;
        if (d) { m.sel = Math.max(0, Math.min(n - 1, m.sel + (d > 0 ? 1 : -1))); S.screenDirty = true; }
        return true;
    }
    if (d1 === MoveMainButton && d2 === 127) {
        const row = MENU_MAIN[m.sel];
        /* the shared Seq Follow switch, as [<] / [>] + [Play] toggles it */
        if (row === 'follow') { setSeqFollowOn(!seqFollowOn()); S.followPaused = false; S.screenDirty = true; return true; }
        S.songMenu = false;
        if (row === 'flatten') {
            const sr = S.song.sr;
            if (S.playing) { showActionPopup('CAN NOT FLATTEN', 'TRANSPORT RUNNING'); S.screenDirty = true; return true; }
            if (!sr.length) { showActionPopup('FLATTEN SONG', 'THE SONG IS EMPTY'); S.screenDirty = true; return true; }
            if (sr.length === 1 && isUnique(sr[0])) { showActionPopup('FLATTEN SONG', 'ALREADY ONE REGION'); S.screenDirty = true; return true; }
            S.songConfirm = { kind: 'flatten', sel: 1, title: 'FLATTEN SONG',
                              lines: ['Join every region into one.', 'Scenes and clips stay.'] };
        } else
            S.songConfirm = { kind: 'clear', sel: 1, title: 'CLEAR SONG',
                              lines: ['Remove every region.', 'Scenes and clips stay.'] };
        S.screenDirty = true;
    }
    return true;
}

export function confirmCC(d1, d2) {
    if (passesDialog(d1)) return false;
    if (dialogLoop(d1, d2)) return true;
    const c = S.songConfirm;
    if (d1 === MoveMainKnob) {
        if (decodeDelta(d2) !== 0) { c.sel = c.sel === 0 ? 1 : 0; S.screenDirty = true; }
        return true;
    }
    if (d1 === MoveBack) { if (d2 === 0) { S.songConfirm = null; S.screenDirty = true; } return true; }
    if (d1 === MoveMainButton && d2 === 127) {
        S.songConfirm = null;
        if (c.sel === 0 && c.kind === 'clear') doClear();
        if (c.sel === 0 && c.kind === 'flatten') flattenSong();
        invalidateLEDCache();
        forceRedraw();
    }
    return true;
}
