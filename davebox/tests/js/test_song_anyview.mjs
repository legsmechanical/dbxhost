/* tests/js/test_song_anyview.mjs — the song's dialog marked `anyView` works
 * outside the song, through the real dispatch and render: in Session View it
 * is drawn (its OK / Cancel row), the jog / click / Back are its, a pad press
 * under it is swallowed (its release goes on), and its answer acts. Without
 * `anyView` the same
 * dialog is neither drawn nor given a control there (the control case). */
import { rig, bootSong, step, assert, finish, JOG, JOG_TURN, BACK } from './_song_rig.mjs';

async function main() {
const r = await bootSong();
const { S, cc, note, tick } = r;
const printed = [];
{
    const base = globalThis.print;
    globalThis.print = (x, y, t, ...rest) => { printed.push(String(t)); return base(x, y, t, ...rest); };
}
const shown = () => { printed.length = 0; S.screenDirty = true; tick(); return printed.join('|'); };
const confirm = (anyView) => ({ kind: 'confirm', what: 'clear', sel: 1, title: 'CLEAR SONG',
                                lines: ['Remove every region.', 'Scenes and clips stay.'], anyView });
const PAD = 92;                       /* the top row's first pad */
const clean = () => {
    S.songDlg = null; S.songView = false; S.songClipEd = null; S.sessionView = true;
    S.clipNonEmpty[0][0] = true; S.clipLength[0][0] = 16;
    tick(4); rig.writes.length = 0;
};
const st = (label, fn) => step(label, () => { clean(); fn(); });

st('control: in Session View a pad press writes (a launch), and a plain song dialog is not drawn', () => {
    note(PAD, 100); note(PAD, 0); tick(2);
    assert(rig.writes.length > 0, 'the pad press wrote nothing: the swallow check below would prove nothing');
    S.songDlg = confirm(false);
    assert(!/OK\|Cancel/.test(shown()), 'a dialog without anyView was drawn in Session View');
    cc(JOG_TURN, 1); tick();
    assert(S.songDlg && S.songDlg.sel === 1, 'a dialog without anyView took the jog in Session View');
});

st('an anyView dialog is drawn in Session View, and the jog is its', () => {
    S.songDlg = confirm(true);
    assert(/OK\|Cancel/.test(shown()), 'not drawn: ' + printed.join('|'));
    cc(JOG_TURN, 1); tick();
    assert(S.songDlg.sel === 0, 'the jog did not flip it');
});

st('a pad press under it is swallowed; its release goes on', () => {
    S.songDlg = confirm(true);
    note(PAD, 100); tick();
    assert(!rig.writes.length, 'the press reached Session View: ' + JSON.stringify(rig.writes));
    assert(S.padPhysDown.has(PAD), 'the pad is not known to be down');
    note(PAD, 0); tick();
    assert(!S.padPhysDown.has(PAD), 'the release did not go on');
    assert(S.songDlg, 'the pad closed the dialog');
});

st('Back closes it, and stays its (Session View does not see it)', () => {
    S.songDlg = confirm(true);
    cc(BACK, 127); cc(BACK, 0); tick();
    assert(!S.songDlg, 'still open');
    assert(S.sessionView && !S.songView, 'Back went on to the view');
});

st('its answer acts: OK on Clear Song clears it', () => {
    S.songDlg = confirm(true);
    cc(JOG_TURN, 1); tick();
    cc(JOG, 127); cc(JOG, 0); tick(2);
    assert(!S.songDlg, 'still open');
    assert(rig.writes.some(([k]) => k === 'song_clear'), 'no song_clear: ' + JSON.stringify(rig.writes));
});

finish('test_song_anyview');
}
main();
