/* ui_constants.mjs
 * Hardware constants, LED palette, reference data, and stateless utilities.
 * No mutable state. Imported by ui.js.
 * Platform colors imported here for TRACK_COLORS; ui.js imports them separately
 * for direct LED use — ES modules deduplicate across both imports.
 */

import {
    Red, PureBlue as Blue, Green, DarkBlue, Mustard, DeepGreen,
    BrightGreen, BrightPink, AzureBlue as RoyalBlue, DarkOlive, DeepWine
} from '/data/UserData/schwung/shared/constants.mjs';

/* ------------------------------------------------------------------ */
/* Hardware CC / note constants                                         */
/* ------------------------------------------------------------------ */

/* CC 50 = Note/Session toggle (three-bar button left of track buttons). */
export const MoveNoteSession     = 50;
export const MoveUndo            = 56;  /* Undo button (CC); Shift+Undo = redo */
export const MoveLoop            = 58;
export const MoveCopy            = 60;  /* Copy modifier button (CC) */
export const MoveMainTouch       = 9;   /* jog wheel capacitive touch */
export const MoveRec             = 86;  /* Record button + LED (CC) */
export const MoveCapture         = 52;  /* Capture button (CC) */
export const MoveSample          = 118; /* Sample button (CC); same hardware CC as MoveRecord */
export const MoveMainButton      = 3;   /* jog wheel click (CC, fires as 0xB0 d1=3) */
export const MoveMainKnob        = 14;  /* jog wheel rotate (CC) */

export const LED_OFF             = 0;
export const LED_STEP_ACTIVE     = 36;
export const LED_STEP_CURSOR     = 127;
export const SCENE_BTN_FLASH_MS = 425;
export const LEDS_PER_FRAME      = 8;

/* LED ANIMATION CHANNELS — the status byte's low nibble, read by Move's LED
 * controller the way Push 2 reads it (src/shared/input_filter.mjs has the
 * full note). 0 = set at once. 1-5 = FADE from what the LED shows to the new
 * colour, then stop; 6-10 = PULSE between the two; 11-15 = BLINK between
 * them; within each group the five speeds are a 24th, 16th, 8th, quarter and
 * half note of the clock the controller last received (ui_led_clock.mjs
 * sends dAVEBOx's). Pass one as the `anim` argument of setLED / setButtonLED.
 * ⚠ Which group fades once and which repeats is Push 2's table; Move's own
 * firmware writes a playing clip on channel 9 and a queued clip on channel 14.
 * ⚠ Pads NEVER animate: a pad's colour changes at once on note on and note off
 * (Josh, 2026-10-24 — Move's own pads do the same). The step-button ICONS
 * (CC 16-31) never animate either (Josh, 2026-10-25): plain channel 0 only.
 * The animations are for the states dAVEBOx blinks in software today, so
 * they blink as smoothly as Move's. */
export const LED_ANIM_NONE   = 0;
export const LED_FADE_24TH = 1, LED_FADE_16TH = 2, LED_FADE_8TH = 3, LED_FADE_4TH = 4, LED_FADE_HALF = 5;
export const LED_PULSE_24TH = 6, LED_PULSE_16TH = 7, LED_PULSE_8TH = 8, LED_PULSE_4TH = 9, LED_PULSE_HALF = 10;
export const LED_BLINK_24TH = 11, LED_BLINK_16TH = 12, LED_BLINK_8TH = 13, LED_BLINK_4TH = 14, LED_BLINK_HALF = 15;
export const NUM_TRACKS          = 8;
export const NUM_CLIPS           = 16;
/* Session rows + the Slicer's slot (16) + one hidden row per unique song section. */
export const CLIP_HID0           = 17;
export const CLIP_SLOTS          = 81;
export const DRUM_LANES          = 32;
/* Double-blink on the step LEDs after a slot SAVE. Shared: the save now fires
 * from the press handler (ui_input_pads) for snapshots and mute states, and
 * still from the tick (ui_tick) for perf presets, so a file-local const in
 * either one would be a second declaration waiting to drift. */
export const STEP_SAVE_FLASH_MS  = 425;
export const DRUM_BASE_NOTE      = 36;
/* The newest DSP state format this build writes: `SEQ8_STATE_V_SONG` in
 * dsp/seq8.c (a project with no song is still written as `SEQ8_STATE_V`, 37).
 * Bump BOTH together. Snapshots store the version they were saved at; a
 * mismatch marks them incompatible (offered for wipe when the Load list opens). */
export const STATE_VERSION       = 38;
/* the formats this build reads (seq8_state.c's gate): 37 added Audio + Slicer,
 * 38 is 37 with a song (a project without one is still written as 37) */
export const STATE_VERSIONS_READ = [36, 37, 38];

/* shim ui_flags bits that must be masked while SEQ8 owns the display. */
export const FLAG_JUMP_TO_OVERTAKE = 0x04;
export const FLAG_JUMP_TO_TOOLS    = 0x80;
export const SEQ8_NAV_FLAGS        = FLAG_JUMP_TO_OVERTAKE | FLAG_JUMP_TO_TOOLS;

export const NUM_STEPS           = 256;  /* steps per clip (DSP array size) */

/* Track colors: bright and dim pairs (Move uses fixed palette indices). */
export const TRACK_COLORS     = [Red,    Blue,      BrightGreen, Green,
                                 BrightPink, RoyalBlue, Mustard,     DeepGreen];
export const TRACK_DIM_COLORS = [66,     DarkBlue,  DarkOlive,   86,
                                 DeepWine, 96,        70,          86];
export const SCENE_LETTERS    = 'ABCDEFGHIJKLMNOP';
/* A clip slot's name letter: A-P for the Session rows, none for a Slicer's
 * shared slot (16), and S for a song region's clip (the hidden rows from 17),
 * which has no Session letter — SCENE_LETTERS[c] read "undefined" there. */
export function clipLetter(c) {
    c = c | 0;
    return c < 16 ? SCENE_LETTERS[c] : c === 16 ? '' : 'S';
}

/* Move pad rows (bottom-to-top): 68-75 · 76-83 · 84-91 · 92-99 */
export const TRACK_PAD_BASE   = 68;
export const TOP_PAD_BASE     = 92;   /* top row — Shift+top-row = bank select */

/* Per-clip ticks-per-step values: 1/32 · 1/16 · 1/8 · 1/4 · 1/2 · 1bar */
export const TPS_VALUES = [12, 24, 48, 96, 192, 384];

/* ------------------------------------------------------------------ */
/* Parameter bank format helpers                                        */
/* ------------------------------------------------------------------ */

export const NOTE_KEYS = ['C','C#','D','D#','E','F','F#','G','G#','A','A#','B'];
export const SCALE_NAMES = [
    'Major', 'Minor', 'Dorian', 'Phrygian', 'Lydian', 'Mixolydian',
    'Locrian', 'Harmonic Minor', 'Melodic Minor',
    'Pentatonic Major', 'Pentatonic Minor', 'Blues', 'Whole Tone', 'Diminished'
];
export const SCALE_DISPLAY = [
    'Major', 'Minor', 'Dori.', 'Phryg', 'Lyd.',  'Mixo',
    'Locr.', 'HMin',  'MMin',  'PMaj',  'PMin',
    'Blues', 'Whole', 'Dim.'
];
export const DELAY_LABELS = ['1/64','1/64d','1/32','1/16t','1/32d','1/16','1/8t','1/16d','1/8','1/4t','1/8d','1/4','1/4d','1/2','1/2d','1/1','1/1d'];

export function fmtSign(v)    { return (v >= 0 ? '+' : '') + v; }
export function fmtStretch(exp) {
    if (exp === 0) return '1x';
    if (exp > 0)   return 'x' + (1 << exp);
    return '/' + (1 << (-exp));
}
/* NOTE FX K5 "Len" — 9-state pre-gate length param. Mode 0 is `--`
 * passthrough; 1..8 are fixed step multiples. Destructive legato lives
 * on CLIP K8 as a separate one-shot action knob (fmtLgto). */
export const LEN_LABELS = ['--', '.25', '.50', '.75', '1', '2', '4', '8', '16'];
export function fmtLen(v) { return LEN_LABELS[(v | 0)] || '--'; }
/* CLIP K8 / DRUM LANE K8 "Lgto" — destructive one-shot action. The value
 * cell shows "->" indicating right-turn opens the confirm dialog. */
export function fmtLgto() { return '->'; }
/* Legato's knob on the CLIP / DRUM LANE bank (K4), a trigger (ui_trigger). */
export const LGTO_KNOB = 3;
/* CLIP K6 / DRUM LANE K6 / ALL LANES K5 "Crop" — a trigger like Legato: the
 * loop window becomes the whole clip (moved to step 1, the rest removed). */
export function fmtCrop() { return '->'; }
export const CROP_KNOB = 5;             /* CLIP / DRUM LANE bank (K6) */
/* CLIP K8 / DRUM LANE K8 "Imprt" — a trigger that opens Import MIDI (Josh,
 * 2026-09-29: it took Seq Follow's knob, which moved to Left/Right + Play). */
