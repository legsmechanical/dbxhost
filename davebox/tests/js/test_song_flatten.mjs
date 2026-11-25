/* tests/js/test_song_flatten.mjs — Flatten Track / Flatten Song from the Song
 * menu, through the real dispatch: the rows are there, each asks first (how
 * many regions over how many bars, no Undo; Cancel is the default), OK sends
 * the one write, and the answer comes once the jobs are done — a refusal says
 * why. Nothing to flatten (no regions, an Audio track) says so and asks
 * nothing. */
import { rig, bootSong, step, assert, finish, SHIFT, JOG, JOG_TURN, BACK } from './_song_rig.mjs';

async function main() {
const r = await bootSong();
const { S, cc, tick, chord, list } = r;
const digest = (rev, lenSteps, jobs, err, seq) => {
    rig.dsp.song_digest = rev + ' ' + lenSteps + ' 0 0 0 0 ' + jobs + ' ' + err + ' ' + seq + '|' + new Array(16).fill(1).join('.');
};
const regions = (t, list) => { rig.dsp['song_rg_' + t] = list.length + '|' + list.map((x) => x.join(':') + ';').join(''); };
for (let t = 0; t < 8; t++) regions(t, []);
/* track 1: two regions, bars 1-2 and 3 (start len off loop row) */
regions(0, [[0, 32, 0, 1, 0], [32, 16, 0, 0, 1]]);
regions(2, [[0, 64, 0, 1, 2]]);
digest(5, 64, 0, 0, 1);
rig.dsp.song_pos = '0 0 0';
const settle = () => { S.songEditMs = -1e9; tick(8); };
const menu = () => { cc(SHIFT, 127); cc(JOG, 127); cc(JOG, 0); cc(SHIFT, 0); tick(); };
const turn = (n) => { for (let i = 0; i < Math.abs(n); i++) cc(JOG_TURN, n > 0 ? 1 : 127); tick(); };
const click = () => { cc(JOG, 127); cc(JOG, 0); tick(); };
tick(2);
chord();                                    /* the song world */
settle();

step('⭐ the Song menu has Flatten Track and Flatten Song', () => {
    menu();
    const l = list();
    const labels = l && l.rows ? l.rows.map((x) => x.label) : (l && l.items ? l.items.map((x) => x.label) : []);
    assert(S.songMenu, 'the menu did not open');
    assert(JSON.stringify(labels).includes('Flatten Track') && JSON.stringify(labels).includes('Flatten Song'), 'rows ' + JSON.stringify(l));
});

step('⭐⭐ Flatten Track asks first: two regions, three bars, no Undo; Cancel by default', () => {
    S.activeTrack = 0;
    turn(2); click();
    const c = S.songConfirm;
    assert(c && c.kind === 'flatten' && c.title === 'FLATTEN TRACK 1?', JSON.stringify(c));
    assert(c.lines[0] === '2 regions become one' && c.lines[1] === 'of 3 bars. No Undo.', JSON.stringify(c.lines));
    assert(c.sel === 1, 'Cancel is not the default');
    rig.writes.length = 0;
    click();                                /* Cancel */
    assert(!S.songConfirm && !rig.writes.some(([k]) => k === 'song_flatten'), 'Cancel sent ' + JSON.stringify(rig.writes));
});

step('⭐⭐ OK flattens the track: one write; the answer once its job is done', () => {
    menu(); turn(2); click();
    turn(1);                                /* to OK */
    rig.writes.length = 0;
    click();
    assert(rig.writes.some(([k, v]) => k === 'song_flatten' && v === '0'), JSON.stringify(rig.writes));
    digest(6, 64, 1, 0, 2); settle();       /* still working: no answer yet */
    assert(!(S.actionPopupLines || []).includes('DONE'), 'answered while the job ran');
    digest(7, 64, 0, 0, 3); settle();
    assert((S.actionPopupLines || []).join(' ') === 'FLATTEN DONE', 'popup ' + JSON.stringify(S.actionPopupLines));
});

step('⭐⭐ Flatten Song asks for the whole song; a refusal says why', () => {
    menu(); turn(3); click();
    const c = S.songConfirm;
    assert(c && c.title === 'FLATTEN SONG?' && c.lines[1] === 'of 4 bars. No Undo.', JSON.stringify(c));
    turn(1); rig.writes.length = 0; click();
    assert(rig.writes.some(([k, v]) => k === 'song_flatten' && v === '-1'), JSON.stringify(rig.writes));
    digest(8, 64, 0, 7, 4); settle();
    assert((S.actionPopupLines || []).join(' ') === 'CAN NOT FLATTEN CLIPS DIFFER', 'popup ' + JSON.stringify(S.actionPopupLines));
});

step('⭐ nothing to flatten: says so, asks nothing', () => {
    S.activeTrack = 1;                      /* no regions */
    menu(); turn(2); click();
    assert(!S.songConfirm && (S.actionPopupLines || []).join(' ') === 'FLATTEN NO REGIONS', JSON.stringify(S.actionPopupLines));
    assert(S.songMenu, 'the menu stays open under the notice');
    cc(BACK, 127); cc(BACK, 0); tick();     /* closed */
    S.trackPadMode[2] = 3; rig.dsp.t2_pad_mode = '3';   /* an Audio track with a region */
    S.activeTrack = 2;
    menu(); turn(2); click();
    assert(!S.songConfirm, 'an Audio track asked to flatten (pad mode ' + S.trackPadMode[2] + ')');
    S.trackPadMode[2] = 0; rig.dsp.t2_pad_mode = '0';
});

finish('test_song_flatten');
}
main();
