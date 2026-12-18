import { openTrackConfigViaMap } from './_map_config.mjs';
/* tests/js/test_chain_ui_trailing_pages.mjs — a module that draws its OWN grid
 * (ui_chain.js) gets the "My Presets" and "Module" pages, as on stock.
 *
 * Stock hands them across with two globals (docs/API.md, "Trailing pages for a
 * module-owned param grid"): shadow_component_trailing_menus() feeds the
 * module's controller as io.trailingMenus, and a row the user activates comes
 * back through shadow_component_run_action(action). A row that opens a screen
 * (Load, Delete, Swap, Help) takes the module away, and the host brings it back
 * by RELOADING its ui_chain.js and calling its optional restorePage(name,
 * {enter}); Save / Save As call its optional onPresetsChanged. A catalog synth
 * (frodhes) reads both globals; on dAVEBOx they did not exist, so it had no
 * presets at all on its own screen.
 *
 * On dAVEBOx the rows and actions are dAVEBOx's OWN — the ones its editor's
 * last two pages offer — so the test checks them against those.
 *
 * The fixture is no particular module: a ui_chain.js that builds its grid with
 * the shared param_pages controller exactly as docs/API.md tells a module to.
 * ⚠ A real module IMPORTS createController / decodeInput / applyInput; the
 * fixture runs through `new Function` (this rig's shadow_load_ui_module), which
 * cannot import, so the test hands it the same three functions as __pp.
 *
 * THE REAL GESTURE: TRACK CONFIG via the map -> FX 1 -> click opens the
 * module's screen; the JOG walks the MODULE's controller to My Presets; the
 * click goes in; the click on a row runs it; Back comes back.
 */
import './_bulk_get_stub.mjs';
import { createController } from '/data/UserData/schwung/shared/param_pages/page_controller.mjs';
import { decodeInput, applyInput } from '/data/UserData/schwung/shared/param_pages/page_input.mjs';

let failed = 0;
function ok(l) { console.log(`  ok   — ${l}`); }
function bad(l, e) { console.error(`  FAIL — ${l}: ${e && e.stack ? e.stack : e}`); failed = 1; }
function step(l, fn) { try { fn(); ok(l); } catch (e) { bad(l, e); } }
function assert(c, m) { if (!c) throw new Error(m); }

globalThis.__pp = { createController, decodeInput, applyInput };

/* ---- the module on disk ------------------------------------------------- */
const DIR = '/data/UserData/schwung/modules/audio_fx/chainy';
const MODJSON = { id: 'chainy', name: 'Chainy', abbrev: 'CHNY', version: '1.0.0',
                  capabilities: { chainable: true, component_type: 'audio_fx' } };
/* The module's own contract — it publishes NO ui_hierarchy to the host (that
 * is why it draws its own grid) and hands its controller this one itself. */
