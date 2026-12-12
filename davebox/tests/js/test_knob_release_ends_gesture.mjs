import './_bulk_get_stub.mjs';
/* tests/js/test_knob_release_ends_gesture.mjs - letting go of a knob ends the
 * automation gesture its touch opened, whatever the screen has become. Through
 * the real dispatch (ui.js onMidiMessageInternal + the tick).
 *
 * A release used to be matched by asking what the knob controls NOW. Found on
 * the device 2026-12-12: a Session mixer knob released with a note-off was
 * never let go, and T3's volume recorded itself again in every later take. A
 * page changed under the finger, or touch + click to a knob's second
 * parameter, left one behind the same way. */

let failed = 0;
function ok(label) { console.log(`  ok   — ${label}`); }
function bad(label, e) { console.error(`  FAIL — ${label}: ${e && e.stack ? e.stack : e}`); failed = 1; }
function step(label, fn) { try { fn(); ok(label); } catch (e) { bad(label, e); } }
function assert(c, m) { if (!c) throw new Error(m); }

const CP = JSON.stringify([
    { key: 'cutoff', name: 'Cutoff', type: 'float', min: 0, max: 1, step: 0.01 },
    { key: 'reso', name: 'Resonance', type: 'float', min: 0, max: 1, step: 0.01 },
]);
const P = {};
for (const sl of [2, 4]) {
    Object.assign(P, { [sl + '|synth:module']: 'nusaw', [sl + '|synth:name']: 'NuSaw', [sl + '|synth:chain_params']: CP,
        [sl + '|synth:cutoff']: '0.5', [sl + '|synth:reso']: '0.2',
        [sl + '|slot:volume']: '1', [sl + '|slot:pan']: '0.5', [sl + '|slot:send_a']: '0.25', [sl + '|slot:send_b']: '0',
        [sl + '|slot:synth_volume']: '1', [sl + '|slot:eq_low']: '0' });
}
Object.assign(P, { '0|move_fx:2:volume': '1', '0|move_fx:2:pan': '0.5', '0|move_fx:2:send_a': '0.5',
    '0|master_fx:fx1:module': 'verb', '0|master_fx:fx1:name': 'Verb', '0|master_fx:fx1:chain_params': CP, '0|master_fx:fx1:cutoff': '0.5' });
const PEAKS = Array.from({ length: 128 }, (_, i) => ((i * 7) % 100).toString(16).padStart(2, '0').repeat(2)).join('');
const GET = { pa_list: '', t5_au_info_0: '2 0 0 0 1 16 0 96000 0 0 96000 48000 2 0 0 0 1 0 0 96000 1200|Break 84.wav',
              t5_pad_mode: '3', t5_au_peaks_0: PEAKS, t5_au_marks_0: '0 96000', t5_au_all_0: '0 x 0 0 0 0' };
