/* ui_engine.mjs — THE PORT SURFACE.
 *
 * Every conversation with the Schwung chain engine goes through this file and
 * nowhere else. No other file in lab/ may call shadow_* for module work, and no
 * other file may build a `<component>:<key>` string. That discipline is the
 * whole point: when davebox becomes its own standalone host, this file is
 * rewritten against the in-process chain host and everything above it — the
 * discovery pass, the cell mapper, the renderer, any per-module overlays —
 * carries over untouched.
 *
 * Addressing is always the triple (slot, comp, key):
 *   slot — shadow chain slot 0..3 (standalone: whatever the host exposes)
 *   comp — 'synth' | 'fx1'..'fx4' | 'midi_fx1'
 *   key  — the module's own param key
 *
 * Host contract notes that cost real debugging time upstream (movy):
 *  - `<comp>:module` reads AND writes the loaded module id — symmetric since
 *    P6 (the chain host intercepts the colon read; the old `<comp>_module`
 *    underscore alias still works and is what older code reads).
 *  - Track components load by module ID. (master_fx:* components load by DSP
 *    path instead — not used here, noted so the asymmetry isn't rediscovered.)
 */

/* `os` is a QuickJS MODULE, not a global — shadow_ui.js line 1 imports it the
 * same way. Without this import the bare `os.readdir` below throws a
 * ReferenceError that the scan's own try/catch swallows, and every category
 * silently reports zero modules. The bundler must mark 'os' external so the
 * import survives to the device (see scripts/bundle_lab.sh). */
import * as os from 'os';
import { bulkDecode } from '/data/UserData/schwung/shared/snapshot.mjs';
import { STRIP_SPECS } from './ui_strip.mjs';
/* A module-owned page draws through the same clipped, origin-shifted context a
 * widget gets (engineCanvasPageDrawer). */
import { frameCtx } from '/data/UserData/schwung/shared/param_pages/frame_ctx.mjs';
import { chainUiPathIn } from './ui_chain_host.mjs';

const MODULES_BASE = '/data/UserData/schwung/modules';

/* component -> where its modules live + the component_type they must declare */
export const COMPONENTS = {
    synth:    { label: 'SYNTH', scanDir: 'sound_generators', type: 'sound_generator' },
    fx1:      { label: 'FX 1',  scanDir: 'audio_fx',         type: 'audio_fx' },
    fx2:      { label: 'FX 2',  scanDir: 'audio_fx',         type: 'audio_fx' },
    fx3:      { label: 'FX 3',  scanDir: 'audio_fx',         type: 'audio_fx' },
    fx4:      { label: 'FX 4',  scanDir: 'audio_fx',         type: 'audio_fx' },
    midi_fx1: { label: 'MIDI',  scanDir: 'midi_fx',          type: 'midi_fx' },
};

/* Read-back key for "which module is loaded". One shape for read and write
 * since P6 made the colon readback symmetric — this helper stays only so the
 * key is built in one place. */
function moduleReadKey(comp) {
    return comp + ':module';
}

/* ---- core param access ---- */

export function engineGet(slot, comp, key) {
    return shadow_get_param(slot, comp + ':' + key);
}

export function engineSet(slot, comp, key, val) {
    return shadow_set_param(slot, comp + ':' + key, String(val));
}

/* SLOT-level params (volume, muted, send_a...) live on the slot itself, not on
 * a component — same shadow_get/set_param call, different key namespace
 * ("slot:volume"). Kept here with every other key-building call per this file's
 * port-surface rule. Slot gains are 0..4, host-clamped, 1.0 = unity.
 *
 * NOTE: the host's setter updates runtime state and the UI mirror but does NOT
 * persist — call engineSaveState() once a gesture ends, not per detent. */

/* The key every "level" control in this module writes.
 *
 * `slot:volume` is the channel's BUS fader — the slot's OUTPUT, after its FX.
 * That is a chain slot's level, in the same sense `move_fx:N:volume` is a Move
 * bus's: both are a track's one position in the mix, and the two families are
 * alternative occupants of that position.
 *
 * ⚠ This was `synth_volume` (the sound generator's own level, applied before
 * anything is summed into the slot) for one reason: Move tracks used to be
 * routed THROUGH Schwung slots (`Move > Schwung`), so the fader also scaled a
 * Move track sharing the slot and could not balance the two against each other.
 * Since Move tracks own their own buses nothing else lands in a chain slot, so
 * there is no second signal to balance and the fader is simply the level.
 *
 * The host still applies `slot:synth_volume` underneath — it defaults to unity
 * and davebox no longer writes it, so it is a no-op multiplier. Deliberately NOT
 * reset here: rewriting a level at load is how a project quietly changes
 * loudness, and the host's own Module Level row remains its editor. */
export const SLOT_LEVEL_KEY = 'volume';


/* And the law for MOVING it, shared by every level control so they cannot drift
 * apart in feel. Levels are 0..4; a detent of 1/64 puts unity ~64 detents away
 * and the whole range in ~256.
 *
 * That is deliberately fine. `decodeDelta` returns a BATCHED count — the shadow
 * UI framework accumulates encoder ticks in overtake mode and sends the total in
 * one CC — so a quick turn arrives as a few large messages, not many small ones.
 * A coarse step turns each of those into an audible jump: at 1/16 a batch of
 * four moved a quarter of unity at once, which read as fast AND jerky. The step
 * has to be small enough that a batch still lands as a slide.
 *
 * The 8 knobs and the master knob get identical treatment because the host does
 * not accelerate either — it intercepts CC 79 only, and davebox claims it
 * (`claims_master_knob`), so both arrive as the same raw batched counts. */
export const SLOT_LEVEL_STEP = 1 / 64;

/* Ceiling for every level control — chain slots AND Move buses alike, so one
 * mixer position cannot offer more range than another depending on who occupies
 * it.
 *
 * 2x, not the wire bound's 4x, because 4x is not headroom that EXISTS. The gain
 * clamps to int16 where it is applied, so on anything mixed near full scale the
 * top half of that range is guaranteed clipping presented as travel — a control
 * whose upper reaches work only on quiet material reads as more headroom than
 * the system has. 2x also puts unity at the midpoint of a ~128-detent throw
 * (SLOT_LEVEL_STEP), which is a better place to mix from than unity at a
 * quarter of the way up.
 *
 * ⚠ The host still CLAMPS at 4 — that is the WIRE bound, deliberately left
 * permissive so an already-saved state carrying 3.0 loads as 3.0 rather than
 * being silently reinterpreted. No davebox surface can produce such a value;
 * this is the UI contract, not the storage one. */
export const SLOT_LEVEL_MAX = 2;

/* The four session-view mixer params, as ONE table. Everything about a mode —
 * its param key, its range and detent, its default, how it formats, how it
 * DRAWS — lives on the same row, so a mode cannot pick up the wrong key or the
 * wrong widget by drifting out of step with a parallel array.
 *
 * `widget` is a render-cell kind (see ui_cells' toRenderCell for the vocabulary):
 * a level is a **fader** because that is what a level is; pan is a **bipolar
 * arc** because its meaning is distance from centre, not a quantity; the sends
 * are plain unipolar arcs. `snap`/`snapZone` give pan a sticky centre.
 *
 * ⚠ Lives here, not in ui_input_cc, because BOTH the input path and the render
 * path need it and ui_render must not import an input module. ui_engine imports
 * nothing but `os`, so it is safe for anything to depend on. */
/* ---- canvas knob feel, ported from canvaskit ------------------------------
 *
 * The kit's continuous cells are `min:0, max:255, step:1, sens:2` — 256
 * positions across the range, TWO detents per position. That is the feel Josh
 * asked these mixer knobs to adopt, and the resolution comes with it: the old
 * hand-picked 0.05 step gave pan and the sends twenty positions for a whole
 * sweep, which is why they felt notchy next to a canvas knob.
 *
 * Everything is expressed as a fraction of each param's own range, so one law
 * covers a 0..2 level and a 0..1 send without either feeling different. */
/* ⭑ TUNING LOG — Josh's ear, all on hardware:
 *     80  measured from the canvas (freeverb room_size: 20 steps x divisor 4)
 *    100  "a tad slower" than 80        -> "MUCH BETTER" / "knob feel is good"
 *    120  "slow down ... by maybe 20% and see how that feels" (2026-08-26,
 *         after pan/sends joined this law: "the rest feel great")
 * He is hunting the sweet spot, so this is expected to move again. It is the
 * ONE number to change: every range-scaled knob reads it. */
export const SWEEP_UNITS = 120;

/* ⭑⭑ HOW TO TUNE, and what it is guaranteed to cost (Josh, 2026-08-26: "without
 * it turning into a big thing").
 *
 *   SLOWER/FASTER EVERYWHERE  -> change SWEEP_UNITS above. ONE number. It reaches
 *       every range-scaled knob: bank `cont` params (via bankStep) and all four
 *       mixer modes. Higher = slower.
 *   ONE SURFACE ONLY          -> give that mode a `sweep:` override, the way
 *       volume does. ONE field.
 *   GRAIN (how chunky it feels)-> change that mode's `units`. ONE field. Units are
 *       what the readout prints, so this also sets what a slow turn dials.
 *
 * ⚠ THE TESTS READ THIS CONSTANT rather than repeating its value, and their
 * bounds are RATIOS of it. That is deliberate and load-bearing: an earlier cut
 * hard-coded 250/40/2*120, which meant any real retune failed the suite and
 * turned a one-number change into a test-editing session. If you add an assertion
 * about knob rate, express it as a multiple of SWEEP_UNITS. */
