/* tests/js/test_corun_mask.mjs — the co-run keep-mask declares the RULED
 * split (CORUN_PASSTHROUGH.md, Josh 2026-08-24), with the real group bits.
 *
 * The trap this pins: bit 3 is the RETIRED single-bit TRANSPORT — the host
 * classifier never returns it, so "keeping" it keeps nothing. davebox
 * carried it from the mask's birth until 2026-08-24, and Play/Rec/Loop were
 * silently ceded to Move during co-run while the mask READ as if transport
 * was kept. A mask is a contract with a header file; test the bits, not the
 * names. */

let failed = 0;
function ok(label) { console.log(`  ok   — ${label}`); }
function bad(label, e) { console.error(`  FAIL — ${label}: ${e && e.stack ? e.stack : e}`); failed = 1; }
function step(label, fn) {
    /* ⚠⚠ An ASYNC fn returns a promise this runner never awaits: the body would
     * not run, nothing would throw, and the step would report ok. A test that
     * passes because it did NOTHING is worse than one that fails. Caught
     * 2026-08-24 — an async step "passed" against a mutation it could not have
     * seen. Hoist awaits to module scope; keep step bodies synchronous. */
    if (fn && fn.constructor && fn.constructor.name === 'AsyncFunction')
        throw new Error('step("' + label + '") got an ASYNC function — it would pass ' +
                        'without running. Hoist the awaits to module scope.');
    try { fn(); ok(label); } catch (e) { bad(label, e); }
}

import { readFileSync } from 'fs';

let opened = null;
let onReturn = null;
globalThis.host_register_primary = (o) => { onReturn = o.onServiceReturn; return true; };
globalThis.host_ui_publish = () => false;   /* the Screen view: nobody watching */
/* The shim's PHYSICAL Shift (shadow_control->shift_held, read from the
 * hardware buffer before routing) — what dAVEBOx follows in co-run. */
let physShift = 0;
globalThis.shadow_get_shift_held = () => physShift;
let physVol = 0;
globalThis.shadow_get_volume_touched = () => physVol;
globalThis.host_open_service = (id, opts) => { opened = { id, opts }; return true; };
globalThis.host_close_service = () => true;
globalThis.move_midi_inject_to_move = () => {};
globalThis.host_system_cmd = () => 0; globalThis.host_read_file = () => '';
globalThis.host_file_exists = () => false; globalThis.host_write_file = () => true;
globalThis.host_ensure_dir = () => true; globalThis.host_remove_dir = () => true;
globalThis.host_module_set_param = () => {}; globalThis.host_module_get_param = () => '';
globalThis.shadow_get_param = () => ''; globalThis.shadow_set_param = () => 1;
globalThis.host_vol_block = () => {}; globalThis.host_edit_cc_block = () => {};
globalThis.clear_screen = () => {}; globalThis.print = () => {};
globalThis.fill_rect = () => {}; globalThis.draw_rect = () => {}; globalThis.set_pixel = () => {};
/* ⚠ The REAL semantics, not a no-op: `stipple_rect` REMOVES half the ink of
 * whatever is already drawn, so a rig that counts pixels must see that happen
 * or its thresholds mean something different here than on the device. */
globalThis.stipple_rect = (x, y, w, h, value, phase) => {
    for (let yi = y; yi < y + h; yi++)
        for (let xi = (((x + yi) & 1) === ((phase || 0) & 1)) ? x : x + 1; xi < x + w; xi += 2)
            globalThis.set_pixel(xi, yi, value);
};
globalThis.move_midi_internal_send = () => {}; globalThis.move_midi_external_send = () => {};
globalThis.set_led = () => {};
globalThis.host_ext_midi_remap_clear = () => {}; globalThis.host_ext_midi_remap_set = () => {};
globalThis.host_ext_midi_remap_enable = () => {};

/* shadow_constants.h — the authority. Values copied, then PINNED against the
 * header text below so a drift fails here instead of on the device. */
