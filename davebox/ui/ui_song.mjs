/* ui_song.mjs — SONG MODE: its input, LEDs and screen.
 *
 * A song is a timeline of song-wide REGIONS (dsp/seq8_song.h, sr[]): each one
 * spans every track and holds at most one clip per track. A LINKED region
 * plays Session clips (editing the clip changes every region that links it);
 * a UNIQUE region holds its own copies. Song mode is a world beside the clips:
 *
 *   Shift + Note/Session   between the clip world and the song world
 *   Note/Session           (in the song world) Session View, as everywhere
 *
 * The song world is one view, drawn over Track View: the screen is the whole
 * song (every track), the steps are the timeline, the pads play the active
 * track's instrument. A step is S.songZoom song steps (1/16 notes), on a fixed
 * ladder from a quarter note to 8 bars; 16 steps to a page (< >; Shift + < >
 * zooms, keeping the place).
 *
 * Hold a step: the pads show the Session grid. Tap clips (or a scene's side
 * button) to link them into the region at that step — a new region on an
 * empty step, the same region's track replaced on a step inside one. The step
 * released ends the gesture. Hold a step + Play plays from there; Play alone
 * from the loop start (loop on) or the song start. The song loop: hold Loop,
 * tap the first step, then the last — the loop spans both (more taps move
 * the end; < > page between them); one step tapped and Loop let go — that
 * step alone. A step held first, then Loop: that region at once. A quick tap
 * of Loop toggles it (a hold let go with nothing set does nothing), Delete +
 * Loop clears it. While Loop is on its button blinks; while it is held the
 * steps show the loop in its regions' colors.
 *
 * Editing a region: hold a step inside it past the tap/hold threshold (Track
 * View's, STEP_HOLD_MS) with nothing else pressed and its menu comes up (jog
 * to choose, click to do it): Split here (a linked region's halves both linked), Insert...
 * opens a length on the jog in steps of the zoom, Merge previous / Merge
 * next (stopped only: the region and its neighbor, with any gap between,
 * made one unique region, its play effects still live), Delete removes it,
 * Make unique (a linked region: every track a copy of its own), Color
 * (click, the jog runs the palette with the steps following, click again).
 * Hold a region's step + tap another step: the region now ends where that
 * step ends (never into the next region). Delete + a step in a region deletes it; with a region
 * after it, a prompt asks whether to close the gap (everything after moves
 * left) or leave it.
 *
 * Copy, as everywhere in dAVEBOx: hold Copy, tap a region's step (with Shift:
 * cut), then — Copy still held — tap the step to paste at. Where the paste
 * would land on or run into a region a prompt asks: Overwrite (the paste
 * replaces what is there) or Extend (everything from there moves right).
 * A cut region moves: its source goes, the gap left. A clip tapped into a
 * unique region becomes that track's copy; the region stays unique.
 *
 * The store is the DSP's; S.song is its mirror (song_digest + song_sr).
 * Positions here, as on the wire, are song steps (16 to a bar).
 *
 * Imports from the input and render families are cycled: referenced inside
 * function bodies only. */
import { S, markJsUndo, songEmptyMirror } from './ui_state.mjs';
import { LED_OFF, MoveLoop, MoveMainButton, MoveMainKnob, MoveNoteSession, clipLetter } from './ui_constants.mjs';
import { White, LightGrey, DarkGrey, MoveLeft, MoveRight, MoveUp, MoveDown, MoveBack, MoveShift, MoveDelete, MoveCopy, MoveMute }
    from '/data/UserData/schwung/shared/constants.mjs';
import { setLED, decodeDelta } from '/data/UserData/schwung/shared/input_filter.mjs';
import { nowMs } from './ui_clock.mjs';
import { dspGetStr } from './ui_dsp_get.mjs';
import { showActionPopup, showActionPopupFor } from './ui_persistence.mjs';
import { forceRedraw, invalidateLEDCache } from './ui_leds.mjs';
import { trackClipHasContent } from './ui_scene.mjs';
import { drawKitHeader, drawKitHeaderParamPages, drawKitList, drawKitPrompt, drawKitHintRow, kitHudTap, MV_FOOTER_Y, HINT_MENU_KEY }
    from './ui_movy.mjs';
import { drawSongConfirm } from './ui_dialogs.mjs';
import { fontPrint4x5, fontWidth4x5 } from './ui_fonts_pp.mjs';
import { atRestUnderSong } from './ui_input_cc.mjs';
import { STEP_HOLD_MS } from './ui_tick.mjs';
import { refreshPerClipBankParams, syncClipsTargeted } from './ui_dsp_bridge.mjs';
import { disarmRecord } from './ui_record.mjs';
import { _switchActiveTrack } from './ui_editops.mjs';
import { songBakeStart, songBakeCard, songBakeDrop } from './ui_song_bake.mjs';
import { seqFollowOn, setSeqFollowOn, followActive } from './ui_prefs.mjs';
import { drawFollowGlyph, FOLLOW_GLYPH_W } from './ui_render.mjs';

export const SONG_BAR = 16;              /* song steps per bar */
export const SONG_MAX_BARS = 999;
const SONG_MAX_STEPS = SONG_MAX_BARS * SONG_BAR;
const SESSION_ROWS = 16;
const CLIP_HID0 = 17;
const SR_UNIQUE = 1, SR_BAKED = 2, SR_KEEP = 4;   /* SR_KEEP: made empty (song_new), kept with no track */
/* Song steps per step button: 1/4 note, 1/2 bar, 1, 2, 4, 8 bars. */
export const SONG_ZOOMS = [4, 8, 16, 32, 64, 128];
const ZOOM_NAMES = { 4: '1/4', 8: '1/2', 16: '1 BAR', 32: '2 BARS', 64: '4 BARS', 128: '8 BARS' };
/* The zoom as a unit, for "JOG: 2-BAR STEPS". */
const ZOOM_UNITS = { 4: '1/4-NOTE', 8: '1/2-BAR', 16: '1-BAR', 32: '2-BAR', 64: '4-BAR', 128: '8-BAR' };
/* How long after a local edit a digest is not believed: it may have been read
 * before the write landed, and would put the old song back for a frame. */
const SONG_ECHO_MS = 250;
/* A reason of two lines is SONG FULL and which of the song's limits (Josh,
 * 2026-12-03): its memory, a track's 64 regions, 999 bars, 128 regions. */
const JOB_REASONS = { 1: ['SONG FULL', 'NO MEMORY'], 2: ['SONG FULL', 'TRACK HAS 64 REGIONS'], 3: 'TOO MANY AT ONCE', 4: 'CLIP IS EMPTY',
                      5: 'TOO MANY NOTES', 6: 'PATTERN TOO LONG', 7: 'EFFECTS DIFFER', 8: 'REGION IS LINKED',
                      9: 'REGION CHANGED',
                      11: 'NO ROOM FOR A COPY',
                      /* a Merge's own (dsp/seq8_song.h SONG_JOB_PROGRAM ..) */
                      12: 'PROGRAMS DIFFER', 13: 'CONDUCTOR DIFFERS',
                      15: 'TOO MANY DRUM NOTES', 17: 'TOO MANY PARTS', 18: 'TRANSPORT RUNNING',
                      /* Undo / Redo (SONG_JOB_BUSY ..) */
                      19: 'TRY AGAIN', 20: 'NOTHING LEFT', 21: 'SONG CHANGED',
                      /* the song's limits (SONG_JOB_BARS ..) */
                      22: ['SONG FULL', '999 BARS'], 23: ['SONG FULL', '128 REGIONS'],
                      /* a take's or a Capture's, read from song_ms (recAnswer) */
                      24: 'END OF REGION', 25: 'REGION NOT PLAYING' };
const JOB_LINKED = 8, JOB_TAKE_END = 24, JOB_COPY_IDLE = 25;
const reasonLines = (err) => [].concat(JOB_REASONS[err] || 'REFUSED');
/* The Undo button with a song step on it (ui_input_cc): a step made by
 * Merge, Make unique or Flatten Song swaps those regions in or out, which,
 * like the jobs themselves, waits for the transport (Josh, 2026-12-04: only
 * the "potentially problematic" ones). Refused before the button turns to
 * Redo. Any other step goes to the engine, whose refusal is shown as any
 * edit's. true: refused, and said so. */
export function songUndoRefused(redo) {
    if (!S.playing || !S.song.udJob) return false;
    showActionPopup(redo ? 'CAN NOT REDO' : 'CAN NOT UNDO', 'TRANSPORT RUNNING');
    return true;
}
const JOB_UFULL = 10;                    /* the engine's SONG_JOB_UFULL: 62 unique regions */
const SONG_FULL_MS = 2500;
/* The capacity card: unique regions are 62 at most. */
export function songFullCard() {
    showActionPopupFor(SONG_FULL_MS, 'SONG FULL', '62 UNIQUE REGIONS', 'MERGE OR DELETE ONE');
}

/* ---- the mirror ---------------------------------------------------------- */

export { songEmptyMirror };          /* (ui_state's: the one definition) */

/* song_sr: "n|id:start:len:flags:tracks:s0.s1.….s7:color;…" -> [{ id, start,
 * len, flags, tracks, slot[8], color }] or null. slot: the linked Session
 * slot, -1 none; color: the region's step color, 0 its kind's default. */
export function parseSongRegions(txt) {
    const s = String(txt), bar = s.indexOf('|');
    if (bar < 0) return null;
    const n = parseInt(s.slice(0, bar), 10);
    const out = [];
    for (const part of s.slice(bar + 1).split(';')) {
        if (!part) continue;
        const f = part.split(':');
        if (f.length !== 6 && f.length !== 7) return null;
        const v = f.slice(0, 5).map((x) => parseInt(x, 10));
        const slot = f[5].split('.').map((x) => parseInt(x, 10));
        const color = f.length === 7 ? parseInt(f[6], 10) : 0;
        if (v.some((x) => !(x >= 0)) || slot.length !== 8 || slot.some((x) => isNaN(x)) || !(color >= 0 && color <= 127)) return null;
        out.push({ id: v[0], start: v[1], len: v[2], flags: v[3], tracks: v[4], slot, color });
    }
    return out.length === n ? out : null;
}

