import './_bulk_get_stub.mjs';
/* tests/js/test_macro_knob_rules.mjs - what a macro knob keeps, drops and waits
 * for, on both MACROS pages, through the real dispatch:
 *
 *   - a page at rest: Mute + touch and Delete + touch work on it
 *   - a Level as a knob's FIRST target moves with the others
 *   - a parameter that never answers stops nothing else, and its turns do not
 *     pile up
 *   - (None) for a new target adds none and keeps the others
 *   - re-pointing a target keeps its range and its travel
 *   - Undo of a cleared page never throws away a later assignment
 *   - a project load re-reads an open page
 *   - the sidecar: a global Level loads, a CC above 127 does not, 16 targets at most
 *   - a Move track taking another Move instrument, and a preset that changes a
 *     module, ask before clearing what they strand */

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
let FILES = {};           /* path -> contents */
let MODS = null, loaded = [];   /* what host_patch_modules answers; host_patch_load calls */
globalThis.host_patch_list = () => ['PLANK'];
globalThis.host_patch_current = () => '';
globalThis.host_patch_modules = () => MODS;
globalThis.host_patch_load = (slot, index) => { loaded.push([slot, index]); return true; };
globalThis.shadow_get_param = (slot, key) => (P[slot + '|' + key] != null ? P[slot + '|' + key] : '');
globalThis.shadow_set_param = (slot, key, val) => { writes.push({ slot, key, val: String(val) }); P[slot + '|' + key] = String(val); return 1; };
globalThis.shadow_save_state_now = () => 1; globalThis.host_autosave_kick = () => 1;
globalThis.host_module_set_param = (k, v) => { sent.push([String(k), String(v)]); };
globalThis.host_module_get_param = (k) => (GET[k] !== undefined ? GET[k] : '');
globalThis.host_system_cmd = () => 0; globalThis.host_read_file = (p) => FILES[p] || ''; globalThis.host_file_exists = (p) => !!FILES[p];
globalThis.host_ui_publish = () => false;
globalThis.host_write_file = (p, t) => { if (/jserr/.test(p)) jsErr = String(t); return true; };
globalThis.host_ensure_dir = () => true; globalThis.host_remove_dir = () => true;
globalThis.host_vol_block = () => {}; globalThis.host_edit_cc_block = () => {}; globalThis.clear_screen = () => {};
globalThis.print = () => {}; globalThis.fill_rect = () => {}; globalThis.draw_rect = () => {};
globalThis.stipple_rect = () => {}; globalThis.draw_line = () => {};
globalThis.text_width = (t) => Math.max(0, String(t).length * 6 - 1);
globalThis.set_pixel = () => {};
globalThis.move_midi_internal_send = (m) => { if ((m[1] & 0xF0) === 0xB0) leds[m[2]] = m[3]; return true; };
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
const M = await import('../../ui/ui_snapmorph.mjs');
const Pm = await import('../../ui/ui_pure.mjs');
const kit = await import('../../ui/ui_movy.mjs');
const auto = await import('../../ui/ui_automation.mjs');
const bridge = await import('../../ui/ui_dsp_bridge.mjs');
const state = await import('../../ui/ui_state.mjs');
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


const back = () => { cc(51, 127); cc(51, 0); tick(); };
const chain = (key, o) => Object.assign({ kind: 'chain', comp: 'synth', key, lo: 0, hi: 1 }, o);
const wrote = (slot, key) => writes.filter((w) => w.slot === slot && w.key === key);
function onTrack(t) {
    if (snd.soundGlobalMacros()) { cc(50, 127); cc(50, 0); tick(3); }
    S.activeTrack = t; S.sessionView = false;
    S.trackMacros[t] = new Array(8).fill(null);
    S.activeBank = C.BANK_MACROS; S.trackActiveBank[t] = C.BANK_MACROS; tick(30);
    assert(snd.soundMacrosForTest().active && !snd.soundGlobalMacros(), 'setup: not on T' + (t + 1) + ' MACROS');
}
function onGlobal() {
    S.sessionView = true; tick(3);
    if (!snd.soundGlobalMacros()) mapTap(MACROS_PAD);
    tick(3);
    assert(snd.soundGlobalMacros(), 'setup: not on the global MACROS');
}
/* knob k's target list, whatever it holds: its cursor onto `find` */
function openLegs(k) { note(k, 127); tick(); click(); tick(3); }