const CHAIN_JS = `(function () {
  var PP = globalThis.__pp;
  var HIER = { levels: { root: { name: 'Chainy', knobs: ['vol', 'tone'], params: ['vol', 'tone'] } } };
  var CP = [{ key: 'vol', name: 'Vol', type: 'int', min: 0, max: 127 },
            { key: 'tone', name: 'Tone', type: 'int', min: 0, max: 127 }];
  var controller = null;
  function strip(k) { return String(k).indexOf('fx1:') === 0 ? String(k).slice(4) : String(k); }
  function init() {
    globalThis.__chain.push(['init']);
    controller = PP.createController({
      getParam: function (k) {
        if (k === 'fx1:ui_hierarchy') return JSON.stringify(HIER);
        if (k === 'fx1:chain_params') return JSON.stringify(CP);
        return host_module_get_param(strip(k));
      },
      setParam: function (k, v) { return host_module_set_param(strip(k), String(v)); },
      /* docs/API.md, word for word */
      trailingMenus: function () {
        return typeof shadow_component_trailing_menus === 'function' ? shadow_component_trailing_menus() : [];
      },
    });
    controller.load({ slot: 0, component: 'fx1', prefix: 'fx1' });
  }
  function tick() {
    if (!controller) return;
    if (globalThis.__askBogus) globalThis.__chain.push(['bogus', shadow_component_run_action('no_such_action')]);
    controller.tick();
    clear_screen();
    var pg = controller.page;
    print(2, 2, 'PAGE ' + (pg ? pg.name : '?'), 1);
    if (pg && pg.kind === 'menu') {
      print(2, 12, 'ROWS ' + (pg.entries || []).map(function (e) { return e.label + (e.value ? '=' + e.value : ''); }).join('|'), 1);
      var e = controller.menuEntry();
      if (controller.menuEntered() && e) print(2, 22, 'SEL ' + e.label, 1);
    }
  }
  function onMidiMessageInternal(d) {
    var intent = PP.decodeInput(d, {});
    var todo = PP.applyInput(controller, intent, { nowMs: Date.now() });
    if (todo && todo.action === 'menu') {
      var act = todo.entry && todo.entry.action;
      if (act && typeof shadow_component_run_action === 'function')
        globalThis.__chain.push(['ran', act, shadow_component_run_action(act)]);
    }
  }
  function handleBack() {
    if (controller.exitMenu && controller.exitMenu()) return true;
    return false;
  }
  globalThis.chain_ui = {
    init: init, tick: tick, onMidiMessageInternal: onMidiMessageInternal, handleBack: handleBack,
    onPresetsChanged: function () { globalThis.__chain.push(['presets']); if (controller) controller.refreshTrailing(); },
    restorePage: function (name, opts) {
      globalThis.__chain.push(['restore', name, !!(opts && opts.enter)]);
      if (controller) controller.restorePage(name, opts || {});
    },
  };
})();`;
const HELP = { title: 'Chainy', children: [{ title: 'Overview', lines: ['Chainy help text.'] }] };
const disk = {};
disk[DIR + '/module.json'] = JSON.stringify(MODJSON);
disk[DIR + '/ui_chain.js'] = CHAIN_JS;
disk[DIR + '/help.json'] = JSON.stringify(HELP);
globalThis.__chain = [];

/* ---- host surface --------------------------------------------------------- */
globalThis.host_system_cmd = () => 0;
globalThis.host_ui_publish = () => false;
let swallowed = null;
globalThis.__stubStdWritten = disk;
globalThis.host_read_file = (p) => (disk[String(p)] !== undefined ? disk[String(p)] : null);
globalThis.host_file_exists = (p) => disk[String(p)] !== undefined;
globalThis.host_write_file = (p, body) => {
    if (String(p).indexOf('jserr') >= 0) { if (swallowed === null) swallowed = String(body).slice(0, 900); return true; }
    disk[String(p)] = String(body);
    return true;
};
globalThis.host_ensure_dir = () => true;
globalThis.host_remove_dir = () => true;
globalThis.host_module_set_param = () => {};
globalThis.host_module_get_param = () => '';
globalThis.host_module_set_params = () => true;
globalThis.shadow_send_midi_to_dsp = () => {};
globalThis.move_midi_internal_send = () => {};
globalThis.move_midi_inject_to_move = () => {};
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

const engine = { '1:fx1:vol': '40', '1:fx1:tone': '9' };
globalThis.shadow_get_param = (slot, k) => {
    if (typeof slot !== 'number' || slot < 0 || slot > 3) return null;
    if (k === 'fx1:module') return 'chainy';
    if (k === 'fx1:ui_hierarchy') return '';            /* published none: its own screen */
    if (k === 'fx1:chain_params') return JSON.stringify([{ key: 'vol', name: 'Vol', type: 'int', min: 0, max: 127 }]);
    if (k === 'fx1:state') return '{"vol":' + (engine[slot + ':fx1:vol'] || 0) + '}';
    const v = engine[slot + ':' + k];
    return v === undefined ? '' : v;
};
const stateLoads = [];
globalThis.shadow_set_param = (slot, k, v) => {
    if (k === 'fx1:state') stateLoads.push(String(v));
    engine[slot + ':' + k] = String(v);
    return 1;
};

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
const osStub = await import('os');
const TE = await import('/data/UserData/schwung/shared/text_entry.mjs');
let fakeMs = 0;
chainHost.chainUiClockForTest(() => (fakeMs += 1000));   /* every draw a fresh frame */