/* The song's keys in the poll's one bulk read (ui_dsp_bridge tickPrefetch):
 * the digest wherever songPoll reads it — the song screen, and any view
 * while an edit is out or a lock holds (it read on its own there, a
 * round-trip every poll for as long as that lasted) — and the content
 * lengths on the song screen. */
let digestForScreen = false;       /* this tick's prefetch carried the digest for the song screen */
export function songPrefetchKeys(keys) {
    digestForScreen = S.songView;
    if (S.songView || songJobLocked() || songEditsOut()) keys.push('song_digest');
    if (S.songView) keys.push('song_cs');
}
/* The digest for this poll. Off the song screen an edit sent in this same
 * tick (songFlush, before the poll) is read for at once, as it always was:
 * the prefetch was taken before it went. */
function readDigest(get) {
    if (!digestForScreen && linkSentTick === S.tickCount) return host_module_get_param('song_digest');
    return get('song_digest');
}

/* One poll: `get` answers a key. A failed read keeps the mirror and retries. */
export function songPoll(get) {
    /* (also once it closed mid-edit, and for an edit sent from elsewhere —
     * a song Undo pressed in another view is answered there) */
    if (!songLive()) { if (S.songClipEd || songJobLocked() || songEditsOut()) songPollJobs(get); return; }
    holdTick();
    readPosition(get);
    const d = readDigest(get);
    if (!d) return;
    const bar = String(d).indexOf('|');
    if (bar < 0) return;
    const h = String(d).slice(0, bar).split(' ').map((x) => parseInt(x, 10));
    if ((h.length !== 9 && h.length !== 10) || h.some((x) => !(x >= 0))) return;
    const m = S.song;
    readJobs(h[6], h[7], h[8]);            /* (first: a step the cue now names is the edit just answered) */
    readUndo(h[9]);
    readContent(get('song_cs'));
    if (nowMs() - S.songEditMs < SONG_ECHO_MS) return;
    if (h[0] === m.rev) return;
    const txt = get('song_sr');
    if (txt === null || txt === undefined || txt === '') return;
    const sr = parseSongRegions(txt);
    if (!sr) return;
    m.rev = h[0]; m.len = h[1];
    m.loopSet = !!h[2]; m.loopOn = !!h[3]; m.loopA = h[4]; m.loopB = h[5];
    m.sr = sr;
    S.screenDirty = true;
    invalidateLEDCache();
    forceRedraw();
}

/* The region clip editor's own edit (a side button: songClipEdAssign) waits
 * for its answer as the song screen's do; nothing else of the song is read
 * there. */
function songPollJobs(get) {
    const d = readDigest(get);
    if (!d) return;
    const bar = String(d).indexOf('|');
    if (bar < 0) return;
    const h = String(d).slice(0, bar).split(' ').map((x) => parseInt(x, 10));
    if ((h.length !== 9 && h.length !== 10) || h.some((x) => !(x >= 0))) return;
    readJobs(h[6], h[7], h[8]);
    readUndo(h[9]);
}

/* UNDO: the engine keeps one step of the song's edits (the regions as they
 * were) and moves the digest's last field each time an edit becomes that
 * step. Then the song is what the Undo button undoes — a JS unit, so the
 * clip undo is not sent — until any later undoable edit, song or clip, takes
 * the button. Undo and Redo go out as edits do, in their turn. */
function readUndo(seq) {
    if (seq === undefined) return;
    const m = S.song;
    if (!(m.udSeq >= 0)) { m.udSeq = seq; return; }      /* (a first read: a baseline) */
    if (seq === m.udSeq) return;
    m.udSeq = seq;
    /* the engine makes the step as an edit answers (its copies built), and
     * edits go one at a time: the step is the last answered edit's. Undo
     * and Redo of it do not move the cue, so it stays that kind. */
    m.udJob = lastAnsweredJob;
    markJsUndo('song', songUndo, songRedo);
}
function songUndo() { songEdit('CAN NOT UNDO', 'song_undo', ''); }
function songRedo() { songEdit('CAN NOT REDO', 'song_redo', ''); }

/* Every link answers at once: job_seq moves by one, job_err says how. Links
 * go out one at a time and the next waits for this answer (songFlush), so
 * each answer is its own link's. A refusal says why and takes back only what
 * that link put on its hold's screen — never another hold's. */
let lastAnsweredJob = false;        /* the last edit answered was a Merge / Make unique / Flatten */
function readJobs(jobs, err, seq) {
    const m = S.song;
    m.jobs = jobs;
    if (m.jseq < 0) { m.jseq = seq; return; }
    if (seq === m.jseq) return;
    m.jseq = seq;
    m.jerr = err;
    const f = linkInFlight;
    linkInFlight = null;
    if (f && !err) lastAnsweredJob = !!f.job;
    if (f && f.lock && !err) showActionPopup(f.lock.done, f.lock.name || '');
    if (f && f.then && !err) f.then();
    if (err) {
        /* a refused edit says which; either way the song is read again (the
         * screen showed the write as done). An answer with no flight waiting
         * (one already given up on) says nothing: its title is not known. */
        if (f && err === JOB_UFULL) songFullCard();
        else if (f) showActionPopup(f.edit || 'CAN NOT ASSIGN', ...reasonLines(err));
        m.rev = -1;
        if (f) flightTakenBack(f);
    }
    /* the engine has done this write: believe the next digest — unless
     * something was written after it, whose echo is still on its way */
    if (f && f.wseq === writeSeq) S.songEditMs = -1e9;
    songFlush();
}
/* A flight refused or never answered: what it put on its hold's screen goes
 * (never another hold's). */
function flightTakenBack(f) {
    if (f.refused) f.refused();
    if (f.hold && f.hold === S.songHeld) {
        for (const [t, row, prev] of f.undo) if (f.hold.assigned[t] === row) f.hold.assigned[t] = prev;
        S.screenDirty = true;
    }
}
/* No answer came: said under its own title, and the song read again (the
 * mirror showed it as done). */
function noAnswer(f) {
    showActionPopup(f.lock ? f.lock.fail : f.edit || 'CAN NOT ASSIGN', 'NO ANSWER');
    S.song.rev = -1;
    S.songEditMs = -1e9;
    flightTakenBack(f);
}

/* song_cs: each Session slot's content length in song steps, as the DSP
 * makes a region from it (the clip's resolution, a drum clip's longest
 * lane). 8 tracks x 16 slots. */
function readContent(txt) {
    if (!txt) return;
    const m = S.song;
    if (txt === m.csTxt) return;           /* (the text last taken: nothing to parse) */
    const v = String(txt).trim().split(' ').map((x) => parseInt(x, 10));
    if (v.length !== 8 * SESSION_ROWS || v.some((x) => !(x >= 0))) return;
    m.csTxt = txt;
    if (m.cs && m.cs.every((x, i) => x === v[i])) return;
    m.cs = v;
    S.screenDirty = true;
}

/* Recorded mutes (no UI in this version, but a song may hold them): read in
 * every view, because the song plays on outside Song mode. */
export function songPollMs(txt) {
    clipEdPoll();
    songSyncHidden();
    clipEdPage();
    if (!txt) return;
    const f = String(txt).split(' ').map((x) => parseInt(x, 10));
    if (f.length < 4 || f.some((x) => isNaN(x))) return;
    const m = S.song, full = f[1] === 1;
    if (f[0] !== m.msCount || full !== m.msFull || (f[2] === 1) !== m.rec) S.screenDirty = true;
    m.msCount = f[0]; m.msFull = full; m.rec = f[2] === 1;
    if (f.length >= 6 && f[4] !== m.recSeq) {
        const first = m.recSeq < 0;
        m.recSeq = f[4];
        if (!first) recAnswer(f[5]);
    }
    if (f[3] === m.msRev) return;
    const first = m.msRev < 0;
    m.msRev = f[3];
    if (first) return;
    const mu = host_module_get_param('mute_state'), so = host_module_get_param('solo_state');
    for (let t = 0; t < 8; t++) {
        if (mu) S.trackMuted[t] = mu[t] === '1';
        if (so) S.trackSoloed[t] = so[t] === '1';
    }
    invalidateLEDCache();
    forceRedraw();
}

/* The engine's word on a take or a Capture (song_ms: rec_seq moved, rec_err
 * says why). A take the song ended at its region's edge, or a Record the
 * engine refused, leaves Record off here too; a Capture refused says so. */
function recAnswer(err) {
    if (err === JOB_TAKE_END) {
        disarmRecord();
        showActionPopup('TAKE ENDED', JOB_REASONS[JOB_TAKE_END]);
    } else if (err === JOB_COPY_IDLE) {
        showActionPopup('CAN NOT CAPTURE', JOB_REASONS[JOB_COPY_IDLE]);
    } else if (err === JOB_LINKED) {
        /* Record armed here: it was Record's arm; else a Capture's commit */
        const rec = S.recordArmed;
        if (rec) disarmRecord();
        showActionPopup(rec ? 'CAN NOT RECORD' : 'CAN NOT CAPTURE', JOB_REASONS[JOB_LINKED]);
    } else return;
    invalidateLEDCache();
    forceRedraw();
}

/* The Session sync never reads a hidden row (a unique region's copy), so the
 * UI holds what it shows of one only from here: the clip the active track is
 * on, when that clip or the song changes. And a row released while stopped
 * moves its track off it in the engine, which the transport poll reports only
 * while playing — but the poll's state_snapshot carries every track's clip
 * either way (songSnapClips), so this reads nothing of its own: a blocking
 * read per track per poll cost up to half a poll. A linked region plays a
 * Session slot (< 16): nothing here. */
