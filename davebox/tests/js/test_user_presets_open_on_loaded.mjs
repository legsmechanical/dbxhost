/* tests/js/test_user_presets_open_on_loaded.mjs — THE USER PRESET LIST OPENS
 * ON THE PRESET THE SOUND IS ON.
 *
 * The list (My Presets page -> the Preset row) always opened with the cursor
 * on its first preset, though the editor knows which preset is loaded — the
 * Preset row names it. Coming back to the list to step to the next sound
 * meant scrolling back to where you already were.
 *
 * Driven through the real gesture on the real editor: the Master FX block's
 * grid, jog to My Presets, click into the page, click the Preset row. What is
 * asserted is what the list DRAWS as selected. Controls: with no preset loaded
 * the list opens on its first preset, and a record whose file is gone does too.
 * Rig from test_module_menu_row.mjs. */

let failed = 0;
function ok(label) { console.log(`  ok   — ${label}`); }
function bad(label, e) { console.error(`  FAIL — ${label}: ${e && e.stack ? e.stack : e}`); failed = 1; }
function step(label, fn) { try { fn(); ok(label); } catch (e) { bad(label, e); } }
function assert(c, m) { if (!c) throw new Error(m); }

const HIER = JSON.stringify({
    levels: {
        root: {
            name: 'RRVerb',
            params: [
                { key: 'room_size', name: 'Room Size', type: 'float', min: 0.5, max: 20 },
                { key: 'mix', name: 'Mix', type: 'float', min: 0, max: 1 },
            ],
            knobs: ['room_size', 'mix'],
        },
    },
});
const ASSIGN = {
    'master_fx:fx1:module': 'rrverb',
    'master_fx:fx1:chain_params': JSON.stringify([
        { key: 'room_size', name: 'Room Size', type: 'float', min: 0.5, max: 20, step: 0.01 },
        { key: 'mix', name: 'Mix', type: 'float', min: 0, max: 1, step: 0.01 },
    ]),
    'master_fx:fx1:room_size': '4.0',
    'master_fx:fx1:mix': '0.35',
    'master_fx:fx1:ui_hierarchy': HIER,
    /* Non-empty state, or a save bails with NO STATE. */
    'master_fx:fx1:state': '{"room_size":4,"mix":0.35}',
};
globalThis.shadow_get_param = (slot, key) => ASSIGN[key] || '';
globalThis.shadow_set_param = (slot, key, val) => { ASSIGN[key] = String(val); return 1; };
globalThis.shadow_send_midi_to_dsp = () => {};
globalThis.fill_rect = () => {}; globalThis.draw_rect = () => {};
globalThis.stipple_rect = () => {}; globalThis.set_pixel = () => {};
globalThis.clear_screen = () => {};
/* Recorded with its COLOUR: the selected row of a list is drawn inverted. */
let printCalls = [];
globalThis.print = (x, y, text, c) => { printCalls.push({ x, y, text: String(text), c }); };
globalThis.pixel_print = () => {}; globalThis.flush_display = () => {};
globalThis.text_width = (t) => String(t).length * 6;
globalThis.shadow_get_shift_held = () => 0;   /* Shift UP (the build defaults to held) */
let swallowed = null;
globalThis.host_ui_publish = () => false;
const presetFiles = globalThis.__stubStdWritten = {};
globalThis.host_write_file = (path, body) => {
    if (String(path).endsWith('.json') && String(path).indexOf('jserr') < 0) presetFiles[String(path)] = String(body);
    if (String(path).indexOf('jserr') >= 0 && swallowed === null) swallowed = String(body).slice(0, 900);
    return true;
};
globalThis.host_read_file = (path) => presetFiles[String(path)] || '';
for (const fn of ['host_file_exists', 'host_ensure_dir',
                  'host_remove_dir', 'host_system_cmd', 'host_module_set_param',
                  'host_module_get_param', 'host_send_midi', 'move_midi_inject_to_move',
                  'host_set_led', 'set_led', 'host_get_setting', 'host_set_setting',
                  'move_midi_internal_send', 'host_vol_block', 'host_edit_cc_block',
                  'host_ext_midi_remap_clear', 'host_ext_midi_remap_set',
                  'host_ext_midi_remap_enable'])
    globalThis[fn] = () => (fn.indexOf('read') >= 0 || fn.indexOf('get') >= 0 ? '' : 0);

