import './_bulk_get_stub.mjs';
/* tests/js/test_global_snapmorph.mjs — a GLOBAL macro morphs the whole device
 * between DEVICE snapshots, end to end through the REAL dispatch (ui.js
 * onMidiMessageInternal + the tick), snapshots taken by the real save:
 *
 *   - the scope list's last row, Device SnapMorph, opens the snapshot list;
 *     picks toggle, Back lands on the knob's targets
 *   - one turn moves tracks, a Move bus, Master, a Send, its Return, a MIDI
 *     track's volume and a Move track's own MIDI FX; a choice snaps
 *   - a big set goes out within a per-tick budget and still all arrives
 *   - the hand off: one edit per saved file, never one per parameter
 *   - no lane: it plays live, with Record on too
 *   - a swapped module, a changed route and an older snapshot are left alone
 *   - the sidecar round trip */

let failed = 0;
function ok(label) { console.log(`  ok   — ${label}`); }
function bad(label, e) { console.error(`  FAIL — ${label}: ${e && e.stack ? e.stack : e}`); failed = 1; }
function step(label, fn) { try { fn(); ok(label); } catch (e) { bad(label, e); } }
function assert(c, m) { if (!c) throw new Error(m); }
const near = (a, b, tol) => Math.abs(parseFloat(a) - b) <= (tol || 0.006);

const MIX = JSON.stringify([
    { key: 'mix', name: 'Mix', type: 'float', min: 0, max: 1, step: 0.01 },
    { key: 'mode', name: 'Mode', type: 'enum', options: ['A', 'B', 'C'] },
]);
/* T1: a synth with 300 parameters; T6: Move 2; T7: MIDI out. */
const BIG = 300, bigKeys = Array.from({ length: BIG }, (_, i) => 'p' + i);
const P = {
    '0|synth:module': 'big', '0|synth:name': 'Big',
    '0|synth:chain_params': JSON.stringify(bigKeys.map(k => ({ key: k, name: k, type: 'float', min: 0, max: 1, step: 0.001 }))),
    '1|synth:module': 'nusaw', '1|synth:name': 'nusaw', '1|synth:chain_params': MIX, '1|synth:mix': '0.2', '1|synth:mode': '0',
    '0|master_fx:fx1:module': 'freeverb', '0|master_fx:fx1:chain_params': MIX, '0|master_fx:fx1:mix': '0', '0|master_fx:fx1:mode': '0',
    '0|send_fx:a:fx2:module': 'cloud', '0|send_fx:a:fx2:chain_params': MIX, '0|send_fx:a:fx2:mix': '0', '0|send_fx:a:fx2:mode': '0',
    '0|send_fx:a:return_level': '0', '0|send_fx:b:return_level': '1',
    '0|move_fx:2:fx1:module': 'sat', '0|move_fx:2:fx1:chain_params': MIX, '0|move_fx:2:fx1:mix': '0', '0|move_fx:2:fx1:mode': '0',
    '0|move_fx:2:volume': '1', '0|move_fx:2:pan': '0',
    '1|midi_fx1:module': 'arp', '1|midi_fx1:chain_params': MIX, '1|midi_fx1:mix': '0', '1|midi_fx1:mode': '0',
    '5|midi_fx1:module': 'arp', '5|midi_fx1:chain_params': MIX, '5|midi_fx1:mix': '0', '5|midi_fx1:mode': '0',
};
for (const k of bigKeys) P['0|synth:' + k] = '0';
for (const t of [0, 1]) Object.assign(P, { [t + '|slot:volume']: '1', [t + '|slot:pan']: '0' });

