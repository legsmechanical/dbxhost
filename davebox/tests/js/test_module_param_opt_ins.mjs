import './_bulk_get_stub.mjs';
/* tests/js/test_module_param_opt_ins.mjs — WHAT A MODULE DECLARES ON A PARAM
 * REACHES dAVEBOx's MODULE EDITOR.
 *
 * Stock Schwung 1.10 honours four per-param opt-ins in its knob grid:
 *   display: "big"      an enum or number drawn in the big face, no peek
 *   peek: false         an enum that never raises the option panel
 *   commit: "release"   the knob shows every detent, the module hears only
 *                       where the hand lets go
 *   turn: "absolute"    a two-option choice that turns by direction
 * They live in the shared param_pages library, and dAVEBOx's editor is that
 * library (createParamPagesBinding) — so this drives the editor the way a user
 * does (the pad map opens the instrument editor, knob CCs turn its cells, the
 * knob's touch note holds it) and asserts what the editor shows and writes.
 * Each opt-in sits beside an UNDECLARED control that must behave the old way,
 * or the assertion beside it proves nothing. Rig from
 * test_grid_knob_live_reseed.mjs. */
let failed = 0;
function ok(label) { console.log(`  ok   — ${label}`); }
function bad(label, e) { console.error(`  FAIL — ${label}: ${e && e.stack ? e.stack : e}`); failed = 1; }
function step(label, fn) { try { fn(); ok(label); } catch (e) { bad(label, e); } }
function assert(c, m) { if (!c) throw new Error(m); }

const TGTS = ['None', 'A', 'B', 'C', 'D', 'E', 'F', 'G'];
const CP = [
    { key: 'cond', name: 'Condition', type: 'enum', options: ['1:1', '1:2', '2:2', '3:4'], display: 'big' },
    { key: 'mode', name: 'Mode', type: 'enum', options: ['Uni', 'Bi', 'Mid', 'Neg'], peek: false },
    { key: 'shape', name: 'Shape', type: 'enum', options: ['Uni', 'Bi', 'Mid', 'Neg'] },
    { key: 'tgt', name: 'Target', type: 'enum', options: TGTS, commit: 'release' },
    { key: 'dest', name: 'Dest', type: 'enum', options: TGTS },
    { key: 'lay', name: 'Layout', type: 'enum', options: ['Chromatic', 'In Key'], turn: 'absolute' },
];
const KEYS = CP.map((p) => p.key);
const HIER = JSON.stringify({ levels: { root: { name: 'Optin', params: CP.map((p) => ({ key: p.key })), knobs: KEYS } } });
const CHAIN = {
    'synth:module': 'optin',
    'synth:ui_hierarchy': HIER,
    'synth:chain_params': JSON.stringify(CP),
};
const DEV = {};
for (const k of KEYS) DEV['synth:' + k] = '0';
globalThis.host_system_cmd = () => 0; globalThis.host_read_file = () => '';
globalThis.host_ui_publish = () => false;
globalThis.host_file_exists = () => false;
globalThis.host_write_file = () => true;
globalThis.host_ensure_dir = () => true; globalThis.host_remove_dir = () => true;
globalThis.host_module_set_param = () => {};
globalThis.host_module_set_params = () => true;
globalThis.host_module_get_param = () => '';
globalThis.shadow_get_param = (slot, key) => (slot === 1 && key in CHAIN ? CHAIN[key]
    : (slot === 1 && key in DEV ? DEV[key] : ''));
const writes = [];
globalThis.shadow_set_param = (slot, key, val) => {
    if (slot === 1 && key in DEV) { DEV[key] = String(val); writes.push([key, String(val)]); }
    return 1;
};
globalThis.shadow_set_params = () => true; globalThis.shadow_get_params = () => '';
globalThis.shadow_send_midi_to_dsp = () => {};
globalThis.shadow_get_shift_held = () => 0;
globalThis.host_vol_block = () => {}; globalThis.host_edit_cc_block = () => {};
globalThis.host_autosave_hold = () => {};
globalThis.clear_screen = () => {}; globalThis.print = () => {}; globalThis.fill_rect = () => {};
globalThis.draw_rect = () => {}; globalThis.stipple_rect = () => {};
globalThis.text_width = (t) => Math.max(0, String(t).length * 6 - 1);
globalThis.set_pixel = () => {}; globalThis.pixel_print = () => {}; globalThis.flush_display = () => {};
globalThis.move_midi_internal_send = () => true;
globalThis.move_midi_external_send = () => {}; globalThis.set_led = () => {};
globalThis.host_ext_midi_remap_clear = () => {}; globalThis.host_ext_midi_remap_set = () => {};
globalThis.host_ext_midi_remap_enable = () => {};