step('a TRACK macro page at rest: Mute + touch switches its automation off, Delete + touch clears it', () => {
    onTrack(2);
    assert(snd.soundResting(), 'setup: the page is not at rest');
    S.trackMacros[2][0] = { v: null, legs: [chain('cutoff')] }; tick(16);
    lanes('2 3 1 4 2:synth:cutoff 0 4 100\n');
    sent = [];
    cc(88, 127); touch(0); release(0); cc(88, 0); tick(2);
    assert(str(of(/_pa_active$/)) === str([['t2_pa_active', '3 2:synth:cutoff 0']]), 'Mute + touch: ' + str(sent));
    assert(!of(/_mute$/).length, 'and it muted the track: ' + str(sent));
    sent = [];
    cc(119, 127); tick(2);
    assert(leds[71] === K.Red || leds[71] === K.White, 'the ring does not show the automation under Delete: ' + leds[71]);
    touch(0); GET.pa_list = ''; release(0); cc(119, 0); tick(3);
    assert(of(/_pa_clear_key$/).length === 1, 'Delete + touch: ' + str(sent));
    assert(leds[71] !== K.Red && leds[71] !== 0, 'the ring did not come back: ' + leds[71]);
    sent = []; touch(0); release(0);
    assert(!of(/_pa_clear_key$|_pa_active$/).length, 'a plain touch after it still cleared: ' + str(sent));
    lanes('');
});

step('a Level as the FIRST of two targets: a turn moves both', () => {
    S.trackMacros[2][1] = { v: null, legs: [{ kind: 'level', key: 'pan', lo: 0, hi: 1 }, chain('reso')] }; tick(16);
    writes = [];
    touch(1); cc(72, 10); tick(4); release(1);
    assert(wrote(2, 'slot:pan').length && wrote(2, 'synth:reso').length, 'one target stood still: ' + str(writes));
    S.trackMacros[2][1] = null; tick(4);
});

