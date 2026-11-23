/* tests/js/test_save_pending.mjs — the UI's half of the off-thread save.
 *
 * The DSP now prepares the blob on a worker, so chunk 0 can answer "being
 * prepared, ask again". Through the real pollDSP:
 *   - that answer is never written to the project file;
 *   - it is not mistaken for "nothing to save" or for "too big";
 *   - a save forced by the STOP edge survives it, with the user still busy, so
 *     the save still happens promptly instead of waiting for a quiet second;
 *   - chunk 0 names the project the blob will be written to.
 */
import './_bulk_get_stub.mjs';

let failed = 0;
function ok(l) { console.log(`  ok   — ${l}`); }
function bad(l, e) { console.error(`  FAIL — ${l}: ${e && e.stack ? e.stack : e}`); failed = 1; }
function step(l, fn) { try { fn(); ok(l); } catch (e) { bad(l, e); } }
function assert(c, m) { if (!c) throw new Error(m); }

const writes = [];
for (const fn of ['host_system_cmd', 'host_ensure_dir', 'host_remove_dir',
    'shadow_set_param', 'shadow_save_state_now', 'host_vol_block',
    'host_edit_cc_block', 'clear_screen', 'print', 'fill_rect', 'draw_rect', 'stipple_rect', 'draw_line',
    'set_pixel', 'flush_display', 'move_midi_internal_send', 'move_midi_inject_to_move', 'set_led',
    'host_open_service', 'host_close_service', 'host_ext_midi_remap_clear', 'host_ext_midi_remap_set',
    'host_ext_midi_remap_enable', 'host_send_midi', 'host_module_set_param'])
    globalThis[fn] = () => 0;
globalThis.host_write_file = (p, c) => { writes.push({ p, c }); return true; };
globalThis.host_ui_publish = () => false;
globalThis.host_read_file = () => '';
globalThis.host_file_exists = () => false;
globalThis.shadow_get_param = () => '';
globalThis.shadow_get_ui_flags = () => 0;
globalThis.shadow_get_shift_held = () => 0;
globalThis.host_register_primary = () => true;
globalThis.host_state_subdir = () => 'dAVEBOx';
globalThis.text_width = (t) => String(t).length * 6;

const UUID = 'pending-save-uuid';
const BLOB = '{"v":37,"pending":"test"}';
const PENDING = '~pending';
const dsp = { playing: '1', dirty: true, pendingLeft: 0, keys: [], refused: '0' };
globalThis.host_module_get_param = (k) => {
    k = String(k);
    if (k === 'state_uuid') return UUID;
    if (k === 'state_snapshot') { const a = new Array(64).fill('0'); a[0] = dsp.playing; return a.join(' '); }
    if (k === 'state_dirty') return dsp.dirty ? '1' : '0';
    if (k === 'save_refused') return dsp.refused;
    if (k === 'state_snap_len') return String(BLOB.length);
    if (k.startsWith('state_chunk_0')) {
        dsp.keys.push(k);
        if (!dsp.dirty) return '';
        if (dsp.pendingLeft > 0) { dsp.pendingLeft--; return PENDING; }
        dsp.dirty = false;
        return BLOB;
    }
    return '';
};

async function main() {
const { stubParamPagesDevice } = await import('./stubs/param_pages_device.mjs');
stubParamPagesDevice();
await import('../../ui/ui.js');
const { S } = await import('../../ui/ui_state.mjs');
const { BANKS } = await import('../../ui/ui_constants.mjs');
const persist = await import('../../ui/ui_persistence.mjs');
const bridge = await import('../../ui/ui_dsp_bridge.mjs');

S.ledInitComplete = true; S.stateLoading = false; S.bootSplashMs = 0;
S.awaitingProjectSelect = false; S.pendingSetLoad = false; S.pendingDspSync = 0;
S.bankParams = Array.from({ length: 8 }, () => Array.from({ length: BANKS.length }, () => new Array(8).fill(0)));
S.currentSetUuid = UUID;
const statePath = persist.uuidToStatePath(UUID);
/* The user never stops touching things: only the stop edge can save. */
const busyPoll = () => { S.clockMs += 11; S.lastInputTick = S.clockMs; bridge.pollDSP(); };
const quietPoll = () => { S.clockMs += 1100; bridge.pollDSP(); };

step('precondition: playing, nothing is saved', () => {
    dsp.playing = '1'; busyPoll();
    assert(S.playing, 'not playing');
    assert(writes.length === 0, 'saved while playing');
});

step('⭐ STOP edge with the blob still being prepared: nothing written yet', () => {
    dsp.dirty = true; dsp.pendingLeft = 2; dsp.keys.length = 0;
    dsp.playing = '0'; busyPoll();
    assert(!S.playing, 'the stop was not seen');
    assert(dsp.keys.length === 1, 'chunk 0 was not asked');
    assert(writes.length === 0, 'something was written: ' + JSON.stringify(writes));
});

step('chunk 0 names the project the blob will be written to', () => {
    assert(dsp.keys[0] === 'state_chunk_0@' + UUID, 'asked with: ' + dsp.keys[0]);
});

step('⭐ the forced save keeps asking, with the user still busy, and lands', () => {
    busyPoll();
    assert(writes.length === 0, 'written while still pending');
    busyPoll();
    assert(writes.length === 1, 'the stop-edge save was lost: ' + writes.length + ' writes');
    assert(writes[0].p === statePath && writes[0].c === BLOB, 'wrong write');
    assert(!writes.some((w) => w.c === PENDING), 'the pending marker reached the file');
});

step('and then stops asking', () => {
    dsp.keys.length = 0;
    for (let i = 0; i < 4; i++) busyPoll();
    assert(dsp.keys.length === 0, 'kept asking after the save: ' + dsp.keys.length);
    assert(writes.length === 1, 'wrote again');
});

step('PENDING is not read as a refusal', () => {
    assert(!S.saveRefused, 'a pending answer raised PROJECT TOO BIG');
    assert(!S.saveAwaitVerdict, 'a pending answer asked for a verdict');
});

step('the quiet path retries across a pending answer too', () => {
    writes.length = 0;
    dsp.dirty = true; dsp.pendingLeft = 1;
    quietPoll();
    assert(writes.length === 0, 'written while pending');
    quietPoll();
    assert(writes.length === 1 && writes[0].c === BLOB, 'the quiet save did not land');
});

process.exit(failed);
}
main().catch((e) => { bad('main', e); process.exit(1); });
