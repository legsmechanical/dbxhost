/* tests/js/test_capture_back.mjs — Back after a Capture press cancels it.
 *
 * Driven through the real buttons: Back (CC 51) on the tempo / length chooser
 * and on the stopped-capture clip pick sends tN_capture_cancel (the engine
 * takes the take back whole, test_capture_cancel.c) and never the confirm;
 * the knob sweeps are dropped too; the escape (Note/Session) cancels as Back
 * does; only the jog click keeps a take.
 *
 * And the commit itself raises an Undo unit: a notes-only capture used to
 * leave the Undo button not knowing about it, so Undo said NOTHING TO UNDO or
 * took back an older UI-only change instead.
 */
import './_bulk_get_stub.mjs';

let failed = 0;
function ok(l) { console.log(`  ok   — ${l}`); }
function bad(l, e) { console.error(`  FAIL — ${l}: ${e && e.stack ? e.stack : e}`); failed = 1; }
async function step(l, fn) { try { await fn(); ok(l); } catch (e) { bad(l, e); } }
function assert(c, m) { if (!c) throw new Error(m); }

const SENT = [];
const ENGINE = {};
globalThis.shadow_get_param = (slot, k) => (ENGINE[k] !== undefined ? ENGINE[k] : '');
globalThis.shadow_set_param = (slot, k, v) => { SENT.push([String(k).replace(/^overtake_dsp:/, ''), String(v)]); return 1; };
globalThis.shadow_send_midi_to_dsp = () => {};
globalThis.host_system_cmd = () => 0;
globalThis.host_ui_publish = () => false;
globalThis.host_read_file = () => '';
globalThis.host_file_exists = () => false;
globalThis.host_write_file = () => true;
globalThis.host_ensure_dir = () => true;
globalThis.host_remove_dir = () => true;
globalThis.host_module_set_param = (k, v) => { SENT.push([String(k), String(v)]); };
globalThis.host_module_set_params = (blob) => { SENT.push(['(bulk)', String(blob)]); return true; };
const GET = {};
globalThis.host_module_get_param = (k) => (GET[k] !== undefined ? GET[k] : '');
globalThis.shadow_save_state_now = () => true;
globalThis.host_vol_block = () => {};
globalThis.host_edit_cc_block = () => {};
globalThis.text_width = (t) => Math.max(0, String(t).length * 6 - 1);
globalThis.stipple_rect = () => {};
globalThis.clear_screen = () => {}; globalThis.print = () => {};
globalThis.draw_rect = () => {}; globalThis.fill_rect = () => {};
globalThis.draw_line = () => {};
globalThis.set_pixel = () => {};
globalThis.flush_display = () => {};
globalThis.move_midi_internal_send = () => {};
globalThis.set_led = () => {};
globalThis.shadow_get_ui_flags = () => 0;
globalThis.host_register_primary = () => true;
globalThis.host_open_service = () => {};
globalThis.host_close_service = () => {};
globalThis.host_ext_midi_remap_clear = () => {};
globalThis.host_ext_midi_remap_set = () => {};
globalThis.host_ext_midi_remap_enable = () => {};
globalThis.shadow_get_shift_held = () => 0;

