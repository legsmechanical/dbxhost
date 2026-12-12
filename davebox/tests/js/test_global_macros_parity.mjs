import './_bulk_get_stub.mjs';
/* tests/js/test_global_macros_parity.mjs - a GLOBAL macro behaves as a TRACK
 * macro does (Josh, 2026-12-12: "make sure global macros behave consistent with
 * track macros"), each target on its own track's playing clip. Through the real
 * dispatch (ui.js onMidiMessageInternal + the tick), each rule run on BOTH
 * pages where both can do it:
 *
 *   - Play + Record: a turn goes to that track's automation, with the resting
 *     value first and one undo step; the release ends the gesture
 *   - stopped: a turn on an automated parameter moves where it rests
 *   - Delete + touch clears, Mute + touch switches off and on; the cell wears
 *     the automation mark and the ring blinks / paints red or white
 *   - one knob on two tracks: each records into its own clip, ONE undo step
 *     holding both clips; Delete + touch on it likewise; two tracks' pitch bend
 *     both spring back, and the return is recorded
 *   - Levels and Sample are targets: offered, named, turned, drawn, recorded,
 *     on a Schwung track and on a Move track's bus
 *   - a Master FX target still reaches no track's automation */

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
let hdr = [];
kit.setKitHudSink((fam, d) => { if (fam === 'KitTouchedHeader') hdr.push(String(d.name)); });
const touchedName = () => { hdr = []; S.screenDirty = true; tick(); return hdr.length ? String(hdr[hdr.length - 1]).toUpperCase() : null; };
const mapTap = (pad) => { cc(3, 127); note(pad, 100); note(pad, 0); cc(3, 0); tick(2); };
const MACROS_PAD = Pm.bankMapPadForCell(Pm.SESS_PAD_MAP.ctrl.col, 0);
const drawn = (k) => snd.soundMacrosForTest().drawn[k];
const leg = (track, o) => Object.assign({ lo: 0, hi: 1, track }, o);
const cut = (track) => leg(track, { kind: 'chain', comp: 'synth', key: 'cutoff' });
const knob = (...legs) => ({ v: null, legs });
function setGlobal(k, mp) { S.globalMacros[k] = mp; tick(16); }
const touch = (k) => { note(k, 127); tick(); };
const release = (k) => { note(k, 0); tick(40); S.cardHoldUntil = -1; };
const of = (re) => sent.filter(([k]) => re.test(k));
const str = (a) => JSON.stringify(a);
function lanes(text) { GET.pa_list = text; auto.automationRefreshPresence(); tick(2); }
const popup = () => [].concat(S.actionPopupLines || []).join(' ');
/* Play + Record as the surface leaves it: the ACTIVE track armed, the clips
 * playing. (Until 2026-12-12 these steps set recordArmed alone, a state no
 * gesture makes, and so never asked whether an unarmed track records. The
 * engine's half is tests/test_param_auto_other_track.c.) */
function record(stopped) {
    S.playing = true; S.recordArmed = true; S.recordCountingIn = false; S.recordArmedTrack = S.activeTrack;
    for (let t = 0; t < 8; t++) S.trackClipPlaying[t] = t !== stopped;
}

step('setup: Session on its MACROS bank', () => {
    tick(2); mapTap(MACROS_PAD);
    assert(snd.soundGlobalMacros() && snd.soundResting(), 'the global page is not resting open');
});

step('Play + Record: a turn is recorded on the target\'s own track, rest first, one undo step; the release ends it', () => {
    setGlobal(0, knob(cut(2)));
    record(); sent = []; writes = [];
    touch(0); cc(71, 3); tick(3);
    const live = of(/^t2_pa_live$/);
    assert(live.length === 1 && /^2:synth:cutoff \d+$/.test(live[0][1]), 'live: ' + str(sent));
    const rest = of(/^t2_pa_rest$/);
    assert(rest.length === 1 && rest[0][1].indexOf('3 2:synth:cutoff ' + Math.round(0.5 * 16383)) === 0, 'rest: ' + str(rest));
    assert(of(/undo_checkpoint/).length === 1 && of(/^t2_c3_undo_checkpoint$/).length === 1, 'undo: ' + str(of(/undo/)));
    assert(writes.some((w) => w.slot === 2 && w.key === 'synth:cutoff'), 'the sound did not move');
    cc(71, 3); tick(3);
    assert(of(/undo_checkpoint/).length === 1, 'a second undo step inside one turn');
    release(0);
    assert(of(/^t2_pa_live_end$/).length === 1, 'the gesture did not end: ' + str(sent));
    assert(!of(/^t[01345678]_pa_/).length, 'another track heard it: ' + str(sent));
});