let singles = [], bulks = [], mods = [], bulkRefuse = 0, jsErr = '', clock = 0;
const files = {};
function dec(blob) { const out = []; let nl = blob.indexOf('\n'); const n = parseInt(blob.slice(0, nl), 10) || 0; let p = nl + 1; for (let i = 0; i < n; i++) { const e = blob.indexOf('\n', p); const len = parseInt(blob.slice(p, e), 10) || 0; p = e + 1; out.push(blob.slice(p, p + len)); p += len; } return out; }
/* A bus's keys carry their own address: the host ignores the slot with them. */
const at = (slot, key) => (/^(master_fx|send_fx|move_fx):/.test(key) ? 0 : slot) + '|' + key;
globalThis.shadow_get_param = (slot, key) => (P[at(slot, key)] != null ? P[at(slot, key)] : '');
globalThis.shadow_set_param = (slot, key, val) => { singles.push({ slot, key, val: String(val) }); P[at(slot, key)] = String(val); return 1; };
globalThis.shadow_set_params = (slot, prefix, blob, transient) => {
    if (bulkRefuse > 0) { bulkRefuse--; return false; }
    const it = dec(blob), pairs = {};
    for (let i = 0; i + 1 < it.length; i += 2) { pairs[it[i]] = it[i + 1]; P[at(slot, it[i])] = it[i + 1]; }
    bulks.push({ slot, prefix, transient: !!transient, pairs, n: it.length / 2 });
    return true;
};
globalThis.host_module_set_param = (k, v) => { mods.push(k + '=' + v); return 1; };
globalThis.host_module_set_params = (blob) => { const it = dec(blob); for (let i = 0; i + 1 < it.length; i += 2) mods.push(it[i] + '=' + it[i + 1]); return true; };
globalThis.host_module_get_param = () => '';
globalThis.host_system_cmd = () => 0;
globalThis.host_file_exists = (p) => Object.prototype.hasOwnProperty.call(files, p);
globalThis.host_read_file = (p) => (files[p] !== undefined ? files[p] : '');
globalThis.host_write_file = (p, t) => { if (/jserr/.test(p)) jsErr = String(t); files[p] = String(t); return true; };
globalThis.host_snapshot_take = () => JSON.stringify({ ok: true, skipped: 0, positions: 1 });
globalThis.host_snapshot_status = () => JSON.stringify({ pending: false, skipped: 0, added: 0 });
globalThis.host_ui_publish = () => false;
globalThis.host_ensure_dir = () => true; globalThis.host_remove_dir = () => true;
globalThis.host_vol_block = () => {}; globalThis.host_edit_cc_block = () => {}; globalThis.clear_screen = () => {};
globalThis.print = () => {}; globalThis.fill_rect = () => {}; globalThis.draw_rect = () => {}; globalThis.stipple_rect = () => {};
globalThis.text_width = (t) => Math.max(0, String(t).length * 6 - 1);
globalThis.set_pixel = () => {}; globalThis.move_midi_internal_send = () => {};
globalThis.move_midi_external_send = () => {}; globalThis.set_led = () => {};
globalThis.host_ext_midi_remap_clear = () => {}; globalThis.host_ext_midi_remap_set = () => {};
globalThis.host_ext_midi_remap_enable = () => {};
globalThis.host_state_subdir = () => 'dAVEBOx';
globalThis.host_seed_module_defaults = () => {};

