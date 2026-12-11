/* tests/js/test_song_edit.mjs — editing the song's regions through the real
 * dispatch: a tap on a region's step is not a hold; a hold past the
 * threshold brings up the region menu (Insert... / Delete); hold + tap another
 * step resizes (never into the next region); Delete + a step, or the menu's
 * Delete, deletes (asking about the gap when a region follows); Insert...
 * takes a length on the jog in zoom steps and outlives the step. The keys
 * written, the mirror kept ahead of the DSP, and the screens drawn. */
import { rig, bootSong, step, assert, finish, SHIFT, DELETE, JOG, JOG_TURN, BACK, LOOP } from './_song_rig.mjs';

async function main() {
const r = await bootSong();
const { S, cc, note, tick, chord, frame, prompt, list, stepDown, stepUp, padFor, take, menuTo } = r;

let rev = 1, seq = 1;
const digest = (lenSteps, o) => {
    o = o || {};
    rig.dsp.song_digest = [rev, lenSteps, o.loopSet ? 1 : 0, o.loopOn ? 1 : 0, o.a || 0, o.b || 0, 0, o.err || 0, seq].join(' ') + '|';
};
/* The DSP answers every link and every edit at once (job_seq + 1, job_err):
 * queue refusals in `refuse`; with `defer` set the answers wait for answer(). */
const ANSWERED = /^song_(link|link_row|len|clr|ins|rm|new)$/;
const refuse = [], waiting = [];
let defer = false, dLen = 96;
const answer = () => { const err = waiting.shift(); seq++; digest(dLen, { err }); };
{
    const base = globalThis.host_module_set_param;
    globalThis.host_module_set_param = (k, v) => {
        base(k, v);
        if (!ANSWERED.test(k)) return;
        waiting.push(refuse.length ? refuse.shift() : 0);
        if (!defer) answer();
    };
}
const regions = (l) => {
    rig.dsp.song_sr = l.length + '|' + l.map((w) => w.slice(0, 5).join(':') + ':' + w[5].join('.') + ';').join('');
};
const N = -1;
const settle = () => { S.songEditMs = -1e9; tick(8); };
/* S1: Session row 1 on tracks 1-3, bars 1-2 · S2: row 2 on tracks 1-2, bars 5-6 */
const TWO = [[1, 0, 32, 0, 7, [0, 0, 0, N, N, N, N, N]], [2, 64, 32, 0, 3, [1, 1, N, N, N, N, N, N]]];
const reset = () => { S.songZoom = 16; S.songPage = 0; regions(TWO); rev++; digest(96); settle(); take(); };
const HOLD = 30;                                     /* ticks: past STEP_HOLD_MS */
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
const srText = () => S.song.sr.map((w) => w.start + '+' + w.len).join(' ');

for (let t = 0; t < 8; t++) for (let rw = 0; rw < 3; rw++) { S.clipNonEmpty[t][rw] = true; S.clipLength[t][rw] = 16; }
rig.dsp.song_pos = '0 0 0';
regions([]); digest(0);
S.sessionView = false; tick(2);
chord();
assert(S.songView, 'setup: the song world');
reset();

step('⭐⭐ a TAP on a region\'s step is not a hold: no menu, nothing written', () => {
    stepDown(0); tick(3); stepUp(0); tickHold();
    assert(!S.songHeld && !list(), 'a tap left something up');
    assert(!keys().length, 'a tap wrote');
});

step('⭐⭐ hold a region\'s step: held first, then past the threshold the region menu', () => {
    stepDown(1);                                     /* bar 2, inside S1 */
    tick(3);
    assert(!list(), 'the menu came up on the press');
    tick(HOLD);                                      /* (on its first row: Edit region clips) */
    assert(headerText() === 'S1  BARS 1-2  LINKED', 'header ' + headerText());
    assert(labels() === 'Edit region clips,Split here,Insert...,Merge next,Delete,Make unique,Color=Default', 'rows ' + labels());
    assert(hints() === JSON.stringify([['STEP', 'LENGTH']]), 'hints ' + hints());
    assert(list().sel === 0, 'sel ' + list().sel);
    jog(1);
    assert(list().sel === 1, 'the jog did not move: ' + list().sel);
    jog(7);
    assert(list().sel === 6, 'past the end: ' + list().sel);
    stepUp(1);
    assert(!S.songHeld && !list() && !keys().length, 'the menu outlived the step, or wrote');
});

step('⭐ hold a step in a GAP: no menu, the empty-step screen stays', () => {
    stepDown(3); tickHold();
    const p = prompt();
    assert(p && p.lines[0] === 'EMPTY STEP' && !S.songHeld.menu, JSON.stringify(p));
    stepUp(3); take();
});

step('⭐⭐ the menu\'s Delete with a region after it: the gap prompt, which outlives the step; Back cancels', () => {
    stepDown(0); tickHold();
    menuTo('delete'); click();
    stepUp(0);
    assert(S.songDlg && S.songDlg.kind === 'gap', 'no gap prompt');
    assert(headerText() === 'DELETE S1', 'header ' + headerText());
    assert(labels() === 'Close the gap=RIPPLE,Leave the gap', 'rows ' + labels());
    assert(list().sel === 0, 'Close is not the default');
    assert(hints() === JSON.stringify([['CLK', 'OK'], ['BACK', 'OUT']]), 'hints ' + hints());
    cc(BACK, 127); cc(BACK, 0); tick();
    assert(!S.songDlg && !keys().length && S.song.sr.length === 2, 'Back did something');
});

step('⭐⭐ Close the gap: song_rm over the region, the rest pulled left (the loop with it)', () => {
    S.song.loopSet = S.song.loopOn = true; S.song.loopA = 64; S.song.loopB = 96;
    stepDown(0); tickHold();
    menuTo('delete'); click(); stepUp(0);
    click();
    assert(JSON.stringify(keys()) === JSON.stringify(['song_rm=-1 0 32']), 'keys');
    assert(srText() === '32+32' && S.song.len === 64, 'mirror ' + srText() + ' len ' + S.song.len);
    assert(S.song.loopA === 32 && S.song.loopB === 64, 'the loop did not move: ' + [S.song.loopA, S.song.loopB]);
    assert(S.actionPopupLines.join('|') === 'DELETED|GAP CLOSED', JSON.stringify(S.actionPopupLines));
    S.song.loopSet = S.song.loopOn = false;
});

step('⭐ the edit outlives a digest read before it landed (the echo guard)', () => {
    reset();
    defer = true;
    cc(DELETE, 127); stepDown(5); stepUp(5); cc(DELETE, 0); tick();   /* S2, the last: at once, unanswered */
    assert(srText() === '0+32', 'setup ' + srText());
    rev++; digest(96); tick(12);                    /* a new rev, still the old song, inside the guard */
    assert(srText() === '0+32', 'the old song came back for a frame: ' + srText());
    defer = false; while (waiting.length) answer();
    reset();
    assert(srText() === '0+32 64+32', 'setup');
});

step('⭐⭐ a link answered after a later write keeps that write\'s echo guard (the loop)', () => {
    defer = true;
    /* the step stays down, so nothing else is queued behind the link */
    stepDown(8); note(padFor(0, 0), 100); note(padFor(0, 0), 0);             /* a link, unanswered */
    cc(LOOP, 127); cc(LOOP, 0); tick();              /* Loop over the held step: that step, looped */
    assert(S.song.loopSet && S.song.loopA === 128 && S.song.loopB === 144, 'setup: the loop ' + [S.song.loopA, S.song.loopB]);
    answer();                                        /* the link's answer, before the loop's echo */
    rev++; digest(96); tick(8);                      /* a digest from before the loop landed */
    assert(S.song.loopSet && S.song.loopB === 144, 'the answered link lifted the loop\'s echo guard');
    stepUp(8);
    defer = false; while (waiting.length) answer();
    tick(24);
    cc(DELETE, 127); cc(LOOP, 127); cc(LOOP, 0); cc(DELETE, 0); tick();
    reset();
});

step('⭐⭐ a link in flight, then a resize: the resize waits its turn, and its mirror holds', () => {
    defer = true;
    stepDown(8); note(padFor(0, 0), 100); note(padFor(0, 0), 0); stepUp(8);   /* a link, unanswered */
    stepDown(0); stepDown(2); stepUp(2); stepUp(0);                          /* resize S1 to 3 bars */
    assert(srText().startsWith('0+48'), 'setup ' + srText());
    let k = keys();
    assert(JSON.stringify(k) === JSON.stringify(['song_link=128 0 0']), 'the resize overtook the link: ' + JSON.stringify(k));
    answer(); tick(8);
    rev++; digest(96); tick(8);                      /* the old song, read before the resize landed */
    assert(srText().startsWith('0+48'), 'the resize was undone by a stale digest: ' + srText());
    defer = false; while (waiting.length) answer();
    tick(24);
    k = keys();
    assert(JSON.stringify(k) === JSON.stringify(['song_link_done=', 'song_len=0 48']), 'order ' + JSON.stringify(k));
    reset();
});

step('⭐⭐ a refused edit under a link in flight: its own title, and the link\'s clip stays', () => {
    defer = true;
    S.actionPopupLines = [];
    stepDown(0); note(padFor(3, 2), 100); note(padFor(3, 2), 0);             /* a link into S1, unanswered */
    stepDown(2); stepUp(2);                                                   /* a resize, queued behind it */
    answer(); tick(8);                                                        /* the link: accepted */
    assert(waiting.length === 1, 'setup: the resize went out after the answer: ' + waiting.length);
    waiting[0] = 2;                                                           /* the resize: refused */
    answer(); tick(8);
    assert(S.actionPopupLines[0] === 'CAN NOT RESIZE', 'the refusal is not the resize\'s: ' + JSON.stringify(S.actionPopupLines));
    const l = list();
    assert(l && l.rows[0].label === 'T4  Clip C', 'the refusal took the link\'s clip back: ' + JSON.stringify(l && l.rows));
    defer = false;
    stepUp(0); tick(24);
    reset();
});

step('⭐⭐ Loop pressed over the region menu: the region is looped, the menu closes, jog and click do nothing', () => {
    stepDown(0); tickHold();
    assert(list() && labels() === 'Edit region clips,Split here,Insert...,Merge next,Delete,Make unique,Color=Default', 'setup: the menu');
    cc(LOOP, 127); tick();
    jog(1); click();
    assert(!S.songDlg && S.songHeld && !S.songHeld.menu, 'the menu stayed or acted: ' + JSON.stringify(S.songHeld && S.songHeld.menu));
    cc(LOOP, 0); tick();
    stepUp(0);
    const k = keys();
    assert(k.includes('song_loop=0 32') && k.includes('song_loop_on=1'), 'the region was not looped: ' + JSON.stringify(k));
    assert(!k.filter((x) => !/^song_loop/.test(x)).length, 'wrote ' + JSON.stringify(k));
    assert(S.song.loopOn, 'Loop\'s release turned it off');
    cc(DELETE, 127); cc(LOOP, 127); cc(LOOP, 0); cc(DELETE, 0); tick();
    reset();
});

step('⭐ the menu does not come up while Loop is held over a step', () => {
    stepDown(0); tick(3);                            /* a step down first, then Loop, held past the threshold */
    cc(LOOP, 127); tickHold();
    assert(S.songHeld && !S.songHeld.menu, 'the menu came up under a Loop hold');
    cc(LOOP, 0); tick();
    stepUp(0); tick();
    cc(DELETE, 127); cc(LOOP, 127); cc(LOOP, 0); cc(DELETE, 0); tick();
    reset();
});

step('⭐⭐ the gap prompt deletes the region as the song holds it at the click, or nothing if it is gone', () => {
    cc(DELETE, 127); stepDown(0); stepUp(0); cc(DELETE, 0); tick();
    assert(S.songDlg && S.songDlg.kind === 'gap', 'setup: the prompt');
    regions([[1, 0, 16, 0, 7, [0, 0, 0, N, N, N, N, N]], [2, 64, 32, 0, 3, [1, 1, N, N, N, N, N, N]]]);
    rev++; digest(96); settle();                     /* the song read again under the prompt */
    click();
    assert(JSON.stringify(keys()) === JSON.stringify(['song_rm=-1 0 16']), 'closed the wrong span');
    reset();
    cc(DELETE, 127); stepDown(0); stepUp(0); cc(DELETE, 0); tick();
    regions([[2, 64, 32, 0, 3, [1, 1, N, N, N, N, N, N]]]); rev++; digest(96); settle();
    click();
    assert(!S.songDlg && !keys().length, 'deleted a region that is gone');
    assert(S.actionPopupLines[0] === 'CAN NOT DELETE', JSON.stringify(S.actionPopupLines));
    reset();
});

step('⭐⭐ Delete + two steps in one tick: one edit at a time, the second not taken blind', () => {
    defer = true;
    cc(DELETE, 127); stepDown(5); stepDown(0); stepUp(5); stepUp(0); cc(DELETE, 0); tick();
    assert(!S.songDlg, 'a prompt from a song that may not be');
    let k = keys();
    assert(JSON.stringify(k) === JSON.stringify(['song_clr=-1 64 96']), 'keys ' + JSON.stringify(k));
    assert(srText() === '0+32', 'S1 went too: ' + srText());
    defer = false; while (waiting.length) answer();
    tick(4);
    /* answered: a Delete now asks nothing (S1 is the last) and goes */
    cc(DELETE, 127); stepDown(0); stepUp(0); cc(DELETE, 0); tick();
    k = keys();
    assert(JSON.stringify(k) === JSON.stringify(['song_clr=-1 0 32']), 'keys ' + JSON.stringify(k));
    reset();
});

step('the menu\'s choice ends a hold that had linked with song_link_done (a guard: a link marks the hold used)', () => {
    stepDown(0); tickHold();
    assert(list(), 'setup: the menu');
    S.songHeld.linked = true;                        /* as if a link had gone out and been taken back */
    menuTo('delete'); click();                       /* Delete: S2 follows, so the prompt */
    stepUp(0); tick(24);
    assert(keys().indexOf('song_link_done=') >= 0, 'the link gesture was never ended');
    cc(BACK, 127); cc(BACK, 0); tick();
    reset();
});

step('⭐⭐ the menu goes when a resize leaves the held step outside its region', () => {
    regions([[1, 0, 64, 0, 7, [0, 0, 0, N, N, N, N, N]]]); rev++; digest(64); settle();
    stepDown(3); tickHold();
    assert(list(), 'setup: the menu');
    stepDown(0); stepUp(0);                          /* the region becomes [0,16) */
    assert(JSON.stringify(keys()) === JSON.stringify(['song_len=0 16']), 'setup: resized');
    assert(!S.songHeld.menu, 'the menu outlived its region');
    click();
    assert(!S.songDlg && !keys().length, 'Insert landed in the gap');
    stepUp(3);
    reset();
});

step('⭐ closing the gap over a loop inside the region clears the loop (as the engine does)', () => {
    S.song.loopSet = S.song.loopOn = true; S.song.loopA = 16; S.song.loopB = 32;
    cc(DELETE, 127); stepDown(0); stepUp(0); cc(DELETE, 0); tick();
    click();
    assert(JSON.stringify(keys()) === JSON.stringify(['song_rm=-1 0 32']), 'keys');
    assert(!S.song.loopSet && !S.song.loopOn, 'a loop with nothing left stayed: ' + [S.song.loopA, S.song.loopB]);
    reset();
});

step('⭐⭐ Delete + a step: the gap prompt; Leave the gap = song_clr; Delete held under it stays held', () => {
    cc(DELETE, 127); stepDown(1); stepUp(1);
    assert(S.songDlg && S.songDlg.kind === 'gap' && headerText() === 'DELETE S1', 'no prompt: ' + headerText());
    jog(1); click();
    assert(S.deleteHeld, 'Delete was swallowed under the prompt');
    cc(DELETE, 0); tick();
    assert(!S.deleteHeld, 'Delete stuck');
    assert(JSON.stringify(keys()) === JSON.stringify(['song_clr=-1 0 32']), 'keys');
    assert(srText() === '64+32' && S.song.len === 96, 'mirror ' + srText());
    reset();
});

step('⭐⭐ Delete + a step on the LAST region: deleted at once, with a card; on a gap: nothing', () => {
    cc(DELETE, 127); stepDown(5); stepUp(5);
    assert(!S.songDlg, 'asked about a gap with nothing after');
    assert(JSON.stringify(keys()) === JSON.stringify(['song_clr=-1 64 96']), 'keys');
    assert(S.actionPopupLines.join('|') === 'DELETED|S2', JSON.stringify(S.actionPopupLines));
    stepDown(3); stepUp(3);
    cc(DELETE, 0); tick();
    assert(!keys().length && !S.songDlg && !S.songHeld, 'Delete + a gap did something');
    reset();
});

step('⭐⭐ hold + tap a later step: the region ends where that step ends; no menu after', () => {
    stepDown(0); stepDown(2); stepUp(2);
    assert(JSON.stringify(keys()) === JSON.stringify(['song_len=0 48']), 'lengthen');
    assert(srText() === '0+48 64+32', 'mirror ' + srText());
    assert(S.actionPopupLines.join('|') === 'LENGTH|3 BARS', JSON.stringify(S.actionPopupLines));
    tickHold();
    assert(!S.songHeld.menu, 'the menu came up after a resize');
    stepDown(1); stepUp(1);                          /* shorten */
    assert(JSON.stringify(keys()) === JSON.stringify(['song_len=0 32']), 'shorten');
    stepUp(0);
    tick(4);                                         /* (its answer: the next edit waits for it) */
});

step('⭐⭐ lengthening stops at the next region, and says so', () => {
    stepDown(0); stepDown(7); stepUp(7); stepUp(0);
    assert(JSON.stringify(keys()) === JSON.stringify(['song_len=0 64']), 'clamp ' + JSON.stringify(keys()) + ' ' + S.actionPopupLines.join('|'));
    assert(S.actionPopupLines.join('|') === 'LENGTH TO NEXT|4 BARS', JSON.stringify(S.actionPopupLines));
    assert(srText() === '0+64 64+32', 'overlap in the mirror ' + srText());
    reset();
});

step('⭐ a step before the region\'s start does nothing; a gap\'s hold + a later step makes an empty region (to the next one)', () => {
    stepDown(5); stepDown(2); stepUp(2); stepUp(5);
    assert(!keys().length && srText() === '0+32 64+32', 'wrote ' + srText());
    stepDown(3); stepDown(6); stepUp(6); stepUp(3);
    assert(JSON.stringify(keys()) === JSON.stringify(['song_new=48 16']) && srText() === '0+32 48+16 64+32', 'the gap: ' + srText());
    reset();
});

step('⭐ at 1/4 note a resize lands on a beat', () => {
    S.songZoom = 4; tick();
    stepDown(0); stepDown(2); stepUp(2); stepUp(0);
    assert(JSON.stringify(keys()) === JSON.stringify(['song_len=0 12']), 'quarter');
    reset();
});

step('⭐ a resize while the menu is up: the menu stays, its header follows', () => {
    stepDown(0); tickHold();
    assert(list(), 'setup: the menu');
    stepDown(3); stepUp(3);
    assert(headerText() === 'S1  BARS 1-4  LINKED', 'header ' + headerText());
    assert(JSON.stringify(keys()) === JSON.stringify(['song_len=0 64']), 'keys');
    stepUp(0);
    reset();
});

step('⭐⭐ Insert...: a length on the jog in zoom steps, outliving the step; click inserts, splitting the region', () => {
    stepDown(1); tickHold();                         /* bar 2, inside S1 */
    jog(1); click();                                 /* Insert... */
    stepUp(1);
    assert(S.songDlg && S.songDlg.kind === 'insert', 'no insert dialog');
    let p = prompt();
    assert(p.title === 'INSERT AT BAR 2' && p.lines[0] === '1 BAR' && p.lines[1] === 'JOG: 1-BAR STEPS', JSON.stringify(p));
    assert(JSON.stringify(p.hints) === JSON.stringify([['CLK', 'INSERT'], ['BACK', 'OUT']]), JSON.stringify(p.hints));
    jog(2);
    assert(prompt().lines[0] === '3 BARS', prompt().lines[0]);
    jog(-5);
    assert(prompt().lines[0] === '1 BAR', 'below one step: ' + prompt().lines[0]);
    jog(2);
    click();
    assert(!S.songDlg, 'the dialog stayed');
    assert(JSON.stringify(keys()) === JSON.stringify(['song_ins=-1 16 48']), 'keys');
    assert(srText() === '0+16 64+16 112+32', 'mirror ' + srText());
    assert(S.song.sr[1].slot.join() === S.song.sr[0].slot.join(), 'the second half lost its links');
    assert(S.actionPopupLines.join('|') === 'INSERTED|3 BARS', JSON.stringify(S.actionPopupLines));
    reset();
});

step('⭐ Insert... at 1/4 note: beat-precise, one beat a jog step; Back cancels', () => {
    S.songZoom = 4; tick();
    stepDown(1); tickHold(); jog(1); click(); stepUp(1);
    const p = prompt();
    assert(p.title === 'INSERT AT BAR 1.2' && p.lines[0] === '1 BEAT' && p.lines[1] === 'JOG: 1/4-NOTE STEPS', JSON.stringify(p));
    jog(1);
    assert(prompt().lines[0] === '2 BEATS', prompt().lines[0]);
    cc(SHIFT, 127); tick();
    assert(S.shiftHeld, 'Shift was swallowed under the dialog');
    cc(SHIFT, 0); tick();
    cc(BACK, 127); cc(BACK, 0); tick();
    assert(!S.songDlg && !keys().length, 'Back inserted');
    reset();
});

step('⭐⭐ a refused edit says which, and the song is read again', () => {
    S.actionPopupLines = [];
    refuse.push(1);                                  /* the DSP refuses it; the song as it was */
    stepDown(1); tickHold(); jog(1); click(); stepUp(1); click();
    tick(6);
    assert(S.actionPopupLines.join('|') === 'CAN NOT INSERT|SONG FULL|NO MEMORY', JSON.stringify(S.actionPopupLines));
    settle();
    /* each of the song's limits its own second line */
    for (const [e, why] of [[2, 'TRACK HAS 64 REGIONS'], [22, '999 BARS'], [23, '128 REGIONS']]) {
        refuse.push(e);
        stepDown(1); tickHold(); jog(1); click(); stepUp(1); click();
        tick(6);
        assert(S.actionPopupLines.join('|') === 'CAN NOT INSERT|SONG FULL|' + why, e + ': ' + JSON.stringify(S.actionPopupLines));
        settle();
    }
    assert(srText() === '0+32 64+32', 'the refused edit stayed on screen: ' + srText());
    reset();
});

step('⭐⭐ pads under a held region step keep linking: the assigning screen, not the menu', () => {
    stepDown(0); tick(HOLD);
    assert(list() && labels() === 'Edit region clips,Split here,Insert...,Merge next,Delete,Make unique,Color=Default', 'setup: the menu');
    note(padFor(3, 2), 100); note(padFor(3, 2), 0);
    tick(4);
    assert(headerText() === 'S1  BAR 1', 'header ' + headerText());
    assert(/^T4  Clip C/.test(labels()), 'rows ' + labels());
    click();
    assert(!S.songDlg, 'a click under the assigning screen opened the menu\'s row');
    jog(1);
    assert(S.songHeld.menu.sel === 0, 'the jog under the assigning screen moved the hidden menu');
    stepUp(0); tick(24);
    const k = keys();
    assert(k.indexOf('song_link=0 3 2') >= 0 && k.indexOf('song_link_done=') >= 0, JSON.stringify(k));
    reset();
});

step('a near-full song refuses Insert... with a card', () => {
    regions([[1, 0, 999 * 16, 0, 1, [0, N, N, N, N, N, N, N]]]); rev++; digest(999 * 16); settle();
    stepDown(0); tickHold(); jog(1); click(); stepUp(0);
    assert(!S.songDlg && S.actionPopupLines.join('|') === 'CAN NOT INSERT|SONG FULL|999 BARS', JSON.stringify(S.actionPopupLines));
    reset();
});

step('⭐⭐ behind an unanswered edit, a resize and a Split wait (TAP AGAIN; a menu verb, CLICK AGAIN), then go once it is answered', () => {
    defer = true;
    stepDown(0); stepDown(2); stepUp(2); stepUp(0);                    /* R1 to 3 bars: unanswered */
    assert(JSON.stringify(keys()) === JSON.stringify(['song_len=0 48']), 'setup: the first resize');
    stepDown(4); stepDown(6); stepUp(6); stepUp(4);                    /* R2 resized behind it */
    assert(!keys().length && S.actionPopupLines.join('|') === 'CAN NOT RESIZE|TAP AGAIN', 'resize: ' + JSON.stringify(S.actionPopupLines));
    assert(srText() === '0+48 64+32', 'the mirror took it: ' + srText());
    stepDown(5); tickHold(); click(); stepUp(5);                       /* Split R2 at bar 6 */
    assert(!keys().some((x) => /^song_split/.test(x)) && S.actionPopupLines.join('|') === 'CAN NOT SPLIT|CLICK AGAIN', 'split: ' + JSON.stringify(S.actionPopupLines));
    defer = false; while (waiting.length) answer(); tick(4); take();
    stepDown(4); stepDown(6); stepUp(6); stepUp(4);
    assert(JSON.stringify(keys()) === JSON.stringify(['song_len=64 48']), 'after the answer: ' + srText());
    reset();
});

finish('test_song_edit');
}
main();
