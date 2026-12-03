import { miPadColors, miActive, miRingCells } from './ui_midi_import.mjs';
import { auRecClip, auRecLedState, auRecBarPad } from './ui_audio_rec.mjs';
import { padInZoneB } from './ui_pad_mode.mjs';
import { S, loopViewActive, knobAltOn } from './ui_state.mjs';
import {
    NUM_STEPS, NUM_TRACKS, LED_OFF, LEDS_PER_FRAME,
    TRACK_COLORS, TRACK_DIM_COLORS, TRACK_PAD_BASE, SCENE_BTN_FLASH_MS,
    PAD_MODE_DRUM, BANKS, knobMetaFor, LED_PULSE_24TH, LED_PULSE_4TH, LED_BLINK_8TH,
    POLL_INTERVAL, TAP_TEMPO_FLASH_MS, PARAM_LED_BANKS, CONDUCT_LED_BANKS,
    SEQ8_NAV_FLAGS, MoveNoteSession, BANK_CONFIG, BANK_SOUND
} from './ui_constants.mjs';
import { trackClipHasContent, updateSceneMapLEDs } from './ui_scene.mjs';
import { PROJECT_COLORS, projectColorLED } from './ui_dialogs.mjs';
import { autoMapEditorComp, autoMapMarkedBank } from './ui_automation_bank.mjs';
import { arpVelLevel, drumVelocityToZone, bankPadMapForMode, SESS_PAD_MAP, bankMapPadForCell, bankMapTrackForStep, BANK_MAP_MODULE_PADS, bankMapModuleAt,
         songPadCell, songPageClip, songSelectedStepIndex, SONG_PAGES } from './ui_pure.mjs';
import { knobRingColor, knobRingNorm, ringCellsFor, ringNormOfCell, screenRingCells, sessionRingCells } from './ui_knob_leds.mjs';
import { automationStateFor } from './ui_automation.mjs';
import { devSnapOpen, devSnapLedFor } from './ui_devsnap.mjs';
import { sessStripTargets, SESS_KNOB_MODES, sessModeIsEq } from './ui_engine.mjs';
import { seqAutoTargetForKnob, BANK_INPUT } from './ui_constants.mjs';
import {
    White, Red, Green, Blue, DarkBlue, LightGrey, DarkGrey, Cyan, PurpleBlue,
    DeepRed, DeepGreen, DeepMagenta, Mustard, BrightPink,
    DeepBrownYellow, BrightOrange, Tan, VividYellow, Violet, MintGreen, TealGreen,
    MoveBack, MoveCopy, MoveDelete, MoveRec
} from '/data/UserData/schwung/shared/constants.mjs';
import { getTextEntryView } from '/data/UserData/schwung/shared/text_entry.mjs';
import { dictationHooks } from './ui_audio_input.mjs';   /* a cycle, read only at tick time */
import { chordLayoutOn, chordPadColor } from './ui_chord_pads.mjs';
import { pianoLayoutOn } from './ui_drummodel.mjs';
import { customLayoutOn, customPadColor } from './ui_custom_chords.mjs';
import { setLED, setButtonLED } from '/data/UserData/schwung/shared/input_filter.mjs';
import { isSampledTrack, auInfo, auClipOf, auPos, auPlayheadChop, auPadToSlice, auLayoutOn, auLoopMarks, AU_LOOP_SECTIONS, auEnd, auSelSlice, auLazyOpen, auLazyState, auSliceHeard, auMarks,
         auIsSlice, auIsLoop, AU_LAZY_ARMED, AU_LAZY_RUN, AU_NOTE_BASE, auPlayRev } from './ui_audio.mjs';

const lastSentNoteLED   = new Array(128).fill(-1);
const lastSentButtonLED = new Array(128).fill(-1);
/* The animation channel of the last accepted write, for the repeating kinds
 * only (pulse / blink); a fade is one-shot and leaves a plain colour behind.
 * Mirrors input_filter's rule so the two caches agree on what is a repeat. */
const lastSentNoteAnim   = new Array(128).fill(0);
const lastSentButtonAnim = new Array(128).fill(0);

function clipHasActiveNotes(t, c) {
    const s = S.clipSteps[t][c];
    for (let i = 0; i < NUM_STEPS; i++) if (s[i] === 1) return true;
    return false;
}

/* When stopped with a clip queued, Track View should operate on the queued clip. */
export function effectiveClip(t) {
    const qc = S.trackQueuedClip[t];
    return (!S.playing && qc >= 0) ? qc : S.trackActiveClip[t];
}

function effectiveDrumMute(t, l) {
    const bit = 1 << l;
    if (S.drumLaneMute[t] & bit) return true;
    if (S.drumLaneSolo[t] && !(S.drumLaneSolo[t] & bit)) return true;
    return false;
}

/* ⚠ Cache only what was SENT. The host refuses an LED write when its MIDI-out
 * buffer is full — LEDs stop short of the end so external MIDI keeps room —
 * and a colour cached as sent after a refusal is never retried. */
/* `anim` is the LED animation channel (ui_constants LED_*): 0 sets the colour
 * at once, a FADE eases into it over the given note length, a PULSE / BLINK
 * runs until a plain write of the colour stops it — see input_filter.mjs. */
function cachedSetLED(note, color, anim = 0) {
    if (lastSentNoteLED[note] === color && lastSentNoteAnim[note] === anim) return;
    const ok = setLED(note, color, false, anim) !== false;
    lastSentNoteLED[note] = ok ? color : -1;
    lastSentNoteAnim[note] = (ok && anim >= LED_PULSE_24TH) ? anim : 0;
}

function cachedSetButtonLED(cc, color, anim = 0) {
    if (lastSentButtonLED[cc] === color && lastSentButtonAnim[cc] === anim) return;
    const ok = setButtonLED(cc, color, false, anim) !== false;
    lastSentButtonLED[cc] = ok ? color : -1;
    lastSentButtonAnim[cc] = (ok && anim >= LED_PULSE_24TH) ? anim : 0;
}

/* A hardware animation between two colours, the Push 2 two-step: the start
 * colour on channel 0, then the target on the animation channel. Sent only
 * when the pad is not already running this (target, anim) — a repeat would
 * restart the animation every frame. A plain cachedSetLED afterwards stops it. */
function cachedSetLEDAnim(note, from, to, anim) {
    if (lastSentNoteLED[note] === to && lastSentNoteAnim[note] === anim) return;
    cachedSetLED(note, from, 0);
    cachedSetLED(note, to, anim);
}

/* The Rec button while a keyboard is up: push-to-talk dictation lives there
 * (hold Rec to talk). Dim = available, solid Red = the mic is open, a white
 * pulse = transcribing. { from, color, anim } — anim 0 is a plain colour. */
export function dictationRecLed() {
    const v = getTextEntryView();
    const st = v && v.dictation ? v.dictation.state : 'idle';
    if (st === 'starting' || st === 'listening') return { from: LED_OFF, color: Red, anim: 0 };
    if (st === 'finalizing' || st === 'transcribing') return { from: LED_OFF, color: White, anim: LED_PULSE_4TH };
    if (dictationHooks.refuse()) return { from: LED_OFF, color: LED_OFF, anim: 0 };   /* dictation waits for Stop */
    return { from: LED_OFF, color: 16, anim: 0 };   /* 16 = the picker's dim "available" */
}

export function invalidateLEDCache() {
    lastSentNoteLED.fill(-1);
    lastSentButtonLED.fill(-1);
    lastSentNoteAnim.fill(0);
    lastSentButtonAnim.fill(0);
}

/* Track color. (Conductor tracks formerly forced white — dropped as confusing;
 * the Conductor now keeps its pre-assigned per-index track color.) Helpers kept
 * as the single color-lookup seam in case per-track color overrides return. */
export function trackColor(t)    { return TRACK_COLORS[t]; }
export function trackDimColor(t) { return TRACK_DIM_COLORS[t]; }

/* Co-run side clip buttons (CC 40-43): blink the buttons whose bit is set in
 * `litMask` (bit 0 = TOP = CC 43 .. bit 3 = bottom = CC 40) between dark-grey and
 * light-grey; the rest stay dark grey. Shared by Schwung co-run (mask = slots
 * receiving the track's channel) and Move co-run (single paired track) so the
 * blink rate, colors, and force cadence stay in one place. */

/* The hold-save confirmation flash: live from the save until STEP_SAVE_FLASH_MS
 * later. ⭑ ONE owner, because TWO passes paint the step row and both have to
 * agree — updateTrackLEDs draws the flash, and updateStepLEDs has to stand out
 * of its way (see the snapshot branch below). */
/* ⭐⭐ SHIFT IS NOT ALWAYS THE GENERAL MODIFIER (Josh, 2026-09-10).
 *
 * "when capture is held, shift shouldn't trigger any general shift functions
 * (or the led changes associated with them) — shift should only work on the
 * step buttons for capture."
 *
 * The step row and the button icons already dropped their Shift hints while
 * Mute/Delete/Copy/Loop were held, because those form a different compound
 * gesture — which is exactly why MUTE snapshots looked right and Capture's did
 * not. Capture was simply missing from the list, so holding Shift over the
 * snapshot layer advertised the general shortcuts on top of the slots you were
 * trying to save into. The INPUT was always correct (ui_input_pads takes the
 * snapshot branch first); only the lights lied.
 *
 * ⭑ `captureHeld` AND the open layer: the hold arms before the layer opens, and
 * the layer is what survives to the release. */
export function shiftClaimedByGesture() {
    return !!(S.muteHeld || S.deleteHeld || S.copyHeld || S.loopHeld ||
              S.captureHeld || devSnapOpen());
}

export function stepSaveFlashLive() {
    return S.stepSaveFlashEndTick >= 0 && S.stepSaveFlashStartTick >= 0 &&
           S.clockMs < S.stepSaveFlashEndTick;
}
/* ⭑ The ON half of it. The flash BLINKS — it paints on one half of each 106 ms
 * phase and leaves the other half to whatever the screen normally shows, and
 * that alternation IS the confirmation. So a screen standing out of its way
 * must stand down for the ON half ONLY: yielding for the whole duration leaves
 * the off phase with nothing to paint, the row holds the flash colour, and a
 * blink becomes a solid block. (It did — caught in a rig before it shipped.) */
export function stepSaveFlashOn() {
    return stepSaveFlashLive() &&
           Math.floor((S.clockMs - S.stepSaveFlashStartTick) / 106) % 2 === 0;
}

/* THE AUTOMATION MENU'S LANE, on the step row (Josh, 2026-09-10: "have any
 * p-locks related to the lane light up on the step sequencer (blinking
 * white)"). S.autoBankLit is the selected lane's step mask, set by
 * autoBankTick; the ON half paints White over the row, the OFF half leaves the
 * row as it is, so the notes under a lock stay readable — the step-record
 * cursor's shape. The copy-source blink's 220 ms phase. Inside the loop window
 * only: a point outside it never plays. */
/* The automation point blink: 200 ms on, 100 ms off (Josh, 2026-09-25: the
 * Legacy 45 ms off was "too short, i'd say cycle between like 200ms on 100ms
 * off"). Shared by the value view and the not-yet-read white points. */
export const AUTO_POINT_ON_MS = 200, AUTO_POINT_OFF_MS = 100;
export function autoPointOff(ms) { return (ms % (AUTO_POINT_ON_MS + AUTO_POINT_OFF_MS)) >= AUTO_POINT_ON_MS; }

function paintAutoBankLit(base, lsBase, winEnd) {
    const m = S.autoBankLit;
    if (!m || autoPointOff(S.clockMs)) return;
    for (let i = 0; i < 16; i++) {
        const absStep = base + i;
        if (absStep < lsBase || absStep >= winEnd) continue;
        if (m.charCodeAt(absStep) === 49) setLED(16 + i, White);   /* '1' */
    }
}

/* ⭐ THE INTENSITY GRADIENT (Josh, 2026-09-24: "implement the automation
 * intensity colors on the steps that davebox legacy used"). Legacy's seven
 * levels, by palette index — Legacy's ui_leds CC_GRAD [76, 29, 29, 3, 4, 67,
 * 127]: dim brown-yellow through mustard, orange and tan to the top. ⚠ On this
 * fork's palette 127 is RED (White is 120), so Legacy's "full white" top reads
 * red here; it is kept as Legacy had it, for Josh to grade on the device. */