for (const page of ['track', 'global']) {
    const store = () => (page === 'track' ? S.trackMacros[2] : S.globalMacros);
    const own = (l) => (page === 'track' ? l : Object.assign({ track: 2 }, l));
    const go = () => (page === 'track' ? onTrack(2) : onGlobal());

    step(page + ': a parameter that never answers holds up neither its knob\'s other target nor the knobs after it', () => {
        go();
        P['2|synth:cutoff'] = ''; P['2|synth:reso'] = '0.2';
        for (let k = 0; k < 8; k++) store()[k] = null;
        store()[0] = { v: null, legs: [own(chain('cutoff'))] };
        store()[1] = { v: null, legs: [own(chain('cutoff')), own(chain('reso'))] };
        store()[2] = { v: null, legs: [own(chain('reso'))] };
        S.macrosRev++; tick(30);
        assert(drawn(2).text !== '--', 'the knob after it never got a value: ' + str(drawn(2)));
        writes = [];
        touch(1); cc(72, 10); tick(3); cc(72, 10); tick(3); release(1);
        assert(wrote(2, 'synth:reso').length, 'its second target stood still: ' + str(writes));
        assert(!wrote(2, 'synth:cutoff').length, 'a value was written over one that was never read: ' + str(writes));
        touch(0); cc(71, 40); tick(3); cc(71, 40); tick(3); release(0);
        P['2|synth:cutoff'] = '0.5'; writes = [];
        tick(130);                                      /* asked again once a second */
        assert(!wrote(2, 'synth:cutoff').length, 'the old turns landed when it answered: ' + str(writes));
        assert(drawn(0).text !== '--', 'it answered and the knob does not show it: ' + str(drawn(0)));
        touch(0); cc(71, 4); tick(3); release(0);
        assert(wrote(2, 'synth:cutoff').length, 'it answered and does not turn');
    });

    step(page + ': (None) under + Add target adds nothing and keeps the knob\'s targets', () => {
        const kept = str([own(chain('cutoff', { lo: 0.1 })), own(chain('reso', { travel: 'full' }))]);
        store()[3] = { v: null, legs: JSON.parse(kept) }; tick(12);
        openLegs(3);
        snd.soundSetLegRowForTest(snd.soundKnobLegRowsForTest().findIndex((r) => r.kind === 'add'));
        click(); tick(3);
        if (page === 'global') { jog(2 - snd.soundGmacScopeForTest().idx); click(); tick(3); }
        const ids = snd.soundKnobPickRowsForTest(); assert(ids[0] === '', 'no (None) row: ' + ids);
        jog(-snd.soundKnobTargetIdxForTest()); click(); tick(3);
        assert(str(store()[3] && store()[3].legs) === kept, 'the knob lost its targets: ' + str(store()[3]));
        assert(snd.soundKnobLegRowsForTest().length, 'not back on the knob\'s list');
        for (let i = 0; i < 4; i++) back();
        release(3);
    });

    step(page + ': pointing a target at another parameter keeps its range and its travel', () => {
        openLegs(3);
        snd.soundSetLegRowForTest(snd.soundKnobLegRowsForTest().findIndex((r) => r.kind === 'leg' && r.leg === 1));
        click(); tick(3);
        if (page === 'global') { click(); tick(3); }    /* its track, where the cursor opens */
        click(); tick(3);                               /* Synth, likewise */
        const pl = snd.soundKnobParamsForTest().map((p) => p.key), at = snd.soundKnobParamIdxForTest();
        assert(pl[at] === 'reso', 'the list does not open on the target\'s own parameter: ' + pl[at]);
        jog(pl.indexOf('cutoff') - at); click(); tick(3);
        const l = store()[3].legs[1];
        assert(l.key === 'cutoff' && l.travel === 'full' && l.lo === 0 && l.hi === 1, 'the target: ' + str(l));
        for (let i = 0; i < 4; i++) back();
        release(3);
    });

    step(page + ': Undo brings a cleared page back, but never over a target assigned since', () => {
        const clear = () => { cc(119, 127); click(); tick(2); cc(119, 0); assert(S.confirmMacroClear, 'no confirm'); jog(-1); tick(); click(); tick(3); };
        const undo = () => { cc(56, 127); cc(56, 0); tick(3); };
        clear(); assert(store().every((m) => !m), 'setup: not cleared: ' + str(store()));
        undo(); assert(store()[3] && store()[2], 'a plain Undo did not bring them back: ' + str(store()));
        clear();
        openLegs(5);
        if (page === 'global') { jog(2 - snd.soundGmacScopeForTest().idx); click(); tick(3); }
        const ids = snd.soundKnobPickRowsForTest(); jog(ids.indexOf('synth') - snd.soundKnobTargetIdxForTest()); click(); tick(3);
        click(); tick(3); for (let i = 0; i < 3; i++) back(); release(5);
        const now = str(store()); assert(store()[5], 'setup: nothing assigned');
        undo();
        assert(str(store()) === now, 'Undo threw the new target away: ' + str(store()));
        /* ...and Redo of a clear that was undone, likewise */
        clear(); undo(); assert(str(store()) === now, 'setup: not undone');
        openLegs(5); snd.soundSetLegRowForTest(1); click(); jog(5); click(); tick(3);
        for (let i = 0; i < 3; i++) back(); release(5);
        const ranged = str(store()); assert(ranged !== now, 'setup: the range did not move');
        cc(49, 127); undo(); cc(49, 0); tick(2);
        assert(str(store()) === ranged, 'Redo cleared a knob shaped since: ' + str(store()));
        for (let k = 0; k < 8; k++) store()[k] = null;
    });

    step(page + ': a snapshot recall moves a knob of two targets with them: the next turn goes on from there', () => {
        go();
        P['2|synth:cutoff'] = '0.8'; P['2|synth:reso'] = '0.8';
        store()[4] = { v: null, legs: [own(chain('cutoff')), own(chain('reso'))] }; S.macrosRev++; tick(40);
        touch(4); cc(75, 4); tick(3); release(4); tick(60);
        assert(store()[4].v > 0.75, 'setup: ' + str(store()[4]));
        P['2|synth:cutoff'] = '0.2'; P['2|synth:reso'] = '0.2'; S.macrosRev++;   /* what a recall does */
        touch(4); writes = []; cc(75, 2); tick(12); release(4);                 /* ...and a hand at once */
        const w = wrote(2, 'synth:cutoff').concat(wrote(2, 'synth:reso')).map((x) => parseFloat(x.val));
        assert(w.length && w.every((v) => v > 0.15 && v < 0.3), 'the turn went on from the old position: ' + str(writes));
        /* ...and a recall made while another page was up, found on the way back */
        tick(40); (page === 'track' ? onGlobal : () => onTrack(2))(); tick(10);
        P['2|synth:cutoff'] = '0.6'; P['2|synth:reso'] = '0.6'; S.macrosRev++; tick(10);
        const held = store()[4];
        if (page === 'track') { cc(50, 127); cc(50, 0); tick(3); S.trackMacros[2][4] = held; S.activeTrack = 2; S.sessionView = false; S.activeBank = C.BANK_MACROS; }
        else { S.sessionView = true; }
        for (let i = 0; i < 30 && snd.soundGlobalMacros() !== (page === 'global'); i++) tick();
        if (page === 'global' && !snd.soundGlobalMacros()) mapTap(MACROS_PAD);
        tick(2); touch(4); writes = []; cc(75, 2); tick(12); release(4);
        const w2 = wrote(2, 'synth:cutoff').concat(wrote(2, 'synth:reso')).map((x) => parseFloat(x.val));
        assert(w2.length && w2.every((v) => v > 0.55 && v < 0.7), 'opened after the recall, the turn went on from the old position: ' + str(writes));
        store()[4] = null; tick(4);
    });

    step(page + ': a first target whose parameter is gone does not stop the knob following its second', () => {
        P['2|synth:reso'] = '0.3';
        store()[4] = { v: null, legs: [own(chain('gone')), own(chain('reso'))] }; S.macrosRev++; tick(60);
        assert(Math.abs(store()[4].v - 0.3) < 0.02, 'setup: ' + str(store()[4]));
        P['2|synth:reso'] = '0.9'; tick(150);
        assert(Math.abs(store()[4].v - 0.9) < 0.02, 'the knob did not follow: ' + str(store()[4]));
        P['2|synth:reso'] = '0.2'; P['2|synth:cutoff'] = '0.5'; store()[4] = null; tick(4);
    });

    step(page + ': a project load under an open page: the knobs show the new sound', () => {
        store()[0] = { v: null, legs: [own(chain('cutoff'))] }; P['2|synth:cutoff'] = '0.5'; tick(40);
        assert(/50|0\.5/.test(drawn(0).text), 'setup: ' + str(drawn(0)));
        P['2|synth:chain_params'] = CP.replace('"Cutoff"', '"Bite"');
        S.macrosRev++; tick(12);
        assert(/BITE/i.test(drawn(0).name), 'still the old project\'s parameter: ' + str(drawn(0)));
        P['2|synth:chain_params'] = CP;
        S.macrosRev++; store()[0] = null; tick(4);
    });
}