const VIEW_EDIT = 1, VIEW_PRESET_LIST = 4, VIEW_HELP = 34;   /* ui_sound.mjs's view enum */
function ticks(n) { for (let i = 0; i < n; i++) { S.tickCount++; S.clockMs += 11; tickmod._tickImpl(); } }
const midi = (a, b, c) => globalThis.onMidiMessageInternal(new Uint8Array([a, b, c]));
const cc = (d1, d2) => midi(0xB0, d1, d2);
const click = () => { cc(3, 127); cc(3, 0); ticks(2); };
const back = () => { cc(51, 127); cc(51, 0); ticks(3); };
const jog = (d) => { cc(14, d > 0 ? 1 : 127); ticks(1); };
function screen() { render.drawUI(); return texts.slice(); }
const line = (pre) => (screen().find((t) => t.indexOf(pre) === 0) || '');
const onChain = () => snd.soundChainStateForTest().view && snd.soundChainStateForTest().active;
const chainUiLoads = () => loads.filter((p) => p === DIR + '/ui_chain.js').length;

/* dAVEBOx's presets for this module live in one folder; the rig lists it. */
const PDIR = '/data/UserData/schwung/presets/chainy';
function listPresets() {
    osStub.__setReaddir({ [PDIR]: Object.keys(disk).filter((k) => k.startsWith(PDIR + '/')).map((k) => k.slice(PDIR.length + 1)) });
}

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
/* Jog the MODULE's controller to a page, by what the module draws. */
function jogTo(name) {
    for (let g = 0; g < 12; g++) {
        if (line('PAGE ') === 'PAGE ' + name) return;
        jog(1);
    }
    throw new Error('the module never reached "' + name + '": ' + JSON.stringify(screen()));
}
/* The rows dAVEBOx's own editor offers on the same page, for the same module. */
function editorRows(name) {
    const m = snd.soundTrailingMenusForTest().find((p) => p.name === name);
    return m ? m.entries.map((e) => e.label + (e.value ? '=' + e.value : '')).join('|') : null;
}

step('setup: track 2 a Schwung track with Chainy (its own grid, no hierarchy) on FX 1', () => {
    globalThis.init();
    S.awaitingProjectSelect = false; S.ledInitComplete = true; S.sessionView = false;
    for (let t = 0; t < 8; t++) S.trackChannel[t] = t + 1;
    S.activeTrack = 1; S.trackRoute[1] = 0;
    ticks(8);
    openFx1();
    assert(onChain(), 'not on the module screen: ' + JSON.stringify(snd.soundChainStateForTest()));
    assert(line('PAGE ') === 'PAGE Main', 'the module did not draw its first page: ' + JSON.stringify(screen()));
});

step('rig: a user preset, saved (the Save As keyboard\'s answer), names itself on the module\'s My Presets row — onPresetsChanged reached it', () => {
    globalThis.__chain.length = 0;
    snd.soundQueueActionForTest({ t: 'usrsavedo', name: 'Alpha' });
    ticks(4);
    listPresets();
    assert(Object.keys(disk).some((k) => k.startsWith(PDIR + '/')), 'rig: the save wrote no preset file');
    assert(globalThis.__chain.some((e) => e[0] === 'presets'), 'the module was not told: ' + JSON.stringify(globalThis.__chain));
    assert(onChain(), 'a save took the module\'s screen away');
});

step('⭐⭐ THE GESTURE: the jog walks the MODULE\'s controller to My Presets — dAVEBOx\'s own rows are there, as its editor offers them', () => {
    jogTo('My Presets');
    const rows = line('ROWS ');
    assert(rows.indexOf('Preset=') >= 0, 'no Preset row: ' + rows);
    assert(rows.indexOf('Alpha') >= 0, 'the Preset row does not name the saved preset: ' + rows);
    assert(rows === 'ROWS ' + editorRows('My Presets'),
           'the module\'s rows differ from dAVEBOx\'s editor\'s:\n  module ' + rows + '\n  editor ROWS ' + editorRows('My Presets'));
    if (process.env.SHOW) console.log('    ' + rows);
});

step('⭐ the shims never outlive a hosted call: neither global is left on globalThis', () => {
    assert(typeof globalThis.shadow_component_trailing_menus === 'undefined', 'shadow_component_trailing_menus left installed');
    assert(typeof globalThis.shadow_component_run_action === 'undefined', 'shadow_component_run_action left installed');
});