export const AUTO_GRAD = [DeepBrownYellow, Mustard, Mustard, BrightOrange, Tan, 67, Red];
/* A 0..127 value's level — Legacy's rule: 0 is level 0, the rest spread over
 * levels 1..6. */
export function autoGradLevel(v) { return v === 0 ? 0 : Math.min(6, 1 + Math.floor((v - 1) * 6 / 127)); }

/* The selected automation lane's page of its own cycle. Each step shows the
 * value the lane PLAYS there as the gradient (S.autoLaneVals, from the DSP);
 * a step holding a real point blinks OFF briefly so points read apart from the
 * curve between them; steps outside the cycle are DarkGrey (the colour every
 * step row uses outside its window). Pages sit on the same 16-step boundaries
 * as the clip's own grid, so a lane that follows the clip lights exactly the
 * buttons the clip would. Until the values have been read, the points blink
 * white over dark steps (the one-read-behind state, and a failed read). */
/* Does the current hold's extend cover `abs`? The span runs from the held
 * step through `to`, wrapping round the window [off, off + len). */
/* A lock extended from the clip grid: an automation-gradient colour, never
 * the note span's 56. */
export const EXTEND_LED = BrightOrange;
function extendCovers(abs, off, len) {
    const x = S.heldExtend;
    if (!x || S.heldStep !== x.step || x.to === x.step || len <= 0 || abs < off || abs >= off + len) return false;
    const span = ((x.to - x.step) % len + len) % len;
    return ((abs - x.step) % len + len) % len <= span;
}

function paintAutoLane(cy) {
    const base = ((cy.off >> 4) + cy.page) * 16, end = cy.off + cy.len;
    const vals = S.autoLaneVals, m = S.autoBankLit;
    const blinkOff = autoPointOff(S.clockMs);
    const play = autoLanePlayStep(cy);
    for (let i = 0; i < 16; i++) {
        const abs = base + i;
        let color;
        if (abs < cy.off || abs >= end) color = DarkGrey;
        else if (!vals) color = LED_OFF;
        else {
            const v = vals[i];
            color = v < 0 ? LED_OFF
                  : (blinkOff && ((m && m.charCodeAt(abs) === 49) || extendCovers(abs, cy.off, cy.len))) ? LED_OFF
                  : AUTO_GRAD[autoGradLevel(v)];
        }
        setLED(16 + i, color);
    }
    if (!vals) paintAutoBankLit(base, cy.off, end);
    /* The playhead, last: it wins over the gradient, the point blink and the
     * white points of the no-values state. */
    if (play >= base && play < base + 16 && play < end) setLED(16 + play - base, White);
    /* An automation hold: the held step solid White (over the point blink). */
    if (S.heldStepAuto && S.heldStep >= base && S.heldStep < base + 16) setLED(16 + S.heldStep - base, White);
}

/* The selected lane's playing STEP in its cycle (absolute, like the grid), or
 * -1: the DSP reports the lane's own tick (state_snapshot), which is exactly
 * what playback evaluates it at — no clock arithmetic is redone here. */
export function autoLanePlayStep(cy) {
    if (!cy || !S.playing) return -1;
    const lt = S.autoLanePos[cy.t];
    if (!(lt >= 0) || !cy.tps) return -1;
    const s = Math.floor(lt / cy.tps);
    return (s >= cy.off && s < cy.off + cy.len) ? s : -1;
}

export function updateStepLEDs() {
    if (!S.ledInitComplete) return;
    if (paintBankMapSteps()) return;
    /* ⭐⭐ THE SAVE FLASH OWNS THE ROW OUTRIGHT (Josh, 2026-09-10: "blink works,
     * but it'd be good to do a double blink like mute snapshot does").
     *
     * It always WAS two blinks — 425 ms in 106 ms phases is on/off/on/off. What
     * differed was what the OFF phase showed: on the snapshot layer this
     * function repainted the slot colours into it, so the eye read one green
     * pulse against a bright row rather than two against a dark one. Mute's
     * save looks like two blinks because the row under IT is mostly dark.
     * Standing down for the whole flash — and letting updateTrackLEDs paint
     * both halves, green then dark — makes every screen show the same gesture,
     * which is what "consistent with mute's implementation" has to mean. */
    if (stepSaveFlashLive()) return;
    /* THE SNAPSHOT LAYER in track view: the 16 steps show the track's slots
     * (session view paints the same through updateSceneMapLEDs). */
    if (devSnapOpen() && !S.sessionView) {
        for (let i = 0; i < 16; i++) setLED(16 + i, devSnapLedFor(i, { filled: Cyan, white: White, dim: DarkGrey, off: LED_OFF }));
        return;
    }
    /* The MIDI browser blocks the step buttons (a step edit would land on the
     * preview, not the clip): all dim white, to say so (Josh, 2026-09-30). */
    if (miActive()) {
        for (let i = 0; i < 16; i++) setLED(16 + i, DarkGrey);
        return;
    }

    /* ⚠ NO co-run branch here any more (Josh, 2026-08-24). This used to blank
     * every step button and blink Step 3 as an "Edit Slot/Synth" affordance —
     * which is why co-run showed a dead step row with one blinking light. The
     * affordance is obsolete: co-run is exited by MENU, so nothing needs
     * advertising, and Josh's rule is that everything except the instrument-
     * editing controls (jog, knobs, Shift, Mute, Copy, Delete) behaves exactly
     * as it does outside co-run. Steps are ours, so they paint normally. */

    const ac = effectiveClip(S.activeTrack);

    /* Loop-held pages view (no jog active): 16 step buttons = 16 possible 16-step pages.
     * Pages with notes within the window → pulse; empty in-window pages → solid track color;
     * out-of-window pages → off. Held start page during the range gesture lights bright
     * white as a "waiting for end tap" affordance. */
    if (loopViewActive() && !S.sessionView && !S.loopJogActive) {
        const t = S.activeTrack;
        const tCol = trackColor(t);
        const pulsOn = S.playing ? S.flashSixteenth : (Math.floor(S.clockMs / 220) % 2);
        const gestureHeldPage = (S.loopGestureStart >= 0 && S.loopGestureTrack === t) ? S.loopGestureStart : -1;
        if (S.trackPadMode[t] === PAD_MODE_DRUM && S.activeBank !== 6) {
            const lane = S.activeDrumLane[t];
            const len  = S.drumLaneLength[t];
            const lsBase = S.drumLaneLoopStart[t] | 0;
            const ls   = S.drumLaneSteps[t][lane];
            const startPage = lsBase >> 4;
            const endPage   = startPage + Math.ceil(len / 16) - 1;
            for (let p = 0; p < 16; p++) {
                let color;
                if (p === gestureHeldPage) {
                    color = White;
                } else if (p < startPage || p > endPage) {
                    color = LED_OFF;
                } else {
                    const base = p * 16;
                    const end  = Math.min(base + 16, lsBase + len);
                    let hasNotes = false;
                    for (let s = base; s < end; s++) {
                        if (ls[s] !== '0') { hasNotes = true; break; }
                    }
                    color = hasNotes ? (pulsOn ? tCol : LED_OFF) : tCol;
                }
                setLED(16 + p, color);
            }
        } else {
            const len    = S.clipLength[t][ac];
            const lsBase = S.clipLoopStart[t][ac] | 0;
            const steps  = S.clipSteps[t][ac];
            const startPage = lsBase >> 4;
            const endPage   = startPage + Math.ceil(len / 16) - 1;
            for (let p = 0; p < 16; p++) {
                let color;
                if (p === gestureHeldPage) {
                    color = White;
                } else if (p < startPage || p > endPage) {
                    color = LED_OFF;
                } else {
                    const base = p * 16;
                    const end  = Math.min(base + 16, lsBase + len);
                    let hasNotes = false;
                    for (let s = base; s < end; s++) {
                        if (steps[s] !== 0) { hasNotes = true; break; }
                    }
                    color = hasNotes ? (pulsOn ? tCol : LED_OFF) : tCol;
                }
                setLED(16 + p, color);
            }
        }
        /* Page copy source: blinks white, as a copied step's does. */
        if (S.copyHeld && S.copySrc && (S.copySrc.kind === 'page' || S.copySrc.kind === 'cut_page')
                && S.copySrc.track === t)
            setLED(16 + S.copySrc.page, (Math.floor(S.clockMs / 220) % 2) ? White : LED_OFF);
        return;
    }

    /* Shift overlay: suppress step state; blink shortcut hints and return early to keep
     * MIDI traffic low (avoids queue overflow that breaks hardware button LED blinking).
     * Exception: while Shift is held and the Shft/Res knob is being touched on a bank
     * where the shift modifier applies (CLIP bank 0 = Shft+Res; ALL LANES bank 7 = Shft
     * only, no Res), fall through to normal step LEDs so the grid is visible.
     * Exception: when another modifier is also held (Shift+Mute/Delete/Copy/Loop forms
     * a different compound gesture), the step row no longer carries the shift-shortcut
     * semantic — drop the hint overlay so the step grid stays visible. */
    const _compoundHeld = shiftClaimedByGesture();
    if (S.shiftHeld && !_compoundHeld) {
        const _kt = S.knobTouched;
        const _knobShiftMode =
            (S.activeBank === 0 && (_kt === 1 || _kt === 2)) ||
            (S.activeBank === 7 && _kt === 1);
        if (!_knobShiftMode) {
            const isDrum = S.trackPadMode[S.activeTrack] === PAD_MODE_DRUM;
            for (let i = 0; i < 16; i++) {
                /* Step3 stays dark: Shift+Step3 was retired (2026-07-27). */
                let on = i === 1 || (i >= 4 && i <= 6) || i === 8;
                /* Step1 = project picker (set-select gate) — davebox host only */
                if (i === 0) on = true;
                if (i === 7 || i === 9 || (i === 10 && !isDrum) || i === 14
                    || (i === 15 && S.activeBank !== 6)) on = true;
                setLED(16 + i, on ? LightGrey : LED_OFF);
            }
            return;
        }
    }

    /* ⭐ A SELECTED AUTOMATION ROW OWNS THE STEP ROW (Josh, 2026-09-24): its
     * cycle's page, not the pad's or clip's — and no notes, which cannot be
     * edited here ("we don't need to see the notes on the step buttons in
     * automation mode b/c we can't interact with them"). */
    if (S.autoCycle && S.autoCycle.t === S.activeTrack) {
        paintAutoLane(S.autoCycle);
        return;
    }

    /* AUDIO, a Loop clip: no sequence, so the step buttons show the loop —
     * the page of its steps showing dim (a clip longer than 16 steps pages,
     * as a sequence does), the playhead white. */
    if (isSampledTrack(S.activeTrack) && auIsLoop(auInfo(S.activeTrack, auClipOf(S.activeTrack)))) {
        const t = S.activeTrack, ac = effectiveClip(t);
        /* playing, the row follows the playhead page by page, as a sequence
         * does (Josh, 2026-10-28: "should follow the sequence playhead like
         * normal") — there is nothing on a Loop clip's steps to stay and edit */
        const cs = S.trackCurrentStep[t];
        const base = (S.playing && S.trackClipPlaying[t] && cs >= 0 ? Math.floor(cs / 16) : (S.trackCurrentPage[t] | 0)) * 16;
        const len = S.clipLength[t][ac], lsBase = S.clipLoopStart[t][ac] | 0;
        for (let i = 0; i < 16; i++) {
            const abs = base + i, rel = abs - lsBase;
            let color;
            if (rel < 0 || rel >= len) color = DarkGrey;
            else if (S.playing && abs === cs) color = White;
            else color = trackDimColor(t);
            setLED(16 + i, color);
        }
        return;
    }

    /* Drum mode: step buttons show active lane's steps — identical visualization to melodic. */
    if (S.trackPadMode[S.activeTrack] === PAD_MODE_DRUM) {
        const t    = S.activeTrack;
        const lane = S.activeDrumLane[t];
        const ls   = S.drumLaneSteps[t][lane];
        const cs   = S.drumCurrentStep[t];
        const page = S.drumStepPage[t];
        const base = page * 16;
        const len    = S.drumLaneLength[t];
        const lsBase = S.drumLaneLoopStart[t] | 0;
        const winEnd = lsBase + len;

        for (let i = 0; i < 16; i++) {
            const absStep = base + i;
            let color;
            if (absStep < lsBase || absStep >= winEnd) color = DarkGrey;
            else if (S.playing && absStep === cs)      color = White;
            else if (ls[absStep] === '1')              color = trackColor(t);
            else                                       color = (S.beatMarkersEnabled && i % 4 === 0) ? trackDimColor(t) : LED_OFF;
            setLED(16 + i, color);
        }
        /* Gate span overlay: fixed index 56 across the steps the held note sounds
         * on = ceil(gate/tps) (gate of exactly N steps covers 0..N-1, not N). */
        if (S.heldExtend && S.heldStep === S.heldExtend.step && S.heldExtend.to !== S.heldExtend.step) {
            /* The hold extended a lock: its range in an AUTOMATION colour, not
             * the note span's (Josh, 2026-10-20: "a visual indicator that's
             * distinct from note extend"). */
            for (let i = 0; i < 16; i++)
                if (extendCovers(base + i, lsBase, len)) setLED(16 + i, EXTEND_LED);
        } else if (S.heldStep >= 0 && S.heldStepNotes.length > 0) {
            const _sTps  = S.drumLaneTPS[t] || 24;
            const _sSpan = Math.ceil(S.stepEditGate / _sTps);
            for (let i = 0; i < 16; i++) {
                const absStep = base + i;
                if (absStep < lsBase || absStep >= winEnd) continue;
                const offset = (absStep - S.heldStep + len) % len;
                if (offset < _sSpan) setLED(16 + i, 56);
            }
        }
        /* Gate overlay: K1 (Dur) touched in drum step edit — White=full, DarkGrey=partial */
        if (S.heldStep >= 0 && S.knobTouched === 0 && S.heldStepNotes.length > 0) {
            const _dTps      = S.drumLaneTPS[t] || 24;
            const _fullSteps = Math.floor(S.stepEditGate / _dTps);
            const _partTicks = S.stepEditGate % _dTps;
            for (let i = 0; i < 16; i++) {
                const absStep = base + i;
                if (absStep < lsBase || absStep >= winEnd) continue;
                const offset = (absStep - S.heldStep + len) % len;
                if (offset < _fullSteps) {
                    setLED(16 + i, White);
                } else if (offset === _fullSteps && _partTicks > 0) {
                    setLED(16 + i, DarkGrey);
                }
            }
        }
        paintAutoBankLit(base, lsBase, winEnd);
        /* Copy-source blink: step-to-step copy waiting for destination (drum lane) */
        if (S.copyHeld && S.copySrc && (S.copySrc.kind === 'step' || S.copySrc.kind === 'cut_step') && Math.floor(S.copySrc.absStep / 16) === page) {
            const btnIdx = S.copySrc.absStep % 16;
            setLED(16 + btnIdx, (Math.floor(S.clockMs / 220) % 2) ? White : LED_OFF);
        }
        return;
    }

    const steps  = S.clipSteps[S.activeTrack][ac];
    const cs     = S.trackCurrentStep[S.activeTrack];
    const page   = S.trackCurrentPage[S.activeTrack];
    const base   = page * 16;
    const len    = S.clipLength[S.activeTrack][ac];
    const lsBase = S.clipLoopStart[S.activeTrack][ac] | 0;
    const winEnd = lsBase + len;
    /* STEP RECORD cursor: the step waiting for input blinks WHITE (Josh,
     * 2026-09-01), alternating with the step's underlying state so content
     * under the cursor stays readable. Transport is stopped in this mode, so
     * it never fights the playhead white. */
    const _srCursorOn = S.stepRecActive && (Math.floor(S.clockMs / 110) % 2 === 0);
    for (let i = 0; i < 16; i++) {
        const absStep = base + i;
        let color;
        if (S.stepRecActive && absStep === S.stepRecCursor && _srCursorOn) {
            color = White;
        } else if (absStep < lsBase || absStep >= winEnd) {
            color = DarkGrey;
        } else if (S.playing && absStep === cs) {
            color = White;
        } else if (steps[absStep] === 1) {
            color = trackColor(S.activeTrack);
        } else {
            color = (S.beatMarkersEnabled && i % 4 === 0) ? trackDimColor(S.activeTrack) : LED_OFF;
        }
        setLED(16 + i, color);
    }

    /* Gate span overlay: fixed index 56 across all steps the held note actually
     * sounds on = ceil(gate/tps) steps (a gate of exactly N steps ends at the
     * start of step N, so it covers steps 0..N-1 — NOT N). */
    if (S.heldExtend && S.heldStep === S.heldExtend.step && S.heldExtend.to !== S.heldExtend.step) {
        /* The hold extended a lock: its range in an AUTOMATION colour (see
         * the drum grid above). */
        for (let i = 0; i < 16; i++)
            if (extendCovers(base + i, lsBase, len)) setLED(16 + i, EXTEND_LED);
    } else if (S.heldStep >= 0 && S.heldStepNotes.length > 0) {
        const _spanTps  = S.clipTPS[S.activeTrack][effectiveClip(S.activeTrack)] || 24;
        const spanSteps = Math.ceil(S.stepEditGate / _spanTps);
        for (let i = 0; i < 16; i++) {
            const absStep = base + i;
            if (absStep < lsBase || absStep >= winEnd) continue;
            const offset = (absStep - S.heldStep + len) % len;
            if (offset < spanSteps) setLED(16 + i, 56);
        }
    }

    /* STEP RECORD tie: while the pads are held, the entry's tail shows in the
     * held step's span colour, growing with each '>' (Josh, 2026-09-26: "the TIE
     * gesture should show the note tail like it shows when holding a note step
     * as you're creating the tie"). A tie of N steps writes a gate that sounds
     * on exactly N steps (_srGateFor), so the span is S.stepRecChordLen. The
     * cursor sits one past the tail and keeps its blink. The note's OWN step
     * stays an ordinary active step; only the steps after it are tail (Josh,
     * 2026-09-26: "the initial note on should look like all the other active
     * step indicators with only the subsequent steps having the tail color"). */
    if (S.stepRecActive && S.stepRecHeld.size > 0 && S.stepRecWroteStep >= 0) {
        for (let i = 0; i < 16; i++) {
            const offset = base + i - S.stepRecWroteStep;
            if (offset >= 1 && offset < S.stepRecChordLen) setLED(16 + i, 56);
        }
    }

    /* Gate overlay: K3 (Dur) touched while in step edit — visualize gate length on step buttons. */
    if (S.heldStep >= 0 && S.knobTouched === 2 && S.heldStepNotes.length > 0) {
        const _acTps = S.clipTPS[S.activeTrack][effectiveClip(S.activeTrack)] || 24;
        const fullSteps    = Math.floor(S.stepEditGate / _acTps);
        const partialTicks = S.stepEditGate % _acTps;
        for (let i = 0; i < 16; i++) {
            const absStep = base + i;
            if (absStep < lsBase || absStep >= winEnd) continue;
            const offset = (absStep - S.heldStep + len) % len;
            if (offset < fullSteps) {
                setLED(16 + i, White);
            } else if (offset === fullSteps && partialTicks > 0) {
                setLED(16 + i, DarkGrey);
            }
        }
    }

    paintAutoBankLit(base, lsBase, winEnd);

    /* Copy-source blink: step-to-step copy waiting for destination */
    if (S.copyHeld && S.copySrc && (S.copySrc.kind === 'step' || S.copySrc.kind === 'cut_step') && Math.floor(S.copySrc.absStep / 16) === page) {
        const btnIdx = S.copySrc.absStep % 16;
        setLED(16 + btnIdx, (Math.floor(S.clockMs / 220) % 2) ? White : LED_OFF);
    }

}

