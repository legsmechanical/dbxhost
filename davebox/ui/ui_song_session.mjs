/* ui_song_session.mjs — Session edits of clips the song plays: a Delete,
 * a paste over one or a cut of one to another track asks first, the same
 * gesture again within COPY_CONFIRM_MS does it. (ui_song.mjs is the front.) */
import { S } from './ui_state.mjs';
import { nowMs } from './ui_clock.mjs';
import { dspAnswer } from './ui_audio.mjs';
import { showActionPopup } from './ui_persistence.mjs';
import { COPY_CONFIRM_MS, isUnique, parseSongRegions } from './ui_song_model.mjs';

/* ---- Session edits of clips the song plays --------------------------------
 * (Josh, 2026-12-03) A clip a linked region plays is the region's music: a
 * Delete, a Shift + Delete, a paste over it, or a cut of it to another track
 * asks first (IN SONG: 3 REGIONS, TAP AGAIN TO CLEAR), and the same gesture
 * on the same clips again within COPY_CONFIRM_MS does it. A cut on its own
 * track does not ask: the engine moves the links with the clip
 * (song_lnk_move). The regions are read from the engine at the gesture, not
 * the mirror, which only the song screen keeps (a project loaded since).
 * An unanswered read is not "no links": the gesture asks (IN SONG?), as the
 * Purge scan offers nothing on one (ui_audio_chooser auPurgeScan). */
let sessAsk = null;

function songLinkCount(slots) {
    const txt = dspAnswer('song_sr');                /* (read again on no answer) */
    const sr = txt && parseSongRegions(txt);
    if (!sr) return -1;                              /* unknown: ask */
    let n = 0;
    for (const w of sr) {
        if (isUnique(w)) continue;
        if (slots.some(([t, c]) => ((w.tracks >> t) & 1) && w.slot[t] === c)) n++;
    }
    return n;
}

/* true: go ahead. `verb` names the gesture on the screen (CLEAR, PASTE). */
export function songSessionAsk(verb, slots) {
    if (!slots || !slots.length) return true;
    const n = songLinkCount(slots);
    if (!n) { sessAsk = null; return true; }      /* (n < 0: unknown — asked as a link) */
    const key = verb + ' ' + slots.map(([t, c]) => t + '.' + c).join(',');
    if (sessAsk && sessAsk.key === key && nowMs() - sessAsk.ms < COPY_CONFIRM_MS) { sessAsk = null; return true; }
    sessAsk = { key, ms: nowMs() };
    showActionPopup(n < 0 ? 'IN SONG?' : 'IN SONG: ' + n + (n === 1 ? ' REGION' : ' REGIONS'), 'TAP AGAIN TO ' + verb);
    return false;
}

/* A row's clips: every track's at row r. */
export function rowSlots(r) { const o = []; for (let t = 0; t < 8; t++) o.push([t, r]); return o; }

/* A paste's clips the song would lose: the destination, and the source when a
 * cut leaves its track (on its own track the links follow it). */
export function pasteSlots(srcT, srcC, dstT, dstC, cut) {
    return cut && srcT !== dstT ? [[dstT, dstC], [srcT, srcC]] : [[dstT, dstC]];
}
/* The ask for pasting the held clip copy (S.copySrc) onto track t's clip c. */
export function songPasteAsk(t, c, cut) {
    return songSessionAsk('PASTE', pasteSlots(S.copySrc.track, S.copySrc.clip, t, c, cut));
}
