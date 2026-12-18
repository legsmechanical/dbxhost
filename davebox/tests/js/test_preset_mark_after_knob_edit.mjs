/* tests/js/test_preset_mark_after_knob_edit.mjs — A KNOB TURN MARKS THE
 * LOADED PRESET MODIFIED.
 *
 * The My Presets page names the loaded preset and marks it `*` once the sound
 * has moved. The mark was worked out only when the page was built, so turning
 * a knob in the grid left it reading unmodified until the editor was left and
 * re-entered.
 *
 * Driven through the real editor: the Master FX block's grid, a saved preset,
 * a knob detent on the first page, the hand rests, then the My Presets page is
 * read. Controls: before any edit the row is unmarked, and a re-saved preset
 * clears the mark. Rig from test_user_presets_open_on_loaded.mjs. */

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

/* Time follows the tick count, so "the hand rests" is a number of ticks. */
GS.clockFollowTicks = true;
const cc    = (d1, d2) => snd.soundOnCC(d1, d2, (v) => (v < 64 ? v : v - 128));
const ticks = (n) => { for (let i = 0; i < n; i++) { GS.tickCount++; snd.soundTick(); } };
const pp    = () => snd.soundPPForTest();
const click = () => { cc(3, 127); cc(3, 0); };
const jog   = (d) => cc(14, d > 0 ? d : 128 + d);
const REST  = 60;   /* ~640 ms at the test cadence: past the 500 ms settle */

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
function firstPage() {
    for (let guard = 0; guard < 40; guard++) {
        const before = pp().page && pp().page.name;
        jog(-1); ticks(2);
        if ((pp().page && pp().page.name) === before) return pp().page;
    }
    throw new Error('never reached the first page');
}
/* What the Preset row shows: the My Presets page's first entry. */
function presetRow() {
    walk('Module', 1);
    const page = walk('My Presets', -1);
    const row = (page.entries || [])[0];
    assert(row && row.label === 'Preset', 'My Presets rows: ' + JSON.stringify(page.entries));
    return String(row.value);
}
function savePreset(name) {
    const before = Object.keys(presetFiles);
    snd.soundQueueActionForTest({ t: 'usrsavedo', name });
    ticks(6);
    const path = Object.keys(presetFiles).find(k => before.indexOf(k) < 0);
    if (!path) throw new Error('rig: the save wrote no preset file');
    const dir = path.slice(0, path.lastIndexOf('/'));
    osStub.__setReaddir({ [dir]: Object.keys(presetFiles).filter(k => k.startsWith(dir + '/')).map(k => k.slice(dir.length + 1)) });
}
/* One detent clockwise on the knob holding Room Size, as the hardware sends it. */
function turnRoomSize() {
    const page = firstPage();
    const knob = (page.keys || []).indexOf('room_size');
    assert(knob >= 0, 'room_size is not on the first page: ' + JSON.stringify(page.keys));
    const before = ASSIGN['master_fx:fx1:state'];
    for (let i = 0; i < 4; i++) { cc(71 + knob, 1); ticks(2); }
    ticks(10);                     /* the throttled write lands */
    assert(ASSIGN['master_fx:fx1:state'] !== before, 'rig: the turn never reached the module');
}

step('rig: the Master FX grid is up', () => enterMasterFxBlock());

step('CONTROL: a preset just saved reads unmarked', () => {
    savePreset('Alpha');
    ticks(REST);
    const v = presetRow();
    assert(v === 'Alpha', 'Preset row reads "' + v + '", not "Alpha"');
});

step('⭐ a knob turned in the grid: once the hand rests, the row reads "* Alpha"', () => {
    turnRoomSize();
    ticks(REST);
    const v = presetRow();
    assert(v === '* Alpha', 'Preset row reads "' + v + '" after the turn');
});

step('CONTROL: saving over it clears the mark', () => {
    snd.soundQueueActionForTest({ t: 'usrsavedo', name: 'Alpha' });
    ticks(6 + REST);
    const v = presetRow();
    assert(v === 'Alpha', 'Preset row reads "' + v + '" after the save');
});

if (swallowed !== null) { console.error('  FAIL — a SWALLOWED exception reached the jserr log:\n' + swallowed); failed = 1; }
if (!failed) console.log('test_preset_mark_after_knob_edit: all ok');
process.exit(failed);
}
main();