/* PROJECTS pad picker surface: pads are project slots (pad k = song-index k,
 * the same bottom-left-up mapping the host actuator replays). The CURRENT
 * project is solid white and the SELECTED one pulses in its own colour (see
 * the note at the branch); other projects sit solid in their colour; a
 * pending delete-confirm blinks red; a copy source blinks cyan; empty pads
 * dark; steps + icons off — the picker owns the whole surface. Returns true
 * when it painted (callers return early). Shared by both view painters. */
function paintProjectPickerLEDs() {
    const p = S.projectPadPicker;
    if (!p) return false;
    /* Rename keyboard owns the pads while open — do not fight it. */
    if (p.renameActive) return true;
    const blink = (S.clockMs % 400) < 200;
    const menuK = p.menu ? p.menu.k : (p.confirmNew ? p.confirmNew.k : -1);
    for (let i = 0; i < 32; i++) {
        let color = LED_OFF, anim = 0, from = LED_OFF;
        const proj = p.byIndex[i];
        const own = projectColorLED(proj);   /* per-project color, default Blue */
        if (p.colorPick && p.colorPick.k === i) {
            /* Live preview of the candidate color on the target pad. */
            color = blink ? PROJECT_COLORS[p.colorPick.sel].led : LED_OFF;
        } else if (proj) {
            /* ⭑⭑ CURRENT is STEADY, SELECTED MOVES. Both used to blink white, which
             * made them impossible to tell apart (Josh) — two blinking things read
             * as one blinking thing. Motion, not colour, carries the distinction:
             *   loaded project      solid White, never blinks — a fixed fact
             *   cursor              pulses in the project's OWN colour
             *   both on one pad     pulses White <-> own colour, i.e. both at once
             * Since 2026-10-24 the pulse is the LED hardware's own (channel 9, a
             * quarter note of the LED clock), the same breathe as a playing clip.
             * ⚠ White is also one of the ten user-selectable project colours, so
             * colour alone cannot mark "current" — which is exactly why the loaded
             * one is the only pad in the picker that is deliberately STILL. */
            if (p.deleteIdx === i)       color = blink ? Red : DeepRed;
            else if (p.copySrcIdx === i) color = blink ? Cyan : DarkGrey;
            else if (proj.broken && !(p.current === i && !S.awaitingProjectSelect)) {
                /* A song that cannot be opened (Josh, 2026-09-22): DIM red,
                 * steady. Not bright Red — that is a colour a user can give a
                 * project, and the delete confirm blinks it. Dim is this
                 * surface's "not available"; the cursor still moves on it. */
                color = (menuK === i) ? (blink ? DeepRed : LED_OFF) : DeepRed;
            }
            else {
                const isSel = (menuK === i), isCur = (p.current === i);
                if (isSel && isCur)      { color = White; from = own;     anim = LED_PULSE_4TH; }
                else if (isCur)          color = White;
                else if (isSel)          { color = own;   from = LED_OFF; anim = LED_PULSE_4TH; }
                else                     color = own;
            }
        } else if (menuK === i) {
            color = blink ? White : LED_OFF;   /* create-confirm target */
        }
        if (anim) cachedSetLEDAnim(TRACK_PAD_BASE + i, from, color, anim);
        else cachedSetLED(TRACK_PAD_BASE + i, color);
    }
    for (let i = 0; i < 16; i++) {
        cachedSetLED(16 + i, LED_OFF);
        cachedSetButtonLED(16 + i, LED_OFF);
    }
    return true;
}

/* ⭐ THE PICKER OWNS THE WHOLE SURFACE (Josh, 2026-09-22): "we need all
 * buttons led's OFF except those that function in that mode (copy/delete ...
 * with session/note and back available if a project is loaded)". The tick
 * calls this INSTEAD of every other painter while the picker is up — the old
 * way let the view painters run first and relied on this one to overwrite
 * them, and a Shift hint written through the uncached setLED survived that,
 * leaving step lights on under the picker. Every button dAVEBOx paints is
 * dark here except the ones a press would do something with. */
export function paintProjectPickerSurface() {
    if (!S.ledInitComplete) return;
    paintProjectPickerLEDs();                     /* pads + step lights/icons */
    const loaded = !S.awaitingProjectSelect;      /* a project is open behind us */
    const renaming = !!(S.projectPadPicker && S.projectPadPicker.renameActive);
    for (const led of buildLedInitQueue()) {
        if (led.kind !== 'cc' || (led.id >= 16 && led.id <= 31)) continue;
        if (renaming && led.id === MoveRec) {
            /* the rename keyboard: Rec = dictation */
            const r = dictationRecLed();
            if (r.anim) {
                if (!(lastSentButtonLED[MoveRec] === r.color && lastSentButtonAnim[MoveRec] === r.anim)) {
                    cachedSetButtonLED(MoveRec, r.from, 0);
                    cachedSetButtonLED(MoveRec, r.color, r.anim);
                }
            } else cachedSetButtonLED(MoveRec, r.color);
            continue;
        }
        let color = LED_OFF;
        /* Copy/Delete act on the picker, not inside its rename keyboard. */
        if (!renaming && (led.id === MoveCopy || led.id === MoveDelete)) color = 16;   /* dim: available */
        else if (loaded && led.id === MoveNoteSession)    color = 16;
        else if (loaded && led.id === MoveBack)           color = White;
        cachedSetButtonLED(led.id, color);
    }
}