/* ⭑⭑ A KNOB'S UNIT IS WHAT ITS READOUT SHOWS (Josh, 2026-08-26: "is there a way
 * to make all the knobs feel the same and still allow fine tuning (+/-1) with
 * very slow movements?").
 *
 * The shared law already grants exactly that: a cold detent moves ONE unit, and
 * the fine bands cap at one unit per count. Bank params get it for free because
 * their unit is a real one — Velocity steps by 1, Quantize by 1% — so easing off
 * lands on the number you are reading.
 *
 * The mixer did NOT, and that is why it alone felt textureless next to them. Its
 * unit was 1/255 of the range: a canvaskit artefact (KIT_PARAM_MAX) that nothing
 * displays and nothing audibly steps, so a slow turn slid between values instead
 * of ticking onto one. Same RATE as a bank knob (measured: 121 counts a sweep vs
 * Vel's ~120) but no grain — which reads as "faster" under the finger.
 *
 * So each mode now declares the unit its own formatter prints:
 *     volume  0..2   -> 200 units (0.01, matching `toFixed(2)`)
 *     pan     0..1   -> 200 units (one percentage point of the 100L..100R it shows)
 *     sends   0..1   -> 100 units (one percent, matching `Math.round(v * 100)`)
 * ⇒ ease off any of them and the display moves by exactly 1 per detent.
 *
 * ⚠ KNOB_SENS (2) and knobAccumSteps() were REMOVED earlier the same day. They
 * were a THIRD knob law — a flat drain of two counts per position — costing 510
 * counts a sweep against the bank knobs' 100. Deleted rather than left in place:
 * a dead law is what the next surface copies, which is how it got here. */

/* ── THE FADER LAW ─────────────────────────────────────────────────────────
 *
 * Josh, 2026-09-11, at the device: "i want you to investigate common daw/mixing
 * board fader scaling across range of travel and make it behave more like
 * that... it doesn't need to exactly match any particular model, just get us in
 * the ballpark."
 *
 * ⚠⚠ WHAT WAS WRONG: the level knob was LINEAR IN AMPLITUDE over 0..2, which
 * puts unity at the MIDDLE of travel and is the opposite of a fader. Measured
 * on the old law:
 *
 *      travel   gain      dB
 *       100%    2.000    +6.0
 *        50%    1.000     0.0     <- unity, halfway up
 *        25%    0.500    -6.0
 *      12.5%    0.250   -12.0
 *       0.5%    0.010   -40.0
 *
 * i.e. the whole TOP HALF of the throw bought 6 dB, while everything below
 * -12 dB was crushed into the bottom eighth. Mixing happens in the top 12 dB
 * and fading happens in the bottom 40, and the old law gave the first almost
 * no resolution and the second almost no room.
 *
 * ⭑ SO: PIECEWISE-LINEAR IN dB, which is how console faders are actually
 * specified (and roughly what IEC 60268-17 describes). Equal travel buys equal
 * dB within a segment, and the segments steepen toward the bottom so the last
 * of the throw is a fade to silence rather than a long crawl through values
 * nobody sets.
 *
 *      travel   gain      dB
 *       100%    1.995    +6.0
 *        80%    1.000     0.0     <- unity at 80%, the standard place
 *        60%    0.501    -6.0
 *        45%    0.251   -12.0
 *        30%    0.100   -20.0
 *        10%    0.010   -40.0
 *         0%    0.000    -inf
 *
 * ⭑ ±6 dB around unity now spans 60..100% of travel — 40% of the throw for the
 * range you actually mix in, against 12% before.
 *
 * ⚠ The bottom point is -70 dB, not -inf: the segment needs a finite slope to
 * interpolate through, and travel 0 is forced to exactly 0 gain (true silence)
 * so the fader still bottoms out. -70 rather than -90 because the difference is
 * inaudible either way and -90 spent 5% of the throw crossing 35 dB — 1.37 dB
 * per detent, the largest step anywhere on the fader, in the one region nobody
 * listens to. At -70 the worst detent on the whole throw is 0.6 dB.
 */
/* The top is +6.02 dB, not a round +6: that is EXACTLY a gain of 2.0, which is
 * SLOT_LEVEL_MAX. At +6.0 the fader topped out at 1.9953 and never reached the
 * parameter's own maximum. */
export const FADER_TOP_DB = 20 * Math.log10(2);
export const FADER_LAW = [
    [0.00, -70.0], [0.05, -55.0], [0.10, -40.0], [0.20, -30.0], [0.30, -20.0],
    [0.45, -12.0], [0.60,  -6.0], [0.80,   0.0], [1.00, FADER_TOP_DB],
];

/* travel (0..1) -> dB. Null at the very bottom, which means silence. */
export function faderTravelToDb(t) {
    if (!(t > 0)) return null;
    if (t >= 1) return FADER_TOP_DB;
    for (let i = 0; i < FADER_LAW.length - 1; i++) {
        const [t0, d0] = FADER_LAW[i], [t1, d1] = FADER_LAW[i + 1];
        if (t <= t1) return d0 + (d1 - d0) * (t - t0) / (t1 - t0);
    }
    return FADER_LAW[FADER_LAW.length - 1][1];
}

/* ⚠ NO dB SNAP IN HERE — and there was one, briefly (2026-09-11). It rounded
 * each result to the 0.1 dB the readout prints, to keep "a slow turn moves the
 * readout by exactly one". It broke something worse: the snap fed back into the
 * NEXT turn, so up-one-then-down-one did not come back. One 40-step detent near
 * unity is 0.75 dB; it snapped UP to 0.8, and stepping back subtracted 0.75 and
 * landed on 0.05, which snapped to 0.1. Wiggle a fader and it CREPT. The
 * quantisation now lives in faderStep, on TRAVEL, where it is reversible by
 * construction. This function must stay the exact inverse of faderGainToTravel. */
export function faderTravelToGain(t) {
    const d = faderTravelToDb(t);
    return d === null ? 0 : Math.pow(10, d / 20);
}

/* The inverse, and it is NOT optional: the stored parameter is GAIN (that is
 * what the engine and every automation lane speak), while the knob has to move
 * in TRAVEL. So each turn is gain -> travel -> add the detents -> gain. */
export function faderGainToTravel(g) {
    if (!(g > 0)) return 0;
    const db = 20 * Math.log10(g);
    const last = FADER_LAW.length - 1;
    if (db >= FADER_LAW[last][1]) return 1;
    if (db <= FADER_LAW[0][1]) return 0;
    for (let i = 0; i < last; i++) {
        const [t0, d0] = FADER_LAW[i], [t1, d1] = FADER_LAW[i + 1];
        if (db <= d1) return t0 + (t1 - t0) * (db - d0) / (d1 - d0);
    }
    return 1;
}

/* ⭑ ONE FADER TURN, for every surface that edits a level. Five used to step
 * the same key five different ways (the session strip, Shift+Volume, the
 * SOUND + CONFIG knob, and the sound menu's Volume row on both a chain slot
 * and a Move bus) — Josh, 2026-09-11: "can we apply the same to shift+volume
 * track volume shortcut, volume item in sound menu, and volume cell in
 * sound+cnfg?". Each surface keeps its OWN throw (`detentsPerThrow`: how many
 * detents cross the whole fader there), so crossing it takes as many turns as
 * it always did; only WHERE those detents land changes. */
export function faderStep(gain, detents, detentsPerThrow) {
    const N = detentsPerThrow;
    /* ⭑ QUANTISED TO THIS SURFACE'S DETENT GRID, on TRAVEL. Every result sits
     * exactly on k/N of the throw, so +n then -n returns to the same k — no
     * creep, however long you wiggle it. It also re-seats a value that arrived
     * from elsewhere (another surface's grid, or the five-decimal wire) onto
     * this one on the first detent. Measured over 40/128/200-detent throws:
     * zero drift, silence-to-top in exactly N steps, no readout stalls.
     * ⚠ Unity sits at travel 0.80, so it lands ON the grid only when 0.8*N is
     * an integer — a surface whose throw is not a multiple of 5 cannot dial
     * exactly 0.0 dB. That is why Shift+Volume's throw is 130, not 128. */
    let t = Math.round((faderGainToTravel(gain) + detents / N) * N) / N;
    if (t <= 0) return 0;             /* a fader bottoms out at true silence */
    if (t > 1) t = 1;
    return faderTravelToGain(t);
}

/* How a fader level is WRITTEN — to the engine and to automation lanes.
 *
 * ⚠⚠ NOT `.toFixed(3)`, which every level write used. Three decimals of GAIN
 * were fine for a linear 0..2 law and are wrong for a fader, which spends the
 * bottom of its throw on tiny gains: -65 dB is 0.00056, written as "0.001",
 * which the engine plays at -60 dB. Measured over the 510-detent throw, 103
 * detents (20%) were written more than 0.05 dB off — worst 5.9 dB — so the
 * readout could say one level while the engine played another. Five decimals
 * take that to 6 detents and 0.07 dB, all at the very bottom. */
export function faderWire(g) {
    return (g > 0 ? g : 0).toFixed(5);
}

/* What the strip PRINTS. ⚠ A fader law and a `1.00x` readout cannot coexist:
 * measured over the 510-detent throw, 41 detents (8% of travel) all read
 * "0.00x" while still making sound and 28 more read "0.01x", because two
 * decimal places of amplitude have their resolution exactly where the fader
 * law does not. dB is both legible across the whole throw and what a mixer
 * shows anyway. */
export function faderFormatDb(g) {
    if (!(g > 0)) return '-inf';
    const db = 20 * Math.log10(g);
    if (db <= -70) return '-inf';
    return (db > 0 ? '+' : '') + db.toFixed(1);
}

/* SHIFT+VOLUME — ONE gesture with TWO owners: ui_tick's drain outside a sound
 * screen, sound mode's onVolumeTurn on one. They share the throw and the card
 * text from here, because the first fader-law pass converted only the first
 * owner and left sound mode stepping linearly and printing "0.50x" (Josh, on
 * the device, 2026-09-11). 130 not 128: see faderStep — 0.8 x 130 = 104 puts
 * exactly 0.0 dB on a detent. */
export const SHIFT_VOL_THROW = 130;
export function trackLevelCardText(track, gain) {
    return 'Tr ' + (track + 1) + '  LEVEL  ' + faderFormatDb(gain);
}

