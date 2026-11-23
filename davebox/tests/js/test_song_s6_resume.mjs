/* tests/js/test_song_s6_resume.mjs — an ended song in Song mode: the blinking
 * step, a tap on it, a tap on any other, through the real dispatch. */
import { readFileSync } from 'node:fs';
import { rig, bootSong, step, assert, finish } from './_song_rig.mjs';

async function main() {
const { S, song, hc, tick, chord, header, stepDown, stepUp, take } = await bootSong();
const editops = await import('../../ui/ui_editops.mjs');
const json = (x) => JSON.stringify(x);
const cell = 'x.x.x.x.x.x.x.x';
rig.dsp.song_digest = `5 4 0 0 0 0 0|${new Array(16).fill(2).join('.')}`;
rig.dsp.song_page_0 = [0, 1, 2, 3].map((s) => `${s}:0:0:${cell};`).join('');
rig.dsp.song_pos = '1 0 0 2 -1';
tick(2);
chord();
tick(9);
assert(S.songView && S.song.count === 4, 'setup');
const pos = (p) => { rig.dsp.song_pos = p; S.song.jump = -9; tick(3); };
const stepTap = (i) => { stepDown(i); stepUp(i); };
const colors = (i) => {
    const seen = new Set();
    for (const ms of [0, 220]) { S.clockMs = ms; seen.add(song.songStepColor(i)); }
    return seen;
};

step('⭐⭐ ended: the step where the song would be blinks white and dark', () => {
    S.playing = true;
    pos('2 2 0 2 -1');
    assert(S.song.ended && !S.song.run, 'mirror');
    const c = colors(2);
    assert(c.has(hc.White) && c.has(0) && c.size === 2, 'colours: ' + [...c]);
    assert(song.songStepColor(0) === hc.Blue, 'the others stay blue');
});

step('⭐ the header says it ended and where', () => {
    const h = header();
    assert(h && h.includes('END S3'), 'header: ' + h);
});

step('⭐⭐ a tap on the blinking step writes song_resume', () => {
    take();
    stepTap(2);
    assert(json(take()) === json([['song_resume', '2']]), 'keys');
    assert(S.song.resuming && S.song.sel === 2, 'mirror');
});

step('⭐ waiting for the bar it blinks with blue, and says so', () => {
    pos('3 2 0 2 -1');
    const c = colors(2);
    assert(c.has(hc.White) && c.has(hc.Blue), 'colours: ' + [...c]);
    const h = header();
    assert(h && h.includes('RESUME S3'), 'header: ' + h);
});

step('⭐⭐ a tap on any other step writes song_jump', () => {
    pos('2 2 0 2 -1');
    take();
    stepTap(0);
    assert(json(take()) === json([['song_jump', '0']]), 'keys');
    assert(!S.song.resuming && S.song.jump === 0, 'mirror');
});

step('⭐ past the end nothing blinks and a tap only selects', () => {
    pos('0 0 0 0 -1');
    assert(!S.song.ended && !S.song.run, 'mirror');
    for (let i = 0; i < 4; i++) assert(song.songStepColor(i) === hc.Blue, 'step ' + i);
    take();
    stepTap(3);
    assert(json(take()) === json([['song_sel', '3']]), 'keys');
});

step('⭐ stopped with a stale ended mirror: a tap does not resume', () => {
    S.playing = false;
    pos('2 1 0 2 -1');
    take();
    stepTap(1);
    assert(json(take()) === json([['song_sel', '1']]), 'keys');
    pos('0 0 0 0 -1');
});

step('⭐⭐ moving to a silent track starts its empty clip without ending the song', () => {
    S.playing = true; S.sessionView = false; S.activeTrack = 0;
    S.trackClipPlaying[1] = false; S.trackWillRelaunch[1] = false; S.trackQueuedClip[1] = -1;
    S.trackActiveClip[1] = 0; S.clipNonEmpty[1][0] = false;
    rig.writes.length = 0;
    editops._switchActiveTrack(1);
    const keys = rig.writes.map(([k]) => k);
    assert(keys.includes('t1_launch_keep'), 'no kept launch: ' + keys.join(' '));
    assert(!keys.includes('t1_launch_clip'), 'a hand launch was sent');
    S.playing = false; S.sessionView = true; S.activeTrack = 0;
});

step('⭐ the files that launch by themselves never send the hand launch key', () => {
    for (const f of ['ui_audio_rec', 'ui_dsp_bridge', 'ui_editops']) {
        const src = readFileSync('ui/' + f + '.mjs', 'utf8');
        assert(!src.includes("_launch_clip'"), f + ' sends _launch_clip');
    }
});

finish('song slice 6: ended and resume');
}
main();
