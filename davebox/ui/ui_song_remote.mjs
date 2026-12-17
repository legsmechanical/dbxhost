/* ui_song_remote.mjs — the song, edited from the browser (ui_remote_ask).
 *
 * Each request is the song screen's own edit: the same functions, so the same
 * refusals, the same Undo step and the same card on the screen here. A region
 * is named by its id, which the browser has from the snapshot; the song is
 * read afresh first (songFresh), because the song screen may be closed and
 * the browser's picture a moment old.
 *
 *   play <step>                      from there (at Launch Quantize if running)
 *   back                             every track back on the song
 *   loop <a> <b> · loopon <0|1> · loopclr
 *   len <id> <steps> · color <id> <c> · split <id> <step> · uniq <id>
 *   merge <id> <id>                  (the first one's color) next to each other
 *   del <id> <close gap 0|1> · ins <step> <steps> · new <step> <steps>
 *   move|copy <id> <step> <0 overwrite | 1 push back>
 *   link <step> <track> <clip> · linkrow <step> <row>
 *   out <id> <track> · blank <id> <track>
 *   aud <id>                         Play loops that region (0: ends it)
 *   flat · clear · undo · redo · bakecancel */
import { S } from './ui_state.mjs';
import { cancelResample } from './ui_resample.mjs';
import { undoPress } from './ui_input_cc.mjs';
import { deleteRegion, doClear, doInsert, doMerge, doPaste, doSplit, doUnique, flattenSong, setLoop,
         setRegionLen } from './ui_song_edit.mjs';
import { repaint } from './ui_song_leds.mjs';
import { SONG_COLORS, SONG_MAX_STEPS, isUnique, regionLabel, songRegionAt, songReread, srEnd,
         trackHas } from './ui_song_model.mjs';
import { songFresh, songRedo, songUndo } from './ui_song_poll.mjs';
import { colorWrite, linkWrite, lockCard, lockOf, songAsking, songEdit, songJobLocked,
         songWrite } from './ui_song_queue.mjs';
import { songSqWaits } from './ui_song_sq.mjs';

const OK = 0, NO = 1;
const said = () => (S.actionPopupLines || []).slice();

/* Makes the edit; the engine's answer answers the request. One the device's
 * own function refused sent nothing: the card it put up says why. */
function edit(ans, run) {
    const was = S.actionPopupLines;
    const done = (code) => { songReread(); repaint(); ans(code ? NO : OK, code ? said() : ''); };
    if (songAsking(run, done)) return;
    ans(NO, S.actionPopupLines !== was ? said() : 'Nothing to change');
}

/* ...one the engine does not answer (Play, the loop, Clear Song): done at
 * once, unless a recording into the song is on. */
function act(ans, title, run) {
    if (songSqWaits(title)) { ans(NO, said()); return; }
    run();
    repaint();
    ans(OK);
}

/* The song's loop in place of its own while a region's clips are open in the
 * browser, as the region clip editor here does. Let go of when the browser is
 * done, or (its tab closed) at the next Play pressed here. */
let aud = false;
export function remoteSongAudDrop() {
    if (!aud) return;
    aud = false;
    if (!S.songClipEd) host_module_set_param('song_aud', '-1');
}

const stopped = (ans) => {
    if (!S.playing) return true;
    ans(NO, 'Stop playback first');
    return false;
};