export function fmtImport() { return '->'; }
export const IMPORT_KNOB = 7;
export const ALL_LANES_CROP_KNOB = 4;   /* ALL LANES bank (K5) */
/* The notice when Shift / Nudge / Stretch x2 are refused because the loop
 * does not start at step 1 (LOOP STARTS AFTER STEP 1 / CROP FIRST). */
export const LOOP_NOT_AT_1_MS = 1200;
export function fmtRes(v)    { return ['1/32','1/16','1/8','1/4','1/2','1bar'][v] || '1/16'; }
export function fmtPct(v)    { return v + '%'; }
export function fmtNote(v)   { return NOTE_KEYS[((v | 0) % 12 + 12) % 12]; }
export function fmtPages(v)  { return v + 'pg'; }
export function fmtDly(v)      { return DELAY_LABELS[v] || '---'; }
export function fmtBool(v)     { return v ? 'ON' : 'OFF'; }
export function fmtPitchRnd(v) { return v === 0 ? 'OFF' : String(v); }
const GATE_LABELS = ['Off','1/64','1/32','1/16t','1/16','1/8t','1/8','1/4t','1/4','1/2','1bar'];
export function fmtGateMod(v) { return GATE_LABELS[v] || 'Off'; }
export function fmtRoute(v)  { return v === 2 ? 'Ext' : v === 1 ? 'Move' : 'Swng'; }
/* ---- Instrument selector (a track owns its instrument) ----
 *
 * ONE row for a track's whole destination. It replaced `Channel`, `Slot` and
 * `Route`; as of 2026-08-11 it also absorbs `MIDI to`, which was briefly a
 * second conditional row. Josh: "can we just put all midi routes in the main
 * instrument param". Yes — and it removes a class of bug with it, because a
 * conditional row only appears when the menu list is REBUILT (on open), so
 * switching to MIDI did not reveal its channel row until you reopened the menu.
 * A row that cannot appear late cannot be missed.
 *
 *   0-3    Move 1-4     ROUTE_MOVE, channel 1-4 (Move addresses its four
 *                       instruments BY CHANNEL, so the channel IS the choice)
 *   4      Schwung      ROUTE_SCHWUNG, this track's own chain
 *   10-25  MIDI Ch 1-16 ROUTE_EXTERNAL out USB-A on that channel
 *   30-37  Track 1-8    ROUTE_EXTERNAL playing that track's instrument
 *
 * The gaps between the bands are deliberate: they leave room to extend one
 * without renumbering the others, and a stray value lands in a gap (and formats
 * as unknown) rather than silently meaning something else.
 *
 * ⚠ `S.trackChannel` is 1-BASED (the DSP stores it 0-based). */
export const INSTR_MOVE_MAX   = 3;      /* 0..3 = Move 1..4 */
export const INSTR_SCHWUNG    = 4;
export const INSTR_MIDI_CH    = 10;     /* +0..15 = MIDI Ch 1..16 */
export const INSTR_TRACK      = 30;     /* +0..7  = Track 1..8   */
/* NONE (Josh, 2026-09-05: "add none option for instrument selection"): a track
 * with NO instrument — the pattern still plays, nothing is emitted, the chain
 * slot is parked. Outside every band, and NOT the unseeded `--`: a track the
 * user emptied and a track not yet read must never look the same. */
export const INSTR_NONE       = 40;
/* CONDUCTOR (Josh, 2026-09-19): "conductor isn't like the other types. it
 * completely changes how the track behaves. [it] should go into the instrument
 * picker. keys/drum should stay as types bc they only change the sequencer
 * paradigm of the track, not where the sequencer data is sent."
 *
 * ⭐ SO THE SPLIT IS: this picker answers what a track IS and where its notes
 * go; the `Mode` row answers how its sequencer behaves, and keeps two values.
 *
 * ⚠⚠ IT IS NOT A ROUTE. A Conductor is a PAD MODE (`PAD_MODE_CONDUCT`), which
 * is what the DSP persists and reconciles; the DSP's `t<N>_pad_mode` setter
 * CLAMPS to 0..1, so this value must never reach applyTrackConfig('pad_mode').
 * It goes through requestTrackModeChange, which owns the conversion and its
 * confirm. A Conductor's ROUTE is left exactly where it was — parked, the way
 * None parks channel/midi_to — so picking a real instrument later finds it. */
export const INSTR_CONDUCT    = 50;
/* AUDIO (Josh, 2026-10-27: "audio should be an instrument rather than type" ·
 * "it shouldn't have a track type. just like conductor doesn't"). Like the
 * Conductor it is a PAD MODE (PAD_MODE_AUDIO), reached by a conversion
 * (requestTrackModeChange), never a route write: the track keeps its own
 * Schwung slot, which plays the clips' samples through its FX. */
export const INSTR_AUDIO      = 60;
/* SLICER (Josh, 2026-11-02: "two instruments "audio" and "slicer""): one
 * sample and its chops for the whole track (PAD_MODE_SLICER), reached the
 * same way. */
export const INSTR_SLICER     = 61;
/* The label on the row that opens the picker. A CONSTANT because it is not just
 * a caption: four places test the string to recognise this picker, and a rename
 * that missed one left a silently dead branch. */
export const INSTR_ROW_LABEL  = 'Instmt/Dest';
/* The octave a melodic track's pads start on (S.trackOctave; ±4 around 0).
 * +1 since 2026-09-24 (Josh). A saved project keeps its own octaves; this is
 * what a new, cleared or never-saved project starts from. */
export const DEFAULT_TRACK_OCTAVE = 1;
export const ROUTE_NONE       = 3;      /* LEGACY: a project saved with a None track (DSP `t<N>_route` = 'none'); migrated on load (migrateNoneRoutes) — nothing sets it now */

export function fmtInstr(v) {
    v = v | 0;
    if (v === INSTR_SCHWUNG) return 'Schwung';
    if (v === INSTR_NONE)    return 'None';
    /* ⚠ Before the band checks below: 50 would fall into the `>= INSTR_TRACK`
     * range test and format as '?'. */
    if (v === INSTR_CONDUCT) return 'Conductor';
    if (v === INSTR_AUDIO)   return 'Audio';
    if (v === INSTR_SLICER)  return 'Slicer';
    /* Each band is bounded at BOTH ends. An open-ended `>=` would format a
     * stray value as a plausible destination that does not exist ("MIDI Ch 17"),
     * which is worse than showing it is wrong. */
    if (v >= INSTR_TRACK)   return v <= INSTR_TRACK + 7
                                   ? 'Track ' + (v - INSTR_TRACK + 1) : '?';
    if (v >= INSTR_MIDI_CH) return v <= INSTR_MIDI_CH + 15
                                   ? 'MIDI Ch ' + (v - INSTR_MIDI_CH + 1) : '?';
    if (v >= 0 && v <= INSTR_MOVE_MAX) return 'Move ' + (v + 1);
    return '?';
}

/* The values THIS track may pick. Move 1-4 and Schwung always; every MIDI
 * channel; and every OTHER track that has an instrument to play.
 *
 * A MIDI track may only target a Move or Schwung track — pointing at another
 * MIDI track is rejected, not followed, which makes routing cycles
 * unrepresentable rather than something to detect (spec decision 2). Itself is
 * excluded for the same reason: "play my own instrument" is what the Move and
 * Schwung entries say.
 *
 * `routes` is S.trackRoute; `self` is the 0-based track being edited;
 * `native` (S.nativeMode) leaves the Move instruments out: there are none. */
export function instrOptions(routes, self, native) {
    const out = native ? [INSTR_SCHWUNG] : [0, 1, 2, 3, INSTR_SCHWUNG];
    for (let ch = 0; ch < 16; ch++) out.push(INSTR_MIDI_CH + ch);
    for (let t = 0; t < routes.length; t++) {
        if (t === self) continue;
        if (routes[t] !== 0 && routes[t] !== 1) continue;   /* Schwung or Move only */
        out.push(INSTR_TRACK + t);
    }
    return out;
}

/* The Instrument PICKER's rows (Josh, 2026-09-04): Move 1-4 | every Schwung
 * generator by name | MIDI Ch 1-16 | the tracks this track may follow, each
 * group behind a divider. A generator row carries its module (`gen`), the
 * others their INSTR value (`v`). The track rule is instrOptions' — a MIDI
 * track may not follow a MIDI track, and never itself — so cycles stay
 * unrepresentable here too. */
/* ── ONE dAVEBOx TRACK PER MOVE INSTRUMENT (Josh, 2026-09-13) ──────────────
 * "we should never allow a track to address a move track that's already
 * addressed." A Move instrument's bus is the track's mixer position and its
 * FX rack; two tracks on one bus would share a fader and a reverb, and a
 * snapshot, LFO or SnapMorph on either would move the other's sound. So a
 * Move instrument has at most one OWNER: the track routed to Move on its
 * channel. (A MIDI track FOLLOWING that track still plays it — through the
 * owner, whose bus it is.) `m` is 0-based (Move 1 = 0); returns the owning
 * track index, or -1. */
