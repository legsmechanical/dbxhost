/* tests/js/test_song_combine.mjs — Combine through the real dispatch: hold a
 * region's step, then hold a step on ANOTHER region past the hold time — the
 * Combine menu (mockup 09: the two regions' names, one row "Combine" with the
 * span, CLICK COMBINE INTO ONE); a click sends song_combine and the mirror shows
 * the one unique region at once; letting go of the second step goes back to
 * the first's own menu; a plain tap of it still resizes (on its release, or
 * on the first step's if that goes first); a second step on a gap or on the
 * held region itself resizes at once, as before, and never combines; a newer
 * press takes over from a pending second step; under the Combine menu a step
 * does nothing; the second held before the anchor; the anchor's color; the
 * engine's refusals said. Only with the transport stopped; while it runs,
 * every input waits under COMBINING, gone at its answer, refusal or abandon. */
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
let holdCombine = false;                             /* a Combine's answer held back (its copies still being built) */
const answer = () => { const err = waiting.shift(); seq++; digest(96, { err }); };
{
    const base = globalThis.host_module_set_param;
    globalThis.host_module_set_param = (k, v) => {
        base(k, v);
        if (!ANSWERED.test(k)) return;
        waiting.push(refuse.length ? refuse.shift() : 0);
        if (holdCombine && k === 'song_combine') return;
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
rig.dsp.song_comps = '0 0|';                         /* no composite: nothing to render after a Combine (test_song_bake) */
regions([]); digest(0);
S.sessionView = false; tick(2);
chord();
assert(S.songView, 'setup: the song world');
reset();

step('⭐⭐ hold a region\'s step, then hold a step on another region: the Combine menu (09)', () => {
    stepDown(0); tick(4);                            /* S1 */
    stepDown(4);                                     /* S2, bar 5 */
    assert(!keys().length, 'the second step\'s press wrote (a resize fired on the press)');
    tickHold();
    assert(headerText() === 'S1 + S2', 'header ' + headerText());
    assert(labels() === 'Combine=6 BARS', 'rows ' + labels());
    assert(list().sel === 0, 'Combine is not selected');
    assert(hints() === JSON.stringify([['CLICK', 'COMBINE INTO ONE']]), 'hints ' + hints());
    assert(!keys().length, 'the menu wrote');
    jog(1); jog(-1);
    assert(labels() === 'Combine=6 BARS' && !keys().length, 'the jog did something');
    /* both held steps blink */
    const keep = S.clockMs;
    S.clockMs = 220;
    const on = [song.songStepColor(0), song.songStepColor(4)];
    S.clockMs = 0;
    const off = [song.songStepColor(0), song.songStepColor(4)];
    S.clockMs = keep;
    assert(on[0] === song.SONG_LINKED_GREEN && on[1] === song.SONG_LINKED_GREEN && off[0] === 0 && off[1] === 0,
           'the held steps do not blink: ' + JSON.stringify([on, off]));
});

step('⭐⭐ click: song_combine for the two regions; the mirror shows one unique region at once', () => {
    click();
    assert(JSON.stringify(keys()) === JSON.stringify(['song_combine=0 64']), 'keys');
    assert(srText() === '0+96u', 'mirror ' + srText());
    const w = S.song.sr[0];
    assert(w.flags === 1 && w.tracks === 7 && w.slot.every((x) => x === -1) && w.color === 0, JSON.stringify(w));
    assert(popup() === 'COMBINING', 'until its answer: ' + popup());
    tick(8);
    assert(popup() === 'COMBINED|U1', popup());
    assert(!S.songHeld, 'the hold outlived the click');
    stepUp(4); stepUp(0);
    assert(!keys().length && srText() === '0+96u', 'a release after the click wrote: ' + srText());
    /* the steps: the one region, white (the unique default), lit through the old gap */
    assert(song.songStepColor(0) === r.hc.White && song.songStepColor(3) !== 0, 'steps ' + song.songStepColor(0) + ' ' + song.songStepColor(3));
    reset();
});

step('⭐ the second step held short of the hold time: no Combine yet', () => {
    stepDown(0); tick(4); stepDown(4); tick(2);
    assert(headerText() !== 'S1 + S2' && !S.songHeld.b.combine, 'combined before the hold time');
    tickHold();
    assert(headerText() === 'S1 + S2', 'no Combine after the hold time: ' + headerText());
    stepUp(4); stepUp(0);
    reset();
});

step('⭐⭐ letting go of the second step before the click: back to the first step\'s own menu', () => {
    stepDown(0); stepDown(4); tickHold();
    assert(headerText() === 'S1 + S2', 'setup: the Combine menu ' + headerText());
    note(16 + 4, 0);                                 /* (no tick: the menu is there at once) */
    assert(S.songHeld && S.songHeld.menu && !S.songHeld.b, 'the first step\'s menu not back at once');
    tick();
    assert(headerText() === 'S1  BARS 1-2  LINKED', 'header ' + headerText());
    assert(labels() === 'Edit region clip,Split here,Insert...,Delete,Make unique,Color=Default', 'rows ' + labels());
    assert(!keys().length, 'letting go of the second step wrote (a resize?)');
    stepUp(0);
    assert(!keys().length && srText() === '0+32 64+32', 'wrote ' + srText());
});

step('⭐⭐ a plain tap of a step on another region still resizes — on its release', () => {
    stepDown(0); stepDown(4);
    assert(!keys().length, 'resized on the press');
    stepUp(4);
    assert(JSON.stringify(keys()) === JSON.stringify(['song_len=0 64']), 'the tap did not resize');
    assert(popup() === 'LENGTH TO NEXT|4 BARS', popup());
    tickHold();
    assert(!S.songHeld.menu, 'the menu came up after a resize');
    stepUp(0);
    reset();
});

step('⭐ a step on a gap or on the held region itself: the resize at once, as before; never a Combine', () => {
    stepDown(0); stepDown(2);                        /* bar 3: a gap */
    assert(JSON.stringify(keys()) === JSON.stringify(['song_len=0 48']), 'a gap step did not resize on its press');
    tickHold();
    assert(headerText() !== 'S1 + S2' && !(S.songHeld.b), 'a gap step combined');
    stepUp(2); stepUp(0);
    reset();
    stepDown(1); stepDown(0);                        /* the held region's own first step */
    assert(JSON.stringify(keys()) === JSON.stringify(['song_len=0 16']), 'its own step did not resize on its press');
    tickHold();
    assert(!(S.songHeld.b) && !/ \+ /.test(String(headerText())), 'its own region combined');
    stepUp(0); stepUp(1);
    reset();
});

step('⭐⭐ the second step held before the anchor: the same span, the anchor named first, its color kept', () => {
    reset([[1, 0, 32, 0, 7, [0, 0, 0, N, N, N, N, N]], [2, 64, 32, 1, 3, [N, N, N, N, N, N, N, N], 14]]);
    stepDown(5); stepDown(1); tickHold();            /* U2 held first, then S1 */
    assert(headerText() === 'U2 + S1', 'header ' + headerText());
    assert(labels() === 'Combine=6 BARS', 'rows ' + labels());
    click();
    assert(JSON.stringify(keys()) === JSON.stringify(['song_combine=64 0']), 'keys');
    assert(srText() === '0+96u' && S.song.sr[0].color === 14, 'mirror ' + srText() + ' color ' + S.song.sr[0].color);
    stepUp(1); stepUp(5);
    reset();
});

step('⭐ everything between is in it: three regions, the outer two held', () => {
    reset([[1, 0, 16, 0, 1, [0, N, N, N, N, N, N, N]], [2, 32, 16, 0, 2, [N, 1, N, N, N, N, N, N]],
           [3, 64, 32, 0, 4, [N, N, 2, N, N, N, N, N]]]);
    stepDown(0); stepDown(5); tickHold();
    assert(labels() === 'Combine=6 BARS', 'rows ' + labels());
    click();
    assert(srText() === '0+96u' && S.song.sr[0].tracks === 7, 'mirror ' + srText() + ' tracks ' + S.song.sr[0].tracks);
    stepUp(5); stepUp(0);
    reset();
});

step('⭐ at the 1/4-note zoom: the span in beats', () => {
    reset([[1, 0, 12, 0, 1, [0, N, N, N, N, N, N, N]], [2, 16, 8, 0, 1, [1, N, N, N, N, N, N, N]]]);
    S.songZoom = 4; tick();
    stepDown(0); stepDown(4); tickHold();            /* beat 1, beat 5 */
    assert(labels() === 'Combine=6 BEATS', 'rows ' + labels());
    stepUp(4); stepUp(0);
    reset();
});

step('⭐ letting go of the anchor while the second is held: it ends; the second\'s release does nothing', () => {
    stepDown(0); stepDown(4); tickHold();
    stepUp(0);
    assert(!S.songHeld, 'the hold outlived its step');
    stepUp(4);
    assert(!keys().length && srText() === '0+32 64+32', 'wrote ' + srText());
});

step('⭐⭐ a newer press takes over from a pending second step: the last step pressed wins', () => {
    /* B on S2 pending, then C on the gap (bar 3): C resizes at once; B's release does nothing */
    stepDown(0); stepDown(4); stepDown(2);
    assert(JSON.stringify(keys()) === JSON.stringify(['song_len=0 48']), 'the gap step did not resize at once');
    stepUp(4);
    assert(!keys().length, 'the superseded second step resized on its release');
    stepUp(2); stepUp(0);
    assert(!keys().length && srText() === '0+48 64+32', 'wrote ' + srText());
    reset();
    /* B on S3 pending, then C on S2: C is the pending one now, and only its release resizes */
    reset([[1, 0, 16, 0, 1, [0, N, N, N, N, N, N, N]], [2, 32, 16, 0, 1, [1, N, N, N, N, N, N, N]],
           [3, 64, 32, 0, 1, [2, N, N, N, N, N, N, N]]]);
    stepDown(0); stepDown(4); stepDown(2);
    assert(S.songHeld.b && S.songHeld.b.btn === 2 && !keys().length, 'the newer step is not the pending one');
    stepUp(4);
    assert(!keys().length, 'the superseded second step resized on its release');
    tickHold();
    assert(headerText() === 'S1 + S2', 'the newer step held: not its Combine ' + headerText());
    stepUp(2);
    assert(!keys().length, 'letting go of the Combine resized');
    stepUp(0);
    reset();
});

step('⭐⭐ under the Combine menu a third step does nothing', () => {
    stepDown(0); stepDown(4); tickHold();
    assert(headerText() === 'S1 + S2', 'setup: the Combine menu ' + headerText());
    stepDown(2); stepDown(6);                        /* a gap step; a step on S2 */
    assert(!keys().length && srText() === '0+32 64+32', 'a step under the Combine menu wrote: ' + JSON.stringify(take()));
    tick();
    assert(headerText() === 'S1 + S2', 'the Combine menu went: ' + headerText());
    stepUp(2); stepUp(6);
    assert(!keys().length, 'its release wrote');
    click();
    assert(JSON.stringify(keys()) === JSON.stringify(['song_combine=0 64']), 'the click did not combine');
    stepUp(4); stepUp(0);
    reset();
});

step('⭐⭐ the first step let go before a tapped second: the tap still resizes (on the first\'s release)', () => {
    stepDown(0); stepDown(4);
    assert(!keys().length, 'resized on the press');
    stepUp(0);
    assert(JSON.stringify(keys()) === JSON.stringify(['song_len=0 64']), 'the tap did not resize');
    assert(!S.songHeld, 'the hold outlived its step');
    stepUp(4);
    assert(!keys().length && srText() === '0+64 64+32', 'the second step\'s release wrote: ' + srText());
    reset();
});

step('⭐⭐ a refusal says why: CAN NOT COMBINE and the reason; the song read again', () => {
    for (const [err, why] of [[12, 'PROGRAMS DIFFER'], [13, 'CONDUCTOR DIFFERS'],
                              [15, 'TOO MANY DRUM NOTES'], [17, 'TOO MANY PARTS'], [11, 'NO ROOM FOR A COPY'], [9, 'REGION CHANGED']]) {
        refuse.push(err);
        stepDown(0); stepDown(4); tickHold(); click(); stepUp(4); stepUp(0);
        tick(6);
        assert(popup() === 'CAN NOT COMBINE|' + why, popup());
        settle();
        assert(srText() === '0+32 64+32', 'the refused Combine stayed on screen: ' + srText());
        reset();
    }
});

step('⭐⭐ while the transport runs, no Combine: the second step resizes at once, as before, and no menu comes', () => {
    S.playing = true;
    stepDown(0); stepDown(4);
    assert(JSON.stringify(keys()) === JSON.stringify(['song_len=0 64']), 'playing: the second step did not resize at once: ' + JSON.stringify(take()));
    tickHold();
    assert(headerText() !== 'S1 + S2' && !(S.songHeld && S.songHeld.b), 'playing: the Combine menu came: ' + headerText());
    stepUp(4); stepUp(0);
    assert(!keys().length, 'a release wrote');
    S.playing = false;
    reset();
    /* the menu up, and the transport starts: it goes, and nothing combines */
    stepDown(0); stepDown(4); tickHold();
    assert(headerText() === 'S1 + S2', 'setup: the Combine menu ' + headerText());
    S.playing = true; tick();
    assert(headerText() !== 'S1 + S2', 'the menu outlived the start: ' + headerText());
    click();
    stepUp(4); stepUp(0);
    assert(!keys().some((k) => /^song_(combine|len)/.test(k)), 'combined or resized once it started');
    S.playing = false;
    reset();
});

const PLAY = 85, KNOB1 = 71, DELETE = 119, COPY = 60;
const startHeld = () => {
    holdCombine = true;
    stepDown(0); stepDown(4); tickHold(); click();
    assert(JSON.stringify(keys()) === JSON.stringify(['song_combine=0 64']), 'setup: the Combine sent');
    tick(8);
};
step('⭐⭐ while it runs: COMBINING the whole time, and every input waits — then it is over and they go again', () => {
    startHeld();
    for (let i = 0; i < 5; i++) { assert(popup() === 'COMBINING', 'not COMBINING while it runs: ' + popup()); tick(20); }
    /* every kind of input: a step, a pad, Play, a knob, the jog, Delete + a step, Copy */
    stepUp(4); stepUp(0);                                /* (releases of what was held go through) */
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
    assert(popup() === 'COMBINING', popup());
    holdCombine = false; answer(); tick(8);
    assert(popup() === 'COMBINED|U1', 'finished: ' + popup());
    tick(60);
    assert(popup() !== 'COMBINING', 'the card came back');
    stepDown(0);
    assert(S.songHeld && S.songHeld.btn === 0, 'input after it: a step press is not taken');
    stepUp(0);
    reset();
});

step('⭐⭐ a refused Combine: the card goes, the reason said, input back', () => {
    refuse.push(18);
    startHeld();
    assert(popup() === 'COMBINING', popup());
    holdCombine = false; answer(); tick(8);
    assert(popup() === 'CAN NOT COMBINE|TRANSPORT RUNNING', 'refused: ' + popup());
    stepUp(4); stepUp(0);
    settle();
    assert(srText() === '0+32 64+32', 'the refused Combine stayed on screen: ' + srText());
    stepDown(0); stepDown(2);
    assert(JSON.stringify(keys()) === JSON.stringify(['song_len=0 48']), 'input after the refusal does nothing');
    stepUp(2); stepUp(0);
    reset();
});

step('⭐⭐ a long Combine (a whole-song Flatten measured 14 s): waited for while the engine still works, past the 10 s an edit waits', () => {
    startHeld();
    stepUp(4); stepUp(0);
    digest(96, { jobs: 1 });                              /* the engine still building its copies */
    const t0 = S.clockMs;
    while (S.clockMs - t0 < 20000) tick(50);
    assert(song.songJobLocked(), 'gave up on a Combine the engine was still building, after ' + (S.clockMs - t0) + ' ms');
    holdCombine = false; answer(); tick(8);
    assert(!song.songJobLocked() && popup().startsWith('COMBINED'), 'the answer after 20 s was not taken: ' + popup());
    settle();
    reset();
});

step('⭐⭐ an abandoned Combine (never answered): the card goes, said, input back', () => {
    startHeld();
    stepUp(4); stepUp(0);
    tick(400);                                            /* (well past the wait for an answer) */
    assert(!song.songJobLocked(), 'still combining after the wait gave up');
    assert(popup() === 'CAN NOT COMBINE|NO ANSWER' || popup() === '', 'abandoned: ' + popup());
    waiting.length = 0; holdCombine = false;
    settle();
    stepDown(0); stepDown(2);
    assert(JSON.stringify(keys()) === JSON.stringify(['song_len=0 48']), 'input after it was abandoned does nothing');
    stepUp(2); stepUp(0);
    reset();
});

/* Flatten Song (Josh, 2026-12-02): the Song menu's row, asked first; the whole
 * song, first region to last, through Combine. */
const songMenu = () => { cc(SHIFT, 127); cc(JOG, 127); cc(JOG, 0); cc(SHIFT, 0); tick(); };
const THREE = [[1, 0, 32, 0, 7, [0, 0, 0, N, N, N, N, N]], [2, 64, 32, 0, 3, [1, 1, N, N, N, N, N, N]],
               [3, 160, 16, 1, 1, [N, N, N, N, N, N, N, N], 5]];
step('⭐⭐ Flatten Song: the Song menu row, a confirm (No the default), then the song from its first region to its last made one', () => {
    reset(THREE);
    songMenu();
    let l = list();
    assert(l && l.rows.map((x) => x.label).join(',') === 'Follow,Flatten Song,Clear Song', JSON.stringify(l && l.rows));
    jog(1); click();
    assert(S.songConfirm && S.songConfirm.kind === 'flatten' && S.songConfirm.sel === 1, 'no confirm, or Yes the default');
    click();                                        /* No */
    assert(!S.songConfirm && !keys().length && S.song.sr.length === 3, 'No flattened');
    songMenu(); jog(1); click(); jog(1); click();   /* Yes */
    const k = keys();
    assert(k.includes('song_combine=0 160'), 'not one Combine over the song: ' + JSON.stringify(k));
    assert(srText() === '0+176u' && S.song.sr[0].tracks === 7, 'mirror ' + srText());
    tick(8);
    assert(popup().startsWith('FLATTENED'), popup());
    reset();
});

step('⭐ Flatten Song refuses while the transport runs, and on an empty or already-one-region song; one linked region is made unique', () => {
    S.playing = true; tick();
    songMenu(); jog(1); click();
    assert(!S.songConfirm && popup() === 'CAN NOT FLATTEN|TRANSPORT RUNNING', 'playing: ' + popup());
    S.playing = false; tick();
    reset([]);
    songMenu(); jog(1); click();
    assert(!S.songConfirm && !keys().length && popup() === 'FLATTEN SONG|THE SONG IS EMPTY', 'empty (said before the confirm): ' + popup());
    reset([[3, 0, 16, 1, 1, [N, N, N, N, N, N, N, N]]]);
    songMenu(); jog(1); click();
    assert(!S.songConfirm && !keys().length && popup() === 'FLATTEN SONG|ALREADY ONE REGION', 'one unique (said before the confirm): ' + popup());
    reset([[1, 0, 32, 0, 7, [0, 0, 0, N, N, N, N, N]]]);
    songMenu(); jog(1); click(); jog(1); click();
    assert(keys().includes('song_unique=0'), 'one linked region: not made unique');
    tick(8);
    reset();
});

finish('test_song_combine');
}
main();
