/* ui_song_sq.mjs — recording Session into the song (Josh, 2026-12-04). In
 * Session View [Shift]+[Record] asks RECORD CLIPS TO SONG?: the jog picks
 * Layer or Overwrite (it starts on Layer), a click starts it, [Back] cancels.
 * [Shift]+[Record] again, or Stop, ends it. The engine records and writes it
 * in as one song undo step (dsp/seq8_song_sq.c); this is the prompt, the
 * Record LED and the answer. The song_sq readback is "st mode a seq err". */
import { S } from './ui_state.mjs';
import { nowMs } from './ui_clock.mjs';
import { showActionPopup } from './ui_persistence.mjs';
import { reasonLines } from './ui_song_model.mjs';

/* the engine's states (SONG_SQ_*) */
const SQ_IDLE = 0, SQ_COUNT = 1, SQ_ARM = 3, SQ_REC = 4, SQ_DUE = 5;
const JOB_EMPTY = 4;                /* SONG_JOB_EMPTY */

const sq = {
    st: SQ_IDLE,        /* the last state read */
    seq: -1,            /* the outcome counter last read (-1: no baseline yet) */
    sent: false,        /* started or ended here, not read back yet */
    sentMs: 0,          /* when (an answer that never comes lets go after SQ_ANSWER_MS) */
    recorded: false,    /* this recording got as far as recording */
    tail: 0,            /* polls still to read after the answer (the digest's undo step) */
};

/* A write the engine never answers (a lost write, a reload under it) must not
 * leave every song edit saying RECORDING TO SONG until the app restarts. */
const SQ_ANSWER_MS = 5000;
function sqSent() { sq.sent = true; sq.sentMs = nowMs(); }

/* A project opens: nothing of the last one's recording is on (songProjectReset). */
export function songSqReset() {
    sq.st = SQ_IDLE; sq.seq = -1; sq.sent = false; sq.recorded = false; sq.tail = 0;
}

/* The prompt: one of the song's dialogs, shown in any view. */
export function songSqPrompt() {
    S.songDlg = { kind: 'sqrec', anyView: true, sel: 0, n: 2 };
    S.screenDirty = true;
}

/* Is a recording armed, running or being written in (or just asked for)? */
export function songSqOn() {
    if (sq.sent && nowMs() - sq.sentMs > SQ_ANSWER_MS) sq.sent = false;
    return sq.sent || sq.st !== SQ_IDLE;
}

/* While one is on, the engine takes no song write but the recording's own
 * (seq8_song_verbs.c): an edit, Undo or Redo is answered BUSY, and the rest —
 * Play, a jump, Back to song, the loop, Clear Song, the clip editor — are
 * dropped unanswered. The song screen asks here before those, and the mirror
 * is left as it is. Either way the screen says why (songSqReason), never a
 * bare TRY AGAIN: what the user is waiting for, and so what ends it. */
export function songSqWaits(title) {
    if (!songSqOn()) return false;
    showActionPopup(title, songSqReason());
    return true;
}

/* Why a song write waits now: the recording is on (ending it, or a stop,
 * ends the wait), or it has ended and its copies wait for the transport to
 * stop before it is written in. */
export function songSqReason() {
    return sq.st === SQ_DUE && !sq.sent ? 'UNTIL STOPPED' : 'RECORDING TO SONG';
}

/* [Shift]+[Record] in Session View: the prompt, or — one on — its end. */
export function songSqPress() {
    if (songSqOn()) {
        if (sq.st === SQ_DUE) { showActionPopup('CAN NOT RECORD', songSqReason()); return true; }   /* (ended already: written in at Stop) */
        S.pendingDefaultSetParams.push({ key: 'song_sq_end', val: '' });
        sqSent();
        return true;
    }
    if (S.recordArmed || S.recordCountingIn || S.dspMergeState !== 0 || S.mergeCountingIn || S.pendingMergeArm
        || S.mergeNoticePending) {
        showActionPopup('CAN NOT RECORD', 'A TAKE IS ON');   /* (a clip's take or a Merge's: one at a time) */
        return true;
    }
    songSqPrompt();
    return true;
}

/* The prompt answered: 0 Layer, 1 Overwrite. */
export function songSqStart(mode) {
    S.pendingDefaultSetParams.push({ key: 'song_sq', val: mode ? '1' : '0' });
    sqSent();
    sq.recorded = false;
}

/* The Record LED while one is on: 'wait' (counting in, waiting for the bar
 * or the next step), 'rec' (recording), or null. */
export function songSqRecLed() {
    if (sq.st === SQ_REC) return 'rec';
    if (sq.st === SQ_DUE) return null;
    if ((sq.st >= SQ_COUNT && sq.st <= SQ_ARM) || sq.sent) return 'wait';
    return null;
}

/* Should this poll read it (and the song's digest, for the undo step)? */
export function songSqWatch() {
    return songSqOn() || sq.tail > 0 || sq.seq < 0;
}

/* One poll's read of song_sq. */
export function songSqPoll(get) {
    const v = get('song_sq');
    if (v === null || v === undefined || v === '') return;
    const f = String(v).split(' ').map((x) => parseInt(x, 10));
    if (f.length < 5 || f.some((x) => !(x >= 0))) return;
    const [st, , , seq, err] = f;
    if (sq.tail > 0) sq.tail--;
    if (sq.seq < 0) { sq.seq = seq; sq.st = st; return; }   /* (a first read: a baseline) */
    const was = sq.st;
    sq.st = st;
    if (st !== was || seq !== sq.seq) { sq.sent = false; S.screenDirty = true; }
    if (st === SQ_REC || st === SQ_DUE) sq.recorded = true;
    if (seq === sq.seq) return;
    sq.seq = seq;
    if (st !== SQ_IDLE) return;
    sq.tail = 2;
    /* its undo step is the Undo button's now (the digest, this same read),
     * and is never one of those that wait for the transport */
    S.song.udJob = false;
    if (err === JOB_EMPTY) showActionPopup('NOTHING', 'RECORDED');     /* (Layer, no clip played) */
    else if (err) showActionPopup('NOT RECORDED', ...reasonLines(err));
    else if (sq.recorded) showActionPopup('RECORDED', 'TO SONG');
    sq.recorded = false;
}