let writes = [];          /* shadow_set_param(slot, key, val) */
let sent = [];            /* every [key, val] davebox sends its own DSP */
let leds = {};
let jsErr = '';
globalThis.shadow_get_param = (slot, key) => (P[slot + '|' + key] != null ? P[slot + '|' + key] : '');
globalThis.shadow_set_param = (slot, key, val) => { writes.push({ slot, key, val: String(val) }); P[slot + '|' + key] = String(val); return 1; };
globalThis.shadow_save_state_now = () => 1; globalThis.host_autosave_kick = () => 1;
globalThis.host_module_set_param = (k, v) => { sent.push([String(k), String(v)]); };
globalThis.host_module_get_param = (k) => (GET[k] !== undefined ? GET[k] : '');
globalThis.host_system_cmd = () => 0; globalThis.host_read_file = () => ''; globalThis.host_file_exists = () => false;
globalThis.host_ui_publish = () => false;
globalThis.host_write_file = (p, t) => { if (/jserr/.test(p)) jsErr = String(t); return true; };
globalThis.host_ensure_dir = () => true; globalThis.host_remove_dir = () => true;
globalThis.host_vol_block = () => {}; globalThis.host_edit_cc_block = () => {}; globalThis.clear_screen = () => {};
globalThis.print = () => {}; globalThis.fill_rect = () => {}; globalThis.draw_rect = () => {};
globalThis.stipple_rect = () => {}; globalThis.draw_line = () => {};
globalThis.text_width = (t) => Math.max(0, String(t).length * 6 - 1);
globalThis.set_pixel = () => {};
let k1 = [];              /* every color sent to knob 1's ring */
globalThis.move_midi_internal_send = (m) => { if ((m[1] & 0xF0) === 0xB0) { leds[m[2]] = m[3]; if (m[2] === 71) k1.push(m[3]); } return true; };
globalThis.move_midi_external_send = () => {}; globalThis.set_led = () => {};
globalThis.host_ext_midi_remap_clear = () => {}; globalThis.host_ext_midi_remap_set = () => {};
globalThis.host_ext_midi_remap_enable = () => {};
globalThis.host_state_subdir = () => 'dAVEBOx';
globalThis.host_seed_module_defaults = () => {};
globalThis.host_preview_play = () => {}; globalThis.host_preview_stop = () => {};
globalThis.move_midi_inject_to_move = () => {};

