/* tests/js/test_song_audio_rec_ui.mjs — Rec on an Audio track in the region
 * clip editor (ui_audio_rec), through the real Rec press and the real tick:
 *   - a unique region's own copy: the take is armed on the hidden clip, its
 *     file named for the region, then MIDI's count-in; its file written, the
 *     engine is asked once and RECORDED is said only when the clip is in, not
 *     on an older answer; one undo unit;
 *   - the region changed or the file did not load: said, the file removed;
 *   - playing: no count-in, and nothing launched (the take waits for the
 *     region, the track stays on the song);
 *   - an empty copy's pads count the region's bars, whatever Length says;
 *   - a linked region's clip lands as a Session clip does;
 *   - the engine's refusals: a card, nothing armed;
 *   - Back with a take waiting leaves it to the engine, which ends it. */
import { rig, bootSong, step, assert, finish, JOG, BACK } from './_song_rig.mjs';

const REC = 86;
async function main() {
const r = await bootSong();
const { S, cc, tick, chord, stepDown, stepUp, menuTo } = r;
const C = await import('../../ui/ui_constants.mjs');
const AR = await import('../../ui/ui_audio_rec.mjs');
const BR = await import('../../ui/ui_dsp_bridge.mjs');
let rev = 1, seq = 6;
const digest = () => { rig.dsp.song_digest = [rev, 96, 0, 0, 0, 0, 0, 0, 1].join(' ') + '|'; };
const HID = C.CLIP_HID0, N = -1, T = 4;
const regions = (l) => { rig.dsp.song_sr = l.length + '|' + l.map((w) => w.slice(0, 5).join(':') + ':' + w[5].join('.') + ';').join(''); };
const engineClip = (t, c) => {
    rig.dsp['t' + t + '_active_clip'] = String(c);
    const v = new Array(65).fill('0');
    v[0] = S.playing ? '1' : '0';
    for (let i = 0; i < 8; i++) v[9 + i] = String(i === t ? c : 0);
    for (let i = 17; i < 25; i++) v[i] = '-1';
    rig.dsp.state_snapshot = v.join(' ');
};
const click = () => { cc(JOG, 127); cc(JOG, 0); tick(); };
const tap = (c) => { cc(c, 127); cc(c, 0); tick(); };
const popup = () => (S.actionPopupLines || []).join('|');
const written = (k) => rig.writes.filter((x) => x[0] === k).map((x) => x[1]);
const order = (k) => rig.writes.findIndex((x) => x[0] === k);
const wait = () => tick(12);                        /* (the take is asked for every 60 ms, and a tick is ~10) */
const DIR = '/proj/My Song/samples', FILE = DIR + '/My Song 5 U1 rec 120bpm.wav';
globalThis.host_speaker_active = () => false; globalThis.host_line_in_connected = () => true;
let SAMPLING = false;
globalThis.host_sampler_is_recording = () => SAMPLING;
S.clockFollowTicks = true; S.currentSetName = 'My Song'; S.currentSetUuid = 'u'; S.bpmMirror = 120;
globalThis.__stubStdWritten = {};
rig.dsp.song_pos = '0 0 0'; rig.dsp.t4_au_dir = DIR; rig.dsp.t4_au_in = '0 0 0 3 0';      /* Length 4 bars */
for (let t = 0; t < 8; t++) for (let rw = 0; rw < 3; rw++) { S.clipNonEmpty[t][rw] = true; S.clipLength[t][rw] = 16; }
regions([]); digest();
S.sessionView = false; tick(2); chord();
assert(S.songView, 'setup: the song world');

{   /* an arm sent: the engine is armed */
    const base = globalThis.host_module_set_param;
    globalThis.host_module_set_param = (k, v) => { base(k, v); if (k === 't4_au_rec_arm') status(1, { c: parseInt(v, 10) }); };
}
const status = (st, o) => {
    const x = Object.assign({ c: HID, done: 0, total: 0, peak: 900, err: 0, ticks: 480 }, o || {});
    rig.dsp.t0_au_rec = [st, T, x.c, x.done, x.total, x.peak, x.err, x.ticks].join(' ');
};
/* the editor on track 5 in the region at bar 1 (32 steps): its own copy, or
 * linked to Session row 1 */
const edit = (o) => {
    const x = Object.assign({ linked: false, ask: '0 1 768', sample: 'old.wav' }, o || {});
    if (S.songClipEd) r.song.songClipEdExit(true);
    S.auRec = null; S.playing = false; S.recordArmed = S.recordCountingIn = false;
    engineClip(T, HID);
    if (!S.songView) { S.sessionView = false; chord(); }
    S.songZoom = 16; S.songPage = 0; S.songHeld = null; S.songDlg = null;
    const c = x.linked ? 0 : HID;
    regions([[1, 0, 32, x.linked ? 0 : 1, 1 << T, [N, N, N, N, x.linked ? 0 : N, N, N, N]]]); rev++; digest();
    S.songEditMs = -1e9; tick(8);
    S.activeTrack = T; S.trackPadMode[T] = C.PAD_MODE_AUDIO;
    engineClip(T, c);
    stepDown(0); tick(30); menuTo('edit'); click(); stepUp(0);
    if (x.linked) click();                        /* Edit linked clip */
    tick(12);
    assert(S.songClipEd && S.activeTrack === T && S.trackActiveClip[T] === c, 'setup: the editor: ' + S.trackActiveClip[T]);
    S.auInfo[T][c] = { state: x.sample ? 2 : 0, err: 0, name: x.sample, nframes: 1000, rate: 44100, ch: 2 };
    rig.dsp['t4_au_rec_ask_' + c] = x.ask;
    status(0, { c });
    rig.dsp.song_comps = seq + ' 2|';             /* (an earlier take's answer, still there) */
    globalThis.__stubStdWritten = {};
    S.actionPopupLines = []; rig.writes.length = 0;
};
const recorded = (o) => { globalThis.__stubStdWritten[FILE] = 'RIFF'; status(4, o); wait(); };

step('⭐⭐ a copy of the region\'s own: armed, its file the region\'s, then the count-in', () => {
    edit();
    tap(REC); tick(3);
    assert(written('t4_au_rec_arm').length === 1 && written('t4_au_rec_arm')[0] === HID + ' ' + AR.AU_REC_LATENCY + ' |' + FILE, 'arm ' + JSON.stringify(rig.writes));
    assert(written('record_count_in').join() === String(T) && order('t4_au_rec_arm') < order('record_count_in'), 'count-in ' + JSON.stringify(rig.writes));
    assert(!written('t4_recording').length && S.auRec && S.auRec.name === '5 U1', 'a note take, or the wrong name ' + JSON.stringify(S.auRec));
});
step('⭐⭐ ...written: the engine is asked once, RECORDED only when its own answer says it is in', () => {
    S.recordCountingIn = false; S.recordArmed = false; S.playing = true; engineClip(T, HID);
    status(2, { done: 44100 }); wait();
    assert(S.auRec.phase === 'rec' || AR.auRecLedState() === 'rec', 'not recording ' + JSON.stringify(S.auRec));
    SAMPLING = true; globalThis.__stubStdWritten[FILE] = 'RIFF'; status(4); wait();
    assert(!written('t4_au_rec_land').length, 'landed while the host was still writing');
    SAMPLING = false; wait();
    assert(written('t4_au_rec_land').join() === String(HID), 'land ' + written('t4_au_rec_land'));
    wait(); wait();
    assert(S.auRec && popup() !== 'RECORDED|5 U1' && written('t4_au_rec_land').length === 1, 'done on the answer before, or asked again: ' + popup());
    rig.dsp.song_comps = (++seq) + ' 1|'; wait();
    assert(S.auRec, 'done before its file was in');
    const undo = S.undoAvailable; S.undoAvailable = false; S.redoAvailable = true;
    rig.dsp.song_comps = seq + ' 2|'; wait();
    assert(!S.auRec && popup() === 'RECORDED|5 U1', 'card ' + popup());
    assert(S.undoAvailable && !S.redoAvailable, 'not an undo unit (was ' + undo + ')');
});
step('⭐⭐ ...the region changed, or the file did not load: said, its file removed', () => {
    for (const [ok, why] of [[0, 'Region changed'], [3, 'The take did not load']]) {
        edit(); tap(REC); S.recordCountingIn = false; S.recordArmed = false;
        recorded();
        assert(written('t4_au_rec_land').length === 1, 'not asked');
        rig.dsp.song_comps = (++seq) + ' ' + ok + '|'; wait();
        assert(!S.auRec && popup() === 'RECORD|' + why, 'card ' + popup());
        assert(!globalThis.__stubStdWritten[FILE], 'its file stayed');
    }
});
step('⭐⭐ playing: armed with no count-in, nothing launched (the track stays on the song)', () => {
    for (const linked of [true, false]) {          /* (a linked clip the song is not at yet: not started by hand) */
        edit({ linked, ask: linked ? '0 2 384' : '0 1 768' });
        S.playing = true; engineClip(T, linked ? 0 : HID); tick(12); rig.writes.length = 0;
        S.trackClipPlaying[T] = false;
        tap(REC); tick(3);
        assert(written('t4_au_rec_arm').length === 1 && !written('record_count_in').length && !rig.writes.some(([k]) => /_launch/.test(k)), 'sent ' + JSON.stringify(rig.writes));
    }
    status(1); wait();
    assert(AR.auRecLedState() === 'wait', 'not waiting');
    rig.writes.length = 0; tap(REC);
    assert(written('t4_au_rec_stop').length === 1, 'Rec again did not stop it');
});
step('⭐ an empty copy counts the region\'s bars, whatever Length says; a linked empty clip its Length, never past the region', () => {
    edit({ sample: '' }); tap(REC);
    assert(S.auRec && S.auRec.lenBars === 2 && !S.auRec.layer, 'the copy: ' + JSON.stringify(S.auRec));
    edit({ linked: true, sample: '', ask: '0 2 768' }); tap(REC);
    assert(S.auRec && S.auRec.lenBars === 2, 'linked: ' + JSON.stringify(S.auRec));
});
step('⭐ a linked region\'s clip lands as a Session clip does', () => {
    edit({ linked: true, ask: '0 2 384' }); tap(REC);
    const path = S.auRec.path;
    assert(/ 5A rec 120bpm\.wav$/.test(path), 'named ' + path);
    S.recordCountingIn = false; S.recordArmed = false;
    globalThis.__stubStdWritten[path] = 'RIFF'; status(4, { c: 0 }); wait();
    assert(!S.auRec && written('t4_au_rec_land').join() === '0' && popup() === 'RECORDED|5A', 'card ' + popup());
});
step('⭐⭐ refused: a card, nothing armed, no count-in', () => {
    for (const [e, why] of [[8, 'REGION IS LINKED'], [9, 'MERGE NOT RENDERED'], [10, 'REGION TOO LONG'], [11, 'REGION TOO SHORT'], [12, 'TRY AGAIN']]) {
        edit({ ask: e + ' 1 768' }); tap(REC);
        assert(popup() === 'CAN NOT RECORD|' + why && !S.auRec && !S.recordArmed && !written('t4_au_rec_arm').length && !written('record_count_in').length, e + ': ' + popup());
    }
    edit({ ask: '' }); tap(REC);                  /* no answer: not taken for a yes */
    assert(popup() === 'CAN NOT RECORD|TRY AGAIN' && !S.auRec, 'no answer: ' + popup());
});
step('⭐ Back while it waits: the editor closes, the engine ends the take and the screen says so', () => {
    edit(); S.playing = true; engineClip(T, HID); tap(REC); status(1); wait();
    tap(BACK); tick(2);
    assert(!S.songClipEd, 'still in the editor');
    status(5, { err: 0 }); wait();
    assert(!S.auRec && popup() === 'RECORD|Take cancelled', 'card ' + popup());
});
step('⭐ a project loaded while a take lands: dropped, nothing said of it later', () => {
    edit(); tap(REC); S.recordCountingIn = false; S.recordArmed = false;
    recorded();
    assert(S.auRec && S.auRec.phase === 'landing', 'setup: not landing');
    S.actionPopupLines = [];
    BR.restoreUiSidecar(false);
    assert(!S.auRec, 'the take of the last project is still landing');
    rig.dsp.song_comps = (++seq) + ' 2|'; wait();
    assert(!/RECORD/.test(popup()), 'card ' + popup());
});
finish('test_song_audio_rec_ui');
}
main();
