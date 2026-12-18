import './_bulk_get_stub.mjs';
/* tests/js/test_module_lfo_synced_rate.mjs — A MODULE'S SYNCED LFO RATE IS
 * DRAWN, IN dAVEBOx's MODULE EDITOR, AT THE SPEED IT PLAYS.
 *
 * A module may declare an LFO picture (`viz: { group, kind: "lfo", role }`)
 * whose rate is a tempo division ("16 bar".."1/32T"). The shared drawer took
 * that enum's option INDEX as the speed, so a synced 1/4 drew nothing like the
 * 2 Hz it plays at 120 BPM, and flipping the module's sync changed the picture
 * for no reason the sound gave (upstream #562 reads the division instead).
 *
 * Opened the way a user opens it (the pad map's instrument pad) and asserted
 * in PIXELS: the same module declares two LFO pictures, one on the division
 * enum (top row) and one on a free 0.1..20 Hz rate (bottom row); at 1/4 and
 * 2 Hz the two wave bands must be the same picture, and at 1/4 against 8 Hz
 * they must not (the control that proves the comparison can fail). */
let failed = 0;
function ok(label) { console.log(`  ok   — ${label}`); }
function bad(label, e) { console.error(`  FAIL — ${label}: ${e && e.stack ? e.stack : e}`); failed = 1; }
function step(label, fn) { try { fn(); ok(label); } catch (e) { bad(label, e); } }
function assert(c, m) { if (!c) throw new Error(m); }

const DIVS = ['16 bar', '15 bar', '14 bar', '13 bar', '12 bar', '11 bar', '10 bar', '9 bar',
    '8 bar', '7 bar', '6 bar', '5 bar', '4 bar', '3 bar', '2 bar',
    '1/1', '1/1T', '1/2', '1/2T', '1/4', '1/4T', '1/8', '1/8T',
    '1/16', '1/16T', '1/32', '1/32T'];
const SHAPES = ['Sine', 'Triangle', 'Saw', 'Square'];
const CP = [
    { key: 'a_rate', name: 'Rate', type: 'enum', options: DIVS, viz: { group: 'a', kind: 'lfo', role: 'rate' } },
    { key: 'a_depth', name: 'Depth', type: 'float', min: 0, max: 1, viz: { group: 'a', role: 'depth' } },
    { key: 'a_shape', name: 'Shape', type: 'enum', options: SHAPES, viz: { group: 'a', role: 'shape' } },
    { key: 'a_x', name: 'Level', type: 'float', min: 0, max: 1 },
    { key: 'b_rate', name: 'Rate', type: 'float', min: 0.1, max: 20, step: 0.1, viz: { group: 'b', kind: 'lfo', role: 'rate' } },
    { key: 'b_depth', name: 'Depth', type: 'float', min: 0, max: 1, viz: { group: 'b', role: 'depth' } },
    { key: 'b_shape', name: 'Shape', type: 'enum', options: SHAPES, viz: { group: 'b', role: 'shape' } },
    { key: 'b_x', name: 'Level', type: 'float', min: 0, max: 1 },
];
const KEYS = CP.map((p) => p.key);
const HIER = JSON.stringify({ levels: { root: { name: 'Lfos', params: CP.map((p) => ({ key: p.key })), knobs: KEYS } } });
const CHAIN = {
    'synth:module': 'lfos',
    'synth:ui_hierarchy': HIER,
    'synth:chain_params': JSON.stringify(CP),
};
const DEV = { 'synth:a_rate': String(DIVS.indexOf('1/4')), 'synth:a_depth': '1', 'synth:a_shape': '0', 'synth:a_x': '0.5',
              'synth:b_rate': '2', 'synth:b_depth': '1', 'synth:b_shape': '0', 'synth:b_x': '0.5' };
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
globalThis.print = () => {};
globalThis.draw_rect = () => {}; globalThis.stipple_rect = () => {};
globalThis.text_width = (t) => Math.max(0, String(t).length * 6 - 1);
globalThis.pixel_print = () => {}; globalThis.flush_display = () => {};
globalThis.move_midi_internal_send = () => true;
globalThis.move_midi_external_send = () => {}; globalThis.set_led = () => {};
globalThis.host_ext_midi_remap_clear = () => {}; globalThis.host_ext_midi_remap_set = () => {};
globalThis.host_ext_midi_remap_enable = () => {};

