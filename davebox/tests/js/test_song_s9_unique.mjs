/* tests/js/test_song_s9_unique.mjs — the unique-section gestures through the
 * real input path: chord, step colour, relink confirm, opening a section's clip. */
import { rig, bootSong, step, assert, finish } from './_song_rig.mjs';

async function main() {
const r = await bootSong();
const { S, hc, cc, note, tick, chord, stepDown, stepUp, padFor, sideFor, take, song } = r;
const SHIFT = 49, JOG = 3, JOG_TURN = 14;
const digest = (rev, n) => { rig.dsp.song_digest = `${rev} ${n} 0 0 0 0 0|` + new Array(16).fill(1).join('.'); };
const page = (cells) => { rig.dsp.song_page_0 = cells.join(';') + ';'; };
const pollN = (n) => { for (let i = 0; i < n; i++) { S.songEditMs = -1e9; song.songPoll((k) => host_module_get_param(k)); tick(); } };

digest(1, 2); page(['2:0:0:x.x.x.x.x.x.x.x', '3:0:0:x.x.x.x.x.x.x.x']);
rig.dsp.song_uniq_state = '0 0 7';
rig.dsp.song_pos = '0 0 0 0 -1';
chord(); pollN(2); take();

step('Shift + a step alone does nothing', () => {
    cc(SHIFT, 127); stepDown(1); stepUp(1); cc(SHIFT, 0); tick();
    assert(take().length === 0, 'it wrote');
    assert(S.song.sel === 0, 'it selected');
});

step('⭐ held step + Shift + side makes it unique, in either press order', () => {
    stepDown(0); cc(SHIFT, 127); cc(sideFor(0), 127); cc(sideFor(0), 0); cc(SHIFT, 0); stepUp(0);
    assert(take().some(([k]) => k === 'song_uniq0'), 'no song_uniq0');
    rig.dsp.song_uniq_state = '0 0 8';
    digest(2, 2); page(['2:1:1:x.x.x.x.x.x.x.x', '3:0:0:x.x.x.x.x.x.x.x']);
    pollN(2);
    assert(S.song.sec[0].uniq === 1 && S.song.uqWant === -1, 'the mirror did not take it');
    take();
    cc(SHIFT, 127); stepDown(1); cc(sideFor(0), 127); cc(sideFor(0), 0); stepUp(1); cc(SHIFT, 0); tick();
    assert(take().some(([k]) => k === 'song_uniq1'), 'Shift first did not work');
    rig.dsp.song_uniq_state = '0 4 9'; pollN(2);
    assert(S.song.uqWant === -1 && !S.song.sec[1].uniq, 'a refusal left it waiting');
});

step('a row not ready yet is asked for again', () => {
    stepDown(1); cc(SHIFT, 127); cc(sideFor(0), 127); cc(sideFor(0), 0); cc(SHIFT, 0); stepUp(1); take();
    rig.dsp.song_uniq_state = '0 5 10'; pollN(1);
    assert(take().filter(([k]) => k === 'song_uniq1').length === 1, 'no retry');
    rig.dsp.song_uniq_state = '0 0 11'; pollN(1); take();
    assert(S.song.uqWant === -1, 'still waiting');
});

step('a unique step is purple', () => assert(song.songStepColor(0) === hc.Purple, 'colour ' + song.songStepColor(0)));

step('a scene or a clip cannot be assigned to it', () => {
    stepDown(0); cc(sideFor(1), 127); cc(sideFor(1), 0);
    note(padFor(2, 1), 100); note(padFor(2, 1), 0); stepUp(0);
    assert(take().length === 0, 'it wrote');
});

step('⭐ the chord on a unique section asks, and OK relinks', () => {
    stepDown(0); cc(SHIFT, 127); cc(sideFor(0), 127); cc(sideFor(0), 0); cc(SHIFT, 0); stepUp(0); tick();
    assert(S.songConfirm && S.songConfirm.kind === 'relink', 'no confirm');
    assert(take().length === 0, 'wrote before OK');
    cc(JOG_TURN, 127); cc(JOG, 127); cc(JOG, 0); tick();
    assert(take().some(([k]) => k === 'song_link0'), 'no song_link0');
    assert(!S.song.sec[0].uniq, 'mirror still unique');
    digest(3, 2); page(['2:1:1:x.x.x.x.x.x.x.x', '3:0:0:x.x.x.x.x.x.x.x']); pollN(2); take();
});

step('⭐ stopped, a lit pad opens that section\'s hidden clip in Track View', () => {
    S.playing = false;
    S.sceneRow = 0;
    rig.dsp.t3_c17_steps = '0000010000000000'.padEnd(256, '0');
    rig.dsp.t3_c17_length = '16';
    rig.dsp.t3_c17_tps = '24';
    rig.dsp.t3_c17_pfx_snapshot = new Array(55).fill('1').join(' ');   /* a real snapshot reaches every per-clip mirror */
    S.trackCurrentPage[3] = 1;            /* left there by a longer clip */
    note(padFor(3, 2), 100); tick();
    assert(S.trackCurrentPage[3] === 0, 'opened on page ' + S.trackCurrentPage[3]);
    assert(rig.writes.some(([k, v]) => k === 'song_focus' && v === '0 3'), 'no song_focus');
    assert(!S.songView && !S.sessionView, 'not in Track View');
    assert(S.activeTrack === 3 && S.trackActiveClip[3] === 17, 'clip ' + S.trackActiveClip[3]);
    note(padFor(3, 2), 0); tick();
    rig.writes.length = 0;
    stepDown(5); tick(); stepUp(5); tick(3);
    assert(rig.writes.some(([k]) => k === 't3_c17_step_5_clear'), 'a tap did not reach the hidden clip');
    rig.writes.length = 0;
    /* stopped, the engine has moved the track off a released row */
    rig.dsp.t3_active_clip = '2';
    song.songPollMs('0 0 0 0');
    assert(S.trackActiveClip[3] === 2, 'the UI stayed on a released row: ' + S.trackActiveClip[3]);
    chord(); pollN(2);
    assert(S.songView, 'Shift + Note/Session did not return');
});

step('playing, only the playing section opens', () => {
    S.playing = true;
    rig.dsp.song_pos = '1 1 0 1 -1'; pollN(1);
    S.song.sel = 0;
    note(padFor(3, 2), 100); note(padFor(3, 2), 0); tick();
    assert(S.songView, 'it left Song mode');
    S.playing = false;
    rig.dsp.song_pos = '0 0 0 0 -1'; pollN(1);
});

finish('test_song_s9_unique');
}
main();