/* THE BANK PAD MAP's pads (Josh, 2026-10-02): the left 4x4 coloured by
 * category, the bank you are on White, a bank this track does not have dark;
 * the right 4x4 holds the module pads (2026-10-15), the rest of it dark. One painter for all 32, so nothing underneath
 * shows through. SEQ is yellow, not the previews' green: green is a track
 * colour, and CONFIG / MIX / INST wear the track's own colour. */
const BANK_MAP_COL_COLORS = [Cyan, Violet, VividYellow, BrightOrange];
const SESS_MAP_COLORS = [VividYellow, Cyan, Violet, Violet];   /* VOLUME, PAN, SEND A, SEND B */
const SESS_STRIP_COLORS = [MintGreen, TealGreen];             /* EQ, COMPRESS */
/* The active track's pad on the bank map: 300 ms on, 150 ms off. */
export function bankMapTrackBlinkOn(ms) { return (ms % 450) < 300; }
/* The 32 pads' colours while the map is up (index = note - 68), as palette
 * indices: the painter below lights them, and the browser's Screen view draws
 * the same array, so the picture cannot drift from the pads. */
export function bankMapPadColors() {
    const col = new Array(32).fill(LED_OFF);
    const at = (c, r) => bankMapPadForCell(c, r) - TRACK_PAD_BASE;
    /* A menu pad waiting for the jog's release is the one White pad. */
    const d = S.bankMapDeferred;
    if (S.bankMapKind === 'session') {
        /* On Session's MACROS bank no mixer mode is where you are. */
        const mx = S.sessMacros ? -1 : S.sessKnobMode;
        for (let r = 0; r < 4; r++) {
            col[at(0, r)] = !d && r === mx ? White : SESS_MAP_COLORS[r];
            /* the channel strip's column: EQ (any of its bands), COMPRESS */
            const sc = SESS_PAD_MAP.strip.col, sm = SESS_PAD_MAP.strip.modes[r];
            if (sm !== undefined) {
                const here = !S.sessMacros && (r === 0 ? sessModeIsEq(S.sessKnobMode) : S.sessKnobMode === sm);
                col[at(sc, r)] = !d && here ? White : SESS_STRIP_COLORS[r];
            }
            /* CTRL (MACROS): the track map's CTRL colour — one family */
            const cc = SESS_PAD_MAP.ctrl.col;
            if (SESS_PAD_MAP.ctrl.names[r]) col[at(cc, r)] = !d && S.sessMacros ? White : BANK_MAP_COL_COLORS[cc];
            const fc = SESS_PAD_MAP.fx.col;
            if (SESS_PAD_MAP.fx.buses[r]) col[at(fc, r)] = d && d.col === fc && d.row === r ? White : BrightOrange;
        }
    } else {
        const t = S.activeTrack;
        /* An editor up is where you are, not the bank under it (Josh,
         * 2026-10-20: "when i'm IN instrument view it says i'm in automation
         * on the map"): its module pad — and INST, for the instrument — is lit. */
        const ed = autoMapEditorComp();
        /* ...and an Audio screen is where you are too (Josh, 2026-10-28: "pad
         * map should show when you're in audio/wave"): WAVE's pad, or AUDIO's. */
        const au = S.auPanel && S.auEditor ? (S.auEditor.ed === 'slices' ? 'slices' : 'wave') : null;
        const sliceClip = isSampledTrack(t) && auIsSlice(auInfo(t, auClipOf(t)));
        bankPadMapForMode(S.trackPadMode[t], t).forEach((c, ci) => c.cells.forEach((cell, r) => {
            if (!cell) return;
            /* the track's own pads in its colour — WAVE too, as AUDIO (Josh, 2026-10-28) */
            const own = cell.bank === BANK_CONFIG || cell.bank === BANK_SOUND || cell.action === 'inst' || cell.action === 'wave'
                || (cell.action === 'slices' && sliceClip);
            if (cell.action === 'slices' && !sliceClip) { col[at(ci, r)] = 0; return; }   /* a Loop clip has no slices: dark */
            const on = d ? (d.col === ci && d.row === r)
                : au !== null ? cell.action === au
                : ed !== null ? (cell.action === 'inst' && ed === 'synth')
                : (cell.bank !== null && cell.bank === autoMapMarkedBank());
            col[at(ci, r)] = on ? White
                : own ? trackColor(t)
                : cell.bank === BANK_INPUT ? Green            /* INPUT green (Josh, 2026-11-12) */
                : BANK_MAP_COL_COLORS[ci];
        }));
        /* The MODULE pads (right 4x4), one colour per kind (Josh,
         * 2026-10-15: "colors to distinguish between fx, midifx, and
         * instrument"): the INSTRUMENT the track's own colour, as the INST
         * pad; MIDI FX Cyan; every audio FX BrightOrange. The one waiting for
         * the jog's release White. */
        /* An Audio track's SAMPLE and SLICES are its instrument: the track's
         * colour, White while that editor is up. */
        for (const m0 of BANK_MAP_MODULE_PADS) {
            const m = bankMapModuleAt(S.trackRoute[t], S.trackPadMode[t], m0.col, m0.row, t);
            if (!m) continue;
            const open = au !== null ? (m.comp === 'slices' ? au === 'slices' : m.comp === 'synth' && au === 'wave') : m.comp === ed;
            col[at(m.col, m.row)] = (d ? d.col === m.col && d.row === m.row : open) ? White
                : (m.comp === 'synth' || m.comp === 'slices') ? trackColor(t) : m.comp === 'midi_fx1' ? Cyan : BrightOrange;
        }
    }
    return col;
}
function paintBankMapPads() {
    const col = bankMapPadColors();
    for (let i = 0; i < 32; i++) cachedSetLED(TRACK_PAD_BASE + i, col[i]);
}

/* ⭐ THE SONG's PADS (ui_song): while the SONG screen is open the grid is the
 * SONG's surface, not the clip matrix's — eight columns = the eight tracks, and
 * a column reads THAT track's chain at the step on screen. The pad a press
 * would replace (the current track's, on the selected step) is White; a pad
 * whose track plays something there wears the track's colour; one the track
 * does not reach, or that holds nothing, is dark: the same three states the
 * clip matrix uses, so the picture needs no legend. With the song armed and the
 * transport running each column follows its OWN playhead instead, so the grid
 * is the song as it plays, not the row the cursor happens to sit on.
 *
 * The grid and the row maths come from ui_pure, shared with ui_song's press
 * handler — the pads and the list cannot disagree about which clip is which.
 * Expressed as a COLOUR ARRAY, like bankMapPadColors: the painter lights it and
 * a test (or the browser's Screen view) reads the same array, so the picture
 * cannot drift from the pads. */
export function songPadColors() {
    const col = new Array(32).fill(LED_OFF);
    const m = S.song;
    if (!m) return col;
    const cur = m.track | 0;
    const page = ((m.page | 0) % SONG_PAGES + SONG_PAGES) % SONG_PAGES;
    /* ⭐ FOLLOW THE SONG: with the transport running and the song armed, each
     * column reads ITS OWN chain's playhead — so a column changes the pad it
     * lights as that track hands over, and the drift between chains (the whole
     * point of independent lengths) is visible on the grid. Suspended, the
     * playheads hold, which is exactly what the pads then show. Stopped, the
     * grid is the cross-section at the step under the cursor. */
    const follow = !!(S.playing && m.on);
    const cursorStep = songSelectedStepIndex(m.sel, m.len[cur]);
    if (!follow && cursorStep < 0) return col;   /* no step, nothing to show */
    for (let i = 0; i < 32; i++) {
        const cell = songPadCell(TRACK_PAD_BASE + i);
        if (!cell) continue;
        const t = cell.track;
        const step = follow ? (m.pos[t] | 0) : cursorStep;
        if (step >= (m.len[t] | 0)) continue;    /* that track has no step here */
        const clip = songPageClip(page, cell.row);
        /* The clip this track plays on this step is the one lit — White on the
         * track being edited, the track's own colour on the rest, so the two
         * never have to be told apart by position alone. */
        col[i] = ((m.clips[t] || [])[step] === clip)
            ? (t === cur ? White : trackColor(t))
            : DarkGrey;
    }
    return col;
}
/* `force` re-sends every pad whatever the cache says: the Move's own firmware
 * writes this matrix too, so a cache that agrees with itself can still disagree
 * with the hardware. The tick passes it on the poll cadence, as the step icons
 * do. */
export function paintSongPads(force) {
    const col = songPadColors();
    for (let i = 0; i < 32; i++) {
        const n = TRACK_PAD_BASE + i;
        if (force) { lastSentNoteLED[n] = col[i]; lastSentNoteAnim[n] = 0; setLED(n, col[i], true); }
        else cachedSetLED(n, col[i]);
    }
}
/* THE BANK MAP's step buttons (track map only): Steps 1-8 are the tracks,
 * every track bright in its colour, the one you are on blinking its colour /
 * White (Josh, 2026-10-14); Steps 9-16 dark. True if it painted the row. */
function paintBankMapSteps() {
    if (!S.bankMapUp || S.bankMapKind === 'session') return false;
    const t = S.activeTrack;
    const blinkOn = bankMapTrackBlinkOn(S.clockMs);
    for (let i = 0; i < 16; i++) {
        const tt = bankMapTrackForStep(16 + i);
        setLED(16 + i, (tt < 0 || tt >= NUM_TRACKS) ? LED_OFF
            : tt !== t || blinkOn ? trackColor(tt) : White);
    }
    return true;
}

export function updateSessionLEDs() {
    if (!S.ledInitComplete) return;
    if (paintProjectPickerLEDs()) return;
    if (S.bankMapUp) { paintBankMapPads(); return; }
    if (S.song && S.song.open) { paintSongPads(); return; }
    if (S.tapTempoOpen) {
        for (let i = 0; i < 32; i++) {
            const note  = TRACK_PAD_BASE + i;
            const flash = S.tapTempoFlashTick >= 0 &&
                          S.clockMs - S.tapTempoFlashTick < TAP_TEMPO_FLASH_MS;
            cachedSetLED(note, flash ? DarkBlue : DarkGrey);
        }
        return;
    }
    for (let row = 0; row < 4; row++) {
        const sceneIdx = S.sceneRow + row;
        for (let t = 0; t < 8; t++) {
            const note = 92 - row * 8 + t;
            if (t >= NUM_TRACKS) { setLED(note, LED_OFF); continue; }
            const isActiveClip  = S.trackActiveClip[t] === sceneIdx;
            const isPlaying     = S.trackClipPlaying[t] && isActiveClip;
            const isPendingStop = S.trackPendingPageStop[t] && isActiveClip;
            const isQueued      = S.trackQueuedClip[t] === sceneIdx;
            const isWillRelaunch = S.trackWillRelaunch[t] && isActiveClip;
            const isDrumTrack = S.trackPadMode[t] === PAD_MODE_DRUM;
            const hasContent  = isDrumTrack ? S.drumClipNonEmpty[t][sceneIdx] : S.clipNonEmpty[t][sceneIdx];
            const hasActive   = hasContent;
            let color;
            /* A playing clip PULSES at a quarter note (ch9, Move's own write) and
             * a queued clip BLINKS at an EIGHTH (ch13 — Move uses a quarter, but
             * a quarter blink beside a quarter pulse is hard to tell apart; Josh,
             * 2026-10-24: "this should be a faster blink than the playing pulse
             * ... like 1/8"), both between the dim and the full track colour on
             * dAVEBOx's LED clock. */
            let anim = 0, from = 0;
            if (!hasContent) {
                color = isActiveClip ? DarkGrey : LED_OFF;
            } else if (!hasActive) {
                color = DarkGrey;
            } else if (isPlaying && isPendingStop) {
                color = (!S.playing || S.flashSixteenth) ? trackDimColor(t) : LED_OFF;
            } else if (isPlaying) {
                color = trackColor(t); from = trackDimColor(t); anim = LED_PULSE_4TH;
            } else if (isQueued && S.playing) {
                color = trackColor(t); from = trackDimColor(t); anim = LED_BLINK_8TH;
            } else if (isQueued) {
                color = trackColor(t);
            } else if (isWillRelaunch) {
                color = trackColor(t);
            } else {
                color = trackDimColor(t);
            }
            /* An Audio track's input take: its clip blinks white while it
             * waits, pulses dim/bright white while it records (not red: red is
             * a track colour — Josh, 2026-11-12). */
            {
                const _ar = auRecClip();
                if (_ar && _ar[0] === t && _ar[1] === sceneIdx) {
                    if (auRecLedState() === 'wait') { color = White; from = LED_OFF; anim = LED_BLINK_8TH; }
                    else if (auRecLedState() === 'rec') { color = White; from = DarkGrey; anim = LED_PULSE_4TH; }
                }
            }
            /* Copy source blink: JS-side timer (transport-independent) */
            if (S.copySrc) {
                const isSrcClip     = (S.copySrc.kind === 'clip'      || S.copySrc.kind === 'cut_clip')      && S.copySrc.track === t && S.copySrc.clip === sceneIdx;
                const isSrcRow      = (S.copySrc.kind === 'row'       || S.copySrc.kind === 'cut_row')       && S.copySrc.row === sceneIdx;
                const isSrcDrumClip = (S.copySrc.kind === 'drum_clip' || S.copySrc.kind === 'cut_drum_clip') && S.copySrc.track === t && S.copySrc.clip === sceneIdx;
                if (isSrcClip || isSrcRow || isSrcDrumClip) { color = (Math.floor(S.clockMs / 220) % 2) ? White : LED_OFF; anim = 0; }
            }
            /* Single-clip merge / capture placement: blink the track's EMPTY
             * clips (the viable destinations); leave every other clip at its
             * normal color so the user keeps the session as a reference. */
            const _placeTrack = S.mergeSoloPlacement >= 0 ? S.mergeSoloPlacement
                              : S.capturePlaceTrack >= 0  ? S.capturePlaceTrack : -1;
            if (_placeTrack >= 0 && t === _placeTrack && !hasContent) {
                color = (Math.floor(S.clockMs / 220) % 2) ? LightGrey : LED_OFF; anim = 0;
            }
            if (anim) cachedSetLEDAnim(note, from, color, anim);
            else cachedSetLED(note, color);
        }
    }
}

