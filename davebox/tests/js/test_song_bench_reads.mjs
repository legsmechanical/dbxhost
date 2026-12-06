/* tests/js/test_song_bench_reads.mjs — what the song screen costs in DSP reads
 * (each a blocking round trip, ~2.9 ms on the device): host_module_get_param
 * calls per tick and the keys they read, over 400 ticks in each state —
 * Session View with no song, the song screen stopped, playing, and the song
 * playing while Session View shows (an edit out in another view). A report
 * for the refactor's "optimized", compared by hand with the numbers before
 * it; it never fails on a number. tests/bench/run.sh prints it too. */
import { rig, bootSong, step, finish } from './_song_rig.mjs';
let fakeNow = 1_000_000;
Date.now = () => Math.floor(fakeNow);

async function main() {
const r = await bootSong();
const { S, chord } = r;
const N = -1;
const dsp = rig.dsp;
let rev = 1, seq = 1;
const digest = () => { dsp.song_digest = [rev, 96, 0, 0, 0, 0, 0, 0, seq, 0].join(' ') + '|'; };
dsp.song_sr = '2|1:0:32:0:7:0.0.0.-1.-1.-1.-1.-1:0;2:64:32:0:3:1.1.-1.-1.-1.-1.-1.-1:0;';
dsp.song_cs = new Array(128).fill(16).join(' ');
dsp.song_ms = '0 0 0 0 0 0'; dsp.song_pa = '0|'; dsp.song_sq = '0 0 0 0 0'; dsp.song_comps = '0 0|'; dsp.song_pos = '0 0 0';
digest();
let calls = 0;
const keys = new Map();
{
    const base = globalThis.host_module_get_param;
    globalThis.host_module_get_param = (k) => { calls++; const g = String(k).replace(/\d+/g, '#'); keys.set(g, (keys.get(g) || 0) + 1); return base(k); };
}
const tickN = (n) => { for (let i = 0; i < n; i++) { fakeNow += 10.64; globalThis.tick(); } };
const measure = (name, setup) => {
    setup && setup();
    tickN(40);
    calls = 0; keys.clear();
    tickN(400);
    const song = [...keys.entries()].filter(([k]) => /^song_|_active_clip|state_snapshot/.test(k));
    const sc = song.reduce((a, [, v]) => a + v, 0);
    const top = song.sort((a, b) => b[1] - a[1]).map(([k, v]) => k + ' ' + (v / 400).toFixed(3)).join(', ');
    console.log(`  reads/tick ${name.padEnd(30)} all ${(calls / 400).toFixed(3)}  song ${(sc / 400).toFixed(3)}  ${top}`);
};
step('the reads are counted', () => {
    console.log('song bench, UI reads (per tick, 400 ticks each):');
    measure('Session View, no song');
    measure('song screen, stopped', () => chord());
    measure('song screen, playing', () => { S.playing = true; dsp.song_pos = '1 8 0'; });
    measure('Session View, song playing', () => chord());
    S.playing = false; dsp.song_pos = '0 0 0';
    /* a song edit left unanswered (Delete + a step), then Session View */
    measure('Session View, an edit out', () => {
        chord(); tickN(10);
        r.cc(119, 127); r.stepDown(0); r.stepUp(0); r.cc(119, 0); tickN(2);
        chord();
    });
});
finish('song bench: UI reads');
}
main();