const V = {
    play(a, ans) {
        const to = Math.max(0, Math.min(a[0] | 0, SONG_MAX_STEPS - 1)), m = S.song;
        if (!m.len) { ans(NO, 'The song is empty'); return; }
        act(ans, 'CAN NOT PLAY SONG', () => {
            const wait = m.run && S.playing && (S.launchQuant | 0) > 0 && !a[1];
            host_module_set_param(wait ? 'song_jump' : 'song_play', String(to));
        });
    },
    back(a, ans) { act(ans, 'CAN NOT GO BACK', () => host_module_set_param('song_back', '1')); },
    loop(a, ans) {
        if (!(a[0] >= 0 && a[1] > a[0])) { ans(NO, 'Not a loop'); return; }
        act(ans, 'CAN NOT LOOP', () => setLoop(a[0], a[1]));
    },
    loopon(a, ans) {
        const m = S.song;
        if (!m.loopSet) { ans(NO, 'No loop set'); return; }
        act(ans, 'CAN NOT LOOP', () => { m.loopOn = !!a[0]; songWrite('song_loop_on', a[0] ? '1' : '0'); });
    },
    loopclr(a, ans) {
        const m = S.song;
        act(ans, 'CAN NOT CLEAR LOOP', () => {
            songWrite('song_loop_clear', '');
            m.loopSet = m.loopOn = false; m.loopA = m.loopB = 0;
        });
    },
    clear(a, ans) { act(ans, 'CAN NOT CLEAR SONG', doClear); },
    flat(a, ans) { edit(ans, flattenSong); },
    ins(a, ans) {
        if (!(a[0] >= 0 && a[1] > 0)) { ans(NO, 'Nothing to insert'); return; }
        if (S.song.len + a[1] > SONG_MAX_STEPS) { ans(NO, ['Song full', '999 bars']); return; }
        edit(ans, () => doInsert({ at: a[0], n: a[1] }));
    },
    new(a, ans) {
        const at = a[0], next = S.song.sr.find((x) => x.start > at);
        if (!(at >= 0 && at < SONG_MAX_STEPS) || songRegionAt(at) >= 0) { ans(NO, 'There is a region there'); return; }
        const len = Math.min(Math.max(4, a[1] | 0), (next ? next.start : SONG_MAX_STEPS) - at);
        edit(ans, () => songEdit('CAN NOT MAKE', 'song_new', at + ' ' + len));
    },
    /* a Session clip, or a row of them, into the region over that step: a new
     * one where there is none. The link ends with the gesture (song_link_done),
     * so the next is an Undo step of its own. */
    link(a, ans) {
        edit(ans, () => {
            linkWrite('song_link', a[0] + ' ' + a[1] + ' ' + a[2], { edit: 'CAN NOT ASSIGN' });
            linkWrite('song_link_done', '');
        });
    },
    linkrow(a, ans) {
        edit(ans, () => {
            linkWrite('song_link_row', a[0] + ' ' + a[1], { edit: 'CAN NOT ASSIGN' });
            linkWrite('song_link_done', '');
        });
    },
};

/* The ones that name a region: (its index, the region, the rest, ans). */
const ON = {
    len(i, w, a, ans) { if (a[0] === w.len) { ans(OK); return; } edit(ans, () => setRegionLen(i, a[0])); },
    color(i, w, a, ans) {
        if (!SONG_COLORS.some((x) => x.c === a[0])) { ans(NO, 'Not a color'); return; }
        if (a[0] === (w.color | 0)) { ans(OK); return; }
        edit(ans, () => { w.color = a[0]; colorWrite(w.start, a[0]); });
    },
    split(i, w, a, ans) { edit(ans, () => doSplit(i, a[0])); },
    uniq(i, w, a, ans) {
        if (isUnique(w)) { ans(OK); return; }
        if (stopped(ans)) edit(ans, () => doUnique(i));
    },
    merge(i, w, a, ans) {
        const j = S.song.sr.findIndex((x) => x.id === a[0]);
        if (Math.abs(i - j) !== 1 || j < 0) { ans(NO, ['Can not merge', 'Region changed']); return; }
        if (stopped(ans)) edit(ans, () => doMerge(i, j));
    },
    del(i, w, a, ans) { edit(ans, () => deleteRegion(w.start, w.len, !!a[0])); },
    move(i, w, a, ans) { paste(i, w, a, ans, true); },
    copy(i, w, a, ans) { paste(i, w, a, ans, false); },
    /* out of a region its last track leaves, the region goes (as here) */
    out(i, w, a, ans) {
        if (!trackHas(w, a[0])) { ans(OK); return; }
        edit(ans, () => songEdit('CAN NOT TAKE OUT', 'song_out', w.start + ' ' + a[0]));
    },
    blank(i, w, a, ans) {
        if (trackHas(w, a[0])) { ans(OK); return; }
        if (!isUnique(w)) { ans(NO, 'No clip in this region'); return; }
        edit(ans, () => {
            linkWrite('song_blank', w.start + ' ' + a[0], { edit: 'CAN NOT EDIT',
                lock: lockOf('NEW CLIP', 'T' + (a[0] + 1) + ' NEW CLIP', 'CAN NOT EDIT', 'IN REGION ' + regionLabel(w, i)) });
            lockCard();
        });
    },
    aud(i, w, a, ans) {
        if (S.songClipEd) { ans(NO, 'A region is open on the Move'); return; }
        act(ans, 'CAN NOT LOOP', () => {
            aud = true;
            host_module_set_param('song_aud', w.start + ' ' + srEnd(w));
            /* playing: to the region's start, as opening the editor here does */
            if (S.playing && a[0]) host_module_set_param('song_play', String(w.start));
        });
    },
};

