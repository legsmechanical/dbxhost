import { openTrackConfigViaMap } from './_map_config.mjs';
/* tests/js/test_chain_ui_surface_claim.mjs — capabilities.claims_surface and
 * claimed Play/Record on a module's own CHAIN SCREEN (ui_chain.js), as stock
 * gives them (upstream #742, #633).
 *
 * On stock, "pads"/"steps" take those surfaces from Move while the module's
 * screen is up: presses go to the module only, Move's LED writes for them are
 * stripped, Move's colours come back on every exit, and the module hears
 * onSurfaceClaimed(bits) when it gains one. In a dAVEBOx session the surfaces
 * are dAVEBOx's, so it is dAVEBOx that stands aside and repaints.
 *
 * Play and Record reach a module's screen on stock as every other CC does, and
 * also reach Move's transport unless the module claims them (claims_ccs).
 *
 * The REAL gesture: TRACK CONFIG via the map -> FX 1 -> click.
 */
import './_bulk_get_stub.mjs';

let failed = 0;
function ok(l) { console.log(`  ok   — ${l}`); }
function bad(l, e) { console.error(`  FAIL — ${l}: ${e && e.stack ? e.stack : e}`); failed = 1; }
function step(l, fn) { try { fn(); ok(l); } catch (e) { bad(l, e); } }

const SCRIPT = `(function () {
  globalThis.__claims = globalThis.__claims || [];
  function init() { globalThis.__got.push(['init']); }
  function tick() { clear_screen(); print(2, 2, 'MOD', 1); }
  function onMidiMessageInternal(d) { globalThis.__got.push(['midi', d[0], d[1], d[2]]); }
  function onSurfaceClaimed(bits) {
    globalThis.__claims.push(bits);
    __setLED(68, 5);    /* the module repaints its pad, through the shared setLED as modules do */
    __setLED(16, 5);    /* and a step */
  }
  globalThis.chain_ui = { init: init, tick: tick, onMidiMessageInternal: onMidiMessageInternal,
                          onSurfaceClaimed: onSurfaceClaimed };
})();`;
function modDir(id) { return '/data/UserData/schwung/modules/audio_fx/' + id; }
function install(id, caps) {
    disk[modDir(id) + '/module.json'] = JSON.stringify({ id, name: id, abbrev: 'MOD', version: '1.0.0',
        capabilities: Object.assign({ chainable: true, component_type: 'audio_fx' }, caps) });
    disk[modDir(id) + '/ui_chain.js'] = SCRIPT;
}
let moduleId = 'claimy';
globalThis.__got = [];
const disk = {};
globalThis.__chain = []; globalThis.__backStays = 0; globalThis.__throwTick = false;

/* ---- host surface --------------------------------------------------------- */
globalThis.host_system_cmd = () => 0;
globalThis.host_ui_publish = () => false;   /* the Screen view: nobody watching */
globalThis.host_read_file = (p) => (disk[String(p)] !== undefined ? disk[String(p)] : null);
globalThis.host_file_exists = (p) => disk[String(p)] !== undefined;
globalThis.host_write_file = () => true;
globalThis.host_ensure_dir = () => true;
globalThis.host_remove_dir = () => true;
const played = [];                              /* everything a pad press sends */
const ORIG_HMSP = (k, v) => { played.push(['hmsp', String(k), String(v)]); };
const ORIG_HMGP = () => '';
globalThis.host_module_set_param = ORIG_HMSP;
globalThis.host_module_get_param = ORIG_HMGP;
/* The bulk write dAVEBOx's queue drains through (automation's keys ride it). */
function decBulk(blob) { const out = []; if (!blob) return out; const nl = blob.indexOf('\n'); const n = parseInt(blob.slice(0, nl), 10) || 0; let p = nl + 1; for (let i = 0; i < n; i++) { const e = blob.indexOf('\n', p); const len = parseInt(blob.slice(p, e), 10) || 0; p = e + 1; out.push(blob.slice(p, p + len)); p += len; } return out; }
globalThis.host_module_set_params = (blob) => { const it = decBulk(blob); for (let i = 0; i + 1 < it.length; i += 2) played.push(['hmsp', it[i], it[i + 1]]); return true; };
globalThis.shadow_send_midi_to_dsp = (a) => { played.push(['dsp', Array.from(a || []).join(',')]); };
globalThis.move_midi_internal_send = (a) => { played.push(['int', Array.from(a || []).join(',')]); };
const ORIG_INJECT = (a) => { played.push(['move', Array.from(a || []).join(',')]); };
globalThis.move_midi_inject_to_move = ORIG_INJECT;
globalThis.shadow_save_state_now = () => true;
globalThis.host_vol_block = () => {};
globalThis.host_edit_cc_block = () => {};
const loads = [];
globalThis.shadow_load_ui_module = (p) => {
    loads.push(String(p));
    const src = disk[String(p)];
    if (src === undefined) return false;
    (new Function('"use strict";\n' + src))();
    return true;
};

