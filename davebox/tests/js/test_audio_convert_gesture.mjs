/* tests/js/test_audio_convert_gesture.mjs — picking Audio on a track that
 * plays an instrument OFFERS to resample its clips first (ui_audio_convert).
 *
 * Josh, 2026-10-26: "changing an instrument track to audio asks whether you
 * want to resample the clips there and loads the resulting clips in the
 * corresponding slots as audio clips" · "Instrument before effects." · "It
 * becomes a Loop-mode audio clip, and its notes are replaced".
 *
 *   - the question reaches the screen; Back cancels (nothing sent);
 *   - No: the plain conversion (no takes);
 *   - Yes: each clip with notes is recorded ALONE, one after another, before
 *     its FX (src 2) into the project's samples/; then the track converts and
 *     each clip, one per tick, wipes its notes and loads its take;
 *   - Back while recording cancels everything: the takes made are removed and
 *     nothing converts.
 */
let failed = 0;
function ok(label) { console.log(`  ok   — ${label}`); }
function bad(label, e) { console.error(`  FAIL — ${label}: ${e && e.stack ? e.stack : e}`); failed = 1; }
function step(label, fn) { try { fn(); ok(label); } catch (e) { bad(label, e); } }
function assert(c, m) { if (!c) throw new Error(m); }

const sets = [];
const DIR = '/data/UserData/daveboxSA/projects/x/dAVEBOx/samples';
const GET = { 't4_au_dir': DIR, 'resample_bars_t4_c0': '1', 'resample_bars_t4_c2': '2', 't4_pad_mode': '3', 'resample_err': '0' };
let SAMPLING = false;
globalThis.host_preview_play = () => {}; globalThis.host_preview_stop = () => {};
globalThis.host_ui_publish = () => false;   /* the Screen view: nobody watching */
globalThis.host_system_cmd = () => 0; globalThis.host_read_file = () => '';
globalThis.host_file_exists = () => false;
globalThis.host_ensure_dir = () => true; globalThis.host_remove_dir = () => true;
let swallowed = null;
globalThis.host_write_file = (path, body) => {
    if (String(path).indexOf('jserr') >= 0 && swallowed === null) swallowed = String(body).slice(0, 900);
    return true;
};
globalThis.host_module_set_param = (k, v) => { sets.push([String(k), String(v)]); };
globalThis.host_module_get_param = (k) => (GET[k] !== undefined ? GET[k] : '');
globalThis.host_module_get_params = () => '';
globalThis.host_sampler_is_recording = () => SAMPLING;
globalThis.shadow_get_param = (slot, key) => (slot === 4 && /synth/.test(key) ? 'braids' : '');
globalThis.shadow_set_param = () => 1;
globalThis.shadow_save_state_now = () => 1;
globalThis.host_vol_block = () => {}; globalThis.host_edit_cc_block = () => {};
const FB = new Uint8Array(128 * 64);
const _px = (x, y, c) => { x |= 0; y |= 0; if (x >= 0 && x < 128 && y >= 0 && y < 64) FB[y * 128 + x] = c ? 1 : 0; };
globalThis.clear_screen = () => { FB.fill(0); };
globalThis.print = (x, y, str) => { for (let i = 0; i < String(str).length; i++) _px((x | 0) + i * 6, (y | 0) + 3, 1); };
globalThis.fill_rect = (x, y, w, h, c) => { for (let j = 0; j < (h | 0); j++) for (let i = 0; i < (w | 0); i++) _px((x | 0) + i, (y | 0) + j, c); };
globalThis.draw_rect = () => {}; globalThis.stipple_rect = () => {}; globalThis.draw_line = () => {};
globalThis.text_width = (t) => Math.max(0, String(t).length * 6 - 1);
globalThis.set_pixel = _px;
globalThis.move_midi_internal_send = () => true;
globalThis.move_midi_external_send = () => {}; globalThis.set_led = () => {};
globalThis.host_ext_midi_remap_clear = () => {}; globalThis.host_ext_midi_remap_set = () => {};
globalThis.host_ext_midi_remap_enable = () => {};
globalThis.move_midi_inject_to_move = () => {};