async function main() {
const { stubParamPagesDevice } = await import('./stubs/param_pages_device.mjs');
stubParamPagesDevice();
/* the bulk SET: "<count>\n" then count x "<len>\n<bytes>", key / value pairs */
globalThis.host_module_set_params = (blob) => {
    const s = String(blob); let p = s.indexOf('\n') + 1; const n = parseInt(s, 10) || 0;
    const rec = () => { const nl = s.indexOf('\n', p), len = parseInt(s.slice(p, nl), 10); const v = s.slice(nl + 1, nl + 1 + len); p = nl + 1 + len; return v; };
    for (let i = 0; i + 1 < n; i += 2) { const k = rec(); sent.push([k, rec()]); }
    return true;
};
await import('../../ui/ui.js');
const { S } = await import('../../ui/ui_state.mjs');
const C = await import('../../ui/ui_constants.mjs');
const K = await import('/data/UserData/schwung/shared/constants.mjs');
const snd = await import('../../ui/ui_sound.mjs');
const Pm = await import('../../ui/ui_pure.mjs');
const kit = await import('../../ui/ui_movy.mjs');
const auto = await import('../../ui/ui_automation.mjs');
const audio = await import('../../ui/ui_audio.mjs');
auto.automationResolveOffForTest(true);

S.ledInitComplete = true; S.stateLoading = false; S.bootSplashMs = 0;
S.awaitingProjectSelect = false; S.sessionView = true; S.activeTrack = 0;
S.pendingDspSync = 0; S.pendingSetLoad = false; S.playing = false;
for (let i = 0; i < 8; i++) { S.trackRoute[i] = 0; S.trackChannel[i] = i + 1; S.trackPadMode[i] = 0; S.trackActiveClip[i] = 0; S.trackQueuedClip[i] = -1; }
S.bankParams = Array.from({ length: 8 }, () => Array.from({ length: C.BANKS.length }, () => new Array(8).fill(0)));
S.trackRoute[3] = 1; S.trackChannel[3] = 2;             /* T4 plays Move 2 */
S.trackRoute[6] = 2; S.trackRoute[7] = 2;               /* T7, T8 play MIDI */
S.trackPadMode[5] = C.PAD_MODE_AUDIO;                   /* T6 is an Audio track */
S.trackActiveClip[2] = 3; S.trackActiveClip[4] = 5;     /* each on its own clip */

const cc   = (d1, d2) => globalThis.onMidiMessageInternal(new Uint8Array([0xB0, d1, d2]));
const note = (d1, d2) => globalThis.onMidiMessageInternal(new Uint8Array([d2 > 0 ? 0x90 : 0x80, d1, d2]));
const tick = (n) => { for (let i = 0; i < (n || 1); i++) { S.clockMs += 11; globalThis.tick(); } };
const click = () => { cc(3, 127); cc(3, 0); };
const jog = (n) => { for (let i = 0; i < Math.abs(n); i++) cc(14, n > 0 ? 1 : 127); };
const touch = (k) => { note(k, 127); tick(); };
const off0 = (k) => { globalThis.onMidiMessageInternal(new Uint8Array([0x90, k, 0])); tick(40); };
const release = (k) => { note(k, 0); tick(40); };
const of = (re) => sent.filter(([k]) => re.test(k));
const ends = (t) => of(new RegExp('^t' + t + '_pa_live_end$')).map((e) => e[1]);
const str = JSON.stringify;
function play() {
    S.playing = true; S.recordArmed = true; S.recordCountingIn = false; S.recordArmedTrack = S.activeTrack;
    for (let t = 0; t < 8; t++) S.trackClipPlaying[t] = true;
    sent = [];
}
function turn(k) { for (let i = 0; i < 4; i++) { cc(71 + k, 127); tick(); } }
/* SESS_KNOB_MODES: VOLUME then PAN */
const VOL = 0, PAN = 1;

step('setup: Session, VOLUME', () => {
    tick(20); S.sessKnobMode = VOL; S.sessMacros = false; tick(4);
    assert(S.sessionView && !snd.soundActive(), 'not on the mixer');
});

for (const [how, let_go] of [['note-off', release], ['velocity 0', off0]])
    step('a mixer knob let go by ' + how + ' ends its gesture, once', () => {
        play(); touch(2); turn(2);
        assert(of(/^t2_pa_live$/).length, 'CONTROL: the turn was not heard: ' + str(sent));
        assert(!ends(2).length, 'it ended under the hand');
        let_go(2);
        assert(str(ends(2)) === str(['2:slot:volume']), str(ends(2)));
        assert(auto.automationGestureCountForTest() === 0, 'a gesture is left open');
    });

step('the page changed under the finger: the parameter that was TOUCHED is let go', () => {
    S.sessKnobMode = VOL; play(); touch(2); turn(2);
    S.sessKnobMode = PAN; tick(2); off0(2);
    assert(ends(2).indexOf('2:slot:volume') >= 0, 'volume is still held: ' + str(sent));
    assert(auto.automationGestureCountForTest() === 0, 'a gesture is left open');
    S.sessKnobMode = VOL;
});

step('two hands: letting one knob go leaves the other', () => {
    play(); touch(2); turn(2); touch(4); turn(4);
    S.sessKnobMode = PAN; tick(2); off0(2);
    assert(ends(2).length === 1 && !ends(4).length, str([ends(2), ends(4)]));
    S.sessKnobMode = VOL; tick(2); off0(4);
    assert(ends(4).length === 1, str(ends(4)));
});

step('a knob let go while its step is still held keeps the lock: the step ends it', () => {
    play(); S.sessionView = false; S.heldStep = 3;
    auto.automationKnobDispatch(2);
    auto.automationParamTouch(2, 3, 2, 'slot:volume', true);
    auto.automationKnobDispatch(-1);
    auto.automationParamEdit(2, 3, 2, 'slot:volume', '0.5', '1');
    auto.automationKnobReleased(2);
    assert(auto.automationGestureCountForTest() === 1, 'the lock was let go with the knob');
    S.heldStep = -1; tick(3);
    assert(auto.automationGestureCountForTest() === 0, 'the step did not end it');
    S.sessionView = true;
});

step('no tick threw', () => { assert(!jsErr, jsErr); });
if (failed) { console.error('FAIL: knob release'); process.exit(1); }
console.log('PASS: letting go of a knob ends what its touch opened');
process.exit(0);
}
main().catch((e) => { console.error(e && e.stack ? e.stack : e); process.exit(1); });