export function updateTrackLEDs() {
    if (!S.ledInitComplete) return;
    /* ⭐ THE SONG SCREEN OWNS THE PADS OUTRIGHT (ui_song): eight track columns of
     * clips. This branch sits at the TOP, not down with the other pad painters:
     * those are reached from Session View's and the bank map's paths, and the
     * SONG screen is opened from Track View — the pads there were never painted
     * and the grid stayed dark on the device (2026-12-02). `force` on the poll
     * cadence keeps Move firmware from writing over it. */
    if (S.song && S.song.open) { paintSongPads(S.tickCount % POLL_INTERVAL === 0); return; }

    /* Move-native co-run: drawUI() returns early in co-run and handles the
     * track-button blink directly there (setButtonLED in the early-return block).
     * This path only fires on co-run EXIT to reclaim the four CCs from Move
     * firmware so its colors don't persist into dAVEBOx track view. */
    {
        const inMoveCoRun = (S.moveCoRunTrack | 0) >= 0;
        if (inMoveCoRun) {
            S._moveCoRunTrackLedsActive = true;
        } else if (S._moveCoRunTrackLedsActive) {
            for (let _i = 0; _i < 4; _i++) setButtonLED(40 + _i, LED_OFF, true);
            S._moveCoRunTrackLedsActive = false;
        }
    }

    /* Step icon LEDs (CCs 16-31): light shortcut hints while Shift held in Track View,
     * and the metronome / fixed-velocity / track-arp icons as STATUS without it.
     * Force-send every POLL_INTERVAL to override any native Move state that bypasses caches.
     * Suppress icons too while Shift+Shft/Res knob is being touched (matches the step
     * button main-LED fall-through to the normal step view). */
    {
        const isDrum    = S.trackPadMode[S.activeTrack] === PAD_MODE_DRUM;
        const force     = S.tickCount % POLL_INTERVAL === 0;
        const _kt = S.knobTouched;
        const _knobShiftMode =
            (S.activeBank === 0 && (_kt === 1 || _kt === 2)) ||
            (S.activeBank === 7 && _kt === 1);
        /* ⚠ THE SECOND COPY of this rule (the step ICONS; the first is in
         * updateStepLEDs for the step LIGHTS). They are one rule about one
         * gesture and drifted apart — fixing only the lights left the icons
         * still advertising the general shortcuts over the snapshot layer,
         * which is half of what Josh reported. One predicate now. */
        const _compoundHeld = shiftClaimedByGesture();
        for (let i = 0; i < 16; i++) {
            let color;
            {
                let on = false;
                if (S.shiftHeld && !_knobShiftMode && !_compoundHeld) {
                    if (i === 1 || (i >= 4 && i <= 6) || i === 8) on = true; /* shared shortcuts */
                    if (i === 0)                                 on = true; /* Step1 = project picker */
                    if (!S.sessionView) {
                        /* Step3 stays dark: Shift+Step3 (Edit Slot/Synth) was
                         * retired 2026-07-27 and does nothing now. */
                        if (i === 7)                            on = true;
                        else if (i === 9)                       on = true;
                        else if (i === 10 && !isDrum)           on = true;
                        else if (i === 14 || i === 15)          on = true;
                    }
                }
                /* ⭑ STATUS, not just a hint (Josh, 2026-09-24): with Shift UP, a
                 * shortcut's icon stays lit while the thing it toggles is on —
                 * the metronome when it sounds during playback (Play / Always),
                 * and in Track View fixed velocity and the track arp when they
                 * act on the active track. Shift held keeps the hint grammar. */
                if (!S.shiftHeld && !_compoundHeld) {
                    if (i === 5 && (S.metronomeOn | 0) >= 2)                 on = true;
                    if (!S.sessionView) {
                        if (i === 9 && (S.trackVelOverride[S.activeTrack] | 0) !== 0) on = true;
                        if (i === 10 && !isDrum && S.bankParams[S.activeTrack] &&
                            (S.bankParams[S.activeTrack][5][0] | 0) !== 0)   on = true;
                    }
                }
                color = on ? LightGrey : LED_OFF;
            }
            if (force) {
                lastSentButtonLED[16 + i] = color;
                setButtonLED(16 + i, color, true);
            } else {
                cachedSetButtonLED(16 + i, color);
            }
        }
    }

    /* Step button main LEDs (notes 16-31): shift overlay in session view only.
     * Track view is handled by updateStepLEDs (early return keeps MIDI traffic low).
     * Suppressed when a compound modifier is held (Shift+Mute/Delete/Copy/Loop). */
    if (S.sessionView && S.shiftHeld && !shiftClaimedByGesture()) {
        for (let i = 0; i < 16; i++) {
            let on = i === 1 || (i >= 4 && i <= 6) || i === 8; /* shared shortcuts only (Step3 is not a shortcut in either view) */
            if (i === 0) on = true; /* Step1 = project picker */
            setLED(16 + i, on ? LightGrey : LED_OFF);
        }
    }

    if (paintProjectPickerLEDs()) return;

    /* The MIDI browser (ui_midi_import miPadColors): on a drum track, a colour
     * for the pads it owns — the right-hand sound pads, and each lane a sound
     * goes to — null for the rest, which look as they always do (Josh,
     * 2026-09-23). Owning EVERY pad it would paint them all here. */
    const _miOv = miPadColors();
    if (_miOv && _miOv.every(c => c != null)) {
        for (let i = 0; i < 32; i++) cachedSetLED(TRACK_PAD_BASE + i, _miOv[i]);
        return;
    }

    if (S.bankMapUp) { paintBankMapPads(); return; }

    if (S.tapTempoOpen) {
        for (let i = 0; i < 32; i++) {
            const note  = TRACK_PAD_BASE + i;
            const flash = S.tapTempoFlashTick >= 0 &&
                          S.clockMs - S.tapTempoFlashTick < TAP_TEMPO_FLASH_MS;
            cachedSetLED(note, flash ? DarkBlue : DarkGrey);
        }
        return;
    }

    /* Arp Steps interval-mode overlay: persistent vel-level pad editor on SEQ ARP (4)
     * and TARP (5). Replaces the prior K5-touch transient gesture — now toggled via
     * jog click on the bank. Renders even when Steps Mode = Off so the user can edit
     * step intervals + levels in one dedicated mode. */
    if (!S.sessionView && S.stepIntervalMode && S.activeBank === 4) {
        const t  = S.activeTrack;
        const ac = effectiveClip(t);
        const sv = S.seqArpStepVel[t][ac];
        const tc = trackColor(t);
        const td = trackDimColor(t);
        const ll = S.seqArpStepLoopLen[t][ac] | 0;
        const loopLen = (ll >= 1 && ll <= 8) ? ll : 8;
        for (let i = 0; i < 32; i++) {
            const col = i % 8;
            const row = Math.floor(i / 8);
            let color = LED_OFF;
            if (col < loopLen) {
                const lvl = arpVelLevel(sv[col]);
                if (lvl > 0 && row < lvl) {
                    color = (row === lvl - 1) ? tc : td;
                }
            }
            cachedSetLED(TRACK_PAD_BASE + i, color);
        }
        return;
    }
    if (!S.sessionView && S.stepIntervalMode && S.activeBank === 5) {
        const t  = S.activeTrack;
        const sv = S.tarpStepVel[t];
        const tc = trackColor(t);
        const td = trackDimColor(t);
        const ll = S.tarpStepLoopLen[t] | 0;
        const loopLen = (ll >= 1 && ll <= 8) ? ll : 8;
        for (let i = 0; i < 32; i++) {
            const col = i % 8;
            const row = Math.floor(i / 8);
            let color = LED_OFF;
            if (col < loopLen) {
                const lvl = arpVelLevel(sv[col]);
                if (lvl > 0 && row < lvl) {
                    color = (row === lvl - 1) ? tc : td;
                }
            }
            cachedSetLED(TRACK_PAD_BASE + i, color);
        }
        return;
    }

    if (!S.sessionView) {
        /* ⭑ No co-run inversion any more (Josh, 2026-09-28: "now that move
         * tracks in corun behave substantially similar to regular davebox
         * tracks i don't think we need that 'you're now somewhere else'
         * signifier that the inverted pads provided"). Co-run pads wear the
         * same colours as anywhere else. */
        const isDrum = S.trackPadMode[S.activeTrack] === PAD_MODE_DRUM;
        if (isSampledTrack(S.activeTrack)) {
            /* AUDIO (ui_audio). The pads are the chops of the pad page
             * showing, in the track's PAD MODE Layout; past the chop count dark. Slice mode: the
             * sounding one white, the selected one the track colour, the rest
             * dim. Loop mode, a progress bar (Josh, 2026-10-28: "full length
             * in dim track color, played section in bright track color and
             * playhead in pulsing dim white/track color"): the chops played
             * since the wrap bright (from the end back on a backwards pass), the one
             * under the playhead pulsing on the beat, the rest dim; stopped,
             * all dim. No sample: dark but for a dim first pad. */
            const t = S.activeTrack, tc = trackColor(t), td = trackDimColor(t);
            /* 16 Pads: the right 4x4 is a second bank, in the partner track's
             * colours — tracks 1-4 and 5-8 pair up (Josh, 2026-10-30: "the 2
             * 4x4 regions need to be colored slightly differently to indicate
             * that they're 2 "banks"" · "track colors 1-4 and 8-7 roughly
             * correspond to each other. we can just use the corresponding
             * tracks color") */
            const twoBanks = auLayoutOn(t), pt = (t + 4) % 8;
            const ai = auInfo(t, auClipOf(t)), ap = auPos(), arev = auPlayRev(t);
            const slice = auIsSlice(ai);
            const ph = slice ? -1 : auPlayheadChop(t);
            const sel = auSelSlice(t);
            const mk = !slice && ai.state === 2 ? auLoopMarks(ai, t, auClipOf(t)) : null;
            const sliceMk = slice && ai.state === 2 ? auMarks(t, auClipOf(t)) : [];
            const reach = ai.reach >= 0 && ai.reach < auEnd(ai) - ai.rstart;
            /* never played: a section of the clip past the file's end, or
             * past where the clip comes round (Josh, 2026-10-29: "sections
             * that are out of start/end range on the sample aren't showing up
             * as dim white on the pads") */
            const pastReach = (k) => !!(mk && mk[k] && (mk[k][1] <= ai.rstart || mk[k][0] >= auEnd(ai)
                || (reach && (arev ? auEnd(ai) - mk[k][1] : mk[k][0] - ai.rstart) >= ai.reach)));
            /* A Lazy chop: the next pad in order WHITE (pad 1 before the
             * first tap), the slices chopped so far in the track colour
             * (Josh, 2026-10-28: "pads should light to indicate populated as
             * you go and the next pad should always be white so you know
             * where to go next"); the rest dark. */
            const lz = auLazyOpen() ? auLazyState() : null;
            const next = lz && lz.state === AU_LAZY_ARMED ? 0 : lz && lz.state === AU_LAZY_RUN ? lz.n : -1;
            const done = lz && lz.state !== AU_LAZY_ARMED ? lz.n : 0;
            /* A take into this clip (ui_audio_rec): an empty clip's pads count
             * its bars; a clip with a sample shows its sections as always —
             * recorded so far bright white, the playhead pulsing, the rest dim
             * white; waiting, they blink (Josh, 2026-11-12: "the indicators
             * still aren't there on the pads while recording" · "red is a
             * track color ... let's just go with white (dimmer/bright)"). */
            const _ar = auRecClip(), recSt = _ar && _ar[0] === t && _ar[1] === auClipOf(t) ? auRecLedState() : null;
            for (let i = 0; i < 32; i++) {
                let color = LED_OFF;
                const k = auPadToSlice(i, t);
                if (recSt && !slice && !lz) {
                    const n = TRACK_PAD_BASE + i;
                    if (ai.state !== 2) {
                        const b = auRecBarPad(k);
                        if (b === 'wait') cachedSetLEDAnim(n, LED_OFF, White, LED_BLINK_8TH);
                        else if (b === 'now') cachedSetLEDAnim(n, DarkGrey, White, LED_PULSE_4TH);
                        else cachedSetLED(n, b === 'done' ? White : b === 'todo' ? DarkGrey : LED_OFF);
                    } else if (k >= AU_LOOP_SECTIONS || pastReach(k)) cachedSetLED(n, LED_OFF);
                    else if (recSt === 'wait') cachedSetLEDAnim(n, LED_OFF, White, LED_BLINK_8TH);
                    else if (k === ph) cachedSetLEDAnim(n, DarkGrey, White, LED_PULSE_4TH);
                    else cachedSetLED(n, ph >= 0 && (arev ? k > ph : k < ph) ? White : DarkGrey);
                    continue;
                }
                if (lz) color = k === next ? White : k < done ? tc : LED_OFF;
                else if (ai.state !== 2) color = i === 0 ? td : LED_OFF;
                else if (slice) {
                    const right = twoBanks && (i % 8) >= 4;
                    /* sounding, or held down: white (Josh, 2026-10-30: "played
                     * slice pads should be white" — a short slice could end
                     * before the position read saw it) */
                    /* ...and a HELD step's slices, as a melodic track lights
                     * a held step's notes (Josh, 2026-11-11: "the slice on the
                     * step doesn't light up like it does for midi tracks") */
                    const inHeld = S.heldStep >= 0 && S.heldStepNotes.indexOf(AU_NOTE_BASE + k) >= 0;
                    /* a slice the range hides (a hard edge — Josh, 2026-11-15):
                     * dark grey, still there to pick (and to move back) */
                    const hidden = k < ai.n && !!sliceMk[k] && !auSliceHeard(ai, sliceMk[k]);   /* (not read yet: heard) */
                    if (k < ai.n) color = ((ap.t === t && ap.on && ap.slice === k) || S.auPadDown[i] || inHeld) ? White
                        : k === sel ? (right ? trackColor(pt) : tc) : hidden ? DarkGrey : (right ? trackDimColor(pt) : td);
                } else if (k < AU_LOOP_SECTIONS) {
                    /* a Loop clip that wraps before the sample ends:
                     * the chops it never reaches grey (Josh, 2026-10-28: "you
                     * can't see where the end point is on the pads") */
                    /* the playhead first: it goes on through the sections past
                     * the file, following the sequence */
                    if (k === ph) { cachedSetLEDAnim(TRACK_PAD_BASE + i, tc, LightGrey, LED_PULSE_4TH); continue; }
                    if (pastReach(k)) { cachedSetLED(TRACK_PAD_BASE + i, DarkGrey); continue; }
                    /* REMIX on: the playhead jumps about the sample, so no
                     * "played so far" fill — every section dim, the one
                     * heard pulsing (the chops plan's display: "Remix on:
                     * the remix grid, all dim, playing chop pulsing") */
                    const rmxOn = S.rmxSet[t] && S.rmxSet[t][0];
                    color = !rmxOn && ph >= 0 && (arev ? k > ph : k < ph) ? tc : td;
                }
                cachedSetLED(TRACK_PAD_BASE + i, color);
            }
        } else if (isDrum) {
            /* Left 4 cols (col 0-3): lane selectors; Right 4 cols (col 4-7): velocity zones */
            const t        = S.activeTrack;
            const selLane  = S.activeDrumLane[t];
            /* A HELD step with a hit shows ITS velocity on the velocity pads
             * — the nearest pad (Josh, 2026-09-27: "should show the step's
             * approximate velocity on the velocity pads"). Only once its real
             * velocity is read (the press holds a placeholder until the hold
             * threshold); an automation hold is not a note edit. */
            const heldVel  = S.heldStep >= 0 && !S.heldStepAuto && S.heldStepNotes.length > 0
                             && !S.drumHeldReadPending;
            const velZone  = heldVel ? drumVelocityToZone(S.stepEditVel) : S.drumLastVelZone[t];
            const tc       = trackColor(t);
            const td       = trackDimColor(t);
            const flashDur = 2 * POLL_INTERVAL;
            /* DRUM LANE (bank 0) wears its own look so it cannot be taken for
             * ALL LANES: the kit goes grey and only the selected lane keeps
             * the track's colour, and the velocity pads take the dim track
             * colour so the two halves still read apart (Josh, 2026-10-08).
             * Every other bank, ALL LANES included, is unchanged. */
            const laneLook = S.activeBank === 0 && !_miOv;
            for (let i = 0; i < 32; i++) {
                const col = i % 8;
                const row = Math.floor(i / 8);
                let color;
                if (col < 4) {
                    const lane = S.drumLanePage[t] * 16 + row * 4 + col;
                    /* Under the MIDI browser no lane shows as selected: its sounds
                     * are what the lanes mark there, and the lane it was opened on
                     * would otherwise keep a white highlight once its sound moved
                     * away (Josh, 2026-09-23). The selection itself is untouched. */
                    const isActive = (lane === selLane) && !_miOv;
                    const hasHits  = S.drumLaneHasNotes[t][lane];
                    const laneNote = S.drumLaneNote[t][lane];
                    const sounding = S.liveActiveNotes.has(laneNote);
                    const flashing = (S.tickCount - S.drumLaneFlashTick[t][lane]) < flashDur;
                    const isMuted  = effectiveDrumMute(t, lane);
                    if (sounding) {
                        color = White;
                    } else if (flashing) {
                        color = isMuted ? DarkGrey : tc;
                    } else if (isMuted) {
                        color = LED_OFF;
                    } else if (laneLook) {
                        color = isActive ? (hasHits ? tc : td)
                                         : (hasHits ? LightGrey : DarkGrey);
                    } else if (isActive) {
                        color = hasHits ? White : DarkGrey;
                    } else if (hasHits) {
                        color = S.playing ? td : tc;
                    } else {
                        color = td;
                    }
                    /* Copy source blink */
                    if (S.copySrc && (S.copySrc.kind === 'drum_lane' || S.copySrc.kind === 'cut_drum_lane') &&
                            S.copySrc.track === t && S.copySrc.lane === lane) {
                        color = (Math.floor(S.clockMs / 220) % 2) ? White : LED_OFF;
                    }
                    /* Persistent latch highlight: Rpt1 + Rpt2 latched lanes
                     * stay Cyan regardless of current drumPerformMode (mirrors
                     * TARP latched-chord visual). Held-but-not-latched Rpt2
                     * lanes also Cyan, but only while in Rpt2 mode (transient
                     * gesture feedback). */
                    const _rpt1Lit = S.drumRepeatLatched[t] && lane === S.activeDrumLane[t];
                    const _rpt2Lit = S.drumRepeat2LatchedLanes[t].has(lane) ||
                        (S.drumPerformMode[t] === 2 && S.drumRepeat2HeldLanes[t].has(lane));
                    if (_rpt1Lit || _rpt2Lit) {
                        color = Cyan;
                    }
                } else if (S.drumPerformMode[t] === 1) {
                    /* Repeat mode: right 4×4 — rows 0-1 = rate pads, rows 2-3 = gate mask */
                    if (row < 2) {
                        const isHeld = S.drumRepeatHeldPad[t] === i;
                        color = isHeld ? White : DarkGrey;
                    } else {
                        const maskStep = (row - 2) * 4 + (col - 4);
                        const gLen = S.drumRepeatGateLen[t][selLane];
                        if (maskStep >= gLen) {
                            color = DarkGrey;
                        } else {
                            const isOn = !!(S.drumRepeatGate[t][selLane] & (1 << maskStep));
                            color = isOn ? tc : LED_OFF;
                        }
                    }
                } else if (S.drumPerformMode[t] === 2) {
                    /* Rpt2 mode: right 4×4 — Cyan theme for visual distinction */
                    if (row < 2) {
                        const rateIdx = row * 4 + (col - 4);
                        color = (rateIdx === S.drumRepeat2RatePerLane[t][selLane]) ? Cyan : PurpleBlue;
                    } else {
                        const maskStep = (row - 2) * 4 + (col - 4);
                        const gLen = S.drumRepeatGateLen[t][selLane];
                        if (maskStep >= gLen) {
                            color = DarkGrey;
                        } else {
                            const isOn = !!(S.drumRepeatGate[t][selLane] & (1 << maskStep));
                            color = isOn ? tc : LED_OFF;
                        }
                    }
                } else {
                    const zone = row * 4 + (col - 4);
                    color = (zone === velZone) ? White : (laneLook ? td : DarkGrey);
                }
                if (_miOv && _miOv[i] != null) color = _miOv[i];
                cachedSetLED(TRACK_PAD_BASE + i, color);
            }
        } else {
        const rootColor    = trackColor(S.activeTrack);
        const nonRootColor = DarkGrey;
        const _tarpActive = (S.bankParams[S.activeTrack][5][7] | 0) !== 0 &&
                            (S.bankParams[S.activeTrack][5][0] | 0) !== 0;
        const _tarpHeld = _tarpActive ? S.tarpHeldNotes[S.activeTrack] : null;
        const _chordOn = chordLayoutOn(S.activeTrack);
        const _chordC = _chordOn ? { White, DarkGrey, LightGrey, Off: LED_OFF,
            track: trackColor(S.activeTrack), trackDim: trackDimColor(S.activeTrack),
            /* tonic / subdominant / dominant — Josh confirmed these three */
            fn: [Cyan, Mustard, BrightPink] } : null;
        const _customOn = !_chordOn && customLayoutOn(S.activeTrack);
        /* An EMPTY chord pad is dark, a stored one Cyan. (Lit empties were
         * tried: dim cyan read as the stored colour, dim grey as a note pad.) */
        const _customC = _customOn ? { White, Off: LED_OFF, chord: Cyan } : null;
        for (let i = 0; i < 32; i++) {
            let color;
            /* The Custom layout colours its chord row, and shows a held
             * chord's notes on the scale rows; the rest is scale colouring. */
            if (_customOn) {
                const _p = S.padNoteMap[i];
                const _h = (i < 8 || _p === 0xFF) ? -1 : _p + S.trackOctave[S.activeTrack] * 12;
                const _cc = customPadColor(S.activeTrack, i, (_h >= 0 && _h <= 127) ? _h : -1, _customC);
                if (_cc !== null) { cachedSetLED(TRACK_PAD_BASE + i, _cc); continue; }
            }
            /* The Chord layout colours its slot, modifier and strum rows by
             * what they are; the scale row falls through to the scale colours. */
            if (_chordOn) {
                const _p = S.padNoteMap[i];
                const _sh = _p === 0xFF ? -1 : _p + S.trackOctave[S.activeTrack] * 12;
                const _snd = _sh >= 0 && (S.liveActiveNotes.has(_sh) || S.seqActiveNotes.has(_sh));
                const _cc = chordPadColor(S.activeTrack, i, _snd, _chordC);
                if (_cc !== null) { cachedSetLED(TRACK_PAD_BASE + i, _cc); continue; }
            }
            /* OOB pads — either (a) sentinel from computePadNoteMap (base pitch
             * before track-octave was out of range), or (b) base + trackOctave
             * shift pushes the pitch out of [0,127]. Both must blank the LED so
             * pads sharing the same clamped MIDI note don't all light when one
             * is pressed (clamping multiple pads to note 0 was the bottom-row
             * ghost-light bug). */
            if (S.padNoteMap[i] === 0xFF) {
                cachedSetLED(TRACK_PAD_BASE + i, LED_OFF);
                continue;
            }
            const pitchRaw = S.padNoteMap[i] + S.trackOctave[S.activeTrack] * 12;
            if (pitchRaw < 0 || pitchRaw > 127) {
                cachedSetLED(TRACK_PAD_BASE + i, LED_OFF);
                continue;
            }
            const pitch    = pitchRaw;
            const sounding = S.liveActiveNotes.has(pitch) || S.seqActiveNotes.has(pitch);
            const inHeld   = S.heldStep >= 0 && S.heldStepNotes.indexOf(pitch) >= 0;
            const inLatch  = _tarpHeld && _tarpHeld.has(pitch);
            /* During a transpose preview the pad map is laid out for the candidate
             * key, so colour scale-membership/root against it too (padScaleSet is
             * already candidate-based) — otherwise non-overlapping scales read as
             * all-out-of-key and the pads go dark. */
            const _effKey = S.xposePrevKey !== null ? S.xposePrevKey : S.padKey;
            const semitone = ((S.padNoteMap[i] % 12) - _effKey + 12) % 12;
            const inScale  = S.padScaleSet.has(semitone);
            const chromatic = S.padLayoutChromatic[S.activeTrack];
            const piano = pianoLayoutOn(S.activeTrack);
            color = (sounding || inHeld || inLatch) ? White
                  : piano ? (S.padNoteMap[i] % 12 === _effKey ? rootColor
                             /* The Piano keeps every key lit so the keyboard
                              * reads: in-scale brighter than out. */
                             : inScale ? LightGrey : DarkGrey)
                  : (chromatic && !inScale) ? LED_OFF
                  /* A split's zone B swaps zone A's two colours: the root in
                   * A's dim non-root white, the rest in the track colour, so the
                   * two grids read apart (Josh, 2026-10-22: "dim white, not
                   * bright"). */
                  : padInZoneB(S.activeTrack, i)
                      ? (S.padNoteMap[i] % 12 === _effKey ? nonRootColor : rootColor)
                  : (S.padNoteMap[i] % 12 === _effKey ? rootColor : nonRootColor);
            cachedSetLED(TRACK_PAD_BASE + i, color);
        }
        }
    }

    /* ⚠ NOT gated on co-run any more (Josh, 2026-08-24). The track buttons used
     * to stand down here so a blinking paired-track indicator could own them;
     * they are ordinary clip buttons again, in co-run as everywhere else, and
     * their presses are kept by the mask rather than ceded to Move. */
  {
    for (let idx = 0; idx < 4; idx++) {
        const row      = 3 - idx;
        const sceneIdx = S.sceneRow + row;
        let color;
        if (S.sessionView) {
            const sincePress = S.sceneBtnFlashTick[idx] >= 0 ? (S.clockMs - S.sceneBtnFlashTick[idx]) : 99999;
            color = sincePress < SCENE_BTN_FLASH_MS ? White : LED_OFF;
        } else {
            const t         = S.activeTrack;
            const focused   = effectiveClip(t);
            const isFocused = sceneIdx === focused;
            const isPlaying = S.trackClipPlaying[t] && S.trackActiveClip[t] === sceneIdx;
            const slowPulse = Math.floor(S.clockMs / 900) % 2;
            const isWillRelaunch = S.trackWillRelaunch[t] && S.trackActiveClip[t] === sceneIdx;
            if (isPlaying) {
                color = S.flashEighth ? trackColor(t) : trackDimColor(t);
            } else if (isFocused && isWillRelaunch && S.playing) {
                color = slowPulse ? trackColor(t) : trackDimColor(t);
            } else if (isFocused) {
                color = trackColor(t);
            } else if (!trackClipHasContent(t, sceneIdx)) {
                color = DarkGrey;
            } else {
                color = trackDimColor(t);
            }
        }
        /* Copy source blink: JS-side timer (transport-independent) */
        if (S.copySrc) {
            const isSrcRow      = (S.copySrc.kind === 'row'       || S.copySrc.kind === 'cut_row')       && S.copySrc.row === sceneIdx;
            const isSrcClip     = (S.copySrc.kind === 'clip'      || S.copySrc.kind === 'cut_clip')      && S.copySrc.track === S.activeTrack && S.copySrc.clip === sceneIdx;
            const isSrcDrumClip = (S.copySrc.kind === 'drum_clip' || S.copySrc.kind === 'cut_drum_clip') && S.copySrc.track === S.activeTrack && S.copySrc.clip === sceneIdx;
            if (isSrcRow || isSrcClip || isSrcDrumClip) color = (Math.floor(S.clockMs / 220) % 2) ? White : LED_OFF;
        }
        cachedSetButtonLED(40 + idx, color);
    }
  }

    /* Knob LEDs (CC 71-78) */
    const _scrRing = screenRingCells();
    for (let k = 0; k < NUM_TRACKS; k++) {
        let ledVal = LED_OFF;
        if (S.perfViewLocked) {
            ledVal = S.trackLooper[k] !== 0 ? trackColor(k) : LED_OFF;
        } else if (S.sessionView && S.sessMacros) {
            /* Session's MACROS bank: the rings ride the global macros' cells,
             * the kit-page rule (dark where nothing is assigned). Live only,
             * so nothing blinks for automation. */
            if (k === 0) S._ringCells = sessionRingCells();
            const cell = S._ringCells ? S._ringCells[k] : null;
            ledVal = knobRingColor(k, ringNormOfCell(cell));
        } else if (S.sessionView) {
            const _tc = trackColor(k);
            const _isMuted = S.trackMuted[k];
            const _isSoloed = S.trackSoloed[k];
            if (_isSoloed) {
                ledVal = (Math.floor(S.clockMs / 220) % 2) ? _tc : LED_OFF;
            } else if (_isMuted) {
                ledVal = LED_OFF;
            } else {
                ledVal = _tc;
            }
            /* The strip's automation, on the ring as on a bank card's (Josh,
             * 2026-09-05: parity "including the delete/mute led rings"): an
             * ACTIVE lane blinks the ring at the 440 ms law; an inactive one
             * shows the plain colour, exactly like the kit-page banks. The
             * mute / solo colours above still apply where no lane exists.
             * Map lookups only — sessStripTargets and automationStateFor read
             * no host state. Computed once per frame across the eight strips. */
            if (k === 0) {
                const _m = SESS_KNOB_MODES[S.sessKnobMode];
                S._sessRingAuto = _m ? _m.key : null;
            }
            if (S._sessRingAuto && !_isMuted) {
                const _tgs = sessStripTargets(S, k, S._sessRingAuto);
                const _st = _tgs.length ? automationStateFor(k, effectiveClip(k), _tgs[0].target) : null;
                if (_st && _st.active && (Math.floor(S.clockMs / 440) % 2)) ledVal = LED_OFF;
            }
        } else if (S.trackPadMode[S.activeTrack] === PAD_MODE_DRUM && S.activeBank === 5) {
            /* Repeat Groove: lit when step k has non-default vel scale or nudge */
            const lane = S.activeDrumLane[S.activeTrack];
            const isDirty = (S.drumRepeatVelScale[S.activeTrack][lane][k] !== 100) ||
                            (S.drumRepeatNudge[S.activeTrack][lane][k] !== 0);
            ledVal = isDirty ? White : LED_OFF;
        } else if (CONDUCT_LED_BANKS.indexOf(S.activeBank) >= 0) {
            /* ⭑ CONDUCT: knob k IS track k (Josh, 2026-09-19). These three banks
             * set Responder / Octave / When per TRACK, so the ring says WHICH
             * TRACK — the same colours the session view's eight strips use, and
             * the same thing the pads under them say. The param banks' 4-white /
             * 4-amber split would cut the eight tracks into two arbitrary halves.
             * ⚠ Every track is lit, including one with the feature off: the ring
             * is an address here, not a value. */
            ledVal = trackColor(k);
        } else if (_scrRing) {
            /* A full-screen editor's own knobs (the AUDIO editor, WAVE): the
             * kit-page rule over the cells it draws — dark where a knob does
             * nothing there. */
            ledVal = knobRingColor(k, ringNormOfCell(_scrRing[k]));
        } else if (miActive()) {
            /* The MIDI browser: its card's cells, dark on a knob that does
             * nothing there (Josh, 2026-09-30) — the kit-page rule below. */
            if (k === 0) S._ringCells = miRingCells();
            const cell = S._ringCells ? S._ringCells[k] : null;
            ledVal = knobRingColor(k, ringNormOfCell(cell));
        } else if (ringCellsFor(S.activeBank)) {
            /* The kit-page banks (STEP, SOUND + CONFIG, MACROS): the ring
             * rides the SAME cell the page draws — same ramps as the param
             * banks below — and an ACTIVE automation blinks it (Josh,
             * 2026-09-03: "the knob rings on the new banks need the same
             * treatment as the others"). Computed once per frame. */
            if (k === 0) S._ringCells = ringCellsFor(S.activeBank);
            const cell = S._ringCells ? S._ringCells[k] : null;
            const nv = ringNormOfCell(cell);
            ledVal = knobRingColor(k, nv);
            if (cell && cell.auto === 'auto' && (Math.floor(S.clockMs / 440) % 2)) ledVal = LED_OFF;
        } else if (PARAM_LED_BANKS.indexOf(S.activeBank) >= 0) {
            /* ⭑ THE RING RIDES THE VALUE (2026-08-29, ported from upstream's
             * param-pages knob grid — see ui_knob_leds.mjs for the ramps and
             * for why they are ordered by luminance rather than by name).
             * Knobs 1-4 white, 5-8 amber, and a BOUND knob is never dark:
             * colour 0 means "nothing here to turn".
             *
             * ⚠ This REPLACES a binary White-if-changed-from-default rule,
             * which lit a freshly-opened bank at zero knobs and never said
             * where anything sat. Output only — no input path reads it.
             *
             * ⚠ There is no "restore on leaving the bank" to write here: this
             * loop recomputes all eight rings every frame from whatever bank is
             * active, so leaving a param bank repaints them by construction.
             * The shim-side restore edge (`shadow_restore_knob_leds`) exists for
             * the OTHER direction — handing the surface back to Move on exit —
             * and davebox owns the surface for its whole lifetime. */
            let pm = knobMetaFor(S.activeBank, k, S.trackPadMode[S.activeTrack] === PAD_MODE_DRUM);
            /* LIVE ARP's Oct is Step on an Audio track, ±15 (ui_render) */
            if (S.activeBank === 5 && k === 2 && isSampledTrack(S.activeTrack)) pm = Object.assign({}, pm, { min: -15, max: 15 });
            ledVal = knobRingColor(
                k, knobRingNorm(pm, S.bankParams[S.activeTrack][S.activeBank][k]));
            /* A knob on the seq: list with automation in this clip: under Mute
             * or Delete the ring says the STATE (red active / white muted /
             * unlit none), as on every other page; otherwise an ACTIVE one
             * blinks (2026-09-03). */
            const _tg = seqAutoTargetForKnob(S.activeTrack, S.activeBank, k, knobAltOn(k));
            const _st = _tg ? automationStateFor(S.activeTrack, effectiveClip(S.activeTrack), _tg) : null;
            if (S.muteHeld || S.deleteHeld) ledVal = _st ? (_st.active ? Red : White) : LED_OFF;
            else if (_st && _st.active && (Math.floor(S.clockMs / 440) % 2)) ledVal = LED_OFF;
        }
        if (S._forceKnobReemit) setButtonLED(71 + k, ledVal, true);
        else cachedSetButtonLED(71 + k, ledVal);
    }
    if (S._forceKnobReemit) S._forceKnobReemit = false;  /* one-shot: consumed on the post-co-run-exit repaint */
    /* (Removed: a Shift-held knob-flash that advertised Shift-modified knob
     * functions. Those moved to jog-click alt-mode — _onCC_knobs no longer reads
     * S.shiftHeld at all — so the flash promised a gesture that does nothing. The
     * down-arrow header indicator already signals alt-param availability.) */

    /* (Removed 2026-10-08: the Shift overlay that lit the bottom row in track
     * colours. It advertised Shift + bottom-row pad as a track switch, and that
     * gesture is retired — the bank map's track pads do it.) */

    /* Hold-save double-blink: override step button LEDs in any view */
    if (stepSaveFlashLive()) {
        /* GREEN, not white (Josh: "a more readable colour for state saves —
         * suggests GREEN"). White is also what the snapshot layer paints a slot
         * it HAS something in, so a white confirmation over a white row said
         * nothing; green is unambiguous on all three step-slot surfaces.
         * ⭑ BOTH halves are painted, so the off phase is DARK rather than
         * whatever the screen happens to hold — that is what makes it read as
         * two blinks everywhere instead of only where the row is already dark. */
        const c = stepSaveFlashOn() ? Green : LED_OFF;
        for (let i = 0; i < 16; i++) setLED(16 + i, c);
    }
}

