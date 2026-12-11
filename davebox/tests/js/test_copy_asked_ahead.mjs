import './_bulk_get_stub.mjs';
/* tests/js/test_copy_asked_ahead.mjs — a copy, cut or clear of a clip grown
 * past 16 bars (or a drum lane grown so, or an automation lane past 512
 * points) is ASKED AHEAD: the engine makes its room off the audio thread
 * (copy_prep), and the edit — engine write and screen mirror both — runs only
 * once the room is in (copy_ready). Refused or too slow: said on a card,
 * given back (copy_cancel), nothing changed.
 *
 * ⚠ Performed through the real gesture (Session View: hold Copy, press the
 * source clip's pad, then the destination's) and real ticks, reading what is
 * sent on the wire. [[wired-is-not-reachable]]
 *   - an ordinary clip: copied at once, nothing asked (the control)
 *   - a grown clip: copy_prep sent, nothing copied or mirrored while it waits
 *   - its room in: the copy is sent and mirrored
 *   - refused: copy_cancel, the card says NOT ENOUGH MEMORY, nothing copied
 *   - a row clear asks ahead the same way */
let failed = 0;
function ok(label) { console.log(`  ok   — ${label}`); }
function bad(label, e) { console.error(`  FAIL — ${label}: ${e && e.stack ? e.stack : e}`); failed = 1; }
function step(label, fn) {
    if (fn && fn.constructor && fn.constructor.name === 'AsyncFunction')
        throw new Error('step("' + label + '") got an ASYNC function — it would pass without running.');
    try { fn(); ok(label); } catch (e) { bad(label, e); }
}
function assert(c, m) { if (!c) throw new Error(m); }

let LIST = '';
globalThis.host_system_cmd = () => 0; globalThis.host_read_file = () => '';
globalThis.host_ui_publish = () => false;   /* the Screen view: nobody watching */
globalThis.host_file_exists = () => false;
let swallowed = null;
globalThis.host_write_file = (path, body) => {
    if (String(path).indexOf('jserr') >= 0 && swallowed === null) swallowed = String(body).slice(0, 900);
    return true;
};
globalThis.host_ensure_dir = () => true; globalThis.host_remove_dir = () => true;
const sent = [];
globalThis.host_module_set_param = (k, v) => { sent.push(k + '=' + v); };
globalThis.host_module_set_params = () => true;
/* The engine, as far as asking ahead goes: which edits need room (NEED),
 * and what copy_ready answers (READY: the state for the newest prep). */
let NEED = new Set(), READY = 0, PREP_SEQ = -1;
globalThis.host_module_get_param = (k) => {
    if (k === 'song_sr') return '0|';   /* (the engine always answers: no song, no regions) */
    if (k === 'pa_list') return LIST;
    if (String(k).startsWith('copy_need_')) return NEED.has(k.slice(10)) ? '1' : '0';
    if (k === 'copy_ready') return PREP_SEQ < 0 ? '' : PREP_SEQ + ' ' + READY;
    return '';
};
const _set = globalThis.host_module_set_param;
globalThis.host_module_set_param = (k, v) => {
    _set(k, v);
    if (k === 'copy_prep') PREP_SEQ = parseInt(String(v), 10);
};
globalThis.shadow_get_param = () => '';
globalThis.shadow_set_param = () => 1;
globalThis.shadow_set_params = () => true; globalThis.shadow_get_params = () => '';
globalThis.shadow_send_midi_to_dsp = () => {};
let shiftHeld = 0;
globalThis.shadow_get_shift_held = () => shiftHeld;
globalThis.host_vol_block = () => {}; globalThis.host_edit_cc_block = () => {};
globalThis.host_autosave_hold = () => {};
globalThis.clear_screen = () => {}; globalThis.print = () => {}; globalThis.fill_rect = () => {};
globalThis.draw_rect = () => {}; globalThis.stipple_rect = () => {};
globalThis.text_width = (t) => Math.max(0, String(t).length * 6 - 1);
globalThis.set_pixel = () => {}; globalThis.pixel_print = () => {}; globalThis.flush_display = () => {};
globalThis.move_midi_internal_send = () => true;
globalThis.move_midi_external_send = () => {}; globalThis.set_led = () => {};
globalThis.host_ext_midi_remap_clear = () => {}; globalThis.host_ext_midi_remap_set = () => {};
globalThis.host_ext_midi_remap_enable = () => {};

