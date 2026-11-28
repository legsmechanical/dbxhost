import { openTrackConfigViaMap } from './_map_config.mjs';

import './_bulk_get_stub.mjs';   /* the bulk read, derived from this test's single-read stub *//* tests/js/test_shift_note_opens_generator.mjs — the track's INSTRUMENT and
 * its menu, one gesture away. Shift + Note/Session did this (tap: the menu,
 * hold: the instrument) until 2026-10-04, when Josh retired it for the bank
 * map's pads: "remove the shift note/session shortcuts in both session and
 * track view since all those are now available through the pad map". The
 * file keeps its name; what it pins moved to CONFIG and INST.
 *
 * The destination follows the track's ROUTE, because "edit this track's
 * instrument" means different things per route: a Schwung track's sound is its
 * Generator block, a Move track's belongs to Move (co-run), and an EXT/MIDI
 * track has neither.
 */

let failed = 0;
function ok(l) { console.log(`  ok   — ${l}`); }
function bad(l, e) { console.error(`  FAIL — ${l}: ${e && e.stack ? e.stack : e}`); failed = 1; }

globalThis.host_system_cmd = () => 0;
globalThis.host_ui_publish = () => false;   /* the Screen view: nobody watching */
globalThis.host_read_file = () => '';
globalThis.host_file_exists = () => false;
globalThis.host_write_file = () => true;
globalThis.host_ensure_dir = () => true;
globalThis.host_remove_dir = () => true;
globalThis.host_module_set_param = () => {};
globalThis.host_module_get_param = () => '';
/* A loaded generator: engineLoadedModule() reads `<comp>:module`, and an empty
 * answer is what "no generator" looks like — so the happy path needs a name. */
globalThis.shadow_get_param = (slot, k) =>
    (typeof k === 'string' && k.indexOf('synth:module') >= 0) ? 'nusaw' : '';
globalThis.shadow_set_param = () => {};
globalThis.shadow_save_state_now = () => true;
globalThis.host_vol_block = () => {};
globalThis.host_edit_cc_block = () => {};
globalThis.clear_screen = () => {};
globalThis.print = () => {};
/* Same host text subsystem as `print` above: proportional advance, so a
 * caller measuring before it draws needs both. 6px/char matches the
 * device atlas's widest cell + spacing — near enough for truncation. */
globalThis.text_width = (t) => Math.max(0, String(t).length * 6 - 1);
globalThis.fill_rect = () => {};
globalThis.draw_rect = () => {};
/* ⚠ The REAL semantics, not a no-op: `stipple_rect` REMOVES half the ink of
 * whatever is already drawn, so a rig that counts pixels must see that happen
 * or its thresholds mean something different here than on the device. */
globalThis.stipple_rect = (x, y, w, h, value, phase) => {
    for (let yi = y; yi < y + h; yi++)
        for (let xi = (((x + yi) & 1) === ((phase || 0) & 1)) ? x : x + 1; xi < x + w; xi += 2)
            globalThis.set_pixel(xi, yi, value);
};
globalThis.draw_line = () => {};
globalThis.set_pixel = () => {};
globalThis.flush_display = () => {};
globalThis.move_midi_internal_send = () => {};
globalThis.set_led = () => {};
globalThis.shadow_get_ui_flags = () => 0;
globalThis.host_register_primary = () => true;
/* A synth pick now asks the host to seed that module's declared `default_fx` /
 * `default_buses` (applyModulePick -> host_seed_module_defaults). */
globalThis.host_seed_module_defaults = () => [0, 0];
globalThis.host_open_service = () => {};
globalThis.host_close_service = () => {};
globalThis.host_ext_midi_remap_clear = () => {};
globalThis.host_ext_midi_remap_set = () => {};
globalThis.host_ext_midi_remap_enable = () => {};
globalThis.shadow_get_shift_held = () => 1;