step('⭐⭐ click in, click Preset: the action runs (answered true), and dAVEBOx\'s preset list takes the screen', () => {
    globalThis.__chain.length = 0;
    click();
    assert(line('SEL ') === 'SEL Preset', 'not inside the page on Preset: ' + JSON.stringify(screen()));
    click();
    const ran = globalThis.__chain.find((e) => e[0] === 'ran');
    assert(ran && ran[1] === 'up_load' && ran[2] === true, 'run_action: ' + JSON.stringify(globalThis.__chain));
    assert(snd.soundViewForTest() === VIEW_PRESET_LIST, 'view ' + snd.soundViewForTest() + ', not the preset list');
    assert(!snd.soundChainStateForTest().active, 'the module screen is still running under the list');
    assert(screen().some((t) => /alpha/i.test(t)), 'the list does not show the preset: ' + JSON.stringify(screen()));
});

step('⭐⭐ Back from the list: the MODULE\'s screen again (reloaded, init re-run), on My Presets, inside the page — not dAVEBOx\'s grid', () => {
    const before = chainUiLoads();
    globalThis.__chain.length = 0;
    back();
    assert(onChain(), 'not back on the module screen: view ' + snd.soundViewForTest());
    assert(!snd.soundPPForTest().on, 'dAVEBOx\'s own grid took the module');
    assert(chainUiLoads() === before + 1, 'ui_chain.js was not reloaded (' + before + ' -> ' + chainUiLoads() + ')');
    assert(globalThis.__chain.some((e) => e[0] === 'init'), 'init did not run again');
    const r = globalThis.__chain.find((e) => e[0] === 'restore');
    assert(r && r[1] === 'My Presets' && r[2] === true, 'restorePage: ' + JSON.stringify(globalThis.__chain));
    assert(line('PAGE ') === 'PAGE My Presets', 'landed on ' + line('PAGE '));
    assert(line('SEL ') === 'SEL Preset', 'not inside the page: ' + JSON.stringify(screen()));
});

step('⭐ a LOAD commits: back on the module\'s screen on My Presets, OUT of the page (finished), and the preset is the sound', () => {
    stateLoads.length = 0;
    globalThis.__chain.length = 0;
    click();                                   /* Preset -> the list, on Alpha */
    assert(snd.soundViewForTest() === VIEW_PRESET_LIST, 'rig: list not open');
    click();                                   /* load Alpha */
    ticks(3);
    assert(stateLoads.length > 0, 'the preset was never loaded into the module');
    assert(onChain(), 'not back on the module screen: view ' + snd.soundViewForTest());
    const r = globalThis.__chain.filter((e) => e[0] === 'restore').pop();
    assert(r && r[1] === 'My Presets' && r[2] === false, 'restorePage: ' + JSON.stringify(globalThis.__chain));
    assert(line('PAGE ') === 'PAGE My Presets' && line('SEL ') === '', 'should be on the page, not inside it: ' + JSON.stringify(screen()));
});

step('Save acts in place: the module stays up, unreloaded, and is told (onPresetsChanged)', () => {
    const before = chainUiLoads();
    globalThis.__chain.length = 0;
    click();                                   /* into the page */
    jog(1);                                    /* Preset -> Save */
    assert(line('SEL ') === 'SEL Save', 'not on Save: ' + JSON.stringify(screen()));
    click();
    ticks(2);
    assert(onChain(), 'Save took the module screen away');
    assert(chainUiLoads() === before, 'Save reloaded the module');
    assert(globalThis.__chain.some((e) => e[0] === 'presets'), 'onPresetsChanged not called: ' + JSON.stringify(globalThis.__chain));
});

