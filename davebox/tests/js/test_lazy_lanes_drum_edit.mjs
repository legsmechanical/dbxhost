import './_bulk_get_stub.mjs';
/* tests/js/test_lazy_lanes_drum_edit.mjs — regression guard for the lazy drum
 * lanes refactor (DSP side: a drum lane gets its own memory on its first
 * write). The UI must not notice: a step tap on a drum track in Track View
 * still writes the lane's tN_lL_step_S_toggle key, and the step LED lights.
 *
 * Real dispatch (onMidiMessageInternal) and the real tick; only the host is
 * stubbed. Cases: (1) a tap on an empty step of the active lane writes
 * t0_l<lane>_step_3_toggle once; (2) after the tick the step-3 LED is lit
 * while a CONTROL step (5) stays dark; (3) another lane writes its own key. */

let failed = 0;
function ok(l) { console.log(`  ok   — ${l}`); }
function bad(l, e) { console.error(`  FAIL — ${l}: ${e && e.stack ? e.stack : e}`); failed = 1; }
function step(l, fn) { try { fn(); ok(l); } catch (e) { bad(l, e); } }
function assert(c, m) { if (!c) throw new Error(m); }

const sets = [];
const sent = [];
globalThis.host_system_cmd = () => 0; globalThis.host_read_file = () => '';
globalThis.host_ui_publish = () => false;
globalThis.host_file_exists = () => false; globalThis.host_write_file = () => true;
globalThis.host_ensure_dir = () => true; globalThis.host_remove_dir = () => true;
globalThis.host_module_set_param = (k, v) => { sets.push(k + '=' + v); };
globalThis.host_module_set_params = () => true;
globalThis.host_module_get_param = () => '';
globalThis.shadow_get_param = () => ''; globalThis.shadow_set_param = () => 1;
globalThis.shadow_set_params = () => true; globalThis.shadow_get_params = () => '';
globalThis.host_vol_block = () => {}; globalThis.host_edit_cc_block = () => {};
globalThis.host_autosave_hold = () => {};
globalThis.clear_screen = () => {}; globalThis.print = () => {}; globalThis.fill_rect = () => {};
globalThis.draw_rect = () => {}; globalThis.text_width = (t) => Math.max(0, String(t).length * 6 - 1);
globalThis.stipple_rect = () => {};
globalThis.set_pixel = () => {};
globalThis.move_midi_internal_send = (b) => { sent.push(Array.from(b)); return true; };
globalThis.move_midi_external_send = () => {}; globalThis.set_led = () => {};
globalThis.host_ext_midi_remap_clear = () => {}; globalThis.host_ext_midi_remap_set = () => {};
globalThis.host_ext_midi_remap_enable = () => {};

async function main() {
await import('../../ui/ui.js');
const { S } = await import('../../ui/ui_state.mjs');
const { computePadNoteMap } = await import('../../ui/ui_drummodel.mjs');

S.ledInitComplete = true; S.stateLoading = false; S.bootSplashMs = 0;
S.awaitingProjectSelect = false; S.sessionView = false; S.activeTrack = 0;
for (let i = 0; i < 8; i++) { S.trackRoute[i] = 0; S.trackChannel[i] = 1; }
S.bankParams = Array.from({ length: 8 }, () => Array.from({ length: 12 }, () => new Array(8).fill(0)));
S.tickCount = 1000; S.pendingDspSync = 0; S.pendingSetLoad = false;
S.clockFollowTicks = true;

const note = (d1, d2) => globalThis.onMidiMessageInternal(new Uint8Array([d2 > 0 ? 0x90 : 0x80, d1, d2]));
const STEP = (i) => 16 + i;
const T = 0, AC = 0;
/* the last colour step button `i` was given (a note-on to note 16 + i;
 * input_filter's setLED sends only on a change, so read the whole capture
 * since fresh() cleared it) */
const stepLed = (i) => {
    for (let k = sent.length - 1; k >= 0; k--) {
        const m = sent[k];
        if ((m[1] & 0xF0) === 0x90 && m[2] === STEP(i)) return m[3];
    }
    return undefined;
};
function fresh(lane) {
    sets.length = 0; sent.length = 0; S.pendingDefaultSetParams.length = 0;
    S.activeBank = 0; S.heldStep = -1; S.heldStepBtn = -1; S.heldStepNotes = [];
    S.stepHoldPromote = false; S.stepWasEmpty = false; S.stepWasHeld = false;
    S.playing = false; S.trackQueuedClip[T] = -1; S.trackActiveClip[T] = AC;
    S.trackPadMode[T] = 1;                               /* drum */
    S.trackCurrentPage[T] = 0; S.drumStepPage[T] = 0;
    S.clipLength[T][AC] = 16; S.clipTPS[T][AC] = 24;
    S.clipNonEmpty[T][AC] = false;
    S.activeDrumLane[T] = lane; S.drumLanePage[T] = 0;
    S.drumLaneLength[T] = 16; S.drumLaneLoopStart[T] = 0;
    S.drumLaneSteps[T][lane] = new Array(64).fill('0');
    S.drumLaneHasNotes[T][lane] = false;
    S.noNoteFlashEndTick = -1;
    S.liveActiveNotes.clear();
    computePadNoteMap();
    S.tickCount += 100;
}
const wrote = (frag) => sets.filter(x => x.startsWith(frag)).length +
                        S.pendingDefaultSetParams.filter(p => (p.key + '=' + p.val).startsWith(frag)).length;

step('⭐ (1) a tap on an empty drum step writes the lane\'s step toggle, once', () => {
    fresh(0);
    note(STEP(3), 127); S.tickCount += 2; globalThis.tick(); note(STEP(3), 0); globalThis.tick();
    assert(wrote('t0_l0_step_3_toggle=') === 1,
           'expected one t0_l0_step_3_toggle write, got ' + JSON.stringify(sets));
    assert(S.drumLaneSteps[T][0][3] === '1', 'the lane mirror shows the hit');
});

step('⭐ (2) the step LED lights for the new hit; CONTROL: an empty step stays dark', () => {
    for (let i = 0; i < 8; i++) { S.tickCount++; globalThis.tick(); }
    const lit = stepLed(3), dark = stepLed(5);
    assert(lit !== undefined && lit > 0, 'step 3 LED: expected lit, got ' + lit);
    assert(dark !== lit, 'step 5 LED must not show a hit, got ' + dark + ' (hit ' + lit + ')');
});

step('(3) another lane writes its OWN key (lanes are independent)', () => {
    fresh(7);
    note(STEP(9), 127); S.tickCount += 2; globalThis.tick(); note(STEP(9), 0); globalThis.tick();
    assert(wrote('t0_l7_step_9_toggle=') === 1, 'expected t0_l7_step_9_toggle, got ' + JSON.stringify(sets));
    assert(wrote('t0_l0_step_9_') === 0, 'lane 0 was not written');
});

if (failed) { console.log('FAIL: test_lazy_lanes_drum_edit'); process.exit(1); }
console.log('PASS: a drum step tap writes its lane key and lights its LED');
process.exit(0);
}
main().catch(e => { console.error(e); process.exit(1); });