function paste(i, w, a, ans, cut) {
    const at = a[0], mode = a[1] ? 1 : 0;
    if (!(at >= 0)) { ans(NO, 'Not a place'); return; }
    if (at + w.len > SONG_MAX_STEPS) { ans(NO, 'Past the end'); return; }
    if (cut && at === w.start) { ans(OK); return; }
    edit(ans, () => doPaste({ src: w.start, at, len: w.len, cut, name: regionLabel(w, i) }, mode));
}

/* Undo / Redo. The song's step is this UI's (its unit on the Undo button, and
 * its refusals); a clip's is the engine's, sent as the browser always did. */
function undo(redo, own, ans) {
    /* a snapshot recall is the step: the button here takes it back and sends
     * no edit, so there is no engine answer to wait for */
    const snap = redo ? S.redoSnapshot : S.undoSnapshot;
    if (snap) {
        undoPress(redo);
        repaint();
        if ((redo ? S.redoSnapshot : S.undoSnapshot) !== snap) ans(OK);
        else ans(NO, 'The snapshot could not be recalled');
        return;
    }
    const u = redo ? S.redoJs : S.undoJs;
    /* a step only this UI holds (chords, pad mode, macros, a sound's values,
     * ARP IN): the button takes it back here and sends the engine nothing —
     * its restore would put back an older, unrelated clip edit */
    if (u && u.kind !== 'song') { press(redo, ans); return; }
    /* the button holds a step only the OTHER way (one only this UI holds,
     * just undone or redone): it has nothing to give this way, and neither
     * the engine's restore nor the song's step is this one — either would
     * put back an older, unrelated edit (a second press of the browser's
     * always-enabled button) */
    const other = redo ? S.undoJs : S.redoJs;
    if (!u && other && other.kind !== 'song') { undoPress(redo); repaint(); ans(NO, redo ? 'Nothing to redo' : 'Nothing to undo'); return; }
    if (own.song && (!u || u.kind === 'song')) {
        edit(ans, () => { if (u) undoPress(redo); else if (redo) songRedo(); else songUndo(); });
        return;
    }
    /* the engine's clip step the button knows of: as the button, so what it
     * does around the restore (the knob values riding it, the button's state)
     * is done too */
    if (!u && (redo ? S.redoAvailable : S.undoAvailable)) { press(redo, ans); return; }
    host_module_set_param(redo ? 'redo_restore' : 'undo_restore', '');
    ans(OK);
}

function press(redo, ans) {
    undoPress(redo);
    repaint();
    ans(OK);
}

const NEEDS_NOTHING = { bakecancel: 1 };

/* One request (ui_remote_ask). undefined: not the song's; 'wait': try again. */
export function remoteSong(q, ans) {
    const v = q.verb, un = v === 'undo' || v === 'redo';
    /* own names only: a verb such as "toString" is not one */
    if (!Object.hasOwn(V, v) && !Object.hasOwn(ON, v) && !un && !Object.hasOwn(NEEDS_NOTHING, v)) return undefined;
    if (v === 'bakecancel') { cancelResample(); ans(OK); return null; }
    const a = q.args.map((x) => parseInt(x, 10));
    if (v === 'aud' && !a[0]) { remoteSongAudDrop(); ans(OK); return null; }
    if (songJobLocked()) return 'wait';
    /* a step held or a prompt up here names places this edit could move */
    if (!un && (S.songHeld || S.songDlg)) { ans(NO, 'The song is being edited on the Move'); return null; }
    const own = songFresh();
    if (!own) return 'wait';
    if (un) undo(v === 'redo', own, ans);
    else if (Object.hasOwn(V, v)) V[v](a, ans);
    else {
        const i = S.song.sr.findIndex((x) => x.id === a[0]);
        if (i < 0) ans(NO, 'That region has changed');
        else ON[v](i, S.song.sr[i], a.slice(1), ans);
    }
    return null;
}