step('the global sidecar: a Level loads; a CC above 127 and a SnapMorph do not; 16 targets at most; the page re-reads', () => {
    const rev = S.macrosRev;
    const lv = { kind: 'level', key: 'volume', lo: 0, hi: 1, track: 2 };
    const many = []; for (let i = 0; i < 20; i++) many.push(Object.assign({ track: 2 }, chain('cutoff')));
    const doc = { v: 9, gmac: [{ v: null, legs: [lv, { kind: 'midi', target: 'cc:200', lo: 0, hi: 1, track: 6 }, { kind: 'midi', target: 'cc:127', lo: 0, hi: 1, track: 6 }] },
                               { v: null, legs: many }, null, null, null, null, null, null] };
    const was = globalThis.host_read_file, wasE = globalThis.host_file_exists;
    globalThis.host_read_file = (p) => (/ui-state/.test(p) ? JSON.stringify(doc) : ''); globalThis.host_file_exists = (p) => /ui-state/.test(p);
    S.currentSetUuid = S.currentSetUuid || 'u';
    bridge.restoreUiSidecar(false);
    globalThis.host_read_file = was; globalThis.host_file_exists = wasE;
    const g = S.globalMacros;
    assert(g[0] && str(g[0].legs.map((l) => l.kind + ':' + (l.key || l.target))) === str(['level:volume', 'midi:cc:127']), 'K1: ' + str(g[0]));
    assert(g[1].legs.length === 16, 'K2: ' + g[1].legs.length);
    assert(S.macrosRev !== rev, 'an open page is not told');
    S.globalMacros[0] = S.globalMacros[1] = null;
});