/* ── THE PAGE LAW (Josh, 2026-09-13): macros and the mixer's pan/sends feel
 * like the GENERATED MODULE EDITOR's knobs — nusaw's own pages ────────────
 * "if I map nusaw detune to a macro, it requires a lot more wrist movement to
 * sweep the full range than the param pages detune knob."
 *
 * The pages run the shared knob engine's Movy model (src/shared/knob_engine.mjs
 * knobStep): a continuous knob moves a fixed FRACTION of its own range per
 * detent — MIN_STEP_RANGE_FRAC × ARC_DELTA_SCALE = 0.5 %, so ~200 detents
 * bottom to top whatever the units — with NO time-based acceleration; an int
 * moves at least a whole unit per detent, and a NARROW int (2..16 values) or
 * any list takes ENUM_DELTA_DIV detents a step; Shift is FINE (a tenth of the
 * step, the gate lifted). A macro on the same parameter used sound mode's own
 * 255-positions-×-2-detents table — 510 detents, 2.5× the wrist — the
 * "slow-knob law" copied for the second time ([[schwung-canvaskit-continuous-
 * cell-default-is-the-slow-law]]). The constants are IMPORTED from the engine
 * rather than copied a third time, so a retune upstream retunes these too.
 *
 * Surfaces on this law: chain-param macro legs, the multi-target / SnapMorph
 * knob's own position, and pan / send A / send B on the SOUND + CONFIG bank
 * and the session strips. NOT on it: volume (the fader law, "great already"),
 * davebox's own bank pages (the time-divisor curve Josh judged right), the
 * pick/deliberate classes. */
import { MIN_STEP_RANGE_FRAC, ARC_DELTA_SCALE, ENUM_DELTA_DIV, NARROW_RANGE_MAX,
         MID_RANGE_MAX, MID_DELTA_DIV }
    from '/data/UserData/schwung/shared/knob_engine.mjs';
/* The one order every name list uses: case-insensitive, digits as numbers. */
import { compareNames } from '/data/UserData/schwung/shared/name_sort.mjs';
export const PAGE_KNOB = Object.freeze({
    frac: MIN_STEP_RANGE_FRAC * ARC_DELTA_SCALE,      /* of the range, per detent (0.005) */
    positions: Math.round(1 / (MIN_STEP_RANGE_FRAC * ARC_DELTA_SCALE)),   /* 200 */
    enumDiv: ENUM_DELTA_DIV,                          /* detents per list step / narrow-int unit */
    midMax: MID_RANGE_MAX,                            /* ...and up to here it is a value you land on */
    narrowMax: NARROW_RANGE_MAX,                      /* an int range this narrow steps like a list */
    fine: 0.1,                                        /* Shift: a tenth of the step */
});
/* A continuous parameter's per-detent step. */
export function pageFloatStep(min, max) { return (max - min) * PAGE_KNOB.frac; }
/* An int's per-detent step: the engine's perDetentStep — at least the declared
 * step (or 1), at least 1 % of the range, halved for the arc, rounded, never 0. */
export function pageIntStep(min, max, declared) {
    const d = (declared > 0) ? declared : 1;
    return Math.max(1, Math.round(Math.max(d, (max - min) * MIN_STEP_RANGE_FRAC) * ARC_DELTA_SCALE));
}
/* Detents per int step — the engine's detentsPerStep: a narrow range (2..16)
 * is a choice, and the band above it (17..48: transposes, bend ranges) is a
 * value you land on, so both take the list's detents; wider is one a detent. */
export function pageIntDetents(min, max) {
    const r = max - min;
    if (r >= 2 && r <= NARROW_RANGE_MAX) return ENUM_DELTA_DIV;
    if (r > NARROW_RANGE_MAX && r <= MID_RANGE_MAX) return MID_DELTA_DIV;
    return 1;
}

export const SESS_KNOB_MODES = [
    /* ⚠ `sweep` is VOLUME's alone: the encoder counts a full 0..max sweep should
     * cost, overriding the universal SWEEP_UNITS. Josh judged the universal rate
     * right for pan and the sends and WRONG here, on hardware — a fader wants
     * travel where a pan wants reach. 510 is the pre-2026-08-26 feel he asked to
     * keep, measured at 511 counts. */
    /* ⭑ `fader: true` swaps the LAW, not the rate: the knob still spends
     * `sweep` detents crossing the throw and still runs ccKnobDelta's curve —
     * what changes is where those detents land. See THE FADER LAW above. */
    { key: 'volume', label: 'VOLUME', short: 'Vol', widget: 'vbar',   def: 1.0, max: SLOT_LEVEL_MAX,
      units: 200, sweep: 510, fader: true,
      fmt: (v) => faderFormatDb(v) },
    { key: 'pan',    label: 'PAN',    short: 'Pan', widget: 'arcbip', def: 0.5, max: 1.0,
      units: 200,
      fmt: (v) => { const pct = Math.round((v - 0.5) * 200); return pct === 0 ? 'C' : pct < 0 ? Math.abs(pct) + 'L' : pct + 'R'; },
      snap: 0.5, snapZone: 0.02 },
    { key: 'send_a', label: 'SEND A', short: 'SndA', widget: 'arc',    def: 0.0, max: 1.0,
      units: 100,
      fmt: (v) => Math.round(v * 100) + '%' },
    { key: 'send_b', label: 'SEND B', short: 'SndB', widget: 'arc',    def: 0.0, max: 1.0,
      units: 100,
      fmt: (v) => Math.round(v * 100) + '%' },
    /* (The SESSION FX gateway — a click door at the end of the walk — left
     * 2026-10-04: the plain click is the Session map, whose FX pads open the
     * buses; Shift + Note/Session still opens the list.) */
    /* THE CHANNEL STRIP (ui_strip.mjs; Josh, 2026-11-15: "2 new mixer banks:
     * EQ, and Compress ... EQ is 4 pages - Low, Mid, Mid Freq, High", "just jog
     * to switch pages"): the four EQ bands are four modes in a row (the EQ pad
     * opens them, the jog walks them), then COMPRESS. Each steps on the strip's
     * own grid (stripStep: 0.5 dB a detent, the gains' centre detent). */
    ...STRIP_SPECS.map((sp, k) => ({ key: sp.key, label: sp.sess, short: sp.label, name: sp.name, widget: sp.widget,
                                     def: sp.def, min: sp.min, max: sp.max, step: sp.step, detent: sp.detent,
                                     units: Math.round((sp.max - sp.min) / sp.step),
                                     fmt: sp.fmt, strip: true, eq: k < 4 })),
];
/* One step = one of THIS mode's own units. Derived from the declaration, never
 * written per mode, so a mode cannot drift to a different feel — and the unit is
 * now a number the user can actually see change. */
for (const m of SESS_KNOB_MODES) if (m.step === undefined) m.step = m.max / m.units;
/* The strip's modes: the first EQ band (the EQ pad), and COMPRESS. */
export const SESS_EQ_MODE0  = SESS_KNOB_MODES.findIndex((m) => m.key === 'eq_low');
export const SESS_EQ_PAGES  = SESS_KNOB_MODES.filter((m) => m.eq).length;
export const SESS_COMP_MODE = SESS_KNOB_MODES.findIndex((m) => m.key === 'comp');
export const sessModeIsEq = (i) => !!(SESS_KNOB_MODES[i] && SESS_KNOB_MODES[i].eq);
/* S.sessVolLevel holds -1 for "not read yet", so a level that goes below zero
 * (an EQ gain, -15..15 dB) is held OFFSET by its minimum: stored = value - min,
 * always >= 0. Every reader and writer of the cache converts at the edge. */
export const sessLevelReal  = (mode, stored) => stored + ((mode && mode.min < 0) ? mode.min : 0);
export const sessLevelStore = (mode, v) => v - ((mode && mode.min < 0) ? mode.min : 0);
/* Derived, never hand-mirrored — these used to be two literal arrays beside the
 * table above, which is one edit away from a mode writing another mode's key. */
export const SESS_KNOB_KEYS     = SESS_KNOB_MODES.map(m => m.key);
export const SESS_KNOB_DEFAULTS = SESS_KNOB_MODES.map(m => m.def);
export function engineGetSlotParam(slot, key) {
    return shadow_get_param(slot, 'slot:' + key);
}

export function engineSetSlotParam(slot, key, val) {
    return shadow_set_param(slot, 'slot:' + key, String(val));
}

/* Bytes of transient writes the host has not applied yet. */
export function engineWritesQueued() { return shadow_param_lane_used(); }

/* CHAIN-level params whose key carries its own namespace (knob_N_*, lfoN:*):
 * passed through BARE — the chain host owns these keys directly, they are not
 * in the slot: namespace. The knob/LFO editors (P7 absorb) read and write the
 * exact keys the host's editors did. */
export function engineGetChainParam(slot, key) {
    return shadow_get_param(slot, key);
}

/* Several FULL chain keys (`<comp>:<param>`) in one bulk round trip, for the
 * param-pages grid's value rotation. Aligned with `keys`; an entry is null
 * when the host could not resolve that key (the caller reads it singly).
 * Returns null — read everything singly — when the bulk read failed, or when
 * every key came back empty (a module with no get_param readback, or one still
 * loading). Either backs off per slot+component for BULK_DEAD_RETRY laps, so a
 * dead bulk read is not paid every lap and a loading one is tried again. */
const bulkDeadChain = new Map();       /* slot+comp -> laps left before trying again */
const BULK_DEAD_RETRY = 64;
export function engineGetChainParams(slot, keys) {
    if (!keys.length) return [];
    const memo = slot + '\u0000' + String(keys[0]).split(':')[0];
    const left = bulkDeadChain.get(memo);
    if (left !== undefined) {
        if (left > 0) { bulkDeadChain.set(memo, left - 1); return null; }
        bulkDeadChain.delete(memo);          /* a load may have been in progress: ask again */
    }
    const out = [];
    for (let i = 0; i < keys.length; i += BULK_MAX) {
        const chunk = keys.slice(i, i + BULK_MAX);
        let vals = null;
        try { const r = shadow_get_params(slot, 'chain:', bulkEncode(chunk)); vals = r ? bulkDecode(String(r)) : null; }
        catch (e) { vals = null; }
        if (!vals || vals.length !== chunk.length) { bulkDeadChain.set(memo, BULK_DEAD_RETRY); return null; }
        for (const v of vals) out.push(v);
    }
    if (out.every((v) => v === '' || v === null || v === undefined)) { bulkDeadChain.set(memo, BULK_DEAD_RETRY); return null; }
    return out;
}

export function engineSetChainParam(slot, key, val) {
    return shadow_set_param(slot, key, String(val));
}