const snapClip = [-1, -1, -1, -1, -1, -1, -1, -1];
export function songSnapClips(v) {
    for (let t = 0; t < 8; t++) {
        const c = parseInt(v[9 + t], 10);
        snapClip[t] = c >= 0 ? c : -1;
    }
}
function songSyncHidden() {
    if (!S.playing) {
        for (let t = 0; t < 8; t++) {
            if (S.trackActiveClip[t] < CLIP_HID0) continue;
            const c = snapClip[t];
            if (c < 0) continue;
            if (c !== S.trackActiveClip[t]) {
                S.trackActiveClip[t] = c;
                S.lastDspActiveClip[t] = c;
                refreshPerClipBankParams(t);
                forceRedraw();
            }
        }
    }
    const t = S.activeTrack, c = S.trackActiveClip[t];
    if (c < CLIP_HID0) { S.songHidKey = ''; return; }
    const key = t + ':' + c + ':' + S.song.rev;
    if (key === S.songHidKey) return;
    S.songHidKey = key;
    if (S.trackPadMode[t] === 1) {       /* its lanes are read through the active clip */
        S.pendingDrumResync = 2;
        S.pendingDrumResyncTrack = t;
        return;
    }
    syncClipsTargeted('m ' + t + ' ' + c);
    const ls = host_module_get_param('t' + t + '_c' + c + '_loop_start');
    if (ls !== null && ls !== undefined && ls !== '') S.clipLoopStart[t][c] = parseInt(ls, 10) | 0;
    S.screenDirty = true;
}

/* Outside the song world the position is still read: the song plays on there,
 * and hold Note/Session + Play (back to the song) needs to know it is. */
export function songPollPos(get) {
    if (!S.songView) readPosition(get);
}

/* The playing position: "run pos off". Read before the echo guard: it is the
 * engine's own, and no local edit predicts it. */
function readPosition(get) {
    const p = get('song_pos');
    if (!p) return;
    const f = String(p).split(' ').map((x) => parseInt(x, 10));
    if (f.length !== 3 || f.some((x) => isNaN(x))) return;
    const m = S.song, run = f[0] === 1;
    if (run === m.run && f[1] === m.pos && f[2] === m.off) return;
    const stepMoved = Math.floor(f[1] / S.songZoom) !== Math.floor(m.pos / S.songZoom);
    m.run = run; m.pos = f[1]; m.off = f[2];
    S.screenDirty = true;
    if (stepMoved) invalidateLEDCache();
    /* Follow: Track View's Seq Follow, the one device-wide switch (ui_prefs),
     * by its rules — [<] [>] while it plays pause it until the transport
     * stops. And not while a step, Loop, Copy or Delete is held: their next
     * tap is a place on this page */
    if (run && followActive() && !S.songHeld && !S.songLoopHold && !S.copyHeld && !S.deleteHeld) {
        const pg = Math.floor(m.pos / (16 * S.songZoom));
        if (pg !== S.songPage) { S.songPage = pg; invalidateLEDCache(); }
    }
}

let writeSeq = 0;                  /* every song write that leaves, in order */
function songWrite(key, val) {
    S.songEditMs = nowMs();
    writeSeq++;
    host_module_set_param(key, String(val));
}
/* An edit of the regions (song_len, song_clr, song_ins, song_rm): queued with
 * the links, one a poll, each waiting for the answer to the one before (the
 * engine answers every edit at once), so two edits in one tick never
 * coalesce and a refusal is known to be its own — said under `title`. */
function songEdit(title, key, val) {
    linkWrite(key, val, { edit: title, key });
}
/* The jobs that run only with the transport stopped and take every input
 * while they run (Josh, 2026-11-30): Merge, Make unique (and Flatten, which
 * has no gesture in this version). A flight's `lock` says what the screen
 * says: `card` while it runs, `done` (with `name`) when it is in, `fail` when
 * the wait for its answer gives up. */
const lockOf = (card, done, fail, name) => ({ card, done, fail, name: name || null });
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
/* MERGING / MAKING UNIQUE on the screen for the whole of it (Josh,
 * 2026-11-30), held a little at a time: the card goes by itself once the
 * job is over. */