/* Music-synced flash at an arbitrary master-tick rate. */
export function flashAtRate(rateTicks) {
    if (rateTicks <= 0) return false;
    return (Math.floor(S.masterPos / rateTicks) & 1) === 1;
}


/* Pack a SysEx byte array into 4-byte USB-MIDI SysEx packets for move_midi_internal_send. */
function _sysexPkts(bytes) {
    const out = [];
    for (let i = 0; i < bytes.length; i += 3) {
        const rem = bytes.length - i;
        const cin = rem >= 3 ? (rem === 3 ? 0x07 : 0x04) : (rem === 2 ? 0x06 : 0x05);
        out.push(cin, bytes[i], rem > 1 ? bytes[i + 1] : 0, rem > 2 ? bytes[i + 2] : 0);
    }
    return out;
}

/* Pre-packed reapply SysEx: [F0 00 21 1D 01 01 05 F7] */
const _CC_REAPPLY_PKT = _sysexPkts([0xF0, 0x00, 0x21, 0x1D, 0x01, 0x01, 0x05, 0xF7]);

/* Set palette entry idx to RGB (0-255 each), then call reapplyPalette to push to LEDs. */
export function setPaletteEntryRGB(idx, r, g, b) {
    move_midi_internal_send(_sysexPkts([
        0xF0, 0x00, 0x21, 0x1D, 0x01, 0x01, 0x03,
        idx & 0x7F,
        r & 0x7F, r >> 7,
        g & 0x7F, g >> 7,
        b & 0x7F, b >> 7,
        0, 0,   /* white channel = 0 */
        0xF7
    ]));
}

