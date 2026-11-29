/* tests/js/test_song_loop_color.mjs — the song loop gesture and region colours
 * through the real dispatch, asserting the step LEDs (the MIDI the UI sends)
 * and the screen:
 *   - region colours at rest: linked default green, unique default white, a
 *     chosen colour; start bright, continuation dim; the playhead White, and
 *     on a white step the step dark.
 *   - the held region's Colour row: click to edit, the jog runs the palette,
 *     the steps follow at once, song_color written (a spun jog folded into
 *     one queued write), click again to finish; Split / Make unique keep it.
 *   - Loop: hold a step + tap another (at once, the last tap wins), a single
 *     step (its region, or the step alone in a gap), Loop let go before the
 *     step, Loop alone toggles, Delete + Loop clears.
 *   - a step held, then Loop: its region looped at once, the menu closed, no
 *     resize after, Loop's release toggles nothing.
 *   - LEDs with Loop held: the loop's steps in their colours at full
 *     brightness (a gap dim white), the rest dark, the held step blinking.
 *   - LEDs with the loop on at rest: the steps inside it blink at half the
 *     held step's rate; outside steady; the playhead steady. Loop off: steady.
 *   - the header says LOOP while the loop is on. */
import { rig, bootSong, step, assert, finish, SHIFT, DELETE, LOOP, JOG, JOG_TURN, BACK } from './_song_rig.mjs';

