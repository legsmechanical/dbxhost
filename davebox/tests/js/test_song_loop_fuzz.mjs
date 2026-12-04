/* tests/js/test_song_loop_fuzz.mjs — seeded random sequences of Loop, Shift,
 * Delete, steps, paging and waits through the real dispatch in the song world,
 * everything then let go in a random order. After each run: no Loop hold, no
 * step hold and no held step left over, no tick threw, and the mirror's loop
 * is what the engine was told (song_loop / song_loop_on / song_loop_clear,
 * modelled as the engine takes them). Deterministic: the same seeds every run. */
import { rig, bootSong, step, assert, finish, SHIFT, DELETE, LOOP, BACK, LEFT, RIGHT } from './_song_rig.mjs';

async function main() {
const r = await bootSong();
const { S, cc, note, tick, chord, take } = r;
const RUNS = 400, LEN = 14;

let rev = 1;
const N = -1;
const SONG = [[1, 0, 32, 0, 7, [0, 0, 0, N, N, N, N, N], 0],
              [2, 64, 32, 0, 3, [1, 1, N, N, N, N, N, N], 17],
              [3, 96, 16, 1, 1, [N, N, N, N, N, N, N, N], 0]];
const digest = (l) => { rig.dsp.song_digest = [rev, 112, l.set, l.on, l.a, l.b, 0, 0, 1].join(' ') + '|'; };
rig.dsp.song_sr = SONG.length + '|' + SONG.map((w) => w.slice(0, 5).join(':') + ':' + w[5].join('.') + ':' + w[6] + ';').join('');

/* the engine's side of the loop keys */
const eng = { set: 0, on: 0, a: 0, b: 0 };
let edited = false;
{
    const base = globalThis.host_module_set_param;
    globalThis.host_module_set_param = (k, v) => {
        base(k, v);
        if (k === 'song_loop') { const [a, b] = v.split(' ').map(Number); if (a >= 0 && b > a) { eng.set = 1; eng.a = a; eng.b = b; } }
        else if (k === 'song_loop_on') eng.on = v[0] === '1' && eng.set ? 1 : 0;
        else if (k === 'song_loop_clear') { eng.set = eng.on = 0; eng.a = eng.b = 0; }
        else if (/^song_(len|clr|ins|rm|unique|split|paste|link|link_row|color|clear|new)$/.test(k)) edited = true;   /* (song_new: an empty region) */
    };
}
function rng(seed) { let x = seed >>> 0; return () => { x = (x * 1664525 + 1013904223) >>> 0; return x / 4294967296; }; }

for (let t = 0; t < 8; t++) for (let rw = 0; rw < 3; rw++) { S.clipNonEmpty[t][rw] = true; S.clipLength[t][rw] = 16; }
rig.dsp.song_pos = '0 0 0';
S.sessionView = false; tick(2);
chord();
assert(S.songView, 'setup: the song world');

const bad = [];
step('⭐⭐ ' + RUNS + ' random Loop / Shift / Delete / step / page sequences leave no hold behind, and the loop as the engine has it', () => {
    for (let run = 0; run < RUNS && bad.length < 5; run++) {
        const rnd = rng(run * 7919 + 13);
        const start = rnd() < 0.5 ? { set: 1, on: 1, a: 0, b: 32 } : { set: 0, on: 0, a: 0, b: 0 };
        Object.assign(eng, start); edited = false;
        S.songZoom = 16; S.songPage = 0; rev++; digest(start); S.songEditMs = -1e9; tick(8); take();
        const down = { loop: false, del: false, shift: false, steps: new Set() };
        const seq = [];
        const act = (name, fn) => { seq.push(name); fn(); };
        for (let i = 0; i < LEN; i++) {
            const kind = ['loop', 'step', 'delete', 'page', 'wait', 'hold', 'shift'][Math.floor(rnd() * 7)];
            if (kind === 'loop') { down.loop = !down.loop; act(down.loop ? 'L+' : 'L-', () => cc(LOOP, down.loop ? 127 : 0)); }
            else if (kind === 'delete') { down.del = !down.del; act(down.del ? 'D+' : 'D-', () => cc(DELETE, down.del ? 127 : 0)); }
            else if (kind === 'shift') { down.shift = !down.shift; act(down.shift ? 'S+' : 'S-', () => cc(SHIFT, down.shift ? 127 : 0)); }
            else if (kind === 'step') {
                const k = Math.floor(rnd() * 8);
                if (down.steps.has(k)) { down.steps.delete(k); act('s' + k + '-', () => note(16 + k, 0)); }
                else if (down.steps.size < 2) { down.steps.add(k); act('s' + k + '+', () => note(16 + k, 100)); }
            }
            else if (kind === 'page') { const d = rnd() < 0.5 ? LEFT : RIGHT; act(d === LEFT ? '<' : '>', () => { cc(d, 127); cc(d, 0); }); }
            else if (kind === 'wait') act('.', () => tick(2));
            else act('_', () => tick(60));
        }
        const rel = [];
        if (down.loop) rel.push(['L-', () => cc(LOOP, 0)]);
        if (down.del) rel.push(['D-', () => cc(DELETE, 0)]);
        if (down.shift) rel.push(['S-', () => cc(SHIFT, 0)]);
        for (const k of down.steps) rel.push(['s' + k + '-', () => note(16 + k, 0)]);
        while (rel.length) { const [n, f] = rel.splice(Math.floor(rnd() * rel.length), 1)[0]; act(n, f); }
        for (let j = 0; j < 3; j++) { cc(BACK, 127); cc(BACK, 0); }
        tick(40);
        const m = S.song, why = [];
        if (rig.jsErr) why.push('tick threw ' + rig.jsErr.split('\n')[0]);
        if (S.songLoopHold) why.push('a Loop hold left');
        if (S.songHeld) why.push('a step hold left');
        if (S.songStepsDown.size) why.push('a held step left');
        if (!S.songView) why.push('left the song world');
        if (!edited && (!!m.loopSet !== !!eng.set || !!m.loopOn !== !!eng.on || (eng.set && (m.loopA !== eng.a || m.loopB !== eng.b))))
            why.push('mirror loop ' + [m.loopSet, m.loopOn, m.loopA, m.loopB] + ', engine ' + [eng.set, eng.on, eng.a, eng.b]);
        if (why.length) bad.push('run ' + run + ': ' + why.join('; ') + '\n        ' + seq.join(' '));
        /* the rig back for the next run (what the run left is already counted) */
        S.songLoopHold = null; S.songHeld = null; S.songStepsDown.clear(); S.songDlg = null; S.songConfirm = null; S.songMenu = false;
        S.deleteHeld = false; S.shiftHeld = false; S.globalMenuOpen = false; rig.jsErr = '';
        r.song.songDropQueue(); take();
        if (!S.songView) break;
    }
    assert(!bad.length, bad.length + ' runs broke an invariant:\n  ' + bad.join('\n  '));
});

finish('test_song_loop_fuzz');
}
main();