function lockCard() {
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
function editPending(but) {
    const counts = (f) => !!(f && f.edit) && !(but && f.key === but);
    return counts(linkInFlight) || linkQ.some((e) => counts(e.flight));
}

/* The link keys go out through a queue, one per poll, and a link waits for
 * the DSP's answer to the one before (readJobs): two writes to the SAME key
 * before the param lane drains keep only the last, and an answer must be
 * known to be its own link's. song_link_done rides the same queue, so it can
 * never overtake the links it ends. (song_play is sent at once: Play is not
 * an edit, so the DSP keeps a new region growing across it, and a link that
 * lands after it re-places under the playhead.) */
const linkQ = [];
let linkSentTick = -1, linkInFlight = null;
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
function linkWrite(key, val, flight) {
    S.songEditMs = nowMs();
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
    S.songEditMs = nowMs();
    writeSeq++;
    if (e.flight) { linkInFlight = e.flight; linkInFlight.ms = nowMs(); linkInFlight.wseq = writeSeq; }
    host_module_set_param(e.key, e.val);
}
/* A song edit queued or not answered yet: its answer is read in every view. */
export function songEditsOut() { return !!(linkInFlight || linkQ.length); }
/* A project switch: whatever was queued belonged to the last one. */
export function songDropQueue() {
    linkQ.length = 0;
    linkInFlight = null;
    songBakeDrop();
}

/* ---- the timeline -------------------------------------------------------- */

/* The first song step a step button shows. */
export function songStepPos(k) { return (S.songPage * 16 + k) * S.songZoom; }
/* A step button's song steps: [a, b). */
function stepSpan(k) { const a = songStepPos(k); return [a, a + S.songZoom]; }
const srEnd = (w) => w.start + w.len;
/* The region over song step `pos`, or -1. */
export function songRegionAt(pos) {
    const sr = S.song.sr;
    for (let i = 0; i < sr.length; i++) {
        if (pos < sr[i].start) return -1;
        if (pos < srEnd(sr[i])) return i;
    }
    return -1;
}
/* Where a step points: the region its LED shows (stepRegion — one that
 * starts inside the step first, at 2-, 4- and 8-bar zoom too), at that
 * region's start; else the step's first song step. So the step a gesture
 * acts on is the one it lights. */
function stepTarget(k) {
    const [a, b] = stepSpan(k);
    const r = stepRegion(a, b);
    return r && r.start ? r.w.start : a;
}
function lastPage() {
    const span = 16 * S.songZoom;
    return Math.max(0, Math.min(Math.floor((SONG_MAX_STEPS - 1) / span), Math.ceil(Math.max(1, S.song.len) / span)));
}

/* A region's name: S<row> when its links all come from one Session row, MIX
 * when they do not; U<n> unique (a merged region too, and one saved
 * while a Merge still baked: one kind of region now), n its place in the song. */
export function songRegionName(w, i) {
    if (w.flags & (SR_UNIQUE | SR_BAKED)) return 'U' + (i + 1);
    let row = -1;
    for (let t = 0; t < 8; t++) {
        if (!((w.tracks >> t) & 1) || w.slot[t] < 0) continue;
        if (row < 0) row = w.slot[t];
        else if (row !== w.slot[t]) return 'MIX';
    }
    return row < 0 ? '' : 'S' + (row + 1);
}

/* 'BAR 17', or 'BAR 17.3' off the bar line. */
function posText(p) {
    const beat = Math.floor((p % SONG_BAR) / 4);
    return 'BAR ' + (Math.floor(p / SONG_BAR) + 1) + (p % SONG_BAR ? '.' + (beat + 1) : '');
}
const barBeat = (p) => (Math.floor(p / SONG_BAR) + 1) + '.' + (Math.floor((p % SONG_BAR) / 4) + 1);
/* [a, b) as words: BAR 9, BARS 9-16, or 9.1-10.4 off the bar lines. */
function spanText(a, b) {
    if (a % SONG_BAR === 0 && b % SONG_BAR === 0)
        return b - a <= SONG_BAR ? 'BAR ' + (a / SONG_BAR + 1) : 'BARS ' + (a / SONG_BAR + 1) + '-' + b / SONG_BAR;
    return barBeat(a) + '-' + barBeat(b - 1);
}
/* A length in song steps: 4 BARS, 3 BEATS, 2 STEPS. */
export function songLenText(n) {
    if (n > 0 && n % SONG_BAR === 0) { const b = n / SONG_BAR; return b + (b === 1 ? ' BAR' : ' BARS'); }
    if (n > 0 && n % 4 === 0) { const b = n / 4; return b + (b === 1 ? ' BEAT' : ' BEATS'); }
    return n + (n === 1 ? ' STEP' : ' STEPS');
}

/* ---- entering and leaving ------------------------------------------------ */

/* Into the song world. The caller has the clip world's view in S.sessionView
 * and does the view cleanup after. */
export function songEnter() {
    /* from the region clip editor: back to the song, the clip world's view kept */
    if (S.songClipEd) { songClipEdExit(true); return; }
    S.clipWorldSession = S.sessionView;
    songReturn();
}

/* Into the song world, leaving the clip world's view to come back to as it
 * is (hold Note/Session + Play, from the song world). */
export function songReturn() {
    S.songView = true;
    S.sessionView = false;
    /* Loop is the song's here: a Loop / perf hold from the view before is over */
    S.loopHeld = false;
    S.loopJogActive = false;
    songResetHolds();
    S.songEditMs = -1e9;
    S.song.rev = -1;                        /* whatever the DSP holds, read it */
    songPoll((k) => host_module_get_param(k));
}

/* Out of the song world. The caller puts the clip world's view back. */
export function songLeave() {
    S.songView = false;
    songResetHolds();
    songClipEdExit(false);
}

function songResetHolds() {
    if (S.songHeld && S.songHeld.linked) linkWrite('song_link_done', '');
    S.songHeld = null;
    S.songMenu = false;
    S.songConfirm = null;
    S.songDlg = null;
    S.songLoopHold = null;
}

/* Note/Session with something open in the song world: it all closes. */
export function songCloseOpen() {
    songResetHolds();
}

/* The song world sits on Track View: anything that moved the view to Session
 * without passing through Note/Session ends it. */
function songLive() {
    if (!S.songView) return false;
    if (S.sessionView) { songLeave(); return false; }
    return true;
}
function songAtRest() {
    return atRestUnderSong() && !S.bankMapUp;
}

/* ---- LEDs ---------------------------------------------------------------- */

/* A region's step color: one of the pad palette's colors that has a dim
 * twin (the palette's bright 1..26, dim at 63 + 2i), or White (dim: the light
 * grey). 0 is the region's kind's default: a unique region white, a linked
 * one green. Brightness says start (bright) or continuation (dim). */
export const SONG_LINKED_GREEN = 11;
export const SONG_COLORS = [
    { c: 0, name: 'Default' }, { c: White, name: 'White' },
    { c: 1, name: 'Red' }, { c: 2, name: 'Deep Red' }, { c: 3, name: 'Orange' }, { c: 4, name: 'Rust' },
    { c: 5, name: 'Amber' }, { c: 6, name: 'Brown' }, { c: 7, name: 'Yellow' }, { c: 8, name: 'Gold' },
    { c: 9, name: 'Lime' }, { c: 10, name: 'Spring' }, { c: 11, name: 'Green' }, { c: 12, name: 'Olive' },
    { c: 13, name: 'Mint' }, { c: 14, name: 'Sea Green' }, { c: 15, name: 'Teal' }, { c: 16, name: 'Sky' },
    { c: 17, name: 'Blue' }, { c: 18, name: 'Deep Blue' }, { c: 19, name: 'Indigo' }, { c: 20, name: 'Navy' },
    { c: 21, name: 'Periwinkle' }, { c: 22, name: 'Violet' }, { c: 23, name: 'Purple' }, { c: 24, name: 'Plum' },
    { c: 25, name: 'Crimson' }, { c: 26, name: 'Magenta' },
];
export function songColorName(c) {
    const e = SONG_COLORS.find((x) => x.c === (c | 0));
    return e ? e.name : String(c);
}
/* The color a region shows (bright). */
export function songRegionColor(w) {
    const c = w.color | 0;
    if (c) return c;
    return isUnique(w) ? White : SONG_LINKED_GREEN;
}
/* A bright color's dim twin. */
export function songDimColor(c) {
    if (c === White) return LightGrey;
    if (c >= 1 && c <= 26) return 63 + 2 * c;
    return c;
}

/* The region a step shows: one starting in it first, else one continuing
 * through it. { w, start } or null. */
function stepRegion(a, b) {
    let cont = null;
    for (const w of S.song.sr) {
        if (w.start >= b || srEnd(w) <= a) continue;
        if (w.start >= a) return { w, start: true };
        if (!cont) cont = { w, start: false };
    }
    return cont;
}

/* What the Loop view shows: while a first step is held and nothing tapped
 * yet, what its release would set; otherwise the song's loop (on or off). */
function loopSpan() {
    const l = S.songLoopHold, m = S.song;
    if (l && l.a && !l.fired) return l.a;
    return m.loopSet ? [m.loopA, m.loopB] : null;
}

/* The held step blinks at this rate; the steps inside the song loop at rest
 * blink at half of it, so the two never read as one. */
const HOLD_BLINK_MS = 220, LOOP_BLINK_MS = 2 * HOLD_BLINK_MS;
const blink = () => Math.floor(S.clockMs / HOLD_BLINK_MS) % 2 === 1;
const loopBlink = () => Math.floor(S.clockMs / LOOP_BLINK_MS) % 2 === 1;

/* A step.
 *   Loop held: the loop's steps lit in their regions' colors at full
 *   brightness (a gap inside it dim white), every other step dark; the held
 *   step blinks.
 *   At rest: a region's color, bright where it starts, dim through it, a gap
 *   dark. With the loop on, the steps inside it blink (that color and dark,
 *   a gap dim white and dark). The held step blinks faster; the playhead is
 *   White, steady — on a white step it shows as the step dark. */
export function songStepColor(k) {
    const m = S.song, [a, b] = stepSpan(k);
    const r = stepRegion(a, b);
    const bright = r ? songRegionColor(r.w) : LED_OFF;
    const own = r ? (r.start ? bright : songDimColor(bright)) : LED_OFF;
    const h = S.songHeld, l = S.songLoopHold;
    const held = (h && h.pos >= a && h.pos < b) || (l && l.a && !l.fired && l.a[0] === a);   /* (the first step, until the last is tapped) */
    if (held) return blink() ? (r ? bright : White) : LED_OFF;
    /* the copy source: White and off, as every copy source blinks
     * (UI_LANGUAGE §7) — on the step that lights its start */
    const c = S.copySrc;
    if (S.copyHeld && isSongCopy(c) && c.start >= a && c.start < b) return blink() ? White : LED_OFF;
    if (l) {
        const s = loopSpan();
        if (!s || b <= s[0] || a >= s[1]) return LED_OFF;
        return r ? bright : LightGrey;
    }
    if (m.run && m.pos >= a && m.pos < b) return bright === White ? LED_OFF : White;
    if (m.loopSet && m.loopOn && a < m.loopB && b > m.loopA)
        return loopBlink() ? (r ? own : LightGrey) : LED_OFF;
    return own;
}

/* The Loop button in the song world: blinks with the loop's steps (white /
 * the button's dim grey) while the song loop is on, dim while it is off
 * (Josh, 2026-12-01: "when song loop is on, loop button needs to blink"). */
const LOOP_BTN_DIM = 60;                 /* Loop's own dim grey (drainLedInit) */
export function songLoopButtonColor() {
    return S.song.loopSet && S.song.loopOn && loopBlink() ? White : LOOP_BTN_DIM;
}

/* Are the steps the song's right now? Not while something is open over the
 * song (its handler owns them) or Shift is down (the step shortcuts). */
export function songStepsOwned() {
    return S.songView && !S.sessionView && !S.shiftHeld && songAtRest();
}

export function paintSongSteps() {
    for (let k = 0; k < 16; k++) setLED(16 + k, songStepColor(k));
}

/* While a step is held the pads show the held region (songHeldGrid, painted
 * by ui_leds); otherwise they are the instrument's. */
export function songGridUp() {
    return !!(S.songView && !S.sessionView && S.songHeld);
}
/* What the pads show under a held step (Josh, 2026-12-02): in a unique
 * region its copies on the top row — a track in it in its color, one not in
 * it off — the rows below grey (a unique region takes no Session clip after
 * it is made); otherwise the Session grid, each track's clip in the region
 * bright and the other clips dim. `uq`, and `has(t, row)`: track t's clip of
 * Session row `row` is in the region (any row, in a unique one). */
export function songHeldGrid() {
    const h = S.songHeld;
    if (!h) return null;
    /* Copy in (Note/Session on a unique region's hold): the Session grid,
     * what this hold copied bright, every other clip dim */
    if (h.copy) return { uq: false, copy: true, has: (t, row) => h.assigned[t] === row };
    const i = holdRegion(h), w = i >= 0 ? S.song.sr[i] : null;
    const uq = isUnique(w);
    return { uq, has: (t, row) => uq ? trackHas(w, t) : (trackHas(w, t) && w.slot[t] === row) || h.assigned[t] === row };
}

/* The side buttons: the scenes a held step can link (a row with a clip);
 * none in a unique region. */
export function songSideColor(sceneIdx) {
    if (!S.songHeld || songHeldGrid().uq) return LED_OFF;
    for (let t = 0; t < 8; t++) if (trackClipHasContent(t, sceneIdx)) return DarkGrey;
    return LED_OFF;
}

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

/* A song screen's title: LOOP after it while the song loop is on. */
export function songTitle(base) {
    const m = S.song;
    return m.loopSet && m.loopOn ? base + '  LOOP' : base;
}

/* Where the song is: the playhead while it plays, else where Play starts it. */
function headerRight() {
    const m = S.song;
    const pos = m.run ? m.pos : (m.loopSet && m.loopOn ? m.loopA : 0);
    if (S.songZoom === SONG_BAR) return 'BAR ' + (Math.floor(pos / SONG_BAR) + 1) + '/' + Math.max(1, Math.ceil(m.len / SONG_BAR));
    return ZOOM_NAMES[S.songZoom] + '  ' + barBeat(pos);
}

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

/* A Session clip's length in song steps, as the DSP makes a region from it
 * (song_cs); until that is read, the clip's length at its resolution. */
function clipSteps(t, slot) {
    const cs = S.song.cs;
    if (cs) return cs[t * SESSION_ROWS + slot] | 0;
    const len = S.clipLength && S.clipLength[t] ? S.clipLength[t][slot] | 0 : 0;
    const tps = S.clipTPS && S.clipTPS[t] ? S.clipTPS[t][slot] || 24 : 24;
    return len > 0 ? Math.ceil(len * tps / 24) : 0;
}

export const SONG_STRIP_Y = 10, SONG_LANE_Y = 19, SONG_LANE_H = 5;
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
        const unique = !!(w.flags & (SR_UNIQUE | SR_BAKED));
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
    kitHudTap('SongOverview', hud);
}