export function moveInstrOwner(routes, channels, m, self) {
    for (let t = 0; t < routes.length; t++) {
        if (t === self) continue;
        if ((routes[t] | 0) === 1 && ((channels[t] | 0) === m + 1)) return t;
    }
    return -1;
}
/* Every Move instrument addressed by MORE than one track — what a project made
 * before the rule (or by hand) can still contain. Reported, never repaired:
 * a silent re-route on load is a session to diagnose. [[m, [tracks…]], …] */
export function moveInstrDuplicates(routes, channels) {
    const out = [];
    for (let m = 0; m <= INSTR_MOVE_MAX; m++) {
        const owners = [];
        for (let t = 0; t < routes.length; t++)
            if ((routes[t] | 0) === 1 && ((channels[t] | 0) === m + 1)) owners.push(t);
        if (owners.length > 1) out.push([m, owners]);
    }
    return out;
}

export function instrPickerRows(routes, self, gens, channels, native) {
    const rows = [];
    /* None first (Josh, 2026-09-05), behind its own divider. */
    rows.push({ v: INSTR_NONE, label: fmtInstr(INSTR_NONE) });
    rows.push({ divider: true });
    /* A Move instrument another track already owns is shown, with its owner,
     * as information the cursor steps over — not offered (see moveInstrOwner). */
    for (let m = 0; !native && m <= INSTR_MOVE_MAX; m++) {
        const owner = channels ? moveInstrOwner(routes, channels, m, self) : -1;
        if (owner >= 0) rows.push({ v: m, label: fmtInstr(m), taken: owner });
        else rows.push({ v: m, label: fmtInstr(m) });
    }
    /* ⭐ CONDUCTOR sits between the Move instruments and the generators — Josh,
     * 2026-09-19: "after move, before schwung modules". Its own group: it is not
     * a destination like the rows above it, nor a module like the ones below. */
    if (!native) rows.push({ divider: true });   /* no Move group: None's own rule is enough */
    rows.push({ v: INSTR_CONDUCT, label: fmtInstr(INSTR_CONDUCT) });
    rows.push({ v: INSTR_AUDIO, label: fmtInstr(INSTR_AUDIO) });
    rows.push({ v: INSTR_SLICER, label: fmtInstr(INSTR_SLICER) });
    rows.push({ divider: true });
    for (const g of (gens || [])) rows.push({ gen: g, label: String(g.name || g.id) });
    if (gens && gens.length) rows.push({ divider: true });
    for (let ch = 0; ch < 16; ch++) rows.push({ v: INSTR_MIDI_CH + ch, label: fmtInstr(INSTR_MIDI_CH + ch) });
    const tracks = instrOptions(routes, self).filter(v => v >= INSTR_TRACK);
    if (tracks.length) {
        rows.push({ divider: true });
        for (const v of tracks) rows.push({ v, label: fmtInstr(v) });
    }
    return rows;
}

export function fmtPlain(v)  { return String(v); }
export function fmtNA()      { return '-'; }
export function fmtArpStyle(v) { return ['Off','Up','Dn','U/D','D/U','Cnv','Div','Ord','Rnd','RnO'][v] || 'Off'; }
export function fmtArpRate(v)  { return ['1/32','1/16','1/16t','1/8','1/8t','1/4','1/4t','1/2','1/2t','1bar'][v] || '1/16'; }
export function fmtArpSteps(v) { return ['Off','Mute','Step'][v] || 'Mute'; }
export function fmtArpOct(v)   { if (v === 0) return 'Off'; return (v > 0 ? '+' : '') + v; }
export function fmtVelOverride(v) { return v === 0 ? 'Live' : String(v); }
export function fmtDiq(v) { return ['Off','1/64','1/32','1/16','1/16t','1/8','1/8t','1/4','1/4t'][v|0] || 'Off'; }
/* Playback direction: 0=Forward, 1=Backward, 2=Pingpong-Forward, 3=Pingpong-Backward. */
export function fmtPlayDir(v) { return ['Fwd','Bwd','PPf','PPb'][v|0] || 'Fwd'; }
/* Reverse-style: 0=Step (current note-on-at-start semantics), 1=Audio
 * (note-on at note's end during reverse motion → "tape reversed" feel). */
export function fmtRevStyle(v) { return v ? 'Audio' : 'Step'; }

/* Fixed 4-char left-aligned column for overview display */
export function col4(s) {
    if (s === null || s === undefined) s = '-';
    s = String(s);
    return s.length >= 4 ? s.slice(0, 4) : s + ' '.repeat(4 - s.length);
}

export function col5(s) {
    if (s === null || s === undefined) s = '-';
    s = String(s);
    return s.length >= 5 ? s.slice(0, 5) : s + ' '.repeat(5 - s.length);
}

export function parseActionRaw(raw, def) {
    if (!raw || raw === '1x') return 0;
    const pow2 = [1, 2, 4, 8, 16, 32, 64, 128];
    if (raw[0] === 'x') {
        const n = parseInt(raw.slice(1), 10);
        const idx = pow2.indexOf(n);
        return idx >= 0 ? idx : (def || 0);
    }
    if (raw[0] === '/') {
        const n = parseInt(raw.slice(1), 10);
        const idx = pow2.indexOf(n);
        return idx >= 0 ? -idx : (def || 0);
    }
    return parseInt(raw, 10) | 0;
}

/* ------------------------------------------------------------------ */
/* mcufont 5×5 pixel font (source: fonts/mcufont.h)                    */
/* Each glyph: 5 rows, bits 4-0 MSB-first. Rendered on 6×6 grid.      */
/* ------------------------------------------------------------------ */
export const MCUFONT = {
    'A':[0b01110,0b10001,0b11111,0b10001,0b10001],
    'B':[0b11110,0b10001,0b11110,0b10001,0b11110],
    'C':[0b01111,0b10000,0b10000,0b10000,0b01111],
    'D':[0b11110,0b10001,0b10001,0b10001,0b11110],
    'E':[0b11111,0b10000,0b11100,0b10000,0b11111],
    'F':[0b11111,0b10000,0b11100,0b10000,0b10000],
    'G':[0b01111,0b10000,0b10011,0b10001,0b01111],
    'H':[0b10001,0b10001,0b11111,0b10001,0b10001],
    'I':[0b11111,0b00100,0b00100,0b00100,0b11111],
    'J':[0b11111,0b00010,0b00010,0b10010,0b01100],
    'K':[0b10010,0b10100,0b11000,0b10100,0b10010],
    'L':[0b10000,0b10000,0b10000,0b10000,0b11111],
    'M':[0b11111,0b10101,0b10101,0b10001,0b10001],
    'N':[0b10001,0b11001,0b10101,0b10011,0b10001],
    'O':[0b01110,0b10001,0b10001,0b10001,0b01110],
    'P':[0b11110,0b10001,0b11110,0b10000,0b10000],
    'Q':[0b01110,0b10001,0b10001,0b10010,0b01101],
    'R':[0b11110,0b10001,0b11110,0b10010,0b10001],
    'S':[0b01111,0b10000,0b01110,0b00001,0b11110],
    'T':[0b11111,0b00100,0b00100,0b00100,0b00100],
    'U':[0b10001,0b10001,0b10001,0b10001,0b01110],
    'V':[0b10001,0b10001,0b01010,0b01010,0b00100],
    'W':[0b10001,0b10001,0b10101,0b10101,0b11011],
    'X':[0b10001,0b01010,0b00100,0b01010,0b10001],
    'Y':[0b10001,0b01010,0b00100,0b00100,0b00100],
    'Z':[0b11111,0b00010,0b00100,0b01000,0b11111],
    'a':[0b00000,0b01111,0b10001,0b10001,0b01111],
    'b':[0b10000,0b11110,0b10001,0b10001,0b11110],
    'c':[0b00000,0b01111,0b10000,0b10000,0b01111],
    'd':[0b00001,0b01111,0b10001,0b10001,0b01111],
    'e':[0b00000,0b01110,0b11111,0b10000,0b01111],
    'f':[0b00000,0b01111,0b10000,0b11110,0b10000],
    'g':[0b00000,0b01110,0b11111,0b00001,0b11110],
    'h':[0b10000,0b10000,0b11110,0b10001,0b10001],
    'i':[0b00100,0b00000,0b01100,0b00100,0b01110],
    'j':[0b00010,0b00000,0b00010,0b10010,0b01100],
    'k':[0b10000,0b10000,0b10110,0b11000,0b10110],
    'l':[0b00000,0b10000,0b10000,0b10000,0b01111],
    'm':[0b00000,0b11110,0b10101,0b10101,0b10001],
    'n':[0b00000,0b11110,0b10001,0b10001,0b10001],
    'o':[0b00000,0b01110,0b10001,0b10001,0b01110],
    'p':[0b00000,0b11110,0b10001,0b11110,0b10000],
    'q':[0b00000,0b01111,0b10001,0b01111,0b00001],
    'r':[0b00000,0b01110,0b10000,0b10000,0b10000],
    's':[0b00000,0b01110,0b11000,0b00110,0b11100],
    't':[0b00000,0b11111,0b00100,0b00100,0b00100],
    'u':[0b00000,0b10001,0b10001,0b10001,0b01110],
    'v':[0b00000,0b10001,0b10001,0b01010,0b00100],
    'w':[0b00000,0b10001,0b10101,0b10101,0b01110],
    'x':[0b00000,0b10010,0b01100,0b01100,0b10010],
    'y':[0b00000,0b10010,0b01110,0b00010,0b01100],
    'z':[0b00000,0b11110,0b00100,0b01000,0b11110],
    '0':[0b01110,0b10001,0b10101,0b10001,0b01110],
    '1':[0b01100,0b10100,0b00100,0b00100,0b11111],
    '2':[0b01110,0b10001,0b00110,0b01000,0b11111],
    '3':[0b11111,0b00001,0b01110,0b00001,0b11110],
    '4':[0b10010,0b10010,0b11111,0b00010,0b00010],
    '5':[0b11111,0b10000,0b01110,0b00001,0b11110],
    '6':[0b01110,0b10000,0b11110,0b10001,0b01110],
    '7':[0b11111,0b00010,0b00100,0b01000,0b01000],
    '8':[0b01110,0b10001,0b01110,0b10001,0b01110],
    '9':[0b11111,0b10001,0b11111,0b00001,0b00001],
    '-':[0b00000,0b00000,0b01110,0b00000,0b00000],
    '+':[0b00000,0b00100,0b01110,0b00100,0b00000],
    '.':[0b00000,0b00000,0b00000,0b00000,0b01000],
    ',':[0b00000,0b00000,0b00000,0b00100,0b01000],
    '?':[0b01110,0b10001,0b00110,0b00000,0b00100],
    '!':[0b00100,0b00100,0b00100,0b00000,0b00100],
    ':':[0b00000,0b01000,0b00000,0b01000,0b00000],
    '=':[0b00000,0b01110,0b00000,0b01110,0b00000],
    "'":[0b00100,0b00100,0b00000,0b00000,0b00000],
    '#':[0b01010,0b11111,0b01010,0b11111,0b01010],
    '/':[0b00001,0b00010,0b00100,0b01000,0b10000],
    '(':[0b00110,0b01000,0b01000,0b01000,0b00110],
    ')':[0b01100,0b00010,0b00010,0b00010,0b01100],
    '<':[0b00010,0b00100,0b01000,0b00100,0b00010],
    '>':[0b01000,0b00100,0b00010,0b00100,0b01000],
};

