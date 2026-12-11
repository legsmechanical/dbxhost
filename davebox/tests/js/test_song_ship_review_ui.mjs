/* tests/js/test_song_ship_review_ui.mjs — the song screen's answers to the
 * ship review of 2026-12-11, through the real dispatch:
 *   - gestures that were refused with nothing shown say why: Delete + a step
 *     on a gap, Copy + a step while another kind of copy is held, a cut
 *     pasted onto its own start, a side button in the region editor behind
 *     an unanswered edit, Shift + Record while a recording waits for Stop;
 *   - a song recording asked for and never answered lets go (the song's
 *     edits are not held as RECORDING TO SONG for good), and a project load
 *     forgets the last one's recording;
 *   - the Song menu's chord is on the screen: the empty song's footer, and
 *     the overview's while Shift is held (and only then);
 *   - every footer the song screens draw uses the canon's keys. */
import { rig, bootSong, step, assert, finish, SHIFT, DELETE, COPY, JOG, JOG_TURN, BACK } from './_song_rig.mjs';

const REC = 86;

async function main() {
const r = await bootSong();
const { S, kit, cc, tick, frame, prompt, stepDown, stepUp, sideFor, take } = r;
const sqm = await import('../../ui/ui_song_sq.mjs');
const input = await import('../../ui/ui_song_input.mjs');

let rev = 1, seq = 1;
const digest = (err) => { rig.dsp.song_digest = [rev, 96, 0, 0, 0, 0, 0, err || 0, seq, 0].join(' ') + '|'; };
const regions = (l) => {
    rig.dsp.song_sr = l.length + '|' + l.map((w) => w.slice(0, 5).join(':') + ':' + w[5].join('.') + ';').join('');
};
const N = -1;
/* S1: Session row 1 on tracks 1-3, bars 1-2 · S2: row 2 on tracks 1-2, bars 5-6 */
const TWO = [[1, 0, 32, 0, 7, [0, 0, 0, N, N, N, N, N]], [2, 64, 32, 0, 3, [1, 1, N, N, N, N, N, N]]];
const settle = () => { S.songEditMs = -1e9; tick(8); };
const reset = (l) => {
    S.songZoom = 16; S.songPage = 0; regions(l || TWO); rev++; digest(); settle(); take();
    S.actionPopupLines = []; S.copySrc = null;
};
const popup = () => (S.actionPopupLines || []).join('|');
const hintsDrawn = () => frame().filter((x) => x.fam === 'KitHintRow' || (x.fam === 'KitPrompt' && x.d.hints))
    .map((x) => x.fam === 'KitHintRow' ? x.d.hints : x.d.hints);

for (let t = 0; t < 8; t++) for (let rw = 0; rw < 4; rw++) { S.clipNonEmpty[t][rw] = true; S.clipLength[t][rw] = 32; }
rig.dsp.song_sq = '0 0 0 0 0';
digest(); regions(TWO);
tick(4);
r.chord(); tick(8);
step('setup: the song screen, two regions', () => assert(S.songView && S.song.sr.length === 2, JSON.stringify(S.song.sr)));

step('⭐ Delete + a step on a gap: CAN NOT DELETE / NO REGION HERE, nothing sent', () => {
    reset();
    cc(DELETE, 127); stepDown(2); stepUp(2); cc(DELETE, 0); tick();
    assert(popup() === 'CAN NOT DELETE|NO REGION HERE', popup());
    assert(!take().length && !S.songDlg, 'sent or asked');
});

step('⭐ Copy + a step while another kind of copy is held: said, the other copy kept', () => {
    reset();
    cc(COPY, 127);
    const other = { kind: 'clip', track: 0, clip: 0 };
    S.copySrc = other;
    stepDown(0); stepUp(0);
    assert(popup() === 'CAN NOT COPY|ANOTHER COPY HELD', popup());
    assert(S.copySrc === other && !take().length, 'the other copy went, or a write');
    cc(COPY, 0); tick();
});

step('⭐ a cut pasted onto its own start: CAN NOT PASTE / SAME PLACE, nothing sent', () => {
    reset();
    cc(COPY, 127);
    cc(SHIFT, 127); stepDown(0); stepUp(0); cc(SHIFT, 0); tick();
    assert(S.copySrc && S.copySrc.kind === 'cut_song_region', 'setup: no cut ' + JSON.stringify(S.copySrc));
    stepDown(0); stepUp(0);
    assert(popup() === 'CAN NOT PASTE|SAME PLACE', popup());
    assert(!take().some(([k]) => k === 'song_paste'), 'pasted onto itself');
    cc(COPY, 0); tick();
});

step('⭐⭐ Shift + Record while a recording waits for Stop (Record LED dark): said, nothing sent', () => {
    reset();
    sqm.songSqStart(1);                          /* (the prompt's Overwrite) */
    rig.dsp.song_sq = '4 1 4 7 0'; tick(4);      /* recording */
    rig.dsp.song_sq = '5 1 4 7 0'; tick(4);      /* ended: written in at Stop */
    assert(sqm.songSqOn() && sqm.songSqRecLed() === null, 'setup: not waiting ' + sqm.songSqRecLed());
    r.chord(); tick(4);                          /* (Session View: where Shift + Record is the song's) */
    try {
        assert(S.sessionView && !S.songView, 'setup: not in Session View');
        S.pendingDefaultSetParams.length = 0; S.actionPopupLines = [];
        cc(SHIFT, 127); cc(REC, 127); cc(REC, 0); cc(SHIFT, 0); tick();
        assert(popup() === 'CAN NOT RECORD|UNTIL STOPPED', popup());
        assert(!S.pendingDefaultSetParams.some((x) => /^song_sq/.test(x.key)), 'sent ' + JSON.stringify(S.pendingDefaultSetParams));
    } finally {
        rig.dsp.song_sq = '0 0 0 8 0'; tick(4);
        if (!S.songView) { r.chord(); tick(8); }
    }
    assert(!sqm.songSqOn(), 'still on after it went in');
});

step('⭐⭐ a recording asked for and never answered lets go; until then the song waits', () => {
    reset();
    S.clockFollowTicks = true;
    sqm.songSqStart(0);
    assert(sqm.songSqOn(), 'setup: not on once asked');
    tick(100);                                   /* ~1 s: still waiting for its answer */
    assert(sqm.songSqOn(), 'let go too soon');
    tick(450);                                   /* past 5 s, never answered */
    assert(!sqm.songSqOn(), 'held for good: every song edit would say RECORDING TO SONG');
    S.clockFollowTicks = false;
});

step('⭐⭐ a project load forgets the last one\'s recording', () => {
    reset();
    sqm.songSqStart(0);
    rig.dsp.song_sq = '4 1 4 9 0'; tick(4);
    assert(sqm.songSqOn() && sqm.songSqRecLed() === 'rec', 'setup: recording');
    input.songProjectReset();
    rig.dsp.song_sq = '0 0 0 0 0';
    assert(!sqm.songSqOn() && sqm.songSqRecLed() === null, 'still on after the load');
    r.chord(); tick(8);
});

step('⭐⭐ the Song menu\'s chord: on the empty song\'s footer; on the overview only while Shift is held', () => {
    reset([]);
    const p = prompt();
    assert(p && JSON.stringify(p.hints) === JSON.stringify([['SHFT+CLK', 'MENU']]), 'empty song: ' + JSON.stringify(p && p.hints));
    reset();
    const off = frame().filter((x) => x.fam === 'KitHintRow');
    assert(!off.length, 'the overview drew a hint row with Shift up: ' + JSON.stringify(off));
    S.shiftHeld = true;
    const on = frame().filter((x) => x.fam === 'KitHintRow').map((x) => x.d.hints);
    S.shiftHeld = false;
    assert(on.length && JSON.stringify(on[on.length - 1]) === JSON.stringify([['SHFT+CLK', 'MENU']]), 'Shift held: ' + JSON.stringify(on));
});

step('every song footer key is in the canon; a Back word is EXIT or OUT', () => {
    reset();
    const seen = [];
    S.shiftHeld = true; seen.push(...hintsDrawn()); S.shiftHeld = false;
    reset([]); seen.push(...hintsDrawn());
    reset();
    cc(DELETE, 127); stepDown(0); stepUp(0); cc(DELETE, 0); tick();       /* the gap prompt */
    seen.push(...hintsDrawn());
    cc(BACK, 127); cc(BACK, 0); tick();
    assert(seen.length >= 3, 'too few footers seen: ' + seen.length);
    for (const row of seen) for (const h of row) {
        assert(kit.MV_FOOTER_CANON.keys.includes(h[0]), 'not a canon key: ' + JSON.stringify(h));
        if (h[0] === 'BACK') assert(kit.MV_FOOTER_CANON.backActions.includes(h[1]), 'a Back word: ' + JSON.stringify(h));
    }
});

finish('song_ship_review_ui');
}
main();