async function main() {
const { stubParamPagesDevice } = await import('./stubs/param_pages_device.mjs');
stubParamPagesDevice();
await import('../../ui/ui.js');
const { S } = await import('../../ui/ui_state.mjs');
const { BANKS } = await import('../../ui/ui_constants.mjs');
const editops = await import('../../ui/ui_editops.mjs');

const T = 1;                 /* a melodic track (track 1 is a drum track by default) */
S.ledInitComplete = true; S.stateLoading = false; S.bootSplashMs = 0;
S.awaitingProjectSelect = false; S.activeTrack = T;
for (let i = 0; i < 8; i++) { S.trackRoute[i] = 0; S.trackChannel[i] = i + 1; }
S.bankParams = Array.from({ length: 8 }, () => Array.from({ length: BANKS.length }, () => new Array(8).fill(0)));
S.tickCount = 1000; S.pendingDspSync = 0; S.pendingSetLoad = false;
S.trackActiveClip[T] = 0; S.trackQueuedClip[T] = -1; S.sceneRow = 0;

const cc = (d1, d2) => globalThis.onMidiMessageInternal(new Uint8Array([0xB0, d1, d2]));
const pad = (n) => { globalThis.onMidiMessageInternal(new Uint8Array([0x90, n, 100]));
                     globalThis.onMidiMessageInternal(new Uint8Array([0x80, n, 0])); };
const CC_COPY = 60;
/* Session View pads: row r of track t is note 92 - 8r + t */
const clipPad = (t, row) => 92 - row * 8 + t;
function copyGesture(t, fromRow, toRow) {
    S.sessionView = true;
    S.copySrc = null;
    cc(CC_COPY, 127);
    try { pad(clipPad(t, fromRow)); pad(clipPad(t, toRow)); } finally { cc(CC_COPY, 0); }
}
const ticks = (n) => { for (let i = 0; i < n; i++) { S.tickCount++; globalThis.tick(); } };
const sentKey = (k) => sent.filter(x => x.startsWith(k + '='));
function reset() {
    S.pendingDefaultSetParams.length = 0;
    sent.length = 0;
    NEED = new Set(); READY = 0; PREP_SEQ = -1;
    S.copyWait = null;
    for (const c of [0, 1, 2, 3]) { S.clipSteps[T][c] = new Array(256).fill(0); S.clipNonEmpty[T][c] = false; }
    S.clipSteps[T][0][3] = 1; S.clipNonEmpty[T][0] = true;
}

step('control: an ordinary clip copies at once, nothing asked ahead', () => {
    reset();
    copyGesture(T, 0, 1);
    ticks(4);
    assert(sentKey('clip_copy').length === 1 && sentKey('clip_copy')[0] === 'clip_copy=1 0 1 1',
           'the copy was not sent: ' + sent.join(' | '));
    assert(!sentKey('copy_prep').length, 'an ordinary copy asked ahead: ' + sent.join(' | '));
    assert(S.clipSteps[T][1][3] === 1, 'the copy was not mirrored');
});

step('a grown clip: asked ahead, nothing copied or mirrored while it waits', () => {
    reset();
    NEED.add('1_0_1_0_1_2');
    copyGesture(T, 0, 2);
    assert(sentKey('copy_prep').length === 1 && / 1 0 1 0 1 2$/.test(sentKey('copy_prep')[0]),
           'copy_prep not sent with the request: ' + sent.join(' | '));
    ticks(6);
    assert(!sentKey('clip_copy').length, 'the copy was sent before its room was in');
    assert(S.clipSteps[T][2][3] === 0 && !S.clipNonEmpty[T][2], 'the mirror shows a copy that has not happened');
    READY = 1;
    ticks(4);
    assert(sentKey('clip_copy').length === 1 && sentKey('clip_copy')[0] === 'clip_copy=1 0 1 2',
           'the copy was not sent once its room was in: ' + sent.join(' | '));
    assert(S.clipSteps[T][2][3] === 1, 'the copy was not mirrored once sent');
    assert(!S.copyWait, 'the wait is still open');
});

step('refused (the song\'s memory): given back, said, nothing copied', () => {
    reset();
    NEED.add('1_0_1_0_1_3');
    copyGesture(T, 0, 3);
    READY = -1;
    ticks(3);
    assert(sentKey('copy_cancel').length === 1, 'the room was not given back: ' + sent.join(' | '));
    assert(!sentKey('clip_copy').length && S.clipSteps[T][3][3] === 0, 'a refused copy was sent or mirrored');
    const lines = (S.actionPopupLines || []).join(' / ');
    assert(/CAN NOT COPY/.test(lines) && /NOT ENOUGH MEMORY/.test(lines), 'the card does not say why: ' + lines);
});

step('a row clear asks ahead the same way', () => {
    reset();
    NEED.add('4_0_0');
    editops.clearRow(0);
    assert(sentKey('copy_prep').length === 1 && / 4 0 0$/.test(sentKey('copy_prep')[0]), 'the clear did not ask ahead');
    ticks(3);
    assert(!sentKey('row_clear').length && S.clipSteps[T][0][3] === 1, 'cleared before its room was in');
    READY = 1;
    ticks(4);
    assert(sentKey('row_clear').length === 1 && S.clipSteps[T][0][3] === 0, 'not cleared once its room was in: ' + sent.join(' | '));
});

step('every other copy, cut and clear asks ahead too, and runs once its room is in', () => {
    const D = 0;                 /* track 1: a drum track */
    S.trackActiveClip[D] = 0;
    const cases = [
        ['cutClip',      () => editops.cutClip(T, 0, T, 2),       '1_1_1_0_1_2', 'clip_cut'],
        ['copyRow',      () => editops.copyRow(0, 2),             '2_0_0_2',     'row_copy'],
        ['cutRow',       () => editops.cutRow(0, 2),              '2_1_0_2',     'row_cut'],
        ['copyDrumClip', () => editops.copyDrumClip(D, 0, D, 2),  '3_0_0_0_0_2', 'drum_clip_copy'],
        ['cutDrumClip',  () => editops.cutDrumClip(D, 0, D, 2),   '3_1_0_0_0_2', 'drum_clip_cut'],
        ['copyDrumLane', () => editops.copyDrumLane(D, 5, 7),     '5_0_0_0_5_7', 't0_l5_copy_to'],
        ['cutDrumLane',  () => editops.cutDrumLane(D, 5, 7),      '5_1_0_0_5_7', 't0_l5_cut_to'],
    ];
    for (const [name, fn, req, key] of cases) {
        reset();
        NEED.add(req);
        fn();
        assert(sentKey('copy_prep').length === 1 && sentKey('copy_prep')[0].endsWith(' ' + req.split('_').join(' ')),
               name + ' did not ask ahead: ' + sent.join(' | '));
        ticks(3);
        assert(!sentKey(key).length, name + ' was sent before its room was in');
        READY = 1;
        ticks(4);
        assert(sentKey(key).length === 1, name + ' was not sent once its room was in: ' + sent.join(' | '));
    }
});

step('⭐ and nothing was swallowed into the JS error log', () => {
    assert(swallowed === null, 'a handler threw: ' + swallowed);
});

console.log(failed ? 'FAIL: test_copy_asked_ahead' : 'PASS: test_copy_asked_ahead');
if (failed) process.exit(1);
}
main().catch(e => { console.error(e); process.exit(1); });
