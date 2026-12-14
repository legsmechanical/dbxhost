/* ui_song_queue.mjs — the song's edits on their way to the engine: the
 * queue (one a poll, each waiting for the answer to the one before), the
 * answers read from the digest, what a refused or unanswered edit takes back,
 * and the locks a long job holds over every input. (ui_song.mjs is the front.) */
import { S } from './ui_state.mjs';
import { MoveMainKnob } from './ui_constants.mjs';
import { MoveBack, MoveShift } from '/data/UserData/schwung/shared/constants.mjs';
import { nowMs } from './ui_clock.mjs';
import { showActionPopup, showActionPopupFor } from './ui_persistence.mjs';
import { songBakeCard, songBakeDrop } from './ui_song_bake.mjs';
import { reasonLines, songReread } from './ui_song_model.mjs';
import { songSqOn, songSqReason } from './ui_song_sq.mjs';

const JOB_UFULL = 10;                    /* the engine's SONG_JOB_UFULL: 62 unique regions */
const JOB_BUSY = 19;                     /* SONG_JOB_BUSY: a recording into the song is on (or, for Undo, an edit still builds) */

const SONG_FULL_MS = 2500;

/* The capacity card: unique regions are 62 at most. */
export function songFullCard() {
    showActionPopupFor(SONG_FULL_MS, 'SONG FULL', '62 UNIQUE REGIONS', 'MERGE OR DELETE ONE');
}

/* Every link answers at once: job_seq moves by one, job_err says how. Links
 * go out one at a time and the next waits for this answer (songFlush), so
 * each answer is its own link's. A refusal says why and takes back only what
 * that link put on its hold's screen — never another hold's. */
export let lastAnsweredJob = false;        /* the last edit answered was a Merge / Make unique / Flatten */

export function readJobs(jobs, err, seq) {
    const m = S.song;
    m.jobs = jobs;
    if (m.jseq < 0) { m.jseq = seq; return; }
    if (seq === m.jseq) return;
    m.jseq = seq;
    const f = linkInFlight;
    linkInFlight = null;
    if (f && !err) lastAnsweredJob = !!f.job;
    if (f && f.lock && !err) showActionPopup(f.lock.done, f.lock.name || '');
    if (f && f.then && !err) f.then();
    if (f && f.ask && !err) f.ask(0);
    if (err) {
        /* a refused edit says which; either way the song is read again (the
         * screen showed the write as done). An answer with no flight waiting
         * (one already given up on) says nothing: its title is not known. */
        if (f && err === JOB_UFULL) songFullCard();
        /* BUSY while a recording into the song is on: that is why, and it
         * says so (a bare TRY AGAIN says neither why nor until when) */
        else if (f && err === JOB_BUSY && songSqOn()) showActionPopup(f.edit || 'CAN NOT ASSIGN', songSqReason());
        else if (f) showActionPopup(f.edit || 'CAN NOT ASSIGN', ...reasonLines(err));
        if (f && f.ask) f.ask(1);              /* (the card just put up says why) */
        m.rev = -1;
        if (f) flightTakenBack(f, err);
    }
    /* the engine has done this write: believe the next digest — unless
     * something was written after it, whose echo is still on its way */
    if (f && f.wseq === writeSeq) S.songEditMs = -1e9;
    songFlush();
}

/* A flight refused (err, the engine's answer) or never answered (err
 * undefined): what it put on its hold's screen goes (never another hold's). */
function flightTakenBack(f, err) {
    if (f.refused) f.refused(err);
    if (f.hold && f.hold === S.songHeld) {
        for (const [t, row, prev] of f.undo) if (f.hold.assigned[t] === row) f.hold.assigned[t] = prev;
        S.screenDirty = true;
    }
}

/* No answer came: said under its own title, and the song read again (the
 * mirror showed it as done). */
function noAnswer(f) {
    showActionPopup(f.lock ? f.lock.fail : f.edit || 'CAN NOT ASSIGN', 'NO ANSWER');
    if (f.ask) f.ask(1);
    songReread();
    S.songEditMs = -1e9;
    flightTakenBack(f);
}

let writeSeq = 0;                  /* every song write that leaves, in order */
/* A write leaves: its echo is not believed for SONG_ECHO_MS (songPoll). */
function stamp() {
    S.songEditMs = nowMs();
    writeSeq++;
}
export function songWrite(key, val) {
    stamp();
    host_module_set_param(key, String(val));
}