/* Link Audio rebuild is DERIVED from track routing, never a user setting.
 *
 * A track routed to Move plays a Move instrument, and dAVEBOx owns that
 * instrument's audio: it comes back through the corresponding Move FX bus so it
 * can be levelled, effected and sent like anything else. That return path only
 * exists under the Link Audio rebuild, so the rebuild must be on exactly when
 * at least one track is routed to Move — which is a fact we already have, not a
 * question to ask the user. This replaces the "Move->Schwung" Global Settings
 * row, which was a technical toggle for something the routing already implies.
 *
 * Idempotent and cheap (one param write only when the answer changes), so it is
 * safe to call from every path that can alter routing, which is the point: the
 * flag must never disagree with the routes.
 */
let lastLinkAudioRouting = null;
/* Set only on a call that just turned routing ON (including the first sync
 * after invalidateLinkAudioRoutingCache(), where "just" means "as far as this
 * process knows") — the caller uses it to decide whether the Link-disabled
 * warning is due, without re-deriving the transition itself. */
let linkAudioRoutingJustTurnedOn = false;
export function syncLinkAudioRoutingFromRoutes(routes) {
    let wanted = 0;
    for (let t = 0; t < routes.length; t++) {
        if (routes[t] === 1 /* ROUTE_MOVE */) { wanted = 1; break; }
    }
    if (wanted === lastLinkAudioRouting) {
        linkAudioRoutingJustTurnedOn = false;
        return wanted;
    }
    linkAudioRoutingJustTurnedOn = (wanted === 1 && lastLinkAudioRouting !== 1);
    lastLinkAudioRouting = wanted;
    shadow_set_param(0, 'master_fx:link_audio_routing', String(wanted));
    return wanted;
}

/* True only immediately after a syncLinkAudioRoutingFromRoutes() call that
 * turned the rebuild on — read it right after calling sync, before anything
 * else can call sync again and overwrite it. */
export function linkAudioRoutingJustEnabled() {
    return linkAudioRoutingJustTurnedOn;
}

/* Force the next sync to write even if the value looks unchanged — used after a
 * project load, where the host's flag belongs to the PREVIOUS project and our
 * cached copy would otherwise suppress the correcting write. */
export function invalidateLinkAudioRoutingCache() {
    lastLinkAudioRouting = null;
}

/* Schwung->Link is a PROJECT setting (Josh, 2026-12-05): S.schwungLink is
 * saved in the UI sidecar and this pushes it to the host, which owns the
 * publisher. Called on every restore (load, new, damaged sidecar) and on every
 * change from Project Settings, so the host's flag always belongs to the
 * project on screen, never to the one before it. Unconditional on purpose: a
 * write of the same value is cheap, and a cache here could hide the previous
 * project's value exactly as invalidateLinkAudioRoutingCache() guards against. */
export function setSchwungLinkPublish(on) {
    shadow_set_param(0, 'master_fx:link_audio_publish', on ? '1' : '0');
}

/* Flush chain state to disk. shadow_ui.js defines this global and it already
 * persists slot volumes/channels/mute/solo, so no host change was needed to
 * make slot level survive a reboot. Synchronous file write — call it at the END
 * of a gesture. */
export function engineSaveState() {
    return !!shadow_save_state_now();
}

/* ---- which host build are we on? ----
 *
 * There is only one. davebox ships inside dbxhost, in the same deliverable, built
 * and deployed together — so "which host" has no second answer to distinguish and
 * the question is gone rather than answered.
 *
 * What used to be here: a host_build_info() probe returning UPSTREAM_DEFAULTS when
 * absent, a HOST_CONTRACT_MIN handshake, and engineUnderDaveboxHost(). All of it
 * existed because davebox and the host were separate repos, so a change spanning
 * both was two commits with nothing tying them together and a new davebox could
 * land on an old host. Merging the repos is what made that unrepresentable; see
 * docs/UPSTREAM.md and the CLAUDE.md invariant: if the code is in the tree, the
 * feature exists.
 *
 * ⚠ Do NOT reintroduce a probe here for a param-key NAMESPACE. `fx3:` and
 * `send_fx:a:` are routed prefixes, not bindings, so no typeof can see them — the
 * historical bug was rows whose reads returned nothing and whose writes vanished,
 * silently. The reason that cannot happen now is not a better probe; it is that
 * the host routing those prefixes is the only host there is. */

/* Audio-FX blocks routed in a slot chain. Pinned against the host's
 * CHAIN_COMPONENTS fxN list by tests/host/test_slot_fx_blocks_matches_js.sh —
 * change both together. */
export const SLOT_FX_BLOCKS = 4;

/* Chain slots the host renders — NOT the same axis as SLOT_FX_BLOCKS above
 * (that is FX blocks WITHIN one slot). Pinned against the host's four
 * declarations by tests/host/test_slot_count_is_single_sourced.sh.
 *
 * ⚠ Everything that addresses a slot must derive from this. The old idiom was
 * `& 3`, which is not a bounds check — it ALIASES, so a track addressed to a
 * slot outside the range plays into the wrong chain with no error anywhere.
 * Use slotIndex() to sanitise a value that arrives from state, the wire, or a
 * user edit. */
export const CHAIN_SLOTS = 8;

/* Sanitise a slot index: clamp into range rather than wrap. A clamp is wrong
 * in a visible, bounded way; a wrap is wrong in an invisible way (slot 4
 * silently becoming slot 0 is indistinguishable from a correct slot 0). */
export function slotIndex(v) {
    const n = v | 0;
    if (n < 0) return 0;
    return n >= CHAIN_SLOTS ? CHAIN_SLOTS - 1 : n;
}

/* `slotLetter` (A, B, C, ...) lived here until the track gained ownership of
 * its instrument: the slot stopped being a user-facing concept, so there is
 * nothing left to letter. `slotIndex` stays — it sanitises an index the DSP
 * still carries. */

/* ---- Move FX buses: the OTHER kind of mixer position ----
 *
 * A Move-routed track plays one of Move's own instruments, and that
 * instrument's audio comes back through the matching Move FX bus. So the bus is
 * a track's mixer position exactly as a chain slot is — its level, sends, mute
 * and solo are the track's, and every screen that addresses one addresses it
 * through the key builders here.
 *
 * ⚠ The bus number is WHICH MOVE INSTRUMENT the track plays — i.e. its CHANNEL,
 * which is what the Instrument row (`Move 1`-`Move 4`) sets. It is NOT the track
 * index: track 6 can play `Move 2` and must then address BUS 2. Reading the
 * index would open a different instrument's strip, silently.
 *
 * ⚠ `move_fx:` keys are 1-BASED and ignore the slot argument of
 * engineGet/engineSet entirely — pass 0 and read the bus out of the key.
 *
 * Clamped, not wrapped, for slotIndex's reason: a Move-routed track parked on
 * channel 9 has no fifth bus, and bus 4 is wrong in a visible way. */
export const MOVE_BUSES = 4;
export function moveBusForChannel(ch) {
    const n = ch | 0;                       /* 1-based here (0-based in the DSP) */
    return n < 1 ? 1 : (n > MOVE_BUSES ? MOVE_BUSES : n);
}
/* The component half of a bus key, for engineGet/engineSet(0, comp, key). */
/* THE SESSION STRIP'S AUTOMATION TARGETS (Josh, 2026-09-04: "make session
 * view mix params automatable"): the same parameters SOUND + CONFIG automates.
 * Returns [{slot, fullKey, target}] — a Move bus's `move_fx:N:<key>` on slot 0,
 * a MIDI track's `cc:7` / `cc:10` (raw, slot 'midi'), or every chain slot of
 * a Schwung track (`<s>:slot:<key>` per slot in its mask). Empty when the
 * strip has no position in this mode. */
export function sessStripTargets(S, t, key) {
    const out = [];
    const bus = S.sessVolBus[t] | 0;
    if (bus > 0) {
        const fk = moveBusComp(bus) + ':' + key;
        out.push({ slot: 0, fullKey: fk, target: '0:' + fk });
        return out;
    }
    if (S.trackRoute[t] === 2) {
        if ((S.trackMidiTo[t] | 0) > 0) return out;
        const tg = key === 'volume' ? 'cc:7' : key === 'pan' ? 'cc:10' : null;
        if (tg) out.push({ slot: 'midi', fullKey: tg, target: tg });
        return out;
    }
    if (S.trackRoute[t] !== 0) return out;
    const m = S.sessVolSlots[t] | 0;
    for (let s = 0; s < CHAIN_SLOTS; s++)
        if (m & (1 << s)) out.push({ slot: s, fullKey: 'slot:' + key, target: s + ':slot:' + key });
    return out;
}

export function moveBusComp(bus) {
    return 'move_fx:' + bus;
}
export function moveBusPrefix(bus) {
    return moveBusComp(bus) + ':';
}

/* Send FX buses (send_fx:a: / send_fx:b:) — routed by this host. */
export const HAS_SEND_FX = true;

/* The install this host owns. Still a literal rather than something discovered:
 * it names a path the module composes for the DSP and the exit/project scripts.
 * ⚠ Pinned by standalone/scripts/check-config.sh against config.sh's DBX_DIR —
 * change one and the CI gate names the other. */
export const DAVEBOX_HOST_DIR = '/data/UserData/daveboxSA';

/* Runtime claim on the master volume knob: suppresses CC 79 + touch note 8 from
 * reaching Move firmware, so the knob can mean something else without Move also
 * moving its master level and covering the screen with its overlay. Requires
 * the host's host_vol_block (fork). Gated on typeof so an unpatched host simply
 * doesn't claim it — the editor still works, Move's volume just moves too. */
export function engineVolBlock(on) {
    host_vol_block(on ? 1 : 0);
    return true;
}

/* Batched reads. shadow_get_params(slot, key, value) exists but its wire format
 * is defined shim-side and undocumented in the JS contract, so this loops for
 * now. Callers already treat it as one call, so switching to the bulk path
 * later is a change to this function alone. */
/* One `chain:` BULK_GET per ≤60 keys (the shim caps a bulk at 64 items): the
 * wire form is "<n>\n" then n × "<len>\n<bytes>", both ways; lengths are
 * BYTES, so a value with non-ASCII is measured as UTF-8. A null answer (a
 * mailbox timeout, an old host) falls back to one read per key — correct,
 * just slow, and logged once. */
