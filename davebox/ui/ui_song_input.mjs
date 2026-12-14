/* ui_song_input.mjs — the song world's controls: into and out of it,
 * the steps (a hold, its menu, the loop, copy, delete), the pads and side
 * buttons under a held step, Play, Record, paging and zoom, the buttons.
 * (ui_song.mjs is the front.) */
import { S, songEmptyMirror } from './ui_state.mjs';
import { MoveLoop, MoveMainButton, MoveMainKnob, MoveNoteSession } from './ui_constants.mjs';
import { MoveDown, MoveLeft, MoveRight, MoveUp } from '/data/UserData/schwung/shared/constants.mjs';
import { decodeDelta } from '/data/UserData/schwung/shared/input_filter.mjs';
import { nowMs } from './ui_clock.mjs';
import { showActionPopup } from './ui_persistence.mjs';
import { bulkDecode, bulkEncode } from './ui_automation.mjs';
import { atRestUnderSong } from './ui_input_cc.mjs';
import { STEP_HOLD_MS } from './ui_tick.mjs';
import { songClipEdExit } from './ui_song_clipedit.mjs';
import { dlgCC, songDlgShown, songModalUp } from './ui_song_dialog.mjs';
import { colorTurn, copyArmed, copyRegion, copyStep, copyTap, copyToggle, link, loopOneStep, menuSel,
         outArmed, regionDo, regionRows, resize, setLoop, startDelete, takeOut } from './ui_song_edit.mjs';
import { repaint, songHeldGrid } from './ui_song_leds.mjs';
import { SESSION_ROWS, SONG_ZOOMS, heldRegion, holdAssigned, lastPage, posText, sideRow,
         songRegionAt, songReread, songStepPos, spanText, srEnd, stepSpan, stepTarget,
         trackHas } from './ui_song_model.mjs';
import { songPoll } from './ui_song_poll.mjs';
import { songSqReset, songSqWaits } from './ui_song_sq.mjs';
import { linkWrite, songDropQueue, songWrite } from './ui_song_queue.mjs';
import { remoteAskReset } from './ui_remote_ask.mjs';
import { remoteSongAudDrop } from './ui_song_remote.mjs';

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
    songReread();                           /* whatever the DSP holds, read it */
    songPoll(entryRead());
}

/* Entering reads the song in ONE round trip (the host's bulk read): the keys
 * songPoll reads, the regions among them (just marked unread). A key a short
 * answer lacks is read on its own. */
const ENTRY_KEYS = ['song_pos', 'song_digest', 'song_cs', 'song_sr'];
function entryRead() {
    const vals = bulkDecode(host_module_get_params(bulkEncode(ENTRY_KEYS)));
    const got = new Map();
    if (vals.length === ENTRY_KEYS.length) ENTRY_KEYS.forEach((k, i) => got.set(k, vals[i]));
    return (k) => (got.has(k) ? got.get(k) : host_module_get_param(k));
}

/* Out of the song world. The caller puts the clip world's view back. */
export function songLeave() {
    S.songView = false;
    songResetHolds();
    songClipEdExit(false);
}

/* A project opens (restoreUiSidecar): in Session, never in the last one's
 * song. */
export function songProjectReset() {
    if (S.songView || S.songClipEd) songLeave();   /* (the editor too) */
    /* and the engine's side of it, whatever the UI held (a UI rebuilt over a
     * live engine): no editor, no editor loop */
    host_module_set_param('song_edit', '0 0');
    host_module_set_param('song_aud', '-1');
    remoteAskReset();
    songDropQueue();
    songSqReset();
    S.song = songEmptyMirror();
    S.songPage = 0;
}

export function songResetHolds() {
    if (S.songHeld && S.songHeld.linked) linkWrite('song_link_done', '');
    S.songHeld = null;
    S.songDlg = null;
    S.songLoopHold = null;
}

/* Note/Session with something open in the song world: it all closes. */
export function songCloseOpen() {
    songResetHolds();
}

/* The song world sits on Track View: anything that moved the view to Session
 * without passing through Note/Session ends it. */
export function songLive() {
    if (!S.songView) return false;
    if (S.sessionView) { songLeave(); return false; }
    return true;
}

export function songAtRest() {
    return atRestUnderSong() && !S.bankMapUp;
}

/* The hold becomes the menu once it is a hold: past the threshold, on a
 * region, nothing else done with it. */
export function holdTick() {
    const h = S.songHeld;
    if (h && h.arm && !copyArmed(h)) { h.arm = null; S.screenDirty = true; }
    if (h && h.out && !outArmed(h)) { h.out = null; S.screenDirty = true; }
    if (!h || h.menu || h.used || holdAssigned(h) || songModalUp() || S.songLoopHold) return;
    if (nowMs() - h.t0 < STEP_HOLD_MS || heldRegion(h) < 0) return;
    h.menu = { sel: 0 };
    S.screenDirty = true;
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
        else showActionPopup('CAN NOT DELETE', 'NO REGION HERE');
    } else if (S.copyHeld) {
        copyStep(k);
    } else {
        const pos = stepTarget(k), i = songRegionAt(pos);
        S.songHeld = { btn: k, pos, t0: nowMs(), rs: i >= 0 ? S.song.sr[i].start : -1, used: false,
                       linked: false, isNew: i < 0, assigned: new Array(8).fill(-1), menu: null };
    }
    repaint();
    return true;
}