step('Record with the target track\'s clip stopped: nothing is recorded, so no LANE notice and no undo step', () => {
    assert(S.activeTrack !== 2, 'precondition: the target is not the armed track');
    record(); sent = []; S.actionPopupLines = [];
    touch(0); cc(71, 3); tick(3); release(0);
    assert(/LANE/.test(popup()) && of(/undo/).length, 'CONTROL: a playing clip says LANE: ' + popup() + str(of(/undo/)));
    record(2); sent = []; S.actionPopupLines = [];
    touch(0); cc(71, 3); tick(3); release(0);
    assert(of(/^t2_pa_live$/).length === 1, 'the turn is not heard: ' + str(sent));
    assert(!/LANE/.test(popup()) && !of(/undo/).length, 'it claims a recording: ' + popup() + str(of(/undo/)));
    for (let t = 0; t < 8; t++) S.trackClipPlaying[t] = true;
});

step('Play without Record: the turn still goes to the track\'s automation (an override), with no undo step', () => {
    S.recordArmed = false; sent = [];
    touch(0); cc(71, 3); tick(3); release(0);
    assert(of(/^t2_pa_live$/).length === 1 && !of(/undo/).length, str(sent));
    S.playing = false; tick(2);
});

step('stopped: a turn on an automated parameter moves where it rests', () => {
    lanes('2 3 1 4 2:synth:cutoff 0 4 100\n');
    sent = [];
    touch(0); cc(71, 4); tick(3); release(0);
    const r = of(/^t2_pa_rest_move$/);
    assert(r.length >= 1 && r[0][1].indexOf('3 2:synth:cutoff ') === 0, str(sent));
});

step('the cell wears the automation mark and the ring blinks; held Delete paints it red', () => {
    assert(drawn(0).auto === 'auto', 'cell: ' + str(drawn(0)));
    const seen = new Set();
    for (let i = 0; i < 90; i++) { tick(); seen.add(leds[71] === 0 ? 'dark' : 'lit'); }
    assert(seen.size === 2, 'the ring does not blink: ' + [...seen]);
    cc(119, 127); tick(3);
    const red = leds[71];
    k1 = []; tick(90);
    assert(k1.every((c) => c === K.Red), 'the ring is painted by two hands: ' + str([...new Set(k1)]));
    assert(red === K.Red && leds[72] === 0, 'rings under Delete: ' + red + ' / ' + leds[72]);
    cc(119, 0); tick(3);
});

step('Mute + touch switches the automation off, then on; Delete + touch clears it', () => {
    sent = [];
    cc(88, 127); touch(0); GET.pa_list = '2 3 0 4 2:synth:cutoff 0 4 100\n'; release(0); cc(88, 0); tick(2);
    assert(of(/^t2_pa_active$/).length === 1 && of(/^t2_pa_active$/)[0][1] === '3 2:synth:cutoff 0', str(sent));
    assert(drawn(0).auto === 'auto-off', 'cell: ' + str(drawn(0)));
    assert(!of(/_mute$/).length, 'the Mute release muted a track: ' + str(sent));
    cc(88, 127); touch(0); release(0); cc(88, 0); tick(2);
    assert(of(/^t2_pa_active$/).length === 2 && of(/^t2_pa_active$/)[1][1] === '3 2:synth:cutoff 1', str(sent));
    sent = [];
    cc(119, 127); touch(0); GET.pa_list = ''; release(0); cc(119, 0); tick(2);
    assert(str(of(/^t2_pa_clear_key$/)) === str([['t2_pa_clear_key', '3 2:synth:cutoff']]), str(sent));
    assert(!drawn(0).auto, 'the mark stayed: ' + str(drawn(0)));
});

step('one knob on T3 and T5: each records into its own clip, and ONE undo step holds both', () => {
    setGlobal(0, knob(cut(2), cut(4)));
    record(); sent = [];
    touch(0); cc(71, 6); tick(3); cc(71, 6); tick(3); release(0);
    assert(of(/^t2_pa_live$/).length && of(/^t4_pa_live$/).length, str(sent));
    assert(str(of(/undo_checkpoint/)) === str([['undo_checkpoint_clips', '2 3 4 5']]), 'undo: ' + str(of(/undo/)));
    const at = (re) => sent.findIndex(([k]) => re.test(k));
    assert(at(/undo_checkpoint/) < at(/_pa_live$/), 'the undo step came after the first write');
    S.playing = false; S.recordArmed = false; tick(2);
});

