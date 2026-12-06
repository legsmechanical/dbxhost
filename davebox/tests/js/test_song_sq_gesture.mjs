/* tests/js/test_song_sq_gesture.mjs — recording Session into the song, from
 * the real gesture: in Session View [Shift]+[Record] asks RECORD CLIPS TO
 * SONG? (drawn, starting on Layer), the jog picks Overwrite, a click sends
 * song_sq with it, the Record LED blinks until it records and is solid while
 * it does, [Shift]+[Record] again ends it, and its answer is said (and its
 * undo step is the Undo button's). [Back] cancels with nothing sent; a
 * refusal says why. Control: in Track View the chord does not ask (step
 * record keeps it). */
import { rig, bootSong, step, assert, finish, JOG, JOG_TURN, BACK, SHIFT } from './_song_rig.mjs';

const REC = 86;

async function main() {
const r = await bootSong();
const { S, cc, tick, frame } = r;
const sqm = await import('../../ui/ui_song_sq.mjs');
const edit = await import('../../ui/ui_song_edit.mjs');
const IF = await import('/data/UserData/schwung/shared/input_filter.mjs');
const BLINK_8TH = 13;
const shiftRec = () => { cc(SHIFT, 127); cc(REC, 127); cc(REC, 0); cc(SHIFT, 0); tick(); };
const sent = (k) => rig.writes.filter(([w]) => w === k);
const header = () => {
    const h = frame().filter((x) => x.fam === 'KitHeaderParamPages' || x.fam === 'KitHeader').pop();
    return h ? JSON.stringify(h.d) : '';
};
const polls = (n) => tick(8 * (n || 1));                 /* (a few polls) */
let udSeq = 0, jseq = 0;
const digest = (owner) => `0 0 0 0 0 0 0 0 ${jseq} ${udSeq} ${owner}|`;
const clean = () => {
    S.songDlg = null; S.songView = false; S.songClipEd = null; S.sessionView = true;
    S.actionPopupLines = [];
    tick(4); rig.writes.length = 0;
};
rig.dsp.song_sq = '0 0 0 0 0';
rig.dsp.song_digest = digest(2);
polls(2);                                                /* (the baselines) */

step('control: in Track View the chord does not ask', () => {
    clean();
    S.sessionView = false;
    shiftRec();
    assert(!S.songDlg || S.songDlg.kind !== 'sqrec', 'Track View asked RECORD CLIPS TO SONG?');
    if (S.stepRecActive) { cc(REC, 127); cc(REC, 0); tick(); }   /* (leave step record) */
    S.sessionView = true;
});

step('Session View: [Shift]+[Record] asks, starting on Layer', () => {
    clean();
    shiftRec();
    assert(S.songDlg && S.songDlg.kind === 'sqrec' && S.songDlg.sel === 0, 'no prompt on Layer: ' + JSON.stringify(S.songDlg));
    assert(!S.stepRecActive, 'step record opened in Session View');
    assert(/RECORD CLIPS TO SONG\?/.test(header()), 'the prompt is not drawn: ' + header());
});

step('[Back] cancels, nothing sent', () => {
    cc(BACK, 127); cc(BACK, 0); tick(2);
    assert(!S.songDlg, 'still open');
    assert(!sent('song_sq').length, 'sent: ' + JSON.stringify(rig.writes));
});

step('before it, a Make unique answered: its undo step is one that waits for the transport', () => {
    clean();
    const ed = edit;
    S.song.sr = [{ id: 0, start: 0, len: 16, flags: 0, tracks: 1, slot: [0, -1, -1, -1, -1, -1, -1, -1], color: 0 }];
    ed.doUnique(0);
    polls(2);
    assert(sent('song_unique').length === 1, 'setup: song_unique not sent: ' + JSON.stringify(rig.writes));
    jseq++; udSeq++;
    rig.dsp.song_digest = digest(2);
    polls(2);
    assert(S.song.udJob === true, 'setup: the Make unique step is not a job\'s');
    S.song.sr = [];
    S.actionPopupLines = [];
});

step('the jog picks Overwrite, a click sends it; the LED blinks while it waits', () => {
    clean();
    shiftRec();
    cc(JOG_TURN, 1); tick();
    assert(S.songDlg.sel === 1, 'the jog did not move to Overwrite');
    cc(JOG, 127); cc(JOG, 0); tick(3);
    assert(!S.songDlg, 'still open');
    const w = sent('song_sq');
    assert(w.length === 1 && w[0][1] === '1', 'song_sq 1 not sent: ' + JSON.stringify(rig.writes));
    assert(sqm.songSqRecLed() === 'wait', 'the LED does not blink while it waits');
    tick(2);
    assert(IF.buttonAnimOf(REC) === BLINK_8TH && rig.btn.get(REC) > 0, 'the Record button is not written blinking: anim '
           + IF.buttonAnimOf(REC) + ' value ' + rig.btn.get(REC));
});

step('recording: the LED is solid', () => {
    rig.dsp.song_sq = '4 1 0 0 0';
    polls(2);
    assert(sqm.songSqRecLed() === 'rec', 'not solid while recording: ' + sqm.songSqRecLed());
    tick(2);
    assert(IF.buttonAnimOf(REC) === 0 && rig.btn.get(REC) > 0, 'the Record button is not written solid: anim '
           + IF.buttonAnimOf(REC) + ' value ' + rig.btn.get(REC));
});

step('[Shift]+[Record] again ends it; the answer is said and its undo step is the button\'s', () => {
    rig.writes.length = 0;
    shiftRec();
    assert(!S.songDlg, 'it asked again instead of ending');
    assert(sent('song_sq_end').length === 1, 'song_sq_end not sent: ' + JSON.stringify(rig.writes));
    rig.dsp.song_sq = '5 1 0 0 0';
    polls(2);
    udSeq++;
    rig.dsp.song_digest = digest(2);
    rig.dsp.song_sq = '0 1 0 1 0';
    polls(2);
    assert(sqm.songSqRecLed() === null, 'the LED still says recording');
    assert((S.actionPopupLines || []).join(' ') === 'RECORDED TO SONG', 'not said: ' + JSON.stringify(S.actionPopupLines));
    assert(S.undoJs && S.undoJs.kind === 'song', 'the Undo button is not the song\'s step: ' + JSON.stringify(S.undoJs && S.undoJs.kind));
    assert(S.song.udJob === false, 'its undo step would wait for the transport');
});

step('a refusal says why', () => {
    clean();
    shiftRec();
    cc(JOG, 127); cc(JOG, 0); tick(3);
    assert(sent('song_sq').length === 1 && sent('song_sq')[0][1] === '0', 'Layer not sent');
    rig.dsp.song_sq = '0 0 0 2 19';
    polls(2);
    assert((S.actionPopupLines || []).join(' ') === 'NOT RECORDED TRY AGAIN', 'not said: ' + JSON.stringify(S.actionPopupLines));
    assert(!sqm.songSqOn(), 'still on');
});

step('a Layer recording with no clip played says so', () => {
    clean();
    shiftRec();
    cc(JOG, 127); cc(JOG, 0); tick(3);
    rig.dsp.song_sq = '4 0 0 2 0';
    polls(2);
    rig.dsp.song_sq = '0 0 0 3 4';
    polls(2);
    assert((S.actionPopupLines || []).join(' ') === 'NOTHING RECORDED', 'not said: ' + JSON.stringify(S.actionPopupLines));
});

finish('test_song_sq_gesture');
}
main();
