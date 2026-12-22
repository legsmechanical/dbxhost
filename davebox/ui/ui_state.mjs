/* ui_state.mjs
 * All shared mutable state for SEQ8.
 * Import: import { S } from './ui_state.mjs';
 * Read: S.varName   Write: S.varName = v  or  S.arr[i] = v
 */

import { CLIP_SLOTS, CLIP_HID0, PAD_MODE_CONDUCT, NUM_TRACKS, BANK_STEP, DEFAULT_TRACK_OCTAVE } from './ui_constants.mjs';
/* ui_engine.mjs imports nothing local, so this cannot cycle. */
import { CHAIN_SLOTS } from './ui_engine.mjs';

/* ---- the transient BANK DISPLAY window -------------------------------------
 *
 * ⚠⚠ WHY THIS HAS AN OWNER. `bankSelectTick` is armed from ten places and
 * cleared from six, across five files, and the clears are TEARDOWNS on input
 * edges — the Shift press/release, the jog-touch release, a project switch.
 * Nothing orders them against the arms, so a feature that arms the window
 * during an input event gets it wiped microseconds later by an edge handler
 * further down the SAME event, and the symptom is always "the thing I just
 * chose never appeared".
 *
 * That happened three times in one day (2026-08-25): a committed bank pick, the
 * bank a pick landed on, and the Shift+click latch — each fixed by adding
 * another `&& !justDidTheThing` to another teardown. Josh, correctly: fix the
 * issue rather than working around it each time.
 *
 * So the rule lives here, once: A STAND-DOWN THAT RUNS IN THE SAME INPUT PASS
 * AS AN ARM IS STALE and does nothing. A teardown cannot clear something that
 * was deliberately set after the event it is tearing down began.
 *
 * `force` is for the two places that genuinely mean "no window": Back
 * dismissing the screen, and the SILENT re-entry, whose whole purpose is to
 * arrive without the display window opening. */
/* THE ONE CLOCK for UI timing (see ui_clock.mjs for the reasoning): ms, never
 * ticks — the tick rate is whatever the tick's cost allows. Tests drive time
 * by bumping S.tickCount; with S.clockFollowTicks the clock follows at the old
 * device cadence so "tickCount += 25" still crosses a 200 ms threshold. */
export const TICK_MS_FOR_TESTS = 10.6;
/* ⭑ Can the jog open the held step's page right now? A step is held, it HAS a
 * note (the page edits a note's length/velocity/…; an empty step has nothing
 * on it — Josh, 2026-09-22: "should only work when you're holding a step with
 * a note"), and we are not already on the STEP bank. The jog, both footers and
 * the hold's hint card all ask this, so none of them can promise what another
 * refuses. A pad pressed during the hold adds a note and makes it true.
 * ⚠ "Has a note" is known at the PRESS (stepWasEmpty, from the step grid); a
 * melodic step's heldStepNotes are only read at the hold threshold, and
 * reading those alone left the footer with no jog pair for the first 250 ms
 * of every hold (device, 2026-09-22). */
export function stepRevealAvailable() {
    return S.heldStep >= 0 && (S.heldStepNotes.length > 0 || !S.stepWasEmpty)
        && !S.sessionView && S.activeBank !== BANK_STEP;
}

/* Has the step press become a HOLD (past the tap window, or promoted by a
 * turn)? Until then it may still be a tap that toggles the step, so the
 * footers keep saying what they said — a tap must not flicker them. */
export function stepHoldEstablished() {
    return S.heldStep >= 0 && !(S.heldStepBtn >= 0 && S.stepBtnPressedTick[S.heldStepBtn] >= 0);
}

/* The loop-length view is up: Loop held, or latched by a tap (Track View). */
export function loopViewActive() {
    return S.loopHeld || S.loopLatched;
}

/* End a latched loop view. Returns whether one was latched; the caller redraws
 * (and invalidates the LED cache — a page-copy source stops blinking). */
export function endLoopLatch() {
    if (!S.loopLatched) return false;
    S.loopLatched = false;
    if (!S.loopHeld) {
        S.loopJogActive = false;
        /* the view is gone, so a page copy ends with it (as on Loop release) */
        if (S.copySrc && (S.copySrc.kind === 'page' || S.copySrc.kind === 'cut_page'))
            S.copySrc = null;
    }
    S.screenDirty = true;
    return true;
}

/* Drop every undo/redo unit — called when a project loads: each one describes
 * the project open before it, and an Undo after the switch restored THAT
 * project's clips into this one (2026-10-01). The DSP drops its slots in
 * state_load. */
export function forgetUndo() {
    S.undoAvailable = false; S.redoAvailable = false;
    S.undoSnapshot = null;   S.redoSnapshot = null;
    S.undoSeqArpSnapshot = null; S.redoSeqArpSnapshot = null;
    S.undoJs = null;         S.redoJs = null;
    S.undoJsPatch = null;    S.redoJsPatch = null;
}

/* Per-project UI state that is saved NOWHERE — not in the DSP state, not in the
 * UI sidecar — back to a fresh project's, when a project loads. Each of these
 * kept the PREVIOUS project's value (2026-10-02 audit): the drum lane page was
 * even pushed into the new project's DSP by restoreUiSidecar; drum perform mode
 * left the pads routed to the repeat handlers while the DSP (reset by its own
 * state_load) played normally; a repeat latched while stopped stayed latched.
 * Values the DSP holds are re-read after the load, not reset here. */
export function forgetProjectJs() {
    for (let t = 0; t < NUM_TRACKS; t++) {
        S.drumLanePage[t]              = 0;
        S.drumPerformMode[t]           = 0;
        S.drumRepeatHeldPad[t]         = -1;
        S.drumRepeatLatched[t]         = false;
        S.drumRepeatHeldPadsStack[t].length = 0;
        S.drumRepeat2HeldLanes[t].clear();
        S.drumRepeat2LatchedLanes[t].clear();
        S.lastTarpStyle[t]             = 1;
        S.clipAdaptiveMode[t]          = new Array(CLIP_SLOTS).fill(false);
        S.clipLengthManuallySet[t]     = new Array(CLIP_SLOTS).fill(false);
        S.drumLaneLengthManuallySet[t] = false;
        S.drumLastVelZone[t]           = 12;
    }
    S.sessMacros = false;                     /* Session opens on its mixer */
    S.followPaused = false;
    /* The engine's edit revision is the last project's: the next poll adopts
     * the new one instead of reading a change as an edit to re-sync. */
    S.lastRemoteRev = undefined;
}

/* True when knob k on the active bank shows its alt (KNOB_ALTS). */
export function knobAltOn(k) { return !!(S.knobAlt & (1 << k)); }

export function nowMs() {
    return S.clockFollowTicks ? Math.round(S.tickCount * TICK_MS_FOR_TESTS) : Date.now();
}

/* ⭐ ONE UNDO UNIT. Raising this is what makes the Undo button do anything — the
 * DSP may have taken a perfect snapshot and it stays unreachable until this is set
 * (three banks shipped exactly that bug, 2026-09-13).
 *
 * ⚠⚠ ONLY CALL IT WHEN A SNAPSHOT WAS ACTUALLY TAKEN. `S.undoAvailable` is a
 * single untyped boolean and the Undo handler unconditionally sends `undo_restore`,
 * so raising it for a no-op makes Undo revert an unrelated OLDER edit still sitting
 * in the DSP's one-deep slot.
 *
 * Lives here rather than in ui_editops so any module can raise a unit without
 * importing that file (which imports ui_sound, so the reverse would cycle). */
/* A song step leaving the Undo button: the engine lets go of it and of the
 * rows it kept for it (a deleted unique region's notes). */
function dropSongUndo() {
    if ((S.undoJs && S.undoJs.kind === 'song') || (S.redoJs && S.redoJs.kind === 'song'))
        host_module_set_param('song_undo_drop', '');
}

export function noteUndoUnit() {
    dropSongUndo();
    S.undoUnitSeq++;
    S.undoAvailable = true; S.redoAvailable = false;
    S.undoSnapshot = null;  S.redoSnapshot = null;
    /* ⚠⚠ AND IT RETIRES ANY JS-ONLY UNIT. The two cannot both be pending: the Undo
     * handler checks the JS unit FIRST and returns, so a stale one would swallow the
     * press and leave this DSP snapshot unreachable. Clearing it HERE rather than at
     * every call site is deliberate — `undoSeqArpSnapshot` took the other approach
     * and needs 31 hand-written nulls, three of which are missing. */
    S.undoJs = null; S.redoJs = null;
    S.undoJsPatch = null; S.redoJsPatch = null;
    /* ⚠⚠ AND THE SEQ ARP SIDECAR, for the same reason and in the same one place.
     * It is cleared at 31 hand-written sites across five files and THREE ARE MISSING
     * — `resetFxBanks`, `resetTarp` and `resetSingleFxBank` — so the drum
     * Shift+Delete arm and the ARP IN arm both left a stale MELODIC sidecar armed,
     * and a later Undo wrote a previous track's SEQ ARP values over the card.
     * ⓘ Safe here: the one site that legitimately SETS it (the melodic Shift+Delete
     * arm) does so AFTER its reset has called this. */
    S.undoSeqArpSnapshot = null;
}

/* ── A JS-ONLY UNDO UNIT ────────────────────────────────────────────────────
 *
 * For state no DSP snapshot can reach: per-TRACK params (ARP IN), the audio
 * engine (the SOUND + CONFIG levels), and pure-JS stores (MACROS).
 *
 * ⚠⚠ WHY THIS HAD TO EXIST BEFORE ANY OF THOSE COULD BE UNDOABLE. `undoAvailable`
 * is one untyped boolean and the handler UNCONDITIONALLY sends `undo_restore`. So
 * simply raising the flag after a JS-only change would ALSO revert whatever clip
 * edit still sits in the DSP's one-deep slot — a gesture that undoes something the
 * user did five minutes ago, silently. The handler now checks for a JS unit first
 * and, finding one, does NOT involve the DSP at all. Same shape the device-snapshot
 * recall already uses.
 *
 * `undo` and `redo` are CLOSURES supplied by the capturing module, which keeps the
 * appliers where the state lives and needs no registry — and no import cycle, since
 * ui_state imports nothing of theirs.
 *
 * ⚠ ONE DEEP, like every other layer here. A second unit discards the first. */
/* ── A JS PATCH THAT RIDES A DSP UNIT ───────────────────────────────────────
 *
 * The sibling of markJsUndo, for a gesture that changes BOTH clip state (covered by
 * a DSP snapshot) and state no snapshot reaches. A pure JS unit is wrong there: the
 * handler would short-circuit and the clip half would never be restored.
 *
 * So this runs ALONGSIDE the DSP restore — captured before, applied after — which
 * is the shape `undoSeqArpSnapshot` already uses for the SEQ ARP card.
 *
 * ⚠⚠ CALL ORDER: `noteUndoUnit()` FIRST, then this. noteUndoUnit deliberately
 * clears a pending patch (a later unrelated clip edit must not leave one armed), so
 * setting the patch first would throw it away.
 * ⚠ The DSP re-read lands 5 ticks later (S.pendingUndoSync), so a patch may only
 * own state the DSP does NOT hold — otherwise syncClipsTargeted overwrites it. */
export function markJsUndoPatch(kind, undo, redo) {
    S.undoJsPatch = { kind: kind, undo: undo, redo: redo };
    S.redoJsPatch = null;
}

/* `owner`: which store a 'macros' unit puts back (macroUndoRetire). */
export function markJsUndo(kind, undo, redo, owner) {
    if (kind !== 'song') dropSongUndo();
    S.undoJs = { kind: kind, undo: undo, redo: redo, owner: owner };
    S.redoJs = null;
    /* ⚠⚠ AND IT RETIRES A PENDING PATCH — the mirror of noteUndoUnit clearing a
     * pending unit. The three are alternatives for ONE press: the handler takes the
     * JS unit and returns, so a patch left armed here would never apply, then ride
     * some LATER, unrelated DSP restore and corrupt it. A test caught exactly that. */
    S.undoJsPatch = null; S.redoJsPatch = null;
    /* …and the SEQ ARP display sidecar, for the same reason. A test caught this one
     * too: the ARP IN reset became a JS unit, so it stopped passing through
     * noteUndoUnit and started leaking a stale sidecar again. EVERY way of claiming
     * an undo unit must retire the others. */
    S.undoSeqArpSnapshot = null;
    S.undoAvailable = true; S.redoAvailable = false;
    /* A device-snapshot recall is a different mechanism with its own slot; a JS
     * unit supersedes it for the same reason a DSP unit does. */
    S.undoSnapshot = null; S.redoSnapshot = null;
}

