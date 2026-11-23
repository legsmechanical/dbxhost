/* tests/js/test_song_s4_play.mjs — song playback from the surface, through the
 * real dispatch: what Play and a step tap write, in Song mode and outside it,
 * and what the steps and the screen show from the engine's position. */
import { rig, bootSong, step, assert, finish, SHIFT, NOTE_SESSION } from './_song_rig.mjs';

const PLAY = 85;

async function main() {
const { S, song, hc, cc, tick, chord, header, list, stepDown, stepUp, padFor, sideFor, note } = await bootSong();
const writes = () => { const w = rig.writes.filter(([k, v]) => /^song_/.test(k) || k === 'transport'); rig.writes.length = 0; return w; };
const json = (x) => JSON.stringify(x);
const play = () => { cc(PLAY, 127); cc(PLAY, 0); };
const lens = new Array(16).fill(2).join('.');
const cell = 'x.x.x.x.x.x.x.x';
rig.dsp.song_digest = `5 3 1 0 0 0 0|${lens}`;
rig.dsp.song_page_0 = `0:0:0:${cell};1:0:0:${cell};2:0:0:${cell};`;
rig.dsp.song_pos = '0 0 0 0 -1';
const poll = () => tick(9);
tick(2);

step('⭐ Play in Session View writes the plain transport, never the song', () => {
    S.playing = false; S.sessionView = true;
    rig.writes.length = 0;
    play();
    const w = writes();
    assert(w.length === 1 && w[0][0] === 'transport' && w[0][1] === 'play', json(w));
});

step('⭐ Play in Track View is unchanged too', () => {
    S.playing = false; S.sessionView = false;
    S.trackClipPlaying[0] = true;
    rig.writes.length = 0;
    play();
    const w = writes();
    S.trackClipPlaying[0] = false;
    S.sessionView = true;
    assert(w.length === 1 && w[0][0] === 'transport' && w[0][1] === 'play', json(w));
});

chord();
assert(S.songView, 'setup: Song mode');
poll();
assert(S.song.count === 3 && S.song.sel === 1, 'setup: the mirror holds the song');

step('⭐⭐ Play in Song mode writes song_play with the selected section', () => {
    S.playing = false;
    rig.writes.length = 0;
    play();
    assert(json(writes()) === json([['song_play', '1']]), 'play');
});

step('⭐ Play while playing is the ordinary Stop', () => {
    S.playing = true;
    rig.writes.length = 0;
    play();
    assert(json(writes()) === json([['transport', 'stop']]), 'stop');
});

step('⭐ Shift + Play restarts from the selected section', () => {
    S.playing = true;
    rig.writes.length = 0;
    cc(SHIFT, 127); play(); cc(SHIFT, 0);
    assert(json(writes()) === json([['song_play', '1']]), 'restart');
});

step('⭐ a step tap while stopped selects', () => {
    S.playing = false;
    rig.writes.length = 0;
    stepDown(2); stepUp(2);
    assert(json(writes()) === json([['song_sel', '2']]), 'select');
    assert(S.song.sel === 2, 'mirror');
    stepDown(1); stepUp(1);
    rig.writes.length = 0;
});

step('⭐ the engine position reaches the mirror, the steps and the screen', () => {
    rig.dsp.song_pos = '1 0 0 2 -1';
    poll();
    assert(S.song.run && S.song.cur === 0 && S.song.bars === 2, 'mirror');
    S.screenDirty = true; tick(2);
    assert(rig.leds.get(16) === hc.White, 'playing step is white: ' + rig.leds.get(16));
    assert(rig.leds.get(17) === hc.Blue, 'other section is blue: ' + rig.leds.get(17));
    assert(rig.leds.get(19) === 0, 'empty is dark');
    assert(/S1 B1\/2/.test(header() || ''), 'header: ' + header());
    const rows = list().rows || list().items;
    assert(rows && String(rows[0].label).startsWith('01>'), 'the playing row is marked: ' + (rows && rows[0].label));
    assert(!String(rows[1].label).includes('>'), 'only the playing row');
});

step('⭐ the playing step stays white until the bar before a change, then blinks', () => {
    S.clockMs = 0;
    assert(song.songStepColor(0) === hc.White, 'steady in the first of two bars');
    S.clockMs = 220;
    assert(song.songStepColor(0) === hc.White, 'steady on the other phase too');
    rig.dsp.song_pos = '1 0 1 2 -1';
    poll();
    const seen = new Set();
    for (const ms of [0, 220]) { S.clockMs = ms; seen.add(song.songStepColor(0)); }
    assert(seen.has(hc.White) && seen.size === 2, 'blinks in the last bar: ' + [...seen]);
    rig.dsp.song_pos = '1 0 0 2 2';
    poll();
    seen.clear();
    for (const ms of [0, 220]) { S.clockMs = ms; seen.add(song.songStepColor(0)); }
    assert(seen.size === 2, 'blinks while a jump waits');
    rig.dsp.song_pos = '1 0 0 2 -1';
    poll();
});

step('⭐⭐ a step tap while the song plays jumps, decided on release', () => {
    S.playing = true;
    rig.writes.length = 0;
    stepDown(2);
    assert(writes().length === 0, 'the press wrote');
    S.playing = true;
    stepUp(2);
    assert(json(writes()) === json([['song_jump', '2']]), 'jump');
    assert(S.song.sel === 2, 'the tap selects too');
});

step('⭐ holding a step still assigns while the song plays, with no jump', () => {
    S.playing = true;
    rig.writes.length = 0;
    stepDown(1);
    cc(sideFor(3), 127); cc(sideFor(3), 0);
    S.playing = true;
    stepUp(1);
    const w = writes();
    assert(json(w) === json([['song_s1', '3']]), json(w));
});

step('⭐ a pad while held picks a clip while playing, with no jump', () => {
    S.playing = true;
    rig.writes.length = 0;
    stepDown(0);
    note(padFor(4, 2), 100); note(padFor(4, 2), 0);
    S.playing = true;
    stepUp(0);
    const w = writes();
    assert(w.length === 1 && /^song_c0_4$/.test(w[0][0]), json(w));
});

step('the position goes when the song stops', () => {
    rig.dsp.song_pos = '0 0 0 0 -1';
    poll();
    S.screenDirty = true; tick(2);
    assert(!S.song.run && rig.leds.get(16) === hc.Blue, 'no white step: ' + rig.leds.get(16));
    assert(!/ B\d/.test(header() || ''), 'header: ' + header());
});

step('an empty song leaves Play to the transport', () => {
    S.song.count = 0; S.song.sec = [];
    S.playing = false;
    rig.writes.length = 0;
    play();
    const w = writes();
    assert(w.length === 1 && w[0][0] === 'transport', json(w));
});

step('leaving Song mode: Play is plain again', () => {
    cc(NOTE_SESSION, 127); cc(NOTE_SESSION, 0); tick(2);
    assert(!S.songView, 'left');
    S.song.count = 3;
    S.playing = false;
    rig.writes.length = 0;
    play();
    const w = writes();
    assert(w.length === 1 && w[0][0] === 'transport' && w[0][1] === 'play', json(w));
});

finish('Song mode playback from the surface');
}
main();