export function pixelPrint(x, y, text, color) {
    for (let ci = 0; ci < text.length; ci++) {
        const g = MCUFONT[text[ci]];
        if (g) {
            for (let row = 0; row < 5; row++) {
                const bits = g[row];
                for (let col = 0; col < 5; col++) {
                    if (bits & (1 << (4 - col)))
                        set_pixel(x + ci * 6 + col, y + row, color);
                }
            }
        }
    }
}

export function pixelPrintC(cx, y, text, color) {
    pixelPrint(cx - Math.floor((text.length * 6 - 1) / 2), y, text, color);
}

/* ------------------------------------------------------------------ */
/* Bank parameter factory & definitions                                 */
/* ------------------------------------------------------------------ */

function p(abbrev, full, dspKey, scope, min, max, def, fmt, sens, actionSuffix, lock, step) {
    return { abbrev, full, dspKey, scope, min, max, def, fmt,
             sens: sens || 1,
             actionSuffix: actionSuffix || '_pos',
             lock: lock || false,
             step: step || 1 };
}
const _X   = p(null, null, null, 'stub', 0,   0,  0, fmtNA);
const _XQ  = p(null, null, null, 'stub', 0, 100, -1, fmtNA);  /* bank 7 Qnt: def=-1 = unset */
const _XR  = p(null, null, null, 'stub', 0,   0, -1, fmtNA);  /* bank 7 Res/Dir: def=-1 = unset */
/* ⭑⭑ STUB ≠ ABSENT. A `'stub'` entry only tells the GENERIC handler to keep its
 * hands off; the knob may still be fully wired by its own code. Bank 7 is
 * almost entirely that — "custom handling" on five of eight knobs — while bank
 * 0's K6 really is nothing at all. Nothing in the entry distinguished the two,
 * so anything reading the table to decide whether a knob EXISTS got bank 7
 * wrong. `custom` marks the live ones. Currently read by the knob-ring rule
 * (`knobRingNorm`); a dark ring is a promise that turning it does nothing, and
 * that promise was false five times over. */
const _mkCustom = (base) => Object.assign({}, base, { custom: true });
const _C   = _mkCustom(_X);
const _CQ  = _mkCustom(_XQ);
const _CR  = _mkCustom(_XR);

