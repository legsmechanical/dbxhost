/* tests/js/test_song_edit.mjs — editing the song's regions through the real
 * dispatch: a tap on a region's step is not a hold; a hold past the
 * threshold brings up the region menu (Insert... / Delete); hold + tap another
 * step resizes (never into the next region); Delete + a step, or the menu's
 * Delete, deletes (asking about the gap when a region follows); Insert...
 * takes a length on the jog in zoom steps and outlives the step. The keys
 * written, the mirror kept ahead of the DSP, and the screens drawn. */
import { rig, bootSong, step, assert, finish, SHIFT, DELETE, JOG, JOG_TURN, BACK } from './_song_rig.mjs';

async function main() {
const r = await bootSong();
const { S, cc, note, tick, chord, frame, prompt, list, stepDown, stepUp, padFor, take } = r;

let rev = 1, seq = 1;
const digest = (lenSteps, o) => {
    o = o || {};
    rig.dsp.song_digest = [rev, lenSteps, o.loopSet ? 1 : 0, o.loopOn ? 1 : 0, o.a || 0, o.b || 0, 0, o.err || 0, seq].join(' ') + '|';
};
{
    const base = globalThis.host_module_set_param;
    globalThis.host_module_set_param = (k, v) => {
        base(k, v);
        if (k === 'song_link' || k === 'song_link_row') { seq++; digest(96); }   /* links answer at once */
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
    stepDown(0); tick(3); stepUp(0); tick(HOLD);
    assert(!S.songHeld && !list(), 'a tap left something up');
    assert(!keys().length, 'a tap wrote');
});

step('⭐⭐ hold a region\'s step: held first, then past the threshold the region menu', () => {
    stepDown(1);                                     /* bar 2, inside S1 */
    tick(3);
    assert(!list(), 'the menu came up on the press');
    tick(HOLD);
    assert(headerText() === 'S1  BARS 1-2  LINKED', 'header ' + headerText());
    assert(labels() === 'Insert...,Delete', 'rows ' + labels());
    assert(hints() === JSON.stringify([['STEP', 'LENGTH'], ['CLICK', 'DO']]), 'hints ' + hints());
    assert(list().sel === 0, 'sel ' + list().sel);
    jog(1);
    assert(list().sel === 1, 'the jog did not move: ' + list().sel);
    jog(5);
    assert(list().sel === 1, 'past the end: ' + list().sel);
    stepUp(1);
    assert(!S.songHeld && !list() && !keys().length, 'the menu outlived the step, or wrote');
});

step('⭐ hold a step in a GAP: no menu, the empty-step screen stays', () => {
    stepDown(3); tick(HOLD);
    const p = prompt();
    assert(p && p.lines[0] === 'EMPTY STEP' && !S.songHeld.menu, JSON.stringify(p));
    stepUp(3); take();
});

step('⭐⭐ the menu\'s Delete with a region after it: the gap prompt, which outlives the step; Back cancels', () => {
    stepDown(0); tick(HOLD);
    jog(1); click();
    stepUp(0);
    assert(S.songDlg && S.songDlg.kind === 'gap', 'no gap prompt');
    assert(headerText() === 'DELETE S1', 'header ' + headerText());
    assert(labels() === 'Close the gap=RIPPLE,Leave the gap', 'rows ' + labels());
    assert(list().sel === 0, 'Close is not the default');
    assert(hints() === JSON.stringify([['CLICK', 'OK'], ['BACK', 'CANCEL']]), 'hints ' + hints());
    cc(BACK, 127); cc(BACK, 0); tick();
    assert(!S.songDlg && !keys().length && S.song.sr.length === 2, 'Back did something');
});

step('⭐⭐ Close the gap: song_rm over the region, the rest pulled left (the loop with it)', () => {
    S.song.loopSet = S.song.loopOn = true; S.song.loopA = 64; S.song.loopB = 96;
    stepDown(0); tick(HOLD);
    jog(1); click(); stepUp(0);
    click();
    assert(JSON.stringify(keys()) === JSON.stringify(['song_rm=-1 0 32']), 'keys');
    assert(srText() === '32+32' && S.song.len === 64, 'mirror ' + srText() + ' len ' + S.song.len);
    assert(S.song.loopA === 32 && S.song.loopB === 64, 'the loop did not move: ' + [S.song.loopA, S.song.loopB]);
    assert(S.actionPopupLines.join('|') === 'DELETED|GAP CLOSED', JSON.stringify(S.actionPopupLines));
    S.song.loopSet = S.song.loopOn = false;
});

step('⭐ the edit outlives a digest read before it landed (the echo guard)', () => {
    rev++; digest(96); tick(12);                    /* a new rev, still the old song, inside the guard */
    assert(srText() === '32+32', 'the old song came back for a frame: ' + srText());
    reset();
    assert(srText() === '0+32 64+32', 'setup');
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
    tick(HOLD);
    assert(!S.songHeld.menu, 'the menu came up after a resize');
    stepDown(1); stepUp(1);                          /* shorten */
    assert(JSON.stringify(keys()) === JSON.stringify(['song_len=0 32']), 'shorten');
    stepUp(0);
});

step('⭐⭐ lengthening stops at the next region, and says so', () => {
    stepDown(0); stepDown(7); stepUp(7); stepUp(0);
    assert(JSON.stringify(keys()) === JSON.stringify(['song_len=0 64']), 'clamp');
    assert(S.actionPopupLines.join('|') === 'LENGTH TO NEXT|4 BARS', JSON.stringify(S.actionPopupLines));
    assert(srText() === '0+64 64+32', 'overlap in the mirror ' + srText());
    reset();
});

step('⭐ a step before the region\'s start does nothing; a gap\'s hold resizes nothing', () => {
    stepDown(5); stepDown(2); stepUp(2); stepUp(5);
    stepDown(3); stepDown(6); stepUp(6); stepUp(3);
    assert(!keys().length && srText() === '0+32 64+32', 'wrote ' + srText());
});

step('⭐ at 1/4 note a resize lands on a beat', () => {
    S.songZoom = 4; tick();
    stepDown(0); stepDown(2); stepUp(2); stepUp(0);
    assert(JSON.stringify(keys()) === JSON.stringify(['song_len=0 12']), 'quarter');
    reset();
});

step('⭐ a resize while the menu is up: the menu stays, its header follows', () => {
    stepDown(0); tick(HOLD);
    assert(list(), 'setup: the menu');
    stepDown(3); stepUp(3);
    assert(headerText() === 'S1  BARS 1-4  LINKED', 'header ' + headerText());
    assert(JSON.stringify(keys()) === JSON.stringify(['song_len=0 64']), 'keys');
    stepUp(0);
    reset();
});

step('⭐⭐ Insert...: a length on the jog in zoom steps, outliving the step; click inserts, splitting the region', () => {
    stepDown(1); tick(HOLD);                         /* bar 2, inside S1 */
    click();
    stepUp(1);
    assert(S.songDlg && S.songDlg.kind === 'insert', 'no insert dialog');
    let p = prompt();
    assert(p.title === 'INSERT AT BAR 2' && p.lines[0] === '1 BAR' && p.lines[1] === 'JOG: 1 BAR STEPS (THE ZOOM)', JSON.stringify(p));
    assert(JSON.stringify(p.hints) === JSON.stringify([['CLICK', 'INSERT'], ['BACK', 'CANCEL']]), JSON.stringify(p.hints));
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
    stepDown(1); tick(HOLD); click(); stepUp(1);
    const p = prompt();
    assert(p.title === 'INSERT AT BAR 1.2' && p.lines[0] === '1 BEAT' && p.lines[1] === 'JOG: 1/4 STEPS (THE ZOOM)', JSON.stringify(p));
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
    stepDown(1); tick(HOLD); click(); stepUp(1); click();
    assert(srText() === '0+16 32+16 80+32', 'setup: the insert shown: ' + srText());
    seq++; digest(96, { err: 1 });                   /* the DSP refused it; the song as it was */
    tick(2);
    assert(S.actionPopupLines.join('|') === 'CAN NOT INSERT|SONG FULL', JSON.stringify(S.actionPopupLines));
    settle();
    assert(srText() === '0+32 64+32', 'the refused edit stayed on screen: ' + srText());
    reset();
});

step('⭐⭐ pads under a held region step keep linking: the assigning screen, not the menu', () => {
    stepDown(0); tick(HOLD);
    assert(list() && labels() === 'Insert...,Delete', 'setup: the menu');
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
    stepDown(0); tick(HOLD); click(); stepUp(0);
    assert(!S.songDlg && S.actionPopupLines.join('|') === 'CAN NOT INSERT|SONG FULL', JSON.stringify(S.actionPopupLines));
    reset();
});

finish('test_song_edit');
}
main();