async function main() {
const r = await bootSong();
const { S, hc, cc, tick, chord, frame, header, prompt, list, stepDown, stepUp, take } = r;
const { TICK_MS_FOR_TESTS } = await import('../../ui/ui_state.mjs');
const PLAY = 85;
const WHITE = hc.White, GREY = hc.LightGrey, GREEN = 11, GREEN_DIM = 85, BLUE = 17, BLUE_DIM = 97;

let rev = 1, seq = 1, loop = { set: 0, on: 0, a: 0, b: 0 };
const digest = (lenSteps, o) => {
    o = o || {};
    rig.dsp.song_digest = [rev, lenSteps, loop.set, loop.on, loop.a, loop.b, 0, o.err || 0, seq].join(' ') + '|';
};
const ANSWERED = /^song_(link|link_row|len|clr|ins|rm|unique|split|paste|color)$/;
const waiting = [];
let defer = false;
const answer = () => { waiting.shift(); seq++; digest(112); };
{
    const base = globalThis.host_module_set_param;
    globalThis.host_module_set_param = (k, v) => {
        base(k, v);
        if (!ANSWERED.test(k)) return;
        waiting.push(0);
        if (!defer) answer();
    };
}
/* [id, start, len, flags, tracks, slots[8], color] */
const regions = (l) => {
    rig.dsp.song_sr = l.length + '|' + l.map((w) => w.slice(0, 5).join(':') + ':' + w[5].join('.') + ':' + (w[6] | 0) + ';').join('');
};
const N = -1;
/* R1 linked bars 1-2 (default) · gap bars 3-4 · R2 linked bars 5-6 (blue, 17)
 * · R3 unique bar 7 (default) · gap */
const SONG = [[1, 0, 32, 0, 7, [0, 0, 0, N, N, N, N, N], 0],
              [2, 64, 32, 0, 3, [1, 1, N, N, N, N, N, N], BLUE],
              [3, 96, 16, 1, 1, [N, N, N, N, N, N, N, N], 0]];
const settle = () => { S.songEditMs = -1e9; tick(8); };
const reset = () => {
    S.songZoom = 16; S.songPage = 0;
    loop = { set: 0, on: 0, a: 0, b: 0 };
    regions(SONG); rev++; digest(112); settle(); take(); S.actionPopupLines = [];
};
/* the clock follows the ticks: `at(ms)` puts it there (a tick runs) */
S.clockFollowTicks = true;
let base = 88000;                                     /* a multiple of both blink periods */
const at = (ms) => { S.tickCount = Math.round((base + ms) / TICK_MS_FOR_TESTS) - 1; tick(); };
const later = (ms) => { base += 8800; at(ms); };
/* phases: hold blink 220 ms, loop blink 440 ms */
const OFF_OFF = 110, HOLD_ON = 330, LOOP_ON = 550, BOTH_ON = 770;
const led = (k) => rig.leds.get(16 + k);
const leds = (n) => Array.from({ length: n || 8 }, (_, k) => led(k));
const ledsAt = (ms, n) => { at(ms); return leds(n); };
const keys = () => take().map(([k, v]) => k + '=' + v);
const popup = () => S.actionPopupLines.join('|');
const jog = (n) => { for (let i = 0; i < Math.abs(n); i++) cc(JOG_TURN, n > 0 ? 1 : 127); tick(); };
const click = () => { cc(JOG, 127); cc(JOG, 0); tick(); };
const holdMenu = (k) => { stepDown(k); later(OFF_OFF); at(OFF_OFF + 400); tick(8); assert(S.songHeld && S.songHeld.menu, 'setup: no menu'); };   /* past the hold threshold */
const clearLoop = () => { cc(DELETE, 127); cc(LOOP, 127); cc(LOOP, 0); cc(DELETE, 0); tick(); take(); };

for (let t = 0; t < 8; t++) for (let rw = 0; rw < 3; rw++) { S.clipNonEmpty[t][rw] = true; S.clipLength[t][rw] = 16; }
rig.dsp.song_pos = '0 0 0';
regions([]); digest(0);
S.sessionView = false; tick(2);
chord();
assert(S.songView, 'setup: the song world');
reset();

step('⭐⭐ region colours at rest: linked green, unique white, a chosen colour; bright start, dim continuation, gaps dark', () => {
    const l = ledsAt(OFF_OFF);
    assert(JSON.stringify(l) === JSON.stringify([GREEN, GREEN_DIM, 0, 0, BLUE, BLUE_DIM, WHITE, 0]), 'leds ' + l);
    const l2 = ledsAt(LOOP_ON);
    assert(JSON.stringify(l2) === JSON.stringify(l), 'a step blinked with the loop off: ' + l2);
});

step('⭐⭐ the playhead is White; on a white step it is the step dark; steady', () => {
    rig.dsp.song_pos = '1 70 0'; tick(4);
    assert(ledsAt(OFF_OFF)[4] === WHITE && ledsAt(LOOP_ON)[4] === WHITE, 'playhead on a blue step ' + leds());
    rig.dsp.song_pos = '1 100 0'; tick(4);
    assert(ledsAt(OFF_OFF)[6] === 0, 'playhead on a white step ' + leds());
    rig.dsp.song_pos = '0 0 0'; tick(4);
});

step('⭐⭐ the header says LOOP while the song loop is on, nothing while it is off', () => {
    assert(header() === 'SONG | BAR 1/7', 'off: ' + header());
    loop = { set: 1, on: 1, a: 0, b: 32 }; rev++; digest(112); settle();
    assert(header() === 'SONG  LOOP | BAR 1/7', 'on: ' + header());
    cc(SHIFT, 127); cc(JOG, 127); cc(JOG, 0); cc(SHIFT, 0); tick();
    const h = frame().filter((x) => x.fam === 'KitHeader').pop();
    assert(h && h.d.text === 'SONG MENU  LOOP', 'the Song menu header: ' + (h && h.d.text));
    cc(BACK, 127); cc(BACK, 0); tick();
    loop = { set: 1, on: 0, a: 0, b: 32 }; rev++; digest(112); settle();
    assert(header() === 'SONG | BAR 1/7', 'set but off: ' + header());
    reset();
});

step('⭐⭐ the Colour row: click, the jog runs the palette, the steps follow, song_color written; click again ends it', () => {
    holdMenu(1);                                      /* bar 2, inside R1 */
    let l = list();
    assert(l && l.rows[4].label === 'Colour' && l.rows[4].value === 'Default' && !l.rows[4].editing, 'row ' + JSON.stringify(l && l.rows[4]));
    jog(4); click();
    l = list();
    assert(S.songHeld && l.rows[4].editing, 'not editing: ' + JSON.stringify(l.rows[4]));
    take();
    jog(2);                                           /* Default -> White -> Red */
    l = list();
    assert(l.rows[4].value === 'Red' && S.song.sr[0].color === 1, 'value ' + l.rows[4].value + ' color ' + S.song.sr[0].color);
    tick(4);
    const k = keys();
    assert(k[k.length - 1] === 'song_color=0 1', 'keys ' + JSON.stringify(k));
    const c = ledsAt(OFF_OFF);
    assert(c[0] === 1 && c[1] === 0 /* the held step, blink off */, 'leds ' + c);
    at(HOLD_ON);
    assert(led(1) === 1, 'the held step blinks in its region colour: ' + led(1));
    click();
    l = list();
    assert(S.songHeld && !l.rows[4].editing && !S.songDlg, 'the click did not end the edit (or ended the hold)');
    jog(-1);
    assert(list().sel === 3 && S.song.sr[0].color === 1, 'the jog still edits after the click');
    stepUp(1);
    at(OFF_OFF);
    assert(led(0) === 1 && led(1) === 65, 'the region shows its colour: ' + leds());
    reset();
});

step('⭐ a spun jog folds into one queued colour write', () => {
    defer = true;
    holdMenu(4);                                      /* R2 */
    jog(4); click(); take();
    jog(3);
    tick(4);
    let k = keys().filter((x) => /^song_color/.test(x));
    assert(k.length === 1, 'sent before the answer: ' + JSON.stringify(k));
    answer(); tick(4);
    k = keys().filter((x) => /^song_color/.test(x));
    const want = 'song_color=64 ' + S.song.sr[1].color;
    assert(k.length === 1 && k[0] === want, 'the queued turns were not one write of the last: ' + JSON.stringify(k) + ' want ' + want);
    defer = false; while (waiting.length) answer();
    stepUp(4);
    reset();
});

step('⭐⭐ Split here keeps the colour on both halves; Make unique keeps a chosen colour, a default one turns white', () => {
    holdMenu(5); click(); stepUp(5);                  /* Split here at bar 6 */
    const w = S.song.sr.filter((x) => x.start === 64 || x.start === 80);
    assert(w.length === 2 && w.every((x) => x.color === BLUE), 'halves ' + JSON.stringify(w));
    at(OFF_OFF);
    assert(led(5) === BLUE, 'the second half on the steps: ' + led(5));
    reset();
    holdMenu(4); jog(3); click(); stepUp(4);          /* Make unique on R2 */
    assert(S.song.sr[1].color === BLUE && (S.song.sr[1].flags & 1), 'make unique ' + JSON.stringify(S.song.sr[1]));
    reset();
    holdMenu(0); jog(3); click(); stepUp(0);          /* Make unique on R1, default */
    at(OFF_OFF);
    assert(led(0) === WHITE && led(1) === GREY, 'a default region made unique is white: ' + leds());
    reset();
});

step('⭐⭐ Loop + hold a step + tap another: the loop at once; more taps move the end; no toggle after', () => {
    cc(LOOP, 127); stepDown(0); stepDown(4);
    let k = keys();
    assert(k.includes('song_loop=0 80') && k.includes('song_loop_on=1'), 'B did not set the range at once: ' + JSON.stringify(k));
    stepUp(4); stepDown(6); stepUp(6);
    k = keys();
    assert(k.includes('song_loop=0 112'), 'a second tap did not move the end: ' + JSON.stringify(k));
    const p = prompt();
    assert(p && p.title === 'SONG LOOP' && p.lines[0] === 'BARS 1-7', JSON.stringify(p));
    stepUp(0);
    assert(!keys().length, 'the first step\'s release wrote after a range');
    cc(LOOP, 0); tick();
    assert(!keys().length && S.song.loopOn && S.song.loopA === 0 && S.song.loopB === 112, 'Loop\'s release changed it');
    clearLoop();
    /* B before A: [min, max] */
    cc(LOOP, 127); stepDown(5); stepDown(1); stepUp(1); stepUp(5); cc(LOOP, 0); tick();
    assert(keys().includes('song_loop=16 96'), 'B before A');
    clearLoop();
    reset();
});

step('⭐⭐ Loop + one step: the region on it; in a gap, the step alone; Loop let go first does the same', () => {
    cc(LOOP, 127); stepDown(5); stepUp(5); cc(LOOP, 0); tick();
    let k = keys();
    assert(k.includes('song_loop=64 96'), 'the region: ' + JSON.stringify(k));
    assert(popup() === 'SONG LOOP|BARS 5-6', popup());
    clearLoop();
    cc(LOOP, 127); stepDown(2); stepUp(2); cc(LOOP, 0); tick();
    assert(keys().includes('song_loop=32 48'), 'a gap step');
    clearLoop();
    cc(LOOP, 127); stepDown(6); cc(LOOP, 0); tick();
    assert(keys().includes('song_loop=96 112'), 'Loop let go before the step');
    stepUp(6);
    assert(!keys().length && !S.songHeld, 'the step\'s release after Loop did something');
    clearLoop();
    reset();
});

step('⭐ Loop alone toggles; Delete + Loop clears', () => {
    cc(LOOP, 127); cc(LOOP, 0); tick();
    assert(popup() === 'NO LOOP|HOLD LOOP + A STEP', popup());
    cc(LOOP, 127); stepDown(4); stepUp(4); cc(LOOP, 0); tick(); take();
    cc(LOOP, 127); cc(LOOP, 0); tick();
    assert(!S.song.loopOn && keys().includes('song_loop_on=0'), 'toggle off');
    cc(LOOP, 127); cc(LOOP, 0); tick();
    assert(S.song.loopOn && keys().includes('song_loop_on=1'), 'toggle on');
    clearLoop();
    assert(!S.song.loopSet, 'not cleared');
    reset();
});

step('⭐⭐ a step held, then Loop: its region looped at once, no menu, no resize, no toggle on release', () => {
    stepDown(1); cc(LOOP, 127); tick();
    let k = keys();
    assert(k.includes('song_loop=0 32') && k.includes('song_loop_on=1'), 'not looped: ' + JSON.stringify(k));
    assert(popup() === 'SONG LOOP|BARS 1-2', popup());
    later(OFF_OFF); at(OFF_OFF + 400); tick(8);
    assert(S.songHeld && !S.songHeld.menu, 'the menu came up');
    cc(LOOP, 0); tick();
    assert(S.song.loopOn && !keys().length, 'Loop\'s release toggled');
    stepDown(4); stepUp(4);                           /* would resize R1 */
    assert(!keys().length && S.song.sr[0].len === 32, 'a resize after the loop');
    stepUp(1);
    clearLoop();
    /* in a gap: the step alone */
    stepDown(3); cc(LOOP, 127); cc(LOOP, 0); stepUp(3);
    assert(keys().includes('song_loop=48 64'), 'a gap step');
    clearLoop();
    /* over the menu: the same, and the menu closes */
    holdMenu(4);
    assert(list(), 'setup: the menu');
    cc(LOOP, 127); tick();
    assert(!S.songHeld.menu && keys().includes('song_loop=64 96'), 'over the menu');
    cc(LOOP, 0); stepUp(4);
    assert(S.song.loopOn, 'turned off');
    clearLoop();
    reset();
});

step('⭐⭐ Loop held: the loop\'s steps lit full in their colours (a gap dim white), the rest dark, the held step blinks', () => {
    cc(LOOP, 127); stepDown(0); stepDown(5); stepUp(5);   /* loop bars 1-6, step 0 still held */
    take();
    let l = ledsAt(OFF_OFF);
    assert(JSON.stringify(l) === JSON.stringify([0, GREEN, GREY, GREY, BLUE, BLUE, 0, 0]), 'held off ' + l);
    l = ledsAt(HOLD_ON);
    assert(l[0] === GREEN, 'the held step does not blink: ' + l);
    stepUp(0);
    l = ledsAt(OFF_OFF);
    assert(JSON.stringify(l) === JSON.stringify([GREEN, GREEN, GREY, GREY, BLUE, BLUE, 0, 0]), 'released ' + l);
    /* a first step held alone: its live span */
    stepDown(6);
    l = ledsAt(OFF_OFF);
    assert(JSON.stringify(l) === JSON.stringify([0, 0, 0, 0, 0, 0, 0, 0]), 'live span (held step off phase) ' + l);
    l = ledsAt(HOLD_ON);
    assert(l[6] === WHITE && l.filter((x, i) => i !== 6).every((x) => x === 0), 'live span ' + l);
    stepUp(6);
    cc(LOOP, 0); tick();
    clearLoop();
    reset();
});

step('⭐⭐ the loop on, at rest: the steps inside blink (a gap dim white) at half the held rate; outside steady; the playhead steady', () => {
    cc(LOOP, 127); stepDown(0); stepDown(5); stepUp(5); stepUp(0); cc(LOOP, 0); tick();   /* bars 1-6 */
    take();
    let l = ledsAt(OFF_OFF);
    assert(JSON.stringify(l) === JSON.stringify([0, 0, 0, 0, 0, 0, WHITE, 0]), 'loop blink off ' + l);
    l = ledsAt(HOLD_ON);
    assert(JSON.stringify(l) === JSON.stringify([0, 0, 0, 0, 0, 0, WHITE, 0]), 'the loop blinked at the held rate ' + l);
    l = ledsAt(LOOP_ON);
    assert(JSON.stringify(l) === JSON.stringify([GREEN, GREEN_DIM, GREY, GREY, BLUE, BLUE_DIM, WHITE, 0]), 'loop blink on ' + l);
    /* the playhead inside the loop: steady White */
    rig.dsp.song_pos = '1 70 0'; tick(4);
    assert(ledsAt(OFF_OFF)[4] === WHITE && ledsAt(LOOP_ON)[4] === WHITE, 'the playhead blinked');
    rig.dsp.song_pos = '0 0 0'; tick(4);
    /* a held step blinks at its own rate, apart from the loop */
    stepDown(2);
    l = ledsAt(LOOP_ON);
    assert(l[2] === 0 && l[3] === GREY, 'held vs loop at the loop\'s on phase: ' + l);
    l = ledsAt(HOLD_ON);
    assert(l[2] === WHITE && l[3] === 0, 'held vs loop at the held on phase: ' + l);
    stepUp(2);
    /* off: steady */
    cc(LOOP, 127); cc(LOOP, 0); tick();
    assert(JSON.stringify(ledsAt(OFF_OFF)) === JSON.stringify(ledsAt(LOOP_ON)), 'blinks with the loop off');
    clearLoop();
    reset();
});

finish('test_song_loop_color');
}
main();
