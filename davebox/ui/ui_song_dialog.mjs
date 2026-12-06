/* ui_song_dialog.mjs — the song's one dialog, S.songDlg: the song menu and
 * its confirms, and a region edit's (insert, delete gap, paste, linked clip,
 * the editor's switch) — what it draws and the controls it takes. It shows in
 * the song, over the region clip editor, and, marked `anyView`, in any view
 * (songDlgShown). (ui_song.mjs is the front.) */
import { S } from './ui_state.mjs';
import { MoveLoop, MoveMainButton, MoveMainKnob, MoveNoteSession } from './ui_constants.mjs';
import { MoveBack, MoveCopy, MoveDelete, MoveMute,
         MoveShift } from '/data/UserData/schwung/shared/constants.mjs';
import { decodeDelta } from '/data/UserData/schwung/shared/input_filter.mjs';
import { showActionPopup } from './ui_persistence.mjs';
import { MV_FOOTER_Y, drawKitHeader, drawKitHintRow, drawKitList, drawKitPrompt } from './ui_movy.mjs';
import { drawSongConfirm } from './ui_dialogs.mjs';
import { seqFollowOn, setSeqFollowOn } from './ui_prefs.mjs';
import { assignCC, clipEdChoose, clipEdLinkAnswer, drawAssignDialog } from './ui_song_clipedit.mjs';
import { deleteRegion, doClear, doInsert, doPaste, flattenRefused, flattenSong } from './ui_song_edit.mjs';
import { repaint } from './ui_song_leds.mjs';
import { ZOOM_UNITS, posText, songLenText, songTitle } from './ui_song_model.mjs';
import { editPending } from './ui_song_queue.mjs';
import { songSqStart } from './ui_song_sq.mjs';

/* ---- the screens ---------------------------------------------------------- */

export function songModalUp() {
    return !!S.songDlg;
}

/* The dialog is on the screen: in the song, over the region clip editor, or
 * — one marked `anyView` — wherever the user is. */
export function songDlgShown() {
    const g = S.songDlg;
    return !!g && (S.songView || S.songClipEd || !!g.anyView);
}

/* An `anyView` dialog outside the song takes the controls a song dialog
 * takes (dlgCC); a pad or step pressed under it is swallowed, and every
 * release goes on (nothing is left held). True: taken. */
export function songAnyViewInput(status, d1, d2) {
    const g = S.songDlg;
    if (!g || !g.anyView || S.songView || S.songClipEd) return false;
    const k = status & 0xF0;
    if (k === 0xB0) return dlgCC(d1, d2);
    const padOrStep = (d1 >= 68 && d1 <= 99) || (d1 >= 16 && d1 <= 31);
    return padOrStep && ((k === 0x90 && d2 > 0) || k === 0xA0);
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
    const g = S.songDlg;
    if (g.kind === 'confirm') { drawSongConfirm(g.title, g.lines, g.sel); return; }
    clear_screen();
    if (g.kind === 'menu') {
        drawKitHeader(songTitle('SONG MENU'));
        drawKitList(songMenuRows(), g.sel, {});
        return;
    }
    drawEditDialog(g);
}

function drawEditDialog(g) {
    if (g.kind === 'assign') { drawAssignDialog(g); return; }
    if (g.kind === 'sqrec') {
        drawKitHeader('RECORD CLIPS TO SONG?', false);
        drawKitList([{ label: 'Layer', hdr: true }, { label: 'Overwrite', hdr: true }], g.sel, {});
        drawKitHintRow(MV_FOOTER_Y, [['CLICK', 'RECORD'], ['BACK', 'CANCEL']]);
        return;
    }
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
    if (g.kind === 'menu') return menuCC(g, d1, d2);
    if (g.kind === 'confirm') return confirmCC(g, d1, d2);
    if (g.kind === 'assign') return assignCC(g, d1, d2);
    if (d1 === MoveBack) {
        if (d2 === 0) { S.songDlg = null; repaint(); if (g.inEd) clipEdLinkAnswer(g, false); }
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
        else if (g.kind === 'sqrec') songSqStart(g.sel);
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
        repaint();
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

/* The song menu: the jog stops at either end. */
function menuCC(m, d1, d2) {
    if (d1 === MoveBack) {
        if (d2 === 0) { S.songDlg = null; S.screenDirty = true; }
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
        S.songDlg = null;
        if (row === 'flatten') {
            if (flattenRefused()) { S.screenDirty = true; return true; }
            S.songDlg = { kind: 'confirm', what: 'flatten', sel: 1, title: 'FLATTEN SONG',
                          lines: ['Join every region into one.', 'Scenes and clips stay.'] };
        } else
            S.songDlg = { kind: 'confirm', what: 'clear', sel: 1, title: 'CLEAR SONG',
                          lines: ['Remove every region.', 'Scenes and clips stay.'] };
        S.screenDirty = true;
    }
    return true;
}

/* Yes / No: any turn of the jog flips it. */
function confirmCC(c, d1, d2) {
    if (d1 === MoveMainKnob) {
        if (decodeDelta(d2) !== 0) { c.sel = c.sel === 0 ? 1 : 0; S.screenDirty = true; }
        return true;
    }
    if (d1 === MoveBack) { if (d2 === 0) { S.songDlg = null; S.screenDirty = true; } return true; }
    if (d1 === MoveMainButton && d2 === 127) {
        S.songDlg = null;
        if (c.sel === 0 && c.what === 'clear') doClear();
        if (c.sel === 0 && c.what === 'flatten') flattenSong();
        repaint();
    }
    return true;
}
