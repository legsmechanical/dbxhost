/* tests/js/test_song_bake.mjs — a merged Audio region rendered to one file
 * (ui_song_bake; Josh, 2026-12-02), through the real gestures: Merge (and
 * Flatten Song) answered, the engine's song_comps names a composite in the
 * span, and the render starts by itself — song_take for that track over the
 * region, a file in the project's samples folder named for the project, the
 * track and the region; RENDERING AUDIO with the track and how far (and why
 * in real time when it is); every input held but Back, which cancels; at the
 * take's end the transport stopped and song_au_bake loads the file; the done
 * card. Canceled, failed or refused, the region stays parts and the card
 * says the Audio was not rendered. No composite: nothing is rendered. */
import { rig, bootSong, step, assert, finish, JOG, JOG_TURN, SHIFT, BACK } from './_song_rig.mjs';

async function main() {
const r = await bootSong();
const { S, cc, tick, chord, list, stepDown, stepUp, take, menuTo } = r;

let rev = 1, seq = 1;
const digest = (lenSteps, o) => {
    o = o || {};
    rig.dsp.song_digest = [rev, lenSteps, 0, 0, 0, 0, o.jobs || 0, o.err || 0, seq].join(' ') + '|';
};
const ANSWERED = /^song_(link|link_row|len|clr|ins|rm|unique|split|paste|color|combine)$/;
let comps = '0 0|', bakeSeq = 0, bakeOk = 1, pendingLoad = null;
const land = () => { if (pendingLoad) { rig.dsp.song_comps = pendingLoad; pendingLoad = null; } };
{
    const base = globalThis.host_module_set_param;
    globalThis.host_module_set_param = (k, v) => {
        base(k, v);
        if (k === 'song_au_bake') {
            /* the engine's two answers: asked (1, loading), then the load (2 in, 3 failed); 0 refused */
            bakeSeq++;
            rig.dsp.song_comps = bakeSeq + ' ' + (bakeOk ? 1 : 0) + '|';
            if (bakeOk) { bakeSeq++; pendingLoad = bakeSeq + ' ' + (bakeOk === 3 ? 3 : 2) + '|'; }
            return;
        }
        if (!ANSWERED.test(k)) return;
        if (k === 'song_combine') { if (comps === null) delete rig.dsp.song_comps; else rig.dsp.song_comps = comps; }    /* (what the Merge left) */
        seq++; digest(176);
    };
}
const regions = (l) => {
    rig.dsp.song_sr = l.length + '|' + l.map((w) => w.slice(0, 5).join(':') + ':' + w[5].join('.') + (w.length > 6 ? ':' + w[6] : '') + ';').join('');
};
const N = -1;
const settle = () => { S.songEditMs = -1e9; tick(8); };
const TWO = [[1, 0, 32, 0, 0x12, [0, N, N, N, 0, N, N, N]], [2, 64, 32, 0, 0x12, [1, N, N, N, 1, N, N, N]]];
const THREE = TWO.concat([[3, 160, 16, 1, 0x10, [N, N, N, N, N, N, N, N]]]);
const reset = (l) => {
    pendingLoad = null;
    S.songZoom = 16; S.songPage = 0; regions(l || TWO); rev++; digest(176); settle(); take();
    S.actionPopupLines = []; rig.writes.length = 0;
};
const HOLD = 30;
const jog = (n) => { for (let i = 0; i < Math.abs(n); i++) cc(JOG_TURN, n > 0 ? 1 : 127); tick(); };
const click = () => { cc(JOG, 127); cc(JOG, 0); tick(); };
const popup = () => S.actionPopupLines.join('|');
const keys = () => take().map(([k, v]) => k + '=' + v);
const written = (k) => rig.writes.filter((x) => x[0] === k).map((x) => x[1]);
const SAMPLES = '/proj/My Song/samples';
const FILE = SAMPLES + '/My Song 5 U1 120bpm.wav';
/* Merge regions 1 and 2 by the menu (hold, Merge next, click) */
const combine = () => {
    stepDown(0); tick(HOLD);
    menuTo('mergenext'); click();
    stepUp(0);
};
const ticks = (n) => tick(n || 1);
/* The clock follows the ticks: on the wall clock a busy machine stretched a step
 * past a hold or an answer's time limit, and the suite failed now and then. */
const { TICK_MS_FOR_TESTS } = await import('../../ui/ui_clock.mjs');
S.clockFollowTicks = true;
/* the take wrote its file (the last song_take's path) */
const fileIn = () => { const w = written('song_take'); const v = w[w.length - 1] || ''; globalThis.__stubStat[v.slice(v.indexOf('|') + 1)] = { size: 1, mode: 0o100644 }; };

S.currentSetName = 'My Song';
S.bpmMirror = 120;
rig.dsp.t4_au_dir = SAMPLES;
rig.dsp.song_comps = '0 0|';
globalThis.__stubStat = {};
for (let t = 0; t < 8; t++) for (let rw = 0; rw < 3; rw++) { S.clipNonEmpty[t][rw] = true; S.clipLength[t][rw] = 16; }
rig.dsp.song_pos = '0 0 0';
regions([]); digest(0);
S.sessionView = false; tick(2);
chord();
assert(S.songView, 'setup: the song world');
reset();

step('⭐⭐ Merge leaves a composite: it renders by itself — song_take over the region, a file in the samples folder', () => {
    comps = '0 0|4:9:0:96:0:96;';
    combine();
    const k = keys();
    assert(k.includes('song_combine=0 64'), 'no Merge ' + JSON.stringify(k));
    ticks(4);
    assert(S.songBake && S.resampleTake, 'the render did not start');
    const tk = written('song_take');
    assert(tk.length === 1 && tk[0] === '4 0 96 |' + FILE, 'song_take ' + JSON.stringify(tk));
    assert(popup() === 'RENDERING AUDIO|Track 5|Back cancels', 'card ' + popup());
});

step('⭐⭐ while it renders every input waits (a step, the jog) but the card stays; progress and the real-time reason are said', () => {
    rig.writes.length = 0;
    stepDown(2); tick(); stepUp(2); jog(1); click();
    assert(!keys().length, 'an input wrote while rendering');
    stepDown(0); tick(HOLD);                         /* a region's step held: its menu, were input not held */
    assert(!S.songHeld, 'a region\'s step opened its menu while rendering');
    stepUp(0); stepDown(4); tick(); stepUp(4);
    assert(!keys().length, 'a step on a region wrote while rendering');
    assert(popup().startsWith('RENDERING AUDIO'), 'the card went ' + popup());
    S.resampleState = 1; ticks();
    S.resampleState = 3; S.resampleFrames = 1000; S.resampleDone = 500; S.resampleRtWhy = 2; ticks();
    assert(popup().startsWith('RENDERING AUDIO|Track 5  50%|Real time:|') && popup().endsWith('|Back cancels'), 'card ' + popup());
});

step('⭐⭐ the take done: the transport stops, song_au_bake loads the file, the done card', () => {
    rig.writes.length = 0;
    S.playing = true;                                /* (a real-time take: the stop has to land) */
    S.resampleState = 4; S.resampleDone = 1000; ticks(2);
    assert(written('transport').includes('stop'), 'the transport was not stopped');
    assert(!written('song_au_bake').length, 'baked before the stop landed');
    S.playing = false;
    globalThis.__stubStat[FILE] = { size: 1000, mode: 0o100644 };
    ticks(3);
    assert(written('resample_clear').length && JSON.stringify(written('song_au_bake')) === JSON.stringify(['4 9 96 |' + FILE]),
           'bake ' + JSON.stringify(written('song_au_bake')));
    S.resampleState = 0; S.resampleRtWhy = 0;
    ticks(3);
    assert(S.songBake && S.songBake.phase === 'bake', 'done before its file was in');
    land(); ticks(2);
    assert(!S.songBake && !S.resampleTake, 'still rendering');
    assert(popup() === 'MERGED|U1|Audio rendered', 'done card ' + popup());
    assert(!r.song.songJobLocked(), 'input still held after the render');
    reset();
});

step('⭐⭐ Back cancels: the transport stops, nothing is loaded, the region stays parts', () => {
    comps = '0 0|4:9:0:96:0:96;';
    bakeSeq = 0; rig.dsp.song_comps = comps;
    combine(); ticks(4);
    assert(S.songBake && written('song_take').length === 1, 'setup: rendering');
    S.resampleState = 3; ticks();
    rig.writes.length = 0;
    cc(BACK, 127); cc(BACK, 0); ticks(2);
    assert(written('transport').includes('stop'), 'Back did not stop the take');
    S.resampleState = 5; ticks(2);
    assert(!S.songBake && !S.resampleTake && !written('song_au_bake').length, 'cancelled, still baked or held');
    assert(popup() === 'MERGED|U1|Audio not rendered|Canceled', 'card ' + popup());
    S.resampleState = 0; ticks();
    reset();
});

step('⭐ the engine refuses the load (the region changed): said; a take that fails to start: its reason', () => {
    bakeSeq = 0; bakeOk = 0; rig.dsp.song_comps = comps;
    globalThis.__stubStat = {};
    combine(); ticks(4);
    globalThis.__stubStat[FILE] = { size: 1, mode: 0o100644 };
    S.resampleState = 4; ticks(3);
    S.resampleState = 0; ticks(3);
    assert(!S.songBake && popup() === 'MERGED|U1|Audio not rendered|Region changed', 'card ' + popup());
    /* the file did not load: the region is left as it was, said */
    bakeOk = 3;
    reset();
    combine(); ticks(4); fileIn();
    S.resampleState = 4; ticks(3); S.resampleState = 0; ticks(3);
    assert(S.songBake && S.songBake.phase === 'bake', 'setup: loading');
    land(); ticks(2);
    assert(!S.songBake && popup() === 'MERGED|U1|Audio not rendered|The render did not load', 'card ' + popup());
    bakeOk = 1;
    reset();
    combine(); ticks(4);
    rig.dsp.resample_err = '2';
    S.resampleState = 6; ticks(2);
    assert(!S.songBake && popup() === 'MERGED|U1|Audio not rendered|Clock Follow is on', 'card ' + popup());
    S.resampleState = 0; ticks();
    reset();
});

step('⭐⭐ no composite in the span (no Audio track, or outside it): nothing is rendered', () => {
    comps = '0 0|';
    combine(); ticks(4);
    assert(!S.songBake && !written('song_take').length && popup() === 'MERGED|U1',
           'rendered: ' + popup() + ' ' + JSON.stringify(written('song_take')) + ' ' + !!S.songBake);
    reset();
    comps = '0 0|4:9:200:16:0:16;';
    combine(); ticks(4);
    assert(!S.songBake && !written('song_take').length, 'a composite outside the span was rendered');
    reset();
});

step('⭐⭐ Flatten Song renders too, every Audio track in turn', () => {
    comps = '0 0|4:9:0:176:0:176;6:9:0:176:0:176;';
    rig.dsp.t6_au_dir = SAMPLES;
    globalThis.__stubStat = {};
    reset(THREE);
    cc(SHIFT, 127); cc(JOG, 127); cc(JOG, 0); cc(SHIFT, 0); tick();
    jog(1); click(); jog(1); click();
    ticks(4);
    const tk = written('song_take');
    assert(tk.length === 1 && tk[0] === '4 0 176 |' + SAMPLES + '/My Song 5 U1 120bpm.wav', 'first take ' + JSON.stringify(tk));
    assert(popup() === 'RENDERING AUDIO|Track 5, 1/2|Back cancels', 'card ' + popup());
    globalThis.__stubStat[SAMPLES + '/My Song 5 U1 120bpm.wav'] = { size: 1, mode: 0o100644 };
    S.resampleState = 4; ticks(3); S.resampleState = 0; ticks(3); land(); ticks(3);
    const tk2 = written('song_take');
    assert(tk2.length === 2 && tk2[1] === '6 0 176 |' + SAMPLES + '/My Song 7 U1 120bpm.wav', 'second take ' + JSON.stringify(tk2));
    globalThis.__stubStat[SAMPLES + '/My Song 7 U1 120bpm.wav'] = { size: 1, mode: 0o100644 };
    S.resampleState = 4; ticks(3); S.resampleState = 0; ticks(3); land(); ticks(3);
    assert(written('song_au_bake').length === 2 && !S.songBake, 'not both baked');
    assert(popup() === 'FLATTENED|U1|2 Audio tracks rendered', 'card ' + popup());
    reset();
});

step('⭐⭐ song_comps never answered: no render, and the input is not held', () => {
    delete rig.dsp.song_comps;
    comps = null;
    combine();
    ticks(Math.ceil(3300 / TICK_MS_FOR_TESTS));
    assert(!S.songBake && !r.song.songJobLocked() && !written('song_take').length, 'wedged on a missing answer');
    /* the region stays in parts, and the screen says why (it ended silently) */
    assert(popup() === 'MERGED|U1|Audio not rendered|No answer', 'said: ' + popup());
    comps = '0 0|';
    rig.dsp.song_comps = comps;
    reset();
});

step('⭐⭐ an unanswered sample folder read is No answer, not No project', () => {
    comps = '0 0|4:9:0:96:0:96;';
    globalThis.__stubStat = {};
    reset();
    const keep = rig.dsp.t4_au_dir;
    rig.dsp.t4_au_dir = '';                      /* (every read times out) */
    try {
        combine(); ticks(4);
        assert(!S.songBake && !written('song_take').length && popup() === 'MERGED|U1|Audio not rendered|No answer', 'said: ' + popup());
    } finally { rig.dsp.t4_au_dir = keep; }
    reset();
});

step('⭐⭐ a render waiting for the transport: the card from the start of the wait, and Back cancels it', () => {
    comps = '0 0|4:9:0:96:0:96;';
    globalThis.__stubStat = {};
    reset();
    /* the engine answers the Merge only once the transport runs, so the take
     * has to wait for it to stop */
    const answer = comps; comps = null;
    combine();
    S.playing = true;
    comps = rig.dsp.song_comps = answer;
    ticks(4);
    try {
        assert(S.songBake && S.songBake.phase === 'send' && !written('song_take').length, 'setup: not waiting ' + (S.songBake && S.songBake.phase));
        assert(/^RENDERING AUDIO\|Track 5/.test(popup()) && popup().endsWith('Back cancels'), 'no card while it waits: ' + popup());
        cc(BACK, 127); cc(BACK, 0); ticks(3);
        assert(!S.songBake && !written('song_take').length && popup().endsWith('Audio not rendered|Canceled'), 'Back: ' + popup());
        assert(!r.song.songJobLocked(), 'the input still held');
    } finally { S.playing = false; ticks(2); }
    reset();
});

step('⭐⭐ Back between two tracks\' renders: the next is not started', () => {
    comps = '0 0|4:9:0:176:0:176;6:9:0:176:0:176;';
    globalThis.__stubStat = {};
    reset(THREE);
    cc(SHIFT, 127); cc(JOG, 127); cc(JOG, 0); cc(SHIFT, 0); tick();
    jog(1); click(); jog(1); click();
    ticks(4);
    globalThis.__stubStat[SAMPLES + '/My Song 5 U1 120bpm.wav'] = { size: 1, mode: 0o100644 };
    S.resampleState = 4; ticks(3); S.resampleState = 0; ticks(3);
    assert(S.songBake && S.songBake.phase === 'bake', 'setup: the first loading');
    cc(BACK, 127); cc(BACK, 0);
    land(); ticks(4);
    assert(written('song_take').length === 1 && !S.songBake && popup().endsWith('Audio not rendered|Canceled'),
           'the second render started after Back: ' + JSON.stringify(written('song_take')) + ' ' + popup());
    reset();
});

step('⭐⭐ a project switch mid-render: the take is stopped and cleared, its file goes, nothing waits', () => {
    comps = '0 0|4:9:0:96:0:96;';
    globalThis.__stubStat = {};
    reset();
    combine(); ticks(4);
    S.resampleState = 3; ticks();
    rig.writes.length = 0;
    r.song.songDropQueue();
    ticks(4);
    assert(!S.songBake && !S.resampleTake && !r.song.songJobLocked(), 'still held after the switch');
    assert(written('transport').includes('stop') && written('resample_clear').length, 'the take was left running: ' + JSON.stringify(rig.writes));
    S.resampleState = 0;
    reset();
});

step('⭐ an existing file is never written over: the name takes a number', () => {
    comps = '0 0|4:9:0:96:0:96;';
    globalThis.__stubStat = { [FILE]: { size: 1, mode: 0o100644 } };
    rig.writes.length = 0;
    combine(); ticks(4);
    assert(written('song_take')[0] === '4 0 96 |' + SAMPLES + '/My Song 5 U1 120bpm 2.wav', 'take ' + JSON.stringify(written('song_take')));
    cc(BACK, 127); cc(BACK, 0); S.resampleState = 5; ticks(2); S.resampleState = 0; ticks();
    reset();
});

finish('test_song_bake');
}
main();