async function main() {
const { stubParamPagesDevice } = await import('./stubs/param_pages_device.mjs');
stubParamPagesDevice();
await import('../../ui/ui.js');
const { S } = await import('../../ui/ui_state.mjs');
const snd = await import('../../ui/ui_sound.mjs');
const Pm = await import('../../ui/ui_pure.mjs');
const kit = await import('../../ui/ui_movy.mjs');
const D = await import('../../ui/ui_devsnap.mjs');
const M = await import('../../ui/ui_snapmorph.mjs');
const Per = await import('../../ui/ui_persistence.mjs');
const bridge = await import('../../ui/ui_dsp_bridge.mjs');

const UUID = 'gmorph-uuid';
S.ledInitComplete = true; S.stateLoading = false; S.bootSplashMs = 0; S.currentSetUuid = UUID;
S.awaitingProjectSelect = false; S.sessionView = true; S.activeTrack = 0;
for (let i = 0; i < 8; i++) { S.trackRoute[i] = 0; S.trackChannel[i] = i + 1; }
S.trackRoute[5] = 1; S.trackChannel[5] = 2;
S.trackRoute[6] = 2;
S.trackMidiVals[6] = { 'cc:7': 20, 'cc:10': 64 };
S.bankParams = Array.from({ length: 8 }, () => Array.from({ length: 12 }, () => new Array(8).fill(0)));

const realNow = Date.now; Date.now = () => realNow() + clock;
const cc   = (d1, d2) => globalThis.onMidiMessageInternal(new Uint8Array([0xB0, d1, d2]));
const note = (d1, d2) => globalThis.onMidiMessageInternal(new Uint8Array([d2 > 0 ? 0x90 : 0x80, d1, d2]));
const tick = (n) => { for (let i = 0; i < (n || 1); i++) { clock += 11; globalThis.tick(); } };
const click = () => { cc(3, 127); cc(3, 0); };
const back = () => { cc(51, 127); cc(51, 0); };
const jog = (n) => { for (let i = 0; i < Math.abs(n); i++) cc(14, n > 0 ? 1 : 127); };
let hdr = [];
kit.setKitHudSink((fam, d) => { if (fam === 'KitTouchedHeader') hdr.push(String(d.name)); });
const touchedName = () => { hdr = []; S.screenDirty = true; tick(); return hdr.length ? hdr[hdr.length - 1] : null; };
const release = (k) => { note(k, 0); S.cardHoldUntil = -1; };
const mapTap = (pad) => { cc(3, 127); note(pad, 100); note(pad, 0); cc(3, 0); tick(2); };
const MACROS_PAD = Pm.bankMapPadForCell(Pm.SESS_PAD_MAP.ctrl.col, 0);
const leg = () => ((S.globalMacros[K] || {}).legs || []).find(l => l.kind === 'morph');
const K = 2;
const full = (n) => { for (let i = 0; i < 4; i++) cc(71 + K, n > 0 ? 63 : 65); };     /* past either end */
const settle = () => tick(Math.ceil(M.MORPH_FINAL_MS / 11) + 12);
const dirOf = (n) => Per.deviceSnapDir(UUID, n) + '/davebox.json';

step('two device snapshots, taken by the real save: the Master and Send effects and a Move track\'s MIDI FX are in them', () => {
    tick(2);
    D.devSnapEnter(); assert(D.devSnapSave(0), 'save 1'); D.devSnapLeave();
    for (const k of bigKeys) P['0|synth:' + k] = '1';
    Object.assign(P, { '1|synth:mix': '0.8', '1|synth:mode': '2', '0|master_fx:fx1:mix': '1', '0|master_fx:fx1:mode': '2',
        '0|send_fx:a:fx2:mix': '1', '0|send_fx:a:return_level': '1', '0|move_fx:2:fx1:mix': '1', '0|move_fx:2:pan': '1', '5|midi_fx1:mix': '1', '1|slot:pan': '1' });
    S.trackMidiVals[6]['cc:7'] = 120;
    D.devSnapEnter(); assert(D.devSnapSave(3), 'save 4'); D.devSnapLeave();
    const j = JSON.parse(files[dirOf(3)]);
    assert(j.bus['master_fx:fx1'].module === 'freeverb' && j.bus['master_fx:fx1'].values.mix === '1', 'Master: ' + JSON.stringify(j.bus));
    assert(j.bus['send_fx:a:fx2'].values.mix === '1', 'Send A: ' + JSON.stringify(j.bus));
    assert(j.mfx[5].midi_fx1.values.mix === '1' && !j.mfx[1].midi_fx1 && j.params[1].midi_fx1, 'MIDI FX: ' + JSON.stringify(j.mfx));
    D.devSnapEnter(1); assert(D.devSnapSave(0), 'a track save'); D.devSnapLeave();
    const t = JSON.parse(files[Per.trackSnapDir(UUID, 1, 0) + '/davebox.json']);
    assert(t.bus === undefined && t.mfx === undefined, 'a TRACK snapshot took the shared effects');
    /* The before-image of a recall never morphs: it stays light. */
    let before = null; const keep = globalThis.host_snapshot_recall;
    globalThis.host_snapshot_recall = (d, s, u) => { before = JSON.parse(files[u + '/davebox.json']); return JSON.stringify({ ok: false }); };
    D.devSnapEnter(); D.devSnapRecall(0); D.devSnapLeave(); globalThis.host_snapshot_recall = keep;
    assert(before && before.bus === undefined && before.params.length === 0, 'the Undo image grew: ' + JSON.stringify(before).slice(0, 200));
});

step('⭐⭐ K3: the scope list\'s Device SnapMorph opens the device\'s snapshots; picks toggle in order; Back lands on the knob\'s targets', () => {
    mapTap(MACROS_PAD);
    assert(snd.soundGlobalMacros(), 'the global page is not open');
    note(K, 127); tick(); click(); tick(3);
    const sc = snd.soundGmacScopeForTest();
    const si = sc.rows.indexOf('Device SnapMorph');
    assert(si === sc.rows.length - 1, 'rows: ' + sc.rows);
    jog(si - sc.idx); click(); tick(3);
    let rows = snd.soundKnobParamsForTest();
    assert(rows.map(r => r.label).join() === 'Snapshot 1,Snapshot 4', 'the DEVICE slots: ' + JSON.stringify(rows));
    click(); tick(); jog(1); click(); tick();
    assert(leg() && leg().snaps.join() === '0,3' && leg().track === -1, 'store: ' + JSON.stringify(S.globalMacros[K]));
    click(); tick(); assert(leg().snaps.join() === '0', 'a second click takes it out');
    click(); tick(); assert(leg().snaps.join() === '0,3', 'and back in');
    rows = snd.soundKnobParamsForTest();
    assert(rows[1].mark === '[2]', 'marked: ' + JSON.stringify(rows));
    for (let t = 0; t < 8; t++) assert(!(S.trackMacros[t] || []).some(m => m && m.legs.some(l => l.kind === 'morph')), 'it landed in track ' + (t + 1) + '\'s macros');
    back(); tick();
    const lr = snd.soundKnobLegRowsForTest();
    assert(lr[0].label === 'DEV Morph' && lr[0].value === 'Snap>1+4' && lr[3].kind === 'add', 'leg list: ' + JSON.stringify(lr));
    back(); tick(); release(K); tick(90);
    note(K, 127);
    assert(touchedName() === 'DEV SNAPMORPH 1+4', 'header: ' + touchedName());
    release(K);
});

step('⭐⭐ a full turn puts EVERYTHING at snapshot 4: tracks, the Move bus, Master, Send, Return, MIDI volume, MIDI FX', () => {
    for (const k in P) if (/^\d\|.*:(mix|mode|p\d+|pan)$/.test(k)) P[k] = '0.5';
    P['0|send_fx:a:return_level'] = '0.5';
    bulks = []; singles = []; mods = [];
    note(K, 127); tick(); full(1); tick(14);
    const want = { '0|synth:p0': 1, '0|synth:p299': 1, '1|synth:mix': 0.8, '1|synth:mode': 2, '1|slot:pan': 1, '0|move_fx:2:fx1:mix': 1, '0|move_fx:2:pan': 1,
        '0|master_fx:fx1:mix': 1, '0|master_fx:fx1:mode': 2, '0|send_fx:a:fx2:mix': 1, '0|send_fx:a:return_level': 1, '0|send_fx:b:return_level': 1, '5|midi_fx1:mix': 1 };
    for (const k in want) assert(near(P[k], want[k]), k + ' is ' + P[k] + ', wanted ' + want[k]);
    assert(S.trackMidiVals[6]['cc:7'] === 120 && mods.some(m => /^t6_pa_midi_out=cc:7 /.test(m)), 'MIDI volume: ' + JSON.stringify(S.trackMidiVals[6]));
    assert(!singles.some(w => /mix|mode|p\d/.test(w.key)), 'parameters sent one at a time: ' + JSON.stringify(singles.slice(0, 4)));
    assert(bulks.every(b => b.transient && b.prefix === 'chain:' && b.n <= 32), 'bulk shape');
});

step('⭐ ...within a budget: no tick sends more than MORPH_PUMP_PAIRS, and the rest follows on later ticks', () => {
    settle();
    bulks = [];
    full(-1); tick();
    const per = [];
    for (let i = 0; i < 12; i++) { const n0 = bulks.reduce((a, b) => a + b.n, 0); tick(); per.push(bulks.reduce((a, b) => a + b.n, 0) - n0); }
    assert(Math.max(...per) <= M.MORPH_PUMP_PAIRS, 'per tick: ' + per);
    assert(per.filter(n => n > 0).length >= 3, 'it all went at once: ' + per);
    assert(near(P['0|synth:p0'], 0) && near(P['0|synth:p299'], 0) && near(P['0|master_fx:fx1:mix'], 0), 'not all arrived');
    assert(S.trackMidiVals[6]['cc:7'] === 20, 'MIDI volume back: ' + S.trackMidiVals[6]['cc:7']);
});

step('⭐ halfway: numbers are between, a choice takes the nearer snapshot\'s and never one in between', () => {
    cc(71 + K, 60); tick(12);
    const v = S.globalMacros[K].v;
    assert(v > 0.1 && v < 0.5, 'v ' + v);
    assert(near(P['0|synth:p7'], v) && near(P['1|synth:mix'], 0.2 + 0.6 * v) && near(P['0|send_fx:a:return_level'], v), 'p7 ' + P['0|synth:p7'] + ' mix ' + P['1|synth:mix'] + ' v ' + v);
    assert(P['1|synth:mode'] === '0', 'mode ' + P['1|synth:mode']);
    bulks = [];
    cc(71 + K, 60); cc(71 + K, 10); tick(12);
    assert(S.globalMacros[K].v > 0.5 && P['1|synth:mode'] === '2', 'mode past the middle: ' + P['1|synth:mode']);
    assert(!bulks.some(b => 'send_fx:b:return_level' in b.pairs), 'a value that is the same in both was sent again mid-turn');
});

step('⭐ the hand off: ONE edit per saved file, each at the value that is there; none again', () => {
    release(K); singles = []; bulks = [];
    settle();
    /* (slot:parallel is the render pool's own sweep, not the morph's) */
    const ed = singles.filter(w => /^(synth|slot|master_fx|send_fx|move_fx|midi_fx1)/.test(w.key) && w.key !== 'slot:parallel');
    const file = (w) => { const m = /^(master_fx|send_fx:[ab]|move_fx:\d)/.exec(w.key); return m ? m[1] : w.slot + (/^slot:/.test(w.key) ? 'L' : 'C'); };
    assert(ed.map(file).sort().join() === '0C,0L,1C,1L,5C,master_fx,move_fx:2,send_fx:a,send_fx:b', 'edits: ' + ed.map(w => file(w) + ' ' + w.key));
    assert(bulks.length === 0, 'the whole set was sent again');
    singles = []; settle();
    assert(!singles.some(w => /^(synth|master_fx)/.test(w.key)), 'sent twice');
});

step('⭐ a host that is behind is sent NOTHING, and gets the newest position when it has caught up', () => {
    settle();
    note(K, 127); tick(); full(1); tick(12);
    globalThis.shadow_param_lane_used = () => 5000;
    bulks = [];
    full(-1); tick(20); release(K); settle();
    assert(bulks.length === 0, 'sent ' + bulks.length + ' bulks behind a full queue');
    globalThis.shadow_param_lane_used = () => 0;
    tick(14);
    assert(near(P['0|synth:p0'], 0) && near(P['0|synth:p299'], 0) && near(P['0|master_fx:fx1:mix'], 0), 'p0 ' + P['0|synth:p0']);
    settle();
    assert(!M.morphFinalPendingForTest(-1, K), 'the edit never went out');
});

step('a refused write is not forgotten', () => {
    note(K, 127); tick(); bulkRefuse = 3;
    full(1); tick(16);
    assert(bulkRefuse === 0 && near(P['0|synth:p0'], 1) && near(P['0|master_fx:fx1:mix'], 1) && near(P['5|midi_fx1:mix'], 1), 'p0 ' + P['0|synth:p0']);
    release(K); settle();
});

step('⭐ a new turn re-asserts everything: what another hand moved comes back to the morph', () => {
    P['0|send_fx:b:return_level'] = '0.1'; P['0|synth:p42'] = '0.3';
    note(K, 127); tick(); cc(71 + K, 127); cc(71 + K, 127); tick(10);
    assert(near(P['0|send_fx:b:return_level'], 1) && near(P['0|synth:p42'], S.globalMacros[K].v), 'return ' + P['0|send_fx:b:return_level'] + ' p42 ' + P['0|synth:p42']);
    release(K); settle();
});

step('⭐ playing with Record on it plays live: no lane, on any track or the song', () => {
    S.playing = true; S.recordArmed = true; S.song.run = true; S.song.rec = true; mods = [];
    note(K, 127); tick(); full(-1); tick(10); release(K); settle();
    S.playing = false; S.recordArmed = false; S.song.run = false; S.song.rec = false;
    assert(near(P['0|synth:p0'], 0), 'it did not move');
    assert(!mods.some(m => /pa_live|pa_rec|pa_set|mac:/.test(m)), 'recorded: ' + JSON.stringify(mods.filter(m => /pa_/.test(m)).slice(0, 5)));
});

step('⭐ a module swapped on one track is left alone as soon as the swap says so', () => {
    P['1|synth:module'] = 'other'; M.morphInvalidate(1); tick(90);
    P['1|synth:mix'] = '0.33';
    note(K, 127); tick(); full(1); tick(16); full(-1); tick(16); release(K); settle();
    assert(P['1|synth:mix'] === '0.33', 'driven: ' + P['1|synth:mix']);
    P['1|synth:module'] = 'nusaw'; M.morphInvalidate(1);
});

step('⭐ another project, another module at the same position: its own parameter list, with no word of the change', () => {
    tick(90);                                            /* this project's list is known */
    const list = P['1|synth:chain_params'];
    const other = (v) => { const j = JSON.parse(files[dirOf(0)]); j.params[1].synth = { module: 'wide', values: { mix: v } }; return JSON.stringify(j); };
    for (const [n, v] of [[0, '0'], [3, '100']]) files[Per.deviceSnapDir('p2', n) + '/davebox.json'] = other(v);
    P['1|synth:module'] = 'wide';
    P['1|synth:chain_params'] = JSON.stringify([{ key: 'mix', name: 'Mix', type: 'float', min: 0, max: 100, step: 1 }]);
    S.currentSetUuid = 'p2'; tick(90);
    note(K, 127); tick(); full(-1); tick(16); full(1); tick(16); release(K); settle();
    assert(near(P['1|synth:mix'], 100, 0.5), 'on the old list: ' + P['1|synth:mix']);
    S.currentSetUuid = UUID; P['1|synth:module'] = 'nusaw'; P['1|synth:chain_params'] = list; M.morphInvalidate(1); tick(90);
});

step('⚠ a track that became a MIDI track: its own MIDI FX too are left alone', () => {
    S.trackRoute[5] = 2; tick(90); P['5|midi_fx1:mix'] = '0.33';
    note(K, 127); tick(); full(-1); tick(16); full(1); tick(16); release(K); settle();
    assert(P['5|midi_fx1:mix'] === '0.33', 'driven: ' + P['5|midi_fx1:mix']);
    S.trackRoute[5] = 1;
});

step('⚠ a module swapped since, a track of another kind, another project\'s knob: each left alone, the rest still morphs', () => {
    note(K, 127); tick(); full(-1); tick(16); release(K); settle();          /* from the bottom: the turn below must move */
    assert(near(P['0|synth:p0'], 0), 'setup');
    P['1|synth:module'] = 'other'; M.morphInvalidate(1);
    S.trackRoute[5] = 0;
    tick(90);
    for (const k of ['1|synth:mix', '0|move_fx:2:fx1:mix', '0|move_fx:2:pan', '5|midi_fx1:mix']) P[k] = '0.33';
    note(K, 127); tick(); full(1); tick(16);
    for (const k of ['1|synth:mix', '0|move_fx:2:fx1:mix', '0|move_fx:2:pan', '5|midi_fx1:mix']) assert(P[k] === '0.33', k + ' was driven: ' + P[k]);
    assert(near(P['0|synth:p0'], 1) && near(P['0|master_fx:fx1:mix'], 1), 'the rest stopped');
    release(K);
    S.trackRoute[5] = 1; P['1|synth:module'] = 'nusaw'; M.morphInvalidate(1);
    settle();
    note(K, 127); tick(90); full(-1); tick();
    assert(M.morphFinalPendingForTest(-1, K), 'setup: nothing owed');
    S.currentSetUuid = 'another'; singles = []; bulks = [];
    M.morphTick();
    assert(!M.morphFinalPendingForTest(-1, K) && !singles.length && !bulks.length, 'it went on into another project');
    S.currentSetUuid = UUID; release(K); settle();
});

step('a snapshot taken before the Master and Send effects were held still morphs the tracks', () => {
    const keep = files[dirOf(3)], j = JSON.parse(keep); delete j.bus; delete j.mfx; files[dirOf(3)] = JSON.stringify(j);
    M.morphInvalidate(); tick(90);
    P['0|master_fx:fx1:mix'] = '0.4'; P['0|synth:p0'] = '0.4';
    note(K, 127); tick(); full(-1); tick(16); full(1); tick(16); release(K); settle();
    assert(P['0|master_fx:fx1:mix'] === '0.4' && near(P['0|synth:p0'], 1), 'master ' + P['0|master_fx:fx1:mix'] + ' p0 ' + P['0|synth:p0']);
    delete files[dirOf(3)]; M.morphInvalidate(); tick(90);
    P['0|synth:p0'] = '0.4'; note(K, 127); tick(); full(-1); tick(16); full(1); tick(16); release(K); settle();
    assert(P['0|synth:p0'] === '0.4', 'a cleared snapshot still morphs');
    files[dirOf(3)] = keep; M.morphInvalidate(); tick(90);
});

step('⭐ re-saving a snapshot changes what the knob does', () => {
    P['0|master_fx:fx1:mix'] = '0.6';
    D.devSnapEnter(); assert(D.devSnapSave(3), 'save'); D.devSnapLeave();
    tick(90);
    note(K, 127); tick(); full(-1); tick(16); full(1); tick(16); release(K); settle();
    assert(near(P['0|master_fx:fx1:mix'], 0.6), 'the top is the new snapshot 4: ' + P['0|master_fx:fx1:mix']);
});

step('the sidecar round trip: the morph comes back; one that names a track does not', () => {
    const ui = Per.uuidToUiStatePath(UUID);
    files[ui] = JSON.stringify({ v: 9, gmac: [null, { v: 0.4, legs: [{ kind: 'morph', track: 2, snaps: [0, 3], lo: 0, hi: 1 }] },
        { v: 0.3, legs: [{ kind: 'morph', track: -1, snaps: [3, 0, 99], lo: 0.1, hi: 0.9 }] }] });
    bridge.restoreUiSidecar(false);
    assert(S.globalMacros[1] === null, 'K2: ' + JSON.stringify(S.globalMacros[1]));
    assert(leg() && leg().snaps.join() === '3,0' && leg().lo === 0.1 && leg().track === -1 && S.globalMacros[K].v === 0.3, 'K3: ' + JSON.stringify(S.globalMacros[K]));
});

step('no tick threw', () => { assert(!jsErr, jsErr); });
kit.setKitHudSink(null);
if (failed) { console.error('FAIL: global SnapMorph'); process.exit(1); }
console.log('PASS: global SnapMorph');
process.exit(0);
}
main().catch((e) => { console.error(e && e.stack ? e.stack : e); process.exit(1); });