step('Delete + touch on that knob clears both lanes as ONE undo step', () => {
    lanes('2 3 1 4 2:synth:cutoff 0 4 100\n4 5 1 4 4:synth:cutoff 0 4 100\n');
    assert(drawn(0).auto === 'auto', 'setup: ' + str(drawn(0)));
    sent = [];
    cc(119, 127); touch(0); GET.pa_list = ''; release(0); cc(119, 0); tick(2);
    assert(of(/_pa_clear_key$/).length === 2, str(sent));
    assert(str(of(/undo_checkpoint/)) === str([['undo_checkpoint_clips', '2 3 4 5']]), 'undo: ' + str(of(/undo/)));
});

step('Mute + touch on it switches both off as ONE undo step', () => {
    lanes('2 3 1 4 2:synth:cutoff 0 4 100\n4 5 1 4 4:synth:cutoff 0 4 100\n');
    sent = [];
    cc(88, 127); touch(0); release(0); cc(88, 0); tick(2);
    assert(of(/_pa_active$/).length === 2 && of(/_pa_active$/).every(([, v]) => / 0$/.test(v)), str(sent));
    assert(of(/undo_checkpoint/).length === 1, 'undo: ' + str(of(/undo/)));
    lanes('');
});

step('a target on the second leg alone marks the knob and paints its ring', () => {
    lanes('4 5 1 4 4:synth:cutoff 0 4 100\n');
    assert(drawn(0).auto === 'auto', 'cell: ' + str(drawn(0)));
    cc(119, 127); tick(3);
    assert(leds[71] !== 0, 'the ring is dark under Delete');
    cc(119, 0); tick(2); lanes('');
});

step('a Master FX target reaches no track\'s automation', () => {
    setGlobal(1, knob(leg(-1, { kind: 'chain', comp: 'master_fx:fx1', key: 'cutoff' })));
    record(); sent = []; writes = [];
    touch(1); cc(72, 3); tick(3); release(1);
    assert(writes.some((w) => w.key === 'master_fx:fx1:cutoff'), 'no write: ' + str(writes));
    assert(!of(/^t\d_pa_/).length && !of(/undo/).length, str(sent));
    S.playing = false; S.recordArmed = false; setGlobal(1, null);
});

step('two tracks\' pitch bend: both spring back to center, and the return is recorded', () => {
    setGlobal(0, knob(leg(6, { kind: 'midi', target: 'pb' }), leg(7, { kind: 'midi', target: 'pb' })));
    record(); sent = [];
    touch(0); cc(71, 60); tick(3);
    assert(S.trackMidiVals[6].pb > 8192 && S.trackMidiVals[7].pb > 8192, 'bent: ' + str(S.trackMidiVals.slice(6)));
    const n6 = of(/^t6_pa_live$/).length;
    note(0, 0); tick(60);
    assert(S.trackMidiVals[6].pb === 8192 && S.trackMidiVals[7].pb === 8192, 'after the release: ' + str(S.trackMidiVals.slice(6)));
    assert(of(/^t6_pa_live$/).length > n6 && of(/^t7_pa_live$/).length > 1, 'the return was not recorded: ' + str(of(/_pa_live$/).length));
    for (const t of [6, 7]) {
        const keys = sent.map(([k]) => k), end = 't' + t + '_pa_live_end';
        assert(keys.filter((k) => k === end).length === 1 && keys.indexOf(end) > keys.lastIndexOf('t' + t + '_pa_live'),
               'the bend and its return are not one gesture on T' + (t + 1) + ': ' + str(keys.filter((k) => /_pa_live/.test(k))));
    }
    assert(of(/undo_checkpoint/).length === 1, 'nor one undo step: ' + str(of(/undo/)));
    S.playing = false; S.recordArmed = false; tick(2);
});
for (const held of [true, false]) step('leaving the page with a bend ' + (held ? 'under the hand' : 'on its way back') + ': it lands at center at once', () => {
    touch(0); cc(71, 60); tick(3); if (!held) { note(0, 0); tick(12); }
    assert(S.trackMidiVals[6].pb > 8192 && !!S.pbSpring[6] === !held, 'setup: ' + str([S.trackMidiVals[6], S.pbSpring[6]]));
    snd.soundExit(); if (held) { note(0, 0); tick(20); }
    assert(S.trackMidiVals[6].pb === 8192 && S.trackMidiVals[7].pb === 8192, 'left bent: ' + str(S.trackMidiVals.slice(6)));
    S.sessMacros = false; mapTap(MACROS_PAD); tick(20);
    assert(snd.soundGlobalMacros(), 'setup: not back on the page');
});