export const BANKS = [
    /* 0 — CLIP (pad 92) — K1=Res, K2=Stch (Beat Stretch), K3=Shft (Clock
     * Shift, Shift+turn=Nudge), K4=Lgto (trigger: touch + jog click),
     * K5=InQ (custom handling, mirrors drum ALL LANES K6), K6=Crop (trigger:
     * touch + jog click), K7=Dir, K8=Imprt (Import MIDI: touch + jog click). */
    { name: 'CLIP', knobs: [
        p('Res',  'Resolution',      'clip_resolution', 'clip',   0, 5,   1,   fmtRes, 8),
        p('Strch', 'Beat Stretch',    'beat_stretch',    'action', 0, 0,   0,   fmtStretch, 16, '_factor', true),
        p('Shift', 'Clock Shift',     'clock_shift',     'action', 0, 0,   0,   fmtSign,    8),
        p('Lgto', 'Apply Legato',   'lgto_apply',       'action', 0, 0,   0,   fmtLgto,    16, '_factor', true),
        p('InQnt',  'Input Quantize', 'diq',              'track', 0, 8, 0,  fmtDiq, 5),
        p('Crop', 'Crop to Loop',   'crop',             'action', 0, 0,   0,   fmtCrop,    16, '_factor', true),
        p('Dir',  'Playback Dir',   'clip_playback_dir', 'clip',  0, 3,   0,   fmtPlayDir, 8),
        p('Imprt', 'Import MIDI',    'midi_import',      'action', 0, 0,   0,   fmtImport,  16, '_factor', true),
    ]},
    /* 1 — NOTE FX (pad 93). Layout (melodic, K-cells 1..8):
     * K1=Oct, K2=Ofs, K3=Vel, K4=Qnt, K5=Len, K6=>Gate, K7=blocked, K8=Rnd.
     * Custom render branch widens K6 to fit ">Gate" (5 chars); K7 stub
     * blocks the generic handler and LED ring. Len is a fixed pre-gate
     * length multiplier (non-destructive). Destructive legato lives on
     * CLIP K8 / DRUM LANE K8. */
    { name: 'NOTE FX', knobs: [
        p('Oct',  'Octave Shift',    'noteFX_octave',      'track', -4,   4,   0,   fmtSign,     8),
        p('Offst',  'Note Offset',     'noteFX_offset',      'track', -24,  24,  0,   fmtSign,     8),
        p('Vel',  'Velocity Offset', 'noteFX_velocity',    'track', -127, 127, 0,   fmtSign        ),
        p('Quant',  'Quantize',        'quantize',           'track',  0,   100, 0,   fmtPct,      1, undefined, undefined, 2),
        p('Len>', 'Note Length',     'noteFX_length_mode', 'track',  0,   8,   0,   fmtLen,      5),
        p('Gate', 'Gate Time',       'noteFX_gate',        'track',  0,   400, 100, fmtPct,      1, undefined, undefined, 2),
        _X,
        p('Rand',  'Pitch Random',    'noteFX_random',      'track',  0,   24,  0,   fmtPitchRnd, 4),
    ]},
    /* 2 — HARMZ (pad 94) */
    { name: 'HARMONY', knobs: [
        p('Oct',  'Octaver',    'harm_octaver',   'track', -4,  4,  0, fmtSign, 8),
        p('Harm1', 'Harmony 1',  'harm_interval1', 'track', -24, 24, 0, fmtSign, 8),
        p('Harm2', 'Harmony 2',  'harm_interval2', 'track', -24, 24, 0, fmtSign, 8),
        p('Harm3', 'Harmony 3',  'harm_interval3', 'track', -24, 24, 0, fmtSign, 8),
        _X, _X, _X, _X,
    ]},
    /* 3 — MIDI DLY (pad 95). K7 = Retrg (delay_retrig); Clock Feedback folded
     * onto K1 (touch + click flips it) with the label flip "Rate"↔"ClkFb". */
    { name: 'DELAY', knobs: [
        p('Rate', 'Delay Time',     'delay_time',         'track', 0,    16, 10, fmtDly,   6),
        p('Level',  'Delay Level',    'delay_level',        'track', 0,    127, 127, fmtPlain),
        p('Repts',  'Repeats',        'delay_repeats',      'track', 0,    16,  0, fmtPlain, 16),
        p('VelFb',  'Vel Feedback',   'delay_vel_fb',       'track', -127, 127, 0, fmtSign ),
        p('PitFb',  'Pitch Feedback', 'delay_pitch_fb',     'track', -24,  24,  0, fmtSign,  16),
        p('Gate', 'Gate',           'delay_gate_fb',      'track', 0,    10,   0, fmtGateMod, 2),
        p('Retrg', 'Retrig',         'delay_retrig',       'track', 0,    1,   1, fmtBool, 4),
        p('Rand',  'Pitch Random',   'delay_pitch_random', 'track', 0,   24,   0, fmtPitchRnd, 4),
    ]},
    /* 4 — ARP OUT (pad 96) */
    /* 'SEQ ARP', not 'SEQUENCE ARP' (Josh, 2026-08-25): the bank header now
     * carries a 'Tr<n> - ' prefix, and the long form no longer fits beside the
     * alt-param arrow. */
    { name: 'SEQ ARP', knobs: [
        p('Style', 'Arp Style',    'seq_arp_style',      'track', 0,    9,   0, fmtArpStyle, 8),
        p('Rate', 'Arp Rate',     'seq_arp_rate',       'track', 0,    9,   1, fmtArpRate,  8),
        p('Oct',  'Octave Range', 'seq_arp_octaves',    'track', -4,   4,   0, fmtArpOct,   8),
        p('Gate', 'Arp Gate',     'seq_arp_gate',       'track', 1,    200, 100, fmtPct,     4),
        p('Steps', 'Steps Mode',   'seq_arp_steps_mode', 'track', 1,    2,   1, fmtArpSteps, 8),
        p('Retrg', 'Retrigger',    'seq_arp_retrigger',  'track', 0,    1,   1, fmtBool,     16),
        p('Sync', 'Sync to Clock', 'seq_arp_sync',      'track', 0,    1,   1, fmtBool,     16),
        _X,
    ]},
    /* 5 — ARP IN (pad 97) */
    { name: 'LIVE ARP', knobs: [
        p('Style', 'Arp Style',     'tarp_style',      'track', 0,   9,   0,  fmtArpStyle, 8),
        p('Rate', 'Arp Rate',      'tarp_rate',       'track', 0,   9,   1,  fmtArpRate,  8),
        p('Oct',  'Octave Range',  'tarp_octaves',    'track', -4,  4,   0,  fmtArpOct,   8),
        p('Gate', 'Arp Gate',      'tarp_gate',       'track', 1,   200, 100, fmtPct,      4),
        p('Steps', 'Steps Mode',    'tarp_steps_mode', 'track', 1,   2,   1,  fmtArpSteps, 8),
        p('Retrg', 'Retrigger',    'tarp_retrigger',  'track', 0,   1,   0,  fmtBool,     16),
        p('Sync', 'Sync to Clock', 'tarp_sync',       'track', 0,   1,   1,  fmtBool,     16),
        p('Latch', 'Latch',         'tarp_latch',      'track', 0,   1,   0,  fmtBool,     16),
    ]},
    /* 6 — RETIRED. The old AUTO / CC-lane bank; deleted in P8 (2026-09-03) and
     * off every jog walk since 2026-09-03 (a stored 6 restores as
     * BANK_AUTOMATION). The INDEX must stay so BANKS[7]..BANKS[14] keep their
     * numbers — all stubs, so a stray read draws nothing. */
    { name: 'AUTO (retired)', knobs: [_X, _X, _X, _X, _X, _X, _X, _X] },
    /* 7 — ALL LANES (drum pad 92) — macro controls across all 32 drum lanes.
     * K1=Res (all-lane resolution, custom), K2=Stch, K3=Shft (alt=Nudge),
     * K4=Qnt (custom), K5=Crop (trigger: touch + jog click; VelIn lives on
     * TRACK CONFIG and Shift + Step 10), K6=InQ (custom),
     * K7=Dir (all-lane playback dir, alt=RvSt, custom), K8=SyncRpt. */
    { name: 'ALL LANES', knobs: [
        _CR,  /* K1: Res — all-lane resolution, custom handling, def=-1 */
        p('Strch', 'Beat Stretch', 'beat_stretch', 'action', 0, 0,  0,  fmtStretch, 16, '_factor', true),
        p('Shift', 'Clock Shift',  'clock_shift',  'action', 0, 0,  0,  fmtSign,    8),
        _CQ,  /* K4: Qnt — quantize all lanes, custom handling, def=-1 */
        p('Crop', 'Crop to Loop', 'crop', 'action', 0, 0, 0, fmtCrop, 16, '_factor', true),   /* K5: every lane */
        _C,   /* K6: InQ — per-track drum input quantize, custom handling */
        _CR,  /* K7: Dir — all-lane playback dir, custom handling, def=-1 */
        p('RSync', 'Repeat Sync', 'drum_repeat_sync', 'track', 0, 1, 1, fmtBool, 16),
    ]},
    /* 8 — RESPONDER (conduct) — per-track on/off, custom render+handler (Task 2.3/2.4) */
    { name: 'RESPONDER', knobs: [_X,_X,_X,_X,_X,_X,_X,_X] },
    /* 9 — OCTAVE (conduct) — per-track octave -4..+4, custom render+handler */
    { name: 'OCTAVE',    knobs: [_X,_X,_X,_X,_X,_X,_X,_X] },
    /* 10 — WHEN (conduct) — per-track Next/Now, custom render+handler */
    { name: 'WHEN',      knobs: [_X,_X,_X,_X,_X,_X,_X,_X] },
    /* 11 — SOUND + CONFIG (BANK_SOUND) — sound mode AS a bank (Josh,
     * 2026-08-23: "the sound+config bank should be treated as its own thing").
     * While its screen is up S.activeBank IS this index, so every handler,
     * LED path and overview keyed on a bank number falls into its DEFAULT
     * branch — sequencing behaves exactly as on a standard bank, whatever
     * bank the jog came from. All stubs: ui_sound owns the knobs there. The
     * entry exists so generic BANKS[S.activeBank] readers stay safe. */
    /* Named MIX since 2026-09-26 (Josh: "change sound+config to just "mix""):
     * the levels card, no longer the door to TRACK CONFIG — that is BANKS[16]. */
    { name: 'MIX', knobs: [_X,_X,_X,_X,_X,_X,_X,_X] },
    /* 12 — STEP (BANK_STEP) — the step editor AS a bank (Josh, 2026-09-02,
     * spec §2 "the held step, one law"): its knobs are Note/Oct/Leng/Vel/
     * Nudg/Iter/Prob/Ratch (drum: Leng/Vel/Nudg/-/Iter/Prob/Ratch/-), and they
     * act on the HELD step — with no step held (or an empty one) every cell
     * reads `--`. All stubs here: ui_input_cc's step editor owns the knobs and
     * ui_render's step page owns the cells; the entry exists so generic
     * BANKS[S.activeBank] readers stay safe. Never the default view. */
    { name: 'STEP', knobs: [_X,_X,_X,_X,_X,_X,_X,_X] },
    /* 13 — MACROS (BANK_MACROS) — eight assignable parameters from anywhere
     * on the track's sound (spec §2, Josh 2026-09-02): a chain component's
     * param or a mixer level, each an ordinary automatable parameter, so a
     * macro IS its target — no macro lane, the module editor reflects it.
     * Sits after SOUND + CONFIG on the walk and is a second bank identity of
     * SOUND MODE (ui_sound owns the screen, the knobs and the store); stubs
     * here so generic BANKS[S.activeBank] readers stay safe. */
    { name: 'MACROS', knobs: [_X,_X,_X,_X,_X,_X,_X,_X] },
    /* 14 — AUTOMATION (BANK_AUTOMATION) — the LIST of what is automated in
     * the current clip, with its menu (spec §2, Josh 2026-09-02). Replaces
     * the old AUTO bank 6 on the walk (bank 6's code stays until the P8
     * sweep and is no longer reachable). The knobs are a NO-OP on the card:
     * stubs, and ui_automation_bank owns the screen and the jog. */
    { name: 'AUTOMATION', knobs: [_X,_X,_X,_X,_X,_X,_X,_X] },
    /* 15 — PADMODE (BANK_PADMODE) — a melodic track's pad mode (K1) and that
     * mode's own settings (Josh, 2026-10-22; was the Chord layout's CHORD
     * bank). On every melodic track's walk. JS-only values, saved in the
     * sidecar; ui_pad_mode owns the cells and the knobs. */
    { name: 'PAD MODE', knobs: [_X,_X,_X,_X,_X,_X,_X,_X] },
    /* 16 — CONFIG (BANK_CONFIG) — the TRACK CONFIG menu AS a bank (Josh,
     * 2026-09-26: "I'd like the track config menu to live as a menu on a bank";
     * "no knobs.  it literally shows the menu with the "click to enter" corner
     * brackets and clicking allows you to navigate and use the menu"). First
     * on every walk. All stubs: sound mode owns the screen, and the bank has no
     * knobs. */
    { name: 'CONFIG', knobs: [_X,_X,_X,_X,_X,_X,_X,_X] },
    /* 17 — BANK_AUDIO, shown as SLICE or LOOP by the clip's mode (bankDisplayName; Josh, 2026-10-28: "slice/loop") — an Audio track's clip sound, as a bank with
     * PAGES (Josh, 2026-10-28: "can audio be a bank?" · "yes"): CLIP, and
     * SLICE n in Slice mode; a plain jog turn flips them. ui_audio owns the
     * cells and the knobs (the old AUDIO editor's). */
    { name: 'SLICE', knobs: [_X,_X,_X,_X,_X,_X,_X,_X] },
    /* 18 — REMIX (BANK_REMIX): an Audio or Slicer clip's Loop Remix, after the
     * RS7000's — Remix · Type · Family · Variation, per clip. ui_audio owns
     * the cells and the knobs. */
    { name: 'REMIX', knobs: [_X,_X,_X,_X,_X,_X,_X,_X] },
    /* 19 — INPUT (BANK_INPUT): an Audio track's input — Monitor, Input, Gain,
     * Length, Overdub (Josh, 2026-11-12). ui_audio_input owns the cells and
     * the knobs. */
    { name: 'INPUT', knobs: [_X,_X,_X,_X,_X,_X,_X,_X] },
];