step('at 16 targets + Add target goes; below, it is there', () => {
    onGlobal();
    const legs = []; for (let i = 0; i < 16; i++) legs.push(Object.assign({ track: 2 }, chain('cutoff')));
    S.globalMacros[0] = { v: null, legs }; tick(12); openLegs(0);
    assert(!snd.soundKnobLegRowsForTest().some((r) => r.kind === 'add'), 'a 17th is offered');
    S.globalMacros[0].legs.pop();
    assert(snd.soundKnobLegRowsForTest().some((r) => r.kind === 'add'), 'no + Add target at 15');
    for (let i = 0; i < 4; i++) back(); release(0); S.globalMacros[0] = null;
});

step('leaving a project: Session opens on its mixer again', () => {
    S.sessMacros = true; state.forgetProjectJs();
    assert(S.sessMacros === false, 'the next project would open on MACROS');
});

step('a Move track taking ANOTHER Move instrument asks about the effects it leaves; Yes clears them, No keeps all', () => {
    S.trackRoute[3] = 1; S.trackChannel[3] = 2;
    const fx = (o) => Object.assign({ kind: 'chain', comp: 'move_fx:2:fx1', key: 'cutoff', lo: 0, hi: 1 }, o);
    const set = () => {
        S.trackMacros[3] = new Array(8).fill(null);
        S.trackMacros[3][0] = { v: null, legs: [fx(), { kind: 'level', key: 'volume', lo: 0, hi: 1 }] };
        S.globalMacros[0] = { v: null, legs: [fx({ track: 3 })] };
        lanes('3 1 1 4 0:move_fx:2:fx1:cutoff 0 4 100\n3 1 1 4 0:move_fx:2:pan 0 4 100\n');
    };
    set();
    const none = snd.requestInstrChange(3, 2);
    assert(none !== true && S.confirmTypeChange && S.confirmTypeChange.macros === 2 && S.confirmTypeChange.lanes === 2
           && S.confirmTypeChange.typeName === 'MOVE 3', 'the question: ' + str(S.confirmTypeChange));
    tick(2); click(); tick(3);                          /* opens on No */
    assert(!S.confirmTypeChange && S.trackChannel[3] === 2 && S.trackMacros[3][0].legs.length === 2 && S.globalMacros[0], 'No changed something');
    snd.requestInstrChange(3, 2); jog(-1); tick(); sent = []; click(); tick(3);
    assert(S.trackChannel[3] === 3, 'not applied: ' + S.trackChannel[3]);
    assert(str(S.trackMacros[3][0].legs.map((l) => l.kind)) === str(['level']) && !S.globalMacros[0], 'left behind: ' + str([S.trackMacros[3][0], S.globalMacros[0]]));
    assert(of(/^t3_pa_clear_key$/).length === 2, 'the lanes: ' + str(sent));
    lanes(''); S.trackMacros[3][0] = null;
    assert(snd.requestInstrChange(3, 0) === true && !S.confirmTypeChange, 'asked with nothing to lose');
});

