/* tests/js/test_song_merge.mjs — Merge through the real dispatch (Josh,
 * 2026-12-03: Merge is two rows of the held region's menu, Merge previous and
 * Merge next, not a two-step gesture). Each row is there only where there is
 * a region before / after, and only with the transport stopped. A click sends
 * song_combine for the held region and its neighbor; the mirror shows the one
 * unique region (the held region's color) at once. Another step pressed while
 * a region is held resizes at once, always. The engine's refusals said; while
 * it runs every input waits under MERGING, gone at its answer, refusal or
 * abandon. Flatten Song (the Song menu) is a Merge over the whole song. */
import { rig, bootSong, step, assert, finish, JOG, JOG_TURN, SHIFT, BACK } from './_song_rig.mjs';

async function main() {
const r = await bootSong();
const { S, song, cc, note, tick, chord, frame, list, stepDown, stepUp, take } = r;

let rev = 1, seq = 1;
const digest = (lenSteps, o) => {
    o = o || {};
    rig.dsp.song_digest = [rev, lenSteps, 0, 0, 0, 0, o.jobs || 0, o.err || 0, seq].join(' ') + '|';
};
const ANSWERED = /^song_(link|link_row|len|clr|ins|rm|unique|split|paste|color|combine)$/;
const refuse = [], waiting = [];
let holdMerge = false;                             /* a Merge's answer held back (its copies still being built) */
const answer = () => { const err = waiting.shift(); seq++; digest(96, { err }); };
{
    const base = globalThis.host_module_set_param;
    globalThis.host_module_set_param = (k, v) => {
        base(k, v);
        if (!ANSWERED.test(k)) return;
        waiting.push(refuse.length ? refuse.shift() : 0);
        if (holdMerge && k === 'song_combine') return;
        answer();
    };
}
const regions = (l) => {
    rig.dsp.song_sr = l.length + '|' + l.map((w) => w.slice(0, 5).join(':') + ':' + w[5].join('.') + (w.length > 6 ? ':' + w[6] : '') + ';').join('');
};
const N = -1;
const settle = () => { S.songEditMs = -1e9; tick(8); };
/* S1: Session row 1 on tracks 1-3, bars 1-2 · S2: row 2 on tracks 1-2, bars 5-6 */
const TWO = [[1, 0, 32, 0, 7, [0, 0, 0, N, N, N, N, N]], [2, 64, 32, 0, 3, [1, 1, N, N, N, N, N, N]]];
const reset = (l) => { S.songZoom = 16; S.songPage = 0; regions(l || TWO); rev++; digest(96); settle(); take(); S.actionPopupLines = []; };
const HOLD = 30;
/* A hold that opens the region menu lands on its first row, Edit region
 * clip (test_song_clip_edit); these tests drive the rows below it, so the
 * hold steps once past it. */
const tickHold = () => { const was = !!(S.songHeld && S.songHeld.menu); tick(HOLD);
    const h = S.songHeld; if (!was && h && h.menu && h.menu.sel === 0 && !h.b) cc(JOG_TURN, 1); };   /* (no tick: the polls keep their phase) */
const jog = (n) => { for (let i = 0; i < Math.abs(n); i++) cc(JOG_TURN, n > 0 ? 1 : 127); tick(); };
const click = () => { cc(JOG, 127); cc(JOG, 0); tick(); };
const headerText = () => { const h = frame().filter((x) => x.fam === 'KitHeader').pop(); return h ? h.d.text : null; };
const hints = () => { const h = frame().filter((x) => x.fam === 'KitHintRow').pop(); return h ? JSON.stringify(h.d.hints) : null; };
const labels = () => { const l = list(); return l ? l.rows.map((x) => x.label + (x.value ? '=' + x.value : '')).join(',') : null; };
const keys = () => take().map(([k, v]) => k + '=' + v);
const srText = () => S.song.sr.map((w) => w.start + '+' + w.len + (w.flags & 2 ? 'b' : w.flags & 1 ? 'u' : '')).join(' ');
const popup = () => S.actionPopupLines.join('|');

for (let t = 0; t < 8; t++) for (let rw = 0; rw < 3; rw++) { S.clipNonEmpty[t][rw] = true; S.clipLength[t][rw] = 16; }
rig.dsp.song_pos = '0 0 0';
rig.dsp.song_comps = '0 0|';                         /* no composite: nothing to render after a Merge (test_song_bake) */
regions([]); digest(0);
S.sessionView = false; tick(2);
chord();
assert(S.songView, 'setup: the song world');
reset();

/* the held region's menu, row by row */
const rowsOf = () => labels();
const pick = (label) => {
    const l = list(); assert(l, 'no menu');
    const at = l.rows.findIndex((x) => x.label === label);
    assert(at >= 0, 'no ' + label + ' row: ' + labels());
    jog(at - l.sel);
    assert(list().sel === at, 'did not reach ' + label);
};
const merge = (k, label) => { stepDown(k); tickHold(); pick(label); click(); };

step('⭐⭐ the menu: Merge next on the first region, Merge previous on the last, both in between, neither alone', () => {
    stepDown(0); tickHold();
    assert(rowsOf() === 'Edit region clips,Split here,Insert...,Merge next,Delete,Make unique,Color=Default', 'S1 ' + rowsOf());
    stepUp(0);
    stepDown(4); tickHold();
    assert(rowsOf() === 'Edit region clips,Split here,Insert...,Merge previous,Delete,Make unique,Color=Default', 'S2 ' + rowsOf());
    stepUp(4);
    assert(!keys().length, 'the menu wrote');
    reset([[1, 0, 16, 0, 1, [0, N, N, N, N, N, N, N]], [2, 32, 16, 0, 2, [N, 1, N, N, N, N, N, N]],
           [3, 64, 32, 0, 4, [N, N, 2, N, N, N, N, N]]]);
    stepDown(2); tickHold();
    assert(rowsOf() === 'Edit region clips,Split here,Insert...,Merge previous,Merge next,Delete,Make unique,Color=Default', 'middle ' + rowsOf());
    stepUp(2);
    reset([[1, 0, 32, 0, 7, [0, 0, 0, N, N, N, N, N]]]);
    stepDown(0); tickHold();
    assert(!/Merge/.test(rowsOf()), 'one region: ' + rowsOf());
    stepUp(0);
    reset();
});

step('⭐⭐ Merge next: song_combine for the region and the next; one unique region at once, MERGING then MERGED', () => {
    merge(0, 'Merge next');
    assert(JSON.stringify(keys()) === JSON.stringify(['song_combine=0 64']), 'keys');
    assert(srText() === '0+96u', 'mirror ' + srText());
    const w = S.song.sr[0];
    assert(w.flags === 1 && w.tracks === 7 && w.slot.every((x) => x === -1) && w.color === 0, JSON.stringify(w));
    assert(popup() === 'MERGING', 'until its answer: ' + popup());
    tick(8);
    assert(popup() === 'MERGED|U1', popup());
    assert(!S.songHeld, 'the hold outlived the click');
    stepUp(0);
    assert(!keys().length && srText() === '0+96u', 'the release wrote: ' + srText());
    /* the steps: the one region, white (the unique default), lit through the old gap */
    assert(song.songStepColor(0) === r.hc.White && song.songStepColor(3) !== 0, 'steps ' + song.songStepColor(0) + ' ' + song.songStepColor(3));
    reset();
});

step('⭐⭐ Merge previous: the held region and the one before; the held region\'s color kept', () => {
    reset([[1, 0, 32, 0, 7, [0, 0, 0, N, N, N, N, N]], [2, 64, 32, 1, 3, [N, N, N, N, N, N, N, N], 14]]);
    merge(5, 'Merge previous');
    assert(JSON.stringify(keys()) === JSON.stringify(['song_combine=64 0']), 'keys');
    assert(srText() === '0+96u' && S.song.sr[0].color === 14, 'mirror ' + srText() + ' color ' + S.song.sr[0].color);
    stepUp(5);
    reset();
});

step('⭐ only its neighbor: three regions, the middle merged with the last leaves the first alone', () => {
    reset([[1, 0, 16, 0, 1, [0, N, N, N, N, N, N, N]], [2, 32, 16, 0, 2, [N, 1, N, N, N, N, N, N]],
           [3, 64, 32, 0, 4, [N, N, 2, N, N, N, N, N]]]);
    merge(2, 'Merge next');
    assert(JSON.stringify(keys()) === JSON.stringify(['song_combine=32 64']), 'keys');
    assert(srText() === '0+16 32+64u' && S.song.sr[1].tracks === 6, 'mirror ' + srText());
    stepUp(2);
    reset();
});

step('⭐⭐ another step pressed while a region is held: the resize at once, never a merge', () => {
    stepDown(0); stepDown(4);                        /* a step on S2 */
    assert(JSON.stringify(keys()) === JSON.stringify(['song_len=0 64']), 'the step did not resize at once');
    assert(popup() === 'LENGTH TO NEXT|4 BARS', popup());
    tickHold();
    assert(!S.songHeld.menu && !/ \+ /.test(String(headerText())), 'a menu after a resize: ' + headerText());
    stepUp(4); stepUp(0);
    assert(!keys().length, 'a release wrote');
    reset();
    stepDown(0); stepDown(2);                        /* bar 3: a gap */
    assert(JSON.stringify(keys()) === JSON.stringify(['song_len=0 48']), 'a gap step did not resize on its press');
    stepUp(2); stepUp(0);
    reset();
});

step('⭐⭐ a refusal says why: CAN NOT MERGE and the reason; the song read again', () => {
    for (const [err, why] of [[12, 'PROGRAMS DIFFER'], [13, 'CONDUCTOR DIFFERS'],
                              [15, 'TOO MANY DRUM NOTES'], [17, 'TOO MANY PARTS'], [11, 'NO ROOM FOR A COPY'], [9, 'REGION CHANGED']]) {
        refuse.push(err);
        merge(0, 'Merge next'); stepUp(0);
        tick(6);
        assert(popup() === 'CAN NOT MERGE|' + why, popup());
        settle();
        assert(srText() === '0+32 64+32', 'the refused Merge stayed on screen: ' + srText());
        reset();
    }
});

step('⭐⭐ while the transport runs: no Merge rows; the menu up when it starts loses them', () => {
    S.playing = true;
    stepDown(0); tickHold();
    assert(!/Merge/.test(rowsOf()), 'playing: ' + rowsOf());
    stepUp(0);
    S.playing = false;
    reset();
    stepDown(0); tickHold(); pick('Merge next');
    S.playing = true; tick();
    assert(!/Merge/.test(rowsOf()), 'the rows outlived the start: ' + rowsOf());
    assert(list().sel === -1, 'a row selected in place of the one that went: ' + list().sel);
    click();
    assert(!S.songDlg && S.songHeld && S.songHeld.menu, 'the click did something: ' + JSON.stringify(S.songDlg));
    stepUp(0);
    assert(!keys().length, 'the click wrote: ' + JSON.stringify(take()));
    S.playing = false;
    reset();
});

const PLAY = 85, KNOB1 = 71, DELETE = 119, COPY = 60;
const startHeld = () => {
    holdMerge = true;
    merge(0, 'Merge next');
    assert(JSON.stringify(keys()) === JSON.stringify(['song_combine=0 64']), 'setup: the Merge sent');
    tick(8);
};
step('⭐⭐ while it runs: MERGING the whole time, and every input waits — then it is over and they go again', () => {
    startHeld();
    for (let i = 0; i < 5; i++) { assert(popup() === 'MERGING', 'not MERGING while it runs: ' + popup()); tick(20); }
    /* every kind of input: a step, a pad, Play, a knob, the jog, Delete + a step, Copy */
    stepUp(0);                                /* (releases of what was held go through) */
    const before = srText();
    stepDown(8); stepUp(8);
    note(68, 100); note(68, 0);
    cc(PLAY, 127); cc(PLAY, 0);
    cc(KNOB1, 1); cc(JOG_TURN, 1);
    click();
    cc(DELETE, 127); stepDown(2); stepUp(2); cc(DELETE, 0);
    cc(COPY, 127); cc(COPY, 0);
    tick(4);
    assert(!keys().length, 'an input while it ran wrote: ' + JSON.stringify(take()));
    assert(srText() === before && !S.songHeld, 'an input while it ran changed the song: ' + srText());
    assert(popup() === 'MERGING', popup());
    holdMerge = false; answer(); tick(8);
    assert(popup() === 'MERGED|U1', 'finished: ' + popup());
    tick(60);
    assert(popup() !== 'MERGING', 'the card came back');
    stepDown(0);
    assert(S.songHeld && S.songHeld.btn === 0, 'input after it: a step press is not taken');
    stepUp(0);
    reset();
});

step('⭐⭐ a refused Merge: the card goes, the reason said, input back', () => {
    refuse.push(18);
    startHeld();
    assert(popup() === 'MERGING', popup());
    holdMerge = false; answer(); tick(8);
    assert(popup() === 'CAN NOT MERGE|TRANSPORT RUNNING', 'refused: ' + popup());
    stepUp(0);
    settle();
    assert(srText() === '0+32 64+32', 'the refused Merge stayed on screen: ' + srText());
    stepDown(0); stepDown(2);
    assert(JSON.stringify(keys()) === JSON.stringify(['song_len=0 48']), 'input after the refusal does nothing');
    stepUp(2); stepUp(0);
    reset();
});

step('⭐⭐ a long Merge (a whole-song Flatten measured 14 s): waited for while the engine still works, past the 10 s an edit waits', () => {
    startHeld();
    stepUp(0);
    digest(96, { jobs: 1 });                              /* the engine still building its copies */
    const t0 = S.clockMs;
    while (S.clockMs - t0 < 20000) tick(50);
    assert(song.songJobLocked(), 'gave up on a Merge the engine was still building, after ' + (S.clockMs - t0) + ' ms');
    holdMerge = false; answer(); tick(8);
    assert(!song.songJobLocked() && popup().startsWith('MERGED'), 'the answer after 20 s was not taken: ' + popup());
    settle();
    reset();
});

step('⭐⭐ an abandoned Merge (never answered): the card goes, said, input back', () => {
    startHeld();
    stepUp(0);
    tick(400);                                            /* (well past the wait for an answer) */
    assert(!song.songJobLocked(), 'still combining after the wait gave up');
    assert(popup() === 'CAN NOT MERGE|NO ANSWER' || popup() === '', 'abandoned: ' + popup());
    waiting.length = 0; holdMerge = false;
    settle();
    stepDown(0); stepDown(2);
    assert(JSON.stringify(keys()) === JSON.stringify(['song_len=0 48']), 'input after it was abandoned does nothing');
    stepUp(2); stepUp(0);
    reset();
});

/* Flatten Song (Josh, 2026-12-02): the Song menu's row, asked first; the whole
 * song, first region to last, through a Merge. */
const songMenu = () => { cc(SHIFT, 127); cc(JOG, 127); cc(JOG, 0); cc(SHIFT, 0); tick(); };
const THREE = [[1, 0, 32, 0, 7, [0, 0, 0, N, N, N, N, N]], [2, 64, 32, 0, 3, [1, 1, N, N, N, N, N, N]],
               [3, 160, 16, 1, 1, [N, N, N, N, N, N, N, N], 5]];
step('⭐⭐ Flatten Song: the Song menu row, a confirm (No the default), then the song from its first region to its last made one', () => {
    reset(THREE);
    songMenu();
    let l = list();
    assert(l && l.rows.map((x) => x.label).join(',') === 'Follow,Flatten Song...,Clear Song...', JSON.stringify(l && l.rows));
    jog(1); click();
    assert((S.songDlg && S.songDlg.kind === 'confirm') && S.songDlg.what === 'flatten' && S.songDlg.sel === 1, 'no confirm, or Yes the default');
    click();                                        /* No */
    assert(!(S.songDlg && S.songDlg.kind === 'confirm') && !keys().length && S.song.sr.length === 3, 'No flattened');
    songMenu(); jog(1); click(); jog(1); click();   /* Yes */
    const k = keys();
    assert(k.includes('song_combine=0 160'), 'not one Merge over the song: ' + JSON.stringify(k));
    assert(srText() === '0+176u' && S.song.sr[0].tracks === 7, 'mirror ' + srText());
    tick(8);
    assert(popup().startsWith('FLATTENED'), popup());
    reset();
});

step('⭐ Flatten Song refuses while the transport runs, and on an empty or already-one-region song; one linked region is made unique', () => {
    S.playing = true; tick();
    songMenu(); jog(1); click();
    assert(!(S.songDlg && S.songDlg.kind === 'confirm') && popup() === 'CAN NOT FLATTEN|TRANSPORT RUNNING', 'playing: ' + popup());
    S.playing = false; tick();
    reset([]);
    songMenu(); jog(1); click();
    assert(!(S.songDlg && S.songDlg.kind === 'confirm') && !keys().length && popup() === 'FLATTEN SONG|THE SONG IS EMPTY', 'empty (said before the confirm): ' + popup());
    reset([[3, 0, 16, 1, 1, [N, N, N, N, N, N, N, N]]]);
    songMenu(); jog(1); click();
    assert(!(S.songDlg && S.songDlg.kind === 'confirm') && !keys().length && popup() === 'FLATTEN SONG|ALREADY ONE REGION', 'one unique (said before the confirm): ' + popup());
    reset([[1, 0, 32, 0, 7, [0, 0, 0, N, N, N, N, N]]]);
    songMenu(); jog(1); click(); jog(1); click();
    assert(keys().includes('song_unique=0'), 'one linked region: not made unique');
    tick(8);
    reset();
});

finish('test_song_merge');
}
main();
