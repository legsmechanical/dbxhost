import './_bulk_get_stub.mjs';
/* tests/js/test_bake_waits.mjs — a bake is WAITED for. The engine bakes a
 * clip grown past 16 bars as a job off the audio thread, a few blocks after
 * the key; every bake carries a sequence number and the screen says BAKED
 * (and re-reads the clip) only once bake_ready answers it done. Refused or
 * too slow: said on a card, nothing baked.
 *
 * ⚠ Drives the real gesture: Sample tap (the Sample menu, Bake clip), jog to
 * 2x, click, the wrap question, click. [[wired-is-not-reachable]]
 *   - the key carries a sequence number; nothing said or re-read meanwhile
 *   - "<seq> 1": BAKED, the clip re-read
 *   - "<seq> -1": CAN NOT BAKE / NOT ENOUGH MEMORY, nothing re-read
 *   - "<seq> -2": CAN NOT BAKE / CLIP CHANGING
 *   - no answer in 8 s: bake_cancel, CAN NOT BAKE
 *   - a drum clip's bake waits the same way, and a scene bake (bake_scene's
 *     5th field) */
let failed = 0;
function ok(label) { console.log(`  ok   — ${label}`); }
function bad(label, e) { console.error(`  FAIL — ${label}: ${e && e.stack ? e.stack : e}`); failed = 1; }
function step(label, fn) {
    if (fn && fn.constructor && fn.constructor.name === 'AsyncFunction')
        throw new Error('step("' + label + '") got an ASYNC function — it would pass without running.');
    try { fn(); ok(label); } catch (e) { bad(label, e); }
}
function assert(c, m) { if (!c) throw new Error(m); }

const sets = [];
globalThis.host_system_cmd = () => 0; globalThis.host_read_file = () => '';
globalThis.host_ui_publish = () => false;
globalThis.host_file_exists = () => false;
globalThis.host_ensure_dir = () => true; globalThis.host_remove_dir = () => true;
let swallowed = null;
globalThis.host_write_file = (path, body) => {
    if (String(path).indexOf('jserr') >= 0 && swallowed === null) swallowed = String(body).slice(0, 900);
    return true;
};
let READY = '';                                   /* what bake_ready answers */
globalThis.host_module_set_param = (k, v) => { sets.push([String(k), String(v)]); };
globalThis.host_module_get_param = (k) => (k === 'bake_ready' ? READY : '');
globalThis.shadow_get_param = () => '';
globalThis.shadow_set_param = () => 1;
globalThis.shadow_save_state_now = () => 1;
globalThis.host_vol_block = () => {}; globalThis.host_edit_cc_block = () => {};
globalThis.clear_screen = () => {}; globalThis.print = () => {}; globalThis.fill_rect = () => {};
globalThis.draw_rect = () => {}; globalThis.stipple_rect = () => {};
globalThis.text_width = (t) => Math.max(0, String(t).length * 6 - 1);
globalThis.set_pixel = () => {};
globalThis.move_midi_internal_send = () => true;
globalThis.move_midi_external_send = () => {}; globalThis.set_led = () => {};
globalThis.host_ext_midi_remap_clear = () => {}; globalThis.host_ext_midi_remap_set = () => {};
globalThis.host_ext_midi_remap_enable = () => {};
globalThis.move_midi_inject_to_move = () => {};

