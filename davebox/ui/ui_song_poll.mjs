/* ui_song_poll.mjs — the mirror read back from the engine, every poll:
 * the digest (which edits were answered, the undo step), the regions when
 * their revision moves, the content lengths, the playing position, the
 * recorded mutes and a take's answers, and the hidden rows the tracks play.
 * (ui_song.mjs is the front.) */
import { S, markJsUndo } from './ui_state.mjs';
import { POLL_INTERVAL } from './ui_constants.mjs';
import { nowMs } from './ui_clock.mjs';
import { showActionPopup } from './ui_persistence.mjs';
import { forceRedraw, invalidateLEDCache } from './ui_leds.mjs';
import { refreshPerClipBankParams, syncClipsTargeted } from './ui_dsp_bridge.mjs';
import { disarmRecord } from './ui_record.mjs';
import { followActive } from './ui_prefs.mjs';
import { clipEdFollow, clipEdPage, clipEdPoll, songClipEdExit } from './ui_song_clipedit.mjs';
import { holdTick, songLive } from './ui_song_input.mjs';
import { repaint } from './ui_song_leds.mjs';
import { CLIP_HID0, JOB_COPY_IDLE, JOB_LINKED, JOB_REASONS, JOB_TAKE_END, SESSION_ROWS,
         parseSongRegions } from './ui_song_model.mjs';
import { songSqPoll, songSqWatch } from './ui_song_sq.mjs';
import { lastAnsweredJob, linkSentTick, readJobs, songEdit, songEditsOut, songFlush,
         songJobLocked } from './ui_song_queue.mjs';

/* How long after a local edit a digest is not believed: it may have been read
 * before the write landed, and would put the old song back for a frame. */
const SONG_ECHO_MS = 250;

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

/* The song's keys in the poll's one bulk read (ui_dsp_bridge tickPrefetch):
 * the digest wherever songPoll reads it — the song screen, and any view
 * while an edit is out or a lock holds (it read on its own there, a
 * round-trip every poll for as long as that lasted), and in the region clip
 * editor, whose region an edit answered late can still change — and the
 * content lengths on the song screen. */
let digestForScreen = false;       /* this tick's prefetch carried the digest for the song screen */

export function songPrefetchKeys(keys) {
    digestForScreen = S.songView;
    if (S.songView || S.songClipEd || songJobLocked() || songEditsOut() || songSqWatch()) keys.push('song_digest');
    if (S.songView) keys.push('song_cs');
    if (songSqWatch()) keys.push('song_sq');
}

/* The digest for this poll. Off the song screen an edit sent in this same
 * tick (songFlush, before the poll) is read for at once, as it always was:
 * the prefetch was taken before it went. */
function readDigest(get) {
    if (!digestForScreen && linkSentTick === S.tickCount) return host_module_get_param('song_digest');
    return get('song_digest');
}

/* song_digest "rev len loopSet loopOn loopA loopB jobs jerr jseq [udSeq [udOwner]]|":
 * its fields, or null (not read, or not one). */
function parseDigest(d) {
    if (!d) return null;
    const bar = String(d).indexOf('|');
    if (bar < 0) return null;
    const h = String(d).slice(0, bar).split(' ').map((x) => parseInt(x, 10));
    if (h.length < 9 || h.length > 11 || h.some((x) => !(x >= 0))) return null;
    return h;
}

/* The song's part of a poll (pollDSP, before the rest): the move counter when
 * this tick's prefetch has it (wantMs), the queued song links, one a poll,
 * then the song read while it shows or an edit waits, else stopped now and
 * then where it stands. */
export function songPollAll(get, wantMs) {
    if (wantMs) songPollMs(get('song_ms'));
    songFlush();
    /* (a Merge's or Make unique's answer: the input waits for it; an edit's
     * from another view, a song Undo there: answered there) */
    const watch = songSqWatch();
    if (S.songView || S.songClipEd || songJobLocked() || songEditsOut() || watch) songPoll(get);
    if (watch) songSqPoll(get);             /* (after the digest: its undo step is the recording's) */
    if (!S.songView && (S.tickCount % POLL_INTERVAL) === 0) songPollPos(get);
}

/* One poll: `get` answers a key. A failed read keeps the mirror and retries. */
export function songPoll(get) {
    /* (also once it closed mid-edit, and for an edit sent from elsewhere —
     * a song Undo pressed in another view is answered there) */
    if (!songLive()) { if (S.songClipEd || songJobLocked() || songEditsOut() || songSqWatch()) songPollJobs(get); return; }
    holdTick();
    readPosition(get);
    const h = parseDigest(readDigest(get));
    if (!h) return;
    const m = S.song;
    readJobs(h[6], h[7], h[8]);            /* (first: a step the cue now names is the edit just answered) */
    readUndo(h[9], h[10]);
    readContent(get('song_cs'));
    if (!readRegions(h, get)) return;
    S.screenDirty = true;
    repaint();
}

/* The regions, read again once the digest h says they changed (not while a
 * local edit's echo may still be on its way). true: the mirror took them. */
