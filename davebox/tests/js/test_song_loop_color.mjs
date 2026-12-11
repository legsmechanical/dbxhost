/* tests/js/test_song_loop_color.mjs — the song loop gesture and region colors
 * through the real dispatch, asserting the step LEDs (the MIDI the UI sends)
 * and the screen:
 *   - region colors at rest: linked default green, unique default white, a
 *     chosen color; start bright, continuation dim; the playhead White, and
 *     on a white step the step dark.
 *   - the held region's Color row: click to edit, the jog runs the palette,
 *     the steps follow at once, song_color written (a spun jog folded into
 *     one queued write), click again to finish; Split / Make unique keep it.
 *   - Loop: hold a step + tap another (at once, the last tap wins), a single
 *     step (its region, or the step alone in a gap), Loop let go before the
 *     step, Loop alone toggles, Delete + Loop clears.
 *   - a step held, then Loop: its region looped at once, the menu closed, no
 *     resize after, Loop's release toggles nothing.
 *   - LEDs with Loop held: the loop's steps in their colors at full
 *     brightness (a gap dim white), the rest dark, the held step blinking.
 *   - LEDs with the loop on at rest: the steps inside it blink at half the
 *     held step's rate; outside steady; the playhead steady. Loop off: steady.
 *   - the header says LOOP while the loop is on. */
import { rig, bootSong, step, assert, finish, SHIFT, DELETE, LOOP, JOG, JOG_TURN, BACK, RIGHT } from './_song_rig.mjs';

