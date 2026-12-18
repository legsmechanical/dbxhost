/* tests/js/test_preset_delete_forgets_name.mjs — A DELETED PRESET TAKES ITS
 * NAME WITH IT.
 *
 * Deleting the loaded preset from the user preset list (Shift + click, Yes)
 * removed its file but left the Preset row naming it, through leaving and
 * re-entering the editor; that row's own Delete then failed on the missing file
 * and kept the name for good. Now every record naming a deleted file goes —
 * another track's that loaded the same preset too — and the row's Delete on a
 * file already gone forgets the name.
 *
 * Driven through the real gestures on the Master FX block's grid. Controls: the
 * row names the preset before the delete; deleting a preset that is NOT loaded
 * keeps the loaded one's name and leaves the other files alone.
 * Rig from test_preset_mark_after_knob_edit.mjs. */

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
/* The module: a knob write moves its state, as a real module's does. */
globalThis.shadow_set_param = (slot, key, val) => {
    ASSIGN[key] = String(val);
    const m = /^master_fx:fx1:(room_size|mix)$/.exec(String(key));
    if (m) {
        const st = JSON.parse(ASSIGN['master_fx:fx1:state']);
        st[m[1]] = Number(val);
        ASSIGN['master_fx:fx1:state'] = JSON.stringify(st);
    }
    return 1;
};
globalThis.shadow_send_midi_to_dsp = () => {};
globalThis.fill_rect = () => {}; globalThis.draw_rect = () => {};
globalThis.stipple_rect = () => {}; globalThis.set_pixel = () => {};
globalThis.clear_screen = () => {};
/* Recorded with its COLOUR: the selected row of a list is drawn inverted. */
let printCalls = [];
globalThis.print = (x, y, text, c) => { printCalls.push({ x, y, text: String(text), c }); };
globalThis.pixel_print = () => {}; globalThis.flush_display = () => {};
globalThis.text_width = (t) => String(t).length * 6;
let shiftDown = 0;
globalThis.shadow_get_shift_held = () => shiftDown;   /* Shift UP unless a test holds it */
let swallowed = null;
globalThis.host_ui_publish = () => false;
const presetFiles = globalThis.__stubStdWritten = {};
globalThis.host_write_file = (path, body) => {
    if (String(path).endsWith('.json') && String(path).indexOf('jserr') < 0) presetFiles[String(path)] = String(body);
    if (String(path).indexOf('jserr') >= 0 && swallowed === null) swallowed = String(body).slice(0, 900);
    return true;
};
globalThis.host_read_file = (path) => presetFiles[String(path)] || '';
globalThis.host_file_exists = (path) => Object.prototype.hasOwnProperty.call(presetFiles, String(path));
for (const fn of ['host_ensure_dir',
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

GS.clockFollowTicks = true;
const VIEW_EDIT = 1, VIEW_PRESET_LIST = 4;   /* ui_sound.mjs's view enum */
const cc    = (d1, d2) => snd.soundOnCC(d1, d2, (v) => (v < 64 ? v : v - 128));
const ticks = (n) => { for (let i = 0; i < n; i++) { GS.tickCount++; snd.soundTick(); } };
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
    click(); ticks(3);
    if (!snd.soundIsGlobal()) throw new Error('rig: not in a global bus context');
    click(); ticks(6);
    if (!pp().on) throw new Error('rig: the grid did not take the screen');
}
function walk(name, dir) {
    for (let guard = 0; guard < 40; guard++) {
        const p = pp().page;
        if (p && p.name === name) return p;
        const before = p && p.name;
        jog(dir); ticks(2);
        if ((pp().page && pp().page.name) === before) break;
    }
    throw new Error('never reached the "' + name + '" page');
}
function myPresets() { walk('Module', 1); return walk('My Presets', -1); }
function rowValue() {
    const page = myPresets();
    const row = (page.entries || [])[0];
    assert(row && row.label === 'Preset', 'My Presets rows: ' + JSON.stringify(page.entries));
    return String(row.value);
}
function rowLabels() { return (myPresets().entries || []).map(r => r && r.label); }
let presetDir = '';
function listDir() {
    osStub.__setReaddir({ [presetDir]: Object.keys(presetFiles).filter(k => k.startsWith(presetDir + '/')).map(k => k.slice(presetDir.length + 1)) });
}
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
/* My Presets page, click in, click the Preset row: the list. */
function openList() {
    myPresets();
    click(); ticks(1);
    for (let i = 0; i < 6; i++) { jog(-1); ticks(1); }   /* the page keeps its cursor: back to the Preset row */
    click(); ticks(2);
    assert(snd.soundViewForTest() === VIEW_PRESET_LIST, 'the list did not open: view ' + snd.soundViewForTest());
}
/* Shift + click on the selected preset, then Yes. */
function deleteSelected() {
    shiftDown = 1; cc(49, 127); ticks(1);
    click(); ticks(1);
    cc(49, 0); shiftDown = 0; ticks(1);
    jog(1); ticks(1);              /* No -> Yes */
    click(); ticks(4);
}
function leaveList() { back(); ticks(3); assert(snd.soundViewForTest() === VIEW_EDIT, 'Back did not return to the editor'); }

step('rig: the Master FX grid is up', () => enterMasterFxBlock());

let bravo = '';
step('CONTROL: the Preset row names the loaded preset', () => {
    savePreset('Alpha');
    bravo = savePreset('Bravo');
    const v = rowValue();
    assert(v === 'Bravo', 'Preset row reads "' + v + '"');
});

step('⭐ deleting the LOADED preset from the list forgets its name, on every track that loaded it', () => {
    /* Another track loaded the same preset: its record names the same file. */
    const mine = Object.keys(GS.presetRec).find(k => GS.presetRec[k].path === bravo);
    assert(mine, 'rig: no record for Bravo');
    GS.presetRec['7:synth'] = Object.assign({}, GS.presetRec[mine]);
    openList();
    deleteSelected();
    assert(!(bravo in presetFiles), 'rig: Bravo\'s file is still there');
    leaveList();
    const v = rowValue();
    assert(v === '(none)', 'Preset row reads "' + v + '" after its file was deleted');
    assert(rowLabels().indexOf('Delete...') < 0, 'a Delete row is offered for nothing: ' + JSON.stringify(rowLabels()));
    const left = Object.keys(GS.presetRec).filter(k => GS.presetRec[k] && GS.presetRec[k].path === bravo);
    assert(left.length === 0, 'records still name the deleted file: ' + JSON.stringify(left));
});

step('⭐ the row\'s Delete on a file already gone forgets the name', () => {
    const charlie = savePreset('Charlie');
    assert(rowValue() === 'Charlie', 'rig: Charlie not loaded');
    delete presetFiles[charlie]; listDir();     /* removed some other way */
    const page = myPresets();
    click(); ticks(1);                            /* into the page */
    const labels = (page.entries || []).map(r => r && r.label);
    for (let i = 0; i < labels.indexOf('Delete...'); i++) { jog(1); ticks(1); }
    click(); ticks(4);                            /* Delete... */
    assert(snd.soundViewForTest() === VIEW_EDIT, 'Delete on a missing file left the editor: view ' + snd.soundViewForTest());
    const after = pp().page;
    assert(after && after.name === 'My Presets', 'not on My Presets after the Delete: ' + (after && after.name));
    const row = (after.entries || [])[0];
    assert(row && String(row.value) === '(none)', 'Preset row reads "' + (row && row.value) + '" after Delete on a missing file');
    back(); ticks(3);                             /* out of the page's rows */
    const v = rowValue();
    assert(v === '(none)', 'Preset row reads "' + v + '" after Delete on a missing file');
});

step('CONTROL: deleting a preset that is NOT loaded keeps the loaded one\'s name', () => {
    savePreset('Delta');
    assert(rowValue() === 'Delta', 'rig: Delta not loaded');
    openList();
    jog(-1); ticks(2);                            /* Delta -> Alpha */
    deleteSelected();
    leaveList();
    const v = rowValue();
    assert(v === 'Delta', 'Preset row reads "' + v + '" after deleting another preset');
    assert(Object.keys(presetFiles).some(k => /Delta/.test(k)), 'Delta\'s file went too');
    assert(!Object.keys(presetFiles).some(k => /Alpha/.test(k)), 'Alpha was not deleted');
});

if (swallowed !== null) { console.error('  FAIL — a SWALLOWED exception reached the jserr log:\n' + swallowed); failed = 1; }
if (!failed) console.log('test_preset_delete_forgets_name: all ok');
process.exit(failed);
}
main();
