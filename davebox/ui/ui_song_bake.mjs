/* ui_song_bake.mjs — A MERGED AUDIO REGION BECOMES ONE FILE.
 *
 * Josh, 2026-12-02: a merged region on an Audio track points at several
 * samples (the engine's composite), so its clip cannot be edited as one —
 * "yes" to rendering it; "Real time, with progress" when the fast render
 * cannot run.
 *
 * Once a Merge (or Flatten Song) is in, every Audio track whose region in
 * the merged span is still a composite is rendered, one after another: the
 * engine's song_take plays that span as the song plays it into the track's
 * slot before its effects (they stay on the track), faster than real time
 * where the host can, else as it plays (the card says why, as a Resample
 * does). The file goes into the project's samples folder and song_au_bake
 * loads it as the region's own clip, exactly as long as the region; its
 * parts go.
 *
 * The surface is held as for any take (ui_resample resampleModalCC, through
 * S.resampleTake `convert`): Back cancels. Canceled or failed, the region
 * stays a composite — it still plays as it did — and the card says the
 * Audio was not rendered.
 *
 * Bake clip, and Resample clip In place, on an Audio track's copy in the
 * region clip editor (songBakeClip) run the same way, for that one clip: one
 * undo step, its cards a Resample's. */

import * as os from 'os';
import { S } from './ui_state.mjs';
import { rtLines } from './ui_constants.mjs';
import { auMarkStale, dspAnswer } from './ui_audio.mjs';
import { automationNoteListChangedElsewhere } from './ui_automation.mjs';
import { noteUndoUnit } from './ui_state.mjs';
import { sanitizeName } from './ui_export.mjs';
import { RS_ERR_TEXT } from './ui_resample.mjs';
import { showActionPopupFor } from './ui_persistence.mjs';
import { nowMs } from './ui_clock.mjs';

const RS_IDLE = 0, RS_ARMED = 1, RS_STARTING = 2, RS_RECORDING = 3,
      RS_DONE = 4, RS_CANCELLED = 5, RS_FAILED = 6;
const ANSWER_MS = 3000;
/* the render's file loading into the region (a long one is read whole): */
const LOAD_MS = 20000;

/* song_comps: "seq ok|t:id:start:len:off:span;…" -> { seq, ok, comps } or null */
export function parseSongComps(txt) {
    const s = String(txt || ''), bar = s.indexOf('|');
    if (bar < 0) return null;
    const h = s.slice(0, bar).split(' ').map((x) => parseInt(x, 10));
    if (h.length !== 2 || h.some((x) => !(x >= 0))) return null;
    const comps = [];
    for (const part of s.slice(bar + 1).split(';')) {
        if (!part) continue;
        const v = part.split(':').map((x) => parseInt(x, 10));
        if (v.length !== 6 || v.some((x) => !(x >= 0))) return null;
        comps.push({ t: v[0], id: v[1], start: v[2], len: v[3], off: v[4], span: v[5] });
    }
    return { seq: h[0], ok: h[1], comps };
}

/* A Merge over song steps [a, b) is in: render what it left as parts.
 * `title` / `name`: what the done card said (MERGED U3). */
export function songBakeStart(a, b, title, name) {
    /* (the list phase is one read: the MERGED card stays up through it;
     * the render card comes up with the first wait, in the send phase) */
    S.songBake = { phase: 'list', a, b, title, name: name || '', list: [], i: 0, at: nowMs(), seen: false,
                   stopSent: false, seq: -1, shown: '', lines: null };
}

/* One clip of its own in a region, recorded and loaded back as the region's
 * clip: k = { t, c, id, start, span, path, warm, what, bake } (ui_resample). */
export function songBakeClip(k) {
    S.songBake = { phase: 'send', a: k.start, b: k.start + k.span, title: '', name: '', clip: k,
                   list: [Object.assign({ baked: false }, k)], i: 0, at: nowMs(), seen: false, stopSent: false,
                   seq: -1, shown: '', lines: null };
    S.resampleTake = { convert: true, songBake: true };
}

function sampling() {
    try { return !!host_sampler_is_recording(); } catch (e) { return false; }
}

