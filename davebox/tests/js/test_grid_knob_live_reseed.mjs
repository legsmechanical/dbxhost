import './_bulk_get_stub.mjs';
/* tests/js/test_grid_knob_live_reseed.mjs — A KNOB IN THE MODULE EDITOR
 * CONTINUES FROM THE VALUE THE MODULE REPORTS, EXCEPT UNDER A HELD STEP.
 *
 * The shared page controller keeps a per-knob state between turns. When the
 * module moves a parameter by itself (an internal reset, automation playing
 * it), the read cursor shows the new value and the next detent must step from
 * THAT, not write the hand's old value back (test_knob_turn_follows_live_value.sh
 * pins the controller half).
 *
 * dAVEBOx's half: while a step is held, a turn edits that step's LOCK
 * (automationParamEdit), and what the module reports is not the lock — a
 * scaled lane plays a scaled value. Reseeding from it would put that value
 * into the lock on the first pause. The editor's io says a step is held
 * (ppIo heldStep), and the reseed stands down.
 *
 * Driven through the real gestures: the pad map opens the instrument editor,
 * the knob CC turns its cell, a step pad holds the step. Rig from
 * test_automation_hold_value.mjs. */
let failed = 0;
function ok(label) { console.log(`  ok   — ${label}`); }
function bad(label, e) { console.error(`  FAIL — ${label}: ${e && e.stack ? e.stack : e}`); failed = 1; }
function step(label, fn) { try { fn(); ok(label); } catch (e) { bad(label, e); } }
function assert(c, m) { if (!c) throw new Error(m); }

const HIER = JSON.stringify({
    levels: {
        root: {
            name: 'Nusaw',
            params: ['a', 'b', 'c', 'd'].map(k => ({ key: 'osc_' + k, name: 'Osc ' + k, type: 'float', min: 0, max: 1 })),
            knobs: ['osc_a', 'osc_b', 'osc_c', 'osc_d'],
        },
    },
});
const CHAIN = {
    'synth:module': 'nusaw',
    'synth:ui_hierarchy': HIER,
    'synth:chain_params': JSON.stringify(['a', 'b', 'c', 'd'].map(k => ({ key: 'osc_' + k, name: 'Osc ' + k, type: 'float', min: 0, max: 1, step: 0.01 }))),
};
/* What the module reports for each parameter: the test moves these by hand,
 * as the module (or a lane playing it) would. */
const DEV = { 'synth:osc_a': '0.5', 'synth:osc_b': '0.5', 'synth:osc_c': '0.5', 'synth:osc_d': '0.5' };
globalThis.host_system_cmd = () => 0; globalThis.host_read_file = () => '';
globalThis.host_ui_publish = () => false;
globalThis.host_file_exists = () => false;
globalThis.host_write_file = () => true;
globalThis.host_ensure_dir = () => true; globalThis.host_remove_dir = () => true;
globalThis.host_module_set_param = () => {};
globalThis.host_module_set_params = () => true;
globalThis.host_module_get_param = (k) => (k === 'pa_list' ? '' : '');
globalThis.shadow_get_param = (slot, key) => (slot === 1 && key in CHAIN ? CHAIN[key]
    : (slot === 1 && key in DEV ? DEV[key] : ''));
/* Every write the editor makes to the module, in order. */
const writes = [];
globalThis.shadow_set_param = (slot, key, val) => {
    if (slot === 1 && key in DEV) { DEV[key] = String(val); writes.push([key, Number(val)]); }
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
const STEP = (i) => 16 + i;
const wait = (ms) => { const t0 = Date.now(); while (Date.now() - t0 < ms) {} };

/* The pad map's instrument pad opens the module editor. */
S.activeBank = 1; S.trackActiveBank[T] = 1; S.bankCardLatched = false;
ticks(2);
cc(3, 127); ticks(60); note(90, 127); ticks(2); note(90, 0); ticks(2); cc(3, 0); ticks(10);
let knob = -1;

step('rig: the instrument editor is up with Osc c on a knob', () => {
    assert(snd.soundInEditor(), 'the instrument editor is not up');
    const pp = snd.soundPPForTest();
    assert(pp.on && pp.page, 'the grid is not the editor on screen: ' + JSON.stringify(pp.terms));
    knob = (pp.page.keys || []).indexOf('osc_c');
    assert(knob >= 0, 'osc_c is not on the page: ' + JSON.stringify(pp.page.keys));
});

/* One detent clockwise on the cell's knob, as the hardware sends it. */
const turn = () => { cc(71 + knob, 1); ticks(2); };
/* Long enough for the settle window to close and the read cursor to come
 * round to the key again (real time: the write throttle is wall-clock). */
const rest = () => { wait(60); ticks(60); };
const lastWrite = () => { const w = writes.filter(([k]) => k === 'synth:osc_c'); return w.length ? w[w.length - 1][1] : null; };

step('CONTROL: with no step held, the next detent continues from what the module reports', () => {
    for (let i = 0; i < 8; i++) turn();
    rest();
    const walked = lastWrite();
    assert(walked !== null && walked > 0.5, 'rig: the walk up wrote nothing above 0.5: ' + walked);
    DEV['synth:osc_c'] = '0.1';                    /* the module moved it by itself */
    rest();
    writes.length = 0;
    turn(); rest();
    const w = lastWrite();
    assert(w !== null && w < 0.3, 'the detent stepped from the stale ' + walked + ', wrote ' + w);
});

step('⭐ under a held step, a pause does not reseed the lock from what the module reports', () => {
    note(STEP(3), 127); ticks(2);
    assert(S.heldStep === 3, 'rig: step 4 is not held (' + S.heldStep + ')');
    const from = lastWrite();
    writes.length = 0;
    for (let i = 0; i < 8; i++) turn();
    rest();
    const lock = lastWrite();
    assert(lock !== null && lock > from, 'rig: the turn under the hold moved nothing from ' + from + ': ' + lock);
    /* What the module now reports is not the lock (a scaled lane plays a
     * scaled value). */
    DEV['synth:osc_c'] = '0.9';
    rest();
    writes.length = 0;
    turn(); ticks(2);
    const w = lastWrite();
    assert(w !== null && w > lock && w < lock + 0.05,
           'the lock jumped from ' + lock + ' to ' + w + ' — reseeded from the reported 0.9');
    note(STEP(3), 0); ticks(2);
});

if (failed) { console.error('FAIL'); process.exit(1); }
console.log('PASS: a grid knob continues from the live value, and a held step keeps its lock');
}
main().catch((e) => { console.error(e && e.stack ? e.stack : e); process.exit(1); });