/* A REAL FRAMEBUFFER: the assertion is about the picture. */
const FB = new Uint8Array(128 * 64);
const px = (x, y, c) => { x = Math.round(x); y = Math.round(y); if (x >= 0 && x < 128 && y >= 0 && y < 64) FB[y * 128 + x] = c ? 1 : 0; };
globalThis.set_pixel = px;
globalThis.fill_rect = (x, y, w, h, c) => { for (let j = 0; j < h; j++) for (let i = 0; i < w; i++) px(x + i, y + j, c); };
globalThis.clear_screen = () => { FB.fill(0); };
globalThis.draw_line = (x0, y0, x1, y1, c) => {
    x0 = Math.round(x0); y0 = Math.round(y0); x1 = Math.round(x1); y1 = Math.round(y1);
    const dx = Math.abs(x1 - x0), dy = -Math.abs(y1 - y0), sx = x0 < x1 ? 1 : -1, sy = y0 < y1 ? 1 : -1;
    let e = dx + dy;
    for (;;) { px(x0, y0, c === undefined ? 1 : c); if (x0 === x1 && y0 === y1) break;
        const e2 = 2 * e; if (e2 >= dy) { e += dy; x0 += sx; } if (e2 <= dx) { e += dx; y0 += sy; } }
};
globalThis.fill_circle = () => {}; globalThis.draw_circle = () => {}; globalThis.draw_arc = () => {};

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


/* The two wave bands: the top row's graphic (cells 0-2) and the bottom row's,
 * each from its row's top to its label row (render_page_movy ROW0_Y/LBL0_Y,
 * ROW1_Y/LBL1_Y). */
const band = (y0, y1) => { const out = []; for (let y = y0; y < y1; y++) for (let x = 0; x < 96; x++) out.push(FB[y * 128 + x]); return out.join(''); };
const frame = () => { S.screenDirty = true; S.dirty = true; ticks(3); return { a: band(9, 24), b: band(33, 48) }; };
const settle = () => { const t0 = Date.now(); while (Date.now() - t0 < 30) {} ticks(80); };

step('rig: the editor is up and both LFO pictures are resolved', () => {
    const pp = snd.soundPPForTest();
    assert(snd.soundInEditor() && pp.on && pp.page, 'the instrument editor grid is not up');
    const viz = (snd.soundParamPageModel().viz || []).filter((g) => g && g.kind === 'lfo');
    assert(viz.length === 2, 'expected two LFO pictures, got ' + JSON.stringify(viz));
});

step('control: 1/4 against 8 Hz are different pictures', () => {
    DEV['synth:b_rate'] = '8'; settle();
    const f = frame();
    assert(f.a.indexOf('1') >= 0 && f.b.indexOf('1') >= 0, 'a wave band drew nothing');
    assert(f.a !== f.b, 'the comparison cannot tell 1/4 from 8 Hz');
});

step('⭐ a synced 1/4 draws exactly as 2 Hz does', () => {
    DEV['synth:b_rate'] = '2'; settle();
    const f = frame();
    assert(f.a === f.b, 'the synced 1/4 picture differs from the 2 Hz one');
});

step('and a synced 1/16 draws exactly as 8 Hz does', () => {
    DEV['synth:a_rate'] = String(DIVS.indexOf('1/16')); DEV['synth:b_rate'] = '8'; settle();
    const f = frame();
    assert(f.a === f.b, 'the synced 1/16 picture differs from the 8 Hz one');
});

if (failed) { console.error('FAIL'); process.exit(1); }
console.log('PASS: a module LFO synced to a division draws at the rate it plays, in the module editor');
}
main().catch((e) => { console.error(e && e.stack ? e.stack : e); process.exit(1); });