/* The card while it renders: which track, how far, why in real time. */
function card(g, pct) {
    const k = g.list[g.i];
    const head = 'Track ' + (k.t + 1) + (g.list.length > 1 ? ', ' + (g.i + 1) + '/' + g.list.length : '')
               + (pct >= 0 ? '  ' + pct + '%' : '');
    const why = S.resampleRtWhy | 0;
    const verb = !g.clip ? 'RENDERING AUDIO' : g.clip.bake ? 'BAKING' : 'RESAMPLING';
    const key = head + '|' + why;
    if (key === g.shown) return;
    g.shown = key;
    g.lines = [verb, g.clip ? 'Clip ' + (k.t + 1) + (pct >= 0 ? '  ' + pct + '%' : '') : head, ...rtLines(why), 'Back cancels'];
    showActionPopupFor(60000, ...g.lines);
}
/* (the song's input lock redraws it: songJobLock) */
export function songBakeCard() {
    const g = S.songBake;
    if (g && g.lines) showActionPopupFor(60000, ...g.lines);
}

function end(g, ms, ...lines) {
    if ((S.resampleState | 0) !== RS_IDLE) S.pendingDefaultSetParams.push({ key: 'resample_clear', val: '1' });
    S.songBake = null;
    S.resampleTake = null;
    S.song.rev = -1;                                /* (read the song again) */
    S.screenDirty = true;
    showActionPopupFor(ms, ...lines);
}
function fail(g, ...why) {
    const k = g.list[g.i];
    if (k && !k.baked) { try { os.remove(k.path); } catch (e) { /* never written */ } }
    if (g.clip && why[0] === 'Canceled') end(g, 1500, g.clip.bake ? 'BAKE CANCELLED' : 'RESAMPLE CANCELLED');
    else if (g.clip) end(g, 2500, g.clip.bake ? 'BAKE FAILED' : 'RESAMPLE FAILED', ...why);
    else end(g, 4000, g.title, g.name, 'Audio not rendered', ...why);
}

/* The file each render writes: in the project's samples folder, named for
 * the project, the track and the region, never over a file there. */
function takePath(dir, t, bpm) {
    const name = String(S.songBake.name || 'song').replace(/[^A-Za-z0-9]/g, '');
    const base = sanitizeName(S.currentSetName || 'Project') + ' ' + (t + 1) + ' ' + (name || 'song') + ' ' + bpm + 'bpm';
    for (let n = 1; n <= 99; n++) {
        const p = dir + '/' + base + (n > 1 ? ' ' + n : '') + '.wav';
        const [st] = os.stat(p);
        if (!st) return p;
    }
    return null;
}

