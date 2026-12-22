/* tests/js/test_project_convert_mode.mjs — Convert to Move... in Project
 * Settings (ui_project_convert), driven from the menu:
 *
 *   - a native project has the row, a Move project has none (one way only:
 *     Josh, 2026-12-22);
 *   - it asks, on screen, and opens on No; No and Back do nothing;
 *   - Yes changes the tag, then restarts, and touches no track;
 *   - a tag that does not take restarts nothing;
 *   - refused while playing or recording, also when that starts under the question.
 */
let failed = 0;
function ok(label) { console.log(`  ok   — ${label}`); }
function bad(label, e) { console.error(`  FAIL — ${label}: ${e && e.stack ? e.stack : e}`); failed = 1; }
function step(label, fn) { try { fn(); ok(label); } catch (e) { bad(label, e); } }
function assert(c, m) { if (!c) throw new Error(m); }

const sets = [];
const DIR = '/data/UserData/daveboxSA/projects/x/dAVEBOx/samples';
const GET = { 'resample_err': '0', save_refused: '0' };
for (let t = 0; t < 8; t++) { GET['t' + t + '_au_dir'] = DIR; for (let c = 0; c < 16; c++) GET['resample_bars_t' + t + '_c' + c] = '1'; }
const FILES = {}, cmds = [];
let TAG = 'move', TAG_STICKS = true;
const LIST = () => JSON.stringify({ current: 2, templates: [], projects: [{ uuid: 'proj-a', name: 'Song A', index: 2, color: 0, mode: TAG }] });
globalThis.host_preview_play = () => {}; globalThis.host_preview_stop = () => {};
globalThis.host_ui_publish = () => false;   /* the Screen view: nobody watching */
globalThis.host_state_subdir = () => 'dAVEBOx';
globalThis.host_system_cmd = (c) => { cmds.push(String(c)); const m = /set-mode (\d+) (\w+)/.exec(c); if (m && TAG_STICKS) TAG = m[2]; return 0; };
globalThis.host_read_file = (p) => /projects\.json$/.test(p) ? LIST() : /slot_switch\.json$/.test(p) ? '{"ok":true,"slot":0,"slot_uuid":"slot-a"}'
    : FILES[p] !== undefined ? FILES[p] : /-state\.json$/.test(p) ? '{"v":46}' : '';
globalThis.host_file_exists = (p) => FILES[p] !== undefined || /seq8[a-z]*-(ui-)?state\.json$/.test(p);
globalThis.host_ensure_dir = () => true; globalThis.host_remove_dir = () => true;
let swallowed = null;
globalThis.host_write_file = (path, body) => {
    if (String(path).indexOf('jserr') >= 0 && swallowed === null) swallowed = String(body).slice(0, 900);
    FILES[path] = String(body);
    return true;
};
globalThis.host_module_set_param = (k, v) => {
    sets.push([String(k), String(v)]);
    if (/^t\d_(route|midi_to|channel)$/.test(k)) GET[k] = String(v);
};
globalThis.host_module_get_param = (k) => (GET[k] !== undefined ? GET[k] : '');
globalThis.host_module_get_params = () => '';
globalThis.host_sampler_is_recording = () => false;
globalThis.shadow_get_param = (slot, key) => (key === 'active_set_state' ? 'open\n\n0' : key === 'active_set' ? 'proj-a\nSong A' : '');
globalThis.shadow_set_param = () => 1;
globalThis.shadow_save_state_now = () => { cmds.push('chains saved'); return 1; };
globalThis.host_vol_block = () => {}; globalThis.host_edit_cc_block = () => {};
const FB = new Uint8Array(128 * 64);
const _px = (x, y, c) => { x |= 0; y |= 0; if (x >= 0 && x < 128 && y >= 0 && y < 64) FB[y * 128 + x] = c ? 1 : 0; };
globalThis.clear_screen = () => { FB.fill(0); };
globalThis.print = (x, y, str) => { for (let i = 0; i < String(str).length; i++) _px((x | 0) + i * 6, (y | 0) + 3, 1); };
globalThis.fill_rect = (x, y, w, h, c) => { for (let j = 0; j < (h | 0); j++) for (let i = 0; i < (w | 0); i++) _px((x | 0) + i, (y | 0) + j, c); };
globalThis.draw_rect = () => {}; globalThis.stipple_rect = () => {}; globalThis.draw_line = () => {};
globalThis.text_width = (t) => Math.max(0, String(t).length * 6 - 1);
globalThis.set_pixel = _px;
globalThis.move_midi_internal_send = () => true;
globalThis.move_midi_external_send = () => {}; globalThis.set_led = () => {};
globalThis.host_ext_midi_remap_clear = () => {}; globalThis.host_ext_midi_remap_set = () => {};
globalThis.host_ext_midi_remap_enable = () => {};
globalThis.move_midi_inject_to_move = () => {};

