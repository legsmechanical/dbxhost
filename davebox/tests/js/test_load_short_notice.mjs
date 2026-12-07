/* tests/js/test_load_short_notice.mjs — a load the song's memory cut short.
 *
 * When a long clip or lane does not fit the song's memory, the engine loads it
 * at its first 256 steps / 512 points and turns every save off until the next
 * load, so the file (which still holds the whole clip) is never overwritten
 * with the cut one. The engine answers `load_short` (1) and `load_short_t`
 * (the first track it cut). The UI must say so once the load has finished and
 * the loading screen has gone — before this, nothing read either, and a whole
 * session's edits were lost at quit without a word.
 *
 * Drives the real tick: the load's resync (pendingDspSync running out) and the
 * notice that follows it. */

import './_bulk_get_stub.mjs';

let failed = 0;
function ok(label) { console.log(`  ok   — ${label}`); }
function bad(label, e) { console.error(`  FAIL — ${label}: ${e && e.stack ? e.stack : e}`); failed = 1; }
function step(label, fn) {
    try { fn(); ok(label); } catch (e) { bad(label, e); }
}

let params = {};
let swallowed = null;
globalThis.host_system_cmd = () => 0; globalThis.host_read_file = () => '';
globalThis.host_ui_publish = () => false;
globalThis.host_file_exists = () => false;
globalThis.host_ensure_dir = () => true; globalThis.host_remove_dir = () => true;
globalThis.host_write_file = (path, body) => {
    if (String(path).indexOf('jserr') >= 0 && swallowed === null) swallowed = String(body).slice(0, 900);
    return true;
};
globalThis.host_module_set_param = () => {};
globalThis.host_module_get_param = (k) => (k in params ? params[k] : '');
globalThis.shadow_get_param = () => ''; globalThis.shadow_set_param = () => {};
globalThis.host_vol_block = () => {}; globalThis.host_edit_cc_block = () => {};
globalThis.clear_screen = () => {}; globalThis.print = () => {};
globalThis.text_width = (t) => Math.max(0, String(t).length * 6 - 1);
globalThis.fill_rect = () => {}; globalThis.set_pixel = () => {}; globalThis.stipple_rect = () => {};
globalThis.draw_rect = () => {}; globalThis.draw_line = () => {};
globalThis.move_midi_internal_send = () => {}; globalThis.set_led = () => {};
globalThis.host_ext_midi_remap_clear = () => {}; globalThis.host_ext_midi_remap_set = () => {};
globalThis.host_ext_midi_remap_enable = () => {}; globalThis.move_midi_inject_to_move = () => {};
globalThis.host_exit_module = () => {};

async function main() {
await import('../../ui/ui.js');
const { S } = await import('../../ui/ui_state.mjs');

function load(p) {
    if (!S.bankParams)
        S.bankParams = Array.from({ length: 8 }, () =>
            Array.from({ length: 8 }, () => new Array(16).fill(0)));
    S.ledInitComplete = true; S.bootSplashMs = 0;
    S.awaitingProjectSelect = false; S.confirmStateWipe = false;
    S.pendingSetLoad = false; S.switchLoading = null; S.pendingProjectSwitch = null;
    S.actionPopupLines = []; S.actionPopupEndTick = 0;
    params = Object.assign({ awaiting_select: '0' }, p);
    S.stateLoading = true;
    S.pendingDspSync = 1;            /* the load's resync runs on this tick */
    globalThis.tick();
    if (swallowed) throw new Error('the tick threw: ' + swallowed);
    if (S.stateLoading) throw new Error('the load never finished');
}
const card = () => (S.actionPopupEndTick > 0 ? S.actionPopupLines.join('|') : '');

step('a load cut short names the track and says saving is off', () => {
    S.loadDave = null;
    load({ load_short: '1', load_short_t: '2' });
    globalThis.tick();               /* the next tick: the load has finished */
    const c = card();
    if (c.indexOf('TRACK 3 CUT SHORT') < 0) throw new Error('card: ' + JSON.stringify(c));
    if (c.indexOf('SAVING OFF') < 0) throw new Error('does not say saving is off: ' + c);
    if (S.loadShortNotice !== null) throw new Error('the notice is still pending');
});

step('it waits for the loading screen, then shows once', () => {
    S.loadDave = 4;                  /* the Dave stands its minimum */
    S.loadDaveAt = 1e15;             /* ...and has not stood it yet */
    load({ load_short: '1', load_short_t: '0' });
    globalThis.tick();
    if (S.loadDave === null) throw new Error('rig: the Dave went');
    if (card()) throw new Error('shown over the loading screen: ' + card());
    if (S.loadShortNotice !== 0) throw new Error('not held for later: ' + S.loadShortNotice);
    S.loadDave = null;
    globalThis.tick();
    if (card().indexOf('TRACK 1 CUT SHORT') < 0) throw new Error('not shown after: ' + card());
    S.actionPopupLines = []; S.actionPopupEndTick = 0;
    globalThis.tick();
    if (card()) throw new Error('shown twice');
});

step('a whole load says nothing', () => {
    S.loadDave = null;
    load({ load_short: '0', load_short_t: '-1' });
    if (card().indexOf('CUT SHORT') >= 0) throw new Error('card: ' + card());
    if (S.loadShortNotice !== null) throw new Error('pending: ' + S.loadShortNotice);
});

if (failed) { console.error('FAILED'); process.exit(1); }
}
main().catch((e) => { console.error(e); process.exit(1); });
