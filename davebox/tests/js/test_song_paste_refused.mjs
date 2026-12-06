/* tests/js/test_song_paste_refused.mjs — a refused paste leaves the copy
 * source where it was. With Copy held, a paste moves the source at once (an
 * Extend before it pushes it on by the pasted length), before the engine
 * answers; refused, the source goes back, so the next paste copies the
 * region that was copied and not the one now at its old place. Control: a
 * paste done keeps the move. */
import { rig, bootSong, step, assert, finish, COPY, JOG } from './_song_rig.mjs';

async function main() {
const r = await bootSong();
const { S, cc, tick, stepDown, stepUp } = r;
let jseq = 0, udSeq = 0, jerr = 0, rev = 1;
const digest = () => `${rev} 32 0 0 0 0 0 ${jerr} ${jseq} ${udSeq} 0|`;
const pastes = () => rig.writes.filter(([k]) => k === 'song_paste').map(([, v]) => v);
const answer = (err) => { jseq++; jerr = err; rig.dsp.song_digest = digest(); tick(40); };
rig.dsp.song_sq = '0 0 0 0 0';
/* A: unique, bar 1 (0..16); B: linked S2, bar 2 (16..32) */
rig.dsp.song_sr = '2|1:0:16:1:1:-1.-1.-1.-1.-1.-1.-1.-1:0;2:16:16:0:1:1.-1.-1.-1.-1.-1.-1.-1:0;';
rig.dsp.song_digest = digest();
rig.dsp.song_pos = '0 0 0';
r.chord(); tick(8);
step('setup: the song screen, two regions', () => assert(S.songView && S.song.sr.length === 2, JSON.stringify(S.song.sr)));

cc(COPY, 127); tick();
stepDown(0); stepUp(0);
step('setup: A copied', () => assert(S.copySrc && S.copySrc.start === 0, JSON.stringify(S.copySrc)));

step('an Extend paste of A at its own start, refused: the source is A again', () => {
    stepDown(0); stepUp(0);
    assert(S.songDlg && S.songDlg.kind === 'paste' && S.songDlg.sel === 1, JSON.stringify(S.songDlg));
    rig.writes.length = 0;
    cc(JOG, 127); cc(JOG, 0); tick(8);
    assert(pastes().join() === '0 0 1 0', JSON.stringify(rig.writes));
    assert(S.copySrc && S.copySrc.start === 16, 'setup: the paste did not move the source on: ' + JSON.stringify(S.copySrc));
    answer(10);
    assert(S.copySrc && S.copySrc.start === 0, 'the source stayed moved: ' + JSON.stringify(S.copySrc));
});

step('...so the next paste (into the gap at bar 5) copies A', () => {
    rig.writes.length = 0; jerr = 0;
    stepDown(4); stepUp(4); tick(8);
    assert(pastes().join() === '0 64 0 0', JSON.stringify(pastes()));
    answer(0);
});

step('control: an Extend paste done keeps the source moved on', () => {
    stepDown(0); stepUp(0);
    rig.writes.length = 0;
    cc(JOG, 127); cc(JOG, 0); tick(8);
    assert(pastes().join() === '0 0 1 0', JSON.stringify(rig.writes));
    answer(0);
    assert(S.copySrc && S.copySrc.start === 16, JSON.stringify(S.copySrc));
});
cc(COPY, 0); tick();

finish('test_song_paste_refused');
}
main();