const BULK_MAX = 60;
function utf8Len(s) { let n = 0; for (let i = 0; i < s.length; i++) { const c = s.charCodeAt(i); if (c < 0x80) n += 1; else if (c < 0x800) n += 2; else if (c >= 0xD800 && c <= 0xDBFF) { n += 4; i++; } else n += 3; } return n; }
function bulkEncode(items) { let s = items.length + '\n'; for (const it of items) s += utf8Len(it) + '\n' + it; return s; }
/* The decoder is the host's (src/shared/snapshot.mjs): ONE reader of the
 * bulk-GET wire, shared with the host autosave, so `?` (unresolved) reads as
 * null on both sides and cannot drift. */
export function bulkDecodeForTest(blob) { return bulkDecode(blob); }
let bulkGetWarned = false;
/* Components whose bulk answers came back entirely empty — the host cannot
 * resolve that prefix, so go straight to the single-request path for them.
 * ⚠ Separate from bulkGetWarned: consuming that flag here would have silenced
 * the log for a later, genuine mailbox failure, which is a different fault. */
const bulkEmptyComps = Object.create(null);
export function engineGetMany(slot, comp, keys) {
    const out = {};
    for (let i = 0; i < keys.length; i += BULK_MAX) {
        const chunk = keys.slice(i, i + BULK_MAX);
        const full = chunk.map((k) => comp + ':' + k);
        let vals = null;
        try { const r = shadow_get_params(slot, 'chain:', bulkEncode(full)); vals = r ? bulkDecode(String(r)) : null; }
        catch (e) { vals = null; }
        /* ⚠ A COUNT MATCH IS NOT AN ANSWER. The host's bulk handler leaves an
         * unresolved key's value EMPTY while still emitting the right number of
         * items, so a whole chunk of keys the host cannot resolve arrives as a
         * well-formed reply full of "" — and this fallback never ran. That is
         * how every Move-bus level (move_fx:N:volume/pan/send_a/send_b) went
         * missing from snapshots for a day: parseFloat("") is NaN, and the
         * caller dropped it (device, Josh 2026-09-06).
         *
         * The host now resolves those keys, so this is the guard rather than
         * the fix. ALL-empty is the signal: a real chunk of levels reads
         * "0.000", never "" — a param at zero still answers. One key coming
         * back empty is a legitimately empty value and is left alone; every key
         * coming back empty means the host did not understand the prefix, and
         * the per-key path (which goes through the single-request handler, a
         * different and more complete resolver) is worth the round trips. */
        if (vals && vals.length === chunk.length) {
            /* ⭐ THE HOST NOW SAYS WHICH KEYS IT COULD NOT RESOLVE (a `?` item),
             * so those and only those take the single-request path — which goes
             * through a different and more complete resolver. Before this the
             * only signal was "the WHOLE chunk came back blank", so a chunk that
             * mixed resolvable and unresolvable keys silently dropped the
             * second kind. That mixture is exactly what a bus component is. */
            let unresolved = 0;
            for (let j = 0; j < chunk.length; j++) if (vals[j] === null) unresolved++;
            if (unresolved > 0 && unresolved < chunk.length) {
                for (let j = 0; j < chunk.length; j++) {
                    out[chunk[j]] = (vals[j] === null) ? engineGet(slot, comp, chunk[j]) : vals[j];
                }
                continue;
            }
            const allEmpty = chunk.length > 0 && vals.every((v) => v === '' || v === null || v === undefined);
            if (!allEmpty) { for (let j = 0; j < chunk.length; j++) out[chunk[j]] = vals[j]; continue; }
            /* ⚠ MEMOISED PER COMPONENT, because this sits on the recall path.
             * A module that declares chain_params but implements get_param
             * readback for none of them — the documented davebox trap — makes
             * EVERY chunk all-empty, and paramsCapture reads up to 60 keys per
             * component across 7 components and 8 tracks. Unmemoised that is
             * ~60 x 2.9 ms per component per take, re-paid on every take, and a
             * take is the before-image of every recall. Learn it once. */
            if (bulkEmptyComps[comp]) { for (const k of chunk) out[k] = engineGet(slot, comp, k); continue; }
            bulkEmptyComps[comp] = true;
            console.log('[engine] bulk GET answered every key EMPTY for "' + comp + '" — falling back per key from now on');
        }
        if (!bulkGetWarned) { bulkGetWarned = true; console.log('[engine] chain bulk GET unavailable — reading one key at a time'); }
        for (const k of chunk) out[k] = engineGet(slot, comp, k);
    }
    return out;
}

export function engineSetMany(slot, comp, pairs) {
    for (const k in pairs) engineSet(slot, comp, k, pairs[k]);
    return true;
}

/* ---- module lifecycle ---- */

/* The abbreviation a module declares, by the host's rule — `abbrev` from its
 * module.json, else the first two characters uppercased, else "--".
 *
 * ⚠ THIS IS THE HOST'S RULE, COPIED DELIBERATELY (shadow_ui.js getModuleAbbrev).
 * davebox's module editor is the host's, and its header asks for this string;
 * answering with something davebox invented — `moduleId.toUpperCase()` was the
 * placeholder — renders a header stock would not render, which is a difference
 * in the one place the whole integration claims there is none.
 *
 * ⭑ Cached on first scan of each category, like the host's own
 * moduleAbbrevCache, because the header asks once per redraw. */
const MODULE_ABBREV = {};
const MODULE_NAME = {};
export function engineNoteModuleAbbrevs(list) {
    for (const m of (list || [])) {
        if (m && m.id && m.abbrev) MODULE_ABBREV[String(m.id).toLowerCase()] = m.abbrev;
        if (m && m.id && m.name) MODULE_NAME[String(m.id).toLowerCase()] = String(m.name);
    }
}
/* The name a generator declares (module.json `name`), learned at the same scan
 * as its mark; the id when it declares none. One scan is made here if none has
 * run yet this session — a name asked for before any picker was opened. */
let _genNamesScanned = false;
export function engineGeneratorName(moduleId) {
    if (!moduleId) return '';
    const lower = String(moduleId).toLowerCase();
    if (!MODULE_NAME[lower] && !_genNamesScanned) { _genNamesScanned = true; engineListModules('synth'); }
    return MODULE_NAME[lower] || String(moduleId);
}
/* The same for any component's module (a MIDI FX, an audio FX): its declared
 * name, learned from one scan of that component's folder, else the id. */
const _namesScanned = {};
export function engineModuleName(moduleId, comp) {
    if (!moduleId) return '';
    if (comp === 'synth') return engineGeneratorName(moduleId);
    const lower = String(moduleId).toLowerCase();
    const spec = COMPONENTS[comp];
    if (!MODULE_NAME[lower] && spec && !_namesScanned[spec.scanDir]) { _namesScanned[spec.scanDir] = true; engineListModules(comp); }
    return MODULE_NAME[lower] || String(moduleId);
}
/* A module's NAME wherever the UI names one (Josh, 2026-11-09: "anywhere we
 * use module names, we should use the full module name (shortened to fit
 * whatever space there is for it if necessary)") — the declared name from its
 * module.json, whatever component it is; the id until a scan has seen it.
 * The fitting is the drawer's: it knows the room. */
export function engineModuleDisplayName(moduleId) {
    if (!moduleId) return '';
    const lower = String(moduleId).toLowerCase();
    if (!MODULE_NAME[lower] && !_genNamesScanned) { _genNamesScanned = true; engineListModules('synth'); }
    for (const comp in COMPONENTS) {
        if (MODULE_NAME[lower]) break;
        const spec = COMPONENTS[comp];
        if (spec && !_namesScanned[spec.scanDir]) { _namesScanned[spec.scanDir] = true; engineListModules(comp); }
    }
    return MODULE_NAME[lower] || String(moduleId);
}
export function engineModuleAbbrev(moduleId) {
    if (!moduleId) return '--';
    const lower = String(moduleId).toLowerCase();
    /* The declared mark is learned at a scan. Before one had run this session
     * the header fell back to the id's first two letters — [NU] for NuSaw,
     * whose mark is NS — and flipped to [NS] once anything opened a picker.
     * One scan, as engineGeneratorName makes for the name. */
    if (!MODULE_ABBREV[lower] && !_genNamesScanned) { _genNamesScanned = true; engineListModules('synth'); }
    return MODULE_ABBREV[lower] || String(moduleId).substring(0, 2).toUpperCase();
}

export function engineLoadedModule(slot, comp) {
    return shadow_get_param(slot, moduleReadKey(comp)) || '';
}
/* The same read, but a failed one is null rather than "" — for a caller
 * that must not mistake "could not tell" for "no module there". */
export function engineLoadedModuleOrNull(slot, comp) {
    const v = shadow_get_param(slot, moduleReadKey(comp));
    return (v === null || v === undefined) ? null : String(v);
}

export function engineLoadModule(slot, comp, moduleId) {
    return shadow_set_param(slot, comp + ':module', String(moduleId));
}

/* Scan the filesystem for modules valid in this component. Returns
 * [{id, name, path}] sorted by name. A leading NONE entry is the caller's job. */
export function engineListModules(comp) {
    const spec = COMPONENTS[comp];
    const result = [];
    if (!spec) return result;
    const dir = MODULES_BASE + '/' + spec.scanDir;
    try {
        /* os.readdir returns [names, errno] — the array is element 0. */
        const res = os.readdir(dir);
        const entries = res && res[0];
        if (!entries || !entries.length) return result;
        for (const entry of entries) {
            if (entry === '.' || entry === '..') continue;
            try {
                const raw = host_read_file(dir + '/' + entry + '/module.json');
                if (!raw) continue;
                const json = JSON.parse(raw);
                const ct = json.component_type ||
                           (json.capabilities && json.capabilities.component_type);
                if (ct !== spec.type) continue;
                result.push({
                    id:   json.id || entry,
                    name: json.name || entry,
                    /* ⭑ The module's OWN two-or-three letter mark, which is what
                     * the host's header shows and therefore what davebox's
                     * module editor must show to read the same. Carried from
                     * the scan because that is the only place module.json is
                     * open; the fallback (first two chars, uppercased) is the
                     * host's own, in getModuleAbbrev. */
                    abbrev: json.abbrev || '',
                    path: dir + '/' + entry + '/' + (json.dsp || 'dsp.so'),
                });
            } catch (e) { /* skip unreadable/!json module dirs */ }
        }
    } catch (e) { /* missing category dir = no modules of this type */ }
    result.sort((a, b) => compareNames(a.name, b.name));
    engineNoteModuleAbbrevs(result);   /* the header's mark, learned at the scan */
    return result;
}