export function reapplyPalette() { move_midi_internal_send(_CC_REAPPLY_PKT); }

export function buildLedInitQueue() {
    const q = [];
    for (let n = 68; n <= 99; n++) q.push({ kind: 'note', id: n });
    for (let n = 16; n <= 31; n++) q.push({ kind: 'note', id: n });
    for (let c = 16; c <= 31; c++) q.push({ kind: 'cc', id: c });
    for (let c = 40; c <= 43; c++) q.push({ kind: 'cc', id: c });
    for (const c of [49, 50, 51, 52, 54, 55, 56, 58, 60, 62, 63])
        q.push({ kind: 'cc', id: c });
    for (let c = 71; c <= 78; c++) q.push({ kind: 'cc', id: c });
    for (const c of [85, 86, 88, 118, 119]) q.push({ kind: 'cc', id: c });
    return q;
}

export function drainLedInit() {
    const end = Math.min(S.ledInitIndex + LEDS_PER_FRAME, S.ledInitQueue.length);
    for (let i = S.ledInitIndex; i < end; i++) {
        const led = S.ledInitQueue[i];
        if (led.kind === 'cc') setButtonLED(led.id, LED_OFF);
        else setLED(led.id, LED_OFF);
    }
    S.ledInitIndex = end;
    if (S.ledInitIndex >= S.ledInitQueue.length) {
        S.ledInitComplete = true;
        /* Custom scratch palette entry for the Loop button's ambient LED —
         * Loop's LED renders palette colors brighter than peers (Delete/Copy
         * idx 16 = dim grey; same idx 16 is invisible on Loop, and 124/DarkGrey
         * on Loop reads as fully bright). Push a low-RGB entry before
         * reapplyPalette so the LED hardware picks up index 60 on the refresh. */
        setPaletteEntryRGB(60, 32, 32, 32);
        reapplyPalette();
    }
}