step('⭐ Save As: dAVEBOx\'s keyboard opens over the module\'s screen; OK saves, the module stays (unreloaded) and is told', () => {
    const before = chainUiLoads();
    globalThis.__chain.length = 0;
    jog(1);                                    /* Save -> Save As... */
    assert(line('SEL ') === 'SEL Save As...', 'not on Save As: ' + JSON.stringify(screen()));
    click();
    assert(TE.isTextEntryActive(), 'the keyboard did not open');
    assert(snd.soundChainStateForTest().active, 'the module was unloaded under the keyboard');
    for (let i = 0; i < 120; i++) cc(14, 1);   /* the cursor clamps on OK */
    cc(3, 127); cc(3, 0);
    if (TE.isTextEntryActive()) { TE.closeTextEntry(); throw new Error('rig: could not reach OK by gesture'); }
    ticks(4);
    listPresets();
    assert(onChain(), 'not on the module screen after Save As: view ' + snd.soundViewForTest());
    assert(chainUiLoads() === before, 'Save As reloaded the module');
    assert(globalThis.__chain.some((e) => e[0] === 'presets'), 'onPresetsChanged not called: ' + JSON.stringify(globalThis.__chain));
});

step('⭐ the Module page: dAVEBOx\'s rows; Module Help opens dAVEBOx\'s help, and Back lands on the module\'s Module page', () => {
    back();                                    /* out of the My Presets menu (the module climbs) */
    assert(onChain(), 'Back left the module instead of climbing');
    jogTo('Module');
    const rows = line('ROWS ');
    assert(rows === 'ROWS ' + editorRows('Module'), 'Module rows differ:\n  module ' + rows + '\n  editor ROWS ' + editorRows('Module'));
    assert(rows.indexOf('Module Help') >= 0, 'no Module Help row: ' + rows);
    click();
    for (let g = 0; g < 6 && line('SEL ') !== 'SEL Module Help'; g++) jog(1);
    assert(line('SEL ') === 'SEL Module Help', 'never selected Module Help: ' + JSON.stringify(screen()));
    globalThis.__chain.length = 0;
    click();
    assert(snd.soundViewForTest() === VIEW_HELP, 'help did not open: view ' + snd.soundViewForTest());
    assert(screen().some((t) => t.indexOf('Overview') >= 0), 'help topics not drawn: ' + JSON.stringify(screen()));
    back();
    assert(onChain(), 'Back from help did not return to the module');
    const r = globalThis.__chain.find((e) => e[0] === 'restore');
    assert(r && r[1] === 'Module' && r[2] === true, 'restorePage: ' + JSON.stringify(globalThis.__chain));
    assert(line('PAGE ') === 'PAGE Module', 'landed on ' + line('PAGE '));
});

step('Swap Module..., backed out of without a pick: the module\'s own screen again, on its Module page', () => {
    /* The help's way back left us INSIDE the page (enter), on Module Help. */
    assert(line('SEL ') === 'SEL Module Help', 'not inside the Module page: ' + JSON.stringify(screen()));
    for (let g = 0; g < 6 && line('SEL ') !== 'SEL Swap Module...'; g++) jog(1);
    assert(line('SEL ') === 'SEL Swap Module...', 'never selected Swap: ' + JSON.stringify(screen()));
    globalThis.__chain.length = 0;
    click();
    assert(!onChain(), 'the swap list did not take the screen');
    back();
    ticks(4);
    assert(onChain(), 'Back from the swap list did not return to the module: view ' + snd.soundViewForTest());
    const r = globalThis.__chain.find((e) => e[0] === 'restore');
    assert(r && r[1] === 'Module', 'restorePage: ' + JSON.stringify(globalThis.__chain));
    assert(line('PAGE ') === 'PAGE Module', 'landed on ' + line('PAGE '));
});

step('CONTROL: an unknown action is refused (false) and nothing runs', () => {
    globalThis.__chain.length = 0;
    const view = snd.soundViewForTest();
    globalThis.__askBogus = true;              /* the module asks from its own tick */
    ticks(3);
    globalThis.__askBogus = false;
    const r = globalThis.__chain.find((e) => e[0] === 'bogus');
    assert(r && r[1] === false, 'an unknown action answered: ' + JSON.stringify(globalThis.__chain));
    assert(snd.soundViewForTest() === view && onChain(), 'something ran');
});

if (swallowed !== null) { console.error('  FAIL — a SWALLOWED exception reached the jserr log:\n' + swallowed); failed = 1; }
if (failed) { console.log('FAIL: test_chain_ui_trailing_pages'); process.exit(1); }
console.log('PASS: test_chain_ui_trailing_pages');
}
main().catch((e) => { console.error(e); process.exit(1); });