/* ---- canvaskit bank structure ----
 *
 * Modules built on schwung-canvaskit ship a generated canvas.js whose config is
 * a HAND-AUTHORED bank layout: bank order, which params group together, 4-char
 * labels chosen to fit, and which banks are envelopes. That is strictly better
 * information than our own walk can derive, because it is intent rather than
 * inference — so where a module publishes it, we use it.
 *
 * The config lives inside the generated file's IIFE and is not exported, but
 * the kit attaches its internals to the overlay it does export:
 *   globalThis.bank_editor._test = { BANKS, JUMP_SECTIONS, CONFIG, ... }
 * `_test` is the kit's own test surface, NOT a published contract — a kit
 * version bump could rename it. Every read below is therefore defensive and
 * returns null on anything unexpected, so a rename degrades to our derived
 * layout instead of breaking the editor.
 *
 * ⚠ THE HAZARD: shadow_load_ui_module evaluates the script into the SHARED
 * QuickJS globalThis — the one davebox's own init/tick/onMidiMessage* live on.
 * A module UI script may assign those. shadow_ui saves and restores them around
 * every load for exactly this reason; not doing so would stop davebox ticking.
 * Restore has to honour whether the property EXISTED, not just its value. */
function moduleDirFor(comp, moduleId) {
    const spec = COMPONENTS[comp];
    if (!spec || !moduleId) return '';
    const base = MODULES_BASE + '/' + spec.scanDir;
    /* Directory name usually IS the id, but module.json is the authority — a
     * mismatch would otherwise silently find no canvas. */
    const direct = base + '/' + moduleId;
    try {
        const raw = host_read_file(direct + '/module.json');
        if (raw && JSON.parse(raw).id === moduleId) return direct;
    } catch (e) { /* fall through to the scan */ }
    try {
        const res = os.readdir(base);
        const entries = (res && res[0]) || [];
        for (const entry of entries) {
            if (entry === '.' || entry === '..') continue;
            try {
                const raw = host_read_file(base + '/' + entry + '/module.json');
                if (raw && JSON.parse(raw).id === moduleId) return base + '/' + entry;
            } catch (e) { /* skip */ }
        }
    } catch (e) { /* no category dir */ }
    return '';
}

/* ⭐ A MODULE'S HELP (upstream #372, ported to dAVEBOx's own Module page):
 * `<module dir>/help.json` = { title, children: [ { title, lines: [...] } |
 * { title, children: [...] } ] }. Returns { title, children }, or null
 * when the module has none — missing, unreadable, malformed, or empty all mean
 * "no Module Help row", and none of them may break the Module page.
 *
 * Read ONCE per module per session and cached, misses included: the Module
 * page's rows are rebuilt on every draw, and a module cannot change under a
 * running session (installing one restarts the host). */
const _helpCache = Object.create(null);
export function engineModuleHelp(comp, moduleId) {
    if (!moduleId || /[\/]|\.\./.test(moduleId)) return null;
    const key = comp + ':' + moduleId;
    if (key in _helpCache) return _helpCache[key];
    let out = null;
    try {
        /* ⚠ A bus block is named with its bus in front — `master_fx:fx1`,
         * `send_fx:a:fx2` — and COMPONENTS knows only the block (`fx1`). The
         * module lives in the same category dir either way. */
        const block = String(comp).slice(String(comp).lastIndexOf(':') + 1);
        const dir = moduleDirFor(block, moduleId);
        const path = dir ? dir + '/help.json' : '';
        if (path && host_file_exists(path)) {
            const doc = JSON.parse(host_read_file(path) || '');
            if (doc && Array.isArray(doc.children) && doc.children.length > 0)
                out = { title: String(doc.title || moduleId), children: doc.children };
        }
    } catch (e) {
        console.log('help: unreadable help.json for ' + moduleId + ' (' + e + ')');
    }
    _helpCache[key] = out;
    return out;
}

/*
 * A module-supplied CARD DRAWER for one parameter, or null.
 *
 * The knob grid lets a parameter name a drawer that paints a small card over
 * the page while its knob is turned — for values that only mean something as a
 * picture. Resolving the script needs the module`s directory and the host
 * loader, so the grid asks its consumer and we answer here.
 *
 * ⚠ THE SAME SHARED-GLOBALS HAZARD as engineLoadKitStructure above, plus one
 * more name: the card`s own export is arbitrary, so it is saved and restored
 * too. Evaluating a module script into the shared globalThis is how davebox
 * would stop ticking.
 *
 * ⚠ Called from the GESTURE, never the draw — page_controller warms it on
 * touch and caches the answer, including a null. shadow_load_ui_module has no
 * cache, so a load per frame would evaluate the script sixty times a second.
 */
export function engineLoadCardScript(comp, moduleId, scriptRef, exportRef) {
    if (!scriptRef || !exportRef) return null;
    const dir = moduleDirFor(comp, moduleId);
    if (!dir) return null;
    const path = scriptRef.startsWith('/') ? scriptRef : dir + '/' + scriptRef;
    if (!host_file_exists(path)) return null;

    const G = globalThis;
    const NAMES = ['init', 'tick', 'onMidiMessageInternal', 'onMidiMessageExternal',
                   exportRef];
    const had = {}, saved = {};
    for (const n of NAMES) {
        had[n] = Object.prototype.hasOwnProperty.call(G, n);
        saved[n] = G[n];
    }

    let out = null;
    try {
        if (shadow_load_ui_module(path)) {
            const fn = G[exportRef];
            if (typeof fn === 'function') out = fn;
        }
    } catch (e) {
        out = null;
    } finally {
        for (const n of NAMES) {
            if (had[n]) G[n] = saved[n]; else { try { delete G[n]; } catch (e) {} }
        }
    }
    return out;
}

/*
 * A module's CANVAS OVERLAY — the object its canvas.js assigns to
 * `globalThis.canvas_overlay` — for the knob grid's in-cell widgets (a
 * `viz.kind` of `custom:<name>` whose drawer is the overlay's `drawCell` /
 * `widgetKinds`). The CALLER registers it; this only loads.
 *
 * Returns { overlay, error, retry, path }:
 *   overlay  the live object, or null
 *   path     the script's absolute path ('' when the directory was not found) —
 *            what a canvas ctx answers `sourcePath()` with
 *   error    why not, for the log ("" on success)
 *   retry    true only when the module's DIRECTORY was not found — mid-install
 *            or a category not yet moved, which a later attempt can fix. A
 *            missing or broken canvas.js is the same bytes next time.
 *
 * ⚠ THE SAME SHARED-GLOBALS HAZARD as the two loaders around this one: the
 * script is evaluated into davebox's own globalThis, so every name it might
 * assign is saved and restored, honouring whether it EXISTED. The overlay is
 * safe to keep after the restore — it closes over its own module scope.
 *
 * ⚠ Called once per editor visit by the caller's state machine, never per
 * frame: shadow_load_ui_module has no cache and re-evaluates on every call.
 */
export function engineLoadCanvasOverlay(comp, moduleId, script = 'canvas.js', ref = '') {
    const dir = moduleDirFor(comp, moduleId);
    if (!dir) return { overlay: null, named: null, error: 'module dir not found', retry: true };
    const name = script || 'canvas.js';
    const path = name.startsWith('/') ? name : dir + '/' + name;
    if (!host_file_exists(path)) return { overlay: null, named: null, error: 'no ' + name, retry: false, path };

    const G = globalThis;
    const NAMES = ['init', 'tick', 'onMidiMessageInternal', 'onMidiMessageExternal',
                   'canvas_overlay', 'canvas_overlays', 'bank_editor'];
    /* A page may name its overlay (`canvas_overlay: "face_page"`): a global of
     * that name is captured and restored like the rest. */
    const refHead = ref ? String(ref).split('.')[0].trim() : '';
    if (refHead && NAMES.indexOf(refHead) < 0) NAMES.push(refHead);
    const had = {}, saved = {};
    for (const n of NAMES) {
        had[n] = Object.prototype.hasOwnProperty.call(G, n);
        saved[n] = G[n];
    }

    let ok = false, error = '', overlay = null, named = null;
    try {
        ok = !!shadow_load_ui_module(path);
        const ov = G.canvas_overlay;
        if (ok && ov && typeof ov === 'object') overlay = ov;
        if (ok && ref) named = resolveOverlayRef(G, String(ref));
    } catch (e) {
        ok = false;
        error = String(e);
    } finally {
        for (const n of NAMES) {
            if (had[n]) G[n] = saved[n]; else { try { delete G[n]; } catch (e) {} }
        }
    }
    if (!ok) return { overlay: null, named: null, error: error || name + ' failed to load', retry: false, path };
    if (!overlay && !named) return { overlay: null, named: null, error: name + ' set no canvas_overlay', retry: false, path };
    return { overlay, named, error: '', retry: false, path };
}

/* The absolute path of a module's canvas script, or '' when its directory is
 * not found — what a canvas ctx answers `sourcePath()` with. A directory
 * lookup (module.json), never a param read: cache it, do not call per frame. */
export function engineCanvasScriptPath(comp, moduleId, script = 'canvas.js') {
    const dir = moduleDirFor(comp, moduleId);
    if (!dir) return '';
    const name = script || 'canvas.js';
    return name.startsWith('/') ? name : dir + '/' + name;
}

/*
 * The module's own CHAIN SCREEN (ui_chain.js, or module.json's "ui_chain"), or
 * null — stock's getModuleUiPath over the directory module.json vouches for.
 * The rule itself lives in ui_chain_host.mjs.
 */
export function engineChainUiPath(comp, moduleId) {
    return chainUiPathIn(moduleDirFor(comp, moduleId),
                         (p) => host_read_file(p), (p) => host_file_exists(p));
}

/* Upstream's lookup for a named overlay: a dotted path off the globals, then
 * the same name in `canvas_overlays`. A factory function is called once. */
function resolveOverlayRef(G, ref) {
    const walk = (root, dotted) => {
        let cur = root;
        for (const part of dotted.split('.').map(p => p.trim()).filter(Boolean)) {
            if (!cur || (typeof cur !== 'object' && typeof cur !== 'function')) return undefined;
            cur = cur[part];
        }
        return cur;
    };
    for (const c of [walk(G, ref), walk(G.canvas_overlays, ref)]) {
        let v = c;
        if (typeof v === 'function') { try { v = v(); } catch (e) { v = null; } }
        if (v && typeof v === 'object') return v;
    }
    return null;
}