async function main() {
await import('../../ui/ui.js');
const { S } = await import('../../ui/ui_state.mjs');
const C = await import('../../ui/ui_constants.mjs');
const HC = await import('/data/UserData/schwung/shared/constants.mjs');
const D = await import('../../ui/ui_dialogs.mjs');
const render = await import('../../ui/ui_render.mjs');

S.ledInitComplete = true; S.stateLoading = false; S.bootSplashMs = 0;
S.awaitingProjectSelect = false; S.sessionView = false;
for (let i = 0; i < 8; i++) { S.trackRoute[i] = 0; S.trackChannel[i] = 1; S.trackPadMode[i] = 0; }
S.bankParams = Array.from({ length: 8 }, () => Array.from({ length: C.BANKS.length }, () => new Array(8).fill(0)));
S.tickCount = 1000; S.pendingDspSync = 0; S.pendingSetLoad = false; S.playing = false;
S.activeTrack = 4; S.activeBank = 0; S.touchHoldMs = 0; S.currentSetName = 'My Song'; S.bpmMirror = 120;
S.clipNonEmpty[4][0] = true; S.clipNonEmpty[4][2] = true;

const cc    = (d1, d2) => globalThis.onMidiMessageInternal(new Uint8Array([0xB0, d1, d2]));
const ticks = (n) => {
    for (let i = 0; i < n; i++) { S.tickCount++; globalThis.tick(); }
    assert(swallowed === null, 'the tick threw: ' + swallowed);
};
const queued = (k) => S.pendingDefaultSetParams.filter((e) => e.key === k).map((e) => String(e.val));
const sent = (k) => sets.filter((x) => x[0] === k).map((x) => x[1]).concat(queued(k));
const click = () => { cc(3, 127); cc(3, 0); };
const jog   = (d) => cc(14, d > 0 ? d : 128 + d);
const frame = (draw) => { globalThis.clear_screen(); draw(); return FB.slice(); };
const inked = (f) => f.some((v) => v);
const reset = () => { sets.length = 0; S.pendingDefaultSetParams.length = 0; };
const os = await import('os');
const P0 = DIR + '/My Song 5A 1bar 120bpm.wav', P2 = DIR + '/My Song 5C 2bar 120bpm.wav';

step('⭐⭐ picking Audio on an instrument track with clips ASKS, on screen; Back cancels', () => {
    reset();
    D.requestTrackModeChange(4, 3);
    assert(S.confirmConvertToDrum && S.confirmConvertAudio === 'resample', 'no resample question');
    const f = frame(() => render.drawUI());
    const own = frame(() => D.drawConvertToDrumConfirm());
    assert(inked(own) && f.every((v, i) => v === own[i]), 'the question is not what the screen shows');
    cc(HC.MoveBack, 127); cc(HC.MoveBack, 0);
    ticks(2);
    assert(!S.confirmConvertToDrum && !S.confirmConvertAudio, 'Back did not close it');
    assert(sent('t4_convert_to_audio').length === 0 && sent('resample_clip').length === 0, 'Back converted / recorded');
});

step('⭐ an instrument-less track is not asked to resample (nothing to record) — only warned (Q2)', () => {
    S.clipNonEmpty[3][0] = true;
    D.requestTrackModeChange(3, 3);
    assert(S.confirmConvertAudio !== 'resample', 'a track with no instrument was offered a resample');
    assert(S.confirmConvertToDrum && S.confirmConvertAudio === 'audio', 'its notes-are-cleared confirm is gone');
    D.closeConvertConfirm(); S.clipNonEmpty[3][0] = false;
});

step('⭐⭐ Yes: clip A recorded alone, before its FX, into the project', () => {
    reset();
    D.requestTrackModeChange(4, 3);
    assert(S.confirmConvertToDrumSel === 0, 'the question does not open on Yes');
    click();
    ticks(2);
    assert(S.auConvert && S.auConvert.list.length === 2, 'takes: ' + JSON.stringify(S.auConvert));
    assert(S.resampleTake && S.resampleTake.convert, 'the surface is not held');
    assert(sent('resample_clip').join() === '4 0 1 0 0 2 |' + P0, 'first take: ' + sent('resample_clip'));
});

step('⭐⭐ ...then clip C, then the conversion, then each clip takes its recording', () => {
    S.resampleState = 1; ticks(1);
    S.resampleState = 3; S.resampleFrames = 88200; S.resampleDone = 1000; ticks(3);
    /* the notice is the conversion's own, never the plain resample's (on the
     * device it read "undefined, bar NaN/undefined") */
    assert(S.actionPopupLines[0] === 'TO AUDIO 1/2' && S.actionPopupLines[1] === '5A, bar 1/1',
           'the notice: ' + JSON.stringify(S.actionPopupLines));
    S.resampleState = 4; SAMPLING = true; ticks(1);
    assert(S.resampleTake && S.resampleTake.convert, 'the plain resample tick ended the conversion\'s take');
    assert(sent('transport').indexOf('stop') >= 0, 'no stop at the end of the take');
    globalThis.__stubStat = { [P0]: { mode: 0o100644, size: 9 } };
    SAMPLING = false; ticks(1);
    assert(sent('resample_clear').length >= 1 && S.auConvert.i === 1, 'did not move on');
    reset();
    S.resampleState = 0; ticks(1);
    assert(sent('resample_clip').join() === '4 2 2 0 0 2 |' + P2, 'second take: ' + sent('resample_clip'));
    S.resampleState = 3; ticks(1);
    S.resampleState = 4; globalThis.__stubStat[P2] = { mode: 0o100644, size: 9 }; ticks(2);
    assert(!S.auConvert && !S.resampleTake, 'the takes did not end');
    ticks(8);
    assert(sent('t4_convert_to_audio').length === 1, 'not converted');
    assert(sets.findIndex((x) => x[0] === 't4_convert_to_audio') < sets.findIndex((x) => x[0] === 't4_au_pick_join'),
           'a take was loaded before the conversion');
    assert(sent('t4_au_pick_join').join() === '0|' + P0 + ',2|' + P2 && !sent('t4_au_pick').length && !sent('t4_au_undo').length,
           'a conversion\'s picks took an undo step: ' + sent('t4_au_pick'));
    globalThis.__stubStat = null;
});

step('⭐⭐ Back while recording cancels everything: takes removed, nothing converts', () => {
    S.trackPadMode[4] = 0; GET['t4_pad_mode'] = '0'; S.resampleState = 0;
    reset();
    D.requestTrackModeChange(4, 3);
    click();
    ticks(2);
    assert(S.auConvert, 'did not start');
    S.resampleState = 3; ticks(1);
    cc(HC.MoveBack, 127); cc(HC.MoveBack, 0);
    assert(sent('transport').indexOf('stop') >= 0, 'Back did not stop the take');
    const removed = [];
    globalThis.__stubStdWritten = { [P0]: 'x' };
    S.resampleState = 5; ticks(2);
    assert(!S.auConvert && !S.resampleTake, 'the conversion did not end');
    assert(!(P0 in globalThis.__stubStdWritten), 'the take was not removed');
    reset(); ticks(4);
    assert(sent('t4_convert_to_audio').length === 0, 'it converted anyway');
});

step('⭐ Back BETWEEN two takes cancels too', () => {
    S.trackPadMode[4] = 0; GET['t4_pad_mode'] = '0'; S.resampleState = 0;
    reset(); D.requestTrackModeChange(4, 3); click(); ticks(2);
    S.resampleState = 3; ticks(1);
    globalThis.__stubStdWritten = { [P0]: 'x' }; globalThis.__stubStat = { [P0]: { mode: 0o100644, size: 9 } };
    S.resampleState = 4; ticks(2);
    assert(S.auConvert && S.auConvert.i === 1 && S.auConvert.phase === 'send', 'not between the takes');
    cc(HC.MoveBack, 127); cc(HC.MoveBack, 0); reset();
    S.resampleState = 0; ticks(6);
    assert(!S.auConvert && !S.resampleTake, 'still converting');
    assert(!sent('resample_clip').length && !sent('t4_convert_to_audio').length, 'it went on: ' + JSON.stringify(sets));
    assert(!(P0 in globalThis.__stubStdWritten), 'the first take was not removed');
    globalThis.__stubStat = null; reset();
});

/* ---- A TAKE THAT RECORDED SILENT ---- */
const { nowMs } = await import('../../ui/ui_clock.mjs');
/* a 44-byte header that is not silence, then `frames` of nothing, `at` sounding */
const wav = (frames, at, v) => { const b = new Uint8Array(44 + frames * 4).fill(82, 0, 44);
    if (at !== undefined) new DataView(b.buffer).setInt16(44 + at * 4, v === undefined ? 900 : v, true); return b; };
const SILENT = wav(88200);
const begin = () => {
    S.clockFollowTicks = true;                                  /* the wait is on the ticks' clock */
    S.trackPadMode[4] = 0; GET['t4_pad_mode'] = '0'; S.resampleState = 0; S.auConvert = null; S.resampleTake = null; S.auApply = null;
    globalThis.__stubStdWritten = {}; globalThis.__stubStdBinFiles = {}; globalThis.__stubStat = null;
    reset(); D.requestTrackModeChange(4, 3); click(); ticks(2);
};
/* the engine's half of one take: it leaves `bytes` in the file */
let doneAt = 0;                                       /* when the last take ended */
const takeOf = (bytes) => {
    const p = S.auConvert.list[S.auConvert.i].path;
    S.resampleState = 3; ticks(1);
    globalThis.__stubStdWritten[p] = bytes; globalThis.__stubStdBinFiles[p] = bytes;
    S.tickCount += 400; doneAt = nowMs();              /* it took four seconds */
    S.resampleState = 4; ticks(1); S.resampleState = 0; ticks(8);
};
/* the wait before a silent take is recorded again: 5 s from its end */
const wait = () => {
    const n = sent('resample_clip').length, t0 = doneAt, until = (ms) => { while (nowMs() - t0 < ms - 25) S.tickCount += 2; ticks(2); };    /* (by twos, as ticks() goes: the polls count on it) */
    until(4900); assert(sent('resample_clip').length === n, 'it did not wait');
    until(5300); assert(sent('resample_clip').length === n + 1, 'it did not record again');
};
const ended = () => { S.clockFollowTicks = false; S.resampleState = 0; globalThis.__stubStdWritten = null; globalThis.__stubStdBinFiles = null; reset(); };

step('⭐⭐⭐ a silent take is recorded again after a wait, with a warm-up pass, and then the conversion goes on', () => {
    begin(); takeOf(SILENT);
    assert(S.auConvert && S.auConvert.i === 0, 'it moved on from a silent take');
    assert(!(P0 in globalThis.__stubStdWritten), 'the silent file is still there for the next take to be mistaken for');
    assert(/silent, again/.test(S.actionPopupLines.join(' ')), 'said: ' + S.actionPopupLines);
    wait();
    assert(sent('resample_clip').length === 2 && sent('resample_clip')[1] === '4 0 1 1 0 2 |' + P0, 'takes: ' + sent('resample_clip'));
    takeOf(wav(88200, 88199));                             /* sounds on its very last frame */
    assert(S.auConvert && S.auConvert.i === 1, 'the second take was not taken');
    assert(/^4 2 2 0 /.test(sent('resample_clip')[2]), 'the next clip warms up too: ' + sent('resample_clip')[2]);
    takeOf(wav(200, 0)); ticks(6);
    assert(!S.auConvert && sent('t4_convert_to_audio').length === 1, 'not converted');
    ended();
});

step('⭐⭐⭐ silent three times: the track is left as it was, and the clip is named', () => {
    begin(); takeOf(wav(200, 0)); takeOf(SILENT); wait(); takeOf(SILENT); wait(); takeOf(SILENT); ticks(6);
    assert(!S.auConvert && !S.resampleTake, 'still held');
    assert(!sent('t4_convert_to_audio').length && sent('resample_clip').length === 4, 'it converted, or went on');
    const said = S.actionPopupLines.join(' ');
    assert(/NOT CONVERTED/.test(said) && /5C records silent/.test(said), 'said: ' + said);
    assert(!Object.keys(globalThis.__stubStdWritten).length, 'takes left behind: ' + Object.keys(globalThis.__stubStdWritten));
    ended();
});

step('⭐⭐ quiet is not silent; dither is; a file that cannot be read counts as sounding', () => {
    begin(); takeOf(wav(88200, 50000, -9)); assert(S.auConvert.i === 1, 'a quiet take was refused'); ended();
    begin(); takeOf(wav(88200, 50000, 8)); assert(S.auConvert.i === 0, 'a take of nothing but dither passed'); ended();
    begin(); const p = S.auConvert.list[0].path; S.resampleState = 3; ticks(1); globalThis.__stubStdWritten[p] = SILENT;
    S.resampleState = 4; ticks(1); S.resampleState = 0; ticks(4); assert(S.auConvert.i === 1, 'an unreadable take was refused'); ended();
});

step('⭐⭐ the third take can be the good one; Back during the wait cancels', () => {
    begin(); takeOf(SILENT); wait(); takeOf(SILENT); wait(); takeOf(wav(200, 0));
    assert(S.auConvert && S.auConvert.i === 1, 'the third take was not taken');
    takeOf(SILENT); ticks(20); const n = sent('resample_clip').length;
    cc(HC.MoveBack, 127); cc(HC.MoveBack, 0); ticks(3);
    assert(!S.auConvert && !S.resampleTake && sent('resample_clip').length === n, 'not cancelled');
    assert(!sent('t4_convert_to_audio').length && !Object.keys(globalThis.__stubStdWritten).length, 'converted, or takes left'); ended();
});

step('⭐ Back while a take is read back cancels', () => {
    begin(); const p = S.auConvert.list[0].path; S.resampleState = 3; ticks(1);
    globalThis.__stubStdWritten[p] = SILENT; globalThis.__stubStdBinFiles[p] = SILENT;
    S.resampleState = 4; ticks(2);
    assert(S.auConvert && S.auConvert.phase === 'check', 'not reading: ' + (S.auConvert && S.auConvert.phase));
    cc(HC.MoveBack, 127); cc(HC.MoveBack, 0); S.resampleState = 0; ticks(3);
    assert(!S.auConvert && !S.resampleTake && !(p in globalThis.__stubStdWritten), 'not cancelled');
    assert(!sent('t4_convert_to_audio').length, 'converted'); ended();
});

/* ---- FREEZE TRACK (Josh, 2026-10-30: "freeze track (convert track to
 * resampled audio)" · "freeze track should have pre or post effect option.
 * pre leaves the track insert effects in place after. post mutes the them
 * after" · "freeze track lives on track config") ---- */
const snd = await import('../../ui/ui_sound.mjs');
const ENG = {};                                    /* slot 4's FX: fx1 and fx3 loaded */
let NOSYNTH = false;                               /* an Audio track's slot holds no instrument */
globalThis.shadow_get_param = (slot, key) => {
    if (slot === 4 && /synth/.test(key)) return NOSYNTH ? '' : 'braids';
    if (slot === 4 && /^fx[13]:module$|^fx[13]_module$/.test(key)) return 'cloudseed';
    return ENG[slot + ' ' + key] !== undefined ? ENG[slot + ' ' + key] : '';
};
const shadowSets = [];
globalThis.shadow_set_param = (slot, key, val) => { shadowSets.push([slot, String(key), String(val)]); ENG[slot + ' ' + key] = String(val); return 1; };
const sndCC = (d1, d2) => snd.soundOnCC(d1, d2, (v) => (v < 64 ? v : v - 128));
/* TRACK CONFIG's Freeze track row, clicked */
function freezeRow(t) {
    snd.soundExit();
    S.activeTrack = t;
    snd.soundEnter(t, t);
    for (let i = 0; i < 3; i++) snd.soundTick();
    snd.soundShowMenu();
    for (let i = 0; i < 2; i++) snd.soundTick();
    let found = false;
    for (let guard = 0; guard < 60 && !found; guard++) {
        const row = snd.soundPickRowSpecForTest();
        if (row && row.key === 'freeze') { found = true; break; }
        const st = snd.soundPickStateForTest().row;
        sndCC(14, 1); snd.soundTick();
        if (snd.soundPickStateForTest().row === st) break;
    }
    assert(found, 'no Flatten track row on track ' + (t + 1) + "'s TRACK CONFIG");
    assert(sndCC(3, 127), 'the click was not the menu\'s'); sndCC(3, 0);
}
/* Flatten's options open on Flatten: Effects · Warm-up · Flatten, for every
 * instrument (a Move instrument's effects are its Move FX bus's). `post`:
 * Effects to Post first. */
const RS = await import('../../ui/ui_resample.mjs');
const await_au = await import('../../ui/ui_audio.mjs');
const answer = (post) => { if (post) { jog(-1); jog(-1); click(); jog(1); jog(1); } click(); };
const cancelTakes = () => {
    S.resampleState = 3; ticks(1);
    cc(HC.MoveBack, 127); cc(HC.MoveBack, 0);
    S.resampleState = 5; ticks(2);
    S.resampleState = 0; reset(); ticks(2);
};

step('⭐⭐ TRACK CONFIG › Flatten track opens its options — Effects Pre, Warm-up Off, Flatten — on screen; Back changes nothing', () => {
    S.trackPadMode[4] = 0; GET['t4_pad_mode'] = '0'; S.resampleState = 0;
    S.actionPopupLines = []; S.actionPopupEndTick = 0;    /* the last step's notice, not this screen's */
    reset();
    freezeRow(4);
    const r = S.confirmResample;
    assert(r && r.flatten && r.track === 4 && !r.post && !r.warm && r.sel === 2, 'no Flatten options: ' + JSON.stringify(r));
    const f = frame(() => render.drawUI());
    const own = frame(() => RS.drawResampleOptions());
    assert(inked(own) && f.every((v, i) => v === own[i]), 'the options are not what the screen shows');
    cc(HC.MoveBack, 127); cc(HC.MoveBack, 0);
    ticks(3);
    assert(!S.confirmResample && !S.auConvert, 'Back did not close them');
    assert(sent('resample_clip').length === 0, 'Back recorded');
});

step('⭐⭐ Pre (the default): every clip before its FX; the FX are left on', () => {
    reset();
    freezeRow(4);
    answer(false);
    ticks(2);
    assert(S.auConvert && S.auConvert.list.length === 2 && !S.auConvert.bypass, 'takes: ' + JSON.stringify(S.auConvert));
    assert(sent('resample_clip').join() === '4 0 1 0 0 2 |' + P0, 'Pre take: ' + sent('resample_clip'));
    cancelTakes();
});

step('⭐⭐ Warm-up (Josh, 2026-10-30: "Freeze track needs warm up option"): turned On, each take plays its clip once first', () => {
    reset();
    freezeRow(4);
    jog(-1); click();                                 /* Warm-up On */
    assert(S.confirmResample.warm, 'Warm-up did not turn On');
    jog(1); click();                                  /* Flatten */
    ticks(2);
    assert(sent('resample_clip').join() === '4 0 1 1 0 2 |' + P0, 'the take is not warmed up: ' + sent('resample_clip'));
    cancelTakes();
});

step('⭐⭐ Post: every clip through its FX (Dry); once converted, the loaded inserts are bypassed — kept, not removed', () => {
    reset();
    freezeRow(4);
    answer(true);
    ticks(2);
    assert(sent('resample_clip').join() === '4 0 1 0 0 3 |' + P0, 'Post take (after its FX, at unity): ' + sent('resample_clip'));
    globalThis.__stubStat = { [P0]: { mode: 0o100644, size: 9 }, [P2]: { mode: 0o100644, size: 9 } };
    S.resampleState = 3; ticks(1); S.resampleState = 4; ticks(2);
    S.resampleState = 0; ticks(1); S.resampleState = 3; ticks(1); S.resampleState = 4; ticks(2);
    S.resampleState = 0;
    assert(!S.auConvert, 'the takes did not end');
    shadowSets.length = 0;
    ticks(10);
    assert(sent('t4_au_pick_join').length === 2, 'picks: ' + sent('t4_au_pick_join'));
    const byp = shadowSets.filter((x) => x[0] === 4 && /bypassed/.test(x[1]) && x[2] === '1').map((x) => x[1]).sort();
    assert(byp.join() === 'fx1:bypassed,fx3:bypassed', 'bypassed: ' + JSON.stringify(shadowSets.filter((x) => /bypass/.test(x[1]))));
    /* TRACK CONFIG, still open where Freeze was asked for, shows them bypassed
     * (on the device it went on showing them playing until reopened) */
    for (let i = 0; i < 6; i++) snd.soundTick();
    const st = snd.soundPickStateForTest();
    const fx1 = st.comps.indexOf('fx1');
    assert(fx1 >= 0 && st.bypassed[fx1] === 1, 'TRACK CONFIG does not show FX 1 bypassed: ' + JSON.stringify(st.bypassed));
    globalThis.__stubStat = null;
    S.trackPadMode[4] = 0; GET['t4_pad_mode'] = '0';
});

step('⭐⭐ an Audio track freezes IN PLACE (Josh, 2026-10-30: "audio tracks ought to be able to be frozen (essentially resampling every clip in place) just like the otehrs"): every clip with a sample re-recorded; each resets, then picks its take; nothing converts; Post bypasses', () => {
    S.trackPadMode[4] = 3; GET['t4_pad_mode'] = '3'; S.resampleState = 0; NOSYNTH = true;
    S.clipNonEmpty[4][0] = false; S.clipNonEmpty[4][2] = false;          /* Loop clips: no steps */
    S.auInfo[4][0] = Object.assign({}, S.auInfo[4][0] || {}, { state: 2, name: 'loop a.wav' });
    S.auInfo[4][2] = Object.assign({}, S.auInfo[4][2] || {}, { state: 2, name: 'loop c.wav' });
    reset();
    freezeRow(4);
    assert(S.confirmResample && S.confirmResample.flatten && S.confirmResample.sel === 2, 'an Audio track has no Pre / Post');
    answer(true);
    ticks(2);
    assert(S.auConvert && S.auConvert.inPlace && S.auConvert.list.length === 2, 'takes: ' + JSON.stringify(S.auConvert));
    assert(sent('resample_clip').join() === '4 0 1 0 0 3 |' + P0, 'Post take (after its FX, at unity): ' + sent('resample_clip'));
    S.resampleState = 3; S.resampleFrames = 88200; S.resampleDone = 100; ticks(2);
    assert(S.actionPopupLines[0] === 'FLATTEN 1/2', 'notice: ' + JSON.stringify(S.actionPopupLines));
    globalThis.__stubStdBinFiles = { [P0]: SILENT, [P2]: SILENT };       /* a sample may be silent: it is taken */
    globalThis.__stubStat = { [P0]: { mode: 0o100644, size: 9 }, [P2]: { mode: 0o100644, size: 9 } };
    S.resampleState = 4; ticks(2);
    S.resampleState = 0; ticks(1); S.resampleState = 3; ticks(1); S.resampleState = 4; ticks(2);
    S.resampleState = 0;
    assert(!S.auConvert, 'the takes did not end');
    globalThis.__stubStdBinFiles = null;
    shadowSets.length = 0;
    ticks(16);
    globalThis.__stubStat = null;
    /* one undo step over both clips, taken first; each reset and pick joins it */
    const order = sets.map((x) => x[0]).filter((k) => /^t4_(c[02]_hard_reset|au_pick|au_pick_join|au_undo)$/.test(k));
    assert(order.join() === 't4_au_undo,t4_c0_hard_reset,t4_au_pick_join,t4_c2_hard_reset,t4_au_pick_join', 'order: ' + order.join());
    assert(sent('t4_au_undo').join() === '0 2', 'undo step: ' + sent('t4_au_undo'));
    assert(sent('t4_c0_hard_reset').concat(sent('t4_c2_hard_reset')).join() === 'j,j', 'a reset took its own undo step');
    assert(sent('t4_au_pick_join').join() === '0|' + P0 + ',2|' + P2, 'picks: ' + sent('t4_au_pick_join'));
    assert(S.undoAvailable, 'Undo is not available after Flatten');
    /* the takes land: the clip that is NOT current is re-read too, so Session
     * View sees it (found by review: only the current clip was re-read) */
    S.trackActiveClip[4] = 0;
    const INFO_TAKE = (n) => '2 0 0 16 1 16 0 88200 0 0 88200 44100 2 0 0 0 16 0 0 88200 1200 4 50 0 0 0|' + n;
    GET['t4_au_info_0'] = INFO_TAKE('My Song 5A 1bar 120bpm.wav');
    GET['t4_au_info_2'] = INFO_TAKE('My Song 5C 2bar 120bpm.wav');
    /* the engine sets a landed Loop clip to the take's bars (au_clip_set_bars):
     * the reset left the screen at 1 bar, so the length is read back (Josh,
     * 2026-11-02: "holding loop indicates that it's only one bar and the wave
     * indicator on track overview only shows first bar") */
    assert(S.clipLength[4][2] === 16, 'rig: the reset did not leave clip C at 1 bar: ' + S.clipLength[4][2]);
    GET['t4_c0_length'] = '16'; GET['t4_c0_tps'] = '24';
    GET['t4_c2_length'] = '32'; GET['t4_c2_tps'] = '24';
    ticks(40);
    const AU = await_au;
    assert(AU.auInfo(4, 2).state === 2 && AU.auInfo(4, 2).name === 'My Song 5C 2bar 120bpm.wav' && S.clipNonEmpty[4][2],
           'the non-current clip still reads as loading / empty: ' + JSON.stringify(AU.auInfo(4, 2)));
    assert(S.clipLength[4][2] === 32 && S.clipLength[4][0] === 16,
           'a landed take\'s length was not read back: C ' + S.clipLength[4][2] + ', A ' + S.clipLength[4][0]);
    delete GET['t4_au_info_0']; delete GET['t4_au_info_2'];
    delete GET['t4_c0_length']; delete GET['t4_c0_tps']; delete GET['t4_c2_length']; delete GET['t4_c2_tps'];
    assert(sent('t4_convert_to_audio').length === 0, 'an Audio track was converted');
    assert(shadowSets.some((x) => x[0] === 4 && x[1] === 'fx1:bypassed' && x[2] === '1'), 'Post did not bypass');
    S.trackPadMode[4] = 0; GET['t4_pad_mode'] = '0'; NOSYNTH = false;
    S.clipNonEmpty[4][0] = true; S.clipNonEmpty[4][2] = true;
});

step('⭐⭐ a MIDI track that follows another freezes THAT instrument (Pre: before its FX)', () => {
    S.trackRoute[5] = 2; S.trackMidiTo[5] = 5; S.clipNonEmpty[5][0] = true;
    GET['t5_au_dir'] = DIR; GET['resample_bars_t5_c0'] = '1';
    reset();
    freezeRow(5);
    answer(false);
    ticks(2);
    assert(sent('resample_clip').join() === '5 0 1 0 0 2 |' + DIR + '/My Song 6A 1bar 120bpm.wav',
           'follower take: ' + sent('resample_clip'));
    cancelTakes();
});

step('⭐⭐ a Move instrument has Effects too (Josh, 2026-11-02: "move instruments feed track buses with schwung effects"): Pre = its track before the Move FX bus, Post = after it at unity; Warm-up starts On', () => {
    S.trackRoute[5] = 1; S.trackMidiTo[5] = 0;
    S.actionPopupLines = []; S.actionPopupEndTick = 0;    /* the last step's notice, not this screen's */
    reset();
    freezeRow(5);
    const r = S.confirmResample;
    assert(r && r.flatten && r.warm && r.sel === 2 && !r.post, 'a Move track\'s options: ' + JSON.stringify(r));
    const f = frame(() => render.drawUI());
    const own = frame(() => RS.drawResampleOptions());
    assert(inked(own) && f.every((v, i) => v === own[i]), 'the options are not what the screen shows');
    answer(false);
    ticks(2);
    assert(sent('resample_clip').join() === '5 0 1 1 0 2 |' + DIR + '/My Song 6A 1bar 120bpm.wav',
           'Pre take: ' + sent('resample_clip'));
    cancelTakes();
    freezeRow(5);
    answer(true);
    ticks(2);
    assert(sent('resample_clip').join() === '5 0 1 1 0 3 |' + DIR + '/My Song 6A 1bar 120bpm.wav',
           'Post take: ' + sent('resample_clip'));
    cancelTakes();
});

step('⭐ ...and so does a MIDI track that follows a Move instrument (that instrument, warmed up)', () => {
    S.trackRoute[6] = 1; S.trackRoute[5] = 2; S.trackMidiTo[5] = 7;
    reset();
    freezeRow(5);
    assert(S.confirmResample && S.confirmResample.flatten && S.confirmResample.warm, 'a follower of a Move track: ' + JSON.stringify(S.confirmResample));
    click();
    ticks(2);
    assert(sent('resample_clip').join() === '5 0 1 1 0 2 |' + DIR + '/My Song 6A 1bar 120bpm.wav',
           'take: ' + sent('resample_clip'));
    cancelTakes();
    S.trackRoute[6] = 0;
});

step('⭐ external MIDI, an empty instrument slot, a muted track, playing: no question, a notice', () => {
    S.trackRoute[5] = 2; S.trackMidiTo[5] = 0;
    reset(); freezeRow(5);
    assert(!S.confirmResample && S.actionPopupLines[0] === 'NOTHING TO FLATTEN' && /MIDI out/.test(S.actionPopupLines[1]),
           'external: ' + JSON.stringify(S.actionPopupLines));
    S.trackRoute[5] = 0;                       /* slot 5 holds no synth in this rig */
    reset(); freezeRow(5);
    assert(!S.confirmResample && /no instrument/.test(S.actionPopupLines[1]), 'empty slot: ' + JSON.stringify(S.actionPopupLines));
    S.trackMuted[4] = true;
    reset(); freezeRow(4);
    assert(!S.confirmResample && /muted/.test(S.actionPopupLines[1]), 'muted: ' + JSON.stringify(S.actionPopupLines));
    S.trackMuted[4] = false;
    S.playing = true;
    reset(); freezeRow(4);
    assert(!S.confirmResample && S.actionPopupLines[0] === 'STOP TO FLATTEN', 'playing: ' + JSON.stringify(S.actionPopupLines));
    S.playing = false;
    snd.soundExit();
});

if (failed) { console.error('FAIL: test_audio_convert_gesture'); process.exit(1); }
console.log('PASS: test_audio_convert_gesture');
}
main().catch((e) => { console.error(e); process.exit(1); });