/* ---- Levels and Sample ---- */
function pick(k, track, targetId, param) {
    S.globalMacros[k] = null; tick(2);
    note(k, 127); tick(); click(); tick(3);
    let sc = snd.soundGmacScopeForTest();
    assert(sc.view, 'no scope list');
    jog(track - sc.idx); click(); tick(3);
    const tg = snd.soundKnobPickRowsForTest(), ti = tg.indexOf(targetId);
    assert(ti >= 0, 'not offered: ' + tg);
    jog(ti - snd.soundKnobTargetIdxForTest()); click(); tick(3);
    const pl = snd.soundKnobParamsForTest().map((p) => p.key), pi = pl.indexOf(param);
    assert(pi >= 0, 'no ' + param + ': ' + pl);
    jog(pi - snd.soundKnobParamIdxForTest()); click(); tick(3);
    release(k); tick(12);
}
step('Levels: T3 > Levels > Volume is offered, named, drawn, turned and recorded', () => {
    pick(2, 2, 'level', 'volume');
    assert(str(S.globalMacros[2].legs[0]) === str(Object.assign({ lo: 0, hi: 1 }, { kind: 'level', key: 'volume', track: 2 })), str(S.globalMacros[2]));
    assert(drawn(2).text !== '--' && drawn(2).kind === 'vbar', 'cell: ' + str(drawn(2)));
    const was = drawn(2).text;
    record(); sent = []; writes = [];
    note(2, 127);
    assert(touchedName() === 'T3 VOLUME', 'header: ' + touchedName());
    cc(73, 126); tick(3);
    const w = writes.filter((x) => /volume/.test(x.key));
    assert(w.length && w.every((x) => x.slot === 2 && x.key === 'slot:volume') && Number(w[0].val) < 1, 'writes: ' + str(writes));
    assert(of(/^t2_pa_live$/).length && /^2:slot:volume /.test(of(/^t2_pa_live$/)[0][1]), str(sent));
    assert(/^3 2:slot:volume /.test(of(/^t2_pa_rest$/)[0][1]), str(sent));
    assert(drawn(2).text !== was, 'the cell did not move');
    release(2); S.playing = false; S.recordArmed = false; tick(2);
});
step('...a track that plays a Move instrument: its Levels are its bus\'s', () => {
    pick(3, 3, 'level', 'pan');
    writes = []; sent = []; S.playing = true;
    touch(3); cc(74, 4); tick(3); release(3);
    const w = writes.filter((x) => /pan/.test(x.key));
    assert(w.length && w.every((x) => x.slot === 0 && x.key === 'move_fx:2:pan'), str(writes));
    assert(/^0:move_fx:2:pan /.test(of(/^t3_pa_live$/)[0][1]), str(sent));
    S.playing = false; tick(2);
});
step('...automation moving a level moves the knob', () => {
    P['2|slot:volume'] = '0.5'; S.playing = true; const was = drawn(2).text;
    tick(40);
    assert(drawn(2).text !== was, 'the cell kept ' + was);
    S.playing = false; tick(2);
});
step('...two levels on one knob: both move from where they are', () => {
    P['2|slot:send_a'] = '0.25'; P['4|slot:send_a'] = '0.25';
    setGlobal(4, knob(leg(2, { kind: 'level', key: 'send_a' }), leg(4, { kind: 'level', key: 'send_a' })));
    assert(drawn(4).text === '25%', 'seeded: ' + str(drawn(4)));
    writes = []; touch(4); cc(75, 20); tick(3); release(4);
    const v = (s) => Number((writes.filter((x) => x.slot === s && x.key === 'slot:send_a').pop() || {}).val);
    assert(v(2) > 0.25 && v(2) < 0.5 && v(2) === v(4), str(writes));
});
step('...a session bus offers no Levels', () => {
    S.globalMacros[5] = null; note(5, 127); tick(); click(); tick(3);
    const sc = snd.soundGmacScopeForTest(), mi = sc.rows.indexOf('Master FX');
    jog(mi - sc.idx); click(); tick(3);
    assert(snd.soundKnobPickRowsForTest().indexOf('level') < 0, 'rows: ' + snd.soundKnobPickRowsForTest());
    for (let i = 0; i < 4; i++) { cc(51, 127); cc(51, 0); tick(); }
    release(5);
});
step('Sample: an Audio track\'s Sample > Gain is offered, turned on its clip and recorded', () => {
    audio.auReadTrack(5);                           /* as a project load reads every clip */
    pick(5, 5, 'au:' + C.SEQ_AUTO_TARGETS.au_gain.bank, 'au_gain');
    assert(S.globalMacros[5].legs[0].kind === 'au' && S.globalMacros[5].legs[0].track === 5, str(S.globalMacros[5]));
    note(5, 127);
    assert(/^T6 SAMPLE GAIN/.test(touchedName() || ''), 'header: ' + touchedName());
    assert(drawn(5).text === '0DB', 'cell: ' + str(drawn(5)));
    sent = []; S.playing = true;
    cc(76, 6); tick(3); release(5);
    assert(of(/^t5_au_set_gain$/).length === 1 || sent.some(([k]) => /gain/.test(k)), str(sent));
    assert(/^seq:5:au_gain /.test((of(/^t5_pa_live$/)[0] || [])[1] || ''), str(sent));
    S.playing = false; tick(2);
});
step('SnapMorph is still not offered (a global morph is device snapshots)', () => {
    S.globalMacros[6] = null; note(6, 127); tick(); click(); tick(3);
    const sc = snd.soundGmacScopeForTest(); jog(2 - sc.idx); click(); tick(3);
    assert(snd.soundKnobPickRowsForTest().indexOf('morph') < 0, 'rows: ' + snd.soundKnobPickRowsForTest());
    for (let i = 0; i < 4; i++) { cc(51, 127); cc(51, 0); tick(); }
    release(6);
});