/*
 * ONE EVALUATION OF A MODULE'S canvas.js SERVES EVERY CONSUMER IN THE EDITOR.
 *
 * shadow_load_ui_module has no cache, and two things in the module editor want
 * the same overlay object: the widget loader (drawCell / widgetKinds) and a
 * module-owned PAGE (drawPage, #420). Loading per consumer would add an
 * evaluation of the whole script per visit for every surface we port.
 *
 *   key       "<slot>:<comp>|<moduleId>|<script>[|<ref>]"
 *   success   kept until engineCanvasForget (a module swap underneath)
 *   failure   kept for the VISIT only (engineCanvasNewVisit drops it), so a
 *             broken script costs one evaluation per visit, not one per
 *             consumer — and a repaired one is picked up on the next visit
 *   retry     (directory not found yet) is never kept
 *
 * The ref only enters the key when it names something other than the default
 * `canvas_overlay`, so the common case shares the widget loader's evaluation.
 */
const canvasLoads = new Map();
export function engineCanvasOverlayShared(slotKey, comp, moduleId, script = 'canvas.js', ref = '') {
    const r0 = (ref && ref !== 'canvas_overlay') ? ref : '';
    const key = slotKey + '|' + moduleId + '|' + (script || 'canvas.js') + (r0 ? '|' + r0 : '');
    const hit = canvasLoads.get(key);
    if (hit) return hit;
    const r = engineLoadCanvasOverlay(comp, moduleId, script, r0);
    if (!r.retry) canvasLoads.set(key, r);
    return r;
}

/*
 * A MODULE-OWNED PAGE's drawer (`type: "canvas"`, `as_page: true`), or null.
 *
 * Upstream's canvasPageDrawer, for dAVEBOx: resolves the overlay's `drawPage`
 * (NOT `draw` — that is the fullscreen dive-in view), and hands it a
 * frame-scoped ctx so (0,0) is the top-left of the BAND: the header, touch
 * strip and footer stay the grid's and cannot be painted over.
 *
 * ONE STRIKE PER VISIT: a drawer that throws is retired with one log line and
 * the page falls back to an empty body under the normal chrome. The next visit
 * asks again (engineCanvasNewVisit), the same rule the widget loader keeps.
 * A missing drawPage is remembered for the visit too, so the draw path — which
 * runs every frame — never evaluates a script.
 */
const pageDrawers = new Map();      /* key -> fn | null */
const pageDisabled = new Set();
export function engineCanvasPageDrawer(slotKey, comp, moduleId, canvas) {
    if (!canvas || !moduleId) return null;
    const script = canvas.script || 'canvas.js';
    const ref = canvas.overlay || '';
    const key = slotKey + '|' + moduleId + '|' + script + '|' + ref;
    if (pageDisabled.has(key)) return null;
    /* ⚠ The drawer closes over canvas.key, so it is cached PER PAGE: one
     * script commonly draws several pages and tells them apart by that key.
     * Keyed on the script alone, every page drew as whichever was asked for
     * first — a module's second page came out blank or as the first. The
     * script itself is still evaluated once (engineCanvasOverlayShared). */
    const dkey = key + '|' + String(canvas.key || '');
    if (pageDrawers.has(dkey)) return pageDrawers.get(dkey);

    const r = engineCanvasOverlayShared(slotKey, comp, moduleId, script, ref);
    const ov = (ref && ref !== 'canvas_overlay') ? r.named : r.overlay;
    let fn = null;
    if (ov && typeof ov.drawPage === 'function') {
        const draw = ov.drawPage;
        const src = String(r.path || '');
        fn = (drawCtx, band, payload) => {
            if (pageDisabled.has(key)) return;
            const p = payload || {};
            /* sourcePath(): the script's own path, as on every canvas ctx this
             * host builds (stock offers it on its fullscreen canvas). */
            const fctx = frameCtx(drawCtx, band);
            fctx.sourcePath = () => src;
            try {
                draw.call(ov, fctx, {
                    key: canvas.key,
                    values: p.values || {},
                    base: p.base || {},
                    keys: p.keys || [],
                    touched: typeof p.touched === 'number' ? p.touched : -1,
                    preset: p.preset || null,
                    nowMs: typeof p.nowMs === 'number' ? p.nowMs : Date.now(),
                    width: band.w, height: band.h,
                    /* The object the page's hooks see as ctx.state, so a cursor
                     * onMidi moves can be drawn (upstream #534). */
                    state: pageState(key),
                });
            } catch (e) {
                pageDisabled.add(key);
                console.log('[engine] canvas page ' + key + ' disabled after throw: ' + e);
            }
        };
    } else if (!r.retry) {
        console.log('[engine] canvas page: ' + moduleId + ' ' + script + ' exposes no drawPage'
                    + (r.error ? ' (' + r.error + ')' : ''));
    }
    /* A directory not found yet is not remembered: the next frame may find it.
     * Everything else is this visit's answer. */
    if (fn || !r.retry) pageDrawers.set(dkey, fn);
    return fn;
}

/*
 * One hook on an ENTERABLE canvas page's overlay (`enterable: true` on an
 * `as_page` canvas), with its return value — upstream's canvasPageHook, for
 * dAVEBOx. While the page is entered the shared controller hands the module the
 * jog and the click as CC 14 / CC 3 (`onMidi`), and offers it Back first
 * (`handleBack`: true = "I went up a level", stay).
 *
 * The SAME overlay object the drawer draws with (engineCanvasOverlayShared
 * caches the load), so the page's state does not depend on which hook asked.
 * `access` = { getParam, setParam } by BARE key — only ui_sound knows the slot
 * and component. ctx.close() is recorded and answered as `{ close: true }`,
 * which the controller reads as "leave the door" and which outranks the hook's
 * own return. A throw retires the page for the visit, like its drawer.
 */
const pageStates = new Map();       /* key -> the module's `ctx.state` */
/* Per SLOT (the key starts with slotKey), and shared by the hooks and drawPage. */
function pageState(key) {
    if (!pageStates.has(key)) pageStates.set(key, {});
    return pageStates.get(key);
}
export function engineCanvasPageHook(slotKey, comp, moduleId, canvas, hook, payload, access) {
    if (!canvas || !moduleId || !hook) return undefined;
    const script = canvas.script || 'canvas.js';
    const ref = canvas.overlay || '';
    const key = slotKey + '|' + moduleId + '|' + script + '|' + ref;
    if (pageDisabled.has(key)) return undefined;
    const r = engineCanvasOverlayShared(slotKey, comp, moduleId, script, ref);
    const ov = (ref && ref !== 'canvas_overlay') ? r.named : r.overlay;
    if (!ov || typeof ov[hook] !== 'function') return undefined;
    const a = access || {};
    const closed = { wanted: false };
    let textReq = null;             /* ctx.openTextEntry: served after the hook returns */
    /* The same non-drawing surface a dive's hooks get (ui_canvas.mjs makeCtx),
     * so one script serves both routes: a dive script calling shiftHeld() or
     * getValue() from onMidi must not throw -- and be retired -- on a page. */
    const ctx = {
        width: 128, height: 64,
        state: pageState(key),
        getParam: (k) => (typeof a.getParam === 'function' ? a.getParam(String(k)) : null),
        setParam: (k, v) => (typeof a.setParam === 'function' ? a.setParam(String(k), String(v)) : false),
        getValue: () => (canvas.key && typeof a.getParam === 'function'
            ? String(a.getParam(String(canvas.key)) || '') : ''),
        setValue: (v) => (canvas.key && typeof a.setParam === 'function'
            ? a.setParam(String(canvas.key), String(v)) : false),
        measureText: (t) => (typeof text_width === 'function'
            ? text_width(String(t == null ? '' : t)) : String(t == null ? '' : t).length * 6),
        shiftHeld: () => (typeof a.shiftHeld === 'function' ? !!a.shiftHeld() : false),
        now: () => Date.now(),
        random: () => Math.random(),
        close: () => { closed.wanted = true; return true; },
        /* A page asks for the keyboard — a search, a name (upstream #600). It
         * opens when the hook RETURNS, and the answer comes back through the
         * page's onTextEntry(ctx, { text, cancelled }) with a fresh ctx, so it
         * can setParam. False (and nothing opens) when a keyboard is already
         * up, a request is already owed, or the editor offers none. */
        openTextEntry: (opts) => {
            if (textReq || typeof a.openTextEntry !== 'function') return false;
            if (typeof a.textEntryActive === 'function' && a.textEntryActive()) return false;
            const o = opts || {};
            textReq = { title: String(o.title == null ? '' : o.title),
                        initial: String(o.initial == null ? '' : o.initial) };
            return true;
        },
        /* Upstream's "open this file in a Tool". Answered with the API's own
         * "not available" — false, nothing queued — rather than a missing
         * method that would throw and retire the page's hooks for the visit.
         * ⚠ NOT a missing port: a tool started inside a session takes the one
         * overtake-DSP slot dAVEBOx's engine lives in, and its exit unloads
         * the parked session (shadow_ui.js loadOvertakeModule /
         * exitToolOvertake), so there is no way back to dAVEBOx yet. */
        openFileInTool: () => false,
        /* Where the page's script lives (stock's canvas ctx sourcePath), for a
         * module that loads files beside its own script. */
        sourcePath: () => String(r.path || ''),
    };
    try {
        const out = ov[hook](ctx, payload || {});
        if (textReq) {
            a.openTextEntry(textReq.title, textReq.initial, (text, cancelled) =>
                engineCanvasPageHook(slotKey, comp, moduleId, canvas, 'onTextEntry',
                    { text: cancelled ? null : String(text == null ? '' : text), cancelled: !!cancelled }, access));
        }
        return closed.wanted ? { close: true } : out;
    } catch (e) {
        pageDisabled.add(key);
        console.log('[engine] canvas page ' + key + ' disabled after throw in ' + hook + ': ' + e);
        return undefined;
    }
}