/* An edit of the regions (song_len, song_clr, song_ins, song_rm): queued with
 * the links, one a poll, each waiting for the answer to the one before (the
 * engine answers every edit at once), so two edits in one tick never
 * coalesce and a refusal is known to be its own — said under `title`. */
export function songEdit(title, key, val, refused) {
    linkWrite(key, val, refused ? { edit: title, key, refused } : { edit: title, key });
}

/* The jobs that run only with the transport stopped and take every input
 * while they run (Josh, 2026-11-30): Merge, Make unique and Flatten Song. A flight's `lock` says what the screen
 * says: `card` while it runs, `done` (with `name`) when it is in, `fail` when
 * the wait for its answer gives up. */
export const lockOf = (card, done, fail, name) => ({ card, done, fail, name: name || null });

/* A locking job asked for and not answered yet (queued, or its copies being
 * built): until its swap, its refusal, or the wait for its answer giving up
 * (songFlush) — so a job that failed or was abandoned cannot keep it. */
/* A Merge's Audio being rendered after it (ui_song_bake) holds it too. */
const BAKE_LOCK = { card: 'RENDERING AUDIO' };

function lockingJob() {
    if (linkInFlight && linkInFlight.lock) return linkInFlight.lock;
    if (S.songBake) return BAKE_LOCK;
    const e = linkQ.find((x) => x.flight && x.flight.lock);
    return e ? e.flight.lock : null;
}

export function songJobLocked() { return !!lockingJob(); }

/* What the browser shows while one runs (ui_remote_ask): the card's lines, or null. */
export function songLockLines() {
    const l = lockingJob();
    if (!l) return null;
    /* (a merge only looking for Audio to render has no card here either) */
    return l === BAKE_LOCK ? S.songBake.lines : [l.card];
}

/* MERGING / MAKING UNIQUE on the screen for the whole of it (Josh,
 * 2026-11-30), held a little at a time: the card goes by itself once the
 * job is over. */
export function lockCard() {
    const l = lockingJob();
    if (l === BAKE_LOCK) songBakeCard();
    else if (l) showActionPopupFor(400, l.card);
}

/* While it runs every input waits (Josh, 2026-11-30): pads, steps, buttons,
 * knobs, the jog, the transport. A press is dropped, its release with it; a
 * release of what was down before (a held step, Shift) still goes through,
 * so nothing is left held. Returns true when it took the message. */
const lockHeld = new Set();

export function songJobLock(status, d1, d2) {
    const k = status & 0xF0;
    const id = (k === 0xB0 ? 1000 : 0) + d1;
    const press = (k === 0x90 && d2 > 0) || (k === 0xB0 && d2 > 0);
    const release = k === 0x80 || ((k === 0x90 || k === 0xB0) && d2 === 0);
    if (release && lockHeld.delete(id)) return true;
    if (!songJobLocked()) return false;
    /* a render after a Merge: Back cancels it (ui_resample resampleModalCC) */
    if (S.songBake && k === 0xB0 && (d1 === MoveBack || d1 === MoveShift)) return false;
    if (k === 0xA0 || k === 0xD0) return true;   /* (pressure) */
    if (!press) return false;
    if (!(k === 0xB0 && (d1 === MoveMainKnob || (d1 >= 71 && d1 <= 79)))) lockHeld.add(id);   /* (a turn has no release) */
    lockCard();
    return true;
}

/* An edit not answered yet (queued or in flight). Edits name a region by
 * the step it starts on, as the mirror (already moved on) has it: one sent
 * while an earlier edit could still be refused may land on another region,
 * so every edit that names one waits (review, 2026-12-03). `but`: a key
 * that does not count (a Color turn folds into its own queued write). */
export function editPending(but) {
    const counts = (f) => !!(f && f.edit) && !(but && f.key === but);
    return counts(linkInFlight) || linkQ.some((e) => counts(e.flight));
}

/* An edit not answered yet stands in the way of one that names a region:
 * refused, and said under `title` (tap again once it is in). true: refused. */
export function editBusy(title, again) {
    if (!editPending()) return false;
    showActionPopup(title, again || 'TAP AGAIN');
    return true;
}