/* Every tick while S.songBake is set (tick context: get_param works). */
export function songBakeTick() {
    const g = S.songBake;
    if (!g) return;
    if (g.phase === 'list') {
        const r = parseSongComps(dspAnswer('song_comps'));
        if (!r) {                                    /* (read again next tick) */
            /* never answered: the region stays in parts, and the screen says so */
            if (nowMs() - g.at > ANSWER_MS) end(g, 4000, g.title, g.name, 'Audio not rendered', 'No answer');
            return;
        }
        g.seq = r.seq;
        /* the composites the Merge left, each played from its start */
        const todo = r.comps.filter((c) => c.start >= g.a && c.start < g.b && c.off === 0 && c.len >= c.span);
        if (!todo.length) { S.songBake = null; return; }
        if (S.clockFollowOn) { fail(g, 'Clock Follow is on'); return; }
        const bpm = (S.bpmMirror > 0 && isFinite(S.bpmMirror)) ? Math.round(S.bpmMirror) : 120;
        for (const c of todo) {
            const dir = dspAnswer('t' + c.t + '_au_dir');
            if (dir === null) { end(g, 4000, g.title, g.name, 'Audio not rendered', 'No answer'); return; }
            if (!dir) { fail(g, 'No project'); return; }
            host_ensure_dir(dir);
            const path = takePath(dir, c.t, bpm);
            if (!path) { fail(g, 'No file name'); return; }
            g.list.push({ t: c.t, id: c.id, start: c.start, span: c.span, path, baked: false });
        }
        g.phase = 'send';
        S.resampleTake = { convert: true, songBake: true };
        return;
    }
    const k = g.list[g.i];
    const st = S.resampleState | 0;
    if (g.phase === 'send') {
        /* Back between two tracks' renders: the rest are not started */
        if (S.resampleTake && S.resampleTake.cancel) { fail(g, 'Canceled'); return; }
        /* waiting for the sampler or the transport: the card is up from the
         * start of the wait, and Back cancels it (resampleModalCC) — the
         * input is held all the while (songJobLock) */
        if (st !== RS_IDLE || sampling() || S.playing) { card(g, -1); return; }
        S.pendingDefaultSetParams.push({ key: 'song_take', val: k.t + ' ' + k.start + ' ' + (k.start + k.span) +
            (g.clip ? ' ' + (k.warm ? 1 : 0) + ' 0 2' : '') + ' |' + k.path });     /* (a clip's: warm-up, no tail, before the effects) */
        Object.assign(g, { phase: 'run', at: nowMs(), seen: false, stopSent: false, shown: '' });
        card(g, -1);
        return;
    }
    if (g.phase === 'bake') {
        /* the engine answers the ask (1: its file loading) and then the load:
         * the region is one clip only once the file is in (2); a file that
         * did not load (3) leaves it as it was */
        const r = parseSongComps(dspAnswer('song_comps'));
        if (!r || r.seq === g.seq || r.ok === 1) {
            if (nowMs() - g.at > LOAD_MS) { k.baked = true; fail(g, 'No response'); }   /* (its load may yet land: the file stays) */
            return;
        }
        g.seq = r.seq;
        if (r.ok === 0) { fail(g, 'Region changed'); return; }
        if (r.ok !== 2) { fail(g, 'The render did not load'); return; }
        k.baked = true;
        if (g.clip) {
            /* one clip undo step, taken as the file landed (song_bake_land) */
            noteUndoUnit(); S.undoSeqArpSnapshot = null;
            S.auInfo[k.t][k.c] = null;
            auMarkStale(k.t, k.c);
            automationNoteListChangedElsewhere();
            S.pendingBankRefresh = k.t;
            S.pendingStepsReread = 2; S.pendingStepsRereadTrack = k.t; S.pendingStepsRereadClip = k.c;
            end(g, 2500, g.clip.bake ? 'BAKED' : 'RESAMPLED', g.clip.what, 'In place');
            return;
        }
        g.i++;
        if (g.i < g.list.length) { g.phase = 'send'; return; }
        end(g, 2500, g.title, g.name, g.list.length > 1 ? g.list.length + ' Audio tracks rendered' : 'Audio rendered');
        return;
    }
    /* run */
    if (st === RS_IDLE) {
        if (!g.seen && nowMs() - g.at > ANSWER_MS) fail(g, 'No response');
        return;
    }
    g.seen = true;
    if (st === RS_ARMED || st === RS_STARTING) { card(g, -1); return; }
    if (st === RS_RECORDING) {
        const frames = S.resampleFrames >>> 0, done = S.resampleDone >>> 0;
        card(g, frames ? Math.min(99, Math.floor(done * 100 / frames)) : -1);
        return;
    }
    if (st === RS_DONE) {
        if (!g.stopSent) { g.stopSent = true; S.pendingDefaultSetParams.push({ key: 'transport', val: 'stop' }); }
        if (sampling() || S.playing) return;         /* the file is still being written; the stop lands */
        const [s] = os.stat(k.path);
        if (!s) { fail(g, 'Track ' + (k.t + 1) + ' not saved'); return; }
        if (g.clip && g.seq < 0) {
            /* the last bake's answer, before this one is asked for: what
             * follows it is this one's (a Merge has it from its list) */
            const r = parseSongComps(dspAnswer('song_comps'));
            if (!r) {
                if (!g.ansAt) g.ansAt = nowMs();
                if (nowMs() - g.ansAt > ANSWER_MS) fail(g, 'No response');
                return;
            }
            g.seq = r.seq;
        }
        S.pendingDefaultSetParams.push({ key: 'resample_clear', val: '1' });
        S.pendingDefaultSetParams.push({ key: 'song_au_bake', val: k.t + ' ' + k.id + ' ' + k.span + ' |' + k.path });
        Object.assign(g, { phase: 'bake', at: nowMs() });
        return;
    }
    if (st === RS_CANCELLED) { if (!sampling()) fail(g, 'Canceled'); return; }
    if (st === RS_FAILED) {
        const err = parseInt(dspAnswer('resample_err'), 10) | 0;
        if (S.playing) S.pendingDefaultSetParams.push({ key: 'transport', val: 'stop' });
        fail(g, RS_ERR_TEXT[err] || 'Could not start');
    }
}

/* A project switch: the render belonged to the last one. */
export function songBakeDrop() {
    const g = S.songBake;
    if (!g) return;
    /* a take still running ends, and its outcome is cleared (else the next
     * take waits for an idle engine forever); its file goes */
    const k = g.list[g.i];
    if (g.phase === 'run') S.pendingDefaultSetParams.push({ key: 'transport', val: 'stop' });
    if (g.phase === 'run' || g.phase === 'bake') S.pendingDefaultSetParams.push({ key: 'resample_clear', val: '1' });
    if (k && !k.baked && g.phase !== 'bake') { try { os.remove(k.path); } catch (e) { /* never written */ } }
    S.songBake = null;
    S.resampleTake = null;
}