async function main() {
await import('../../ui/ui.js');
const { S } = await import('../../ui/ui_state.mjs');
const C = await import('../../ui/ui_constants.mjs');
const { commitSceneBake } = await import('../../ui/ui_xpose.mjs');

S.ledInitComplete = true; S.stateLoading = false; S.bootSplashMs = 0;
S.awaitingProjectSelect = false; S.sessionView = false;
for (let i = 0; i < 8; i++) { S.trackRoute[i] = 0; S.trackChannel[i] = 1; S.trackPadMode[i] = 0; }
S.bankParams = Array.from({ length: 8 }, () => Array.from({ length: 12 }, () => new Array(8).fill(0)));
S.tickCount = 1000; S.pendingDspSync = 0; S.pendingSetLoad = false; S.playing = false;

const T = 2;
S.activeTrack = T;
const cc    = (d1, d2) => globalThis.onMidiMessageInternal(new Uint8Array([0xB0, d1, d2]));
const ticks = (n) => { for (let i = 0; i < n; i++) { S.tickCount++; globalThis.tick(); } };
const click = () => { cc(3, 127); cc(3, 0); };
const sent  = (k) => sets.filter((x) => x[0] === k).map((x) => x[1]);
const popup = () => (S.actionPopupLines || []).join(' / ');
/* Sample tap → Bake clip → 2x → click → the wrap question (NO) → click.
 * Returns the bake key's value once the tick has sent it. */
function bake2x() {
    sets.length = 0; S.pendingDefaultSetParams.length = 0; S.actionPopupLines = [];
    S.pendingStepsReread = 0;
    cc(C.MoveSample, 127); cc(C.MoveSample, 0);
    assert(S.sampleMenu && S.sampleMenu.items[S.sampleMenu.sel].id === 'bake', 'rig: no Bake clip');
    click();
    assert(S.confirmBake, 'rig: the bake dialog did not open');
    S.confirmBakeSel = 2;                         /* 2x */
    click();
    assert(S.confirmBakeWrapPhase, 'rig: no wrap question');
    click();                                      /* NO (the default) */
    ticks(1);
    const v = sent('bake');
    assert(v.length === 1, 'the bake was not sent: ' + JSON.stringify(sets));
    return v[0];
}
const seqOf = (v) => v.trim().split(/\s+/)[6];

step('⭐ the bake key carries a sequence number; nothing said or re-read before the answer', () => {
    READY = '';
    const v = bake2x();
    assert(/^2 0 0 2 0 0 \d+$/.test(v), 'the key: ' + v);
    ticks(6);
    assert(!/BAKED/.test(popup()) && !S.pendingStepsReread, 'BAKED said, or the clip re-read, before the bake was done: ' + popup());
    READY = seqOf(v) + ' 1';
    ticks(1);
    assert(/BAKED/.test(popup()) && /2x/.test(popup()), 'not said once done: ' + popup());
    assert(S.pendingStepsReread > 0 && S.pendingStepsRereadTrack === T, 'the clip not re-read once done');
});

step('an older bake\'s answer is not this one\'s', () => {
    const v = bake2x();
    READY = (+seqOf(v) - 1) + ' 1';
    ticks(4);
    assert(!/BAKED/.test(popup()), 'said BAKED on another bake\'s answer');
    READY = seqOf(v) + ' 1'; ticks(1);
});

step('refused (the song\'s memory): CAN NOT BAKE / NOT ENOUGH MEMORY, nothing re-read', () => {
    const v = bake2x();
    READY = seqOf(v) + ' -1';
    ticks(2);
    assert(/CAN NOT BAKE/.test(popup()) && /NOT ENOUGH MEMORY/.test(popup()), 'the card: ' + popup());
    assert(!S.pendingStepsReread && !S.bakeWait, 'a refused bake was re-read, or still waited for');
});

step('the clip kept changing: CAN NOT BAKE / CLIP CHANGING', () => {
    const v = bake2x();
    READY = seqOf(v) + ' -2';
    ticks(2);
    assert(/CAN NOT BAKE/.test(popup()) && /CLIP CHANGING/.test(popup()), 'the card: ' + popup());
});

step('no answer in 8 s: ended (bake_cancel), said', () => {
    const v = bake2x();
    READY = seqOf(v) + ' 0';
    ticks(2);
    assert(!sent('bake_cancel').length, 'ended at once');
    S.bakeWait.ms -= 9000;                        /* 8 s on */
    ticks(1);
    assert(sent('bake_cancel').length === 1 && /CAN NOT BAKE/.test(popup()), 'not ended at 8 s: ' + JSON.stringify(sets) + ' ' + popup());
});

step('a drum clip\'s bake waits the same way', () => {
    S.trackPadMode[T] = C.PAD_MODE_DRUM;
    sets.length = 0; S.pendingDefaultSetParams.length = 0; S.actionPopupLines = [];
    S.pendingDrumResync = 0;
    Object.assign(S, { confirmBake: true, confirmBakeIsDrum: true, confirmBakeIsMultiLoop: false,
        confirmBakeWrapPhase: true, confirmBakeWrapSel: 1, confirmBakeLoops: 1, confirmBakeDrumMode: 2,
        confirmBakeTrack: T, confirmBakeClip: S.trackActiveClip[T] });
    click();
    ticks(1);
    const v = sent('bake');
    assert(v.length === 1 && /^2 \d+ 2 1 0 0 \d+$/.test(v[0]), 'the drum bake: ' + JSON.stringify(sets));
    ticks(3);
    assert(!/BAKED/.test(popup()) && !S.pendingDrumResync, 'said or re-read before the answer');
    READY = seqOf(v[0]) + ' 1'; ticks(1);
    assert(/BAKED/.test(popup()), 'not said once done: ' + popup());
    S.trackPadMode[T] = 0;
});

step('⭐ a scene bake waits the same way: SCENE BAKED and the row\'s re-read only once done', () => {
    sets.length = 0; S.pendingDefaultSetParams.length = 0; S.actionPopupLines = [];
    S.pendingSceneBakeResync = 0;
    commitSceneBake(3, 2, 0, 0);
    ticks(1);
    const v = sent('bake_scene');
    assert(v.length === 1 && /^3 2 0 0 \d+$/.test(v[0]), 'the scene key: ' + JSON.stringify(sets));
    ticks(4);
    assert(!/BAKED/.test(popup()) && !S.pendingSceneBakeResync, 'said or re-read before the answer: ' + popup());
    READY = v[0].trim().split(/\s+/)[4] + ' 1'; ticks(1);
    assert(/SCENE/.test(popup()) && /BAKED/.test(popup()) && S.pendingSceneBakeResync > 0 && S.pendingSceneBakeClip === 3,
           'not said, or the row not re-read, once done: ' + popup());
    /* the lanes baked in are gone: the automation list is read again with the row */
    let lists = 0;
    const get = globalThis.host_module_get_param, gets = globalThis.host_module_get_params;
    globalThis.host_module_get_param = (k) => { if (k === 'pa_list') lists++; return get(k); };
    ticks(40); lists = 0;                         /* (whatever was still waiting, read) */
    S.pendingSceneBakeSeq = -1; S.pendingSceneBakeWait = 9; S.pendingSceneBakeResync = 1;
    ticks(40);
    globalThis.host_module_get_param = get;
    assert(!S.pendingSceneBakeResync && lists === 1, 'the automation list was read ' + lists + ' times after the row');
    /* refused: said, nothing re-read */
    S.pendingSceneBakeResync = 0; S.actionPopupLines = []; sets.length = 0;
    commitSceneBake(4, 1, 0, 0); ticks(1);
    READY = sent('bake_scene')[0].trim().split(/\s+/)[4] + ' -1'; ticks(2);
    assert(/CAN NOT BAKE/.test(popup()) && !S.pendingSceneBakeResync, 'a refused scene bake: ' + popup());
});

step('⭐ and nothing was swallowed into the JS error log', () => {
    assert(swallowed === null, 'a handler threw: ' + swallowed);
});

console.log(failed ? 'FAIL: test_bake_waits' : 'PASS: test_bake_waits');
if (failed) process.exit(1);
}
main().catch(e => { console.error(e); process.exit(1); });