function readRegions(h, get, force) {
    const m = S.song;
    if (nowMs() - S.songEditMs < SONG_ECHO_MS) return false;
    if (h[0] === m.rev && !force) return false;
    const txt = get('song_sr');
    if (txt === null || txt === undefined || txt === '') return false;
    const sr = parseSongRegions(txt);
    if (!sr) return false;
    m.rev = h[0]; m.len = h[1];
    m.loopSet = !!h[2]; m.loopOn = !!h[3]; m.loopA = h[4]; m.loopB = h[5];
    m.sr = sr;
    return true;
}

/* The song as the engine has it now, for an edit asked for from the browser
 * (ui_song_remote): the song screen may be closed, and nothing else keeps the
 * mirror then. null: not yet — an edit waits for its answer, a write's echo is
 * on its way, or the song could not be read. Else who the engine's Undo step
 * belongs to: { song: true } when it is the song's. */
export function songFresh() {
    if (songEditsOut() || nowMs() - S.songEditMs < SONG_ECHO_MS) return null;
    const get = host_module_get_param;
    const h = parseDigest(get('song_digest'));
    if (!h) return null;
    readPosition(get);
    readJobs(h[6], h[7], h[8]);
    readUndo(h[9], h[10]);
    if (!readRegions(h, get, true)) return null;
    return { song: h[10] === UD_OWNER_SONG };
}

/* The region clip editor's own edit (a side button: songClipEdAssign) waits
 * for its answer as the song screen's do. The regions are read there only
 * when the engine's revision of them moved: an edit the song screen gave up
 * waiting for (NO ANSWER) can still land — a Split or Make unique that
 * rewrites the editor's region — and the editor follows it (clipEdFollow). */
function songPollJobs(get) {
    const h = parseDigest(readDigest(get));
    if (!h) return;
    readJobs(h[6], h[7], h[8]);
    readUndo(h[9], h[10]);
    if (S.songClipEd && !S.sessionView) clipEdRev(h, get);
}

/* The engine's revision of the regions as the editor last saw it (taken on
 * its first poll): only a move of THAT is read — the editor's own edits keep
 * the mirror as they left it until the engine's revision moves. */
function clipEdRev(h, get) {
    const e = S.songClipEd;
    if (!(e.rev >= 0)) { e.rev = h[0]; return; }
    if (h[0] === e.rev || !readRegions(h, get, true)) return;
    e.rev = h[0];
    clipEdFollow();
}

/* UNDO: the engine keeps one step of the song's edits (the regions as they
 * were) and moves the digest's udSeq each time an edit becomes that step.
 * Then the song is what the Undo button undoes — a JS unit, so the clip undo
 * is not sent — until any later undoable edit, song or clip, takes the
 * button. Undo and Redo go out as edits do, in their turn. The engine says
 * whose its step is (udOwner, SONG_UD_OWNER_*): a clip step opened after the
 * song's took the button, so a song step read only after that — the digest
 * is read every few ticks — is not put back on it. */
const UD_OWNER_SONG = 2;
function readUndo(seq, owner) {
    if (seq === undefined) return;
    const m = S.song;
    if (!(m.udSeq >= 0)) { m.udSeq = seq; return; }      /* (a first read: a baseline) */
    if (seq === m.udSeq) return;
    m.udSeq = seq;
    if (owner !== undefined && owner !== UD_OWNER_SONG) return;
    /* the engine makes the step as an edit answers (its copies built), and
     * edits go one at a time: the step is the last answered edit's. Undo
     * and Redo of it do not move the cue, so it stays that kind. */
    m.udJob = lastAnsweredJob;
    markJsUndo('song', songUndo, songRedo);
}

export function songUndo() {
    songLeaveEditor();
    songEdit('CAN NOT UNDO', 'song_undo', '', (err) => songStepRefused(false, err));
}

export function songRedo() {
    songLeaveEditor();
    songEdit('CAN NOT REDO', 'song_redo', '', (err) => songStepRefused(true, err));
}

/* Undo or Redo of a song step pressed in the region clip editor: the step
 * is a song edit (any edit in the editor takes the button), most often the
 * Make unique, New clip or Merge that opened it, so it changes the region
 * the editor is open on. The editor closes first: the song screen, with the
 * region as the step leaves it, never an editor on a region that is gone. */
function songLeaveEditor() {
    if (S.songClipEd) songClipEdExit(true);
}

/* A refused Undo (redo false) or Redo: the button turned at the press
 * (ui_input_cc), before the answer, so it turns back — the engine kept the
 * step (TRY AGAIN, TRANSPORT RUNNING) — or, when the engine holds no step
 * any more (NOTHING LEFT, SONG CHANGED), the song's unit leaves the button
 * rather than alternate Undo and Redo, each refused. Never answered: the
 * engine may have done it, so the button stays as the press left it. */
const JOB_NOUNDO = 20, JOB_UCHANGED = 21;
function songStepRefused(redo, err) {
    if (err === undefined) return;
    const u = redo ? S.undoJs : S.redoJs;               /* where the press put the song's unit */
    if (!u || u.kind !== 'song') return;                /* (something else has the button since) */
    if (redo) S.undoJs = null; else S.redoJs = null;
    S.undoAvailable = S.redoAvailable = false;
    if (err === JOB_NOUNDO || err === JOB_UCHANGED) return;
    if (redo) { S.redoJs = u; S.redoAvailable = true; }
    else { S.undoJs = u; S.undoAvailable = true; }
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
    repaint();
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
    repaint();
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
