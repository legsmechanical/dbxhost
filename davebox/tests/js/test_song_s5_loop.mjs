/* tests/js/test_song_s5_loop.mjs — the song's loop gesture and the section bars knob,
 * through the real dispatch. */
import { rig, bootSong, step, assert, finish, SHIFT } from './_song_rig.mjs';

const LOOP = 58, DELETE = 119, K1 = 71, K2 = 72;
const DARK_BLUE = 95;

async function main() {
const { S, hc, cc, note, tick, chord, frame, prompt, stepDown, stepUp, padFor, sideFor, take } = await bootSong();
const json = (x) => JSON.stringify(x);
const cell = 'x.x.x.x.x.x.x.x';
const lens = [4, 2, 1].concat(new Array(13).fill(1)).join('.');
rig.dsp.song_digest = `5 6 0 0 0 0 0|${lens}`;
rig.dsp.song_page_0 = [0, 1, 2, 0, 1, 2].map((s) => `${s}:0:0:${cell};`).join('');
rig.dsp.song_pos = '0 0 0 0 -1';
tick(2);
chord();
tick(9);
assert(S.songView && S.song.count === 6, 'setup: view ' + S.songView + ', sections ' + S.song.count);
const stepTap = (i) => { stepDown(i); stepUp(i); };
const loopDown = () => cc(LOOP, 127);
const loopUp = () => { cc(LOOP, 0); tick(); };
const spin = (k, n) => { for (let i = 0; i < Math.abs(n); i++) for (let j = 0; j < 4; j++) cc(k, n > 0 ? 1 : 127); tick(); };

step('⭐⭐ hold Loop, tap first then last: one range, and the loop is on', () => {
    take();
    loopDown(); stepTap(2); stepTap(4);
    assert(take().length === 0, 'wrote before release');
    loopUp();
    assert(json(take()) === json([['song_loop', '2 4'], ['song_loop_on', '1']]), 'keys');
    assert(S.song.loopSet && S.song.loopOn && S.song.loopA === 2 && S.song.loopB === 4, 'mirror');
    assert(!S.performanceMode && !S.perfViewLocked, 'Performance Mode stayed shut');
});

step('⭐ the steps show the loop: dim outside, blue inside', () => {
    S.screenDirty = true; tick(3);
    assert(rig.leds.get(16 + 1) === DARK_BLUE, 'outside: ' + rig.leds.get(17));
    assert(rig.leds.get(16 + 3) === hc.Blue, 'inside: ' + rig.leds.get(19));
    assert(rig.leds.get(16 + 5) === DARK_BLUE, 'outside after: ' + rig.leds.get(21));
    assert(rig.leds.get(16 + 7) === 0, 'empty stays dark');
});

step('⭐ the Loop button is lit while the loop is on', () => {
    S.screenDirty = true; tick(12);
    assert(rig.btn.get(LOOP) === hc.White, 'on: ' + rig.btn.get(LOOP));
    loopDown(); loopUp(); S.screenDirty = true; tick(12);
    assert(rig.btn.get(LOOP) !== hc.White, 'off: ' + rig.btn.get(LOOP));
    loopDown(); loopUp(); take();
});

step('⭐ a step tap inside the hold does not select', () => {
    assert(S.song.sel === 0, 'selection unchanged: ' + S.song.sel);
});

step('⭐⭐ a Loop tap toggles it and keeps the range', () => {
    take();
    loopDown(); loopUp();
    assert(json(take()) === json([['song_loop_on', '0']]), 'off');
    assert(!S.song.loopOn && S.song.loopSet && S.song.loopA === 2, 'range kept');
    S.screenDirty = true; tick(3);
    assert(rig.leds.get(16 + 1) === hc.Blue, 'off: nothing is dim');
    loopDown(); loopUp();
    assert(json(take()) === json([['song_loop_on', '1']]), 'on');
});

step('⭐ one tap in the hold = a one-section loop, tapped backwards is sorted', () => {
    take();
    loopDown(); stepTap(3); loopUp();
    assert(json(take()) === json([['song_loop', '3 3']]), 'one section');
    loopDown(); stepTap(5); stepTap(1); loopUp();
    assert(json(take()) === json([['song_loop', '1 5']]), 'sorted');
});

step('⭐ a step past the song is not a range', () => {
    take();
    loopDown(); stepTap(9); loopUp();
    assert(json(take()) === json([['song_loop_on', '0']]), 'it was a plain tap: ' + json(take()));
    loopDown(); loopUp(); take();
});

step('⭐⭐ Delete + Loop clears, and its release does not toggle', () => {
    take();
    cc(DELETE, 127); loopDown(); loopUp(); cc(DELETE, 0);
    assert(json(take()) === json([['song_loop_clear', '']]), 'keys');
    assert(!S.song.loopSet && !S.song.loopOn, 'mirror');
    assert((S.actionPopupLines || []).join('/') === 'SONG LOOP/CLEARED', 'the release spoke over it: ' + S.actionPopupLines);
});

step('⭐ a Loop tap with no loop writes nothing and says how', () => {
    take();
    loopDown(); loopUp();
    assert(take().length === 0, 'wrote');
    assert((S.actionPopupLines || []).join('/').includes('HOLD LOOP'), 'popup: ' + S.actionPopupLines);
});

step('⭐⭐ held step + K1 sets the section\'s bars, from its length', () => {
    take();
    stepDown(0); spin(K1, 1);
    assert(json(take()) === json([['song_b0', '5']]), 'auto 4 + 1');
    spin(K1, -1);
    assert(json(take()) === json([['song_b0', '4']]), 'down');
    assert(S.song.sec[0].bars === 4, 'mirror');
    stepUp(0);
    assert(S.song.sel === 0, 'still section 1');
    assert(take().every(([k]) => k !== 'song_sel'), 'a hold that turned a knob does not select');
});

step('⭐ below 1 bar is AUTO', () => {
    S.song.sec[1].bars = 1; take();
    stepDown(1); spin(K1, -1);
    assert(json(take()) === json([['song_b1', '0']]), 'to auto');
    const p = prompt();
    assert(p && JSON.stringify(p).includes('AUTO'), 'prompt: ' + JSON.stringify(p));
    stepUp(1); take();
});

step('⭐ other knobs do nothing while a step is held', () => {
    rig.writes.length = 0;
    stepDown(0); spin(K2, 2); stepUp(0);
    assert(rig.writes.filter(([k]) => !/^song_sel/.test(k)).length === 0, json(rig.writes));
});

step('⭐ a side button + K1 with no step held sets nothing', () => {
    take();
    cc(sideFor(1), 127); spin(K1, 2); cc(sideFor(1), 0); tick();
    assert(take().length === 0, 'wrote: ' + json(rig.writes));
});

finish('song S5 — loop gesture and bars');
}
main().catch((e) => { console.error(e && e.stack ? e.stack : e); process.exit(1); });