async function main() {
/* ⚠ davebox's module editor is the HOST'S OWN binding (ui/vendor/), so sound
 * mode's exit path now reaches host bindings this rig never needed —
 * shadow_restore_knob_leds among them, on the LED teardown. Declared here
 * rather than injected into every bundle: tests/js/build.mjs refuses blanket
 * stubbing on purpose, because a missing binding throws inside tick() and the
 * rig would then pass against a tick that stopped on line one. */
const { stubParamPagesDevice } = await import('./stubs/param_pages_device.mjs');
stubParamPagesDevice();

await import('../../ui/ui.js');
const { S } = await import('../../ui/ui_state.mjs');
const tickmod = await import('../../ui/ui_tick.mjs');
const sound = await import('../../ui/ui_sound.mjs');
/* ⚠ MoveNoteSession comes from dAVEBOx's OWN constants, not the host's shared
 * ones — importing it from there yields `undefined`, the CC never matches, and
 * every assertion below reports "the gesture did nothing" while testing nothing.
 * Caught by printing the constant when the first assertion failed. */
const { MoveNoteSession, BANK_SOUND, BANK_DEFAULT, INSTR_ROW_LABEL, BANK_STEP } = await import('../../ui/ui_constants.mjs');
const persist = await import('../../ui/ui_persistence.mjs');
const editops = await import('../../ui/ui_editops.mjs');
const pureMod = await import('../../ui/ui_pure.mjs');
const { MoveShift } = await import('/data/UserData/schwung/shared/constants.mjs');
const MoveBack = 51;   /* the Back button's CC */

function ticks(n) { for (let i = 0; i < n; i++) tickmod._tickImpl(); }
function step(l, fn) {
    if (fn && fn.constructor && fn.constructor.name === 'AsyncFunction') throw new Error('async step');
    try { fn(); ok(l); } catch (e) { bad(l, e); }
}
/* Sound mode's view enum — not exported; pinned here so a renumbering shows up
 * as a failure rather than as comparing the wrong constants. */
const VIEW_BLOCKS = 0, VIEW_PROMPT = 18;
/* ⚠⚠ SHIFT + NOTE/SESSION RETIRED 2026-10-04 (Josh: "remove the shift
 * note/session shortcuts in both session and track view since all those are
 * now available through the pad map"). Its two destinations are bank map pads:
 *   CONFIG (bottom-left)    -> the track's TRACK CONFIG menu   (was the tap)
 *   INST   (right of MIX)   -> the track's instrument           (was the hold)
 * Driven as the hardware does it: hold the jog (the map shows), tap the pad,
 * let go (a menu pad opens on the release). The map paints on the press from
 * an overview or a card — never from inside a menu, where a short press is
 * the menu's click — so these refuse rather than reach through one. */
const INST_PAD = 70;                       /* col 2, row 3 */
function instPad() {
    globalThis.onMidiMessageInternal(new Uint8Array([0xB0, 3, 127]));
    globalThis.onMidiMessageInternal(new Uint8Array([0x90, INST_PAD, 100]));
    globalThis.onMidiMessageInternal(new Uint8Array([0x80, INST_PAD, 0]));
    globalThis.onMidiMessageInternal(new Uint8Array([0xB0, 3, 0]));
}
const configPad = () => openTrackConfigViaMap();
function shiftNote(heldTicks) {
    globalThis.onMidiMessageInternal(new Uint8Array([0xB0, MoveShift, 127]));
    globalThis.onMidiMessageInternal(new Uint8Array([0xB0, MoveNoteSession, 127]));
    if (heldTicks) { S.tickCount += heldTicks; ticks(2); }
    globalThis.onMidiMessageInternal(new Uint8Array([0xB0, MoveNoteSession, 0]));
    globalThis.onMidiMessageInternal(new Uint8Array([0xB0, MoveShift, 0]));
}

step('setup: track view, track 1 on a Schwung chain', () => {
    globalThis.init();
    S.awaitingProjectSelect = false;
    S.ledInitComplete = true;
    S.sessionView = false;
    S.activeTrack = 0;
    S.trackRoute[0] = 0;                 /* Schwung chain */
    ticks(16);
    if (sound.soundActive()) throw new Error('sound mode was already open before the gesture');
});

step('⭐⭐ Shift + Note/Session opens no instrument or menu — tap or hold, either view — it is Song mode\'s now', () => {
    for (const sv of [false, true]) {
        if (sound.soundOpen()) sound.soundExit();
        ticks(4);
        S.genReturn = null;
        for (const held of [0, 44]) {
            S.songView = false; S.sessionView = sv; ticks(2);
            shiftNote(held);
            ticks(4);
            if (sound.soundActive())
                throw new Error((sv ? 'Session' : 'Track') + ' View: Shift + Note/Session ' + (held ? 'hold' : 'tap') +
                                ' opened sound mode (view ' + sound.soundPickStateForTest().view + ')');
            if (!S.songView || S.sessionView) throw new Error('it did not land in Song mode (over Track View)');
            if (S.genReturn) throw new Error('it stamped an instrument crumb');
        }
    }
    S.songView = false; S.sessionView = false; ticks(2);
    /* ⚠ CONTROL: the plain button still switches the view, so "nothing
     * happened" above is the retirement and not a dead button. */
    globalThis.onMidiMessageInternal(new Uint8Array([0xB0, MoveNoteSession, 127]));
    globalThis.onMidiMessageInternal(new Uint8Array([0xB0, MoveNoteSession, 0]));
    if (!S.sessionView) throw new Error('control: a plain Note/Session tap did not switch to Session View');
    globalThis.onMidiMessageInternal(new Uint8Array([0xB0, MoveNoteSession, 127]));
    globalThis.onMidiMessageInternal(new Uint8Array([0xB0, MoveNoteSession, 0]));
    ticks(2);
});

step('⭑ the CONFIG pad opens the track\'s menu, on the Instrument row', () => {
    configPad();
    ticks(4);
    if (!sound.soundActive()) throw new Error('the CONFIG pad did not open sound mode');
    const st = sound.soundPickStateForTest();
    if (st.view !== VIEW_BLOCKS) throw new Error('the CONFIG pad landed on view ' + st.view + ', not the menu');
    if (st.kinds[st.row] !== 'trackto')
        throw new Error('the menu opened on row ' + st.row + ' (' + st.kinds[st.row] + '), not Instrument');
    /* ⭑ The FOOTER says what the two traceless gestures do here (Josh,
     * 2026-09-04: "click to edit" / "shift click to change"). */
    const h = JSON.stringify(sound.soundMenuHintsForTest());
    if (h !== JSON.stringify([['CLK', 'EDIT'], ['SHFT', 'CHANGE']]))
        throw new Error('Instrument row footer: ' + h);
    /* ⭐ Shift held: the footer says what to do now — CLK CHANGE (Josh,
     * 2026-11-16: "when you hold shift, there's no hint to click to change") */
    globalThis.onMidiMessageInternal(new Uint8Array([0xB0, 49, 127])); ticks(2);
    const hs = JSON.stringify(sound.soundMenuHintsForTest());
    globalThis.onMidiMessageInternal(new Uint8Array([0xB0, 49, 0])); ticks(2);
    if (hs !== JSON.stringify([['CLK', 'CHANGE']]))
        throw new Error('Instrument row footer with Shift held: ' + hs);
    if (JSON.stringify(sound.soundMenuHintsForTest()) !== h)
        throw new Error('Shift released: the footer did not come back: ' + JSON.stringify(sound.soundMenuHintsForTest()));
    sound.soundExit(); ticks(4);
});

step('⭑⭑ the INST pad goes straight to instrument edit', () => {
    instPad();
    ticks(6);
    if (!sound.soundActive()) throw new Error('the INST pad opened nothing');
    const v = sound.soundPickStateForTest().view;
    if (v === VIEW_BLOCKS)
        throw new Error('INST stopped at the menu — it should reach the instrument');
});

step('⭑⭑ leaving the editor RETRACES the INST pad — back to where you were', () => {
    /* Josh, 2026-08-29: "when exiting instrument editor entered from shift hold
     * shortcut, it should go back to where you were, not necessarily the
     * sound+config menu."
     *
     * ⚠ Three answers, not two. Before the respec "where you were" was either a
     * bank or the menu; the bank now has a PROMPT of its own, and being returned
     * to the menu from there is a screen you were never on. */
    const view = () => sound.soundPickStateForTest().view;
    const back = () => {
        S.backHoldFired = false;
        globalThis.onMidiMessageInternal(new Uint8Array([0xB0, MoveBack, 127]));
        globalThis.onMidiMessageInternal(new Uint8Array([0xB0, MoveBack, 0]));
        ticks(4);
    };

    /* from the PROMPT */
    sound.soundExit(); ticks(4);
    S.trackRoute[0] = 0;
    /* The prompt is the SOUND+CFG bank's screen: the track is on it (2026-09-24). */
    S.activeBank = S.trackActiveBank[0] = BANK_SOUND;
    sound.soundEnter(0, 0); ticks(2);
    if (view() !== VIEW_PROMPT) throw new Error('setup: not on the prompt');
    instPad(); ticks(6);
    if (view() === VIEW_PROMPT) throw new Error('setup: INST did not leave the prompt');
    back();
    if (view() !== VIEW_PROMPT)
        throw new Error('left the editor onto view ' + view() + ', not the PROMPT it was ' +
                        'entered from');

    /* from the OVERVIEW: Back leaves sound mode altogether. (The menu is no
     * longer a place INST opens from — the map does not open over a menu.) */
    sound.soundExit(); ticks(4);
    S.activeBank = S.trackActiveBank[0] = 0;
    ticks(2);
    instPad(); ticks(6);
    if (!sound.soundActive()) throw new Error('setup: INST did not open from the overview');
    back();
    if (sound.soundActive())
        throw new Error('left the editor onto view ' + view() + ', not the overview it was entered from');
});

step('a MIDI-routed track: INST opens nothing and says why', () => {
    /* ⚠ The HOLD is what reaches an instrument, so the hold is what has to
     * refuse. A TAP opens SOUND + CONFIG for ANY route: a MIDI track has that
     * menu, and it is exactly where you would change its routing. */
    S.trackRoute[0] = 2;                 /* MIDI out — no generator, no co-run */
    /* ⚠ From a CLOSED state: a previous step may have left the menu open, and
     * the hold refusing does not close it — nothing closes but Back now. */
    sound.soundExit(); ticks(4);
    S.actionPopupEndTick = -1;
    instPad();
    ticks(4);
    if (sound.soundActive())
        throw new Error('opened sound mode for a track that has no sound');
    if (S.actionPopupEndTick < 0)
        throw new Error('silently did nothing — a one-press gesture must explain itself');
    S.trackRoute[0] = 0;
});

/* ── The gesture RETURNS you where you pressed (Josh, 2026-08-26) ──────────
 *
 * "when in a sound editor from that menu, it should exit back to the place the
 * user was when they did the gesture to enter it" — and, on the ambiguity:
 * "always leaves sound mode entirely unless you were already in sound mode".
 *
 * Driven through the unshifted Note/Session (CC 50 = Move's Menu), which is the
 * exit Josh asked for on Schwung tracks. The Back path shares the same
 * soundGestureReturn() call, one level deeper.
 *
 * ⚠⚠ THE TWO CONTROLS AT THE END ARE THE POINT. This change is a narrow
 * exception carved into TWO standing rulings — the 08-25 "unshifted Note/Session
 * is not a closer" retirement, and the 08-25 "back inside a bank always goes to
 * the DEFAULT bank" rule. An implementation that simply made the button a closer
 * again would pass every positive assertion above while quietly reversing both. */
function menuPress() {
    globalThis.onMidiMessageInternal(new Uint8Array([0xB0, MoveNoteSession, 127]));
    globalThis.onMidiMessageInternal(new Uint8Array([0xB0, MoveNoteSession, 0]));
}

/* ⚠⚠ TWO STEPS REMOVED 2026-08-28, and the machinery with them.
 *
 * They pinned where the gesture's CLOSER landed — onto the bank it was pressed
 * from, via the `genReturn` crumb stamped at the press. The gesture no longer
 * closes (it is a destination), so nothing stamps that crumb and there is no
 * exit to place. Back does the leaving now, and where BACK lands is pinned in
 * test_sound_bank_jog.
 *
 * ⚠ That leaves `genReturn` / `soundGestureReturn()` STAMPED BY NOBODY — dead
 * code that still reads as live. Flagged for removal rather than deleted here,
 * because it is also consulted by the unshifted Note/Session path and that
 * deserves its own look. */

step('⚠ control: with no gesture crumb, Menu is NOT a closer', () => {
    /* ⚠ Explicitly crumb-FREE. The HOLD stamps `genReturn` again as of
     * 2026-08-29 (so the editor it opens can retrace), and an earlier step's
     * crumb leaking in here would make the unshifted press spend it and close —
     * which is the very thing this control exists to say does NOT happen
     * without one. init() does not clear it. */
    S.genReturn = null;
    globalThis.init();
    S.awaitingProjectSelect = false;
    S.ledInitComplete = true;
    S.sessionView = false;
    S.activeTrack = 0;
    S.trackRoute[0] = 0;
    S.activeBank = S.trackActiveBank[0] = BANK_SOUND;   /* on the bank, as the walk leaves it */
    ticks(8);
    sound.soundEnter(0, 0);                 /* a BANK-WALK style entry: no crumb */
    ticks(4);
    if (!sound.soundOpen()) throw new Error('setup failed: sound mode is not open');
    menuPress();
    ticks(4);
    /* ⚠ The observable is the RECORDED bank, not soundActive(). With no crumb the
     * press falls through to the view toggle, and tick's reconcile ends sound
     * mode as a LEAVE — so soundActive() goes false either way and cannot tell a
     * leave from a close. A LEAVE keeps the track recorded on SOUND + CONFIG
     * (the screen is waiting when you return); a CLOSE resets it. Josh's 08-25
     * words are exactly this: "without resetting the track's current bank place". */
    /* RE-PINNED 2026-09-05: a gesture entry no longer RECORDS the bank (only the
     * jog does), so leave-vs-close is read off the LIVE bank: a LEAVE keeps the
     * SOUND + CONFIG identity on the mirror, a CLOSE hands the origin back. */
    /* Since 2026-09-24: no exit moves the bank, so the observable is simply that the
     * track is still on SOUND + CONFIG, recorded and live. */
    if (S.activeBank !== BANK_SOUND || S.trackActiveBank[0] !== BANK_SOUND)
        throw new Error('the press moved the bank (live ' + S.activeBank + ', recorded ' + S.trackActiveBank[0] + ')');
});

/* CONTROL 2 — the crumb cannot outlive its screen and strand a stale return. */
step('⚠ control: leaving by any other route SPENDS the crumb', () => {
    globalThis.init();
    S.awaitingProjectSelect = false;
    S.ledInitComplete = true;
    S.sessionView = false;
    S.activeTrack = 0;
    S.trackRoute[0] = 0;
    S.activeBank = 5;
    ticks(8);
    S.trackActiveBank[0] = 5;
    instPad();                              /* arms the crumb */
    ticks(4);
    if (!S.genReturn) throw new Error('rig: the gesture armed no crumb');
    sound.soundExit();                      /* ...but we leave another way */
    ticks(4);
    if (S.genReturn) throw new Error('an exit left the crumb armed — a later press would retrace a gesture it never made');
    sound.soundEnter(0, 0);                 /* a fresh, crumb-less entry */
    ticks(4);
    menuPress();
    ticks(4);
    if (S.activeBank !== 5 || S.trackActiveBank[0] !== 5)
        throw new Error('the bank moved (live ' + S.activeBank + ', recorded ' + S.trackActiveBank[0] + ') — the "banks land somewhere I did not leave them" bug');
});

/* ⭑ AN EMPTY GENERATOR OPENS THE PICKER (Josh, 2026-08-27). It used to drop you
 * on the block list with a popup reading "NO GENERATOR / Pick one to add it" —
 * an instruction standing in for the action. The gesture means "edit this
 * track's sound"; with no sound yet, choosing one IS the edit.
 *
 * ⚠ The rig mocks a LOADED generator by default (`synth:module` -> 'nusaw'),
 * which is the happy path every other step here needs. This one has to make the
 * block genuinely empty, so it swaps that mock and puts it back — without which
 * it would silently exercise the loaded path and pass while proving nothing.
 * ⚠ LAST in the file: it leaves sound mode on a different screen, and mid-file
 * it broke the MIDI-routed step below it.
 * ⚠ The observable is the SCREEN, not a popup — asserting a popup would now pass
 * against a gesture that opened nothing at all. */
step('an EMPTY generator: INST opens the INSTRUMENT picker — one picker, the generators in it', () => {
    /* 2026-09-04: the module browser is no longer a screen of its own for the
     * generator — the Instrument list carries every Schwung generator as a
     * group, so "choose a sound" lands there. */
    const realGet = globalThis.shadow_get_param;
    globalThis.shadow_get_param = () => '';        /* nothing loaded, any comp */
    sound.soundSetGeneratorScanForTest(() => [{ id: 'nusaw', name: 'NuSaw', path: '' }]);
    try {
        globalThis.init();
        S.awaitingProjectSelect = false;
        S.ledInitComplete = true;
        S.sessionView = false;
        S.activeTrack = 0;
        S.trackRoute[0] = 0;                       /* Schwung chain */
        ticks(8);
        instPad();
        ticks(6);
        if (sound.soundBrowseStateForTest().browsing)
            throw new Error('the gesture opened the old module browser, not the Instrument picker');
        const p = sound.soundEnumPickForTest();
        if (!p || p.label !== INSTR_ROW_LABEL)
            throw new Error('the gesture did not land on the Instrument picker: ' + JSON.stringify(p));
        if (!p.options.some((o) => o === 'NuSaw'))
            throw new Error('the picker does not list the generator: ' + JSON.stringify(p.options));
        if (!p.options.some((o) => o && o.divider))
            throw new Error('the groups are not divided');
    } finally {
        globalThis.shadow_get_param = realGet;
        sound.soundSetGeneratorScanForTest(null);
    }
});

/* ⭑ THE MERGE (Josh, 2026-08-27): choosing `Schwung` as the Instrument goes
 * STRAIGHT to the module picker when the slot is empty. Picking an instrument
 * and picking WHICH one is a single intent; before this you were left on the
 * block list to notice the row was empty and open it yourself.
 *
 * ⚠ Driven through the real row + jog, not by calling the helper: the property
 * is that the CHOICE leads there, and the browse is queued for AFTER the track
 * has re-entered its new flavour. A test that called openBrowse directly would
 * prove the picker exists, not that choosing Schwung reaches it. */
step('choosing a GENERATOR as the Instrument makes the track Schwung and loads it', () => {
    /* 2026-09-04 (Josh): "generator would fall off and everything would go
     * into the instrument menu" — so the choice IS the load, no second picker. */
    const realGet = globalThis.shadow_get_param, realSet = globalThis.shadow_set_param;
    globalThis.shadow_get_param = () => '';        /* empty slot */
    const sets = [];
    globalThis.shadow_set_param = (slot, k, v) => { sets.push(k + '=' + v); return 1; };
    sound.soundSetGeneratorScanForTest(() => [{ id: 'nusaw', name: 'NuSaw', path: '' }]);
    try {
        globalThis.init();
        S.awaitingProjectSelect = false;
        S.ledInitComplete = true;
        S.sessionView = false;
        S.activeTrack = 0;
        S.trackRoute[0] = 2;                       /* MIDI-routed: the screen is just the row */
        S.trackChannel[0] = 1;
        ticks(8);
        sound.soundEnter(0, 0);
        S.bankCardLatched = true;                  /* the card is the door only in bank mode (resting = overview, 2026-09-03) */
        ticks(4);
        const cc = (d1, d2) => globalThis.onMidiMessageInternal(new Uint8Array([0xB0, d1, d2]));
        /* ⚠ Entry lands on the BANK'S PROMPT now, so the first click is the
         * door into the menu — it is not the row. */
        cc(3, 127); cc(3, 0); ticks(2);
        /* A MIDI track has nothing to enter, so a PLAIN click is a no-op
         * (Josh, 2026-09-04: consistency — click never picks once a choice is
         * made); Shift+click opens the picker. It opens on the CURRENT value
         * (MIDI Ch 1); one step left crosses the divider onto the generator
         * group's only entry. */
        /* ...and the footer says only the Shift chord does anything here. */
        if (JSON.stringify(sound.soundMenuHintsForTest()) !== JSON.stringify([['SHFT', 'CHANGE']]))
            throw new Error('MIDI destination footer: ' + JSON.stringify(sound.soundMenuHintsForTest()));
        cc(3, 127); cc(3, 0); ticks(1);            /* CONTROL: plain click does nothing */
        if (sound.soundEnumPickForTest())
            throw new Error('a plain click on a MIDI destination opened the picker');
        cc(49, 127); cc(3, 127); cc(3, 0); cc(49, 0);   /* Shift+click: the picker */
        ticks(1);
        const p0 = sound.soundEnumPickForTest();
        if (!p0 || p0.options[p0.sel] !== 'MIDI Ch 1')
            throw new Error('the picker did not open on the current value: ' + JSON.stringify(p0 && p0.options[p0.sel]));
        cc(14, 127);                               /* one step left: over the divider onto NuSaw */
        ticks(1);
        const p1 = sound.soundEnumPickForTest();
        if (!p1 || p1.options[p1.sel] !== 'NuSaw')
            throw new Error('one step left did not land on the generator (dividers must not be stops): ' + JSON.stringify(p1 && p1.options[p1.sel]));
        cc(3, 127); cc(3, 0);                      /* commit */
        ticks(10);                                 /* reflavour, then the load */
        if (S.trackRoute[0] !== 0)
            throw new Error('the track did not become a Schwung track: route ' + S.trackRoute[0]);
        if (!sets.some((s) => s === 'synth:module=nusaw'))
            throw new Error('the generator was not loaded into the slot: ' + JSON.stringify(sets));
        if (sound.soundBrowseStateForTest().browsing)
            throw new Error('the old module browser opened as well');
    } finally {
        globalThis.shadow_get_param = realGet;
        globalThis.shadow_set_param = realSet;
        sound.soundSetGeneratorScanForTest(null);
    }
});

step('⭑ Back out of an INST-opened editor lands on the latched CARD you pressed from (2026-09-05)', () => {
    /* Josh: "after entering instrument editor from shift+hold note/session,
     * back should land you on the previous screen you were on". The crumb
     * carried the bank but not the LATCH, so a hold from a bank card came back
     * to the overview with that bank recorded — a screen you were not on. */
    S.sessionView = false; S.activeTrack = 0; S.trackRoute[0] = 0;
    if (sound.soundOpen()) sound.soundExit();
    S.activeBank = 3; S.bankCardLatched = true;
    instPad(); ticks(3);
    if (!sound.soundOpen()) throw new Error('INST did not open the editor');
    /* ⚠ In this rig nothing stands the latch down while the editor is up, so
     * the restore below would be a no-op and this step could not fail (the
     * first cut survived its mutation). Stand it down here — whatever does so
     * on the device (a walk, a stand-down, a hosted canvas) — so the CRUMB is
     * what brings the card back, provably. */
    S.bankCardLatched = false;
    let guard = 0;
    while (sound.soundOpen() && guard++ < 6) {
        globalThis.onMidiMessageInternal(new Uint8Array([0xB0, MoveBack, 127]));
        globalThis.onMidiMessageInternal(new Uint8Array([0xB0, MoveBack, 0]));
        ticks(2);
    }
    if (sound.soundOpen()) throw new Error('Back never left the editor');
    if (S.activeBank !== 3) throw new Error('landed on bank ' + S.activeBank + ', pressed from 3');
    if (!S.bankCardLatched) throw new Error('the CARD was latched when pressed; Back landed on the overview');
    S.bankCardLatched = false;
});

/* ⭑⭑ A GESTURE NEVER RECORDS A SOUND BANK — not even in bank mode (Josh,
 * 2026-09-24: "Bank seems to be resetting to sound+config often"). The entry
 * itself obeyed the 09-05 rule; the leak was the SAVE and the TRACK SWITCH,
 * which recorded the live bank whenever bank mode was latched, on the belief
 * that latched meant "the jog walked there". A shortcut into sound mode while a
 * bank card is latched made that false, and the track came back on SOUND+CFG. */
step('⭐⭐ bank mode latched on bank 3, CONFIG pad into the sound menu, then a SAVE: the track stays on bank 3', () => {
    S.sessionView = false; S.activeTrack = 0; S.trackRoute[0] = 0;
    if (sound.soundOpen()) sound.soundExit();
    ticks(2);
    S.activeBank = 3; S.trackActiveBank[0] = 3; S.bankCardLatched = true;
    configPad(); ticks(3);
    if (!sound.soundOpen()) throw new Error('rig: the CONFIG pad did not open the sound menu');
    /* Since 2026-09-24: opening the menu never takes the bank at all. */
    if (S.activeBank !== 3) throw new Error('opening the menu changed the live bank to ' + S.activeBank);
    persist.writeSidecar();
    if (S.trackActiveBank[0] !== 3)
        throw new Error('a save recorded bank ' + S.trackActiveBank[0] + ' on the track — a gesture wrote the bank');
});
step('⭐⭐ ...and a TRACK SWITCH from there leaves the track on bank 3 too', () => {
    editops._switchActiveTrack(1); ticks(3);
    if (S.trackActiveBank[0] !== 3)
        throw new Error('the track switch recorded bank ' + S.trackActiveBank[0] + ' on the track it left');
    if (sound.soundOpen()) sound.soundExit();
    S.bankCardLatched = false; ticks(2);
    editops._switchActiveTrack(0); ticks(3);
    if (S.activeTrack !== 0) throw new Error('rig: could not return to track 1');
});
step('⚠ CONTROL: a bank map pick of MIX still records it, held page or not', () => {
    S.activeBank = BANK_STEP; S.trackActiveBank[0] = BANK_STEP; S.bankCardLatched = true;
    if (sound.soundOpen()) sound.soundExit();
    ticks(2);
    if (sound.soundOpen()) throw new Error('rig: sound mode is still open before the pick');
    /* Hold the jog, tap MIX on the map, let go (the jog walk retired 2026-10-04). */
    const P = pureMod;
    let pad = -1;
    for (let c = 0; c < 4 && pad < 0; c++) for (let r = 0; r < 4; r++)
        if (P.bankPadMapCellAt(S.trackPadMode[0], 0, c, r) === BANK_SOUND) { pad = P.bankMapPadForCell(c, r); break; }
    if (pad < 0) throw new Error('rig: MIX is not on the map');
    globalThis.onMidiMessageInternal(new Uint8Array([0xB0, 3, 127]));
    globalThis.onMidiMessageInternal(new Uint8Array([0x90, pad, 100]));
    globalThis.onMidiMessageInternal(new Uint8Array([0x80, pad, 0]));
    globalThis.onMidiMessageInternal(new Uint8Array([0xB0, 3, 0]));
    ticks(3);
    if (S.activeBank !== BANK_SOUND) throw new Error('rig: the pick never reached MIX (bank ' + S.activeBank + ')');
    persist.writeSidecar();
    if (S.trackActiveBank[0] !== BANK_SOUND)
        throw new Error('the PICK did not record MIX: ' + S.trackActiveBank[0]);
    if (sound.soundOpen()) sound.soundExit();
    S.bankCardLatched = false; S.activeBank = 0; S.trackActiveBank[0] = 0; ticks(2);
});

if (failed) process.exit(1);
console.log('test_shift_note_opens_generator: PASS');
}

main().catch((e) => { bad('unhandled', e); process.exit(1); });
