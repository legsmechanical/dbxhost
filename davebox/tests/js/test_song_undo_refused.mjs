/* tests/js/test_song_undo_refused.mjs — a refused song Undo or Redo leaves
 * the button as it was. The press turns the button at once (Undo becomes
 * Redo), before the engine answers; a refusal where the engine kept the step
 * (TRY AGAIN) turns it back, so the next press sends it again, and one where
 * the engine holds no step (NOTHING LEFT) takes the song's step off the
 * button instead of leaving Undo and Redo to alternate, each refused. */
import { rig, bootSong, step, assert, finish, SHIFT } from './_song_rig.mjs';

async function main() {
const r = await bootSong();
const { S, cc, tick } = r;
const C = await import('../../ui/ui_constants.mjs');
const q = await import('../../ui/ui_song_queue.mjs');
const UNDO = C.MoveUndo;
let jseq = 0, udSeq = 0, jerr = 0, rev = 1;
const digest = () => `${rev} 16 0 0 0 0 0 ${jerr} ${jseq} ${udSeq} 2|`;
const kinds = () => 'undoJs=' + (S.undoJs && S.undoJs.kind) + ' redoJs=' + (S.redoJs && S.redoJs.kind);
const sentKey = (k) => rig.writes.some(([w]) => w === k);
const answer = (err) => { jseq++; jerr = err; rig.dsp.song_digest = digest(); tick(8); };
rig.dsp.song_sq = '0 0 0 0 0';
rig.dsp.song_sr = '1|1:0:16:0:1:0.-1.-1.-1.-1.-1.-1.-1:0;';
rig.dsp.song_digest = digest();
rig.dsp.song_pos = '0 0 0';
r.chord();
tick(8);
/* an edit answered: its undo step is the song's */
const songStep = () => {
    q.songEdit('CAN NOT COLOR', 'song_color', '0 3');
    tick(8);
    jseq++; udSeq++; rev++; jerr = 0; rig.dsp.song_digest = digest();
    tick(8);
};
songStep();
step('setup: the Undo button holds the song step', () => assert(S.songView && S.undoJs && S.undoJs.kind === 'song', kinds()));

step('Undo refused TRY AGAIN: the button still holds Undo, and a second press sends it', () => {
    rig.writes.length = 0;
    cc(UNDO, 127); cc(UNDO, 0); tick(8);
    assert(sentKey('song_undo'), JSON.stringify(rig.writes));
    answer(19);
    assert(S.undoJs && S.undoJs.kind === 'song' && !S.redoJs && S.undoAvailable && !S.redoAvailable, kinds());
    rig.writes.length = 0;
    cc(UNDO, 127); cc(UNDO, 0); tick(8);
    assert(sentKey('song_undo'), 'the second press sent nothing: ' + JSON.stringify(rig.writes));
    answer(0);                                           /* (now done) */
    assert(S.redoJs && S.redoJs.kind === 'song', kinds());
});

step('Redo refused TRY AGAIN: the button still holds Redo', () => {
    rig.writes.length = 0;
    cc(SHIFT, 127); cc(UNDO, 127); cc(UNDO, 0); cc(SHIFT, 0); tick(8);
    assert(sentKey('song_redo'), JSON.stringify(rig.writes));
    answer(19);
    assert(S.redoJs && S.redoJs.kind === 'song' && !S.undoJs && S.redoAvailable && !S.undoAvailable, kinds());
});

step('Redo refused NOTHING LEFT: the song step leaves the button', () => {
    rig.writes.length = 0;
    cc(SHIFT, 127); cc(UNDO, 127); cc(UNDO, 0); cc(SHIFT, 0); tick(8);
    answer(20);
    assert(!S.undoJs && !S.redoJs && !S.undoAvailable && !S.redoAvailable, kinds());
});

step('control: an Undo done turns the button to Redo', () => {
    songStep();
    cc(UNDO, 127); cc(UNDO, 0); tick(8);
    answer(0);
    assert(S.redoJs && S.redoJs.kind === 'song' && !S.undoJs, kinds());
});

finish('test_song_undo_refused');
}
main();
