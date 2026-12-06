/* tests/js/test_song_undo.mjs — the Undo button in song mode, through the real
 * dispatch. The engine moves the digest's last field (ud_seq) when a song edit
 * becomes its undo step; from then the song owns the button: Undo sends
 * song_undo (never the clip undo_restore), Shift + Undo song_redo, each in
 * its turn behind an unanswered edit. A refusal says why. A later clip edit
 * takes the button back; Clear Song leaves nothing to undo. The engine says
 * whose step it is: a song step read only after a later clip edit (the
 * digest read late) does not take the button back from it. */
import { rig, bootSong, step, assert, finish, SHIFT, JOG, JOG_TURN } from './_song_rig.mjs';

const UNDO = 56;

async function main() {
const r = await bootSong();
const { S, cc, tick, chord, take } = r;
const st = await import('../../ui/ui_state.mjs');

let rev = 1, seq = 1, ud = 0;
const digest = (o) => {
    o = o || {};
    /* o.owner: the engine's word on whose step it is (the digest's last field) */
    rig.dsp.song_digest = [rev, 96, 0, 0, 0, 0, 0, o.err || 0, seq, ud].concat(o.owner === undefined ? [] : [o.owner]).join(' ') + '|';
};
rig.dsp.song_sr = '0|';
const all = () => rig.writes.map(([k]) => k);
const press = (shift) => { if (shift) cc(SHIFT, 127); cc(UNDO, 127); cc(UNDO, 0); if (shift) cc(SHIFT, 0); tick(2); };
const popup = () => (S.actionPopupLines || []).join(' ');

digest();
chord();
tick(4);

step('in song mode, the cue first read is a baseline: nothing on the button from it', () => {
    assert(S.songView, 'song mode');
    assert(!S.undoJs, 'no song unit yet');
});

step('an edit becomes the step (the cue moves): Undo sends song_undo, not undo_restore', () => {
    ud++; digest(); tick(4);
    assert(S.undoJs && S.undoJs.kind === 'song', 'the song owns the button');
    rig.writes.length = 0;
    press(false);
    const w = all();
    assert(w.includes('song_undo') && !w.includes('undo_restore'), JSON.stringify(w));
    assert(/UNDO/.test(popup()), popup());
    seq++; rev++; digest(); tick(4);
});

step('Shift + Undo: song_redo', () => {
    rig.writes.length = 0;
    press(true);
    const w = all();
    assert(w.includes('song_redo') && !w.includes('redo_restore'), JSON.stringify(w));
    seq++; rev++; digest(); tick(4);
});

step('Undo and Redo do not move the cue: still one song step on the button', () => {
    assert(S.undoJs && S.undoJs.kind === 'song', 'the song still owns Undo');
});

step('a refusal says why', () => {
    rig.writes.length = 0;
    press(false);
    assert(all().includes('song_undo'), 'sent');
    seq++; digest({ err: 21 }); tick(4);
    assert(/CAN NOT UNDO/.test(popup()) && /SONG CHANGED/.test(popup()), popup());
    digest(); tick(2);
});

step('Redo behind an unanswered Undo waits its turn', () => {
    ud++; digest(); tick(4);
    rig.writes.length = 0;
    press(false);                                   /* song_undo out, no answer yet */
    press(true);
    tick(4);
    assert(all().filter((k) => k === 'song_undo').length === 1 && !all().includes('song_redo'),
           'Redo went before the Undo was answered: ' + JSON.stringify(all()));
    seq++; rev++; digest(); tick(4);
    assert(all().includes('song_redo'), 'Redo goes once the Undo is answered: ' + JSON.stringify(all()));
    seq++; rev++; digest(); tick(4);
});

step('a clip edit after takes the button back', () => {
    ud++; digest(); tick(4);
    assert(S.undoJs && S.undoJs.kind === 'song', 'song first');
    rig.writes.length = 0;
    st.noteUndoUnit();
    assert(!S.undoJs, 'the clip edit retired the song unit');
    assert(all().includes('song_undo_drop'), 'the engine is told to let the step go: ' + JSON.stringify(all()));
    rig.writes.length = 0;
    press(false);
    assert(all().includes('undo_restore') && !all().includes('song_undo'), JSON.stringify(all()));
});

step('Clear Song: the song step leaves the button', () => {
    ud++; digest(); tick(4);
    assert(S.undoJs && S.undoJs.kind === 'song', 'song step');
    cc(SHIFT, 127); cc(JOG, 127); cc(JOG, 0); cc(SHIFT, 0); tick();
    cc(JOG_TURN, 1); cc(JOG_TURN, 1); cc(JOG, 127); cc(JOG, 0); tick();
    assert((S.songDlg && S.songDlg.kind === 'confirm') && S.songDlg.what === 'clear', 'the confirm');
    cc(JOG_TURN, 127); cc(JOG, 127); cc(JOG, 0); tick();
    assert(all().includes('song_clear'), 'cleared');
    assert(!S.undoJs, 'the song step went with the song');
    rig.writes.length = 0;
    press(false);
    assert(!all().includes('song_undo'), JSON.stringify(all()));
});

step('control: a song step the engine says is the song\'s takes the button (the owner field read)', () => {
    rig.writes.length = 0;
    st.noteUndoUnit();
    ud++; digest({ owner: 2 }); tick(4);
    assert(S.undoJs && S.undoJs.kind === 'song', 'the song\'s own step did not take the button');
    digest(); tick(2);
});

step('a song step read late, after a clip edit the engine saw open later: the button stays the clip\'s', () => {
    st.noteUndoUnit();                              /* the clip edit, heard at once */
    ud++; digest({ owner: 1 }); tick(4);            /* the song step it came after, read now */
    assert(!S.undoJs, 'the late song step took the button: ' + JSON.stringify(S.undoJs && S.undoJs.kind));
    rig.writes.length = 0;
    press(false);
    assert(all().includes('undo_restore') && !all().includes('song_undo'), JSON.stringify(all()));
    digest(); tick(2);
});

finish('song_undo');
}
main();