step('the leg list names each target on its own track: a bank knob by its name, Sample by its setting', () => {
    S.globalMacros[6] = knob(leg(2, { kind: 'bank', bank: 1, k: 0 }), leg(5, { kind: 'au', key: 'au_gain' }));
    tick(12); note(6, 127); tick(); click(); tick(3);
    const rows = snd.soundKnobLegRowsForTest().filter((r) => r.kind === 'leg');
    assert(!/>k0$/.test(rows[0].value) && !/Bank$/.test(rows[0].label), str(rows[0]));
    const lo = snd.soundKnobLegRowsForTest().filter((r) => r.kind === 'lo');
    assert(!/%/.test(lo[1].value), 'Sample\'s range is not in its own units: ' + str(lo[1]));
    for (let i = 0; i < 3; i++) { cc(51, 127); cc(51, 0); tick(); }
    release(6); setGlobal(6, null);
});

/* ---- the TRACK page: the same undo rule ---- */
step('a TRACK macro with two targets: Delete + touch is one undo step, and so is a recorded turn', () => {
    cc(50, 127); cc(50, 0); tick(3);
    S.activeTrack = 2; S.sessionView = false;
    S.trackMacros[2] = new Array(8).fill(null);
    S.trackMacros[2][0] = { v: null, legs: [{ kind: 'chain', comp: 'synth', key: 'cutoff', lo: 0, hi: 1 }, { kind: 'chain', comp: 'synth', key: 'reso', lo: 0, hi: 1 }] };
    S.activeBank = C.BANK_MACROS; tick(30);
    assert(snd.soundMacrosForTest().active && !snd.soundGlobalMacros(), 'setup: not on the track\'s MACROS');
    lanes('2 3 1 4 2:synth:cutoff 0 4 100\n2 3 1 4 2:synth:reso 0 4 100\n');
    sent = [];
    cc(119, 127); touch(0); GET.pa_list = ''; release(0); cc(119, 0); tick(2);
    assert(of(/_pa_clear_key$/).length === 2 && of(/undo_checkpoint/).length === 1, str(sent));
    lanes('');
    record(); sent = [];
    touch(0); cc(71, 6); tick(3); release(0);
    assert(of(/^t2_pa_live$/).length >= 2 && str(of(/undo_checkpoint/)) === str([['t2_c3_undo_checkpoint', '1']]), str(sent));
    S.playing = false; S.recordArmed = false; tick(2);
});

step('no tick threw', () => { assert(!jsErr, jsErr); });
kit.setKitHudSink(null);
if (failed) { console.error('FAIL: global macros parity'); process.exit(1); }
console.log('PASS: global macros behave as track macros do');
process.exit(0);
}
main().catch((e) => { console.error(e && e.stack ? e.stack : e); process.exit(1); });