/* Drum DELAY: K5 and K6 drive delay_gate_fb and delay_clock_fb (the per-lane
 * remap in applyBankParam), so they take THOSE params' ranges — not the
 * melodic K5/K6 metadata (Pitch Feedback ±24, Gate 0..10), which let ClkFb
 * reach only 0..10 and ran Gate past its end into a dead zone. */
export const DRUM_DLY_KNOBS = {
    4: BANKS[3].knobs[5],
    5: p('ClkFb', 'Clock Feedback', 'delay_clock_fb', 'track', -100, 100, 0, fmtSign),
};
/* The knob metadata a turn on (bank, k) uses for a track. */
export function knobMetaFor(bank, k, drum) {
    return (drum && bank === 3 && DRUM_DLY_KNOBS[k]) || BANKS[bank].knobs[k];
}

/* Conductor bank indices. Bank 0 (CLIP) is reused as the "Conduct" bank. */
export const BANK_RESPONDER = 8, BANK_OCTAVE = 9, BANK_WHEN = 10;
/* The MIX bank (was SOUND + CONFIG): a bank like every other (Josh, 2026-09-24: "bottom
 * line is that sound+config bank shouldn't get any treatment and work just
 * like every other bank"). Only the jog walk, the lane jump, the Chord layout
 * and the sidecar set it — never sound mode, which is the MENU (2026-09-24). Its
 * card is sound mode's screen, re-opened from the bank on arrival, since
 * BANKS[11] is a stub. */
export const BANK_SOUND = 11;
/* The STEP bank: the step editor as a bank, sitting just before SOUND + CONFIG
 * on every jog walk (and last on a Conductor's). See BANKS[12]. */
export const BANK_STEP = 12;
/* The MACROS bank (see BANKS[13]): the second bank whose screen is sound mode's
 * (`isSoundBank`). A bank like any other, as BANK_SOUND. After SOUND + CONFIG
 * on the melodic and drum walks; a Conductor has neither. */
export const BANK_MACROS = 13;
/* The AUTOMATION bank: last on the melodic and drum walks, after MACROS. See BANKS[14]. */
export const BANK_AUTOMATION = 14;
/* The CHORD bank (see BANKS[15]): after LIVE ARP on a Chord-layout track's walk. */
export const BANK_PADMODE = 15;
/* The bank's old name, kept for the Chord layout's own code. */
export const BANK_CHORD = BANK_PADMODE;
/* The CONFIG bank (see BANKS[16]): first on every walk; its card is the TRACK
 * CONFIG menu at rest, the third bank whose screen is sound mode's. */
export const BANK_CONFIG = 16;
/* The AUDIO bank (see BANKS[17]): an Audio track's only, a bank with pages. */
export const BANK_AUDIO = 17;
export const BANK_REMIX = 18;
export const BANK_INPUT = 19;
export function isSoundBank(b) { return b === BANK_SOUND || b === BANK_MACROS || b === BANK_CONFIG; }

/* The track's DEFAULT bank — CLIP on a melodic track, DRUM LANE on a drum one,
 * CONDUCT on a Conductor. All three are index 0: the bank a track is on when a
 * session is first created, and where Back lands from any other bank. */
export const BANK_DEFAULT = 0;
/* A jog press held this long OVER A SCREEN (a menu, the module editor, a door
 * screen) shows the bank pad map instead of clicking. Shorter is the click,
 * delivered on the release. (On the overviews and bank pages the map paints
 * on the press itself and goes on the release — no timing involved.) */
export const JOG_HOLD_MAP_MS = 330;

/* JS tick rate on device (~94 Hz measured). Older constants were calibrated
 * against a mistaken 196 Hz assumption — derive new timings from this. */
export const TICK_HZ = 94;

export const ACTION_POPUP_MS = 520;
/* The bank map's track pad: shorter than a glance — it confirms a tap. */
export const BANK_MAP_TRACK_POPUP_MS = 700;   /* twice the first cut (Josh, 2026-10-15) */
/* The SEQUENCER PAGE card (Left/Right over a sound screen). Two thirds of the
 * bank map's track card (Josh, device, 2026-10-25: "cut the pop-up time by
 * like 1/3"). */
export const SEQ_PAGE_POPUP_MS = 470;
/* Shift+Volume's level card lingers 0.5 s after the last turn (Josh, 2026-09-15:
 * "about half as long" — it was 1 s) — the same window sound mode uses for its
 * own read-out (VOL_SHOW_MS), because they are the same card and must not feel
 * like two controls. Milliseconds on the one clock. */
export const VOL_CARD_MS = 500;
export const POLL_INTERVAL = 4;
export const CC_SCRATCH_PALETTE_BASE = 51;  /* 51-58: per-knob value brightness (knob LEDs) */
export const OOB_SCRATCH_PALETTE     = 50;  /* scratch index for 50%-white OOB step LEDs */
export const BEAT_MARKER_PALETTE     = 49;  /* scratch index for 10%-white beat marker LEDs */
/* Hold a step + jog: right REVEALS the STEP bank, left RETURNS; a second detent
 * inside this window is the same flick, not a second instruction. */
export const STEP_REVEAL_DEBOUNCE_MS = 150;
/* How long the held-step jog hint card stays up if the hold goes unused. */
export const STEP_JOG_HINT_MS = 660;   /* Josh, 2026-09-22: "more like .66 seconds" */
export const NO_NOTE_FLASH_MS = 600;
export const TAP_TEMPO_FLASH_MS = 96;
export const TAP_TEMPO_RESET_MS    = 2000; /* inactivity reset threshold */
/* Banks whose knob rings ride the BANKS table (see ui_leds.mjs).
 * ⭑ CLIP (0) and ALL LANES (7) joined on 2026-09-19. They were the only param
 * banks left dark, which Josh read as an inconsistency rather than a rule:
 * "Clip bank doesn't show knob led rings like the other banks ... just so it's
 * easier to orient yourself." Both are mostly action / custom-handled knobs, so
 * what they light is the ramp's FLOOR — see knobRingColor's third state. */
export const PARAM_LED_BANKS = [0, 1, 2, 3, 4, 5, 7];

/* The CONDUCT banks light by TRACK, not by param (2026-09-19): each of their
 * eight knobs IS one of the eight tracks, so the white/amber split of the param
 * banks would cut across tracks 4 and 5 and say nothing. Handled in ui_leds. */
export const CONDUCT_LED_BANKS = [BANK_RESPONDER, BANK_OCTAVE, BANK_WHEN];

/* Targets on one macro knob, at most: every one is a value to read and a write
 * per turn. */
export const MACRO_LEGS_MAX = 16;
/* ---- davebox's own bank knobs as MACRO targets and AUTOMATION targets -----
 *
 * The allow-list IS the ruling (Josh's numbered keep-list, 2026-09-03). A bank
 * knob macro is `{kind:'bank', bank, k[, alt]}`; its AUTOMATION target is
 * `seq:<track>:<key>` where key is the DSP's own param key (the bank knob's
 * dspKey; the two custom knobs name theirs). The store keeps the value 14-bit
 * normalised over the knob's declared range. On PLAYBACK the engine applies a
 * `seq:` value itself, at the tick, from its own copy of this table
 * (pa_seq_defs in dsp/seq8_param_auto.c — pinned equal by
 * tests/js/test_automation_seq_mirror.mjs); JS only mirrors the result for
 * the screen. A hand on the knob still writes through the bank's own path.
 * SEQ_AUTO_TARGETS is that table: key -> range + where. */
