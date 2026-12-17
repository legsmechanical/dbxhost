import './_bulk_get_stub.mjs';   /* the bulk read, derived from this test's single-read stub */
/* tests/js/test_session_scroll_reset_on_open.mjs — a project opens with Session
 * View scrolled to the top.
 *
 * Tester report (2026-12-17): scroll down in Session View, open another project
 * with only row 1 filled, and it looks empty until you scroll back up. The
 * window (S.sceneRow) is UI-only and was never reset, so it carried over.
 *
 * Driven through onMidiMessageInternal + the real tick: scroll with [Down],
 * open a project through restoreUiSidecar (the one restore both load paths
 * call: init and the set switch), then tap the TOP-LEFT pad. CONTROL first: the
 * scroll moved what that pad launches, so the reset is what the last step
 * measures.
 */

let failed = 0;
function ok(l) { console.log(`  ok   — ${l}`); }
function bad(l, e) { console.error(`  FAIL — ${l}: ${e && e.stack ? e.stack : e}`); failed = 1; }
function step(l, fn) { try { fn(); ok(l); } catch (e) { bad(l, e); } }
function assert(c, m) { if (!c) throw new Error(m); }

const sets = [];
/* The project opened second is an existing one: it has a saved UI sidecar
 * (Session View on, track 1's active clip 2). Only its path is answered. */
const SIDECAR = /ui-state\.json$/;
globalThis.host_system_cmd = () => 0;
globalThis.host_read_file = (p) => (SIDECAR.test(String(p)) ? JSON.stringify({ v: 9, sv: 1, at: 0, ac: [2, 0, 0, 0, 0, 0, 0, 0] }) : '');
globalThis.host_ui_publish = () => false;
globalThis.host_file_exists = (p) => SIDECAR.test(String(p)); globalThis.host_write_file = () => true;
globalThis.host_ensure_dir = () => true; globalThis.host_remove_dir = () => true;
globalThis.host_module_set_param = (k, v) => { sets.push([String(k), String(v)]); };
globalThis.host_module_get_param = () => '';
globalThis.shadow_get_param = () => ''; globalThis.shadow_set_param = () => 1;
globalThis.shadow_get_params = () => ''; globalThis.shadow_set_params = () => true;
globalThis.host_vol_block = () => {}; globalThis.host_edit_cc_block = () => {};
globalThis.clear_screen = () => {}; globalThis.print = () => {};
globalThis.fill_rect = () => {}; globalThis.draw_rect = () => {};
globalThis.stipple_rect = () => {};
globalThis.text_width = (t) => Math.max(0, String(t).length * 6 - 1);
globalThis.set_pixel = () => {}; globalThis.move_midi_internal_send = () => true;
globalThis.move_midi_external_send = () => {}; globalThis.set_led = () => {};
globalThis.host_ext_midi_remap_clear = () => {}; globalThis.host_ext_midi_remap_set = () => {};
globalThis.host_ext_midi_remap_enable = () => {}; globalThis.host_autosave_hold = () => {};
globalThis.shadow_save_state_now = () => 1;
globalThis.host_state_subdir = () => 'dAVEBOx';

async function main() {
await import('../../ui/ui.js');
const { S } = await import('../../ui/ui_state.mjs');
const B = await import('../../ui/ui_dsp_bridge.mjs');

S.ledInitComplete = true; S.stateLoading = false; S.bootSplashMs = 0;
S.awaitingProjectSelect = false; S.sessionView = true; S.activeTrack = 0;
for (let i = 0; i < 8; i++) { S.trackRoute[i] = 0; S.trackChannel[i] = 1; }
S.tickCount = 500; S.pendingDspSync = 0; S.pendingSetLoad = false; S.currentSetUuid = 'first-uuid';

const cc    = (d1, d2) => globalThis.onMidiMessageInternal(new Uint8Array([0xB0, d1, d2]));
const note  = (n, v) => globalThis.onMidiMessageInternal(new Uint8Array([v ? 0x90 : 0x80, n, v]));
const ticks = (n) => { for (let i = 0; i < n; i++) { S.tickCount++; globalThis.tick(); } };
const DOWN = 54, TOP_LEFT_PAD = 92;
/* The clip index a tap on the top-left pad (track 1) launches. */
const topLeftLaunch = () => {
    sets.length = 0;
    note(TOP_LEFT_PAD, 100); ticks(2); note(TOP_LEFT_PAD, 0); ticks(2);
    const l = sets.filter(([k]) => /^t0_launch_(clip|keep)$/.test(k));
    assert(l.length >= 1, 'the tap launched nothing: ' + JSON.stringify(sets.slice(0, 8)));
    return Number(l[l.length - 1][1]);
};
ticks(3);

step('CONTROL: scrolled down 3 rows with [Down], the top-left pad launches row 4', () => {
    for (let i = 0; i < 3; i++) { cc(DOWN, 127); cc(DOWN, 0); }
    ticks(2);
    assert(S.sceneRow === 3, 'sceneRow=' + S.sceneRow);
    const c = topLeftLaunch();
    assert(c === 3, 'launched clip ' + c);
});

step('⭐ opening another project scrolls Session View back to row 1', () => {
    S.currentSetUuid = 'second-uuid';
    B.restoreUiSidecar(true);
    ticks(3);
    assert(S.sessionView, 'a project opens in Session View');
    assert(S.sceneRow === 0, 'sceneRow=' + S.sceneRow + ' after the open');
    const c = topLeftLaunch();
    assert(c === 0, 'the top-left pad launched clip ' + c + ', not row 1');
});

if (failed) process.exit(1);
console.log('session scroll reset on open: all passed');
}
main().catch((e) => { console.error(e); process.exit(1); });