const engine = {};
let hierarchy = '';                             /* '' = published none, as 9W9 does */
const keyReads = [];                            /* reads of the module's own param keys */
globalThis.shadow_get_param = (slot, k) => {
    if (typeof slot !== 'number' || slot < 0 || slot > 3) return null;
    if (/^fx1:(vol|secret)$/.test(String(k))) keyReads.push(String(k));
    if (k === 'fx1:module') return moduleId;
    if (k === 'fx1:ui_hierarchy') return hierarchy;
    if (k === 'fx1:chain_params') return JSON.stringify([{ key: 'vol', name: 'Vol', type: 'int', min: 0, max: 127 }]);
    const v = engine[slot + ':' + k];
    return v === undefined ? '' : v;
};
const slotWrites = [];
const ORIG_SSP = (slot, k, v) => { slotWrites.push([slot, k, String(v)]); engine[slot + ':' + k] = String(v); return 1; };
globalThis.shadow_set_param = ORIG_SSP;

const texts = [];
globalThis.clear_screen = () => { texts.length = 0; };
globalThis.print = (x, y, str) => { texts.push(String(str)); };
globalThis.text_width = (t) => Math.max(0, String(t).length * 6 - 1);
for (const fn of ['fill_rect', 'draw_rect', 'stipple_rect', 'set_pixel', 'draw_line', 'flush_display', 'set_led',
                  'host_open_service', 'host_close_service', 'host_ext_midi_remap_clear',
                  'host_ext_midi_remap_set', 'host_ext_midi_remap_enable'])
    globalThis[fn] = () => {};
globalThis.shadow_get_ui_flags = () => 0;
globalThis.host_register_primary = () => true;
globalThis.host_seed_module_defaults = () => [0, 0];
globalThis.shadow_get_shift_held = () => 0;