step('a chain preset that changes a module asks about what it strands; one that keeps it asks nothing', () => {
    onTrack(2);
    const set = () => { S.trackMacros[2] = new Array(8).fill(null);
        S.trackMacros[2][0] = { v: null, legs: [chain('cutoff'), chain('reso')] };
        S.globalMacros[0] = { v: null, legs: [Object.assign({ track: 2 }, chain('cutoff')), Object.assign({ track: 4 }, chain('cutoff'))] };
        lanes('2 3 1 4 2:synth:cutoff 0 4 100\n'); };
    set(); loaded = [];
    MODS = { synth: 'nusaw', midi_fx1: '', fx1: '', fx2: '', fx3: '', fx4: '' };
    M.morphEntriesForTest().set('2:5', {}); M.morphEntriesForTest().set('3:5', {});
    snd.soundQueueActionForTest({ t: 'patchload', index: 0 }); tick(3);
    assert(loaded.length === 1 && !S.confirmModuleChange, 'the same module asked: ' + str(S.confirmModuleChange));
    assert(!M.morphEntriesForTest().has('2:5') && M.morphEntriesForTest().has('3:5'), 'a SnapMorph on the track kept what it knew of the old chain');
    M.morphEntriesForTest().clear();
    set(); loaded = [];
    MODS = { synth: 'other', midi_fx1: '', fx1: '', fx2: '', fx3: '', fx4: '' };
    snd.soundQueueActionForTest({ t: 'patchload', index: 0 }); tick(3);
    const c = S.confirmModuleChange;
    /* K1's first target is the preset's own to set; its second and the global one are stranded */
    assert(!loaded.length && c && c.macros === 2 && c.lanes === 1, 'the question: ' + str([loaded, c]));
    click(); tick(3);                                   /* No */
    assert(!loaded.length && !S.confirmModuleChange && S.trackMacros[2][0].legs.length === 2, 'No did something');
    snd.soundQueueActionForTest({ t: 'patchload', index: 0 }); tick(3);
    sent = []; jog(-1); tick(); click(); tick(6);
    assert(loaded.length === 1, 'Yes did not load it: ' + loaded.length);
    assert(S.globalMacros[0].legs.length === 1 && S.globalMacros[0].legs[0].track === 4, 'the global target: ' + str(S.globalMacros[0]));
    assert(!(S.trackMacros[2][0] && S.trackMacros[2][0].legs.some((l) => l.key === 'reso')), 'the second target: ' + str(S.trackMacros[2][0]));
    assert(of(/^t2_pa_clear_key$/).length === 1, 'the lane: ' + str(sent));
    set(); loaded = []; MODS = null;
    snd.soundQueueActionForTest({ t: 'patchload', index: 0 }); tick(3);
    assert(!loaded.length && S.confirmModuleChange, 'a preset that cannot be read was loaded unasked');
    click(); tick(3);
});

step('no tick threw', () => { assert(!jsErr, jsErr); });
kit.setKitHudSink(null);
if (failed) { console.error('FAIL: macro knob rules'); process.exit(1); }
console.log('PASS: macro knob rules');
process.exit(0);
}
main().catch((e) => { console.error(e && e.stack ? e.stack : e); process.exit(1); });