export const BANK_MACRO_ALLOW = [
    { bank: 0, k: 6 },                                              /* Playback Dir */
    { bank: 1, k: 0 }, { bank: 1, k: 1 }, { bank: 1, k: 2 }, { bank: 1, k: 3 },
    { bank: 1, k: 5 }, { bank: 1, k: 7 },                           /* NOTE FX (no Len mode) */
    { bank: 2, k: 0 }, { bank: 2, k: 1 }, { bank: 2, k: 2 }, { bank: 2, k: 3 },
    { bank: 3, k: 0 }, { bank: 3, k: 1 }, { bank: 3, k: 2 }, { bank: 3, k: 3 },
    { bank: 3, k: 4 }, { bank: 3, k: 5 }, { bank: 3, k: 6 }, { bank: 3, k: 7 },
    { bank: 3, k: 0, alt: 'clkfb' },                                /* Clock Feedback */
    { bank: 4, k: 0 }, { bank: 4, k: 1 }, { bank: 4, k: 2 }, { bank: 4, k: 3 },
    { bank: 4, k: 5 }, { bank: 4, k: 6 },                           /* SEQ ARP (no Steps mode) */
    { bank: 5, k: 0 }, { bank: 5, k: 1 }, { bank: 5, k: 2 }, { bank: 5, k: 3 },
    { bank: 5, k: 5 }, { bank: 5, k: 6 }, { bank: 5, k: 7 },        /* LIVE ARP (no Steps mode) */
    { bank: 7, k: 6 },                                              /* All-lane Playback Dir */
];

/* ⛔ BANKS WHOSE PARAMS MAY BE A MACRO DESTINATION BUT NOT AUTOMATED.
 *
 * Josh, 2026-09-12: *"let's put all of arp-in on the automation not allowed
 * list, have delete+click reset it and leave it out of shift+delete+click."*
 *
 * ⚠⚠ WHY THIS IS A SECOND LIST INSTEAD OF A DELETION FROM THE ONE ABOVE.
 * BANK_MACRO_ALLOW answers TWO questions — "may a macro knob point here?" and
 * "may this be automated?" — and they are no longer the same question. Deleting
 * bank 5 from it took ARP IN off the MACRO picker too, which Josh did not ask
 * for and a test caught.
 *
 * The reason ARP IN cannot be automated is a SCOPE MISMATCH automation cannot
 * express: its params live on the TRACK (`tr->tarp`, JS `tarpStepVel[track]`)
 * while a lane is keyed per (track, CLIP). SEQ ARP is the opposite — genuinely
 * per-clip (`seqArpStepVel[track][clip]`) — which is why bank 4 stays
 * automatable. Two ARP IN lanes in different clips would fight over one
 * track-wide value, and "reset the bank, its automation follows" could only ever
 * clear the clip you happened to be looking at.
 * ⚠ Do not empty this list without giving tarp per-clip storage first. */
export const BANK_AUTOMATION_DENY = [5];
/* An AUDIO clip's sound — the SAMPLE editor's K4 Gain, K5 Pitch, K6 Detune,
 * K7 Tempo — and its CLIP bank's K7 Dir, automated as `seq:<t>:au_*` lanes
 * (Josh, 2026-10-31: Pitch, Detune, Gain, Revrs as a switch, and Tempo; Revrs
 * became Dir, 2026-11-14). No bank card holds
 * them: their `bank` is AU_AUTO_BANK, which no BANKS index can equal, and
 * `field` is the clip info's own name for each (S.auInfo). The engine holds
 * a playing lane's value LIVE over the clip's setting (au_clip_t ov). */
export const AU_AUTO_BANK = 'au';
const AU_AUTO_KEYS = [
    { key: 'au_gain',   k: 3, min: -40, max: 12,   label: 'Gain',   field: 'gain' },
    { key: 'au_pitch',  k: 4, min: -24, max: 24,   label: 'Pitch',  field: 'pitch' },
    { key: 'au_detune', k: 5, min: -50, max: 50,   label: 'Detune', field: 'detune' },
    { key: 'au_bpm',    k: 6, min: 1,   max: 9999, label: 'Tempo',  field: 'bpm10' },   /* AU_BPM10_MIN..MAX: x10 */
    { key: 'au_dir',    k: 6, min: 0,   max: 3,    label: 'Dir',    field: 'dir', stepped: true },   /* the CLIP bank's K7 */
];
/* ...and ALL SLICES' (SLICES with Shift): every chop held at the lane's value
 * over its own; `k` is the knob on SLICES. Decay's lane runs 5..5001, 5001
 * being Full (the clip's 0), at the dial's top as on the knob. */
export const AU_SLICES_BANK = 'aus';
const AU_SLICES_KEYS = [
    /* the four Shift sets on every slice (the SLICER editor: Attk / Decay on
     * page 2's K1 / K2, Play / Revrs on page 1's K4 / K7) — Pitch, Detune and
     * Gain are the sample's (Josh, 2026-11-15) */
    { key: 'au_s_atk',    k: 0, min: 0,   max: 2000, label: 'Attack', field: 'atk' },
    { key: 'au_s_dec',    k: 1, min: 5,   max: 5001, label: 'Decay',  field: 'dec' },
    { key: 'au_s_rev',    k: 6, min: 0,   max: 1,    label: 'Rev',    field: 'rev', stepped: true },
    { key: 'au_s_play',   k: 3, min: 0,   max: 2,    label: 'Play',   field: 'play', stepped: true },
];
export const BANK_SHORT = { 0: 'Clip', 1: 'NFX', 2: 'Harm', 3: 'Dly', 4: 'SArp', 5: 'LArp', 7: 'Lanes', 18: 'Rmx',
                            [AU_AUTO_BANK]: 'Smp', [AU_SLICES_BANK]: 'Slcs' };
/* A `seq:` key of an Audio clip's: its clip settings' or ALL SLICES'. */
export function auAutoBank(bank) { return bank === AU_AUTO_BANK || bank === AU_SLICES_BANK; }
/* The sequencer keys that are a CHOICE, not an amount: their lanes never
 * glide (the engine's pa_seq_defs `stepped` column, pinned to it by
 * tests/js/test_automation_seq_mirror.mjs). */
const SEQ_AUTO_STEPPED = ['clip_playback_dir', 'delay_retrig', 'seq_arp_style', 'seq_arp_rate',
                          'seq_arp_retrigger', 'seq_arp_sync', 'all_lanes_playback_dir'];
export const SEQ_AUTO_TARGETS = (() => {
    const out = {};
    for (const e of BANK_MACRO_ALLOW) {
        let key, min, max, label;
        if (e.alt === 'clkfb') { key = 'delay_clock_fb'; min = -100; max = 100; label = 'Clock Feedback'; }
        else if (e.bank === 7 && e.k === 6) { key = 'all_lanes_playback_dir'; min = 0; max = 3; label = 'All Lanes Dir'; }
        else {
            const pm = BANKS[e.bank].knobs[e.k];
            if (!pm || !pm.dspKey) continue;
            key = pm.dspKey; min = pm.min; max = pm.max; label = pm.full;
        }
        out[key] = { key, bank: e.bank, k: e.k, alt: e.alt || null, min, max, label, type: 'int',
                     automatable: BANK_AUTOMATION_DENY.indexOf(e.bank) < 0,
                     stepped: SEQ_AUTO_STEPPED.indexOf(key) >= 0 };
    }
    for (const [bank, list] of [[AU_AUTO_BANK, AU_AUTO_KEYS], [AU_SLICES_BANK, AU_SLICES_KEYS]])
        for (const a of list)
            out[a.key] = { key: a.key, bank, k: a.k, alt: null, min: a.min, max: a.max, label: a.label,
                           type: 'int', automatable: true, stepped: !!a.stepped, field: a.field };
    return out;
})();
/* The `seq:` key automating an Audio clip's info field (pitch, detune, gain,
 * dir, bpm10), or null. */
export function auAutoKey(field) {
    for (const a of AU_AUTO_KEYS) if (a.field === field) return a.key;
    return null;
}
/* ...and of ALL SLICES' field (atk, dec, gain, pitch, detune, rev, play). */
export function auSlicesAutoKey(field) {
    for (const a of AU_SLICES_KEYS) if (a.field === field) return a.key;
    return null;
}
/* The automation TARGET of a bank card's knob k on `track` — "seq:<t>:<key>"
 * — or null when that knob is not on the list. `altMode` = the knob shows its alt (knobAltOn); names the K1
 * Clock Feedback alternate on DELAY. The all-lane direction is bank 7 K7. */