export function armBankDisplay() {
    S.bankSelectTick = nowMs();              /* the window is a DURATION (ms) */
    S.bankDisplayArmedTick = S.tickCount;    /* "armed this pass" is a tick identity */
}

/* A FOLLOW arrival (item 20, 2026-09-05) is not a bank gesture: sound mode's
 * entry paths arm the window as they always did, and the follow puts it back
 * where it was — the "silent on return" law (08-25), owned here like every
 * other write to the field. Read before the entry, restore after. */
export function bankDisplayStamp() { return S.bankSelectTick; }
export function restoreBankDisplay(stamp) { S.bankSelectTick = stamp; }

export function standDownBankDisplay(force) {
    if (!force) {
        if (S.bankDisplayArmedTick === S.tickCount) return;   /* armed this pass */
        if (S.bankCardLatched) return;                        /* held until Back */
    }
    S.bankSelectTick = -1;
}

/* Conductor track index derived from pad_mode — the reliable source. The
 * S.conductorTrack mirror can be stale/-1 (flaky single-tick load readback), so
 * anything that must KNOW the conductor (not just "am I viewing it") derives it
 * here, the same way the banks key off S.trackPadMode. -1 = no conductor.
 * Lives here (not ui.js) so ui_export.mjs can import it without a cycle. */
export function conductorTrackIdx() {
    let t;
    for (t = 0; t < 8; t++) if (S.trackPadMode[t] === PAD_MODE_CONDUCT) return t;
    return -1;
}

export const PERF_FACTORY_PRESETS = [
    /* bits: 0=Oct↑ 1=Oct↓ 2=Sc↑ 3=Sc↓ 4=5th 5=Triton 6=Drift 7=Storm
             8=Soft 9=Hard 10=Cresc 11=Pulse 12=Sdchn 13=Stac 14=Lgto 15=RmpG
             16=½time 17=3Skip 18=Phnm 19=Sprs 20=Gltch 21=Stggr 22=Shfl 23=Back */
    { name: 'Float',    mods: (1<<2)|(1<<14) },           /* Sc↑ + Lgto */
    { name: 'Sink',     mods: (1<<1)|(1<<8)|(1<<13) },    /* Oct↓ + Decrsc + Stac */
    { name: 'Heartbt',  mods: (1<<11)|(1<<16) },          /* Pulse + ½time */
    { name: 'F.Dust',   mods: (1<<7)|(1<<9)|(1<<19) },    /* Storm + Swell + Sprs */
    { name: 'Robot',    mods: (1<<5)|(1<<11)|(1<<17) },   /* Triton + Pulse + 3Skip */
    { name: 'Dissolve', mods: (1<<6)|(1<<8)|(1<<18) },    /* Drift + Decrsc + Phnm */
    { name: 'Chaos',    mods: (1<<7)|(1<<20)|(1<<23) },   /* Storm + Gltch + Back */
    { name: 'Lift',     mods: (1<<2)|(1<<10)|(1<<15) },   /* Sc↑ + Cresc + RmpG */
];

/* The song's mirror of the engine's store (ui_song.mjs: song_digest, song_sr,
 * song_cs, song_pos, song_ms), empty: at start, and after a project load or
 * Clear Song. */
export function songEmptyMirror() {
    return { rev: -1, len: 0, loopSet: false, loopOn: false, loopA: 0, loopB: 0,
             jobs: 0, jseq: -1, run: false, pos: 0, off: 0,
             msCount: 0, msFull: false, rec: false, msRev: -1, recSeq: -1,
             sr: [], cs: null, csTxt: '', udSeq: -1, udJob: false };
}