const GRP = { PADS: 1 << 1, STEPS: 1 << 2, DEAD_TRANSPORT: 1 << 3, JOG_TURN: 1 << 4, JOG_CLICK: 1 << 27,
    TRACK: 1 << 5, KNOBS: 1 << 6, MASTER: 1 << 7, SHIFT: 1 << 8, BACK: 1 << 9,
    MENU: 1 << 10, TOUCH: 1 << 11, MUTE: 1 << 12, PLAY: 1 << 13, REC: 1 << 14,
    KEEP_BACK: 1 << 15, SAMPLE: 1 << 16, LOOP: 1 << 17, COPY: 1 << 18, DELETE: 1 << 19 };

async function main() {
const { readFileSync } = await import('fs');
const { S } = await import('../../ui/ui_state.mjs');
const corun = await import('../../ui/ui_corun.mjs');

step('header pin: the copied group values match src/host/shadow_constants.h', () => {
    const h = readFileSync('../src/host/shadow_constants.h', 'utf8');
    for (const [name, val, macro] of [
        ['SHIFT', GRP.SHIFT, 'CORUN_GRP_SHIFT'], ['PLAY', GRP.PLAY, 'CORUN_GRP_PLAY'],
        ['REC', GRP.REC, 'CORUN_GRP_REC'], ['SAMPLE', GRP.SAMPLE, 'CORUN_GRP_SAMPLE'],
        ['LOOP', GRP.LOOP, 'CORUN_GRP_LOOP'], ['COPY', GRP.COPY, 'CORUN_GRP_COPY'],
        ['DELETE', GRP.DELETE, 'CORUN_GRP_DELETE'], ['MUTE', GRP.MUTE, 'CORUN_GRP_MUTE'],
        ['JOG_TURN', GRP.JOG_TURN, 'CORUN_GRP_JOG_TURN'], ['JOG_CLICK', GRP.JOG_CLICK, 'CORUN_GRP_JOG_CLICK'],
    ]) {
        const m = h.match(new RegExp(macro + '\\s+\\(1u << (\\d+)\\)'));
        if (!m) throw new Error(macro + ' not found in the header');
        if ((1 << parseInt(m[1], 10)) !== val)
            throw new Error(name + ': header says bit ' + m[1]);
    }
});

step('move-native declares the ruled split', () => {
    S.sessionView = false; S.moveCoRunTrack = -1;
    S.trackChannel[2] = 1; S.trackRoute[2] = 1;
    corun.enterMoveNativeCoRun(2, 'track');
    if (!opened || opened.id !== 'move_native') throw new Error('service not opened');
    const m = opened.opts.keep_mask;
    /* RE-RULED by Josh 2026-08-24, after living with the first cut: cede exactly
     * the instrument-editing controls, keep everything else "fully as it is
     * outside of co-run in track view". TRACK moved KEEP-side with that — they
     * are the clip buttons, and selecting clips is what they do everywhere
     * else. Shift stayed ours then (no recalled use for it in Move's editor);
     * CEDED 2026-09-28 — Move needs it for Shift+jog, and dAVEBOx follows the
     * physical Shift instead (the steps below). */
    /* ⭑⭑ COPY and DELETE are KEPT because a pad-based gesture must live on the
     * same side as the PADS: Move's copy is hold-Copy, tap-source, tap-dest, so
     * ceding the button while keeping the pads hands Move a modifier it never
     * sees taps for and the gesture completes nowhere. Josh reported it as
     * copy not copying; Delete was his own correction.
     * ⚠ MUTE is still ceded and has the same defect — left as ruled, not
     * reversed unasked. If it ever moves, it moves for this reason. */
    /* ⭑ The jog CLICK is kept since 2026-10-08 — only to be timed: a short one
     * is passed on to Move, a held one is the bank map. The TURN is Move's. */
    const mustKeep = ['PADS', 'STEPS', 'MENU', 'TRACK',
                      'PLAY', 'REC', 'SAMPLE', 'LOOP', 'DELETE', 'JOG_CLICK'];
    const mustCede = ['JOG_TURN', 'KNOBS', 'MASTER', 'BACK', 'TOUCH', 'MUTE', 'SHIFT'];
    for (const g of mustKeep) if (!(m & GRP[g])) throw new Error('does not keep ' + g);
    for (const g of mustCede) if (m & GRP[g]) throw new Error('keeps ' + g + ' (must cede)');
    if (m & 1) throw new Error('keeps the OLED with no map up');
    if (m & GRP.DEAD_TRANSPORT)
        throw new Error('the RETIRED transport bit is back in the mask');
    if (!(m & GRP.KEEP_BACK)) throw new Error('lost the framework Back-exit opt-out');
    /* Back at the top of Move's editor ends the co-run (2026-09-28): the host's
     * flag, pinned to its header value. */
    const hdr = readFileSync('../src/host/shadow_constants.h', 'utf8').match(/CORUN_KEEP_BACK_TOP_EXIT\s+\(1u << (\d+)\)/);
    if (!hdr) throw new Error('CORUN_KEEP_BACK_TOP_EXIT not in shadow_constants.h');
    if (!(m & (1 << parseInt(hdr[1], 10)))) throw new Error('the track co-run does not ask for Back-at-top exit');
});

step('the LED mask matches the keep mask — no lights/input split any more', () => {
    /* There used to be one: we owned CC 40-43's LIGHTS to blink a paired-track
     * indicator while their PRESSES ceded to Move. Both halves are ours now, so
     * a divergence here would mean a surface we light but cannot operate. */
    const m = opened.opts.led_keep_mask;
    /* the Back-at-top FLAG is not a group, and the jog click has no light */
    const inputGroups = opened.opts.keep_mask & ~(1 << 26) & ~GRP.JOG_CLICK;
    if (m !== (inputGroups | GRP.TRACK))
        throw new Error('led mask drifted: ' + m + ' vs ' + (inputGroups | GRP.TRACK));
    if (!(opened.opts.keep_mask & GRP.TRACK))
        throw new Error('TRACK is lit but its presses cede — lights without input');
});

/* ── the LIT pad keeps its track colour in co-run ──────────────────────────
 *
 * Josh's other half of the same ruling: the inverted co-run pad scheme stays,
 * but "the last pressed pad" must still read as this track. Added because a
 * mutation proved it uncovered — flipping the lit pad back to White passed
 * every other test in the suite. Captured at the wire, the way the bank-jog
 * test does it: setLED emits [0x09, 0x90, note, color]. */
await import('../../ui/ui.js');          /* installs onMidiMessageInternal */
const ledsMod2 = await import('../../ui/ui_leds.mjs');
const constsMod2 = await import('../../ui/ui_constants.mjs');
const ifMod2 = await import('/data/UserData/schwung/shared/input_filter.mjs');

step('⭑ co-run pads wear the SAME colours as outside co-run (no inversion, 2026-09-28)', () => {
    /* Josh, 2026-09-28: "now that move tracks in corun behave substantially
     * similar to regular davebox tracks i don't think we need that 'you're now
     * somewhere else' signifier that the inverted pads provided." */
    const { updateTrackLEDs, invalidateLEDCache } = ledsMod2;
    const { TRACK_PAD_BASE, PAD_MODE_MELODIC_SCALE, PAD_MODE_DRUM } = constsMod2;

    S.sessionView = false;
    S.activeTrack = 2;
    S.activeBank = 0;                       /* not AUTO — that greys everything */
    S.ledInitComplete = true;
    if (!S.bankParams)
        S.bankParams = Array.from({ length: 8 }, () =>
            Array.from({ length: 12 }, () => new Array(8).fill(0)));

    const grid = () => {
        const seen = {};
        ifMod2.clearAllLEDs();
        globalThis.move_midi_internal_send = (b) => {
            if (b && b[1] === 0x90 && b[2] >= TRACK_PAD_BASE && b[2] < TRACK_PAD_BASE + 32)
                seen[b[2]] = b[3];
        };
        invalidateLEDCache();
        updateTrackLEDs();
        globalThis.move_midi_internal_send = () => {};
        return seen;
    };
    for (const mode of [PAD_MODE_MELODIC_SCALE, PAD_MODE_DRUM]) {
        S.trackPadMode[2] = mode;
        const pitch = S.padNoteMap[0] + S.trackOctave[2] * 12;
        S.liveActiveNotes = new Set(pitch >= 0 && pitch <= 127 ? [pitch] : []);
        S.moveCoRunTrack = -1;
        const outside = grid();
        S.moveCoRunTrack = 2;
        const inside = grid();
        S.moveCoRunTrack = -1;
        S.liveActiveNotes = new Set();
        const name = mode === PAD_MODE_DRUM ? 'drum' : 'melodic';
        /* CONTROL: the capture sees a real grid — several colours, all 32 pads. */
        if (Object.keys(outside).length !== 32 || new Set(Object.values(outside)).size < 2)
            throw new Error(name + ': control failed — the capture saw ' + Object.keys(outside).length +
                            ' pads in ' + new Set(Object.values(outside)).size + ' colour(s)');
        const diff = Object.keys(outside).filter((k) => outside[k] !== inside[k]);
        if (diff.length)
            throw new Error(name + ': ' + diff.length + ' pad(s) change colour in co-run, e.g. note ' + diff[0] +
                            ': ' + outside[diff[0]] + ' -> ' + inside[diff[0]]);
    }
});

/* ── Copy is FORWARDED to Move in co-run ───────────────────────────────────
 *
 * Josh: "mute + pad works to mute move pads natively. so copy should too,
 * right?" It could not, and no mask setting would have fixed it — the
 * framework's legacy carve-out keeps the EDIT group (Copy/Delete/Undo/Capture)
 * with the TOOL regardless of keep_mask, so Move never saw CC 60. Mute works
 * because CC 88 is outside that group AND pad presses are already injected. So
 * Copy takes the same road: inject it.
 *
 * ⚠ Two halves, and the second is the one that would rot silently: forwarding
 * WITHOUT standing our own gesture down would run both copies off one press. */
step('⭑ co-run FORWARDS Copy to Move, and stands our own copy gesture down', () => {
    const sent = [];
    const prev = globalThis.move_midi_inject_to_move;
    globalThis.move_midi_inject_to_move = (b) => { sent.push(Array.from(b)); };

    S.sessionView = false;
    S.moveCoRunTrack = 2;
    S.copyHeld = false; S.copySrc = null;
    globalThis.onMidiMessageInternal(new Uint8Array([0xB0, 60, 127]));

    globalThis.move_midi_inject_to_move = prev;
    S.moveCoRunTrack = -1;

    const copyMsg = sent.find((m) => m[1] === 0xB0 && m[2] === 60);
    if (!copyMsg)
        throw new Error('Copy was not forwarded to Move — it stays with the tool ' +
                        'by carve-out, so nothing native can ever see it');
    if (copyMsg[3] !== 127)
        throw new Error('forwarded the wrong value: ' + copyMsg[3]);
    if (S.copyHeld)
        throw new Error('our own copy gesture armed too — one press, two copies');
});

step('⚠ CONTROL: outside co-run, Copy is OURS and is not forwarded', () => {
    /* Without this the step above passes just as well against a Copy handler
     * that forwards unconditionally and never works anywhere. */
    const sent = [];
    const prev = globalThis.move_midi_inject_to_move;
    globalThis.move_midi_inject_to_move = (b) => { sent.push(Array.from(b)); };

    S.moveCoRunTrack = -1;
    S.copyHeld = false;
    globalThis.onMidiMessageInternal(new Uint8Array([0xB0, 60, 127]));

    globalThis.move_midi_inject_to_move = prev;
    if (sent.some((m) => m[1] === 0xB0 && m[2] === 60))
        throw new Error('Copy is forwarded to Move OUTSIDE co-run');
    if (!S.copyHeld)
        throw new Error('Copy no longer arms our own gesture outside co-run');
    S.copyHeld = false;
});

/* ── co-run lands on a CLIP bank ───────────────────────────────────────────
 *
 * Josh, 2026-08-24: "entering co-run should always land on a clip bank."
 *
 * ⭑ This is the resolution of the "step buttons do nothing in co-run" report,
 * and it was NOT an input bug. Instrumentation showed the presses arriving
 * fine, no modifier stuck — and `bank=6`, AUTOMATION. Steps there edit
 * automation lanes, so with no lane armed the row is silently inert. Co-run is
 * reached through SOUND + CONFIG, which sits one jog PAST automation, so the
 * bank underneath was reliably the one that makes steps look dead.
 *
 * ⚠ trackActiveBank must move too: soundExit and every track-switch site
 * restore activeBank from it, so setting only the live value gets undone by
 * whichever runs first. */
step('⭑ entering co-run leaves the track on the bank it was on (2026-09-24)', () => {
    /* Josh, 2026-09-25, accepting call b: co-run no longer moves the bank. The
     * 08-24 clip-bank landing existed because the Sound menu used to put the
     * track on SOUND+CFG, leaving whatever the jog last walked through
     * underneath; the menu no longer touches the bank. */
    S.sessionView = false;
    S.moveCoRunTrack = -1;
    S.activeTrack = 2;
    S.trackChannel[2] = 1; S.trackRoute[2] = 1;
    S.activeBank = 3; S.trackActiveBank[2] = 3;

    corun.enterMoveNativeCoRun(2, 'sound');

    if (S.activeBank !== 3 || S.trackActiveBank[2] !== 3)
        throw new Error('co-run moved the bank: live ' + S.activeBank + ' recorded ' + S.trackActiveBank[2]);
    S.moveCoRunTrack = -1;
});

/* ── Undo and Capture are NOT forwarded — a RULING, not an omission ────────
 *
 * Copy takes the injection road out of the legacy carve-out (above). The
 * obvious next move is to "finish the set" with the other two EDIT-group
 * buttons, and Josh ruled on 2026-08-25 that neither goes:
 *
 *   · UNDO — dAVEBOx KEEPS CORUN_GRP_SHIFT in co-run, so Move firmware never
 *     sees Shift held. A forwarded Shift+Undo would land on Move as a PLAIN
 *     undo and redo would be unreachable; injecting a synthetic Shift is the
 *     scheme that double-tap-latched Move's own Shift.
 *   · CAPTURE — Capture+scene row and Capture+pad (drum-lane select) would have
 *     to be surrendered in co-run, and the drum case IS the co-run case.
 *
 * ⚠ These steps assert the NEGATIVE, so each also asserts that our own handler
 * still ran — otherwise they would pass just as well against a handler that
 * was deleted or that returned early. */
step('⭑ co-run does NOT forward Undo — it stays dAVEBOx\'s, and ours still runs', () => {
    const sent = [];
    const prev = globalThis.move_midi_inject_to_move;
    globalThis.move_midi_inject_to_move = (b) => { sent.push(Array.from(b)); };

    S.sessionView = false;
    S.moveCoRunTrack = 2;
    S.shiftHeld = false;
    S.undoAvailable = true; S.redoAvailable = false; S.undoSeqArpSnapshot = null;
    globalThis.onMidiMessageInternal(new Uint8Array([0xB0, 56, 127]));

    globalThis.move_midi_inject_to_move = prev;
    S.moveCoRunTrack = -1;

    if (sent.some((m) => m[1] === 0xB0 && m[2] === 56))
        throw new Error('Undo was forwarded to Move — ruled against 2026-08-25 ' +
                        '(Move never sees our Shift, so redo would be unreachable)');
    if (S.undoAvailable || !S.redoAvailable)
        throw new Error('our own undo did not run in co-run, so the negative above ' +
                        'proves nothing');
});

step('⭑ co-run does NOT forward Capture — the modifier gestures stay ours', () => {
    const sent = [];
    const prev = globalThis.move_midi_inject_to_move;
    globalThis.move_midi_inject_to_move = (b) => { sent.push(Array.from(b)); };

    S.sessionView = false;
    S.moveCoRunTrack = 2;
    S.captureHeld = false;
    globalThis.onMidiMessageInternal(new Uint8Array([0xB0, 52, 127]));

    globalThis.move_midi_inject_to_move = prev;
    S.moveCoRunTrack = -1;

    if (sent.some((m) => m[1] === 0xB0 && m[2] === 52))
        throw new Error('Capture was forwarded to Move — ruled against 2026-08-25 ' +
                        '(Capture+row and Capture+pad would be lost in co-run)');
    if (!S.captureHeld)
        throw new Error('our own Capture hold did not arm in co-run, so the negative ' +
                        'above proves nothing');
    S.captureHeld = false;
});

/* ── Shift+Note/Session no longer OPENS anything ───────────────────────────
 *
 * Josh, 2026-08-24: "I want to retire shift+menu to enter sound mode now that
 * we have that bank set up" — SOUND + CONFIG (track view) and MASTER + SEND FX
 * (session view) are both jog banks now, so the gesture was a second door to a
 * place the jog already reaches, and having two doors is what let people enter
 * co-run by a route that skipped the bank walk.
 *
 * ⚠ Source-pinned rather than driven: the opener is GONE, and a dispatch test
 * can only show that nothing happened — which is equally true if the whole
 * handler broke. The pin names the two things that must not come back. */
step('⚠ Shift+Note/Session opens neither sound mode nor the session buses', () => {
    const src = readFileSync('ui/ui_input_cc.mjs', 'utf8');
    const i = src.indexOf('if (d1 === MoveNoteSession)');
    if (i < 0) throw new Error('the Note/Session handler moved — re-anchor this pin');
    /* ⚠⚠ The window is bounded by the NEXT HANDLER, not by a character count.
     * It used to be `slice(i, i + 4000)`, and on 2026-08-26 a comment added
     * inside this handler pushed `soundExit()` to offset 3999 — one character
     * past the edge — so the pin failed against a tree where the closer was
     * present and working. A pin whose window is a magic number reports on how
     * much PROSE it is looking at, not on the code.
     * [[source-pins-must-read-code-not-prose]] */
    const nextHandler = src.indexOf('if (d1 === MoveLoop', i);
    if (nextHandler < 0)
        throw new Error('cannot bound the Note/Session handler — the sibling anchor ' +
                        '(MoveLoop) moved, so this pin no longer knows where it ends');
    const body = src.slice(i, nextHandler);
    if (/pendingBusMenu\s*=\s*true/.test(body))
        throw new Error('Shift+Note opens the session buses again');
    /* ⚠⚠ RETIRED 2026-10-04 (Josh: "remove the shift note/session shortcuts
     * in both session and track view since all those are now available through
     * the pad map"). Shift + Note/Session opens NOTHING: no menu, no
     * instrument, no session bus. The handler may not name any of them. */
    for (const opener of ['shiftNoteSessionAction', 'openTrackInstrument', 'soundEnterMasterFx',
                          'soundEnterBuses', 'soundShowMenu', 'pendingSoundEnterMenu'])
        if (body.indexOf(opener) >= 0)
            throw new Error('the Note/Session handler names ' + opener + ' — the Shift opener is back');
    if (!/if \(S\.shiftHeld\) \{[\s\S]{0,1600}?_modalSwallowCC = MoveNoteSession;\s*return;/.test(body))
        throw new Error('Shift + Note/Session is no longer swallowed — it falls through to the view switch');
});

/* ── SHIFT IN CO-RUN (Josh, 2026-09-28) ─────────────────────────────────────
 * Shift is ceded to Move (it needs Shift+jog), so CC 49 never reaches us in
 * co-run. dAVEBOx follows the PHYSICAL Shift for its own gestures — driven
 * here with NO CC 49 at all, only the host's hardware read. And Shift+pad no
 * longer switches tracks in co-run: it moved ours while Move's OLED and jog
 * stayed on the old track ("a dormant trap"). */
const constsS = await import('../../ui/ui_constants.mjs');
const ticks = (n) => { for (let i = 0; i < n; i++) { S.tickCount++; globalThis.tick(); } };
const pad = (d1) => { globalThis.onMidiMessageInternal(new Uint8Array([0x90, d1, 100]));
                      globalThis.onMidiMessageInternal(new Uint8Array([0x80, d1, 0])); };

step('⭑ co-run: dAVEBOx follows the PHYSICAL Shift (no CC 49 arrives)', () => {
    S.sessionView = false; S.globalMenuOpen = false; S.awaitingProjectSelect = false;
    S.moveCoRunTrack = 2; S.shiftHeld = false; physShift = 1; physVol = 1;   /* Shift + Vol + Step 2 */
    globalThis.onMidiMessageInternal(new Uint8Array([0x90, 17, 127]));   /* Step 2 */
    globalThis.onMidiMessageInternal(new Uint8Array([0x80, 17, 0]));
    const opened = S.globalMenuOpen;
    physShift = 0; physVol = 0; ticks(1);
    if (!opened) throw new Error('Shift+Step 2 did not open Project Settings in co-run — ' +
                                 'dAVEBOx did not see the hardware Shift');
    if (S.shiftHeld) throw new Error('Shift stayed held after the hardware released it');
    S.globalMenuOpen = false; S.moveCoRunTrack = -1;
});

step('⭑ co-run: bare Shift + Step (no Volume touch) is not a shortcut', () => {
    S.sessionView = false; S.globalMenuOpen = false;
    S.moveCoRunTrack = 2; S.shiftHeld = false; physShift = 1; physVol = 0;
    globalThis.onMidiMessageInternal(new Uint8Array([0x90, 17, 127]));
    globalThis.onMidiMessageInternal(new Uint8Array([0x80, 17, 0]));
    const opened = S.globalMenuOpen;
    physShift = 0; ticks(1);
    S.globalMenuOpen = false; S.moveCoRunTrack = -1;
    if (opened) throw new Error('bare Shift + Step 2 opened Project Settings in co-run');
});

step('co-run: Shift + a bottom-row pad does NOTHING (retired 2026-10-08) — and a Shift still held when co-run ends is told to Move', () => {
    corun.initPrimarySurface();
    S.sessionView = false; S.globalMenuOpen = false;
    S.activeTrack = 2; S.trackRoute[2] = 1; S.trackChannel[2] = 1;
    corun.enterMoveNativeCoRun(2, 'sound');
    let closed = 0; const prevClose = globalThis.host_close_service;
    globalThis.host_close_service = () => { closed++; return true; };
    physShift = 1;
    pad(constsS.TRACK_PAD_BASE + 5);
    if (closed !== 0 || S.activeTrack !== 2 || S.moveCoRunTrack !== 2)
        throw new Error('Shift + pad still acts in co-run: closed ' + closed + ' track ' + (S.activeTrack + 1));
    corun.exitMoveNativeCoRun();
    globalThis.host_close_service = prevClose;
    if (closed !== 1) throw new Error('co-run was not closed (' + closed + ')');
    const sentToMove = []; const prevInj = globalThis.move_midi_inject_to_move;
    globalThis.move_midi_inject_to_move = (b) => { sentToMove.push(Array.from(b).join()); };
    onReturn('move_native', null);                     /* the host reports the close */
    globalThis.move_midi_inject_to_move = prevInj;
    if (!sentToMove.includes('11,176,49,0'))
        throw new Error('Move was never told Shift came up (it was ceded to Move, and the release came to us): ' +
                        JSON.stringify(sentToMove));
    if (S.moveCoRunTrack !== -1) throw new Error('still in co-run');
    if (!S.shiftHeld) throw new Error('a Shift still held after co-run ends was forgotten');
    physShift = 0; physVol = 0; ticks(1);
    globalThis.onMidiMessageInternal(new Uint8Array([0xB0, 49, 0]));
});

process.exit(failed);
}
main().catch((e) => { console.error(e && e.stack ? e.stack : e); process.exit(1); });
