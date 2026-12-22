/* tests/js/test_native_session.mjs — A SESSION WITHOUT MOVE (S.nativeMode).
 *
 * One flag, read from the host in init(), and everything that needs Move is
 * declared under it: the Move instruments leave the Instrument picker, and
 * Clock Follow, Suspend and Move Settings leave the Project menu. Each is
 * checked on the surface the user sees, in both modes, because a row that only
 * looks gone in one of them is the mistake this can make. */
import './_bulk_get_stub.mjs';
import { openTrackConfigViaMap } from './_map_config.mjs';

let failed = 0;
function ok(l) { console.log(`  ok   — ${l}`); }
function bad(l, e) { console.error(`  FAIL — ${l}: ${e && e.stack ? e.stack : e}`); failed = 1; }
function step(l, fn) { try { fn(); ok(l); } catch (e) { bad(l, e); } }
function assert(c, m) { if (!c) throw new Error(m); }

globalThis.host_system_cmd = () => 0;
globalThis.host_ui_publish = () => false;   /* the Screen view: nobody watching */
globalThis.host_read_file = () => '';
globalThis.host_file_exists = () => false;
globalThis.host_write_file = () => true;
globalThis.host_ensure_dir = () => true;
globalThis.host_remove_dir = () => true;
const writes = [];
globalThis.host_module_set_param = (k, v) => { writes.push(String(k) + '=' + String(v)); };
globalThis.host_module_set_params = () => true;
globalThis.host_module_get_param = () => '';
globalThis.shadow_get_param = () => '';
globalThis.shadow_set_param = () => 1;
globalThis.shadow_set_params = () => true;
globalThis.shadow_get_params = () => '';
globalThis.shadow_save_state_now = () => true;
globalThis.shadow_get_ui_flags = () => 0;
globalThis.shadow_set_ui_flags = () => 0;
globalThis.shadow_send_midi_to_dsp = () => {};
globalThis.shadow_get_shift_held = () => 0;
globalThis.host_register_primary = () => true;
globalThis.host_open_service = () => {}; globalThis.host_close_service = () => {};
globalThis.host_seed_module_defaults = () => [0, 0];
globalThis.host_autosave_hold = () => {};
for (const fn of ['host_send_midi', 'move_midi_inject_to_move', 'host_set_led', 'set_led',
                  'host_get_setting', 'host_set_setting', 'move_midi_internal_send', 'move_midi_external_send',
                  'host_vol_block', 'host_edit_cc_block', 'host_ext_midi_remap_clear', 'host_ext_midi_remap_set',
                  'host_ext_midi_remap_enable', 'host_trace_begin', 'host_trace_end', 'host_canvas_input',
                  'host_suspend_overtake', 'host_hide_module', 'host_exit_module', 'host_load_module',
                  'host_module_init', 'host_list_dir', 'host_stat', 'host_get_bpm', 'host_get_clock_status',
                  'host_pad_observe', 'host_claim_ccs', 'host_release_ccs', 'host_set_button_led', 'host_display_flush'])
    globalThis[fn] = () => (fn.indexOf('get') >= 0 ? '' : 0);
globalThis.clear_screen = () => {}; globalThis.print = () => {}; globalThis.fill_rect = () => {};
globalThis.draw_rect = () => {}; globalThis.stipple_rect = () => {}; globalThis.set_pixel = () => {};
globalThis.pixel_print = () => {}; globalThis.flush_display = () => {};
globalThis.text_width = (t) => String(t).length * 6;