export const S = {
    /* The global groove (the engine's; these mirror it). Kind: 0 Off,
     * 1 Swing 1/16, 2 Swing 1/8, 3 a table. Name: a table's. */
    grooveKind: 1,
    grooveAmt: 0,
    grooveName: '',
    grooveFile: '',        /* the file the project's loaded groove came from (the sidecar's); the browser opens on it */
    /* A loaded groove's own amounts (the engine's; mirrors). */
    grooveTiming: 100,
    grooveVelocity: 0,
    grooveRandom: 0,
    pendingGrooveMenuReturn: false, /* a groove was chosen in the list: the tick reopens Project Settings on Groove */
    pendingGrooveMakeOpen: false, /* Groove > Browse... picked in the menu; the tick opens the list (a folder listing) */
    inpQuant: false,
    midiInChannel: 0,
    beatMarkersEnabled: true,
    /* Schwung->Link (Project Settings): publish this project's audio to Live
     * as Schwung-N / Schwung-Master Link Audio channels. Per project, Off by
     * default; pushed to the host's master_fx:link_audio_publish on every
     * restore and every change (setSchwungLinkPublish). */
    schwungLink: false,
    launchQuant: 0,
    scaleAware: 1,
    ledInitQueue: [],
    ledInitIndex: 0,
    ledInitComplete: false,
    shiftHeld: false,
    /* Note/Session physically down, and whether that press flipped the view
     * (the back-to-song chord puts a flip back) */
    nsHeld: false,
    stepsDownMask: 0,      /* step buttons physically down, bit k = step k */
    nsFlipped: false,
    altMode: false,        /* sticky PAGE alt (RPT GROOVE Vel/Nudge), toggled by jog-click; transient */
    knobAlt: 0,            /* single-knob alts on the active bank: bit k = knob k shows its alt (touch + click; KNOB_ALTS); transient */
    _altPrevBank: -1,      /* diff-guard mirror for clearing altMode on bank change */
    _altPrevTrack: -1,     /* diff-guard mirror for clearing altMode on track change */
    _altBlinkPhase: -1,    /* tick-driven phase (0/1) for the alt-mode arrow flash */
    loopHeld: false,
    /* Track View: a Loop TAP latches the loop-length view (step buttons, jog,
     * the Loop screen) until the next Loop press, Back, or a view change. Only
     * those readers ask loopViewActive(); everything else that reads loopHeld
     * still means the button is physically down. */
    loopLatched: false,
    loopUsed: false,     /* any press during this Loop hold — such a tap does not latch */
    leftHeld: false,     /* MoveLeft held — with Play, toggles Seq Follow */
    rightHeld: false,    /* MoveRight held — with Play, toggles Seq Follow */
    perfSync: true,
    perfStack: [],
    perfStickyLengths: new Set(),
    perfHoldPadHeld: false,
    perfModsToggled: 0,
    perfModsHeld: 0,
    perfLatchMode: true,
    perfLatchPressedTick: -1,
    perfSnapshots: PERF_FACTORY_PRESETS.map(function(p) { return p.mods; })
                           .concat(new Array(8).fill(0)),  /* slots 8-15 empty */
    perfRecalledSlot: -1,
    perfModPopupName: '',
    perfModPopupEndTick: -1,
    perfViewLocked: false,
    loopJogActive: false,    /* true while jog is turned with loop held (step view vs pages view) */
    loopPressTick: -1,
    loopLastTapEndTick: -999,
    /* Loop+step range gesture: held start page → tap end page → atomic loop_set.
     * Press of step A defers; tap of step B before release fires the new range
     * (and any further taps re-set end without release). Release of A with no
     * second tap falls back to the existing length-set behavior. Cleared on
     * Loop button release too so a partial gesture doesn't leak. */
    loopGestureStart: -1,
    loopGestureFired: false,
    /* Tap-loop-alone unlatch (drum tracks): snapshot taken at Loop press time
     * of "active drum track with no pads/lanes held + no notes live". On tap
     * release, unlatch all Rpt1/Rpt2 latched on that track. -1 = ineligible. */
    loopTapUnlatchTrack: -1,
    loopGestureCtx:   0,   /* 0 = melodic, 1 = drum lane, 2 = ALL LANES */
    loopGestureTrack: -1,
    loopGestureClip:  -1,
    loopGestureLane:  -1,
    padKey: 9,
    padScale: 1,
    padOctave: new Array(8).fill(3),
    padNoteMap: new Array(32).fill(60),
    padScaleSet: new Set(),      /* semitones 0-11 in current key+scale; updated by computePadNoteMap */
    /* Hidden rows are byte arrays: 520 of them would otherwise be 133k more
     * values for the garbage collector to walk, for rows most projects never use. */
    clipSteps: Array.from({length: 8}, () =>
                           Array.from({length: CLIP_SLOTS}, (_, c) =>
                               c < CLIP_HID0 ? new Array(256).fill(0) : new Uint8Array(256))),
    clipNonEmpty: Array.from({length: 8}, () => new Array(CLIP_SLOTS).fill(false)),
    clipLength: Array.from({length: 8}, () => new Array(CLIP_SLOTS).fill(16)),
    clipLoopStart: Array.from({length: 8}, () => new Array(CLIP_SLOTS).fill(0)),
    clipTPS: Array.from({length: 8}, () => new Array(CLIP_SLOTS).fill(24)),
    /* Per-clip playback direction: 0=Fwd, 1=Bwd, 2=PPFwd, 3=PPBwd.
     * Mirrors DSP clip.playback_dir; refreshed on clip switch / sidecar load. */
    clipPlaybackDir: Array.from({length: 8}, () => new Array(CLIP_SLOTS).fill(0)),
    /* Per-track-per-lane playback direction for drum (active clip's lane).
     * Mirrors DSP drum lane clip.playback_dir; refreshed on lane / clip switch. */
    drumLanePlaybackDir: Array.from({length: 8}, () => new Array(32).fill(0)),
    /* Per-clip playback style: 0=Step, 1=Audio (note-on at note's end in
     * reverse motion). Mirrors DSP clip.playback_audio_reverse. */
    clipPlaybackAudioReverse: Array.from({length: 8}, () => new Array(CLIP_SLOTS).fill(0)),
    /* Per-track-per-lane playback style for drum. */
    drumLanePlaybackAudioReverse: Array.from({length: 8}, () => new Array(32).fill(0)),
    /* "REC Unavailable / Set Dir to Fwd or Bake" confirm dialog. Set when
     * Record is pressed on a non-Forward / Audio clip. Sel: 0=OK (default,
     * dismiss), 1=BAKE NOW (opens standard bake confirm). Jog turn flips
     * selection; jog click commits. */
    recordBlockedDialog: false,
    recordBlockedDialogSel: 0,
    /* Single-OK info modal shown when Tap Tempo is invoked while Clock Slave is
     * on (tempo is Move's; there's nothing to tap). Dismissed by jog click or Back. */
    bpmMoveInfo: false,
    trackCurrentStep: new Array(8).fill(-1),
    trackCurrentPage: new Array(8).fill(0),
    activeDrumLane: new Array(8).fill(0),
    drumLanePage: new Array(8).fill(0),
    drumLaneSteps: Array.from({length: 8}, () =>
    Array.from({length: 32}, () => new Array(256).fill('0'))),
    drumLaneHasNotes: Array.from({length: 8}, () => new Array(32).fill(false)),
    drumLaneNote: Array.from({length: 8}, () =>
    Array.from({length: 32}, (_, l) => 36 + l)),
    drumLastVelZone: new Array(8).fill(12),
    drumVelZoneArmed: new Array(8).fill(false),  /* per-track: has a vel-pad been pressed? gates sticky zone for step entry */
    drumLaneLength: new Array(8).fill(16),
    drumLaneLoopStart: new Array(8).fill(0),
    drumLaneTPS: new Array(8).fill(24),
    drumLaneEuclidN: Array.from({length: 8}, () => new Array(32).fill(0)),
    drumStepPage: new Array(8).fill(0),
    drumCurrentStep: new Array(8).fill(-1),
    drumLaneFlashTick: Array.from({length: 8}, () => new Array(32).fill(-999)),
    drumLaneMute: new Array(8).fill(0),
    drumLaneSolo: new Array(8).fill(0),
    drumLaneQnt: new Array(8).fill(0),
    /* NOTE FX K5 Len: per-track[8] × per-lane[32], 0..8 (0=`--`, 1..8 = fixed). */
    drumLaneLenMode: Array.from({length: 8}, () => new Array(32).fill(0)),
    /* CLIP K8 / DRUM LANE K8 "Lgto" destructive confirm dialog. Set when the
     * user right-turns the Lgto knob. Sel: 0=OK (default, apply), 1=CANCEL.
     * Jog turn flips selection; jog click commits. */
    /* MACROS bank, Delete + jog click: clear EVERY macro assignment on the track
     * (Josh, 2026-09-13 — this REPLACES the 09-12 model's "values to defaults,
     * assignments unchanged"; it is now assignments, and only assignments).
     * ⚠ It asks first, at Josh's instruction: eight assignments are real work to
     * rebuild and nothing else on the bank is destructive. Sel 0 = OK, 1 = Cancel,
     * matching every other confirm here. */
    confirmMacroClear: false,
    /* ⭑ OPENS ON CANCEL (Josh, 2026-09-13), like confirmExitSel and
     * confirmTypeChangeSel: a destructive dialog defaults to the safe answer, so
     * a stray second click cannot wipe eight assignments. */
    confirmMacroClearSel: 1,
    confirmMacroClearTrack: -1,
    confirmMacroClearSlot: -1,
    /* The confirm is for the GLOBAL store (Session's MACROS), not a track's. */
    confirmMacroClearGlobal: false,
    /* The JS-only undo/redo unit — see markJsUndo. One deep, like every other
     * undo layer. Holds closures, so nothing may JSON-stringify it. */
    undoJs: null,
    redoJs: null,
    /* A JS patch that rides a DSP restore — see markJsUndoPatch. For a gesture whose
     * state is PART clip (snapshotted) and part not (per-track params, JS-only). */
    undoJsPatch: null,
    redoJsPatch: null,
    allLanesQntResetTick: -1,   /* tick at which to reset bankParams[t][7][3] to -1 after knob release */
    allLanesQntResetTrack: -1,
    allLanesResResetTick: -1,
    allLanesResResetTrack: -1,
    allLanesDirResetTick: -1,
    allLanesDirResetTrack: -1,
    drumPerformMode: new Array(8).fill(0),
    drumRepeatHeldPad: new Array(8).fill(-1),
    drumRepeatHeldPadVel: new Array(8).fill(100),
    drumRepeatHeldPadsStack: Array.from({length: 8}, () => []),
    drumRepeatLatched: new Array(8).fill(false),
    pendingRepeatLane: -1,
    pendingRepeatLaneTrack: 0,
    drumRepeat2HeldLanes: Array.from({length: 8}, () => new Set()),
    drumRepeat2LatchedLanes: Array.from({length: 8}, () => new Set()),
    drumRepeat2RatePerLane: Array.from({length: 8}, () => new Array(32).fill(2)),
    rpt2LoopPadUsed: false,
    drumRepeatGate: Array.from({length: 8}, () => new Array(32).fill(0xFF)),
    drumRepeatGateLen: Array.from({length: 8}, () => new Array(32).fill(8)),
    drumRepeatVelScale: Array.from({length: 8}, () =>
    Array.from({length: 32}, () => new Array(8).fill(255))),
    drumRepeatNudge: Array.from({length: 8}, () =>
    Array.from({length: 32}, () => new Array(8).fill(0))),
    /* Absolute step velocity 0..127 (0 = off), default 100. Pads write the
     * coarse ARP_VEL_CANON values; Shift+knobs in the step editor write fine. */
    seqArpStepVel: Array.from({length: 8}, () =>
    Array.from({length: CLIP_SLOTS}, () => new Array(8).fill(255))),
    tarpStepVel: Array.from({length: 8}, () => new Array(8).fill(255)),
    /* Per-step scale-degree offset (-14..+14) for SEQ ARP (per-clip) and TARP (per-track).
     * Edited via the Arp Steps interval-mode overlay (jog click on bank 4 or 5). */
    seqArpStepInt: Array.from({length: 8}, () =>
    Array.from({length: CLIP_SLOTS}, () => new Array(8).fill(0))),
    tarpStepInt: Array.from({length: 8}, () => new Array(8).fill(0)),
    /* Per-pattern step-loop length (1..8, default 8). Governs both step_vel and
     * step_int playback indexing — pattern wraps at this length. */
    seqArpStepLoopLen: Array.from({length: 8}, () => new Array(CLIP_SLOTS).fill(8)),
    tarpStepLoopLen:   new Array(8).fill(8),
    /* Arp Steps interval-mode overlay flag — true while the user has clicked
     * jog on bank 4 (SEQ ARP) or 5 (TARP). Auto-clears on next jog turn. */
    stepIntervalMode: false,
    arpVelPage: false,          /* Arp Steps' velocity page (3 of SEQ ARP / LIVE ARP) */
    /* TARP held-buffer mirror: pitches in DSP tarp.held_pitch[] for each track.
     * Polled from t{n}_tarp_held when tarp_latch is on; used to light source
     * pads in melodic Track View while the chord is latched. */
    tarpHeldNotes: Array.from({length: 8}, () => new Set()),
    noteFXRandomMode: new Array(8).fill(2),
    midiDlyRandomMode: new Array(8).fill(2),
    drumClipNonEmpty: Array.from({length: 8}, () => new Array(CLIP_SLOTS).fill(false)),
    trackActiveClip: new Array(8).fill(0),
    lastDspActiveClip: new Array(8).fill(0),
    trackQueuedClip: new Array(8).fill(-1),
    trackChannel: new Array(8).fill(1),
    /* 0-based chain slot addressed on ROUTE_SCHWUNG; mirrors the DSP's tN_slot
     * defaults. Round-robin over the available slots.
     * ⚠ This DEFAULT MAPPING is a product decision, not arithmetic: if the slot
     * count ever equals the track count, 1:1 is the obvious default and this
     * round-robin becomes the wrong answer. Keep it derived so the shape is
     * visible, but do not assume widening it is purely mechanical. */
    /* `trackSlot` lived here until a track owned its instrument. The chain a
     * track plays is now its own index — derived, never stored, so there is no
     * second copy to keep in step and no way to express an ambiguous
     * assignment. Read it through schSlotForTrack(t). */
    /* `MIDI to Track N`: 0 = this track plays its own instrument, 1..8 = it
     * plays that track's instead. Mirrors the DSP's tN_midi_to. */
    trackMidiTo: Array.from({ length: NUM_TRACKS }, () => 0),
    /* REMIX of each track's active clip: [on, TYPE 0..15, setting 0..79, ROLL velocity 0/1] (the clip pfx snapshot) */
    rmxSet: Array.from({ length: NUM_TRACKS }, () => [0, 0, 0, 1, 100, 0, 0, 0, 0, 0, 100]),
    /* REMIX K6: 0 Stutter %, 1 Rate, 2 Vel (touch + click cycles); K7: 0 Gaps, 1 Depth */
    rmxK6: 0, rmxK7: 0,
    /* REMIX's Order list for the shown clip (ui_audio rmxOrdersPoll), and Presets… open: { t, sel } */
    rmxOrders: null, rmxPresets: null,
    /* REMIX's bar picture (ui_audio rmxMapPoll): its track, and whether to read it again */
    rmxMap: null, rmxMapT: -1, rmxMapDirty: true,
    /* ...its card up: a turn reveals it, the release takes it down ("touch
     * orients, turn reveals, release commits" — UI_LANGUAGE §8) */
    rmxCard: false,
    trackRoute: new Array(8).fill(0),
    /* 1 = the track's notes go through its own slot's MIDI FX module (one is
     * loaded, Pre or Post: the engine's tN_fxpost / tN_fxpre). Mirrored here
     * for the external-MIDI path, which must hand a Move track's keyboard
     * notes to the engine rather than to Move. */
    trackFxSlot: new Array(8).fill(0),
    /* 1 = the track's MIDI FX module is PRE (the engine's tN_fxpre; the
     * module page's Position row). */
    trackFxPre: new Array(8).fill(0),
    moveCoRunTrack: -1,                       /* -1 = off; 0-3 = Move firmware is co-running on this track (dAVEBOx skips OLED; shim filters nav CCs + touch 0-9 from tool, lets them reach Move) */
    /* Move's own Settings menu, opened in co-run from Project Settings'
     * Move Settings... row (ui_corun.mjs enterMoveSettingsCoRun). A different
     * co-run from the track's: moveCoRunTrack stays -1 throughout. */
    moveSettingsOpen: false,
    moveSettingsSeen: false,                  /* Move has announced a Settings row since it opened */
    moveSettingsReturn: null,                 /* where closing lands: 'menu' (Project Settings) or 'overview' */
    moveSettingsQueue: null,                  /* [{pkt, gapMs}] still to inject to Move (its Shift+Step 2) */
    moveSettingsNextAt: 0,                    /* nowMs() at which the next queued packet goes */
    moveSettingsRetryAt: 0,                   /* nowMs() by which a Settings row should have been announced */
    moveSettingsTries: 0,
    moveSettingsClosing: false,               /* the close was asked for; the host's service return is still to come */
    moveSettingsPopped: false,                /* the service was popped; its return is still to come */
    moveSettingsCloseTries: 0,                /* Move's own close, sent while its menu was still up */
    moveSettingsCloseAt: 0,                   /* nowMs() at which the close takes its next step */
    pendingMenuAt: null,                      /* a Project Settings row label: the tick opens the menu on it */
    moveCoRunDrumHeld: new Set(),             /* d1 notes of drum lane pads currently held in co-run — per-pad Set so a 2nd simultaneous hold doesn't clobber the 1st's tracking (js-input-1). Plain pad note-off (no Shift injection) sent per held pad on physical release / co-run exit */
    trackPadMode: new Array(8).fill(0),
    /* AUDIO (ui_audio.mjs): per track per clip, the DSP's tN_au_info_C parsed. */
    auInfo: Array.from({ length: 8 }, () => new Array(CLIP_SLOTS).fill(null)),   /* [16]: a Slicer's slot (AU_SLC) */
    auSelSlice: new Array(8).fill(0),  /* the slice SLICE n edits: the last pad tapped */
    auSrc: new Array(8).fill('sample'),  /* the editor entered last: 'sample' | 'slices' (SLICES' pages read it) */
    auStrchDir: null,                    /* a Loop clip's Strch turned: { t, dir } — the cell reads x2 / /2 while K2 is in hand */
    auPage: new Array(8).fill(0),      /* the pad page of chops showing: 0..3, 32 chops a page */
    auLayout: new Array(8).fill(0),    /* PAD MODE Layout: 0 4 Rows (8 a row), 1 16 Pads (left 4x4, right 4x4) */
    auStartsRev: 0,          /* bumped when slice starts may have moved */
    auPanel: null,           /* the AUDIO editor: { t, page } (ui_audio_editor.mjs) */
    auEditor: null,          /* WAVE: { t, c, mode wave|chop|lazy, chop: { kind even|transient|manual, orig }, A, B, cur, last, endHold, ask, pick } */
    auChooser: null,         /* the sample chooser (ui_audio_chooser.mjs) */
    pendingAudioChooser: null,    /* { t, c }: the tick opens the chooser (it lists a folder) */
    confirmConvertAudio: false,   /* the convert confirm: false Drums, 'audio' -> Audio, 'resample' the resample offer, 'leave' Audio -> another */
    confirmConvertTarget: null,   /* 'leave': what the track becomes { pm, v } */
    pendingAuKit: null,
    auPadDown: new Array(32).fill(false),   /* Slice pads held: white while down (Josh, 2026-10-30: "played slice pads should be white") */           /* { t, c }: Convert to kit, run by the tick (ui_audio_kit) */
    pendingAuConvertStart: -1,    /* track whose clips the tick starts resampling (ui_audio_convert) */
    auConvertSrc: -1,             /* Flatten's take source, from its answer (-1: the conversion works it out) */
    auConvertBypass: false,       /* Flatten Post: bypass the track's insert FX once it has converted */
    auConvertWarm: false,         /* Flatten's Warm-up: each take plays its clip once first */
    auConvert: null,              /* the conversion's takes in flight */
    projectConvert: null,         /* the project changing mode: { to, todo, takes, phase, ... } (ui_project_convert) */
    auApply: null,                /* the takes being loaded into the converted clips, one per tick */
    trackVelOverride: new Array(8).fill(0),
    /* Track transpose: semitones (-24..+24) applied to EVERYTHING this track
     * plays, live and sequenced, on its way out — so it lands the same whether
     * the track drives a Schwung slot, a Move instrument, MIDI out, or another
     * track. Distinct from padOctave, which moves only what the PADS produce.
     * Held by the DSP (tN_transpose); this is the UI mirror. */
    trackTranspose: new Array(8).fill(0),
    trackLooper: new Array(8).fill(1),
    /* MUTE MODE (TRACK CONFIG "Mute"): 0 MIDI (mute stops the notes), 1 Audio
     * (the notes play on, the track's bus is muted). DSP tN_mute_mode. */
    trackMuteAudio: new Array(8).fill(0),
    /* Per-track say over the global groove's amounts: [amt, timing, velocity,
     * random], each -1 = follows the global setting, 0..100 = the track's own.
     * Held by the DSP (tN_groove_ovr); this is the UI mirror. */
    trackGrooveOvr: Array.from({ length: 8 }, () => [-1, -1, -1, -1]),
    /* Per-track pad-pressure (aftertouch) send mode: 0=Off, 1=Poly (0xA0), 2=Channel (0xD0).
     * Move route supports 0/1 only; Schwung/External support 0/1/2. Persisted in UI sidecar (am). */
    trackAtMode: new Array(8).fill(0),
    /* Per-pad last-sent aftertouch value (dedupe live send); -1 = none sent. Transient. */
    atLastSent: new Array(32).fill(-1),
    trackClipPlaying: new Array(8).fill(false),
    trackWillRelaunch: new Array(8).fill(false),
    trackPendingPageStop: new Array(8).fill(false),
    sceneBtnFlashTick: new Array(4).fill(-1),
    playing: false,
    activeTrack: 0,
    sessionView: false,
    /* SONG MODE (ui_song.mjs): a world of its own beside the clips, one view
     * drawn over Track View (sessionView false underneath: the pads play the
     * active track, the knobs are its banks). Not saved: a project reopens in
     * Session. */
    songView: false,
    clipWorldSession: true,/* the clip world's view to go back to */
    nsLeftSong: false,     /* this Note/Session press left the song world (the back-to-song chord returns) */
    song: songEmptyMirror(),
    songPage: 0,           /* the step page: 16 steps of songZoom song steps */
    songZoom: 16,          /* song steps (1/16) per step: 4, 8, 16, 32, 64, 128 */
    songHeld: null,        /* { btn, pos, t0, rs, used, linked, isNew, assigned[8], menu } while a step is down */
    songBake: null,         /* a Merge's Audio regions being rendered to one file each (ui_song_bake) */
    songClipEd: null,      /* the region clip editor, open: { id, start, len, t, name, sync, was, page, ok, rev } (ui_song.mjs) */
    songDlg: null,         /* the song's dialog (ui_song_dialog): { kind: 'menu' | 'confirm' | 'insert' | 'gap' |
                            * 'paste' | 'editlink' | 'assign' | 'sqrec', ..., anyView } — a confirm is { what, sel, title, lines };
                            * 'sqrec' is RECORD CLIPS TO SONG? (ui_song_sq) */
    songPadsDown: new Set(),
    songStepsDown: new Set(),   /* the steps whose press the song took: only their releases are its */
    songLoopHold: null,    /* while Loop is down in Song mode: { abtn, a, fired, used, swallow, t0 } (ui_song.mjs) */
    songEditMs: -1e9,
    songHidKey: '',
    /* Set when a project LOAD changes sessionView: that edge is not the user
     * entering Session View, so it must not release a saved LIVE ARP latch. */
    sessionViewFromLoad: false,
    hasInitedOnce: false,
    /* This session runs WITHOUT MOVE (a project's own mode, fixed for the life
     * of the session): no Move instruments, effects, settings or clock. Set once
     * by init() from the host; everything Move-only is declared under it. */
    nativeMode: false,
    _forceSessionCold: false,   /* set on the first init() of a fresh runtime (cold load) so restoreUiSidecar opens in Session view regardless of the saved sv; a resume (JS kept in memory) leaves it false. See ui.js init + restoreUiSidecar. */
    sceneRow: 0,
    flashEighth: false,
    flashSixteenth: false,
    masterPos: 0,
    pendingSessionAfterCoRun: false, /* Note/Session left a co-run: land on Session View once it has ended (ui_tick) */
    midiMuted: null,     /* MIDI browser preview muted (ui_prefs). null = not yet read */
    midiMap: null,       /* MIDI browser drum Map: off | gm | move (ui_prefs). null = not yet read */
    battery: null,       /* ui_battery: { pct, charging, low } from Move's power report; null = not read yet. */
    lowBattUp: false, lowBattNextMs: 0, lowBattEatRelease: false,   /* ui_battery: the low-battery card */
    cardHoldMs: null,    /* Card Hold (ui_prefs): ms a knob's page stays after the release. null = not yet read; absent file = 0 (off). */
    cardHoldUntil: -1,   /* clock ms the held page comes down; -1 = none */
    cardHoldAt: '',      /* where it was armed: view:track:bank */
    seqFollowOn: null,   /* Seq Follow (ui_prefs): one device-wide switch. null = not yet read; absent file = on. */
    pendingMidiImportOpen: -1, /* K8 Import clicked on this track; the tick opens it (a folder listing) */
    followPaused: false, /* an arrow press while playing paused Seq Follow; the next real transport stop clears it */
    bluetoothOn: null,   /* the Bluetooth switch (global menu): the radio is powered. null = not yet read from the device-global pref file; no file = On (the radio is left as found). */
    daveWindowOn: null,  /* the Daves switch (global menu): true = a collected Dave scrolls through the session banner while playing; false = static wordmark. null = not yet read from the device-global pref file; DEFAULT OFF (Josh, 2026-09-05 — ON for one build, then back off). */
    bannerDave: -1,      /* frame index of the Dave scrolling in the session banner while playing; -1 = none (stopped, or nothing collected). Picked on the play edge by bannerDaveSync. */
    dspLooperState: 0,
    dspMergeState: 0,
    dspMergeDstClip: 0,
    dspMergeTrack: -1,
    pendingMergeArm: false,
    pendingBankRefresh: -1,
    tickCount: 0,
    cachedSceneAllPlaying: new Array(16).fill(false),
    cachedSceneAllQueued: new Array(16).fill(false),
    cachedSceneAnyPlaying: new Array(16).fill(false),
    activeBank: 0,
    /* Per-track snapshot of activeBank. Saved at every track switch, restored
     * on track switch and on sidecar load. activeBank remains the live mirror
     * for the currently-active track; this array is the storage that survives
     * track changes and session reload. Sidecar v=8. */
    trackActiveBank: new Array(8).fill(0),
    /* Latches: track-button LED reclaim after Move-native co-run exit (Move
     * firmware writes CC 40-43 colors during co-run; dAVEBOx must blank them
     * once on exit). */
    _moveCoRunTrackLedsActive: false,
    knobTouched: -1,
    /* Physically-held knob index (-1 none). Unlike knobTouched, this is set ONLY
     * by a real touch note-on and cleared ONLY by its release — never by a knob
     * turn or the post-turn highlight timeout. Lets the highlight/overlay persist
     * until the finger lifts, and lets the enum overlay reveal on turn only. */
    knobPhysIdx: -1,
    knobAccum: new Array(8).fill(0),
    knobLastDir: new Array(8).fill(0),
    knobLocked: new Array(8).fill(false),
    knobTurnedTick: new Array(8).fill(-1),
    bankSelectTick: -1,
    jogTouched: false,
    jogTouchPhys: false,        /* the finger is on the jog, whoever took the touch (ui.js, both edges) */
    stretchBlockedEndTick: -1,
    noNoteFlashEndTick: -1,
    trackOctave: new Array(8).fill(DEFAULT_TRACK_OCTAVE),
    actionPopupEndTick: -1,
    actionPopupLines: [],
    /* True when standalone/scripts/preflight.sh found a stock-tree seam broken
     * at launch (DAVEBOX_HOST_DIR + '/preflight_failed'). Read once at init;
     * the project picker's resting screen shows a footer notice, never a popup
     * — a preflight problem is worth SURFACING, not interrupting the picker for. */
    preflightFailed: false,
    actionPopupHighlight: -1,
    actionPopupCard: false,     /* draw as the notice card (all but the gauge) */
    actionPopupDefers: false,   /* plain popup: waits while a step is held / knob touched */
    actionPopupStepHint: false, /* the held-step jog hint: gone once the hold is used or ends */
    /* 0..1 fill for a popup that reads a LEVEL rather than an event; -1 = none.
     * Kept separate from the lines so the bar needs no string sniffing. */
    actionPopupGauge: -1,
    actionPopupGaugeMark: -1,      /* 0..1 reference tick (unity), -1 = none */
    clockShiftTouchDelta: 0,
    screenDirty: true,
    lastBlinkOn: null,
    bankParams: null,  /* set in ui.js after BANKS is defined */
    /* Per-clip "has recorded aftertouch automation" (AUTOMATION-bank indicator). */
    clipAtHas: Array.from({length: 8}, () => new Array(CLIP_SLOTS).fill(false)),
    /* CC-knob acceleration (fractional accumulator + run-based gain): per knob,
     * last turn time, direction, consecutive-detent run, and the sub-unit
     * accumulator. */
    knobAccelLast: new Array(8).fill(0),
    knobAccelDir:  new Array(8).fill(0),
    knobAccelRun:  new Array(8).fill(0),
    knobAccelAcc:  new Array(8).fill(0),
    heldStepBtn: -1,
    heldStep: -1,
    heldStepNotes: [],
    stepWasEmpty: false,
    stepWasHeld: false,
    /* A knob edit while a step is pressed is a HOLD, however fast it came: set
     * by ui_automation's lock write, consumed by the tick's hold-threshold
     * check, so the release cannot tap-toggle the note a lock was just
     * written on. */
    stepHoldPromote: false,
    /* THE CLOCK (ui_clock.mjs): ms at the top of this tick, and the test switch. */
    clockMs: 0,
    clockFollowTicks: false,
    /* How long a knob / jog touch release waits before it counts, so a light
     * finger's drop-outs never reach the handlers (ui_touch_hold.mjs). 0 = off. */
    touchHoldMs: 100,
    /* THE REVEAL (spec §2): while a step is held, a jog turn right shows the
     * STEP bank's page for that step on top of whatever screen was up — the
     * editor, a bank card, the overview — and a turn left (or the release)
     * takes it away. It is an OVERLAY, not a bank change: nothing about the
     * origin is touched, so nothing has to be restored. Two positions, no
     * cycling. */
    stepReveal: false,
    stepRevealJogTick: -1000,
    /* ONE UNDO PER HOLD (spec §2): the first edit of a held step takes the
     * clip's undo checkpoint; every edit until the release rides it. */
    stepHoldCkpt: false,
    /* The deferred-save rule (pollDSP): the tick of the last hardware input,
     * and a one-shot "save at the next poll" raised at the Record-off edge. */
    lastInputTick: 0,
    saveNowOnce: false,
    /* The project is too big to save (the DSP refused it on size): which
     * project, and the input tick at the refusal — no new attempt until there
     * has been input since. saveAwaitVerdict: the uuid of an attempt that came
     * back empty, judged on the next poll. */
    saveRefused: false,
    saveRefusedUuid: '',
    saveRefusedInputTick: 0,
    saveAwaitVerdict: '',
    /* A state write host_write_file refused: {uuid, path, blob, tries, at},
     * retried until it lands or SAVE_RETRY_MAX. */
    pendingStateWrite: null,
    stepEditVel: 100,
    stepEditGate: 12,
    stepEditNudge: 0,
    /* Per-step trig conditions (v=34). All zero = defaults (always play, 100%, no ratchet).
     * stepEditIter:  raw byte 0 or (cycle_len<<4) | cycle_idx
     * stepEditRand:  0 = 100%, 1..100 = probability percent
     * stepEditRatch: 0|1 = no ratchet, 2..4 = sub-hit count */
    stepEditIter: 0,
    stepEditRand: 0,
    stepEditRatch: 0,
    /* a Slicer step's own sound (step_xrev / _xsemi / _xstart / _xlen):
     * reversed 0/1, semitones, Start % and Length % of its chop (100 = all) */
    stepEditXrev: 0, stepEditXsemi: 0, stepEditXstart: 0, stepEditXlen: 100,
    stepBtnPressedTick: new Array(16).fill(-1),
    lastPlayedNote: -1,
    lastPadVelocity: 100,
    liveActiveNotes: new Set(),
    seqActiveNotes: new Set(),
    seqLastStep: -1,
    seqLastClip: -1,
    seqNoteOnClipTick: -1,
    seqNoteGateTicks: 0,
    deleteHeld: false,
    muteHeld: false,
    muteUsedAsModifier: false,
    captureHeld: false,
    captureUsedAsModifier: false,    /* set true when a Capture-held gesture consumes the press (scene capture, drum lane select, etc.) — bare-tap clip/scene bake suppresses on release */
    capturePending: 0,               /* retrospective-capture buffered event count for the active track (DSP capture_pending mirror; gates tap = capture-vs-bake) */
    paCapturePending: 0,             /* captured PARAMETER sweeps awaiting a Capture tap, active track (plan 6e; second token of the DSP's capture_pending) */
    paCaptureJustCommitted: false,   /* the same Capture tap committed knob sweeps — the note toast says so (plan 6e) */
    paCaptureSeq: -1,              /* last pa-capture commit sequence seen, so the toast fires on the edge */
    captureArmed: false,           /* capturePending>0 AND a tap would actually commit (playing, or stopped in an empty session) — drives the Capture LED blink so it never flashes when a stopped commit would be refused */
    captureCommitAwait: 0,           /* >0: polls remaining to watch capture_info for the commit toast (set on tap-commit, counts down in pollDSP) */
    captureInfoSeq: undefined,       /* last seen capture_info commit sequence (toast fires on change) */
    tempoSelectActive: false,        /* Move-style post-capture chooser is open (DSP cap_select_active mirror) */
    tempoSelectWarp: false,          /* 0 = tempo chooser (bpm), 1 = warp chooser (bars) */
    tempoSelectIdx: 0,               /* which candidate is applied */
    tempoSelectBpms: [0, 0, 0],      /* candidate values (BPMs, or bar counts in warp mode) */
    capturePlaceTrack: -1,           /* >=0: stopped capture awaiting a destination-clip pick on this track (Session View, empty clips blink) */
    tempoSelectTrack: 0,             /* track whose take is being tempo-chosen */
    tempoSelectClip: 0,              /* clip the take was committed into */
    undoUnitSeq: 0,                  /* moves with every ENGINE undo unit raised (noteUndoUnit), as the engine's undo_opens does */
    captureUndoSeq: -1,              /* undoUnitSeq when a capture's commit raised its unit: still the engine's newest? */
    captureCancelSeq: -1,            /* capture_info's cancel sequence, as last seen (-1: not read yet) */
    captureCancelWait: null,         /* a chooser cancel sent, its answer awaited: { from, own, ticks } */
    pendingSceneBakePicker: false,   /* Session-View Capture tap → wait for next row/step press to pick scene → opens scene-bake confirm */
    pendingMergePlacement: false,    /* multi-track live merge stopped → wait for row/step press to pick destination scene row */
    mergeSingleTrack: -1,            /* >=0: Track-View single-clip merge armed on this track (DSP merge_solo_track); on CAPTURED → pick-destination mode */
    mergeSoloPlacement: -1,          /* >=0: single-clip merge captured, awaiting a destination-clip pick on this track (Session View, empty clips blink) */
    mergeNoticePending: false,       /* Shift+Rec raised the "Rec to start / Back to cancel" notice; count-in has NOT begun */
    mergeNoticeSingleTrack: -1,      /* view captured at notice time: -1 = scene (all 8), >=0 = solo track for the pending merge */
    mergeIsPrint: false,             /* the merge running is a live print's (ui_print): its end is the print's to report, not a merge's */
    mergePlacing: false,             /* destination picked → DSP committing; shows "Placing…" until CAPTURED→IDLE edge */
    mergePlacingScene: false,        /* true = scene/all-8 placement (CLIPS), false = single clip (CLIP) — text only */
    _modalSwallowCC: -1,             /* button CC whose press was consumed by a modal guard in _onCCMsg; its release is swallowed too */
    metronomeOn: 1,
    metronomeOnLast: 1,
    metronomeVol: 100,
    metroPrevBeat: 0,
    metroNoteOffTick: -1,
    copyHeld: false,
    copySrc: null,
    lastSoloBlink: null,
    undoAvailable: false,
    redoAvailable: false,
    undoSeqArpSnapshot: null,
    redoSeqArpSnapshot: null,
    trackMuted: new Array(8).fill(false),
    trackSoloed: new Array(8).fill(false),
    snapshots: new Array(16).fill(null),
    _origClearScreen: null,
    _wasSuspended: false,
    /* Post-resume self-heal window: ticks left of active_set.txt re-checking
     * after an overtake resume, so a set switch the host detected LATE still
     * triggers the reload (see the resume-edge block in _tickImpl). */
    globalMenuOpen: false,
    globalMenuItems: null,
    globalMenuState: null,
    globalMenuStack: null,
    /* An open enum picker over the global menu: { label, options, sel, commit }.
     * The global menu is FLAT — nothing ever pushes its stack — so this is the
     * only thing that is ever layered over it. */
    globalEnumPick: null,
    globalMenuBuiltForTrack: -1,
    bpmWasEditing: false,
    lastSentMenuEditValue: null,
    confirmClearSession: false,
    confirmPurge: null,        /* Purge unused samples: { files, bytes } awaiting Yes */
    confirmPurgeSel: 1,
    menuAsk: null,             /* a Project Settings Yes/No: { title, lines, yes() }, or buttons of its own: { title, lines, buttons, pick(i) } (ui_menu) */
    menuAskSel: 1,
    pendingTemplateSet: null,      /* a template save { id, name|null }: runs in ui_tick's save chain a tick after the DSP save (ui_template.mjs) */
    templateManager: null,         /* the TEMPLATES screen { list, sel, menu, confirm } (ui_dialogs.mjs) */
    templateNameEntry: null,       /* the keyboard naming a template { mode: 'save'|'rename', id } (ui_dialogs.mjs) */
    confirmSaveState: false,       /* Save state Yes/No confirm dialog open */
    /* State version mismatch confirm dialog — shown when DSP detects an
     * old-format state file. Yes = wipe + clean start; No = exit module. */
    confirmStateWipe: false,
    /* CONFIRM BEFORE EXIT (Josh, 2026-09-05: "add confirmation before davebox
     * exit"). Every way out of the session — hold-Back, the menu's Suspend and
     * Quit, the host's Shift+Back — raises this modal first. `confirmExit` names
     * the exit it guards ('suspend' | 'quit') or is null; the Yes/No row follows
     * the universal convention (0 = Yes, 1 = No) and opens on No. */
    confirmExit: null,           /* … or 'poweroff': the POWER button (requestPowerOff) */
    confirmExitFromMenu: null,
    /* How the session is leaving, once it is: null = Quit (exit-to-stock.sh),
     * 'poweroff' = SAVE & POWER OFF (power-off.sh). Read by the farewell. */
    exitKind: null,   /* the Project menu row that raised the exit confirm: No returns there */
    /* The bank header's [instrument] abbreviation for the ACTIVE track — a cache
     * (ui_render.refreshInstrAbbrev), never a read on the draw path. */
    instrAbbrev: '--',
    instrAbbrevAt: 0,
    confirmExitSel: 1,
    /* Item 16 (Josh, 2026-09-05): changing a track's instrument TYPE (Schwung /
     * Move / MIDI / none) clears the macros and automation the new type cannot
     * play, so it asks first. `{track, v, route, macros, lanes, typeName}` while
     * the modal is up; null otherwise. Raised only when something WOULD be
     * cleared — a change that costs nothing asks nothing. */
    confirmTypeChange: null,
    confirmTypeChangeSel: 1,
    /* A module SWAP or REMOVE that would strand automation/macros -- the same
     * shape as confirmTypeChange, on the other axis. */
    confirmModuleChange: null,
    confirmModuleChangeSel: 1,
    confirmStateWipeSel: 1,   /* 0=Yes, 1=No (default) */
    stateTooNew: false,       /* the wipe dialog as a notice: a newer dAVEBOx saved it */
    /* Keys->Drums track conversion confirm dialog (transient, not persisted). */
    confirmConvertToDrum: false,
    confirmConvertToDrumSel: 1,   /* 0=Yes, 1=No (default) */
    confirmConvertTrack: 0,
    /* Keys->Conductor track conversion confirm dialog (transient, not persisted). */
    confirmConvertToConduct: false,
    confirmConvertToConductSel: 1,   /* 0=Yes, 1=No (default) */
    /* Generic menu INFO dialog: array of text lines (empty = closed). Single OK
     * button; any click/Back dismisses. Set via showMenuInfo(). */
    menuInfoLines: [],
    /* Deferred track-type conversion request: {t, toDrum} or null. Drained in
     * tick() so syncClipsFromDsp's get_param round-trips run in tick context. */
    pendingTrackConvert: null,
    convWait: {},                /* per track: a conversion waiting for the engine (ui_tick convertReady) */
    copyWait: null,              /* a copy / cut / clear waiting for its room (ui_editops copyAskedAhead) */
    bakeWait: null,              /* a bake waiting for the engine's answer (ui_editops bakeSend) */
    flatPending: [],         /* blocks Flatten / its Undo loaded, waiting for their slot to set state + bypass (ui_flatten_undo) */
    /* Deferred Keys/Drums->Conductor convert request: track index or null.
     * Drained in tick() so convertTrackToConduct's get_param runs in context. */
    pendingConductConvert: null,
    /* Post-convert Conductor role readback: {t, prevMode} or null. Drained in
     * tick()/poll (get_param-safe) to detect a one-Conductor refusal. */
    pendingConductReadback: null,
    /* Current Conductor track index mirror (-1 = none). */
    conductorTrack: -1,
    /* Per-Conductor-clip mirrors of the three Conductor banks, indexed
     * [clip][track]. Populated from DSP get_params on sync (Task 2.3); written
     * by the knob handlers (Task 2.4). 16 clips x 8 tracks. */
    condResp: Array.from({length: CLIP_SLOTS}, function() { return new Array(8).fill(1); }),  /* responder on/off, default ON */
    condOct:  Array.from({length: CLIP_SLOTS}, function() { return new Array(8).fill(0); }),  /* octave offset -4..+4 */
    condWhen: Array.from({length: CLIP_SLOTS}, function() { return new Array(8).fill(0); }),  /* 0=Next, 1=Now */
    /* CdLk (Conductor Lock) per-clip, indexed [clip]. 0=Off (gate-hold,
     * transposition snaps to zero in note gaps), 1=Lock (sample-and-hold,
     * transposition persists through gaps; only changes on next conductor
     * note). Lives on the Conduct bank (CLIP bank 0) at K6. */
    condLock: new Array(CLIP_SLOTS).fill(0),
    /* Mirror of the Conductor track's active clip index (which clip's bank
     * values the OLED grid renders). */
    condActiveClip: 0,
    confirmBake: false,
    confirmBakeSel: 1,
    confirmBakeIsDrum: false,
    confirmBakeTrack: 0,
    confirmBakeClip: 0,
    confirmBakeDrumLoopOpen: false,
    confirmBakeDrumLoopSel: 0,
    confirmBakeDrumMode: 0,
    confirmBakeScene: false,
    confirmBakeSceneSel: 0,
    confirmBakeSceneClip: 0,
    confirmBakeSceneWrapPhase: false,   /* mirrors clip-bake wrap phase: after loop count selected, ask wrap yes/no */
    confirmBakeSceneWrapSel: 1,         /* 0=YES, 1=NO (default), 2=CANCEL */
    confirmBakeSceneLoops: 1,           /* held loop count while in wrap phase */
    confirmBakeSceneWrap: 0,            /* held wrap flag while in conductor phase */
    confirmBakeSceneCondPhase: false,   /* after wrap: ask "Apply Conductor?" when a conductor + responders exist */
    confirmBakeSceneCondSel: 0,         /* 0=YES, 1=NO (default highlighted via index), 2=CANCEL */
    /* Transpose-on-key/scale-change: live preview override + commit confirm.
     * xposePrevKey/Scale are null unless a preview is armed (browsing Key/Scale
     * with a candidate ≠ committed); committed key/scale stay in padKey/padScale. */
    xposePrevKey: null,
    xposePrevScale: null,
    confirmXpose: false,
    confirmXposeSel: 0,                 /* 0=YES, 1=NO */
    confirmXposeKey: 0,                 /* candidate key/scale captured at the commit click */
    confirmXposeScale: 0,
    sampleHeld: false,
    sampleUsedAsModifier: false,
    /* The Sample menu and scene resample (ui_resample.mjs). */
    sampleMenu: null,              /* { items, sel } while the menu is up */
    sampleFlow: false,             /* the picker / bake dialog up came from the menu: Back steps back to it */
    scenePickFor: 'bake',          /* what the scene picker (pendingSceneBakePicker) picks for */
    auPicks: [],                   /* [{ t, c, path }]: takes for clips (In place, a Live merge's Audio tracks), each picked once its clip's reset has gone */
    auRec: null,
    auIn: null,                    /* per track, the INPUT bank's Length / Overdub as the engine has them (ui_audio_input auIn) */
    inputPrefs: null,              /* the device's input: Monitor / Input / Gain (ui_prefs inputPrefs) */
    inputPushed: false,            /* sent to the engine this session */
    auInMeter: null,               /* the INPUT bank's meter: { l, r, clipUntil, at } */                   /* an Audio track's input take (ui_audio_rec): { t, c, path, phase, ... } */
    mergeStems: [],                /* [{ t, path }]: the Audio tracks the running Live merge records, and their files */
    mergeStemsSettle: null,        /* { stems, at }: a merge's files to load or remove once the take is written */
    confirmResample: null,         /* { clip, bars, warm, tail, sel, editing } — the options */
    resampleTake: null,            /* { path, file, scene, bars, ... } while a take is up */
    resampleState: 0,              /* state_snapshot [65..67]: the engine's RS_*, frames done, take frames */
    resampleDone: 0,
    resampleFrames: 0,
    resampleRtWhy: 0,      /* RS_RT_*: why the take records in real time (0: offline, or none) */
    remoteAsks: -1,        /* requests from the browser the engine has counted (ui_remote_ask) */
    pendingSceneBakeResync: 0,
    pendingSceneBakeClip: 0,
    pendingSceneBakeApply: false,
    pendingSceneBakeSeq: 0,
    pendingSceneBakeWait: 0,
    tapTempoOpen: false,
    tapTempoTapTimes: [],
    tapTempoBpm: 120,
    tapTempoFlashTick: -1,
    tapTempoFlashPad: -1,
    confirmClearSel: 1,
    confirmSaveSel: 1,             /* Save state confirm: 0 = Yes, 1 = No (default) */
    confirmSaveCount: 0,           /* snapshot count captured when Save confirm opens */
    confirmExport: false,          /* Ableton export Yes/No dialog open */
    confirmExportSel: 1,           /* 0 = Yes, 1 = No (default) */
    confirmExportCondPhase: false, /* export "Apply Conductor?" stage (after the export Yes) */
    confirmExportCondSel: 1,       /* 0 = YES, 1 = NO (default), 2 = CANCEL */
    exportApplyConductor: false,   /* fold the Conductor into responder clips at export time (non-destructive) */
    exportDoneDialog: false,       /* persistent "Exported to <path>" dialog (OK to dismiss) */
    exportDonePath: '',            /* full device path shown in the export-done dialog */
    exportDoneMissing: 0,          /* count of samples that couldn't be bundled */
    exportMidiFxLeftOut: [],       /* tracks (1-based) whose MIDI FX module the export left out */
    exportStripApprox: [],         /* tracks (1-based) whose channel strip went as Live's Compressor / Channel EQ (approximate) */
    noteSessionPressedTick: -1,
    sessionOverlayHeld: false,
    overviewCache: null,
    recordArmed: false,
    /* True between Record-press during playback and the next page boundary
     * where DSP actually flips tr->recording=1. Drives the record-button blink
     * so the user sees the deferred start. */
    recordPendingPage: false,
    recordCountingIn: false,
    mergeCountingIn: false,   /* Live Merge count-in in progress — drives the same count-in LED flash as recordCountingIn; cleared in pollDSP when the DSP count_in flips 0 */
    recordArmedTrack: -1,
    countInStartMs: -1,
    countInBeatStartMs: -1,
    countInQuarterMs: 0,
    countInDspPrev: false,
    playingPrev: false,
    /* A brand-new project's random key/scale, read from its one-shot note and
     * held until AFTER the state load — the load writes the DSP's defaults
     * (A minor) over anything applied before it. Cleared as it is applied. */
    newProjectSeed: null,
    transportStartMs: 0,
    _recNoteOns: [],
    _recNoteOffs: [],
    currentSetUuid: '',
    loadDave: null,         /* frame index of the Dave this project load dealt, or null */
    /* A load the song's memory cut short (saving is then off until the next
     * load): the first track it cut, waiting for the loading screen to end
     * before its notice shows; null: none. */
    loadShortNotice: null,
    loadDaveAt: 0,          /* S.clockMs when it was dealt — the minimum hold counts from here */
    switchLoading: null,    /* { name, stage, at } from the pick until we hand over */
    currentSetName: '',     /* the project's NAME tag — what the user sees */
    currentSetFolder: '',   /* Move's song folder (Move-Set-<id>) — paths only */
    /* Which USER PRESET each sound-mode component is on — {name, path, hash,
     * mod} keyed 'slot:comp' (ui_sound's presetRecKey). Persisted in the UI
     * sidecar (`upr`) and REPLACED WHOLESALE by restoreUiSidecar, so a project
     * switch cannot leak one project's records onto another's slots — the map
     * is keyed by position, not by set, which is exactly the leak upstream
     * documents on its own copy. Written through ui_sound's setPresetRecord,
     * never directly. */
    presetRec: Object.create(null),
    lastDspInstanceId: '',
    pendingSetLoad: false,
    pendingDspSync: 0,
    stateLoading: false,
    /* Boot splash: shown for ~2s on every fresh JS load (Move reboot or
     * full module re-launch via Shift+Back). Back-suspend → resume keeps the
     * existing module process and JS state, so the counter stays at 0 and
     * the splash does NOT re-show on resume. Decremented in tick(). */
    bootSplashMs: 2000,        /* ms of splash left; counted down by the tick's clock */
    pendingSuspendSave: false,
    pendingStopBeforeSave: false,  /* project switch while PLAYING: a transport stop on its OWN tick ahead of the save (Josh 2026-09-02: "loading a new project should immediately stop transport on current project") */
    pendingExitAfterSave: false,   /* drained one tick after pendingSuspendSave fires; calls host_exit_module */
    exitFarewell: 0,               /* >0: EXITING screen up, counting down to the teardown cmd; -1: cmd fired, tick frozen */
    pendingHideAfterSave: false,   /* drained one tick after pendingSuspendSave fires; calls host_hide_module */
    pendingSuspendManaged: false,  /* self-managed Back suspend: drained one tick after pendingSuspendSave fires; calls host_suspend_overtake (needs capabilities.suspend_self_managed + a host ≥ PR #165) */
    /* Self-managed Back button (module.json capabilities.suspend_self_managed). Plain Back now
     * reaches us as CC 51; we distinguish TAP (back out one UI level, resolved on release) from
     * HOLD (~BACK_HOLD_TICKS → suspend from anywhere, fired by checkBackHold() in tick). Shift+Back
     * stays a host-owned full-exit. backPressTick = tick of the current unresolved Back press
     * (-1 = none); backHoldFired = the hold already suspended, so the release must not also tap. */
    backPressTick: -1,
    /* Shift+Note/Session: the tick of an unresolved press. The gesture resolves
     * on RELEASE — tap opens the SOUND + CONFIG menu, hold goes to instrument
     * edit — so the press only records when it happened. -1 = none pending. */
    /* Shift + Step 11 (Josh, 2026-10-03): a TAP toggles LIVE ARP, a HOLD opens
     * its settings. nowMs() of the press while it is undecided, -1 otherwise. */
    shiftStep11Tick: -1,
    /* A DOOR SCREEN's way home (AUTOMATION — a screen that borrows
     * its bank while up): { track, door, bank, latched }. Back restores it;
     * a track or view switch restores it first; any other bank commit drops it. */
    doorReturn: null,
    /* Set with pendingSoundEnterTrack when the ASK was for the menu rather than
     * the bank: tick opens sound mode route-aware, then lands on the menu
     * instead of the bank's prompt. */
    pendingSoundEnterMenu: false,
    backHoldFired: false,
    pendingMidiExport: null,       /* Export to MIDI (TRACK CONFIG row): { t, c, run } — armed by the click, run by the tick (ui_midi_export.mjs) */
    exportFlatten: null,           /* Export to Ableton recording its Audio clips first (ui_export pollExportFlatten) */
    exportRenderWait: null,        /* the clips' render the export waits for (askRender / renderState, ui_export) */
    exportTakes: null,             /* those takes, "t_c" -> { path, ticks, nframes }, for the write */
    pendingExport: false,          /* Ableton .ablbundle export — set by menu action, drained in tick() (get_param-safe) */
    pendingExportRun: false,       /* phase 2 of export: armed after EXPORTING popup renders, does the blocking work */
    /* Snapshot picker (Save state / Load state). Self-contained modal like the
     * inherit picker. { mode:'load'|'overwrite', snaps:[{id,ts,label,sv}], sel,
     * confirm } where confirm is null or { kind:'load'|'overwrite'|'wipe',
     * sel:1(=No default), targetId, wipeIds }. */
    snapshotPicker: null,
    devSnap: null,           /* device-wide snapshots layer (ui_devsnap.mjs); lazily built */
    captureHeldAt: -1,       /* ms the Capture press landed; the hold opens the snapshot layer */
    /* PROJECTS pad picker (v3): dAVEBOx draws the picker itself — 32 pads =
     * 32 project slots (pad k = the project's PICKER PAD, which is ours and
     * no longer Move's ordering index — see standalone/scripts/project_pad.py;
     * the host actuator replays the pad note for the SLOT it presses
     * actuator replays). null = closed; else { projects, byIndex, current,
     * touchedIdx, copySrcIdx, deleteIdx }. Copy/Delete are hold-modifier
     * two-step flows under OUR semantics (release cancels). */
    projectPadPicker: null,
    /* Fresh-session boot: open the picker once LED init settles (armed in
     * init() from the DSP's awaiting_select readback). */
    pendingOpenProjectPicker: false,
    /* Ticks remaining in a select HANDOFF — the window between arming the host
     * set-select actuator and the resume that lands the new project. Nonzero
     * means "a selection is in flight", which is the one situation where
     * `awaitingProjectSelect && !projectPadPicker` is NORMAL rather than the
     * dead end the SELECT-BEFORE-LOAD watchdog exists to repair.
     *
     * A COUNTDOWN, not a boolean, because it suppresses that watchdog: if the
     * handoff never lands there would otherwise be nothing left to recover the
     * session. It expires on its own and the watchdog takes over again. */
    selectHandoffUntil: 0,      /* ms deadline of the select handoff window; 0 = none */
    /* SELECT-BEFORE-LOAD: true = NO project is loaded and the user has yet to
     * choose one. Mirrors the DSP's awaiting_select, which is the authority
     * (it decided at create_instance); init() reads it back rather than
     * re-deriving from the marker file, so the two can never disagree.
     * While true: no sidecar restore, no state_load, no saving of ANY kind
     * (the instance holds defaults and would overwrite a real project), and
     * the transport is locked. Cleared the moment a selection triggers a
     * genuine load. */
    awaitingProjectSelect: false,
    /* Consecutive _pppGuard faults while awaiting a selection. Three and the
     * picker is presumed unopenable, so we fail open to the boot project rather
     * than let the tick watchdog re-arm a throwing open forever. */
    _pppFaultCount: 0,
    /* Armed by the pad picker; drained in tick() one tick AFTER the deferred
     * save fires: shadow_select_arm(k) + suspend (the host gate as a headless
     * actuator, ~2 s, resume + set reload). */
    pendingProjectSwitch: null,
    pendingProjectRelaunch: null,
    /* One-shot: the next project Load goes through a RELAUNCH even for a
     * pre-existing pad. Set by Back on PROJECT DID NOT OPEN — Move is then
     * sitting on a default set it minted, so the select actuator (and loading
     * the "current" project in place) opens nothing and the verdict fires
     * again. Consumed by the Load; cleared by a late real answer. */
    forceRelaunchNextLoad: false,
    /* PROJECT DID NOT OPEN (ui_dialogs.checkProjectOpened): {pad, name, sel,
     * retrying} while the blocking screen is up, else null. */
    projectOpenFailed: null,
    /* ⭐ NO PROJECT LIST (ui_dialogs._pppFailClosed, ruling ③, 2026-09-20):
     * {sel, why, retrying} while the card is up, else null. The list could not
     * be read at session start, so there is no picker and — unlike the fail-OPEN
     * this replaced — nothing has been loaded in its place. Modal: it owns the
     * screen and every internal MIDI message until Retry or Quit. */
    projectListFailed: null,
    /* ⭐ THE ONE TICK BETWEEN THE LAST SAVE AND THE LOCK (ruling ②, 2026-09-20).
     * {pad, name, reason} while a project that was LOADED has been lost
     * underneath the session: the verdict has arrived, saveState() has written
     * the sidecar and armed the DSP save, and the lock waits for that `save=1`
     * to reach the DSP before setting awaiting_select — which is what refuses
     * saves on both sides. Drained by ui_tick as a sibling of the suspend-save,
     * cleared by ui_dialogs.lockAfterProjectLost. Non-null means "still
     * writing"; checkProjectOpened stands down while it is set. */
    pendingProjectLostLock: null,
    /* ⭑ THE REQUEST WE MADE: {uuid, index, name} from the moment of the pick,
     * else null. This is the ONLY moment the answer is known rather than
     * inferred — the picker is holding that project's record when the pad is
     * pressed, and both actuators carry only a pad INDEX onward.
     *
     * It is written to intended_set.txt for the host (which consumes and
     * unlinks it), and kept here so a RETRY can re-issue the same request
     * rather than re-deriving it from a screen that no longer has the uuid.
     * null means "we asked for nothing" — which is a real state, not a gap:
     * at boot Move opens a set of its own accord and nobody requested it. */
    requestedSet: null,
    /* The request above was made by the session BEFORE this one, and the
     * restart was how it was carried out: load it as soon as the host confirms
     * it, instead of asking again. Spent by the answer, or by running out. */
    relaunchPick: false,
    /* Ticks left of polling active_set.txt for that verdict after init/resume. */
    /* Set one tick after a snapshot Save fires the DSP 'save'; the live state
     * file is on disk by then, so the copy-into-snapshot runs in tick().
     * { id, label } (id reused = overwrite). */
    pendingSnapshotCopy: null,
    /* Session View: the 8 param knobs drive the LEVEL of the Schwung slot(s)
     * each track plays through (knob N -> track N). Per-track because a track's
     * channel can be received by SEVERAL slots (layering, or a slot set to
     * "All"), and all of them move together. -1 = not yet resolved/read. */
    sessKnobMode: 0,
    /* Session's MACROS bank is the one picked on the map (2026-11-22) — the
     * CTRL column's pad. It is a bank pad, not a mixer mode: sessKnobMode keeps
     * the mixer mode underneath, and a mixer pick clears this. Not persisted,
     * like sessKnobMode. */
    sessMacros: false,
    /* the Session mixer's EQ: the band last turned to (0 Low .. 3 High), the
     * track whose EQ knob last moved and when (the curve card), its strip
     * values (one `strip` read on touch), and COMPRESS's gain reductions */
    sessEqPage: 0,
    sessStripTrack: -1,
    sessStripTurnAt: 0,
    sessStripVals: null,
    sessStripValsFor: -1,
    sessCompGr: [0, 0, 0, 0, 0, 0, 0, 0],
    sessCompGrTick: 0,
    sessVolSlots: new Array(8).fill(-1),   /* bitmask of matching slots */
    /* A MOVE-routed track's level is not a slot's at all: it is the fader of the
     * Move FX bus its instrument returns on, the same value sound mode's VOLUME
     * row shows. 0 = this track has no bus (it is a chain, or unrouted); 1-4 =
     * the bus. A track has one or the other, never both — the two families are
     * alternative occupants of one mixer position. Also the RE-SEED trigger: the
     * cached level below belongs to whatever source this held last, so a change
     * here (re-routing, or picking another Move instrument) invalidates it. */
    sessVolBus: new Array(8).fill(-1),     /* -1 = unresolved, 0 = none, 1-4 = bus */
    sessVolLevel: new Array(8).fill(-1),   /* 0..4 gain, 1 = unity */
    sessVolPending: new Array(8).fill(false),
    sessVolSaveOwed: false,
    sessVolLastTurn: -1,                   /* tick of the last level change */
    sessVolLastKnob: -1,                   /* which knob turned last — the strip
                                            * whose NUMBER swaps to its VALUE */
    moveCoRunOrigin: null,      /* P8a 1d: where Move co-run was entered FROM ('sound' = the SYNTH row of that track's Move sound mode, so Menu returns there; 'track' = the track menu's Edit Synth..., where a plain close already lands). Recorded at ENTRY — sound mode is exited on the way in, so nothing is left to infer it from on return. */
    /* Shift+volume = ACTIVE TRACK volume (2026-08-24). Deltas accumulate in
     * the CC handler and land in ONE read-modify-write per tick; the level
     * cache is per-gesture (Shift release clears tvSeeded), so an edit made
     * elsewhere between gestures is re-read, never assumed. */
    tvDeltaAcc: 0, tvSeeded: false, tvTrack: -1, tvLevel: 1,
    tvDirty: false, tvSavePending: false, tvExtWarned: false,
    /* Shift+Volume's level card, shown as an OVERLAY over whatever screen is up
     * (Josh, 2026-08-24). Not an actionPopup: popups are two lines of text and
     * defer to held gestures, and this has to read as the same control sound
     * mode shows — a boxed level with a bar — from anywhere. */
    tvCardUntil: -1,
    tvCardText: '',
    tvCardFrac: 0,
    /* Where a GESTURE-entered generator editor returns to (Josh, 2026-08-26:
     * "it should exit back to the place the user was when they did the gesture
     * to enter it"). Stamped at the press, consumed by the exit, cleared by any
     * other way out so it can never go stale.
     * ⚠⚠ Lives on davebox's GLOBAL state, NOT sound mode's own `S` — setting it
     * there is silently inert. [[schwung-davebox-two-state-objects]]
     * The BANK is not in it: no gesture changes the bank (2026-09-24). */
    genReturn: null,            /* {track, wasActive, view, latched, autoSel?} | null — autoSel: a LANE JUMP's row (plan 6c2) */
    autoReturn: null,           /* {track, bank, sel} | null — a lane jump onto a davebox bank; spent by the next track-view Back */
    /* THE MACRO STORE (spec §2, 2026-09-02): per track, eight targets or null.
     * A target is a typed record — { kind: 'chain', comp, key } for a parameter
     * of a chain component (a Move bus's insert FX included: comp is the full
     * `move_fx:N:fxK`), { kind: 'level', key } for a mixer level. davebox owns
     * it (project state, sidecar `mac`) rather than the chain DSP's own
     * knob_N store, because a target need not live in a chain at all — a
     * Move track's levels have no chain, and a davebox bank knob (a kind
     * Josh floated 2026-09-02) never will. `null` per track = never seeded:
     * ui_sound migrates the chain's knob_N assignments on first use. */
    trackMacros: new Array(8).fill(null),
    /* THE GLOBAL MACRO STORE (2026-11-22): eight mappings or null, the Session
     * map's MACROS bank. The track store's shape, with one field more on each
     * leg: `track` — the track whose sound it drives (0..7), or -1 for a
     * session bus (Master / Send FX). Live only: no leg records automation.
     * Sidecar `gmac`; absent reads as eight nulls (no unseeded state — there
     * is no chain store to migrate from). */
    globalMacros: new Array(8).fill(null),
    macrosRev: 0,               /* bumped when a project load (or a recall) replaces what the macros drive */
    /* The AUTOMATION bank's menu state (ui_automation_bank owns it; null = the plain card). */
    autoBank: null,
    /* The steps the AUTOMATION menu's selected lane holds points on, as a
     * '0'/'1' string indexed by absolute step — blinked white on the step row
     * (ui_leds). Set each tick by autoBankTick; null = nothing to show. */
    autoBankLit: null,
    /* ⭐ THE SELECTED ROW'S CYCLE (Josh, 2026-09-24): while a lane is selected
     * on the AUTOMATION bank, the step buttons, Left/Right, the page bar and
     * the playhead are THAT lane's — { t, c, target, off, len, tps, pages,
     * page } from rowCycle, with the page being viewed. Set each tick by
     * autoBankTick; null = no row selected, the pad's/clip's grid as ever. */
    autoCycle: null,
    /* The selected lane's values on the viewed page of its cycle, 0..127 per
     * step (-1 = none) — the step row's intensity gradient. Set by
     * autoBankTick; null = not read yet (or no row). */
    autoLaneVals: null,
    /* True while the held step is an AUTOMATION hold (a step of the selected
     * lane's cycle on the AUTOMATION bank) — its release commits no note edit. */
    heldStepAuto: false,
    /* The lock the held step's LAST gesture wrote ({ track, clip, target,
     * step, tps }), or null: a later step pressed then extends it rather than
     * the note (Josh, 2026-10-20). Any note edit in the hold clears it. */
    heldLockLast: null,
    /* The span the CURRENT hold extended ({ step, to }, steps of the lane's
     * grid), or null: drawn on the step row while the step stays down, so a
     * stretch — whose ends are its only points — shows the range it covers
     * (Josh, 2026-10-20: "i want it to look the same just while setting the
     * length, so that there's a visual reference"). */
    heldExtend: null,
    /* What the CURRENT hold writes: { type } — 1 PUNCH (a flat run with hard
     * edges) or 0 POINT (one point the envelope glides through). Every hold
     * starts as a PUNCH (Josh, 2026-10-21). */
    heldWrite: { type: 1 },
    /* A Shift press made while a step was held, until its release: { turned }
     * — set when anything else was done meanwhile (then it is not a tap). */
    autoShiftTap: null,
    /* Per track: the AUTOMATION bank's selected lane's current tick in its own
     * lane ticks (state_snapshot 57..64, tN_pa_view), -1 = none / not playing. */
    autoLanePos: new Array(8).fill(-1),
    /* THE MIDI KNOB VALUES (spec §2b): per track, target -> last value sent
     * (7-bit for cc:<n> / at, 14-bit for pb). CCs have no readback, so this
     * is the knob's truth across relaunches (sidecar `mcv`). */
    trackMidiVals: Array.from({ length: 8 }, () => ({})),
    /* Per-clip Program / Bank MSB / Bank LSB (-1 = unset), the JS mirror of the
     * DSP's fields (sidecar `cpg`); the DSP sends them on launch. */
    clipProgram: Array.from({ length: 8 }, () => Array.from({ length: CLIP_SLOTS }, () => [-1, -1, -1])),
    /* Pitch bend: latched (Shift + turn) per track — no spring on release; and
     * the spring in flight { track, from, t0 } or null. */
    pbLatched: new Array(8).fill(false),
    pbSpring: new Array(8).fill(null),   /* per track: { from, t0 } while its bend returns */
    /* Bank picker (Shift+jog in track view, 2026-08-25). Shift+jog used to step
     * the active TRACK; that meaning moved to Shift + the bottom pad row, and
     * the jog now browses the current track's banks in the kit's list overlay.
     * `bankPickerSel` indexes the track's own bank CYCLE — the same list the
     * unshifted jog walks — not a bank number, because the cycles are per
     * pad-mode and neither contiguous nor ordered by index. -1 = closed.
     * Transient: the gesture ends with the Shift release that commits it. */
    bankPickerSel: -1,
    /* THE BANK PAD MAP (Josh, 2026-10-02: hold the jog, the left 4x4 pads pick
     * the bank; hold only since 2026-10-13 — no click leaves it up).
     * `jogPressMs` = nowMs() of a jog press while the map is up from it, -1
     * otherwise; set only where the map can arm, so -1 means every click went
     * straight to its owner. `bankMapUp` = the map is painted (OLED + pads),
     * which is exactly while the jog is held. `bankMapKind` 'track' |
     * 'session', taken at the press. */
    jogPressMs: -1,
    bankMapUp: false,
    bankMapKind: null,
    /* Pads physically down (notes 68-99), recorded above every modal gate,
     * so the map can let go of each one when it paints. */
    padPhysDown: new Set(),
    /* Pads whose release (and pressure) the map has already accounted for —
     * a tapped map pad, or one the map let go of. Swallowed even if the jog
     * comes up first, so no note-off lands for a note that never sounded. */
    bankMapSwallow: new Set(),
    bankMapDeferred: null,   /* a MENU pad tapped on a held map, opened on the release */
    /* THE MAP OVER A SCREEN (Josh, 2026-10-07: "have jog click hold show the
     * pad map everywhere, even in menus, module editors, and immediately jump
     * out to whatever is selected"). `jogDeferred` = a jog press was taken
     * over a screen that owns the click and is still undecided: nothing is
     * drawn, the owner has not seen it. Let go early and the click is
     * delivered then; held past JOG_HOLD_MAP_MS the map paints and
     * `bankMapFromScreen` says a pick must first leave the screen under it. */
    jogDeferred: false,
    bankMapFromScreen: false,
    /* Tick of the last picker turn, for the SETTLE fallback. The gesture
     * normally ends with the jog-touch release, but a turn can arrive with no
     * touch at all (the capacitive read can miss a quick flick, and the remote
     * UI has no wheel), and a picker with no way to close would sit over the
     * screen forever. Committing on settle is the floor, not the design. */
    /* Bank card LATCH (Shift + jog click, 2026-08-25). Latched, the bank's page
     * holds the screen instead of standing down to the track overview after its
     * window expires. Unlatched is exactly today's behaviour.
     * ⚠ It does NOT change which bank is active — it is a display mode, and
     * Back clears it rather than stepping the bank. */
    bankCardLatched: false,
    /* Tick of the last armBankDisplay(), so a teardown later in the SAME input
     * pass can tell it is stale. See armBankDisplay/standDownBankDisplay. */
    bankDisplayArmedTick: -1,


    pendingSoundEnterSilent: false, /* the queued entry is a RETURN, not a gesture — do not open the bank display window */
    pendingSoundEnterTrack: -1, /* Sound mode entry queued from the Shift-release dispatch or the track menu. Entry's shadow_get/set_param traffic must run on the tick budget — hence the deferral. */
    pendingUndoSync: 0,
    pendingDefaultSetParams: [],
    clearDrainHold: 0,       /* clearClip sets this so the next pendingDefaultSetParams drain skips one tick — keeps the queued _clear out of the same buffer as the sync set_param fan-out from clearClip's call site */
    /* Local-edit self-resync suppression. Device-originated clip edits (copy/cut/
     * clear/row ops) bump the DSP's rui_rev — which is the browser-facing REMOTE-edit
     * signal — so pollDSP would otherwise resync the device from the DSP for an edit
     * it JUST applied to its own mirrors. For row-scope ops rui_touch marks the digest
     * FULL → syncClipsFromDsp() = ~1,540 get_params ≈ 4.3s frozen tick. When a flagged
     * (_local) editop command drains to DSP we arm localRevSuppressUntil; a rui_rev bump
     * observed within that tick window is treated as ours (adopt the rev, do only the
     * cheap automation-only re-read below), never the FULL sync. See ui_editops.mjs /
     * pollDSP. */
    localRevSuppressUntil: -1,   /* tickCount through which a rui_rev bump is OUR own edit */
    localEditTouched: [],        /* [{t,c}] melodic clips whose automation mirror the editop couldn't fill locally; drained by pollDSP's local-rev path (at_has only — steps/len/tps are already correct from the editop) */
    pendingStepsReread: 0,
    pendingStepsRereadTrack: 0,
    pendingStepsRereadClip: 0,
    pendingChordToStep: null,   /* pitches[] captured at step-press when pads already held */
    pendingChordPhase2: null,   /* {t,ac,step,pitches} — set_notes after _toggle activates step */
    pendingAllLanesStretchCheck: -1,   /* track index, -1 = none pending */
    pendingDrumResync: 0,
    pendingDrumResyncTrack: 0,
    pendingDrumLaneResync: 0,
    pendingDrumLaneResyncTrack: 0,
    pendingDrumLaneResyncLane: 0,
    extMidiRemapActive: false,
    /* Cable-2 remap change-detect edge (was module-scope `var _lastRemap*` in
     * ui.js; hoisted onto S in phase 6b so both init() and the tick-moved
     * applyExtMidiRemap edge-check can reach it). NOT serialized — absent
     * from writeSidecar's whitelist by design, recomputed fresh every init. */
    lastRemapTrack: -1,
    lastRemapRoute: -1,
    lastRemapChannel: -1,
    lastRemapMidiIn: -2,
    lastRemapFxSlot: -1,
    lastTarpStyle: new Array(8).fill(1),
    padLayoutChromatic: new Array(8).fill(false),
    /* The Piano layout (per track; Josh, 2026-09-26): two piano octaves, the
     * higher on the top two rows. Wins over padLayoutChromatic; the Chord
     * layout wins over it. */
    padLayoutPiano: new Array(8).fill(false),
    /* The Chord layout (per track). Wins over padLayoutChromatic while set;
     * turning it off lands back on whichever of Scale/Chrom was chosen. */
    padLayoutChord: new Array(8).fill(false),
    /* The Custom layout (per track): the bottom row is eight chords the user
     * builds by holding a chord pad and tapping notes; the other three rows
     * are the Scale layout (ui_custom_chords.mjs). The setters keep the four
     * layout flags exclusive. */
    padLayoutCustom: new Array(8).fill(false),
    /* Per track: null, or the PADMODE bank's per-mode settings (ui_pad_mode
     * padModeCfg) — each mode keeps its own while another is chosen. Saved
     * (sidecar `pmd`). */
    padModeCfg: new Array(8).fill(null),
    /* Per track: null, or eight note lists (sorted, at most six notes each) —
     * actual pitches, as heard with the chord row's octave at 0. */
    customChords: new Array(8).fill(null),
    /* Per track: the chord row's own octave (-4..4); the scale rows keep
     * trackOctave. Saved. */
    customChordOctave: new Array(8).fill(0),
    /* Per track: which region the octave buttons move — the one a pad was
     * last pressed in (0 = scale rows, 1 = chord row). Not saved. */
    customOctRegion: new Array(8).fill(0),
    /* Per track: eight chord slots ({deg, stack, inv, spread, bass, oct} —
     * scale positions, never notes) and the PADMODE bank's settings. Filled by
     * ui_chord_pads.mjs at load; saved in the UI sidecar. */
    chordPalette: [],
    chordSettings: [],
    /* Per track: the last chord played (or selected) — row 3 strums it.
     * { slot, mods, inv } — rebuilt from the palette whenever the key changes. */
    chordLast: new Array(8).fill(null),
    /* Transient, the active track only: held row-2 modifier pads (0-7), the
     * held slot pads in order of press, and Inv-/+ taps on the held chord. */
    chordMods: [],
    chordHeldSlots: [],
    chordRevoice: 0,
    /* The per-pad chords the pad map was built with (null = one note). */
    padChordMap: new Array(32).fill(null),
    /* Push the pad map now (a modifier changed what the slots play), and
     * save the sidecar (a slot or PADMODE bank edit). */
    chordPadmapNow: false,
    chordDirty: false,
    /* The slot whose card is up (a knob turned while it was held); -1 = none. */
    chordCardSlot: -1,
    /* A re-voice a slot-card knob made, for the input handler to book. */
    chordPendingRevoice: null,
    /* ui_trigger: redraw until a trigger's press flash has run. */
    triggerFlashUntil: 0,
    /* padmapSig() of the last padmap pushed — the Chord layout's self-heal. */
    lastPadmapSig: -1,
    drumInpQuant: new Array(8).fill(0),   /* per-track drum input quantize index 0-8 */
    delayClockFb: new Array(8).fill(0),   /* per-track delay clock feedback -100..100, accessed via the flipped K1 on DELAY (touch + click) (K7 now hosts delay_retrig) */
    delayRetrig:  new Array(8).fill(0),   /* per-track delay retrig 0/1; K7 on DELAY bank */
    clipAdaptiveMode: Array.from({length: 8}, () => new Array(CLIP_SLOTS).fill(false)),
    clipLengthManuallySet: Array.from({length: 8}, () => new Array(CLIP_SLOTS).fill(false)),
    drumLaneLengthManuallySet: new Array(8).fill(false),
    /* DAVE BOX album (ui_daves.mjs): null closed, else { list, idx } —
     * list = frame indices of collected Daves, album order. */
    daveBox: null,
    recordScheduledStop: false,
    /* one-shot: the pending scheduled stop fires on the next tick (punch-out)
     * instead of waiting for the page boundary */
    recordStopNow: false,
    /* true only when recording was armed WHILE the transport was already
     * running -- the punch-in case. Decides the disarm flavour: a punch-in
     * disarms instantly; a count-in take keeps the page-end stop (Josh,
     * 2026-08-31 device pass: instant in/out is only for when recording is
     * pressed after transport is already running). */
    recordArmedLive: false,
    /* ---- STEP RECORD (SH-101 style; Shift+Record, transport stopped) ----
     * ui_record.mjs owns every transition (stepRecEnter/Exit/PadPress/
     * PadRelease/Left/Right) — nothing else writes these.
     * Cursor is an ABSOLUTE step. While pads are held the chord accumulates at
     * stepRecWroteStep; '>' held = tie (gate grows a step), all-released
     * advances. stepRecJournal maps wroteStep → what THIS session added there,
     * so '<' can erase session data only, never pre-existing notes. */
    stepRecActive: false,
    stepRecCursor: 0,
    stepRecWroteStep: -1,
    stepRecChordLen: 1,
    stepRecHeld: new Set(),          /* pitches currently held (this entry) */
    stepRecJournal: new Map(),       /* wroteStep → {added:[pitch], hadBefore, chordLen} */
    stepRecDidWrite: false,          /* first write flips undoAvailable once */
    recordScheduledStopTarget: -1,
    pendingScheduledDisarm: false,
    pendingPrerollNote: null,       /* drum only: { track, lane, laneNote, vel, pressedAtMs, countInStart } */
    pendingPrerollGate: null,       /* { isDrum, track, lane/clip, gate } — sent the tick after last _step_0_toggle */
    pendingClearLengthTrack: -1, /* deferred length-reset after clip clear (avoids coalescing with clear cmd) */
    pendingClearLengthClip: -1,
    sessionViewMomentary: false, /* true while NoteSession is held and switched view temporarily */
    /* sessionStepHeld / sessionStepHeldCtx are GONE (Josh, 2026-09-06): the
     * tap/hold deferral they existed for is retired — every step-slot surface
     * commits on the PRESS now. Removed rather than left at -1 forever, so the
     * next reader does not go looking for the decision they used to carry. */
    stepSaveFlashStartTick: -1, /* tick when hold-save flash began */
    stepSaveFlashEndTick: -1,  /* step button LEDs double-blink through this tick after save */
    drumHeldReadPending: false, /* occupied drum step held: real vel/gate/etc. read deferred to tick (get_param null in MIDI context) */
    bpmMirror: 120,            /* tempo mirror refreshed in pollDSP (tick context) — MIDI handlers read this, not get_param */

};