/* A new editor visit: failures and one-strike retirements are asked again. */
export function engineCanvasNewVisit() {
    for (const [k, r] of canvasLoads) if (!r.overlay && !r.named) canvasLoads.delete(k);
    for (const [k, fn] of pageDrawers) if (!fn) pageDrawers.delete(k);
    pageDisabled.clear();
}

/* A module swapped or removed underneath: nothing loaded for it may survive. */
export function engineCanvasForget() {
    canvasLoads.clear();
    pageDrawers.clear();
    pageDisabled.clear();
}

export function engineCanvasPageStateForTest() {
    return { loads: canvasLoads.size, drawers: pageDrawers.size, disabled: pageDisabled.size };
}

export function engineLoadKitStructure(comp, moduleId) {
    const dir = moduleDirFor(comp, moduleId);
    if (!dir) return null;
    const path = dir + '/canvas.js';
    if (!host_file_exists(path)) return null;

    const G = globalThis;
    const had = {
        init: Object.prototype.hasOwnProperty.call(G, 'init'),
        tick: Object.prototype.hasOwnProperty.call(G, 'tick'),
        mi:   Object.prototype.hasOwnProperty.call(G, 'onMidiMessageInternal'),
        me:   Object.prototype.hasOwnProperty.call(G, 'onMidiMessageExternal'),
        be:   Object.prototype.hasOwnProperty.call(G, 'bank_editor'),
        co:   Object.prototype.hasOwnProperty.call(G, 'canvas_overlay'),
        cos:  Object.prototype.hasOwnProperty.call(G, 'canvas_overlays'),
    };
    const saved = {
        init: G.init, tick: G.tick,
        mi: G.onMidiMessageInternal, me: G.onMidiMessageExternal,
        be: G.bank_editor, co: G.canvas_overlay, cos: G.canvas_overlays,
    };

    let out = null;
    try {
        if (shadow_load_ui_module(path)) {
            const t = G.bank_editor && G.bank_editor._test;
            if (t && Array.isArray(t.BANKS) && t.BANKS.length) {
                out = {
                    banks: t.BANKS,
                    sections: Array.isArray(t.JUMP_SECTIONS) ? t.JUMP_SECTIONS : null,
                    /* ⭑ The LIVE overlay, kept for modules that opt into hosting.
                     *
                     * Adoption can only ever carry DATA. Everything a module
                     * expresses as CODE — its header function, cellViz, the
                     * browse picker, icons — dies at this boundary, which is why
                     * a hosted DR32 page could never say which pad it was
                     * editing. Keeping the object lets us run its real
                     * bank_editor(ctx) instead of re-implementing it.
                     *
                     * Safe to retain after the globals are restored below: the
                     * overlay closes over its own IIFE scope, so it does not
                     * depend on globalThis.bank_editor still pointing at it.
                     *
                     * Only used when the module DECLARES hosting (see
                     * engineHostsOwnUi) — davebox tracks a ctx contract it does
                     * not own, so a module reaching past it must fail on the
                     * author's terms, not silently inside our shell. */
                    overlay: G.bank_editor,
                };
            }
        }
    } catch (e) {
        out = null;
    }

    /* Restore unconditionally — including on the throw path above. */
    if (had.init) G.init = saved.init; else delete G.init;
    if (had.tick) G.tick = saved.tick; else delete G.tick;
    if (had.mi) G.onMidiMessageInternal = saved.mi; else delete G.onMidiMessageInternal;
    if (had.me) G.onMidiMessageExternal = saved.me; else delete G.onMidiMessageExternal;
    if (had.be) G.bank_editor = saved.be; else delete G.bank_editor;
    if (had.co) G.canvas_overlay = saved.co; else delete G.canvas_overlay;
    if (had.cos) G.canvas_overlays = saved.cos; else delete G.canvas_overlays;

    return out;
}

/* Does this module ask davebox to run its OWN canvas UI?
 *
 * OPT-IN, and deliberately so. davebox supplies a ctx it does not own the
 * contract for (~8 functions), so under automatic hosting a module reaching
 * beyond that surface would break *inside davebox*, silently, and the bug
 * report would land on the module author for someone else's shell. A
 * declaration means somebody verified it works hosted.
 *
 * Declared, not sniffed — the same rule as the host's own input claims. The
 * synthesised/adopted path stays the fallback, so a module that does not
 * declare simply looks the way it looks today rather than blanking.
 */
/* A module's declared capabilities, cached per module id. Read straight from
 * module.json rather than through the engine, because these are STATIC facts
 * about the module, not live parameters. */
const capsCache = {};
export function engineModuleCaps(comp, moduleId) {
    if (!moduleId) return null;
    if (moduleId in capsCache) return capsCache[moduleId];
    let caps = null;
    const dir = moduleDirFor(comp, moduleId);
    if (dir) {
        try {
            const raw = host_read_file(dir + '/module.json');
            if (raw) caps = JSON.parse(raw).capabilities || null;
        } catch (e) { caps = null; }
    }
    capsCache[moduleId] = caps;
    return caps;
}

export function engineHostsOwnUi(comp, moduleId) {
    const caps = engineModuleCaps(comp, moduleId);
    return !!(caps && caps.host_canvas_ui === true);
}

/* Does this module want Undo (56) / Copy (60) / Delete (119)?
 *
 * ⚠ The HOST raises this claim for its own screens (shadow_ui's
 * reconcileEditCcClaim), but its entry-condition table lists VIEWS —
 * CANVAS / HIERARCHY_EDITOR / COMPONENT_EDIT / COMPONENT_PARAMS — and when
 * davebox HOSTS a module canvas the view is davebox's own overtake view. The
 * host cannot know a tool is showing a module's UI, so it never raises the
 * claim and those three buttons stay with Move firmware. davebox has to claim
 * them itself while it is the one on screen. */
export function engineClaimsEditCcs(comp, moduleId) {
    const caps = engineModuleCaps(comp, moduleId);
    return !!(caps && caps.claims_edit_ccs === true);
}

/* ---- self-description (feeds ui_discover) ---- */

/* `diag` records WHY a module ended up on the path it did. A silent fall back to
 * chain_params is indistinguishable from a module that genuinely publishes no
 * hierarchy, and that ambiguity already cost one wrong diagnosis (Mini-JV, which
 * does publish one). Never let a parse failure disappear into a bare catch. */
export function engineDescribe(slot, comp) {
    let chainParams = null, hierarchy = null;
    const diag = { cpLen: 0, hLen: 0, cpError: null, hError: null };

    const cpRaw = engineGet(slot, comp, 'chain_params');
    diag.cpLen = cpRaw ? cpRaw.length : 0;
    if (cpRaw) {
        try { chainParams = JSON.parse(cpRaw); }
        catch (e) { chainParams = null; diag.cpError = String(e); }
    }

    const hRaw = engineGet(slot, comp, 'ui_hierarchy');
    diag.hLen = hRaw ? hRaw.length : 0;
    if (hRaw) {
        try { hierarchy = JSON.parse(hRaw); }
        catch (e) {
            hierarchy = null;
            diag.hError = String(e);
            /* Truncation shows up as a parse error at the very end of the blob —
             * record the tail so a transport limit is distinguishable from
             * genuinely malformed JSON. */
            diag.hTail = hRaw.slice(-40);
        }
    }
    return { chainParams, hierarchy, diag };
}

/* ---- opaque state blob (module presets ride on this) ---- */

export function engineGetState(slot, comp) { return engineGet(slot, comp, 'state'); }
export function engineSetState(slot, comp, blob) { return engineSet(slot, comp, 'state', blob); }

/* ---- USER presets (the wrapped-JSON store) ----
 *
 * The host's own "Module Presets" browser (shadow_ui_presets.mjs) stores one
 * component's state per file under presets/<module-id>/, so filtering to the
 * loaded module is free — we only ever list that one folder. Format:
 *
 *   { "name": "Fat Brass", "module": "obxd", "version": 1, "state": <blob> }
 *
 * `state` is the PARSED object when the module's state is JSON, and the raw
 * opaque string otherwise. Recall is the ordinary slot-load path
 * (`<comp>:state`), which is why no per-module code is needed.
 *
 * Do NOT confuse these with a module's BAKED-IN presets: those aren't files at
 * all, they're the list_param/count_param/name_param level (see ui_discover's
 * findPresetSpec) — an index the module owns, not a store we can write. */
export const PRESET_ROOT = '/data/UserData/schwung/presets';

export function engineListUserPresets(moduleId) {
    const out = [];
    if (!moduleId) return out;
    const dir = PRESET_ROOT + '/' + moduleId;
    try {
        const res = os.readdir(dir);
        const entries = res && res[0];
        if (!entries || !entries.length) return out;
        for (const entry of entries) {
            if (entry === '.' || entry === '..') continue;
            if (entry.length < 6 || entry.slice(-5) !== '.json') continue;
            /* Prefer the in-file name (it survives filename sanitising), fall
             * back to the basename — same precedence the host browser uses. */
            let name = entry.slice(0, -5);
            try {
                const raw = host_read_file(dir + '/' + entry);
                if (raw) {
                    const j = JSON.parse(raw);
                    if (j && typeof j.name === 'string' && j.name) name = j.name;
                }
            } catch (e) { /* unreadable/!json: keep the basename */ }
            out.push({ name, path: dir + '/' + entry });
        }
    } catch (e) { /* no folder = this module has no user presets */ }
    out.sort((a, b) => compareNames(a.name, b.name));
    return out;
}

/* Read a preset file and hand back the blob to feed engineSetState. Returns
 * null when the file is missing/corrupt so the caller can say so rather than
 * pushing `undefined` into the slot and silently zeroing the sound. */
export function engineReadUserPreset(path) {
    try {
        const raw = host_read_file(path);
        if (!raw) return null;
        const j = JSON.parse(raw);
        if (!j || j.state === undefined || j.state === null) return null;
        return (typeof j.state === 'string') ? j.state : JSON.stringify(j.state);
    } catch (e) { return null; }
}

/* ---- slots ---- */

export function engineSlots() {
    const raw = shadow_get_slots();
    if (!raw) return [];
    const out = [];
    for (let i = 0; i < raw.length; i++) {
        out.push({ idx: i, channel: raw[i].channel, name: raw[i].name || '' });
    }
    return out;
}

export function engineFocusedSlot() {
    return shadow_get_ui_slot() | 0;
}