/* The link keys go out through a queue, one per poll, and a link waits for
 * the DSP's answer to the one before (readJobs): two writes to the SAME key
 * before the param lane drains keep only the last, and an answer must be
 * known to be its own link's. song_link_done rides the same queue, so it can
 * never overtake the links it ends. (song_play is sent at once: Play is not
 * an edit, so the DSP keeps a new region growing across it, and a link that
 * lands after it re-places under the playhead.) */
export const linkQ = [];

export let linkSentTick = -1, linkInFlight = null;

const LINK_ANSWER_MS = 1500;

/* A unique edit answers once its copies are built: waited for while the
 * engine still has jobs queued, up to this. */
const LINK_JOBS_MS = 10000;

/* A locking job (Merge, Flatten Song, Make unique) builds every copy it
 * makes before it answers: a whole song with many regions and drum lanes
 * measured 14 s (review, 2026-12-02). Waited for while the engine still
 * works, up to this — giving up early would let input in while the engine
 * goes on and swaps the song later, unannounced. */
const LINK_LOCK_MS = 60000;

/* An edit the browser asked for (ui_song_remote): `run` makes it as the song
 * screen would, and `answered(code)` is told how the engine took it — 0 done,
 * 1 not, the card on the screen saying why. false: `run` sent no edit. */
let asking = null;
export function songAsking(run, answered) {
    let sent = false;
    asking = (f) => { sent = true; f.ask = answered; asking = null; };
    try { run(); } finally { asking = null; }
    return sent;
}

export function linkWrite(key, val, flight) {
    S.songEditMs = nowMs();
    if (asking && flight) asking(flight);
    linkQ.push({ key, val: String(val), flight: flight || null });
    songFlush();
}

export function songFlush() {
    if (linkInFlight) {
        const age = nowMs() - linkInFlight.ms;
        const cap = linkInFlight.lock ? LINK_LOCK_MS : LINK_JOBS_MS;
        if (age < LINK_ANSWER_MS || (S.song.jobs > 0 && age < cap)) {
            if (linkInFlight.lock) lockCard();
            return;
        }
        /* no answer: it is over, said so, the song read again */
        const f = linkInFlight;
        linkInFlight = null;                          /* (never answered: do not wedge) */
        noAnswer(f);
    }
    lockCard();                                       /* (queued behind another edit) */
    if (!linkQ.length || linkSentTick === S.tickCount) return;
    if (linkQ[0].flight && S.song.jseq < 0) {         /* no answer could be told apart yet */
        /* ...for as long as the digest cannot be read: then it is given up,
         * as an unanswered one is (a locking job queued here holds the input) */
        const h = linkQ[0];
        if (!(h.blk >= 0)) h.blk = nowMs();
        if (nowMs() - h.blk < LINK_ANSWER_MS) return;
        linkQ.shift();
        noAnswer(h.flight);
        return;
    }
    const e = linkQ.shift();
    linkSentTick = S.tickCount;
    stamp();
    if (e.flight) { linkInFlight = e.flight; linkInFlight.ms = nowMs(); linkInFlight.wseq = writeSeq; }
    host_module_set_param(e.key, e.val);
}

/* A song edit queued or not answered yet: its answer is read in every view. */
export function songEditsOut() { return !!(linkInFlight || linkQ.length); }

/* A project switch: whatever was queued belonged to the last one. */
export function songDropQueue() {
    const out = [linkInFlight, ...linkQ.map((e) => e.flight)];
    linkQ.length = 0;
    linkInFlight = null;
    songBakeDrop();
    for (const f of out) if (f && f.ask) f.ask(1);
}

/* Color: the region's color, written as the jog turns (the steps show it
 * at once). A turn is folded into the color write queued last for the same
 * place, so a spun jog sends one write, not one per detent — but only when
 * nothing is queued after that write: an edit after it (an insert, a split)
 * may change which region starts there, so the turn goes after it instead. */
export function colorWrite(start, c) {
    const val = start + ' ' + c;
    const e = linkQ[linkQ.length - 1];
    if (e && e.key === 'song_color' && e.val.split(' ')[0] === String(start)) { e.val = val; S.songEditMs = nowMs(); return; }
    songEdit('CAN NOT COLOR', 'song_color', val);
}