async function main() {
await import('../../ui/ui.js');
const { S } = await import('../../ui/ui_state.mjs');
const C = await import('../../ui/ui_constants.mjs');
const HC = await import('/data/UserData/schwung/shared/constants.mjs');
const render = await import('../../ui/ui_render.mjs');
const menu = await import('../../ui/ui_menu.mjs');
const fonts = await import('../../ui/ui_fonts_pp.mjs');
const conv = await import('../../ui/ui_project_convert.mjs');

const fresh = (native) => {
    S.ledInitComplete = true; S.stateLoading = false; S.bootSplashMs = 0; S.awaitingProjectSelect = false;
    S.sessionView = false; S.nativeMode = !!native; TAG = native ? 'native' : 'move';
    TAG_STICKS = true;
    for (let i = 0; i < 8; i++) {
        S.trackRoute[i] = 0; S.trackChannel[i] = 1; S.trackPadMode[i] = 0; S.trackMidiTo[i] = 0;
        S.trackMuted[i] = false; S.trackSoloed[i] = false;
        for (let c = 0; c < 16; c++) S.clipNonEmpty[i][c] = false;
    }
    S.bankParams = Array.from({ length: 8 }, () => Array.from({ length: C.BANKS.length }, () => new Array(8).fill(0)));
    Object.assign(S, { tickCount: 1000, pendingDspSync: 0, pendingSetLoad: false, playing: false, activeTrack: 6, activeBank: 0,
        currentSetUuid: 'proj-a', currentSetName: 'Song A', bpmMirror: 120, clockFollowOn: false, resampleState: 0,
        projectConvert: null, resampleTake: null, auConvert: null, auApply: null, pendingTrackConvert: null, menuAsk: null,
        pendingProjectRelaunch: null, switchLoading: null, pendingSnapshotCopy: null, pendingSuspendSave: false,
        forceRelaunchNextLoad: false, menuInfoLines: [], actionPopupLines: [] });
    S.song.sr = [];
    S.pendingDefaultSetParams.length = 0; S.flatPending.length = 0; S.auPicks.length = 0;
    sets.length = 0; cmds.length = 0; for (const k of Object.keys(FILES)) delete FILES[k];
    globalThis.__stubStdWritten = {}; for (let t = 0; t < 8; t++) Object.assign(GET, { ['t' + t + '_pad_mode']: '0', ['t' + t + '_route']: 'schwung', ['t' + t + '_midi_to']: '0', ['t' + t + '_channel']: '1' });
};
const cc = (d1, d2) => globalThis.onMidiMessageInternal(new Uint8Array([0xB0, d1, d2]));
const ticks = (n) => { for (let i = 0; i < n; i++) { S.tickCount++; globalThis.tick(); }
    assert(swallowed === null, 'the tick threw: ' + swallowed); };
const click = () => { cc(3, 127); cc(3, 0); };
const jog = (d) => cc(14, d > 0 ? d : 128 + d);
const back = () => { cc(HC.MoveBack, 127); cc(HC.MoveBack, 0); };
const screen = () => { const t = []; fonts.setKitTextTrace((x) => t.push(x)); try { render.drawUI(); } finally { fonts.setKitTextTrace(null); } return t.join(' | '); };
const openRow = (label) => {
    menu.openGlobalMenu();
    const i = S.globalMenuItems.findIndex((x) => x.label === label);
    assert(i >= 0, 'no row ' + label);
    S.globalMenuState.selectedIndex = i;
    click();
};
const vals = (k) => sets.filter((x) => x[0] === k).map((x) => x[1]);
const setMode = () => cmds.filter((c) => /set-mode/.test(c));
const restarted = () => cmds.some((c) => /project-cmd\.sh switch /.test(c));
const ROW = 'Convert to Move...';
const nothing = (why) => assert(TAG === 'native' && !setMode().length && !restarted() && !S.projectConvert, why + ': ' + cmds.join(' ; '));

step('⭐⭐ only a native project has the row', () => {
    const rows = () => { menu.openGlobalMenu(); return S.globalMenuItems.map((x) => x.label).filter((l) => /^Convert/.test(l)); };
    fresh(false); assert(rows().length === 0, 'a Move project has ' + rows());
    fresh(true); assert(rows().join() === ROW, 'a native project has ' + rows());
});

step('⭐⭐ it asks, on screen, and opens on No; No and Back do nothing', () => {
    fresh(true); openRow(ROW);
    assert(S.menuAskSel === 1 && /CONVERT TO MOVE/.test(screen()), screen());
    click(); ticks(6); nothing('No');
    openRow(ROW); back(); ticks(6);
    assert(!S.menuAsk && S.globalMenuOpen, 'Back did not close just the question'); nothing('Back');
});

step('⭐⭐⭐ Yes: the tag, then the restart, and no track changes', () => {
    fresh(true); S.clipNonEmpty[0][0] = true; openRow(ROW); jog(1); click(); ticks(6);
    assert(TAG === 'move' && / 2 move$/.test(setMode()[0]) && setMode().length === 1, 'the tag: ' + setMode());
    const sw = cmds.findIndex((c) => /project-cmd\.sh switch 2$/.test(c));
    assert(sw > cmds.findIndex((c) => /set-mode/.test(c)), 'not restarted after the tag: ' + cmds.join(' ; '));
    const ch = cmds.indexOf('chains saved');
    assert(vals('save').length >= 1 && ch >= 0 && ch < sw, 'the project or its sounds not saved before the restart');
    assert(S.trackRoute.every((r) => r === 0) && !sets.some((x) => /^t\d_(route|channel|midi_to|convert)/.test(x[0])), 'a track changed');
});

step('⭐ a tag that does not take restarts nothing, and says so', () => {
    fresh(true); TAG_STICKS = false; openRow(ROW); jog(1); click(); ticks(6);
    assert(!restarted() && S.actionPopupLines.join(' ').includes('NOT CONVERTED'), cmds.join(' ; ') + S.actionPopupLines);
    assert(!S.projectConvert && !S.forceRelaunchNextLoad, 'still held');
});

step('⭐ refused while it plays, also when that starts under the question; another project opening ends it', () => {
    fresh(true); S.playing = true; conv.requestProjectConvert();
    assert(!S.menuAsk && S.menuInfoLines.length, 'asked while playing');
    fresh(true); openRow(ROW); jog(1); S.playing = true; click(); ticks(4); S.playing = false; nothing('playing under the question');
    fresh(true); S.resampleTake = { convert: true }; conv.requestProjectConvert(); assert(!S.menuAsk, 'asked while recording'); S.resampleTake = null;
    fresh(true); openRow(ROW); jog(1); click(); S.currentSetUuid = 'proj-b'; conv.projectConvertTick(); nothing('another project');
});

console.log(failed ? 'FAIL: test_project_convert_mode' : 'PASS: test_project_convert_mode');
process.exit(failed);
}
main();
