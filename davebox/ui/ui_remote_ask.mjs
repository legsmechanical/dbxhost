/* ui_remote_ask.mjs — what the browser editor asks this UI to do.
 *
 * Some edits belong here and not to the engine: every song edit (its queue,
 * refusals and Undo: ui_song_remote) and a track's instrument, type and
 * effects (ui_remote_sound). The browser writes such a request to the engine
 * (dsp/seq8_remote.c), which counts it in state_snapshot and hands it over:
 *
 *   "<seq> <verb> <args>"          read as ui_ask_<i>, run one at a time
 *   "<seq> <code> <text>~…"        answered in ui_ans, the last few kept, so
 *                                  two browsers asking at once both hear
 *
 * Codes: 0 done · 1 not, the text says why · 2 asks first ("yes" at the end of
 * the same request does it) · 3 asks first, with a choice ("yes" / "resample").
 * A text's lines are joined with "|".
 *
 * A request runs the same function the device's own gesture does, so its rules
 * and what it shows on the screen here are the device's. `ui_busy` carries the
 * card of a long song job while it holds the input here. */
import { S } from './ui_state.mjs';
import { nowMs } from './ui_clock.mjs';
import { remoteSound } from './ui_remote_sound.mjs';
import { remoteSong, songLockLines } from './ui_song.mjs';

export const ASK_OK = 0, ASK_NO = 1, ASK_CONFIRM = 2, ASK_CHOICE = 3;

const RING = 8;                /* the engine keeps this many (RASK_RING) */
const START_MS = 3000;         /* a request that cannot start yet is tried this long */
const ANSWERS = 3;             /* answers kept in ui_ans */

let seen = -1;                 /* requests read so far; -1: no baseline */
const waiting = [];            /* read, not run yet: { seq, verb, args, at } */
let running = null;            /* the one being run (its answer comes later) */
let answers = [];
let busyShown = null;

/* A project opens, or the engine was replaced: nothing asked of the last one. */
export function remoteAskReset() {
    seen = -1; waiting.length = 0; running = null; answers = []; busyShown = null;
}

const clean = (s) => String(s).replace(/[~|]/g, ' ').trim();

function answer(q, code, lines) {
    if (q.done) return;                              /* (one answer each) */
    q.done = true;
    if (running === q) running = null;
    const text = [].concat(lines || []).filter(Boolean).map(clean).join('|').slice(0, 110);
    answers.push(q.seq + ' ' + code + ' ' + text);
    if (answers.length > ANSWERS) answers = answers.slice(-ANSWERS);
    host_module_set_param('ui_ans', answers.join('~'));
}

/* The engine's count of requests, as the last poll read it. */
function readAsks(count) {
    if (!(count >= 0)) return;
    if (seen < 0 || count < seen) {
        /* what is in the ring was asked before this UI was up: the browser has
         * given those up. A card left up by then goes too. */
        seen = count;
        answers = [];
        busyShown = null;
        return;
    }
    if (count - seen > RING) seen = count - RING;
    for (; seen < count; seen++) {
        const f = String(host_module_get_param('ui_ask_' + seen) || '').split(' ').filter(Boolean);
        if (f.length >= 2) waiting.push({ seq: f[0], verb: f[1], args: f.slice(2), at: nowMs(), done: false });
    }
}

const VERBS = [remoteSong, remoteSound];

/* Every tick. A handler answers through `ans(code, lines)`, now or later, or
 * returns 'wait' to be tried again (the song is not readable yet). */
export function remoteAskTick() {
    readAsks(S.remoteAsks);
    if (seen < 0) return;
    busyTick();
    if (running && running.poll) running.poll();
    if (running || !waiting.length) return;
    const q = waiting[0];
    if (S.awaitingProjectSelect || S.stateLoading) {
        waiting.shift();
        answer(q, ASK_NO, 'Open a project on the Move first');
        return;
    }
    const ans = (code, lines) => answer(q, code, lines);
    running = q;
    let r;
    for (const h of VERBS) { r = h(q, ans); if (r !== undefined) break; }
    if (r === 'wait') {
        running = null;
        if (nowMs() - q.at < START_MS) return;
        waiting.shift();
        answer(q, ASK_NO, 'The Move is busy. Try again');
        return;
    }
    waiting.shift();
    if (r === undefined) answer(q, ASK_NO, 'Not known here');
}

/* The long jobs' card (Merge, Flatten, Make unique, an Audio render): the
 * browser waits behind it as the pads do here. Written when it changes. */
function busyTick() {
    const l = songLockLines();
    const t = l ? l.filter(Boolean).map(clean).join('|') : '';
    if (t === busyShown) return;
    busyShown = t;
    host_module_set_param('ui_busy', t);
}