async function main() {
const { stubParamPagesDevice } = await import('./stubs/param_pages_device.mjs');
stubParamPagesDevice();
await import('../../ui/ui.js');
const { S } = await import('../../ui/ui_state.mjs');
const snd = await import('../../ui/ui_sound.mjs');
const bridge = await import('../../ui/ui_dsp_bridge.mjs');
const tickmod = await import('../../ui/ui_tick.mjs');
const C = await import('../../ui/ui_constants.mjs');
const { MoveShift } = await import('/data/UserData/schwung/shared/constants.mjs');
const { MoveNoteSession } = C;

/* ---- the PURE rule ---------------------------------------------------- */

function ticks(n) { for (let i = 0; i < n; i++) { S.tickCount++; S.clockMs += 11; tickmod._tickImpl(); } }
const cc = (d1, d2) => globalThis.onMidiMessageInternal(new Uint8Array([0xB0, d1, d2]));
snd.soundSetGeneratorScanForTest(() => [{ id: 'nusaw', name: 'NuSaw' }]);
const menu = await import('../../ui/ui_menu.mjs');
const popups = [];
function session(native) {
    globalThis.host_native_session = () => native;
    globalThis.init();
    S.awaitingProjectSelect = false; S.ledInitComplete = true; S.sessionView = false;
    for (let t = 0; t < 8; t++) { S.trackRoute[t] = 0; S.trackChannel[t] = 1; S.trackMidiTo[t] = 0; }
    S.activeTrack = 4;
    ticks(8);
}
function pickerRows() {
    openTrackConfigViaMap();
    ticks(6);
    cc(MoveShift, 127); cc(3, 127); cc(3, 0); cc(MoveShift, 0);
    ticks(4);
    const p = snd.soundEnumPickForTest();
    if (!p) throw new Error('the Instrument picker did not open');
    const rows = p.options.map(o => (o && o.note) ? 'note:' + o.note : (o && o.divider) ? '-' : String(o));
    cc(51, 127); cc(51, 0); ticks(4); cc(51, 127); cc(51, 0); ticks(4);
    return rows;
}
function menuRows() {
    menu.openGlobalMenu();
    const r = S.globalMenuItems.map(it => it.type === 'divider' ? '-' : it.label);
    S.globalMenuOpen = false;
    return r;
}
const MOVE_ONLY = ['Clock Follow', 'Suspend session...', 'Move Settings'];

for (const native of [false, true]) {
    const how = native ? 'without Move' : 'with Move';
    step(how + ': init reads the mode from the host', () => {
        session(native);
        assert(S.nativeMode === native, 'S.nativeMode is ' + S.nativeMode);
    });
    step(how + ': the Instrument picker ' + (native ? 'offers no Move instrument' : 'offers Move 1-4'), () => {
        const rows = pickerRows(), n = rows.filter(r => /Move [1-4]/.test(r)).length;
        assert(n === (native ? 0 : 4), n + ' Move rows: ' + JSON.stringify(rows.slice(0, 12)));
        for (const want of ['None', 'Conductor', 'Audio', 'Slicer', 'NuSaw', 'MIDI Ch 1', 'Track 1'])
            assert(rows.indexOf(want) >= 0, want + ' is missing: ' + JSON.stringify(rows));
        assert(!rows.some((r, i) => r === '-' && rows[i + 1] === '-'), 'two dividers in a row: ' + JSON.stringify(rows));
    });
    step(how + ': the Project menu ' + (native ? 'has none of' : 'has') + ' the Move-only rows', () => {
        const rows = menuRows();
        for (const l of MOVE_ONLY) assert((rows.indexOf(l) >= 0) === !native, l + ' in ' + JSON.stringify(rows));
        for (const l of ['Clock Out', 'Schwung->Link', 'Quit...', 'Host Settings', 'Projects'])
            assert(rows.indexOf(l) >= 0, l + ' is missing');
        assert(!rows.some((r, i) => r === '-' && (rows[i + 1] === '-' || i === 0 || i === rows.length - 1)), 'a stray divider: ' + JSON.stringify(rows));
    });
}
step('without Move: a Move instrument chosen some other way is refused and nothing is written', () => {
    writes.length = 0; S.confirmTypeChange = null;
    assert(bridge.applyInstrChoice(4, 1) === false, 'applyInstrChoice');
    assert(snd.requestInstrChange(4, 1) === false && !S.confirmTypeChange, 'requestInstrChange');
    const r = snd.remoteInstrPick(4, 1, '', true);
    assert(r.no === 'This project runs without Move', 'the browser is told why: ' + JSON.stringify(r));
    assert(!writes.some(w => /route/.test(w)) && S.trackRoute[4] === 0, 'written: ' + JSON.stringify(writes));
});
step('without Move: Schwung->Link comes on without sending the user to Move\'s settings', () => {
    menu.openGlobalMenu();
    const row = S.globalMenuItems.find(i => i.label === 'Schwung->Link');
    S.actionPopupLines = []; row.set(true);
    assert(S.schwungLink === true && !S.actionPopupLines.length, JSON.stringify(S.actionPopupLines));
    S.nativeMode = false; row.set(true);
    assert(S.actionPopupLines.length > 0, 'the control: with Move it does say so');
    S.nativeMode = true; row.set(false); S.globalMenuOpen = false;
});

if (failed) { console.error('test_native_session: FAILED'); process.exit(1); }
console.log('test_native_session: all ok');
}
main().catch((e) => { console.error(e && e.stack ? e.stack : e); process.exit(1); });
