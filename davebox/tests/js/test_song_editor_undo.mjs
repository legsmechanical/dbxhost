/* tests/js/test_song_editor_undo.mjs — Undo pressed in the region clip editor
 * while the button holds a song step (here the Make unique that opened the
 * editor: any edit made in the editor takes the button). The step changes
 * the region the editor is open on, so the editor closes first — its exit
 * reaches the engine before the Undo — and the song screen shows the region
 * as the Undo leaves it. Before, the editor stayed open on a hidden row no
 * region played, treating the region as unique. */
import { rig, bootSong, step, assert, finish, JOG, JOG_TURN } from './_song_rig.mjs';

async function main() {
const r = await bootSong();
const { S, cc, tick, stepDown, stepUp, menuTo } = r;
const C = await import('../../ui/ui_constants.mjs');
let jseq = 1, udSeq = 1, jerr = 0, rev = 1;
const digest = () => `${rev} 16 0 0 0 0 0 ${jerr} ${jseq} ${udSeq} 2|`;
const LINKED = '1|1:0:16:0:1:0.-1.-1.-1.-1.-1.-1.-1:0;', UNIQUE = '1|1:0:16:1:1:-1.-1.-1.-1.-1.-1.-1.-1:0;';
rig.dsp.song_sq = '0 0 0 0 0'; rig.dsp.song_sr = LINKED; rig.dsp.song_digest = digest(); rig.dsp.song_pos = '0 0 0';
r.chord(); tick(8);

/* hold the region: its menu, Edit region clips, Make unique first */
stepDown(0); tick(40);
menuTo('edit');
cc(JOG, 127); cc(JOG, 0); tick();
step('setup: the linked-region prompt', () => assert(S.songDlg && S.songDlg.kind === 'editlink', JSON.stringify(S.songDlg)));
cc(JOG_TURN, 1); tick();
cc(JOG, 127); cc(JOG, 0); tick(8);
stepUp(0);
jseq++; udSeq++; rev++; rig.dsp.song_sr = UNIQUE; rig.dsp.song_digest = digest();
tick(16);
step('setup: the editor is open on the unique region, the Undo button holds the Make unique', () => {
    assert(S.songClipEd && !S.songView, JSON.stringify(S.songClipEd));
    assert(S.undoJs && S.undoJs.kind === 'song', JSON.stringify(S.undoJs));
});

step('Undo in the editor: the editor closes, its exit sent before the Undo', () => {
    rig.writes.length = 0;
    cc(C.MoveUndo, 127); cc(C.MoveUndo, 0); tick(8);
    const keys = rig.writes.map(([k, v]) => k + '=' + v);
    const exit = keys.indexOf('song_edit=0 0'), undo = keys.indexOf('song_undo=');
    assert(undo >= 0, 'song_undo not sent: ' + keys.join(' '));
    assert(exit >= 0 && exit < undo, 'the editor\'s exit did not go first: ' + keys.join(' '));
    assert(!S.songClipEd && S.songView, 'the editor is still open');
});

step('the song screen shows the region linked again once the engine has it', () => {
    jseq++; rev++; rig.dsp.song_sr = LINKED; rig.dsp.song_digest = digest();
    tick(40);
    assert(S.song.sr.length === 1 && S.song.sr[0].flags === 0 && S.song.sr[0].slot[0] === 0, JSON.stringify(S.song.sr));
    assert(S.redoJs && S.redoJs.kind === 'song', 'Redo is not the song step\'s');
});

finish('test_song_editor_undo');
}
main();