async function main() {
const r = await bootSong();
const { S, hc, cc, tick, chord, frame, header, prompt, list, stepDown, stepUp, take, menuTo } = r;
const colorAt = (l) => l.rows.findIndex((x) => x.label === 'Color');
const { TICK_MS_FOR_TESTS } = await import('../../ui/ui_state.mjs');
const sf = await import('../../ui/ui_song_frame.mjs');
const PLAY = 85;
const White_ = hc.White;
/* the dims are the palette's darkest twins (64 + 2c, about a tenth), so a
 * region's start stands out from its continuation on a step button; a gap in
 * the loop at rest blinks a white region's dim, a gap while Loop is held GREY */
const WHITE = hc.White, GREY = hc.LightGrey, WHITE_DIM = hc.DarkGrey, GREEN = 11, GREEN_DIM = 86, BLUE = 17, BLUE_DIM = 98;

let rev = 1, seq = 1, jobs = 0, loop = { set: 0, on: 0, a: 0, b: 0 };
const digest = (lenSteps, o) => {
    o = o || {};
    rig.dsp.song_digest = [rev, lenSteps, loop.set, loop.on, loop.a, loop.b, jobs, o.err || 0, seq].join(' ') + '|';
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
const holdMenu = (k) => { stepDown(k); later(OFF_OFF); at(OFF_OFF + 400); tick(8); assert(S.songHeld && S.songHeld.menu, 'setup: no menu'); cc(JOG_TURN, 1); };   /* (past Edit region clips, the first row) */   /* past the hold threshold */
const clearLoop = () => { cc(DELETE, 127); cc(LOOP, 127); cc(LOOP, 0); cc(DELETE, 0); tick(); take(); };

for (let t = 0; t < 8; t++) for (let rw = 0; rw < 3; rw++) { S.clipNonEmpty[t][rw] = true; S.clipLength[t][rw] = 16; }
rig.dsp.song_pos = '0 0 0';
regions([]); digest(0);
S.sessionView = false; tick(2);
chord();
assert(S.songView, 'setup: the song world');
reset();

step('⭐⭐ region colors at rest: linked green, unique white, a chosen color; bright start, dim continuation, gaps dark', () => {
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
    assert(header() === 'SONG T1 | BAR 1/7', 'off: ' + header());
    loop = { set: 1, on: 1, a: 0, b: 32 }; rev++; digest(112); settle();
    assert(header() === 'SONG T1  LOOP | BAR 1/7', 'on: ' + header());
    cc(SHIFT, 127); cc(JOG, 127); cc(JOG, 0); cc(SHIFT, 0); tick();
    const h = frame().filter((x) => x.fam === 'KitHeader').pop();
    assert(h && h.d.text === 'SONG MENU  LOOP', 'the Song menu header: ' + (h && h.d.text));
    cc(BACK, 127); cc(BACK, 0); tick();
    loop = { set: 1, on: 0, a: 0, b: 32 }; rev++; digest(112); settle();
    assert(header() === 'SONG T1 | BAR 1/7', 'set but off: ' + header());
    reset();
});

step('⭐⭐ the Loop button blinks while the song loop is on (with the loop\'s steps), dim while off', () => {
    const btn = () => rig.btn.get(LOOP);
    loop = { set: 1, on: 1, a: 0, b: 32 }; rev++; digest(112); settle();
    const off = (at(OFF_OFF), btn()), on = (at(LOOP_ON), btn());
    assert(off === 60 && on === WHITE, 'on: ' + off + '/' + on);
    loop = { set: 1, on: 0, a: 0, b: 32 }; rev++; digest(112); settle();
    const a = (at(OFF_OFF), btn()), b = (at(LOOP_ON), btn());
    assert(a === 60 && b === 60, 'set but off: ' + a + '/' + b);
    reset();
    const c = (at(LOOP_ON), btn());
    assert(c === 60, 'no loop: ' + c);
});

step('⭐⭐ the Color row: click, the jog runs the palette, the steps follow, song_color written; click again ends it', () => {
    holdMenu(1);                                      /* bar 2, inside R1 */
    let l = list();
    const C = colorAt(l);
    assert(C >= 0 && l.rows[C].value === 'Default' && !l.rows[C].editing, 'row ' + JSON.stringify(l && l.rows[C]));
    menuTo('color'); click();
    l = list();
    assert(S.songHeld && l.rows[C].editing, 'not editing: ' + JSON.stringify(l.rows[C]));
    take();
    jog(2);                                           /* Default -> White -> Red */
    l = list();
    assert(l.rows[C].value === 'Red' && S.song.sr[0].color === 1, 'value ' + l.rows[C].value + ' color ' + S.song.sr[0].color);
    tick(4);
    const k = keys();
    assert(k[k.length - 1] === 'song_color=0 1', 'keys ' + JSON.stringify(k));
    const c = ledsAt(OFF_OFF);
    assert(c[0] === 1 && c[1] === 0 /* the held step, blink off */, 'leds ' + c);
    at(HOLD_ON);
    assert(led(1) === 1, 'the held step blinks in its region color: ' + led(1));
    click();
    l = list();
    assert(S.songHeld && !l.rows[C].editing && !S.songDlg, 'the click did not end the edit (or ended the hold)');
    jog(-1);
    assert(list().sel === C - 1 && S.song.sr[0].color === 1, 'the jog still edits after the click');
    stepUp(1);
    at(OFF_OFF);
    assert(led(0) === 1 && led(1) === 66, 'the region shows its color: ' + leds());
    reset();
});

step('⭐ a spun jog folds into one queued color write', () => {
    defer = true;
    holdMenu(4);                                      /* R2 */
    menuTo('color'); click(); take();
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

step('⭐⭐ Split here keeps the color on both halves; Make unique keeps a chosen color, a default one turns white', () => {
    holdMenu(5); click(); stepUp(5);                  /* Split here at bar 6 */
    const w = S.song.sr.filter((x) => x.start === 64 || x.start === 80);
    assert(w.length === 2 && w.every((x) => x.color === BLUE), 'halves ' + JSON.stringify(w));
    at(OFF_OFF);
    assert(led(5) === BLUE, 'the second half on the steps: ' + led(5));
    reset();
    holdMenu(4); menuTo('unique'); click(); stepUp(4);          /* Make unique on R2 */
    assert(S.song.sr[1].color === BLUE && (S.song.sr[1].flags & 1), 'make unique ' + JSON.stringify(S.song.sr[1]));
    reset();
    holdMenu(0); menuTo('unique'); click(); stepUp(0);          /* Make unique on R1, default */
    at(OFF_OFF);
    assert(led(0) === WHITE && led(1) === WHITE_DIM, 'a default region made unique is white: ' + leds());
    reset();
});

step('⭐⭐ Loop + tap a step + tap another: the loop at once; more taps move the end; no toggle after', () => {
    cc(LOOP, 127); stepDown(0); stepUp(0);
    assert(!keys().length, 'the first tap wrote before the last');
    let p = prompt();
    assert(p && p.lines.join('|') === 'BAR 1|TAP THE LAST STEP', 'after the first tap: ' + JSON.stringify(p));
    stepDown(4);
    let k = keys();
    assert(k.includes('song_loop=0 80') && k.includes('song_loop_on=1'), 'B did not set the range at once: ' + JSON.stringify(k));
    stepUp(4); stepDown(6); stepUp(6);
    k = keys();
    assert(k.includes('song_loop=0 112'), 'a second tap did not move the end: ' + JSON.stringify(k));
    p = prompt();
    assert(p && p.title === 'SONG LOOP' && p.lines[0] === 'BARS 1-7', JSON.stringify(p));
    cc(LOOP, 0); tick();
    assert(!keys().length && S.song.loopOn && S.song.loopA === 0 && S.song.loopB === 112, 'Loop\'s release changed it');
    clearLoop();
    /* B before A: [min, max] */
    cc(LOOP, 127); stepDown(5); stepDown(1); stepUp(1); stepUp(5); cc(LOOP, 0); tick();
    assert(keys().includes('song_loop=16 96'), 'B before A');
    clearLoop();
    reset();
});

step('⭐⭐ Loop + one step: that step alone, in a region or a gap; Loop let go first does the same', () => {
    cc(LOOP, 127); stepDown(5); stepUp(5); cc(LOOP, 0); tick();
    let k = keys();
    assert(k.includes('song_loop=80 96'), 'a step in a region: ' + JSON.stringify(k));
    assert(popup() === 'SONG LOOP|BAR 6', popup());
    clearLoop();
    /* the pages between the two taps: the first step's place is kept */
    cc(LOOP, 127); stepDown(14); stepUp(14); cc(RIGHT, 127); cc(RIGHT, 0); stepDown(1); stepUp(1); cc(LOOP, 0); tick();
    assert(keys().includes('song_loop=224 288'), 'across a page');
    S.songPage = 0; tick();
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
    assert(popup() === 'NO LOOP|HOLD LOOP, TAP 2 STEPS', popup());
    cc(LOOP, 127); stepDown(4); stepUp(4); cc(LOOP, 0); tick(); take();
    cc(LOOP, 127); cc(LOOP, 0); tick();
    assert(!S.song.loopOn && keys().includes('song_loop_on=0'), 'toggle off');
    cc(LOOP, 127); cc(LOOP, 0); tick();
    assert(S.song.loopOn && keys().includes('song_loop_on=1'), 'toggle on');
    /* a hold let go with nothing set toggles nothing */
    cc(LOOP, 127); later(OFF_OFF); at(OFF_OFF + 400); take(); cc(LOOP, 0); tick();
    assert(S.song.loopOn && !keys().length, 'a Loop hold toggled the loop');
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

step('⭐⭐ Loop held: the loop\'s steps lit full in their colors (a gap dim white), the rest dark, the first step blinks until the last is tapped', () => {
    cc(LOOP, 127); stepDown(0); stepUp(0);
    /* a first step alone: its span, blinking */
    let l = ledsAt(OFF_OFF);
    assert(JSON.stringify(l) === JSON.stringify([0, 0, 0, 0, 0, 0, 0, 0]), 'first step (off phase) ' + l);
    l = ledsAt(HOLD_ON);
    assert(l[0] === GREEN && l.slice(1).every((x) => x === 0), 'first step ' + l);
    stepDown(5); stepUp(5);                              /* loop bars 1-6 */
    take();
    l = ledsAt(OFF_OFF);
    assert(JSON.stringify(l) === JSON.stringify([GREEN, GREEN, GREY, GREY, BLUE, BLUE, 0, 0]), 'the range ' + l);
    l = ledsAt(HOLD_ON);
    assert(l[0] === GREEN, 'the first step still blinks after the range: ' + l);
    cc(LOOP, 0); tick();
    clearLoop();
    /* a first step in a gap blinks White (step 2: bar 3, a gap) */
    cc(LOOP, 127); stepDown(2); stepUp(2);
    l = ledsAt(HOLD_ON);
    assert(l[2] === WHITE, 'a first step in a gap ' + l);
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
    assert(JSON.stringify(l) === JSON.stringify([GREEN, GREEN_DIM, WHITE_DIM, WHITE_DIM, BLUE, BLUE_DIM, WHITE, 0]), 'loop blink on ' + l);
    /* the playhead inside the loop: steady White */
    rig.dsp.song_pos = '1 70 0'; tick(4);
    assert(ledsAt(OFF_OFF)[4] === WHITE && ledsAt(LOOP_ON)[4] === WHITE, 'the playhead blinked');
    rig.dsp.song_pos = '0 0 0'; tick(4);
    /* a held step blinks at its own rate, apart from the loop */
    stepDown(2);
    l = ledsAt(LOOP_ON);
    assert(l[2] === 0 && l[3] === WHITE_DIM, 'held vs loop at the loop\'s on phase: ' + l);
    l = ledsAt(HOLD_ON);
    assert(l[2] === WHITE && l[3] === 0, 'held vs loop at the held on phase: ' + l);
    stepUp(2);
    /* off: steady */
    cc(LOOP, 127); cc(LOOP, 0); tick();
    assert(JSON.stringify(ledsAt(OFF_OFF)) === JSON.stringify(ledsAt(LOOP_ON)), 'blinks with the loop off');
    clearLoop();
    reset();
});

step('⭐⭐ the region menu never draws over its hint row: four rows show, the window follows the selection', () => {
    /* every primitive's pixel rows, tagged with the kit call drawing it */
    const saved = { f: globalThis.fill_rect, p: globalThis.set_pixel, pr: globalThis.print, c: globalThis.clear_screen };
    let phase = '';
    const ys = new Map();
    const rec = (y, h) => { if (h <= 0) return; let st = ys.get(phase); if (!st) ys.set(phase, st = new Set()); for (let j = y; j < y + h; j++) st.add(j); };
    globalThis.fill_rect = (x, y, w, h) => { if (w > 0) rec(y, h); };
    globalThis.set_pixel = (x, y) => rec(y, 1);
    globalThis.print = (x, y) => rec(y, 7);
    globalThis.clear_screen = () => { ys.clear(); phase = ''; };
    /* song mode records the frame and draws it at the end (ui_song_frame.mjs):
     * each kit call is tagged with where the recording stood, and the recorded
     * calls are walked in order to give each its rows */
    let marks = [];
    r.kit.setKitHudSink((fam, d) => { phase = fam; marks.push([sf.songFrameDepth(), fam]); rig.draw.push({ fam, d }); });
    const fromRecording = () => {
        const l = sf.songFrameLast();
        ys.clear();
        let m = 0; phase = '';
        for (let i = 0; i < l.calls.length / 2; i++) {
            while (m < marks.length && marks[m][0] >= 0 && marks[m][0] <= i) phase = marks[m++][1];
            const n = l.calls[2 * i], a = l.calls[2 * i + 1];
            if (n === 'clear_screen') { ys.clear(); phase = ''; }
            else if (n === 'fill_rect') { if (a[2] > 0) rec(a[1], a[3]); }
            else if (n === 'set_pixel') rec(a[1], 1);
            else if (n === 'print') rec(a[1], 7);
        }
    };
    try {
        for (const k of [1, 6]) {                       /* R1 linked; R3 unique */
            holdMenu(k);
            const n = r.song.songRegionMenuRows().ids.length - 1;   /* (past the first row, as holdMenu lands) */
            stepUp(k);
            for (let sel = 0; sel < n; sel++) {
                holdMenu(k);
                jog(sel);
                marks = [];
                S.screenDirty = true; tick();
                fromRecording();
                const list = ys.get('KitList') || new Set(), hint = ys.get('KitHintRow') || new Set();
                assert(list.size && hint.size, 'nothing captured');
                const both = [...list].filter((y) => hint.has(y));
                assert(!both.length, 'step ' + k + ' row ' + sel + ': the list draws on the hint row\'s pixel rows ' + both);
                assert(Math.max(...list) < Math.min(...hint), 'the list reaches below the hints');
                stepUp(k);
            }
        }
    } finally {
        globalThis.fill_rect = saved.f; globalThis.set_pixel = saved.p; globalThis.print = saved.pr; globalThis.clear_screen = saved.c;
        r.kit.setKitHudSink((fam, d) => { rig.draw.push({ fam, d }); });
    }
    holdMenu(1); menuTo('color');
    const l = list();
    assert(l && l.opts.visible === 4 && l.sel === colorAt(l), 'not a four-row window on the selection: ' + JSON.stringify(l && l.opts));
    stepUp(1);
    reset();
});

step('⭐⭐ behind a busy engine: color turns queue in order, an Insert waits (TAP AGAIN), a turn behind an Insert is dropped', () => {
    /* the engine busy (copies being built): an answer may take seconds.
     * Edits name a region by its start, so nothing that names one goes
     * behind an unanswered edit — except a Color turn behind another Color
     * write (the same region, folded or in order). Holds by ticks here. */
    const hold = (k) => { stepDown(k); tick(30); assert(S.songHeld && S.songHeld.menu, 'setup: no menu on step ' + k); cc(JOG_TURN, 1); };
    defer = true; jobs = 1; digest(112); tick(4);
    hold(1); menuTo('color'); click(); jog(1); stepUp(1);      /* R1 White: in flight, unanswered */
    hold(4); menuTo('color'); click(); jog(1); stepUp(4);      /* R2 (at 64) one on: queued behind it */
    const r2 = S.song.sr[1].color;
    hold(0); jog(1); click();                         /* Insert... at 0: waits */
    assert(!S.songDlg && S.actionPopupLines.join('|') === 'CAN NOT INSERT|CLICK AGAIN', 'Insert behind the colors: ' + JSON.stringify(S.actionPopupLines));
    stepUp(0);
    const sent = keys();
    defer = false; jobs = 0;
    for (let i = 0; i < 30; i++) { while (waiting.length) answer(); tick(2); sent.push(...keys()); }
    let order = sent.filter((x) => /^song_(color|ins)=/.test(x));
    assert(JSON.stringify(order) === JSON.stringify(['song_color=0 ' + White_, 'song_color=64 ' + r2]), 'the writes, in order: ' + JSON.stringify(order));
    /* an Insert unanswered: a color turn now is dropped */
    defer = true; jobs = 1; digest(112); tick(4);
    hold(0); jog(1); click(); jog(3); click(); stepUp(0);
    assert(keys().some((x) => /^song_ins=/.test(x)), 'setup: the insert');
    const c0 = S.song.sr.map((w) => w.color).join(',');
    hold(4); menuTo('color'); click(); jog(1); stepUp(4);
    assert(S.song.sr.map((w) => w.color).join(',') === c0, 'the mirror took the turn: ' + c0 + ' -> ' + S.song.sr.map((w) => w.color));
    const after = keys();
    assert(!after.some((x) => /^song_color=/.test(x)), 'a turn went behind the insert: ' + JSON.stringify(after));
    defer = false; jobs = 0;
    for (let i = 0; i < 30; i++) { while (waiting.length) answer(); tick(2); keys(); }
    reset();
});

step('⭐ the palette stops at both ends', () => {
    holdMenu(1); menuTo('color'); click(); take();
    jog(-1);
    const C = colorAt(list());
    assert(S.song.sr[0].color === 0 && list().rows[C].value === 'Default', 'below Default: ' + S.song.sr[0].color);
    tick(4);
    assert(!keys().some((x) => /^song_color/.test(x)), 'a turn below Default wrote');
    jog(40);
    assert(S.song.sr[0].color === 26 && list().rows[C].value === 'Magenta', 'the last color: ' + S.song.sr[0].color);
    jog(3);
    assert(S.song.sr[0].color === 26, 'past the last color: ' + S.song.sr[0].color);
    stepUp(1);
    reset();
});

step('⭐⭐ step + Loop: once Loop is let go, the held step still opens no menu', () => {
    stepDown(1); cc(LOOP, 127); tick(); cc(LOOP, 0); tick();
    later(OFF_OFF); at(OFF_OFF + 600); tick(8);
    assert(S.songHeld && !S.songHeld.menu, 'the menu came up after Loop was let go');
    stepUp(1);
    clearLoop();
    reset();
});

step('⭐⭐ step + Loop: other steps tapped while Loop is still down do nothing', () => {
    stepDown(1); cc(LOOP, 127); tick(); take();
    stepDown(4); stepUp(4); stepDown(6); stepUp(6);
    assert(!keys().length && S.song.loopA === 0 && S.song.loopB === 32 && S.song.sr[0].len === 32, 'a tap under the step + Loop hold acted');
    cc(LOOP, 0); tick(); stepUp(1);
    assert(!keys().length && S.song.loopOn, 'the releases acted');
    clearLoop();
    reset();
});

step('⭐⭐ step + Loop picks the held region even when it was shortened off the step, and a region linked in under the step', () => {
    /* the held step's region resized to end before the step: still that region */
    stepDown(1); stepDown(0); stepUp(0);              /* R1 now bar 1 only; step 1 is past it */
    assert(S.song.sr[0].len === 16, 'setup: the resize');
    take();
    cc(LOOP, 127); tick(); cc(LOOP, 0); stepUp(1);
    assert(keys().includes('song_loop=0 16'), 'not the held region');
    clearLoop();
    reset();
    /* a gap step held, a region made there (the song read back with it): that region */
    stepDown(2);
    regions([...SONG, [9, 32, 32, 0, 1, [0, N, N, N, N, N, N, N], 0]].sort((a, b) => a[1] - b[1])); rev++; digest(112); settle();
    assert(S.song.sr.some((w) => w.start === 32), 'setup: the new region');
    take();
    cc(LOOP, 127); tick(); cc(LOOP, 0); stepUp(2);
    assert(keys().includes('song_loop=32 64'), 'not the region made under the step');
    clearLoop();
    reset();
});

step('⭐⭐ Loop + one step whose start is a gap but a region starts inside it: the step', () => {
    regions([[1, 40, 24, 0, 1, [0, N, N, N, N, N, N, N], 0]]); rev++; digest(64); settle();
    S.songZoom = 64; S.songPage = 0; tick();          /* step 1 = bars 1-4: a gap, then the region at 40 */
    take();
    cc(LOOP, 127); stepDown(0); stepUp(0); cc(LOOP, 0); tick();
    assert(keys().includes('song_loop=0 64'), 'not the step');
    clearLoop();
    reset();
});

step('⭐⭐ the loop on, not from the song start: the step before it is steady; Loop held shows a loop that is off', () => {
    loop = { set: 1, on: 1, a: 32, b: 64 }; rev++; digest(112); settle();
    let a = ledsAt(OFF_OFF), b = ledsAt(LOOP_ON);
    assert(a[1] === GREEN_DIM && b[1] === GREEN_DIM, 'the step before the loop blinked: ' + a[1] + '/' + b[1]);
    assert(a[2] === 0 && b[2] === WHITE_DIM, 'the loop\'s first step did not blink: ' + a[2] + '/' + b[2]);
    assert(a[4] === BLUE && b[4] === BLUE, 'the step after the loop blinked');
    loop = { set: 1, on: 0, a: 32, b: 64 }; rev++; digest(112); settle();
    cc(LOOP, 127); tick();
    a = ledsAt(OFF_OFF);
    assert(JSON.stringify(a) === JSON.stringify([0, 0, GREY, GREY, 0, 0, 0, 0]), 'Loop held, the loop off: ' + a);
    const p = prompt();
    assert(p && p.title === 'SONG LOOP' && p.lines.join('|') === 'TAP THE FIRST STEP|THEN THE LAST', JSON.stringify(p));
    cc(LOOP, 0); tick();
    assert(S.song.loopOn, 'setup: the release turns it on');
    reset();
});

step('⭐ Delete + Loop: the card says CLEARED, the screen NO LOOP while it is held', () => {
    loop = { set: 1, on: 1, a: 0, b: 32 }; rev++; digest(112); settle();
    cc(DELETE, 127); cc(LOOP, 127); tick();
    const p = prompt();
    assert(p && p.title === 'SONG LOOP' && p.lines.join('|') === 'NO LOOP', 'held: ' + JSON.stringify(p));
    assert(popup() === 'SONG LOOP|CLEARED', popup());
    cc(LOOP, 0); cc(DELETE, 0); tick();
    assert(!S.song.loopSet && keys().includes('song_loop_clear='), 'not cleared');
    reset();
});

step('⭐⭐ Loop let go while a Shift + step shortcut holds the screen: the Loop hold ends with it', () => {
    cc(LOOP, 127); cc(SHIFT, 127); stepDown(1); stepDown(2); cc(SHIFT, 0); tick(); cc(LOOP, 0); tick();
    stepUp(1); stepUp(2);
    for (let j = 0; j < 3; j++) { cc(BACK, 127); cc(BACK, 0); }
    tick(20);
    assert(!S.songLoopHold, 'the Loop hold outlived Loop');
    reset();
});

step('⭐ Loop on the last step at 8-bar zoom: the loop ends at bar 999, not past it (the engine takes no loop past it)', () => {
    regions(SONG); rev++; digest(15984); settle();
    S.songZoom = 128; S.songPage = 7; tick();          /* step 13 = bars 993-1000, the last that starts in the song */
    take();
    cc(LOOP, 127); stepDown(12); stepUp(12); cc(LOOP, 0); tick();
    assert(keys().includes('song_loop=15872 15984'), keys().join(' '));
    assert(S.song.loopA === 15872 && S.song.loopB === 15984, S.song.loopA + ' ' + S.song.loopB);
    clearLoop();
    reset();
});

finish('test_song_loop_color');
}
main();