async function main() {
const { stubParamPagesDevice } = await import('./stubs/param_pages_device.mjs');
stubParamPagesDevice();
await import('../../ui/ui.js');
const { S, markJsUndo } = await import('../../ui/ui_state.mjs');
globalThis.init();
S.awaitingProjectSelect = false; S.ledInitComplete = true;
S.stateLoading = false; S.bootSplashMs = 0; S.sessionView = false;

const cc = (n, v) => globalThis.onMidiMessageInternal(new Uint8Array([0xB0, n, v]));
const press = (n) => { cc(n, 127); cc(n, 0); };
const BACK = 51, JOG_CLICK = 3, UNDO = 56, NOTE_SESSION = 50;
const sent = (k) => SENT.some(([key]) => key === k);
const sentIn = (k) => SENT.some(([key, v]) => key === k || (key === '(bulk)' && v.indexOf(k) >= 0));
const ticks = (n) => { for (let i = 0; i < n; i++) globalThis.tick(); };

/* A stopped capture whose commit the engine has just reported (capture_info
 * "seq stopped len select_active select_idx count warp v0 v1 ..."). */
let seq = 10;
function committed(warp) {
    S.activeTrack = 1; S.trackActiveClip[1] = 0;
    S.captureCommitAwait = 40;
    seq++;
    GET.capture_info = seq + ' 1 16 1 1 3 ' + (warp ? '1 1 2 4' : '0 61 122 244');
    /* through the tick's own poll (its prefetch would shadow a direct call) */
    for (let i = 0; i < 40 && S.captureCommitAwait > 0; i++) globalThis.tick();
    delete GET.capture_info;
    assert(S.captureCommitAwait === 0, 'the poll never saw the commit');
}
/* The engine's answer to a cancel, on capture_info's " | cseq ckind":
 * 1 taken back, 2 kept (edited since), 0 nothing to take back */
let cseq = 0;
function answer(kind) {
    cseq++;
    GET.capture_info = seq + ' 1 16 0 0 0 0 | ' + cseq + ' ' + kind;
    for (let i = 0; i < 40 && S.captureCancelWait; i++) globalThis.tick();
    delete GET.capture_info;
    assert(!S.captureCancelWait, 'the poll never saw the answer');
}
function reset() {
    S.tempoSelectActive = false; S.capturePlaceTrack = -1;
    S.capturePending = 0; S.paCapturePending = 0;
    S.undoAvailable = false; S.redoAvailable = false;
    S.undoJs = null; S.redoJs = null; S.pendingUndoSync = 0;
    S.actionPopupLines = []; S.sessionView = false;
    SENT.length = 0;
}

await step('⭐ the commit raises an Undo unit: Undo takes the capture back, not an older UI change', () => {
    reset();
    markJsUndo('chords', () => { throw new Error('the older chord change was undone'); }, () => {});
    committed(false);
    assert(S.tempoSelectActive, 'the chooser did not open');
    assert(S.undoAvailable, 'Undo does not know about the capture');
    S.tempoSelectActive = false;   /* (kept, as a jog click would) */
    SENT.length = 0;
    press(UNDO);
    assert(sent('undo_restore'), 'Undo did not take the capture back: ' + JSON.stringify(SENT));
});

await step('⭐ Back on the TEMPO chooser cancels: the engine is told, the chooser closes, nothing is kept', () => {
    reset();
    committed(false);
    S.capturePending = 3;
    SENT.length = 0;
    press(BACK);
    assert(!S.tempoSelectActive, 'the chooser is still open');
    assert(sent('t1_capture_cancel'), 'no cancel sent: ' + JSON.stringify(SENT));
    assert(!sent('t1_capture_confirm'), 'Back still KEEPS the take');
    assert(S.capturePending === 0, 'the buffer still shows input');
    /* the popup and the button wait for the engine's answer */
    assert(S.actionPopupLines.join(' ') !== 'CAPTURE Cancelled', 'Cancelled said before the engine answered');
    answer(1);
    assert(!S.undoAvailable && !S.redoAvailable, 'Undo / Redo still offer the cancelled take');
    assert(S.pendingUndoSync > 0, 'the clip is not re-read after the engine put it back');
    assert(S.actionPopupLines.join(' ') === 'CAPTURE Cancelled', 'popup: ' + S.actionPopupLines.join(' '));
});

await step('Back on the LENGTH chooser cancels too', () => {
    reset();
    committed(true);
    assert(S.tempoSelectActive && S.tempoSelectWarp, 'the length chooser did not open');
    SENT.length = 0;
    press(BACK);
    assert(!S.tempoSelectActive && sent('t1_capture_cancel') && !sent('t1_capture_confirm'),
           'Back did not cancel the length chooser: ' + JSON.stringify(SENT));
});

await step('Back drops the captured knob sweeps with the notes', () => {
    reset();
    committed(false);
    S.paCapturePending = 2;
    SENT.length = 0;
    press(BACK);
    ticks(4);
    assert(S.paCapturePending === 0, 'the knob sweeps still show');
    assert(sentIn('t1_pa_capture_clear'), 'the knob sweeps were not cleared: ' + JSON.stringify(SENT));
});

await step('a clip edit since the capture keeps its Undo (the engine leaves the clip too)', () => {
    reset();
    committed(false);
    S.tempoSelectActive = true;
    S.undoUnitSeq++; S.undoAvailable = true;   /* another clip edit raised its unit */
    press(BACK);
    answer(2);
    assert(S.undoAvailable, 'the later edit lost its Undo');
    assert(S.pendingUndoSync === 0, 'a re-read for a clip the engine did not touch');
    assert(S.actionPopupLines.join(' ') === 'CAPTURE Kept Edited since', 'a kept take said: ' + S.actionPopupLines.join(' '));
});

await step('⭐ Back just after Stop closed the chooser in the engine: the take is kept, and Undo still offers it', () => {
    reset();
    committed(false);
    assert(S.undoAvailable, 'setup: the capture is undoable');
    press(BACK);                                   /* the chooser still up here; the engine's closed */
    answer(0);
    assert(S.undoAvailable, 'Undo lost the kept take');
    assert(S.pendingUndoSync === 0, 'a re-read for a clip the engine did not touch');
    assert(S.actionPopupLines.join(' ') === 'CAPTURE Kept', 'popup: ' + S.actionPopupLines.join(' '));
});

await step('⭐ Undo on the chooser takes the capture back as Back does; Redo there finds nothing', () => {
    reset();
    committed(false);
    SENT.length = 0;
    cc(49, 127); press(UNDO); cc(49, 0);           /* Shift + Undo = Redo */
    assert(S.tempoSelectActive && !sent('redo_restore') && !sent('t1_capture_cancel'), 'Redo on the chooser did something: ' + JSON.stringify(SENT));
    press(UNDO);
    assert(!S.tempoSelectActive, 'Undo left the chooser up');
    assert(sent('t1_capture_cancel') && !sent('undo_restore'), 'Undo on the chooser: ' + JSON.stringify(SENT));
    answer(1);
    assert(!S.undoAvailable && S.actionPopupLines.join(' ') === 'CAPTURE Cancelled', 'Undo on the chooser: ' + S.actionPopupLines.join(' '));
});

await step('a stale commit count is not read as a commit: a tap that wrote nothing raises no Undo unit', () => {
    reset();
    S.captureInfoSeq = undefined;                  /* S rebuilt under a live engine */
    GET.capture_info = (seq + 5) + ' 1 16 0 0 0 0';
    ticks(10);                                     /* nothing awaited: the count is adopted */
    const u0 = S.undoUnitSeq;
    S.captureCommitAwait = 40;                     /* a tap that commits nothing */
    ticks(45);
    delete GET.capture_info;
    assert(S.undoUnitSeq === u0, 'a stale count raised an Undo unit');
    assert(!S.tempoSelectActive && S.actionPopupLines[0] !== 'CAPTURED', 'a stale count read as a commit: ' + S.actionPopupLines.join(' '));
});

await step('⚠ CONTROL: the jog click still KEEPS the take', () => {
    reset();
    committed(false);
    SENT.length = 0;
    press(JOG_CLICK);
    assert(!S.tempoSelectActive, 'the click did not close the chooser');
    assert(sent('t1_capture_confirm') && !sent('t1_capture_cancel'), 'the click cancelled: ' + JSON.stringify(SENT));
    assert(S.undoAvailable, 'a kept take must stay undoable');
});

await step('the escape (Note/Session) cancels the chooser as Back does', () => {
    reset();
    committed(false);
    SENT.length = 0;
    press(NOTE_SESSION);
    assert(!S.tempoSelectActive, 'the chooser is still open');
    assert(sent('t1_capture_cancel') && !sent('t1_capture_confirm'), 'the escape kept the take: ' + JSON.stringify(SENT));
});

await step('⭐ Back on the clip pick (stopped, focused clip has notes) cancels and drops the buffer', () => {
    reset();
    S.sessionView = true; S.capturePlaceTrack = 1; S.capturePending = 4; S.paCapturePending = 1;
    press(BACK);
    ticks(4);
    assert(S.capturePlaceTrack === -1, 'the pick is still up');
    assert(sent('t1_capture_cancel'), 'the buffer was not dropped: ' + JSON.stringify(SENT));
    assert(sentIn('t1_pa_capture_clear'), 'the knob sweeps were not dropped');
    assert(S.capturePending === 0 && S.paCapturePending === 0, 'the buffer still shows input');
});

await step('⚠ CONTROL: Record on the clip pick still keeps the buffer, as before', () => {
    reset();
    S.sessionView = true; S.capturePlaceTrack = 1; S.capturePending = 4;
    press(86);
    assert(S.capturePlaceTrack === -1, 'Record did not close the pick');
    assert(!sent('t1_capture_cancel') && S.capturePending === 4, 'Record dropped the buffer');
});

if (failed) process.exit(1);
console.log('test_capture_back: OK');
}
main().catch((e) => { console.error(e); process.exit(1); });