/* Only a release whose press the song took is the song's. */
export function songOnStepRelease(k) {
    if (!S.songStepsDown.delete(k)) return false;
    const h = S.songHeld;
    if (h && h.btn === k) {
        S.songHeld = null;
        if (h.linked) linkWrite('song_link_done', '');
        repaint();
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
    remoteSongAudDrop();                     /* (a region loop a browser left on) */
    let from;
    if (h) {
        h.used = true;
        from = h.pos;
        const lq = S.launchQuant | 0;
        /* a queued jump only while the song runs (the engine queues it
         * then, and otherwise starts the song at once, seq8_song_verbs) */
        if (S.song.run && S.playing && !S.shiftHeld && lq > 0) {
            if (songSqWaits('CAN NOT JUMP')) return true;
            host_module_set_param('song_jump', String(from));
            showActionPopup('JUMP TO ' + posText(from), 'AT ' + (JUMP_AT[lq] || 'NEXT BAR'));
            return true;
        }
    } else {
        if (S.playing && !S.shiftHeld) return false;
        from = m.loopSet && m.loopOn ? m.loopA : 0;
    }
    if (songSqWaits('CAN NOT PLAY SONG')) return true;
    host_module_set_param('song_play', String(from));
    return true;
}

/* Hold Note/Session + Play: every track back on the song (from either world).
 * Returns true when it took the press. */
export function songBackChord() {
    if (!S.nsHeld || !S.song.run || !S.song.off) return false;
    if (songSqWaits('CAN NOT GO BACK')) return true;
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
        /* (a press that ends a take or a Step Record: Track View's) */
        if (S.recordArmed || S.stepRecActive) return false;
        const e = S.songClipEd, t = S.activeTrack, w = S.song.sr.find((x) => x.id === e.id);
        if (S.songDlg) return true;
        if (!trackHas(w, t)) { showActionPopup('NO CLIP IN REGION'); return true; }
        /* Track View's own, into the clip the editor opened (the track's active
         * clip while it is open): a take (an Audio track's of its input,
         * ui_audio_rec), or with Shift, Step Record */
        return false;
    }
    if (!songLive() || songModalUp() || !songAtRest()) return false;
    /* Shift + Record too: Step Record is the clip world's, and would write
     * Session clips from the song's steps */
    showActionPopup(S.shiftHeld ? 'CAN NOT STEP RECORD' : 'CAN NOT RECORD', 'OPEN A REGION FIRST');
    return true;
}

/* A held step has the pads: they are Session clips, not notes. */
function heldPads() { return !!S.songHeld && songAtRest(); }

/* The song has the pads (a held step's grid, or a dialog over it), so the
 * engine must not play them: it gets every pad straight from the hardware, and
 * a press taken here still sounded the track's instrument
 * (_padDispatchMutedNow). What songOnPadPress and songAnyViewInput take. */
export function songPadsTaken() {
    return songDlgShown() || (S.songView && !S.sessionView && heldPads());
}

/* Pads: with a step held, the Session grid — a pad links that clip, or takes
 * that track out when it is the clip the region already has; in a unique
 * region only its top-row pads, each taking its track out (songHeldGrid).
 * With none held, the instrument's (not ours). */
export function songOnPadPress(d1) {
    if (d1 >= 68 && d1 <= 99 && S.songClipEd && S.songDlg) return true;   /* (under the editor's prompt) */
    if (d1 < 68 || d1 > 99 || !songLive()) return false;
    if (songModalUp()) return true;
    if (!heldPads()) return false;
    S.songPadsDown.add(d1);
    const off = d1 - 68, t = off % 8, row = S.sceneRow + 3 - Math.floor(off / 8);
    const g = songHeldGrid();
    if (g.copy) copyTap(t, row);
    else if (g.uq) { if (row === S.sceneRow && g.has(t, row)) takeOut(t); }
    else if (g.has(t, row)) takeOut(t);
    else link(t, row);
    repaint();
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
    /* Loop let go while something else took the screen (a Shift + step
     * shortcut, say): the hold ends there, doing nothing — its release
     * would otherwise never reach loopCC and the hold would outlive Loop */
    if (d1 === MoveLoop && d2 === 0 && S.songLoopHold && !songAtRest()) {
        S.songLoopHold = null;
        repaint();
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
        if (d2 === 127 && S.songHeld && S.songHeld.copy) copyTap(-1, sideRow(d1));
        else if (d2 === 127 && S.songHeld && !songHeldGrid().uq) {   /* (a unique region takes no scene) */
            link(-1, sideRow(d1));
            repaint();
        }
        /* a side button alone is nothing here: launching is the clip world's */
        return true;
    }
    if ((d1 === MoveUp || d1 === MoveDown) && S.songHeld) {
        /* the Session rows under a held step, as in Session View */
        if (d2 === 127) {
            S.sceneRow = Math.max(0, Math.min(SESSION_ROWS - 4, S.sceneRow + (d1 === MoveDown ? 1 : -1)));
            repaint();
        }
        return true;
    }
    if (d1 === MoveLeft || d1 === MoveRight) {
        /* not while a step is held: it is a place, and the steps keep it in
         * view (Loop's taps are places too, so paging between them is fine) */
        if (d2 === 127 && !S.songHeld) {
            if (S.shiftHeld) zoom(d1 === MoveRight ? -1 : 1);
            else page(d1 === MoveRight ? 1 : -1);
            repaint();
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
        S.songDlg = { kind: 'menu', sel: 0 };
        S.screenDirty = true;
        return true;
    }
    return false;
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
            if (m.loopSet && !songSqWaits('CAN NOT CLEAR LOOP')) {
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
                if (!songSqWaits('CAN NOT LOOP')) {
                    m.loopOn = !m.loopOn;
                    songWrite('song_loop_on', m.loopOn ? '1' : '0');
                    showActionPopup('SONG LOOP', m.loopOn ? 'ON' : 'OFF');
                }
            } else {
                showActionPopup('NO LOOP', 'HOLD LOOP, TAP 2 STEPS');
            }
        }
    }
    repaint();
}