async function main() {
const { stubParamPagesDevice } = await import('./stubs/param_pages_device.mjs');
stubParamPagesDevice();
await import('../../ui/ui.js');
const { S } = await import('../../ui/ui_state.mjs');
const { BANKS } = await import('../../ui/ui_constants.mjs');
const snd = await import('../../ui/ui_sound.mjs');

const T = 1;                                           /* track 2: melodic, slot 1 */
S.ledInitComplete = true; S.stateLoading = false; S.bootSplashMs = 0;
S.awaitingProjectSelect = false; S.sessionView = false; S.activeTrack = T;
for (let i = 0; i < 8; i++) { S.trackRoute[i] = 0; S.trackChannel[i] = i + 1; }
S.bankParams = Array.from({ length: 8 }, () => Array.from({ length: BANKS.length }, () => new Array(8).fill(0)));
S.tickCount = 1000; S.pendingDspSync = 0; S.pendingSetLoad = false; S.clockFollowTicks = true;
S.trackActiveClip[T] = 0; S.trackQueuedClip[T] = -1;
const cc = (d1, d2) => globalThis.onMidiMessageInternal(new Uint8Array([0xB0, d1, d2]));
const ticks = (n) => { for (let i = 0; i < n; i++) { S.tickCount++; globalThis.tick(); } };
const note = (n, v) => globalThis.onMidiMessageInternal(new Uint8Array([v ? 0x90 : 0x80, n, v]));
const wait = (ms) => { const t0 = Date.now(); while (Date.now() - t0 < ms) {} };

/* The pad map's instrument pad opens the module editor. */
S.activeBank = 1; S.trackActiveBank[T] = 1; S.bankCardLatched = false;
ticks(2);
cc(3, 127); ticks(60); note(90, 127); ticks(2); note(90, 0); ticks(2); cc(3, 0); ticks(10);

const slotOf = (k) => (snd.soundPPForTest().page.keys || []).indexOf(k);
/* One detent on the key's knob, as the hardware sends it; 64+ is counter-clockwise. */
const turn = (k, dir = 1) => { cc(71 + slotOf(k), dir > 0 ? 1 : 127); wait(25); ticks(2); };
const turnN = (k, n, dir = 1) => { for (let i = 0; i < n; i++) turn(k, dir); };
const touch = (k, down) => { note(slotOf(k), down ? 127 : 0); ticks(2); };
const peek = () => snd.soundPPForTest().peek;
const cell = (k) => (snd.soundParamPageModel().cells || []).find((c) => c && c.key === k);
const writesOf = (k) => writes.filter(([w]) => w === 'synth:' + k).map(([, v]) => v);

step('rig: the instrument editor is up with every declared key on its page', () => {
    assert(snd.soundInEditor(), 'the instrument editor is not up');
    const pp = snd.soundPPForTest();
    assert(pp.on && pp.page, 'the grid is not the editor on screen: ' + JSON.stringify(pp.terms));
    for (const k of KEYS) assert(slotOf(k) >= 0, k + ' is not on the page: ' + JSON.stringify(pp.page.keys));
});

step('display:"big" — the declared enum draws in the big face; its undeclared twin is a square', () => {
    assert(cell('cond') && cell('cond').widget === 'bignum',
        'the declared enum drew as ' + JSON.stringify(cell('cond') && cell('cond').widget));
    assert(cell('shape') && cell('shape').widget === 'enum',
        'control: an undeclared enum drew as ' + JSON.stringify(cell('shape') && cell('shape').widget));
});

step('control: turning an undeclared enum raises the option peek', () => {
    turnN('shape', 6);
    assert(peek(), 'no peek over an undeclared enum — the checks below would measure nothing');
});

step('display:"big" — turning the big enum raises no peek over its own readout', () => {
    turnN('cond', 6);
    assert(DEV['synth:cond'] !== '0', 'rig: the turn did not move the big enum');
    assert(!peek(), 'the peek came up over a big cell');
});

step('peek:false — the declaring enum turns without the panel', () => {
    turnN('shape', 6);
    assert(peek(), 'rig: the control did not raise the peek again');
    turnN('mode', 6);
    assert(DEV['synth:mode'] !== '0', 'rig: the turn did not move Mode');
    assert(!peek(), 'peek:false still raised the panel');
});

step('control: an undeclared enum writes while the hand is still on it', () => {
    touch('dest', true);
    turnN('dest', 16);
    assert(writesOf('dest').length >= 2, 'expected per-detent writes, got ' + JSON.stringify(writesOf('dest')));
    touch('dest', false);
});

step('commit:"release" — nothing reaches the module while held, one write on release', () => {
    touch('tgt', true);
    turnN('tgt', 16);
    /* Held past the one-second backstop: a finger on the knob outranks it. */
    wait(1100); ticks(10);
    assert(writesOf('tgt').length === 0, 'wrote while held: ' + JSON.stringify(writesOf('tgt')));
    touch('tgt', false);
    /* The editor's writes leave on the next tick. */
    wait(30); ticks(4);
    const w = writesOf('tgt');
    assert(w.length === 1, 'the release should write exactly once, got ' + JSON.stringify(w));
    assert(w[0] !== '0', 'the release wrote the old value');
});

step('turn:"absolute" — clockwise lands on the second option and stays; counter-clockwise the first', () => {
    turnN('lay', 4); wait(30); ticks(4);
    assert(DEV['synth:lay'] === '1', 'clockwise landed on ' + DEV['synth:lay']);
    turnN('lay', 8); wait(30); ticks(4);
    assert(DEV['synth:lay'] === '1', 'a continued clockwise turn left the second option: ' + DEV['synth:lay']);
    turnN('lay', 4, -1); wait(30); ticks(4);
    assert(DEV['synth:lay'] === '0', 'counter-clockwise landed on ' + DEV['synth:lay']);
});

if (failed) { console.error('FAIL'); process.exit(1); }
console.log('PASS: display:big, peek:false, commit:release and turn:absolute reach the module editor');
}
main().catch((e) => { console.error(e && e.stack ? e.stack : e); process.exit(1); });