async function main() {
const { stubParamPagesDevice } = await import('./stubs/param_pages_device.mjs');
stubParamPagesDevice();
const { S: GS } = await import('../../ui/ui_state.mjs');
const snd = await import('../../ui/ui_sound.mjs');
const osStub = await import('os');

const VIEW_EDIT = 1, VIEW_PRESET_LIST = 4;   /* ui_sound.mjs's view enum */
const cc    = (d1, d2) => snd.soundOnCC(d1, d2, (v) => (v < 64 ? v : v - 128));
const ticks = (n) => { for (let i = 0; i < n; i++) snd.soundTick(); };
const pp    = () => snd.soundPPForTest();
const click = () => { cc(3, 127); cc(3, 0); };
const back  = () => { cc(51, 127); cc(51, 0); };
const jog   = (d) => cc(14, d > 0 ? d : 128 + d);

function enterMasterFxBlock() {
    GS.sessionView = false;
    for (let i = 0; i < 8; i++) GS.trackRoute[i] = 0;
    GS.activeTrack = 2;
    snd.soundEnter(2, 2);
    ticks(3);
    snd.soundEnterBuses();
    click(); ticks(3);             /* into the bus (MASTER FX) */
    if (!snd.soundIsGlobal()) throw new Error('rig: not in a global bus context');
    click(); ticks(6);             /* open the FX 1 block */
    if (!pp().on) throw new Error('rig: the grid did not take the screen');
}
function walkTo(name) {
    for (let guard = 0; guard < 40; guard++) {
        const p = pp().page;
        if (p && p.name === name) return p;
        const before = p && p.name;
        jog(1); ticks(2);
        if ((pp().page && pp().page.name) === before) break;
    }
    throw new Error('never reached the "' + name + '" page');
}
/* 'My Presets' sits just before the trailing 'Module' page: walk to the end,
 * then back one. */
function walkBackTo(name) {
    for (let guard = 0; guard < 40; guard++) {
        const p = pp().page;
        if (p && p.name === name) return p;
        const before = p && p.name;
        jog(-1); ticks(2);
        if ((pp().page && pp().page.name) === before) break;
    }
    throw new Error('never reached the "' + name + '" page going backward');
}
let presetDir = '';
function savePreset(name) {
    const before = Object.keys(presetFiles);
    snd.soundQueueActionForTest({ t: 'usrsavedo', name });
    ticks(6);
    const path = Object.keys(presetFiles).find(k => before.indexOf(k) < 0);
    if (!path) throw new Error('rig: the save wrote no preset file');
    presetDir = path.slice(0, path.lastIndexOf('/'));
    listDir();
    return path;
}
function listDir() {
    osStub.__setReaddir({ [presetDir]: Object.keys(presetFiles).filter(k => k.startsWith(presetDir + '/')).map(k => k.slice(presetDir.length + 1)) });
}
/* THE GESTURE: My Presets page, click in, click the Preset row (its first). */
function openList() {
    walkTo('Module');
    const page = walkBackTo('My Presets');
    const labels = (page.entries || []).map(r => r && r.label);
    assert(labels[0] === 'Preset', 'My Presets rows: ' + JSON.stringify(labels));
    click(); ticks(1);              /* into the page */
    click(); ticks(2);              /* the Preset row */
    assert(snd.soundViewForTest() === VIEW_PRESET_LIST, 'the list did not open: view ' + snd.soundViewForTest());
}
/* What the list draws as selected: the row printed inverted. */
function selectedRow() {
    printCalls = [];
    snd.soundRender();
    const inv = printCalls.filter(c => c.c === 0 && c.y > 10 && c.y < 52).map(c => c.text);
    return inv.join(' ');
}
function close() { back(); ticks(3); }

step('rig: the Master FX grid is up', () => enterMasterFxBlock());

step('CONTROL: nothing loaded, the list opens on its first preset', () => {
    savePreset('Alpha'); savePreset('Charlie'); savePreset('Bravo');
    /* The saves made Bravo the loaded preset; forget that for the control. */
    assert(Object.keys(GS.presetRec).length > 0, 'rig: the saves recorded no loaded preset');
    for (const k of Object.keys(GS.presetRec)) delete GS.presetRec[k];
    openList();
    const sel = selectedRow();
    assert(/alpha/i.test(sel), 'selected row is "' + sel + '", not the first preset');
    close();
    assert(snd.soundViewForTest() === VIEW_EDIT, 'Back did not return to the editor');
});

step('⭐ a preset loaded: the list opens ON it, not on the first row', () => {
    savePreset('Delta');                       /* the sound is now on Delta */
    openList();
    const sel = selectedRow();
    assert(/delta/i.test(sel), 'selected row is "' + sel + '", not the loaded Delta');
    close();
});

step('CONTROL: the loaded preset\'s file is gone — the list opens on its first preset', () => {
    const gone = Object.keys(presetFiles).find(k => /Delta/.test(k));
    assert(gone, 'rig: no Delta file');
    delete presetFiles[gone];
    listDir();
    openList();
    const sel = selectedRow();
    assert(/alpha/i.test(sel), 'selected row is "' + sel + '", not the first preset');
    close();
});

if (swallowed !== null) { console.error('  FAIL — a SWALLOWED exception reached the jserr log:\n' + swallowed); failed = 1; }
if (!failed) console.log('test_user_presets_open_on_loaded: all ok');
process.exit(failed);
}
main();
