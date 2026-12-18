import { openTrackConfigViaMap } from './_map_config.mjs';
/* tests/js/test_chain_ui_automated_mark.mjs — a module's OWN knob grid shows
 * dAVEBOx's automation lanes (upstream #541, io.isAutomated).
 *
 * A module that ships ui_chain.js and draws its own grid with Schwung's
 * param-pages library builds its own controller with its own io, which cannot
 * know about dAVEBOx's lanes. dAVEBOx installs its answer as the library's host
 * automation source around each call into that screen, so the module's grid
 * marks a param dAVEBOx automates -- filled for an active lane, empty for a
 * switched-off one, the circle dAVEBOx's own editor draws -- and nothing is
 * left installed between calls, so dAVEBOx's own editor keeps its own marks.
 *
 * The REAL gesture: TRACK CONFIG via the map -> FX 1 -> click.
 */
import './_bulk_get_stub.mjs';

let failed = 0;
function ok(l) { console.log(`  ok   — ${l}`); }
function bad(l, e) { console.error(`  FAIL — ${l}: ${e && e.stack ? e.stack : e}`); failed = 1; }
function step(l, fn) { try { fn(); ok(l); } catch (e) { bad(l, e); } }

/* ---- the module on disk ------------------------------------------------- */
const DIR = '/data/UserData/schwung/modules/audio_fx/chainy';
const MODJSON = { id: 'chainy', name: 'Chainy', abbrev: 'CHNY', version: '1.0.0',
                  capabilities: { chainable: true, component_type: 'audio_fx' } };
const CHAIN_JS = `(function () {
  /* A module that draws its OWN knob grid with Schwung's param-pages library,
   * with an io of its own -- which knows nothing of dAVEBOx's lanes. */
  var HIER = JSON.stringify({ modes: null, levels: { root: { label: 'Chainy', knobs: ['vol', 'tone'],
                              params: [{ key: 'vol' }, { key: 'tone' }] } } });
  var CP = JSON.stringify([{ key: 'vol', name: 'Vol', type: 'float', min: 0, max: 1, step: 0.01 },
                           { key: 'tone', name: 'Tone', type: 'float', min: 0, max: 1, step: 0.01 }]);
  var ctl = null;
  function init() {
    ctl = globalThis.__PC.createController({
      getParam: function (k) {
        var b = String(k).replace(/^[^:]+:/, '');
        if (b === 'ui_hierarchy') return HIER;
        if (b === 'chain_params') return CP;
        return '0.5';
      },
      setParam: function () {}, isModulated: function () { return false; }
    });
    ctl.setLayout(globalThis.__PC.LAYOUT_MOVY);
    ctl.load({ slot: shadow_get_ui_slot(), prefix: 'fx1' });
  }
  function tick() {
    for (var i = 0; i < 12; i++) ctl.tick();
    globalThis.__marks = { vol: ctl.isAutomatedCached ? ctl.isAutomatedCached('vol') : undefined,
                           tone: ctl.isAutomatedCached ? ctl.isAutomatedCached('tone') : undefined };
    clear_screen();
    print(2, 2, 'CHAINY', 1);
  }
  globalThis.chain_ui = { init: init, tick: tick };
})();`;
const disk = {};
disk[DIR + '/module.json'] = JSON.stringify(MODJSON);
disk[DIR + '/ui_chain.js'] = CHAIN_JS;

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
const GET = { pa_list: '' };
const ORIG_HMGP = (k) => (GET[k] !== undefined ? GET[k] : '');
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
    if (k === 'fx1:module') return 'chainy';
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
const AU = await import('../../ui/ui_automation.mjs');
const { effectiveClip } = await import('../../ui/ui_leds.mjs');
/* The module imports the library by its device path -- the same instance
 * dAVEBOx's own editor runs. */
const PC = await import('/data/UserData/schwung/shared/param_pages/page_controller.mjs');
globalThis.__PC = PC;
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
/* What the press PLAYED: the live notes dAVEBOx sends its DSP (LED traffic is
 * not playing). */
function press(note) {
    played.length = 0; midi(0x90, note, 100); midi(0x80, note, 0); ticks(2);
    return played.filter(p => p[0] === 'hmsp' && /_live_notes$/.test(p[1])).map(p => p[1] + '=' + p[2]);
}


step('setup: track 2 a Schwung track with Chainy (no hierarchy, ships ui_chain.js) on FX 1', () => {
    globalThis.init();
    S.awaitingProjectSelect = false; S.ledInitComplete = true; S.sessionView = false;
    for (let t = 0; t < 8; t++) S.trackChannel[t] = t + 1;
    S.activeTrack = 1; S.trackRoute[1] = 0;
    ticks(8);
});

const lanes = (flags) => {
    const c = effectiveClip(1);
    GET.pa_list = flags === null ? '' : ('1 ' + c + ' ' + flags + ' 4 1:fx1:vol 0 0\n');
    AU.automationRefreshPresence(); ticks(2);
};
const marks = () => { screen(); ticks(1); screen(); return globalThis.__marks || {}; };

step('control: no lane, the module grid marks nothing', () => {
    lanes(null);
    openFx1();
    if (!onChain()) throw new Error('not on the chain screen: ' + JSON.stringify(snd.soundChainStateForTest()));
    const m = marks();
    if (m.vol === undefined) throw new Error('the module grid never ran: ' + JSON.stringify(m));
    if (m.vol || m.tone) throw new Error('a param with no lane is marked: ' + JSON.stringify(m));
});

step('⭐ an ACTIVE dAVEBOx lane on Vol: the module grid marks Vol, with the filled circle (auto), and only Vol', () => {
    lanes(1);
    if (!AU.automationStateFor(1, effectiveClip(1), '1:fx1:vol')) throw new Error('setup: the lane is not listed');
    const m = marks();
    if (m.vol !== 'auto') throw new Error('Vol is not marked as an active lane: ' + JSON.stringify(m));
    if (m.tone) throw new Error('Tone is marked too: ' + JSON.stringify(m));
});

step('⭐ the lane switched OFF: the empty circle (auto-off), as dAVEBOx\'s own editor draws it', () => {
    lanes(0);
    const m = marks();
    if (m.vol !== 'auto-off') throw new Error('Vol is not marked as a switched-off lane: ' + JSON.stringify(m));
});

step('⭐ nothing is left installed between calls: dAVEBOx\'s own editor answers from its own isModulated', () => {
    const prev = PC.setHostAutomation(null);
    PC.setHostAutomation(prev);
    if (prev !== null) throw new Error('a host automation source outlived the hosted call');
});

step('the lane removed: the mark goes', () => {
    lanes(null);
    const m = marks();
    if (m.vol) throw new Error('Vol is still marked: ' + JSON.stringify(m));
});

if (failed) { console.log('FAIL: test_chain_ui_automated_mark'); process.exit(1); }
console.log('PASS: test_chain_ui_automated_mark');
}
main().catch(e => { console.error(e); process.exit(1); });