/* What of a held region is linked to empty clips: EMPTY when all of it,
 * else how many of its tracks. A unique region's clips are its own. */
function emptyTag(w) {
    if (w.flags & (SR_UNIQUE | SR_BAKED)) return '';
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
    drawKitHintRow(MV_FOOTER_Y, [['RELEASE', 'DONE']]);
}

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
const isUnique = (w) => !!(w && (w.flags & (SR_UNIQUE | SR_BAKED)));
/* The menu's selection is a row, not a place in the list: rows come and go
 * (the transport starting takes Merge and Make unique away), and a click
 * must never land on the row that slid into the place of one that went. A
 * selected row that went selects nothing: the click does nothing. */
function menuSel(h, rows) {
    const at = rows.findIndex((r) => r.id === h.menu.id);
    return at >= 0 ? at : h.menu.id ? -1 : Math.min(h.menu.sel, rows.length - 1);
}
function regionRows(i) {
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

const holdAssigned = (h) => h.assigned.some((x) => x >= 0);
/* The region a hold is on: the one that started where it did when the step
 * went down (a resize keeps its start), or -1. */
function heldRegion(h) {
    return h && h.rs >= 0 ? S.song.sr.findIndex((w) => w.start === h.rs) : -1;
}
/* The region a held step's clips go into: the one over its place, as a link
 * goes there (a new hold's once its first clip made it and the song shows
 * it; none after a resize cut the region short of the step). */
function holdRegion(h) {
    return songRegionAt(h.pos);
}
const regionLabel = (w, i) => songRegionName(w, i) || 'REGION';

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
    drawKitHintRow(MV_FOOTER_Y, edit ? [['JOG', 'COLOR'], ['CLICK', 'DONE']]
        : isUnique(w) ? [[HINT_MENU_KEY, 'COPY IN'], ['PAD', 'TAKE OUT']]
        : [['STEP', 'LENGTH']]);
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

function combineSpan(i, j) {
    const m = S.song, lo = Math.min(i, j), hi = Math.max(i, j);
    return [m.sr[lo].start, srEnd(m.sr[hi])];
}
/* The mirror, ahead of the DSP's answer (the echo guard keeps it until the
 * digest has the edit): each mirrors the engine's own rule. */
function mirrorLen() {
    const sr = S.song.sr;
    S.song.len = sr.length ? srEnd(sr[sr.length - 1]) : 0;
}
/* A place after `by` steps were inserted (by > 0) or removed (by < 0) at `at`. */
function posAfter(x, at, by) {
    if (x < at) return x;
    if (by < 0 && x < at - by) return at;
    return x + by;
}
function mirrorShift(at, by) {
    const m = S.song, out = [];
    for (const w of m.sr) {
        const e = srEnd(w);
        if (by > 0 && w.start < at && e > at) {
            out.push(Object.assign({}, w, { len: at - w.start }));
            out.push(Object.assign({}, w, { id: -1, start: at + by, len: e - at, slot: w.slot.slice() }));
            continue;
        }
        const a = posAfter(w.start, at, by), b = posAfter(e, at, by);
        if (b > a) out.push(Object.assign({}, w, { start: a, len: b - a }));
    }
    m.sr = out;
    if (m.loopSet) {
        m.loopA = posAfter(m.loopA, at, by); m.loopB = posAfter(m.loopB, at, by);
        if (m.loopB <= m.loopA) { m.loopSet = m.loopOn = false; m.loopA = m.loopB = 0; }
    }
    mirrorLen();
}
function edited() {
    S.screenDirty = true;
    invalidateLEDCache();
    forceRedraw();
}

/* Hold a region's step + tap step k: the region ends where k ends — but a
 * region two steps long, its second step tapped, ends after its first. A step
 * before its start does nothing; the next region's start (or the song's end)
 * stops it, and says so. */
function resize(k) {
    const h = S.songHeld, m = S.song, i = heldRegion(h);
    h.used = true;
    if (i < 0) { makeEmpty(h, k); return; }
    const w = m.sr[i], [a, b] = stepSpan(k);
    if (b <= w.start) return;
    if (editPending()) { showActionPopup('CAN NOT RESIZE', 'TAP AGAIN'); return; }
    /* a region two steps long, its second step tapped: down to its first
     * step alone (Josh, 2026-12-03) — else no tap could make it one step */
    const two = b === w.start + w.len && a > w.start && a - S.songZoom <= w.start;
    let len = Math.max(4, (two ? a : b) - w.start);    /* a beat at least */
    const next = m.sr[i + 1];
    const room = Math.min(next ? next.start - w.start : Infinity, SONG_MAX_STEPS - w.start);
    const cut = len > room;
    if (cut) len = room;
    if (len !== w.len) {
        songEdit('CAN NOT RESIZE', 'song_len', w.start + ' ' + len);
        w.len = len;
        mirrorLen();
    }
    /* cut short before the held step: the menu was that region's, and its
     * Insert would land in the gap */
    if (h.menu && h.pos >= w.start + len) h.menu = null;
    showActionPopup(cut ? 'LENGTH TO NEXT' : 'LENGTH', songLenText(len));
    edited();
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
    if (editPending()) { showActionPopup('CAN NOT MAKE', 'TAP AGAIN'); return; }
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
    edited();
}

/* Delete region i: at once when nothing follows it, else ask about the gap. */
function startDelete(i) {
    /* whether a region follows is the DSP's answer while an edit is on its
     * way (that edit may yet be refused): a Delete meanwhile — two steps of
     * one chord — is not taken */
    if (editPending()) { showActionPopup('CAN NOT DELETE', 'TAP AGAIN'); return; }
    const m = S.song, w = m.sr[i], name = regionLabel(w, i);
    if (i + 1 < m.sr.length) {
        S.songDlg = { kind: 'gap', sel: 0, start: w.start, name };
        edited();
        return;
    }
    deleteRegion(w.start, w.len, false);
    showActionPopup('DELETED', name);
}
/* Close the gap = the region's steps removed from the song (everything after
 * moves left, the loop with it); leave it = only the region cleared. Scenes
 * and Session clips are never touched. */
function deleteRegion(start, len, ripple) {
    if (ripple) {
        songEdit('CAN NOT DELETE', 'song_rm', '-1 ' + start + ' ' + len);
        mirrorShift(start, -len);
    } else {
        songEdit('CAN NOT DELETE', 'song_clr', '-1 ' + start + ' ' + (start + len));
        S.song.sr = S.song.sr.filter((w) => w.start !== start);
        mirrorLen();
    }
    edited();
}

/* Insert...: a length on the jog in steps of the zoom, from one step, up to
 * what the song has room for. */
function openInsert(at) {
    if (editPending()) { showActionPopup('CAN NOT INSERT', 'TAP AGAIN'); return; }
    const z = S.songZoom, cap = Math.floor((SONG_MAX_STEPS - S.song.len) / z) * z;
    if (cap < z) { showActionPopup('CAN NOT INSERT', 'SONG FULL', '999 BARS'); return; }
    S.songDlg = { kind: 'insert', at, z, n: z, cap };
    edited();
}
/* Empty steps in at `at`; a region across it splits there and the gap opens
 * between its halves, both still linked (the engine's song_ins). */
function doInsert(g) {
    songEdit('CAN NOT INSERT', 'song_ins', '-1 ' + g.at + ' ' + g.n);
    mirrorShift(g.at, g.n);
    showActionPopup('INSERTED', songLenText(g.n));
    edited();
}

/* Split here: the region in two at the held step (on the beat — a step is a
 * beat at the finest zoom); the first half stays as it was. A linked
 * region's second half stays linked to the same clips (Josh, 2026-12-03, as
 * Insert keeps links); a unique region's is unique. At the region's start or
 * end there is nothing to split. */
function doSplit(i, pos) {
    const m = S.song, w = m.sr[i], cut = pos - pos % 4;
    if (cut <= w.start || cut >= srEnd(w)) { showActionPopup('CAN NOT SPLIT', 'AT THE START'); return; }
    if (editPending()) { showActionPopup('CAN NOT SPLIT', 'TAP AGAIN'); return; }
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
function doUnique(i, then) {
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
function doMerge(i, j) {
    if (i < 0 || j < 0 || i === j || S.playing) return;
    if (editPending()) { showActionPopup('CAN NOT MERGE', 'TAP AGAIN'); return; }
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
 * One linked region alone: made unique. Asked first (no undo). */
function flattenSong() {
    const m = S.song, n = m.sr.length;
    if (S.playing) { showActionPopup('CAN NOT FLATTEN', 'TRANSPORT RUNNING'); return; }
    if (!n) { showActionPopup('FLATTEN SONG', 'THE SONG IS EMPTY'); return; }
    if (n === 1 && isUnique(m.sr[0])) { showActionPopup('FLATTEN SONG', 'ALREADY ONE REGION'); return; }
    if (editPending()) { showActionPopup('CAN NOT FLATTEN', 'TAP AGAIN'); return; }
    if (n === 1) { doUnique(0); return; }
    combineRange(0, n - 1, lockOf('FLATTENING', 'FLATTENED', 'CAN NOT FLATTEN'));
    edited();
}

/* Color: the region's color, written as the jog turns (the steps show it
 * at once). A turn is folded into the color write queued last for the same
 * place, so a spun jog sends one write, not one per detent — but only when
 * nothing is queued after that write: an edit after it (an insert, a split)
 * may change which region starts there, so the turn goes after it instead. */
function colorWrite(start, c) {
    const val = start + ' ' + c;
    const e = linkQ[linkQ.length - 1];
    if (e && e.key === 'song_color' && e.val.split(' ')[0] === String(start)) { e.val = val; S.songEditMs = nowMs(); return; }
    songEdit('CAN NOT COLOR', 'song_color', val);
}
function colorTurn(i, d) {
    const w = S.song.sr[i];
    /* a turn behind another edit is dropped, and says so: the next one goes */
    if (editPending('song_color')) { showActionPopup('CAN NOT COLOR', 'TURN AGAIN'); return; }
    let at = SONG_COLORS.findIndex((x) => x.c === (w.color | 0));
    if (at < 0) at = 0;
    const nx = Math.max(0, Math.min(SONG_COLORS.length - 1, at + (d > 0 ? 1 : -1)));
    if (nx === at) return;
    w.color = SONG_COLORS[nx].c;
    colorWrite(w.start, w.color);
    edited();
}

/* The menu's choice. The hold ends here: what it opens outlives the step —
 * except Color, which a click starts and ends on the held step. */
function regionDo() {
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
    edited();
}

/* ---- copy / cut / paste ---------------------------------------------------
 * dAVEBOx's Copy: hold Copy, tap the source, tap where it goes. The source
 * lives in S.copySrc, which letting go of Copy clears. A paste lands at the
 * step tapped. */
const isSongCopy = (c) => !!c && (c.kind === 'song_region' || c.kind === 'cut_song_region');
function copyStep(k) {
    const src = S.copySrc;
    if (src && !isSongCopy(src)) return;                 /* another kind of copy: not mixed */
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
    if (editPending()) { showActionPopup('NOT PASTED', 'TAP AGAIN'); return; }
    const m = S.song, i = m.sr.findIndex((x) => x.start === src.start);
    if (i < 0) { S.copySrc = null; showActionPopup('NOT PASTED', 'REGION MOVED'); return; }
    const w = m.sr[i], cut = src.kind === 'cut_song_region';
    if (at + w.len > SONG_MAX_STEPS) { showActionPopup('CAN NOT PASTE', 'PAST THE END'); return; }
    if (cut && at === w.start) return;                   /* moved onto itself */
    const g = { kind: 'paste', sel: 1, src: w.start, at, len: w.len, cut, name: regionLabel(w, i) };
    if (m.sr.some((x) => !(cut && x === w) && x.start < at + w.len && srEnd(x) > at)) {
        S.songDlg = g;                                   /* Extend is the default (the mockup's) */
        edited();
        return;
    }
    doPaste(g, 0);
}
/* mode 0 Overwrite, 1 Extend. The song is read again once the engine has it. */
function doPaste(g, mode) {
    songEdit('CAN NOT PASTE', 'song_paste', g.src + ' ' + g.at + ' ' + mode + ' ' + (g.cut ? 1 : 0));
    S.song.rev = -1;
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
    edited();
}

/* The hold becomes the menu once it is a hold: past the threshold, on a
 * region, nothing else done with it. */
function holdTick() {
    const h = S.songHeld;
    if (h && h.arm && !copyArmed(h)) { h.arm = null; S.screenDirty = true; }
    if (h && h.out && !outArmed(h)) { h.out = null; S.screenDirty = true; }
    if (!h || h.menu || h.used || holdAssigned(h) || songModalUp() || S.songLoopHold) return;
    if (nowMs() - h.t0 < STEP_HOLD_MS || heldRegion(h) < 0) return;
    h.menu = { sel: 0 };
    S.screenDirty = true;
}

function dlgCC(d1, d2) {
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
    if (!m.sr.length) { drawKitPrompt('SONG', ['EMPTY', 'HOLD A STEP, TAP A CLIP'], null); return; }
    drawOverview(-1);
}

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
const trackHas = (w, t) => !!(w && ((w.tracks >> t) & 1));
function openClipEd(i) {
    const w = S.song.sr[i], t = S.activeTrack, name = regionLabel(w, i);
    /* a region an edit just made or moved is the engine's answer away from
     * having its id: not opened blind (tap again once it is in) */
    if (editPending() || !(w.id > 0)) { showActionPopup('CAN NOT EDIT', 'TAP AGAIN'); return; }
    if (!trackHas(w, t)) {
        /* a unique region: the track gets an empty clip of its own there, as
         * long as the region, and the editor opens on it (Josh, 2026-12-02:
         * an empty region filled from here) — not an Audio track's, which
         * Record never fills */
        if (isUnique(w) && S.trackPadMode[t] !== 3 && S.trackPadMode[t] !== 4) { blankClip(w, name, t); return; }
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
/* Track t's empty clip in unique region w (song_blank), then the editor on it. */
function blankClip(w, name, t) {
    const id = w.id;
    const then = () => {
        const v = S.song.sr.find((x) => x.id === id);
        if (!v) return;
        v.tracks |= 1 << t; v.slot[t] = -1;
        S.song.rev = -1;                         /* (read the song again) */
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
              { edit: 'CAN NOT EDIT', then, lock: lockOf('NEW CLIP', 'TRACK ' + (t + 1) + ' NEW CLIP', 'CAN NOT EDIT', 'IN REGION ' + name) });
    lockCard();
}
/* The prompt's answer, for the track it asked about. */
function clipEdChoose(g) {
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
    songResetHolds();
    S.songClipEd = { id: w.id, start: w.start, len: w.len, t, name, sync: EDIT_SYNC_POLLS, was: S.playing, page: false,
                     ok: [t] };          /* tracks whose linked clip was agreed to (the prompt) */
    S.songView = false;
    S.sessionView = false;
    host_module_set_param('song_aud', w.start + ' ' + (w.start + w.len));
    host_module_set_param('song_edit', t + ' ' + w.id);
    if (S.playing) host_module_set_param('song_play', String(w.start));   /* it always jumps */
    showActionPopup('EDIT ' + name, 'T' + (t + 1) + (isUnique(w) ? '' : ' LINKED'));
    invalidateLEDCache();
    forceRedraw();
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
    invalidateLEDCache();
    forceRedraw();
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
function clipEdPoll() {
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
            if (isUnique(w) && S.trackPadMode[t] !== 3 && S.trackPadMode[t] !== 4) blankClip(w, e.name, t);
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
    const t = e.t, v = host_module_get_param('t' + t + '_active_clip');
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
/* The editor onto track t's clip in its region; a take armed on t is armed
 * again after it, so the engine (which refuses a linked clip until it knows
 * the editor is on it) takes it. */
function clipEdOpenTrack(e, t) {
    host_module_set_param('song_edit', t + ' ' + e.id);
    if (S.recordArmed && S.recordArmedTrack === t && !S.recordCountingIn) host_module_set_param('t' + t + '_recording', '1');
}
/* The linked prompt over the editor, answered. */
function clipEdLinkAnswer(g, yes) {
    const e = S.songClipEd;
    if (!e) return;
    if (yes) { e.ok.push(g.t); clipEdOpenTrack(e, g.t); e.sync = EDIT_SYNC_POLLS; return; }
    /* not agreed: back to the track before */
    e.t = g.prev;
    if (S.activeTrack !== g.prev) _switchActiveTrack(g.prev);
    invalidateLEDCache();
    forceRedraw();
}
function clipEdPage() {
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
    if (S.songDlg || editPending()) return true;   /* (the prompt first; one edit at a time) */
    /* (a take, or its count-in, is on the clip it has) */
    if (S.recordArmed || S.recordCountingIn) { showActionPopup('NOT WHILE RECORDING'); return true; }
    if (!w) { showActionPopup('REGION CHANGED'); return true; }
    if (trackHas(w, t) && w.slot[t] === row) return true;   /* (the clip it has: nothing to do) */
    /* an empty clip too: the region's length is fixed, so it is one to fill here */
    S.songDlg = { kind: 'assign', inEd: true, t, row, id: e.id };
    invalidateLEDCache();
    forceRedraw();
    return true;
}
/* The switch prompt's input: the same side button switches, another asks
 * about its own clip, Back cancels; the rest waits under it. */
function assignCC(g, d1, d2) {
    if (d1 === MoveBack) {
        if (d2 === 0) { S.songDlg = null; invalidateLEDCache(); forceRedraw(); }
        return true;
    }
    if (d1 >= 40 && d1 <= 43 && d2 > 0) {
        S.songDlg = null;
        invalidateLEDCache();
        forceRedraw();
        if (S.sessionView) return true;          /* (Session View: these are scene buttons there) */
        /* a press with a modifier held is not an answer: it cancels */
        if (S.deleteHeld || S.copyHeld || S.captureHeld || S.muteHeld || S.loopHeld) return true;
        if (S.shiftHeld && (d1 === 40 || d1 === 43)) {   /* Shift + top or bottom: the rows scroll, as in Track View */
            const nr = d1 === 43 ? S.sceneRow - 1 : S.sceneRow + 1;
            if (nr >= 0 && nr <= SESSION_ROWS - 4) S.sceneRow = nr;
            return true;
        }
        const row = S.sceneRow + (3 - (d1 - 40));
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
        S.song.rev = -1;                         /* (read the song again) */
        const d = S.songClipEd;
        if (!d || d.id !== id || d.t !== t) return;   /* (left it, or another track, meanwhile) */
        if (d.ok.indexOf(t) < 0) d.ok.push(t);
        clipEdOpenTrack(d, t);
        d.sync = EDIT_SYNC_POLLS;
        invalidateLEDCache();
        forceRedraw();
    };
    /* the editor does not read the song while nothing is asked: the answer
     * count it last saw may be old, and a move it missed would pass for this
     * edit's answer — read afresh first (songFlush waits for it) */
    S.song.jseq = -1;
    linkWrite('song_link', e.start + ' ' + t + ' ' + row + ' 1',      /* (1: an empty clip is linked too) */
              { edit: 'NOT SWITCHED', then,
                lock: lockOf('SWITCHING', 'TRACK ' + (t + 1) + ' -> CLIP ' + L, 'NOT SWITCHED', 'IN REGION ' + e.name) });
    lockCard();
}
/* The switch prompt: the header says what changes, the body what it means. */
function drawAssignDialog(g) {
    drawKitPrompt('TRACK ' + (g.t + 1) + ' -> CLIP ' + clipLetter(g.row), ['SHARED WITH SESSION', 'PRESS AGAIN TO SWITCH'], [['BACK', 'CANCEL']]);
}
/* The side button the prompt is about blinks. */
export function songAssignRow() {
    const g = S.songDlg;
    return S.songClipEd && !S.sessionView && g && g.kind === 'assign' ? g.row : -1;
}

/* ---- input ---------------------------------------------------------------- */

let zoomAnchor = -1;               /* the place a run of zooms keeps */
function page(dir) {
    zoomAnchor = -1;
    S.songPage = Math.max(0, Math.min(lastPage(), S.songPage + dir));
    /* paging by hand while it plays pauses Follow, as in Track View: the
     * page stays where the player went until the transport stops */
    if (S.playing) S.followPaused = true;
    const a = songStepPos(0);
    showActionPopup(spanText(a, a + 16 * S.songZoom));
}

/* Zoom: in or out a rung; the page is the one that holds where the steps
 * started, so the place is kept. The header names the new zoom. */
function zoom(dir) {
    const i = Math.max(0, Math.min(SONG_ZOOMS.length - 1, SONG_ZOOMS.indexOf(S.songZoom) + dir));
    const keep = zoomAnchor >= songStepPos(0) && zoomAnchor < songStepPos(16) ? zoomAnchor : songStepPos(0);
    zoomAnchor = keep;
    S.songZoom = SONG_ZOOMS[i];
    S.songPage = Math.floor(keep / (16 * S.songZoom));
    /* no card (Josh, 2026-12-03): the header shows the zoom */
}

/* A held step + a pad (track t's clip of Session row `row`) or a side button
 * (t < 0: the scene): linked into the region at the step. */
/* ---- Copy in (Josh, 2026-12-03) --------------------------------------------
 * Note/Session while a unique region's step is held turns the pads to the
 * Session grid (Note/Session again turns them back; letting go of the step
 * ends it). A tap COPIES that clip into the region as the track's own (the
 * engine's song_link on a unique region: written out to the region's length,
 * the region stays unique); a side button copies the row. A track that
 * already has a clip in the region keeps it until the SAME pad is tapped
 * again within COPY_CONFIRM_MS, the screen saying so ("tap replaces, but
 * double tap is required to confirm and oled directs users"). */
const COPY_CONFIRM_MS = 1500;

/* ---- Session edits of clips the song plays --------------------------------
 * (Josh, 2026-12-03) A clip a linked region plays is the region's music: a
 * Delete, a Shift + Delete, a paste over it, or a cut of it to another track
 * asks first (IN SONG: 3 REGIONS, TAP AGAIN TO CLEAR), and the same gesture
 * on the same clips again within COPY_CONFIRM_MS does it. A cut on its own
 * track does not ask: the engine moves the links with the clip
 * (song_lnk_move). The regions are read from the engine at the gesture, not
 * the mirror, which only the song screen keeps (a project loaded since). */
let sessAsk = null;
function songLinkCount(slots) {
    const txt = dspGetStr('song_sr');
    const sr = (txt && parseSongRegions(txt)) || S.song.sr || [];
    let n = 0;
    for (const w of sr) {
        if (w.flags & (SR_UNIQUE | SR_BAKED)) continue;
        if (slots.some(([t, c]) => ((w.tracks >> t) & 1) && w.slot[t] === c)) n++;
    }
    return n;
}
/* true: go ahead. `verb` names the gesture on the screen (CLEAR, PASTE). */
export function songSessionAsk(verb, slots) {
    if (!slots || !slots.length) return true;
    const n = songLinkCount(slots);
    if (!n) { sessAsk = null; return true; }
    const key = verb + ' ' + slots.map(([t, c]) => t + '.' + c).join(',');
    if (sessAsk && sessAsk.key === key && nowMs() - sessAsk.ms < COPY_CONFIRM_MS) { sessAsk = null; return true; }
    sessAsk = { key, ms: nowMs() };
    showActionPopup('IN SONG: ' + n + (n === 1 ? ' REGION' : ' REGIONS'), 'TAP AGAIN TO ' + verb);
    return false;
}
/* A row's clips: every track's at row r. */
export function rowSlots(r) { const o = []; for (let t = 0; t < 8; t++) o.push([t, r]); return o; }
/* A paste's clips the song would lose: the destination, and the source when a
 * cut leaves its track (on its own track the links follow it). */
export function pasteSlots(srcT, srcC, dstT, dstC, cut) {
    return cut && srcT !== dstT ? [[dstT, dstC], [srcT, srcC]] : [[dstT, dstC]];
}
function copyRegion(h) {
    const i = holdRegion(h);
    return i >= 0 && isUnique(S.song.sr[i]) ? i : -1;
}
function copyToggle(h) {
    h.copy = !h.copy;
    h.copied = true;
    h.arm = null;
    h.used = true;                       /* (no region menu after it) */
    h.menu = null;
    invalidateLEDCache();
    forceRedraw();
}
/* t < 0: the whole row */
function copyTap(t, row) {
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
function copyArmed(h) {
    return !!(h && h.arm && nowMs() - h.arm.ms < COPY_CONFIRM_MS);
}
/* A take-out asked about, waiting for its second tap. */
function outArmed(h) {
    return !!(h && h.out && nowMs() - h.out.ms < COPY_CONFIRM_MS);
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

function link(t, row) {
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
function takeOut(t) {
    const h = S.songHeld, i = holdRegion(h);
    h.used = true;
    if (i < 0) return;
    if (editPending() || linkInFlight || linkQ.length) { showActionPopup('NOT TAKEN OUT', 'TAP AGAIN'); return; }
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
    showActionPopup('TRACK ' + (t + 1) + ' TAKEN OUT', gone ? name + ' DELETED' : 'OF ' + name);
    S.screenDirty = true;
}

export function songOnStepPress(k) {
    if (S.songClipEd && S.songDlg) return true;   /* (under the editor's prompt) */
    if (!songLive()) return false;
    if (songModalUp()) { S.songStepsDown.add(k); return true; }
    if (!songAtRest()) return false;
    if (S.shiftHeld && !S.songHeld && !S.copyHeld) return false;   /* the step shortcuts (Shift + Copy: a cut) */
    S.songStepsDown.add(k);
    if (S.songLoopHold) {
        const l = S.songLoopHold;
        if (!l.swallow) {
            l.used = true;
            if (l.abtn < 0) { l.abtn = k; l.a = stepSpan(k); l.fired = false; }
            else {
                /* the last step: the range, at once (min to max, so either
                 * order); more taps while Loop is held move the end. The
                 * first step's span was taken on its tap, so the page may
                 * have moved between the two (< > while Loop is held). */
                const p = l.a, q = stepSpan(k);
                setLoop(Math.min(p[0], q[0]), Math.max(p[1], q[1]));
                l.fired = true;
            }
        }
    } else if (S.songHeld) {
        const h = S.songHeld;
        /* a step on another region, a gap or the held region's own: the
         * resize, at once (Merge is the menu's, not a gesture) */
        if (k !== h.btn && !h.looped) resize(k);
    } else if (S.deleteHeld) {
        const i = songRegionAt(stepTarget(k));
        if (i >= 0) startDelete(i);
    } else if (S.copyHeld) {
        copyStep(k);
    } else {
        const pos = stepTarget(k), i = songRegionAt(pos);
        S.songHeld = { btn: k, pos, t0: nowMs(), rs: i >= 0 ? S.song.sr[i].start : -1, used: false,
                       linked: false, isNew: i < 0, assigned: new Array(8).fill(-1), menu: null };
    }
    invalidateLEDCache();
    forceRedraw();
    return true;
}

/* Only a release whose press the song took is the song's. */
export function songOnStepRelease(k) {
    if (!S.songStepsDown.delete(k)) return false;
    const h = S.songHeld;
    if (h && h.btn === k) {
        S.songHeld = null;
        if (h.linked) linkWrite('song_link_done', '');
        invalidateLEDCache();
        forceRedraw();
    }
    return true;
}

/* Play in Song mode: a held step plays from there; otherwise from the loop
 * start while the loop is on, else the song start. A plain press while
 * playing is the ordinary Stop (Shift restarts). Returns true when it was the
 * song's. An empty song leaves Play to the transport. While the song plays a
 * held step's jump waits for the launch grid (Josh, 2026-12-03: Launch
 * quantize; the engine's song_jump); Shift + Play jumps now. */
const JUMP_AT = ['', 'NEXT 1/16', 'NEXT 1/8', 'NEXT BEAT', 'NEXT 1/2', 'NEXT BAR'];
export function songOnPlay() {
    if (!songLive() || !S.song.len || S.recordCountingIn) return false;
    const m = S.song, h = S.songHeld;
    let from;
    if (h) {
        h.used = true;
        from = h.pos;
        const lq = S.launchQuant | 0;
        if (S.playing && !S.shiftHeld && lq > 0) {
            host_module_set_param('song_jump', String(from));
            showActionPopup('JUMP TO ' + posText(from), 'AT ' + (JUMP_AT[lq] || 'NEXT BAR'));
            return true;
        }
    } else {
        if (S.playing && !S.shiftHeld) return false;
        from = m.loopSet && m.loopOn ? m.loopA : 0;
    }
    host_module_set_param('song_play', String(from));
    return true;
}

/* Hold Note/Session + Play: every track back on the song (from either world).
 * Returns true when it took the press. */
export function songBackChord() {
    if (!S.nsHeld || !S.song.run || !S.song.off) return false;
    host_module_set_param('song_back', '1');
    showActionPopup('BACK TO SONG');
    return true;
}

/* Record on the song screen: no (Overdub is the region clip editor's — Josh,
 * 2026-12-01: "edit mode only"), and never the clip world's. */
export function songOnRec() {
    /* the region clip editor: Overdub (Josh, 2026-12-01: only inside a region,
     * so only here) — Track View's own Record. Stopped, its count-in starts the
     * song on the region, looping; playing, it punches in. The take goes into
     * the clip the editor opened (a linked one only after Edit linked clip). */
    if (S.songClipEd && !S.sessionView) {
        if (S.recordArmed) return false;   /* (a press that ends a take: Track View's) */
        const e = S.songClipEd, t = S.activeTrack, w = S.song.sr.find((x) => x.id === e.id);
        if (S.shiftHeld) { showActionPopup('LIVE MERGE', 'NOT IN THE EDITOR'); return true; }
        if (S.songDlg) return true;
        if (!trackHas(w, t)) { showActionPopup('NO CLIP IN REGION'); return true; }
        if (S.trackPadMode[t] === 3 && (isUnique(w) || w.slot[t] < 0)) {
            showActionPopup('CAN NOT RECORD', 'AUDIO INTO A COPY'); return true;   /* (input takes go into Session clips) */
        }
        return false;
    }
    if (!songLive() || songModalUp() || !songAtRest()) return false;
    /* Shift + Record too: Step Record is the clip world's, and would write
     * Session clips from the song's steps */
    showActionPopup(S.shiftHeld ? 'STEP RECORD' : 'RECORD', 'NOT IN SONG MODE');
    return true;
}

/* Pads: with a step held, the Session grid — a pad links that clip, or takes
 * that track out when it is the clip the region already has; in a unique
 * region only its top-row pads, each taking its track out (songHeldGrid).
 * With none held, the instrument's (not ours). */
export function songOnPadPress(d1) {
    if (d1 >= 68 && d1 <= 99 && S.songClipEd && S.songDlg) return true;   /* (under the editor's prompt) */
    if (d1 < 68 || d1 > 99 || !songLive()) return false;
    if (songModalUp()) return true;
    if (!S.songHeld || !songAtRest()) return false;
    S.songPadsDown.add(d1);
    const off = d1 - 68, t = off % 8, row = S.sceneRow + 3 - Math.floor(off / 8);
    const g = songHeldGrid();
    if (g.copy) copyTap(t, row);
    else if (g.uq) { if (row === S.sceneRow && g.has(t, row)) takeOut(t); }
    else if (g.has(t, row)) takeOut(t);
    else link(t, row);
    invalidateLEDCache();
    forceRedraw();
    return true;
}
export function songOnPadRelease(d1) {
    return S.songPadsDown.delete(d1);
}

/* Returns true when the CC is Song mode's. */
export function songOnCC(d1, d2) {
    if (S.songClipEd && S.songDlg) return dlgCC(d1, d2);   /* the editor's linked prompt */
    if (!songLive()) return false;
    if (S.songDlg) return dlgCC(d1, d2);
    if (S.songConfirm) return confirmCC(d1, d2);
    if (S.songMenu) return menuCC(d1, d2);
    /* Loop let go while something else took the screen (a Shift + step
     * shortcut, say): the hold ends there, doing nothing — its release
     * would otherwise never reach loopCC and the hold would outlive Loop */
    if (d1 === MoveLoop && d2 === 0 && S.songLoopHold && !songAtRest()) {
        S.songLoopHold = null;
        invalidateLEDCache();
        forceRedraw();
        return true;
    }
    if (!songAtRest()) return false;
    /* Loop let go whose press Track View took (off the song's rest: the Arp
     * Steps page, say, closed since): Track View's release, or its Loop
     * stays held — and Play under a held Loop is the clip world's restart.
     * No latch from it here (a tap's latch is Track View's loop view). */
    if (d1 === MoveLoop && d2 === 0 && S.loopHeld && !S.songLoopHold) { S.loopLatchEligible = false; return false; }
    if (d1 === MoveLoop) { loopCC(d2); return true; }
    {   /* Note/Session on a unique region's hold: Copy in, on and off */
        const h = S.songHeld;
        if (d1 === MoveNoteSession && h && !S.songLoopHold && (h.copy || copyRegion(h) >= 0)) {
            if (d2 === 127) copyToggle(h);
            return true;
        }
        if (h && h.copy && (d1 === MoveMainKnob || d1 === MoveMainButton)) return true;
    }
    if (d1 >= 40 && d1 <= 43) {
        if (d2 === 127 && S.songHeld && S.songHeld.copy) copyTap(-1, S.sceneRow + (3 - (d1 - 40)));
        else if (d2 === 127 && S.songHeld && !songHeldGrid().uq) {   /* (a unique region takes no scene) */
            link(-1, S.sceneRow + (3 - (d1 - 40)));
            invalidateLEDCache();
            forceRedraw();
        }
        /* a side button alone is nothing here: launching is the clip world's */
        return true;
    }
    if ((d1 === MoveUp || d1 === MoveDown) && S.songHeld) {
        /* the Session rows under a held step, as in Session View */
        if (d2 === 127) {
            S.sceneRow = Math.max(0, Math.min(SESSION_ROWS - 4, S.sceneRow + (d1 === MoveDown ? 1 : -1)));
            invalidateLEDCache();
            forceRedraw();
        }
        return true;
    }
    if (d1 === MoveLeft || d1 === MoveRight) {
        /* not while a step is held: it is a place, and the steps keep it in
         * view (Loop's taps are places too, so paging between them is fine) */
        if (d2 === 127 && !S.songHeld) {
            if (S.shiftHeld) zoom(d1 === MoveRight ? -1 : 1);
            else page(d1 === MoveRight ? 1 : -1);
            invalidateLEDCache();
            forceRedraw();
        }
        return true;
    }
    /* the held region's menu: jog chooses, click does it */
    const h = S.songHeld;
    if (h && h.menu && !holdAssigned(h) && !S.songLoopHold) {
        if (d1 === MoveMainKnob) {
            const d = decodeDelta(d2), i = heldRegion(h);
            const rows = regionRows(i), n = rows.length;
            if (d && h.menu.edit && i >= 0) colorTurn(i, d);
            else if (d) {
                h.menu.sel = Math.max(0, Math.min(n - 1, menuSel(h, rows) + (d > 0 ? 1 : -1)));
                h.menu.id = rows[h.menu.sel].id;
                S.screenDirty = true;
            }
            return true;
        }
        if (d1 === MoveMainButton) { if (d2 === 127) regionDo(); return true; }
    }
    if (d1 === MoveMainButton && (S.songHeld || S.songLoopHold)) return true;
    if (d1 === MoveMainButton && d2 === 127 && S.shiftHeld) {
        S.songMenu = { sel: 0 };
        S.screenDirty = true;
        return true;
    }
    return false;
}

/* The song loop set to [lo, hi) and on: the engine told, the mirror ahead
 * of it, the span said. */
function setLoop(lo, hi) {
    const m = S.song;
    songWrite('song_loop', lo + ' ' + hi);
    if (!m.loopOn) songWrite('song_loop_on', '1');
    m.loopSet = m.loopOn = true; m.loopA = lo; m.loopB = hi;
    showActionPopup('SONG LOOP', spanText(lo, hi));
    invalidateLEDCache();
}

/* Loop let go after one step tapped and no second: that step alone. */
function loopOneStep(l) {
    if (!l.fired) setLoop(l.a[0], l.a[1]);
}

/* Loop (Josh, 2026-12-01): held, tap the first step, then the last — the
 * range (min to max; more taps move the end; < > page between the two). One
 * step tapped and Loop let go: that step alone. A region's step held first
 * and then Loop: that region at once. A quick tap of Loop alone (under the
 * step hold threshold) toggles; a hold let go with nothing set does
 * nothing. Delete + Loop clears. */
function loopCC(d2) {
    const m = S.song;
    if (d2 === 127) {
        if (!songAtRest() || S.songLoopHold) return;
        const h = S.songHeld;
        if (S.deleteHeld) {
            S.songLoopHold = { abtn: -1, a: null, fired: false, used: false, swallow: true };
            if (m.loopSet) {
                songWrite('song_loop_clear', '');
                m.loopSet = m.loopOn = false; m.loopA = m.loopB = 0;
                showActionPopup('SONG LOOP', 'CLEARED');
            }
        } else if (h) {
            /* the held step's region (the step in a gap); the hold is spent:
             * no menu, no resize, and Loop's release toggles nothing */
            const i = heldRegion(h) >= 0 ? heldRegion(h) : songRegionAt(h.pos);
            const [lo, hi] = i >= 0 ? [m.sr[i].start, srEnd(m.sr[i])] : stepSpan(h.btn);
            h.used = true;
            h.looped = true;
            h.menu = null;
            setLoop(lo, hi);
            S.songLoopHold = { abtn: -1, a: null, fired: false, used: true, swallow: true };
        } else {
            S.songLoopHold = { abtn: -1, a: null, fired: false, used: false, swallow: false, t0: nowMs() };
        }
    } else {
        const l = S.songLoopHold;
        S.songLoopHold = null;
        if (l && !l.swallow) {
            if (l.abtn >= 0) loopOneStep(l);
            else if (l.used) { /* a gesture done: nothing more */ }
            else if (nowMs() - l.t0 >= STEP_HOLD_MS) { /* a hold, nothing set: nothing */ }
            else if (m.loopSet) {
                m.loopOn = !m.loopOn;
                songWrite('song_loop_on', m.loopOn ? '1' : '0');
                showActionPopup('SONG LOOP', m.loopOn ? 'ON' : 'OFF');
            } else {
                showActionPopup('NO LOOP', 'HOLD LOOP, TAP 2 STEPS');
            }
        }
    }
    invalidateLEDCache();
    forceRedraw();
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

function menuCC(d1, d2) {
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

function doClear() {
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

function confirmCC(d1, d2) {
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