/* Pad → modifier bit index. R1=bits 0-7 (pitch), R2=bits 8-15 (vel/gate), R3=bits 16-23 (wild). */
export const PERF_MOD_PAD_MAP = Object.freeze({
    76: 0,  /* Oct↑    */ 77: 1,  /* Oct↓    */ 78: 2,  /* Sc↑     */ 79: 3,  /* Sc↓     */
    80: 4,  /* 5th     */ 81: 5,  /* Triton  */ 82: 6,  /* Drift   */ 83: 7,  /* Storm   */
    84: 8,  /* Soft    */ 85: 9,  /* Hard    */ 86: 10, /* Cresc   */ 87: 11, /* Pulse   */
    88: 12, /* Sdchn   */ 89: 13, /* Stac    */ 90: 14, /* Lgto    */ 91: 15, /* RmpG    */
    92: 16, /* ½time   */ 93: 17, /* 3Skip   */ 94: 18, /* Phnm    */ 95: 19, /* Sprs    */
    96: 20, /* Gltch   */ 97: 21, /* Stggr   */ 98: 22, /* Shfl    */ 99: 23, /* Back    */
});

/* Draw the full 4-row pad grid for Performance Mode.
 * R0 (68-75): rate pads 1-6 (pulse at capture rate), triplet toggle, latch.
 * R1 (76-83): PITCH modifier pads (HotMagenta family).
 * R2 (84-91): VEL/GATE modifier pads (VividYellow family).
 * R3 (92-99): WILD modifier pads (Cyan family).
 * Also clears step buttons (16-31) — not used in Perf Mode. */
export function updatePerfModeLEDs() {
    if (!S.ledInitComplete) return;
    const activeMods = S.perfModsToggled | S.perfModsHeld;
    /* Step buttons: preset slots. */
    for (let i = 0; i < 16; i++) {
        if (i === S.perfRecalledSlot)         setLED(16 + i, White);
        else if (S.perfSnapshots[i] !== 0)    setLED(16 + i, PurpleBlue);
        else                                setLED(16 + i, LightGrey);
    }

    /* R0 (68-75): rate pads 0-4 (1/32..1/2), hold (5), sync (6), latch (7).
     * Static colors only — no flashing. */
    for (let i = 0; i < 5; i++) {
        const rateActive = S.perfStickyLengths.has(i) ||
                           S.perfStack.some(function(e) { return e.idx === i; });
        setLED(68 + i, rateActive ? White : DarkGrey);
    }
    /* Hold pad (73): bright Red when engaged, dim Red when off. */
    setLED(73, S.perfHoldPadHeld ? Red : DeepRed);
    /* Sync (pad 74): bright Green when on, dim Green when off. */
    setLED(74, S.perfSync ? Green : DeepGreen);
    /* Latch (pad 75): track-3 bright/dim pair (BrightGreen / DarkOlive). */
    setLED(75, S.perfLatchMode ? TRACK_COLORS[2] : TRACK_DIM_COLORS[2]);

    /* R1 (76-83): PITCH mods — active = White, inactive = dim Magenta */
    for (let i = 0; i < 8; i++) {
        const note = 76 + i;
        const modIdx = PERF_MOD_PAD_MAP[note];
        if (modIdx !== undefined)
            setLED(note, (activeMods >> modIdx) & 1 ? White : DeepMagenta);
        else
            setLED(note, LED_OFF);
    }

    /* R2 (84-91): VEL/GATE mods — active = White, inactive = dim Yellow */
    for (let i = 0; i < 8; i++) {
        const note = 84 + i;
        const modIdx = PERF_MOD_PAD_MAP[note];
        if (modIdx !== undefined)
            setLED(note, (activeMods >> modIdx) & 1 ? White : Mustard);
        else
            setLED(note, LED_OFF);
    }

    /* R3 (92-99): WILD mods — active = White, inactive = dim Blue */
    for (let i = 0; i < 8; i++) {
        const note = 92 + i;
        const modIdx = PERF_MOD_PAD_MAP[note];
        if (modIdx !== undefined)
            setLED(note, (activeMods >> modIdx) & 1 ? White : DarkBlue);
        else
            setLED(note, LED_OFF);
    }
}

export function forceRedraw() {
    S.screenDirty = true;
    if (!S.ledInitComplete) return;
    if (S.sessionView) {
        updateSessionLEDs();
        if (S.loopHeld || S.perfViewLocked) updatePerfModeLEDs();
        else { updateSceneMapLEDs(); for (let i = 0; i < 16; i++) setLED(16 + i, LED_OFF); }
    } else {
        updateStepLEDs();
    }
    updateTrackLEDs();
}

/* The one PAGE alt: drum RPT GROOVE (5), Velocity/Nudge (S.altMode) — the
 * jog's pages since 2026-11-20, as Arp Steps on SEQ ARP / LIVE ARP are
 * (arpPageJog); the single-knob alts flip one knob (KNOB_ALTS, S.knobAlt). */
export function bankHasAltParams(t, bank) {
    return S.trackPadMode[t] === PAD_MODE_DRUM && bank === 5;
}

/* Returns true when the current bank's alt indicator should flash. For melodic
 * SEQ ARP / ARP IN this is the Arp Steps overlay flag; for every other alt-param
 * bank it is altMode. */
export function altIndicatorActive(t, bank) {
    if (S.trackPadMode[t] !== PAD_MODE_DRUM && (bank === 4 || bank === 5)) {
        return S.stepIntervalMode;
    }
    return S.altMode;
}

/* Synchronously zero every LED that SEQ8 owns — call before host_hide_module(). */
export function clearAllLEDs() {
    let n, c;
    for (n = 68; n <= 99; n++) setLED(n, LED_OFF);
    for (n = 16; n <= 31; n++) setLED(n, LED_OFF);
    for (c = 16; c <= 31; c++) setButtonLED(c, LED_OFF);
    for (c = 40; c <= 43; c++) setButtonLED(c, LED_OFF);
    for (const cc of [49, 50, 51, 52, 54, 55, 56, 58, 60, 62, 63])
        setButtonLED(cc, LED_OFF);
    for (c = 71; c <= 78; c++) setButtonLED(c, LED_OFF);
    for (const cc of [85, 86, 88, 118, 119]) setButtonLED(cc, LED_OFF);
}

export function installFlagsWrap() {
    if (globalThis.shadow_get_ui_flags._seq8) {
        globalThis.shadow_get_ui_flags._active = true;
        return;
    }
    const orig = globalThis.shadow_get_ui_flags;
    const wrap = function () {
        const f = orig();
        const hit = f & SEQ8_NAV_FLAGS;
        if (hit && wrap._active) {
            S.ledInitComplete = false;
            invalidateLEDCache();
            clearAllLEDs();
            shadow_clear_ui_flags(hit);
            return f & ~SEQ8_NAV_FLAGS;
        }
        return f;
    };
    wrap._seq8   = true;
    wrap._orig   = orig;
    wrap._active = true;
    globalThis.shadow_get_ui_flags = wrap;
}

export function removeFlagsWrap() {
    const cur = globalThis.shadow_get_ui_flags;
    if (typeof cur === 'function' && cur._seq8) {
        cur._active = false;
        globalThis.shadow_get_ui_flags = cur._orig;
    }
}

/* Send current combined modifier bitmask to DSP. */
export function sendPerfMods() {
    host_module_set_param('perf_mods', String(S.perfModsToggled | S.perfModsHeld));
}
