/* tests/js/test_song_region_bake_ui.mjs — Bake clip and Resample clip on a
 * unique region's OWN copy, through the real gestures: the region's step held,
 * Edit, Sample, the item.
 *   - melodic: BAKE FX? Yes / No, no loop count and no wrap question; BAKED
 *     and the clip read again once the engine says so; No bakes nothing;
 *   - drums: Clip or Lane, then it goes;
 *   - through a MIDI FX module: print_offline, with Shift held too;
 *   - too many notes: said;
 *   - Resample clip: the region's own length (no Length row), Wet and Dry,
 *     Warm-up, Tail, the file named for the region; an empty copy refused;
 *   - an Audio copy, In place (and Bake clip, which opens it so): song_take
 *     before the effects with Warm-up, song_au_bake, done only once the file is
 *     in, not on the answer of a bake before it; Back cancels, the file gone;
 *     Tail is '-' and does not open. */
import { rig, bootSong, step, assert, finish, JOG, JOG_TURN, SHIFT, BACK } from './_song_rig.mjs';

const SAMPLE = 118;
async function main() {
const r = await bootSong();
const { S, cc, tick, chord, frame, list, stepDown, stepUp, take, menuTo } = r;
const C = await import('../../ui/ui_constants.mjs');
let rev = 1;
const digest = () => { rig.dsp.song_digest = [rev, 96, 0, 0, 0, 0, 0, 0, 1].join(' ') + '|'; };
const HID = C.CLIP_HID0, N = -1;
const regions = (l) => { rig.dsp.song_sr = l.length + '|' + l.map((w) => w.slice(0, 5).join(':') + ':' + w[5].join('.') + ';').join(''); };
const engineClip = (t, c) => {
    rig.dsp['t' + t + '_active_clip'] = String(c);
    const v = new Array(65).fill('0');
    for (let i = 0; i < 8; i++) v[9 + i] = String(i === t ? c : 0);
    rig.dsp.state_snapshot = v.join(' ');
};
const click = () => { cc(JOG, 127); cc(JOG, 0); tick(); };
const jog = (n) => { for (let i = 0; i < Math.abs(n); i++) cc(JOG_TURN, n > 0 ? 1 : 127); tick(); };
const popup = () => (S.actionPopupLines || []).join('|');
const header = () => { const h = frame().filter((x) => x.fam === 'KitHeader').pop(); return h ? h.d.text : null; };
const written = (k) => rig.writes.filter((x) => x[0] === k).map((x) => x[1]);
const last = (k) => { const w = written(k); return w[w.length - 1]; };
S.clockFollowTicks = true;
S.currentSetName = 'My Song'; S.bpmMirror = 120;
globalThis.__stubStat = {};
rig.dsp.song_pos = '0 0 0';
for (let t = 0; t < 8; t++) for (let rw = 0; rw < 3; rw++) { S.clipNonEmpty[t][rw] = true; S.clipLength[t][rw] = 16; }
regions([]); digest();
S.sessionView = false; tick(2); chord();
assert(S.songView, 'setup: the song world');

/* into the region clip editor on the region at bar 1 (steps 0..len), track t */
const edit = (t, len) => {
    if (S.songClipEd) r.song.songClipEdExit(true);
    if (!S.songView) { S.sessionView = false; chord(); }
    S.songZoom = 16; S.songPage = 0; S.songHeld = null; S.songDlg = null; S.sampleMenu = null;
    S.confirmBake = false; S.confirmResample = null; S.resampleTake = null; S.songBake = null; S.resampleState = 0; S.bakeWait = null; S.playing = false;
    regions([[1, 0, len, 1, 1 << t, [N, N, N, N, N, N, N, N]]]); rev++; digest();
    S.songEditMs = -1e9; tick(8);
    S.song.sr[0].id = 9;
    S.activeTrack = t;
    engineClip(t, HID);
    stepDown(0); tick(30); menuTo('edit'); click(); stepUp(0); tick(12);
    assert(S.songClipEd && S.activeTrack === t && S.trackActiveClip[t] === HID, 'setup: the editor on the copy: ' + S.activeTrack + ' ' + S.trackActiveClip[t]);
    S.songClipEd.id = 9;
    S.actionPopupLines = []; rig.writes.length = 0;
};
const sample = (id) => {
    cc(SAMPLE, 127); cc(SAMPLE, 0); tick();
    assert(S.sampleMenu, 'setup: the Sample menu');
    const at = S.sampleMenu.items.findIndex((x) => x.id === id);
    assert(at >= 0, 'no ' + id + ' in the Sample menu');
    jog(at - S.sampleMenu.sel); click();
};
const answer = (st) => { rig.dsp.bake_ready = last('bake').split(' ').pop() + ' ' + st; tick(2); };

step('⭐⭐ melodic: Bake clip asks Yes or No alone; Yes bakes the region once over, BAKED once it is', () => {
    edit(0, 32);
    rig.dsp.bake_ready = '';
    sample('bake');
    assert(S.confirmBake && !S.confirmBakeIsMultiLoop && !S.confirmBakeIsDrum, 'the dialog ' + JSON.stringify([S.confirmBake, S.confirmBakeIsMultiLoop]));
    click(); tick(2);
    assert(!S.confirmBake && !S.confirmBakeWrapPhase, 'it asked again');
    assert(written('bake').length === 1 && last('bake').startsWith('0 ' + HID + ' 0 1 0 0 '), 'bake ' + JSON.stringify(written('bake')));
    assert(popup() !== 'BAKED', 'said before it was');
    S.pendingStepsReread = 0;
    answer(1);
    assert(popup() === 'BAKED', 'card ' + popup());
});
step('⭐ ...No bakes nothing; too many notes is said', () => {
    edit(0, 32); rig.dsp.bake_ready = '';
    sample('bake'); jog(1); click(); tick(2);
    assert(!S.confirmBake && !written('bake').length, 'No baked');
    sample('bake'); click(); tick(2); answer(-3);
    assert(popup() === 'CAN NOT BAKE|TOO MANY NOTES', 'card ' + popup());
});
step('⭐⭐ drums: Clip, or the lane chosen: then it goes, no loop count', () => {
    S.trackPadMode[1] = C.PAD_MODE_DRUM;
    for (const [at, mode] of [[0, 2], [1, 1]]) {
        edit(1, 32); rig.dsp.bake_ready = '';
        S.activeDrumLane[1] = 3;
        sample('bake');
        assert(S.confirmBake && S.confirmBakeIsDrum && S.confirmBakeSel === 2, 'the dialog');
        jog(at - 2); click(); tick(2);
        assert(!S.confirmBake && last('bake') && last('bake').startsWith('1 ' + HID + ' ' + mode + ' 1 ' + (mode === 1 ? 3 : 0) + ' 0 '), 'bake ' + last('bake'));
        answer(1);
        assert(popup() === 'BAKED', 'card ' + popup());
    }
    S.trackPadMode[1] = 0;
});

step('⭐⭐ through a MIDI FX module: offline, once over, with Shift held too (a copy is never printed live)', () => {
    const was = globalThis.shadow_get_param;
    globalThis.shadow_save_state_now = () => 1;
    globalThis.shadow_get_param = (slot, key) => (slot === 0 && key === 'midi_fx1:module' ? 'arp' : '');
    for (const shift of [0, 1]) {
        edit(0, 32); rig.dsp.print_state = '2';
        sample('bake');
        if (shift) { cc(SHIFT, 127); tick(); }
        click();
        if (shift) { cc(SHIFT, 0); tick(); }
        assert(last('print_offline') === '0 ' + HID + ' 1 0' && !written('print_arm').length && !written('bake').length,
            (shift ? 'Shift: ' : '') + 'sent ' + JSON.stringify(rig.writes));
        assert(popup() === 'BAKING|MIDI FX|Back cancels', 'card ' + popup());
        rig.dsp.print_state = '3'; tick(4);
        assert(popup() === 'BAKED|MIDI FX bypassed' && written('print_done').length === 1, 'done ' + popup());
        rig.dsp.print_state = '0';
    }
    edit(0, 32); sample('bake'); click(); rig.dsp.print_err = '4'; tick(30);
    assert(popup() === 'BAKE FAILED|MIDI FX did not run', 'failed ' + popup());
    globalThis.shadow_get_param = was;
});

step('⭐⭐ Resample clip: the region\'s own length, its file named for the region', () => {
    edit(0, 20);
    rig.dsp['resample_span_t0_c' + HID] = '0 20';
    sample('resample_clip');
    assert(S.confirmResample, 'it did not open: ' + popup());
    const labels = list().rows.map((x) => x.label);
    assert(JSON.stringify(labels) === JSON.stringify(['Source', 'Warm-up', 'Tail', 'Start']), 'rows ' + labels);
    const h = header();
    assert(/^RESAMPLE CLIP 1 U1/.test(h), 'header ' + h);
    click(); tick(2);
    assert(last('resample_clip') === '0 ' + HID + ' 2 0 0 0 |/data/UserData/UserLibrary/Samples/dAVEBOx/Resample/My Song 1 U1 20step 120bpm.wav', 'take ' + last('resample_clip'));
    globalThis.__stubStat[last('resample_clip').split('|')[1]] = { size: 1, mode: 0o100644 };
    S.resampleState = 3; tick(2); S.resampleState = 4; tick(4);
    assert(popup() === 'RESAMPLED|Clip 1 U1, 20 steps|In Samples/dAVEBOx', 'card ' + popup());
    S.resampleState = 0; tick(2);
});
step('⭐ ...Dry, Warm-up and a Tail; whole bars named so; an empty copy refused', () => {
    globalThis.__stubStat = {};
    edit(0, 32);
    rig.dsp['resample_span_t0_c' + HID] = '0 32';
    sample('resample_clip');
    jog(-3); click(); jog(1); click(); jog(1); click(); jog(2); click(); jog(1); click(); tick(2);
    const k = last('resample_clip');
    assert(k && k.startsWith('0 ' + HID + ' 2 1 2 1 |') && k.endsWith('My Song 1 U1 2bar 120bpm.wav'), 'take ' + k);
    S.resampleState = 5; tick(2); S.resampleState = 0; tick(2);
    edit(0, 32);
    /* a card line holds 19 characters: a long one goes without "Clip" */
    rig.dsp['resample_span_t0_c' + HID] = '0 2008';
    sample('resample_clip'); click(); tick(2);
    globalThis.__stubStat[last('resample_clip').split('|')[1]] = { size: 1, mode: 0o100644 };
    S.resampleState = 3; tick(2); S.resampleState = 4; tick(4);
    assert(popup() === 'RESAMPLED|1 U1, 2008 steps|In Samples/dAVEBOx', 'long card ' + popup());
    S.resampleState = 0; tick(2);
    edit(0, 32);
    rig.dsp['resample_span_t0_c' + HID] = '0 0';
    sample('resample_clip');
    assert(!S.confirmResample && popup() === 'NOTHING TO|RESAMPLE|Clip 1 U1 is empty', 'empty: ' + popup());
});

/* ---- an Audio copy ---- */
const DIR = '/proj/My Song/samples', FILE = DIR + '/My Song 5 U1 20step 120bpm.wav';
let seq = 6;
const audio = () => {
    globalThis.__stubStat = {};
    S.trackPadMode[4] = C.PAD_MODE_AUDIO;
    rig.dsp.t4_au_dir = DIR;
    rig.dsp['resample_span_t4_c' + HID] = '0 20';
    rig.dsp.song_comps = seq + ' 2|';                /* (an earlier bake's answer, still there) */
    edit(4, 20);
};
step('⭐⭐ Audio: Bake clip opens In place; the take is before the effects, then the clip is the file, once it is in', () => {
    audio();
    sample('bake');
    assert(S.confirmResample && S.confirmResample.inPlace && /^BAKE CLIP 5 U1/.test(header()), 'options ' + header());
    const l = list();
    assert(JSON.stringify(l.rows.map((x) => x.label + '=' + x.value)) ===
           JSON.stringify(['Source=-', 'In place=On', 'Warm-up=Off', 'Tail=-', 'Start=undefined']), 'rows ' + JSON.stringify(l.rows));
    jog(-1); click();
    assert(!S.confirmResample.editing, 'Tail opened');
    jog(-1); click(); jog(2); click(); tick(3);
    assert(last('song_take') === '4 0 20 1 0 2 |' + FILE, 'take ' + last('song_take'));
    assert(popup() === 'BAKING|Clip 5|Back cancels', 'card ' + popup());
    S.resampleState = 3; S.resampleFrames = 1000; S.resampleDone = 500; tick(2);
    assert(popup() === 'BAKING|Clip 5  50%|Back cancels', 'card ' + popup());
    globalThis.__stubStat[FILE] = { size: 1, mode: 0o100644 };
    S.resampleState = 4; tick(3); S.resampleState = 0; tick(3);
    assert(last('song_au_bake') === '4 9 20 |' + FILE, 'load ' + last('song_au_bake'));
    assert(S.songBake && popup().startsWith('BAKING'), 'done on the answer of the bake before: ' + popup());
    rig.dsp.song_comps = (++seq) + ' 1|'; tick(3);
    assert(S.songBake, 'done before its file was in');
    rig.dsp.song_comps = (++seq) + ' 2|'; tick(3);
    assert(!S.songBake && !S.resampleTake && popup() === 'BAKED|Clip 5 U1, 20 steps|In place', 'card ' + popup());
});
step('⭐⭐ ...Resample clip In place; Back cancels it; a file that does not load is said; a region changed', () => {
    const go = () => { audio(); sample('resample_clip'); jog(-3); click(); jog(3); click(); tick(3); };
    go();
    assert(last('song_take') === '4 0 20 0 0 2 |' + FILE && popup() === 'RESAMPLING|Clip 5|Back cancels', 'take ' + last('song_take') + ' ' + popup());
    S.resampleState = 3; tick(2); rig.writes.length = 0;
    cc(BACK, 127); cc(BACK, 0); tick(2);
    assert(written('transport').includes('stop'), 'Back did not stop it');
    S.resampleState = 5; tick(2); S.resampleState = 0; tick(2);
    assert(!S.songBake && !written('song_au_bake').length && popup() === 'RESAMPLE CANCELLED', 'card ' + popup());
    for (const [ok, why] of [[3, 'The render did not load'], [0, 'Region changed']]) {
        go();
        globalThis.__stubStat[FILE] = { size: 1, mode: 0o100644 };
        S.resampleState = 4; tick(3); S.resampleState = 0; tick(3);
        rig.dsp.song_comps = (++seq) + ' ' + ok + '|'; tick(3);
        assert(!S.songBake && popup() === 'RESAMPLE FAILED|' + why, 'card ' + popup());
    }
    S.trackPadMode[4] = 0;
});
finish('test_song_region_bake_ui');
}
main();