async function main() {
const { stubParamPagesDevice } = await import('./stubs/param_pages_device.mjs');
stubParamPagesDevice();
await import('../../ui/ui.js');
const { S } = await import('../../ui/ui_state.mjs');
const snd = await import('../../ui/ui_sound.mjs');
const tickmod = await import('../../ui/ui_tick.mjs');
const render = await import('../../ui/ui_render.mjs');
const chainHost = await import('../../ui/ui_chain_host.mjs');
const leds = await import('../../ui/ui_leds.mjs');
/* The module's own import of the shared LED helper: the same instance dAVEBOx paints through. */
globalThis.__setLED = (await import('/data/UserData/schwung/shared/input_filter.mjs')).setLED;
/* Every draw is a fresh frame unless a step says otherwise: the screen's frame
 * limit reads this clock (pinned on its own below). */
let fakeMs = 0;
const advancing = () => (fakeMs += 1000);
chainHost.chainUiClockForTest(advancing);

function ticks(n) { for (let i = 0; i < n; i++) { S.tickCount++; S.clockMs += 11; tickmod._tickImpl(); } }
const midi = (a, b, c) => globalThis.onMidiMessageInternal(new Uint8Array([a, b, c]));
const cc = (d1, d2) => midi(0xB0, d1, d2);
function screen() { render.drawUI(); return texts.join('|'); }
const onChain = () => snd.soundChainStateForTest().view && snd.soundChainStateForTest().active;

function openFx1() {
    openTrackConfigViaMap(); ticks(6);
    for (let g = 0; ; g++) {
        const st = snd.soundPickStateForTest();
        if (st.comps[st.row] === 'fx1') break;
        if (g > 30) throw new Error('rig: never reached FX 1 — ' + JSON.stringify(st.labels));
        cc(14, 1); ticks(1);
    }
    cc(3, 127); cc(3, 0); ticks(6);
}
function leaveSound() {
    for (let i = 0; i < 8 && snd.soundOpen(); i++) { cc(51, 127); cc(51, 0); ticks(2); }
    ticks(2);
}

function press(note) { midi(0x90, note, 100); midi(0x80, note, 0); ticks(2); }
const got = () => globalThis.__got;
/* LED writes dAVEBOx or the module sent for a note range since `from`. */
function ledWrites(lo, hi, from) {
    return played.slice(from).filter(p => p[0] === 'int').map(p => p[1].split(',').map(Number))
        .filter(a => a[0] === 0x09 && (a[1] & 0xF0) === 0x90 && a[2] >= lo && a[2] <= hi);
}
const transportWrites = () => played.filter(p => p[0] === 'hmsp' && p[1] === 'transport');

install('claimy', { claims_surface: ['pads', 'steps', 'lights'], claims_ccs: [85] });
install('plainy', {});

step('setup: track 2 a Schwung track with a module on FX 1', () => {
    globalThis.init();
    S.awaitingProjectSelect = false; S.ledInitComplete = true; S.sessionView = false;
    for (let t = 0; t < 8; t++) S.trackChannel[t] = t + 1;
    S.activeTrack = 1; S.trackRoute[1] = 0;
    ticks(8);
});

step('control: with no module screen up, dAVEBOx paints the pads and steps', () => {
    const from = played.length;
    leds.invalidateLEDCache(); leds.forceRedraw(); ticks(3);
    if (!ledWrites(68, 99, from).length) throw new Error('rig: dAVEBOx painted no pad');
    if (!ledWrites(16, 31, from).length) throw new Error('rig: dAVEBOx painted no step');
});

step('⭐ opening a module that claims pads and steps calls onSurfaceClaimed once, with both bits', () => {
    globalThis.__claims = [];
    openFx1();
    if (!onChain()) throw new Error('the chain screen did not open');
    ticks(4);
    if (JSON.stringify(globalThis.__claims) !== '[3]') throw new Error('claims: ' + JSON.stringify(globalThis.__claims));
});

step('⭐⭐ while it is up, dAVEBOx paints neither the pads nor the steps; the module\'s own writes pass', () => {
    const from = played.length;
    leds.invalidateLEDCache(); leds.forceRedraw(); ticks(4);
    const pads = ledWrites(68, 99, from), steps = ledWrites(16, 31, from);
    if (pads.length || steps.length) throw new Error('dAVEBOx painted under the module: ' + JSON.stringify(pads.concat(steps).slice(0, 6)));
    /* The module's own repaint, made inside its call, went out. */
    const f2 = played.length;
    chainHost.chainUiReconcileSurface(false); chainHost.chainUiReconcileSurface(true);
    const mine = ledWrites(16, 99, f2);
    if (!mine.some(a => a[2] === 68 && a[3] === 5) || !mine.some(a => a[2] === 16 && a[3] === 5))
        throw new Error('the module\'s own LED writes were dropped: ' + JSON.stringify(mine));
});

step('⭐ a pad goes to the module and plays nothing; it never called host_pad_block', () => {
    globalThis.__got = []; played.length = 0;
    press(69);
    if (!got().some(m => m[0] === 'midi' && m[2] === 69)) throw new Error('the module did not get the pad: ' + JSON.stringify(got()));
    if (played.some(p => p[0] === 'hmsp' && /_live_notes$/.test(p[1]))) throw new Error('the pad also played');
});

step('⭐ a step press goes to the module and edits nothing in dAVEBOx', () => {
    globalThis.__got = [];
    midi(0x90, 16, 100); ticks(1);
    const held = S.heldStep;
    midi(0x80, 16, 0); ticks(2);
    if (!got().some(m => m[0] === 'midi' && m[2] === 16)) throw new Error('the module did not get the step');
    if (held >= 0) throw new Error('dAVEBOx took the step as held: ' + held);
});

step('⭐ Play, claimed: the module gets it and the transport does not start', () => {
    globalThis.__got = []; played.length = 0;
    cc(85, 127); cc(85, 0); ticks(2);
    if (!got().some(m => m[0] === 'midi' && m[1] === 0xB0 && m[2] === 85)) throw new Error('the module did not get Play');
    if (transportWrites().length) throw new Error('the transport moved: ' + JSON.stringify(transportWrites()));
});

step('⭐ Record, not claimed: the module gets it too', () => {
    globalThis.__got = [];
    cc(86, 127); cc(86, 0); ticks(2);
    if (!got().some(m => m[0] === 'midi' && m[1] === 0xB0 && m[2] === 86)) throw new Error('the module did not get Record');
    cc(86, 127); cc(86, 0); ticks(2);           /* put Record back as it was */
});

step('⭐⭐ leaving gives the surfaces back: dAVEBOx repaints the pads and steps at once', () => {
    const from = played.length;
    leaveSound(); ticks(3);
    if (onChain()) throw new Error('still on the chain screen');
    if (!ledWrites(68, 99, from).length) throw new Error('dAVEBOx did not repaint the pads');
    if (!ledWrites(16, 31, from).length) throw new Error('dAVEBOx did not repaint the steps');
});

step('CONTROL: a module that claims nothing leaves dAVEBOx the pads, the LEDs and the transport', () => {
    moduleId = 'plainy';
    globalThis.__claims = [];
    openFx1();
    if (!onChain()) throw new Error('the chain screen did not open');
    const from = played.length;
    leds.invalidateLEDCache(); leds.forceRedraw(); ticks(4);
    if (!ledWrites(68, 99, from).length) throw new Error('dAVEBOx stopped painting the pads');
    if (globalThis.__claims.length) throw new Error('onSurfaceClaimed was called: ' + JSON.stringify(globalThis.__claims));
    globalThis.__got = []; played.length = 0;
    press(69);
    if (got().some(m => m[0] === 'midi' && m[2] === 69)) throw new Error('the module took a pad it never asked for');
    cc(85, 127); cc(85, 0); ticks(2);
    if (!got().some(m => m[0] === 'midi' && m[1] === 0xB0 && m[2] === 85)) throw new Error('the module did not get Play');
    if (!transportWrites().length) throw new Error('an unclaimed Play did not reach the transport');
    cc(85, 127); cc(85, 0); ticks(2);           /* stop again */
    leaveSound();
});

if (failed) { console.log('FAIL: test_chain_ui_surface_claim'); process.exit(1); }
console.log('PASS: test_chain_ui_surface_claim');
}
main().catch(e => { console.error(e); process.exit(1); });