export function seqAutoTargetForKnob(track, bank, k, altMode) {
    const alt = (altMode && bank === 3 && k === 0) ? 'clkfb' : null;
    const key = seqAutoKeyFor(bank, k, alt);
    return key ? 'seq:' + track + ':' + key : null;
}
/* ---- THE MIDI TARGET FAMILY (⭑RULED Josh 2026-09-03, spec §2b) -------------
 * No MIDI Out device: MIDI is a target family. `cc:<n>` on MIDI tracks only;
 * `at` (channel aftertouch) and `pb` (pitch bend) on every track type. The
 * DSP emits them itself (pa_emit_midi); a knob turn sends now through
 * `tN_pa_midi_out`. Values: 7-bit for cc/at, the store's 14 bits for pb
 * (centre 8192 = rest). Standard names where GM has one. */
export const MIDI_CC_NAMES = {
    0: 'Bank MSB', 1: 'Mod Wheel', 2: 'Breath', 5: 'Porta Time', 7: 'Volume', 10: 'Pan',
    11: 'Expression', 32: 'Bank LSB', 64: 'Sustain', 65: 'Portamento', 66: 'Sostenuto',
    67: 'Soft', 71: 'Resonance', 72: 'Release', 73: 'Attack', 74: 'Cutoff', 75: 'Decay',
    76: 'Vib Rate', 77: 'Vib Depth', 78: 'Vib Delay', 91: 'Reverb', 93: 'Chorus',
    120: 'All Sound Off', 121: 'Reset Ctrls', 123: 'All Notes Off',
};
const MIDI_CC_SHORT = { 1: 'Mod', 7: 'Vol', 10: 'Pan', 11: 'Expr', 64: 'Sust', 71: 'Reso',
                        74: 'Cutf', 91: 'Rev', 93: 'Chor', 0: 'BkMSB', 32: 'BkLSB', 2: 'Brth' };
export const PB_CENTRE = 8192;
export function midiTargetIsMidi(t) { return t === 'at' || t === 'pb' || /^cc:\d+$/.test(String(t || '')); }
export function midiTargetCC(t) { const m = /^cc:(\d+)$/.exec(String(t || '')); return m ? (parseInt(m[1], 10) | 0) : -1; }
/* Full name for a list: "CC 74 Cutoff", "Aftertouch", "Pitch Bend". */
export function midiTargetName(t) {
    if (t === 'at') return 'Aftertouch';
    if (t === 'pb') return 'Pitch Bend';
    const n = midiTargetCC(t);
    return n < 0 ? String(t) : ('CC ' + n + (MIDI_CC_NAMES[n] ? ' ' + MIDI_CC_NAMES[n] : ''));
}
/* Cell label (≤5 chars): the short standard name, else CC<n>; AT; Bend. */
export function midiTargetShort(t) {
    if (t === 'at') return 'AT';
    if (t === 'pb') return 'Bend';
    const n = midiTargetCC(t);
    return n < 0 ? '?' : (MIDI_CC_SHORT[n] || ('CC' + n));
}
export function midiTargetMax(t) { return t === 'pb' ? 16383 : 127; }
/* A MIDI knob's value before anyone touched it: the wire's conventions. */
export function midiTargetDefault(t) {
    if (t === 'pb') return PB_CENTRE;
    const n = midiTargetCC(t);
    if (n === 7) return 100;
    if (n === 10) return 64;
    if (n === 11) return 127;
    return 0;
}
/* The wire value as the store's 14 bits. */
export function midiTargetTo14(t, v) { return t === 'pb' ? (v | 0) : Math.round(((v | 0) * 16383) / 127); }
/* The DSP key a bank macro automates as, or null when it is not on the list. */
/* The AUTOMATION key for a bank knob — null when that bank may not be
 * automated (BANK_AUTOMATION_DENY), which is what keeps an ARP IN turn from
 * ever creating a lane while leaving it usable as a macro destination. */
export function seqAutoKeyFor(bank, k, alt) {
    for (const key in SEQ_AUTO_TARGETS) {
        const t = SEQ_AUTO_TARGETS[key];
        if (t.automatable === false) continue;
        if (t.bank === bank && t.k === k && (t.alt || null) === (alt || null)) return key;
    }
    return null;
}

/* Is this seq target's parameter automatable AT ALL? The one predicate behind
 * both the emit gate and the retirement of lanes recorded before a ruling. */
export function seqAutoAutomatable(key) {
    const t = SEQ_AUTO_TARGETS[key];
    return !!(t && t.automatable !== false);
}

export const PAD_MODE_DRUM = 1;
export const PAD_MODE_MELODIC_SCALE = 0;
export const PAD_MODE_CONDUCT = 2;
export const PAD_MODE_AUDIO = 3;      /* Audio: a sample per clip, played with the clip — ui_audio.mjs */
export const PAD_MODE_SLICER = 4;     /* Slicer: one sample + chops for the track; notes are chops — ui_audio.mjs */
/* A track whose clips play samples (Audio or a Slicer): no MIDI, its sound in
 * its own Schwung slot. */
export function padSampled(pm) { return pm === PAD_MODE_AUDIO || pm === PAD_MODE_SLICER; }

/* ⭑ SINGLE-KNOB ALTS (Josh, 2026-10-03: "switch those params through
 * knob-touch+click and have them display like other knob touch click
 * params"). Touch one of these knobs and click the jog: that knob flips
 * between its main and alt parameter (S.knobAlt, knobAltOn), the others stay.
 * [main, alt] are the on-screen short names — the footer reads CLK + the one
 * a click would switch to. RPT GROOVE's Nudge and Arp Steps are NOT here:
 * they are jog pages (S.altMode / S.stepIntervalMode + S.arpVelPage). */
export const KNOB_ALTS = {
    drum: {
        0: { 0: ['Res', 'Zoom'], 2: ['Shift', 'Nudge'], 6: ['Dir', 'Revrs'] },   /* DRUM LANE */
        7: { 2: ['Shift', 'Nudge'], 6: ['Dir', 'Revrs'] },                       /* ALL LANES */
    },
    melodic: {
        0: { 0: ['Res', 'Zoom'], 2: ['Shift', 'Nudge'], 6: ['Dir', 'Revrs'] },   /* CLIP */
        1: { 7: ['Rand', 'Algo'] },                                              /* NOTE FX */
        3: { 0: ['Rate', 'ClkFb'], 7: ['Rand', 'Algo'] },                        /* MIDI DLY */
    },
    /* AUDIO and SLICER: a Slicer's CLIP bank is a MIDI clip's (Res and its
     * Zoom on K1 again, Mode gone); an Audio clip's has Shift / Nudge alone
     * (ui_audio knobAltOnTrack). */
    audio: {
        0: { 0: ['Res', 'Zoom'], 2: ['Shift', 'Nudge'], 6: ['Dir', 'Revrs'] },
    },
};
/* SEQ ARP and LIVE ARP: banks whose jog pages 2-3 are Arp Steps (pitch,
 * velocity) — arpPageJog. Until 2026-11-20 it opened from the Steps knob (K5)
 * touched + a jog click (Josh, 2026-10-04); now a jog page ("off load those
 * screens to bank pages"). */
export function arpStepsBank(padMode, bank) {
    return padMode !== PAD_MODE_DRUM && (bank === 4 || bank === 5);
}
export function knobAltFor(padMode, bank, k) {
    const fam = KNOB_ALTS[padMode === PAD_MODE_DRUM ? 'drum' : padMode === PAD_MODE_AUDIO ? 'audio' : 'melodic'][bank];
    return (fam && fam[k]) || null;
}

/* Iter knob list: 36 entries, raw byte at each position. Index 0 = default (1/1).
 * Sorted by cycle_len then cycle_idx: 1/1, 1/2, 2/2, 1/3, 2/3, 3/3, ..., 8/8. */
export const STEP_ITER_LIST = (function() {
    const L = [0];
    for (let cl = 2; cl <= 8; cl++)
        for (let ci = 1; ci <= cl; ci++)
            L.push((cl << 4) | ci);
    return L;
})();

/* Why a take records in real time (the engine's RS_RT_*, state_snapshot [68]),
 * said under what it records (Josh, 2026-11-14: "reason is useful"): a slow
 * take among fast ones is otherwise a mystery, and the reason says what to
 * change to make it fast. */
export const RS_RT_TEXT = {
    1: 'Modulation',
    2: 'Line input',
    3: 'Voices on buses',
    4: 'MIDI FX to sequencer',
    5: 'FX hears MIDI',
    6: 'A macro lane',
    7: 'An automation lane',
    8: 'MIDI FX automation',
    9: 'Offline take failed',
    10: 'The whole mix',
    11: 'Move instrument',
    12: 'Too big to copy',
    13: 'No offline copy',
};
/* The card's lines for it: none while the take renders offline. */
export function rtLines(why) {
    why = why | 0;
    return why ? ['Real time:', RS_RT_TEXT[why] || '?'] : [];
}
