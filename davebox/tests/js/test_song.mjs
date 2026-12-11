/* tests/js/test_song.mjs — Song mode through the real dispatch: entering and
 * leaving the song world (one view, over Track View), the overview drawn from
 * a mirrored song (region names, linked and unique lanes, the notch where a
 * clip loops, the steps' frame), zoom and paging on the fixed ladder, the
 * step LEDs, making a region from a held step (pads, a scene, release ends
 * it), a held region step + a clip, refusals, pads reaching the instrument
 * with no step held, Play from the song start / loop start / a held step, the
 * song loop, the back-to-song chord, the Song menu. */
import { rig, bootSong, step, assert, finish, NOTE_SESSION, SHIFT, DELETE, LEFT, RIGHT, LOOP, JOG, JOG_TURN, BACK } from './_song_rig.mjs';

async function main() {
const r = await bootSong();
const { S, cc, note, tick, tap, chord, frame, header, prompt, list, stepDown, stepUp, padFor, sideFor, take, hc } = r;
const bridge = await import('../../ui/ui_dsp_bridge.mjs');
const { trackColor, trackDimColor } = await import('../../ui/ui_leds.mjs');
const PLAY = 85, UP = 55, DOWN = 54, REC = 86;

/* a framebuffer, so the overview's pixels can be read */
const fb = new Uint8Array(128 * 64);
globalThis.set_pixel = (x, y, v) => { x |= 0; y |= 0; if (x >= 0 && x < 128 && y >= 0 && y < 64) fb[y * 128 + x] = v ? 1 : 0; };
globalThis.fill_rect = (x, y, w, h, v) => { for (let j = 0; j < h; j++) for (let i = 0; i < w; i++) globalThis.set_pixel(x + i, y + j, v); };
globalThis.clear_screen = () => fb.fill(0);
/* In song mode the frame is recorded and drawn narrowed for the rails
 * (ui_song_frame.mjs, its own test): the layout here is read from the
 * recorded calls, drawn as they were made. */
const sf = await import('../../ui/ui_song_frame.mjs');
let flatSeq = -1;
const pix = (x, y) => {
    const l = sf.songFrameLast();
    if (l && l.seq !== flatSeq && sf.songFrameOn()) {
        flatSeq = l.seq;
        fb.fill(0);
        for (let k = 0; k < l.calls.length; k += 2) globalThis[l.calls[k]](...l.calls[k + 1]);
    }
    return fb[y * 128 + x];
};

let rev = 1, seq = 1, dLen = 0, dOpts = {};
const digest = (lenSteps, opts) => {
    const o = opts || {};
    dLen = lenSteps; dOpts = Object.assign({}, o, { err: 0 });
    rig.dsp.song_digest = [rev, lenSteps, o.loopSet ? 1 : 0, o.loopOn ? 1 : 0, o.a || 0, o.b || 0, 0, o.err || 0, seq].join(' ') + '|';
};
/* The DSP answers every link at once (job_seq + 1, job_err): queue refusals
 * in `refuse`; with `defer` set the answers wait for answer(). */
const refuse = [], waiting = [];
let defer = false;
const answer = () => { const err = waiting.shift(); seq++; digest(dLen, Object.assign({}, dOpts, { err })); };
{
    const base = globalThis.host_module_set_param;
    globalThis.host_module_set_param = (k, v) => {
        base(k, v);
        if (k !== 'song_link' && k !== 'song_link_row' && k !== 'song_clr' && k !== 'song_out' && k !== 'song_new') return;
        waiting.push(refuse.length ? refuse.shift() : 0);
        if (!defer) answer();
    };
}
/* [id, start, len, flags, tracks, slots[8]] */
const regions = (list) => {
    rig.dsp.song_sr = list.length + '|' + list.map((w) => w.slice(0, 5).join(':') + ':' + w[5].join('.') + ';').join('');
};
const N = -1;
const v0 = (w, key) => (w.find(([k]) => k === key) || [])[1] || '';
const settle = () => { S.songEditMs = -1e9; tick(8); };
const flush = () => { tick(24); return take(); };
const overview = () => { const o = frame().filter((x) => x.fam === 'SongOverview').pop(); return o ? o.d : null; };

regions([]); digest(0);
rig.dsp.song_pos = '0 0 0';
/* rows 0-2 hold a clip on every track; row 3 is empty; clips are a bar long */
for (let t = 0; t < 8; t++) for (let rw = 0; rw < 3; rw++) { S.clipNonEmpty[t][rw] = true; S.clipLength[t][rw] = 16; }
S.clipLength[1][1] = 64;                        /* track 2's clip B: 4 bars */
S.sessionView = false;                          /* the clip world on Track View */
tick(2);

step('⭐⭐ Shift + Note/Session: into the song world, over Track View; an empty song says how to begin', () => {
    chord();
    assert(S.songView && !S.sessionView, 'flags ' + [S.songView, S.sessionView]);
    const p = prompt();
    assert(p && p.title === 'SONG' && p.lines[1] === 'HOLD A STEP, TAP A CLIP', JSON.stringify(p));
});

step('⭐⭐ Shift + Note/Session leaves to the clip view it came from', () => {
    chord();
    assert(!S.songView && !S.sessionView, 'not back on Track View: ' + [S.songView, S.sessionView]);
    S.sessionView = true; tick(2);
    chord();
    assert(S.songView && !S.sessionView, 'from Session: ' + [S.songView, S.sessionView]);
    chord();
    assert(!S.songView && S.sessionView, 'not back on Session View');
});

step('⭐⭐ a plain Note/Session in the song world goes to Session View (the law)', () => {
    S.sessionView = false; tick(2);
    chord();
    assert(S.songView, 'setup');
    tap(NOTE_SESSION); tick(2);
    assert(!S.songView && S.sessionView, 'flags ' + [S.songView, S.sessionView]);
    chord();
    assert(S.songView && !S.sessionView, 'back into the song');
});

/* S1: Session row 1 on tracks 1-3, bars 1-2 · MIX: rows 2 and 3 on tracks
 * 1-2, bars 3-4 · U3: unique, every track, bars 5-6 · U4: a region saved while Combine baked (flag 2): named U too, track 1, bar 7 */
regions([[1, 0, 32, 0, 7, [0, 0, 0, N, N, N, N, N]],
         [2, 32, 32, 0, 3, [1, 2, N, N, N, N, N, N]],
         [3, 64, 32, 1, 255, [N, N, N, N, N, N, N, N]],
         [4, 96, 16, 3, 1, [N, N, N, N, N, N, N, N]]]);
rev = 2; digest(112);
settle();

step('⭐ the mirror reads song_sr', () => {
    assert(S.song.sr.length === 4 && S.song.len === 112, JSON.stringify(S.song.sr));
    assert(S.song.sr[1].slot[1] === 2 && S.song.sr[2].flags === 1, JSON.stringify(S.song.sr[1]));
});

step('⭐⭐ the overview: names on the strip, linked lanes solid and notched where the clip loops, unique dithered', () => {
    const o = overview();
    assert(o, 'no overview drawn');
    assert(JSON.stringify(o.regions.map((x) => x.name)) === JSON.stringify(['S1', 'MIX', 'U3', 'U4']), JSON.stringify(o.regions.map((x) => x.name)));
    assert(header() === 'SONG T1 | BAR 1/7', 'header ' + header());
    /* the page: 16 steps of 1 bar = 256 song steps over 128 px, 8 px a step */
    const bx = (p) => Math.floor(p * 128 / 256);
    const l0 = o.lanes[0];
    assert(l0.length === 4 && l0[0].kind === 'linked' && l0[1].kind === 'linked' && l0[2].kind === 'unique' && l0[3].kind === 'unique', JSON.stringify(l0));
    assert(o.lanes[2].length === 2 && o.lanes[4].length === 1, 'track 3 is in S1 and U3, track 5 only in U3');
    assert(o.lanes[3].length === 1 && o.lanes[3][0].kind === 'unique', 'track 4 is only in U3: ' + JSON.stringify(o.lanes[3]));
    assert(JSON.stringify(l0[0].notches) === JSON.stringify([bx(16)]), 'notches ' + JSON.stringify(l0[0].notches));
    /* on the screen: the lane is lit, the notch is dark, the unique lane has holes */
    const y = 19;
    assert(pix(bx(8), y + 1) === 1 && pix(bx(16), y + 1) === 0 && pix(bx(16), y + 3) === 1, 'the S1 lane / notch pixels');
    const ux = l0[2].x + 2;
    assert(pix(ux, y + 1) !== pix(ux + 1, y + 1), 'the unique lane is not dithered');
    assert(o.page.start === 0 && o.page.end === 256, 'page ' + JSON.stringify(o.page));
    assert(pix(0, 59) === 1 && pix(8, 59) === 1 && pix(4, 59) === 0 && pix(16, 60) === 1, 'the step ticks');
    assert(o.playhead < 0, 'a playhead while stopped');
});

step('⭐ the step LEDs: a region starts bright, continues dim (linked green, unique white), gaps dark; the playhead white', () => {
    const c = r.song.songStepColor;
    /* 11 is the palette's green, 86 its darkest twin; a unique region's default is White, DarkGrey dim */
    assert(c(0) === 11 && c(1) === 86 && c(2) === 11 && c(4) === hc.White && c(5) === hc.DarkGrey && c(6) === hc.White && c(7) === 0,
           [c(0), c(1), c(2), c(4), c(5), c(6), c(7)].join(','));
    rig.dsp.song_pos = '1 100 0'; tick(8);
    assert(c(6) === 0, 'the playhead on a white step is the step dark: ' + c(6));
    rig.dsp.song_pos = '1 40 0'; tick(8);
    assert(c(2) === hc.White, 'playhead ' + c(2));
    const ph = Math.floor(40 * 128 / 256);
    assert(overview().playhead === ph, 'the playhead is not drawn');
    /* lit across a gap (track 4 has nothing in MIX), dark through a lit lane (track 1) */
    assert(pix(ph, 19 + 3 * 5 + 1) === 1 && pix(ph, 19 + 1) === 0, 'the playhead pixels: ' + [pix(ph, 35), pix(ph, 20)]);
    rig.dsp.song_pos = '0 0 0'; tick(8);
});

step('⭐⭐ a link to an empty clip is an outline, and the held region says EMPTY where the place is', () => {
    S.clipNonEmpty[0][0] = false; tick(2);
    let o = overview();
    const e = o.lanes[0][0];
    assert(e.kind === 'empty' && o.lanes[1][0].kind === 'linked', JSON.stringify(o.lanes[0][0]));
    const y = 19;
    assert(pix(e.x + 4, y) === 1 && pix(e.x + 4, y + 1) === 0 && pix(e.x + 4, y + 3) === 1, 'an outline, hollow inside');
    assert(o.right === 'BAR 1/7', 'not held: the place ' + o.right);
    stepDown(0); tick(2);
    o = overview();
    assert(o.right === 'S1 1 EMPTY' && header() === 'SONG T1 | S1 1 EMPTY', 'one of three empty: ' + header());
    S.clipNonEmpty[1][0] = false; S.clipNonEmpty[2][0] = false; tick(2);
    assert(overview().right === 'S1 EMPTY', 'all empty: ' + overview().right);
    /* ...and once the hold is the menu, its header says it in LINKED's place */
    S.clipNonEmpty[1][0] = true; S.clipNonEmpty[2][0] = true;
    const f = S.clockFollowTicks; S.clockFollowTicks = true;
    const t0 = S.clockMs;
    while (S.clockMs - t0 < 1200) tick(1);
    S.clockFollowTicks = f;
    const mh = frame().filter((x) => x.fam === 'KitHeader').pop();
    assert(mh && /^S1  BARS? [0-9-]+  1 EMPTY$/.test(mh.d.text), 'the menu header: ' + (mh && mh.d.text));
    S.clipNonEmpty[0][0] = true; tick(2);
    const mh2 = frame().filter((x) => x.fam === 'KitHeader').pop();
    assert(mh2 && / {2}LINKED$/.test(mh2.d.text), 'a live link: LINKED again: ' + (mh2 && mh2.d.text));
    S.clipNonEmpty[0][0] = false;
    stepUp(0); tick(2);
    for (let t = 0; t < 3; t++) S.clipNonEmpty[t][0] = true;
    tick(2);
    assert(overview().lanes[0][0].kind === 'linked' && overview().right === 'BAR 1/7', 'back to a live link');
});

step('⭐⭐ Shift + < > zooms on the fixed ladder (1/4 .. 8 bars) keeping the place; < > page', () => {
    cc(SHIFT, 127);
    tap(RIGHT); assert(S.songZoom === 8, 'zoom in ' + S.songZoom);
    tap(RIGHT); assert(S.songZoom === 4, 'zoom in ' + S.songZoom);
    tap(RIGHT); assert(S.songZoom === 4, 'past 1/4: ' + S.songZoom);
    cc(SHIFT, 0); tick();
    assert(header() === 'SONG T1 | 1/4  1.1', 'header ' + header());
    tap(RIGHT); tap(RIGHT);
    assert(S.songPage === 2 && r.song.songStepPos(0) === 128, 'page ' + S.songPage);
    const o = overview();
    /* the screen is the page: its 16 steps of 1/4 from bar 9 (2 bars a page at 1/4) */
    assert(o.page.start === 128 && o.page.end === 192, 'the screen did not page: ' + JSON.stringify(o.page));
    cc(SHIFT, 127); tap(LEFT); cc(SHIFT, 0); tick();
    assert(S.songZoom === 8 && r.song.songStepPos(0) === 128, 'zoom out lost the place: ' + S.songZoom + ' ' + r.song.songStepPos(0));
    cc(SHIFT, 127); for (let i = 0; i < 6; i++) tap(LEFT); cc(SHIFT, 0); tick();
    assert(S.songZoom === 128, 'zoom out to 8 bars ' + S.songZoom);
    assert(/^SONG T1 \| 8 BARS/.test(header()), 'header ' + header());
    S.actionPopupLines = [];
    cc(SHIFT, 127); tap(RIGHT); tap(RIGHT); cc(SHIFT, 0); tick();
    assert(S.songZoom === 32, '2 bars ' + S.songZoom);
    assert(!(S.actionPopupLines || []).length, 'a zoom put up a card: ' + JSON.stringify(S.actionPopupLines));
    S.songZoom = 16; S.songPage = 0; tick();
    tap(LEFT);
    assert(S.songPage === 0, 'paged before the start');
});

step('⭐⭐ hold an EMPTY step: the screen says so, the pads are the Session grid, the scenes light', () => {
    take();
    stepDown(8);                                   /* bar 9: after U4 */
    const p = prompt();
    assert(p && p.title === 'BAR 9' && p.lines[0] === 'EMPTY STEP' && p.lines[1] === 'TAP CLIPS OR A SCENE,' && p.lines[2] === 'OR A STEP: EMPTY REGION', JSON.stringify(p));
    tick(2);
    assert(rig.leds.get(padFor(1, 0)) !== undefined && rig.leds.get(padFor(1, 0)) !== 0, 'track 2 row 1 is dark on the pads');
    assert(rig.leds.get(padFor(1, 3)) === 0, 'an empty Session slot is lit: ' + rig.leds.get(padFor(1, 3)));
    assert(rig.btn.get(sideFor(0)) === hc.DarkGrey && rig.btn.get(sideFor(3)) === 0, 'side buttons ' + [rig.btn.get(sideFor(0)), rig.btn.get(sideFor(3))]);
});

step('⭐⭐ + tap a clip: song_link; the screen lists it and the length', () => {
    note(padFor(1, 1), 100); note(padFor(1, 1), 0);
    const w = flush();
    assert(w.some(([k, v]) => k === 'song_link' && v === '128 1 1'), JSON.stringify(w));
    const l = list();
    const h = frame().filter((x) => x.fam === 'KitHeader').pop();
    assert(h && h.d.text === 'NEW REGION  BAR 9', JSON.stringify(h && h.d));
    assert(l && l.rows[0].label === 'T2  Clip B' && l.rows[0].value === '4 BARS', JSON.stringify(l && l.rows));
    assert(l.rows[l.rows.length - 1].label === 'Length' && l.rows[l.rows.length - 1].value === '4 BARS', JSON.stringify(l.rows));
});

step('⭐⭐ + a scene side button: song_link_row; release: song_link_done, after the links', () => {
    cc(sideFor(2), 127); cc(sideFor(2), 0);
    stepUp(8);
    const w = flush();
    const keys = w.map(([k, v]) => k + '=' + v);
    assert(keys.indexOf('song_link_row=128 2') >= 0, JSON.stringify(keys));
    assert(keys.indexOf('song_link_done=') > keys.indexOf('song_link_row=128 2'), 'done before the link: ' + JSON.stringify(keys));
    assert(!S.songHeld, 'still held');
});

step('⭐ two pads tapped together: both links reach the DSP (one a poll, never coalesced)', () => {
    /* the param lane keeps only the last of two writes to one key before it
     * drains: each link must leave on a tick of its own */
    const at = [], keep = globalThis.host_module_set_param;
    globalThis.host_module_set_param = (k, v) => { if (/^song_link/.test(k)) at.push(S.tickCount); keep(k, v); };
    stepDown(9);
    note(padFor(0, 0), 100); note(padFor(2, 0), 100); note(padFor(0, 0), 0); note(padFor(2, 0), 0);
    stepUp(9);
    const w = flush().filter(([k]) => /^song_link/.test(k)).map(([k, v]) => k + '=' + v);
    globalThis.host_module_set_param = keep;
    assert(JSON.stringify(w) === JSON.stringify(['song_link=144 0 0', 'song_link=144 2 0', 'song_link_done=']), JSON.stringify(w));
    assert(at.length === 3 && new Set(at).size === 3, 'two links left on one tick: ' + JSON.stringify(at));
});

step('Up / Down under a held step scroll the Session rows the pads show', () => {
    stepDown(10);
    cc(DOWN, 127); cc(DOWN, 0);
    assert(S.sceneRow === 1, 'row ' + S.sceneRow);
    note(padFor(4, 0), 100); note(padFor(4, 0), 0);
    cc(UP, 127); cc(UP, 0);
    stepUp(10);
    const w = flush();
    assert(w.some(([k, v]) => k === 'song_link' && v === '160 4 1'), JSON.stringify(w));
    assert(S.sceneRow === 0, 'row ' + S.sceneRow);
});

step('⭐ a new region\'s length: its longest clip, up to the next region', () => {
    S.songZoom = 4; S.songPage = 0; tick();        /* quarter notes */
    regions([[1, 0, 32, 0, 7, [0, 0, 0, N, N, N, N, N]], [2, 64, 32, 0, 3, [1, 2, N, N, N, N, N, N]]]);
    rev++; digest(96); settle();
    stepDown(9);                                   /* step 9 = song step 36: a gap, the next region at 64 */
    note(padFor(1, 1), 100); note(padFor(1, 1), 0);   /* a 4-bar clip */
    const l = list();
    stepUp(9); flush();
    assert(l && l.rows[l.rows.length - 1].value === '7 BEATS', 'length ' + JSON.stringify(l && l.rows));
    assert(l.rows[l.rows.length - 1].label === 'Length to next', 'the screen does not say the next region cut it: ' + l.rows[l.rows.length - 1].label);
    S.songZoom = 16; S.songPage = 0;
    regions([[1, 0, 32, 0, 7, [0, 0, 0, N, N, N, N, N]],
             [2, 32, 32, 0, 3, [1, 2, N, N, N, N, N, N]],
             [3, 64, 32, 1, 255, [N, N, N, N, N, N, N, N]],
             [4, 96, 16, 3, 1, [N, N, N, N, N, N, N, N]]]);
    rev++; digest(112); settle();
});

step('⭐⭐ hold a step inside a region: it is drawn held; a clip replaces that track\'s', () => {
    stepDown(1);                                   /* bar 2: inside S1 */
    const o = overview();
    assert(o && o.regions[0].held && !o.regions[1].held, 'the region is not shown held: ' + JSON.stringify(o && o.regions));
    const hx = o.regions[0].x + o.regions[0].w - 2, mx = o.regions[1].x + o.regions[1].w - 2;
    assert(pix(hx, 14) === 1 && pix(mx, 14) === 0, 'the held region is not filled on the strip');
    note(padFor(3, 2), 100); note(padFor(3, 2), 0);
    const h = frame().filter((x) => x.fam === 'KitHeader').pop();
    assert(h && h.d.text === 'S1  BAR 2', JSON.stringify(h && h.d));
    const l = list();
    assert(l.rows[l.rows.length - 1].value === '2 BARS' && l.rows[l.rows.length - 1].label === 'Length',
           'the region keeps its length: ' + JSON.stringify(l.rows));
    stepUp(1);
    const w = flush();
    assert(w.some(([k, v]) => k === 'song_link' && v === '16 3 2'), JSON.stringify(w));
});

const led = (t, row) => rig.leds.get(padFor(t, row));
/* the held region's pads blink (track color / dim): tick to the blink's on or
 * off half on a clock that follows the ticks, then read */
const phase = (want) => {
    const f = S.clockFollowTicks; S.clockFollowTicks = true;
    for (let i = 0; i < 200; i++) { tick(1); if ((Math.floor(S.clockMs / 220) % 2) === want) break; }
    S.clockFollowTicks = f;
};
const blinks = (t, row) => { phase(1); const a = led(t, row); phase(0); const b = led(t, row); return a === trackColor(t) && b === trackDimColor(t); };
const S4L = [[1, 0, 32, 0, 7, [0, 0, 0, N, N, N, N, N]],
             [2, 32, 32, 0, 3, [1, 2, N, N, N, N, N, N]],
             [3, 64, 32, 1, 255, [N, N, N, N, N, N, N, N]],
             [4, 96, 16, 3, 1, [N, N, N, N, N, N, N, N]]];

step('⭐⭐ a held linked region on the pads: its clips bright, the other clips dim, an empty slot off', () => {
    take();
    stepDown(1);                                   /* inside S1: tracks 1-3 on clip A */
    tick(2);
    assert(blinks(0, 0) && blinks(2, 0), 'the region\'s clips do not blink: ' + [led(0, 0), led(2, 0)]);
    assert(led(3, 0) === trackDimColor(3) && led(0, 1) === trackDimColor(0), 'the other clips: ' + [led(3, 0), led(0, 1)]);
    assert(led(0, 3) === 0, 'an empty slot: ' + led(0, 3));
    assert(rig.btn.get(sideFor(0)) === hc.DarkGrey, 'the scenes are not lit');
    stepUp(1); flush();
});

step('⭐⭐ tap a held linked region\'s bright clip: that track is taken out (song_out at the region)', () => {
    take();
    stepDown(1);
    note(padFor(1, 0), 100); note(padFor(1, 0), 0);
    const p = r.S.actionPopupLines.slice();
    const w = flush();
    assert(w.some(([k, v]) => k === 'song_out' && v === '0 1'), JSON.stringify(w));
    assert(!w.some(([k]) => /^song_link$/.test(k)), 'linked instead: ' + JSON.stringify(w));
    assert(p[0] === 'T2 TAKEN OUT' && p[1] === 'OF S1', 'popup ' + JSON.stringify(p));
    assert(S.song.sr[0].tracks === 5 && S.song.sr[0].slot[1] === -1, 'the mirror: ' + JSON.stringify(S.song.sr[0]));
    tick(2);
    assert(led(1, 0) === trackDimColor(1), 'its clip still bright: ' + led(1, 0));
    /* another clip on a track in it still switches it */
    note(padFor(0, 1), 100); note(padFor(0, 1), 0);
    stepUp(1);
    const w2 = flush();
    assert(w2.some(([k, v]) => k === 'song_link' && v === '16 0 1') && !w2.some(([k]) => k === 'song_out'), JSON.stringify(w2));
    regions(S4L); rev++; digest(112); settle();
});

step('⭐⭐ a held unique region: its tracks on the top row, the rows below grey, no scenes', () => {
    regions([[1, 0, 32, 0, 7, [0, 0, 0, N, N, N, N, N]], [3, 64, 32, 1, 5, [N, N, N, N, N, N, N, N]]]);
    rev++; digest(96); settle();
    take();
    stepDown(4);                                   /* bar 5: the unique region, tracks 1 and 3 */
    tick(2);
    assert(blinks(0, 0) && blinks(2, 0), 'its tracks do not blink: ' + [led(0, 0), led(2, 0)]);
    phase(1);
    assert(led(1, 0) === 0 && led(7, 0) === 0, 'a track not in it is lit: ' + [led(1, 0), led(7, 0)]);
    assert(led(0, 1) === hc.DarkGrey && led(1, 2) === hc.DarkGrey && led(0, 3) === hc.DarkGrey, 'the rows below: ' + [led(0, 1), led(1, 2), led(0, 3)]);
    assert(rig.btn.get(sideFor(0)) === 0, 'a scene is lit: ' + rig.btn.get(sideFor(0)));
    stepUp(4); flush();
});

step('⭐⭐ Copy in: Note/Session on a held unique region shows Session; a tap copies, a track with a clip there needs a second tap', () => {
    regions([[1, 0, 32, 0, 7, [0, 0, 0, N, N, N, N, N]], [3, 64, 32, 1, 5, [N, N, N, N, N, N, N, N]]]);
    rev++; digest(96); settle();
    take();
    stepDown(4); tick(2);
    tap(NOTE_SESSION); tick(2);
    assert(S.songView && !S.sessionView, 'left the song world: ' + [S.songView, S.sessionView]);
    let p = prompt();
    assert(p && p.title === 'COPY TO U2' && p.lines[0] === 'TAP A CLIP TO COPY IT', 'the screen: ' + JSON.stringify(p));
    /* the Session grid: clips dim, an empty slot off, the rows' side buttons lit */
    phase(1);
    assert(led(1, 0) === trackDimColor(1) && led(0, 1) === trackDimColor(0) && led(1, 3) === 0, 'the grid: ' + [led(1, 0), led(0, 1), led(1, 3)]);
    assert(rig.btn.get(sideFor(0)) === hc.DarkGrey, 'a row with clips is dark: ' + rig.btn.get(sideFor(0)));
    /* a track not in the region: one tap copies */
    note(padFor(1, 1), 100); note(padFor(1, 1), 0);
    let w = flush();
    assert(w.some(([k, v]) => k === 'song_link' && v === '64 1 1'), 'T2 not copied: ' + JSON.stringify(w));
    assert(blinks(1, 1), 'the copied clip does not blink: ' + led(1, 1));
    p = prompt();
    assert(p.lines[0] === 'COPIED IN: T2B', 'the screen after: ' + JSON.stringify(p));
    note(padFor(1, 1), 100); note(padFor(1, 1), 0);
    w = flush();
    assert(!w.some(([k]) => k === 'song_link') && prompt().lines[0] === 'COPIED IN: T2B', 'the clip just copied, tapped again: ' + JSON.stringify(w));
    /* a track with a clip in the region: the first tap asks, the second replaces */
    note(padFor(0, 2), 100); note(padFor(0, 2), 0);
    w = flush();
    assert(!w.some(([k]) => k === 'song_link'), 'replaced on one tap: ' + JSON.stringify(w));
    p = prompt();
    assert(p.lines[0] === 'T1 HAS A CLIP IN U2' && p.lines[1] === 'TAP AGAIN TO REPLACE', 'not asked: ' + JSON.stringify(p));
    note(padFor(0, 2), 100); note(padFor(0, 2), 0);
    w = flush();
    assert(w.some(([k, v]) => k === 'song_link' && v === '64 0 2'), 'the second tap did not replace: ' + JSON.stringify(w));
    /* another pad between the taps: that one asks instead */
    note(padFor(2, 0), 100); note(padFor(2, 0), 0);
    note(padFor(2, 1), 100); note(padFor(2, 1), 0);
    w = flush();
    assert(!w.some(([k]) => k === 'song_link'), 'a different pad confirmed: ' + JSON.stringify(w));
    /* too slow: the question goes, the next tap asks again */
    {
        const f = S.clockFollowTicks; S.clockFollowTicks = true;
        const t0 = S.clockMs;
        while (S.clockMs - t0 < 1600) tick(1);
        S.clockFollowTicks = f;
    }
    p = prompt();
    assert(p.lines[0] === 'COPIED IN: T1C T2B', 'the question stayed: ' + JSON.stringify(p));
    note(padFor(2, 1), 100); note(padFor(2, 1), 0);
    w = flush();
    assert(!w.some(([k]) => k === 'song_link') && prompt().lines[1] === 'TAP AGAIN TO REPLACE', 'a late second tap replaced: ' + JSON.stringify(w));
    /* a side button: the row, asked first (tracks in it have clips) */
    tap(sideFor(0));                               /* row A */
    w = flush();
    assert(!w.some(([k]) => /^song_link/.test(k)), 'the row on one press: ' + JSON.stringify(w));
    p = prompt();
    assert(/^ROW . REPLACES CLIPS$/.test(p.lines[0]) && p.lines[1] === 'PRESS AGAIN TO REPLACE', 'not asked: ' + JSON.stringify(p));
    tap(sideFor(0));
    w = flush();
    assert(w.some(([k]) => k === 'song_link_row' && v0(w, 'song_link_row') === '64 0'), 'the row: ' + JSON.stringify(w));
    /* the jog and its click do nothing here (no region menu) */
    tap(JOG); w = flush();
    assert(!w.length && prompt().title === 'COPY TO U2', 'the click did something: ' + JSON.stringify(w));
    /* Note/Session again: the region's own view, not the list of what went in */
    tap(NOTE_SESSION); tick(2);
    phase(1);
    assert(led(0, 1) === hc.DarkGrey && rig.btn.get(sideFor(0)) === 0, 'not the region\'s view: ' + [led(0, 1), rig.btn.get(sideFor(0))]);
    assert(!prompt() || !/^COPY/.test(prompt().title), 'still copying');
    assert(overview(), 'the region is not shown');
    stepUp(4); flush();
    assert(!S.sessionView && S.songView, 'the release left the song world');
});

step('⭐ Note/Session on a held LINKED region is not Copy in', () => {
    regions([[1, 0, 32, 0, 7, [0, 0, 0, N, N, N, N, N]]]); rev++; digest(32); settle(); take();
    stepDown(0); tick(2);
    cc(NOTE_SESSION, 127);
    assert(!(S.songHeld && S.songHeld.copy), 'a linked region took Copy in');
    cc(NOTE_SESSION, 0); tick(2);
    stepUp(0); flush();
    if (S.sessionView) { tap(NOTE_SESSION); tick(2); }
    if (!S.songView) chord();
    /* (the steps after this one start from the unique-region song above) */
    regions([[1, 0, 32, 0, 7, [0, 0, 0, N, N, N, N, N]], [3, 64, 32, 1, 5, [N, N, N, N, N, N, N, N]]]);
    rev++; digest(96); settle(); take();
});

step('⭐⭐ a held unique region takes no Session clip: a lower pad, an unlit top pad and a scene do nothing', () => {
    take();
    stepDown(4);
    note(padFor(1, 1), 100); note(padFor(1, 1), 0);
    note(padFor(1, 0), 100); note(padFor(1, 0), 0);
    note(padFor(0, 2), 100); note(padFor(0, 2), 0);
    cc(sideFor(0), 127); cc(sideFor(0), 0);
    stepUp(4);
    const w = flush();
    assert(!w.some(([k]) => /^song_(link|link_row|clr|out)$/.test(k)), JSON.stringify(w));
    assert(S.song.sr[1].tracks === 5, 'the mirror changed');
});

step('⭐⭐ a held unique region\'s lit top pad takes that track out — asked first, a second tap does it; the last one out deletes the region', () => {
    take();
    stepDown(4);
    note(padFor(2, 0), 100); note(padFor(2, 0), 0);
    let w = flush();
    assert(!w.some(([k]) => k === 'song_out'), 'the first tap took it out: ' + JSON.stringify(w));
    let q = prompt();
    assert(q && q.title === 'TAKE OUT T3' && q.lines[0] === 'ITS NOTES IN U2 GO' && q.lines[1] === 'TAP AGAIN TO TAKE OUT', 'the ask: ' + JSON.stringify(q));
    /* too slow: the question goes, and the next tap asks again */
    {
        const f = S.clockFollowTicks; S.clockFollowTicks = true;
        const t0 = S.clockMs;
        while (S.clockMs - t0 < 1600) tick(1);
        S.clockFollowTicks = f;
    }
    q = prompt();
    assert(!q || q.title !== 'TAKE OUT T3', 'the question stayed: ' + JSON.stringify(q));
    note(padFor(2, 0), 100); note(padFor(2, 0), 0);
    assert(!take().some(([k]) => k === 'song_out'), 'a late second tap took it out');
    note(padFor(2, 0), 100); note(padFor(2, 0), 0);
    w = flush();
    assert(w.some(([k, v]) => k === 'song_out' && v === '64 2'), JSON.stringify(w));
    assert(S.song.sr[1].tracks === 1, 'the mirror: ' + JSON.stringify(S.song.sr[1]));
    tick(2);
    assert(blinks(0, 0) && led(2, 0) === 0 && (phase(1), led(2, 0) === 0), 'the top row: ' + [led(2, 0), led(0, 0)]);
    note(padFor(0, 0), 100); note(padFor(0, 0), 0);
    q = prompt();
    assert(q && q.lines[0] === 'U2 IS DELETED', 'the last track\'s ask: ' + JSON.stringify(q));
    note(padFor(0, 0), 100); note(padFor(0, 0), 0);
    const p = r.S.actionPopupLines.slice();
    w = flush();
    assert(w.some(([k, v]) => k === 'song_out' && v === '64 0'), JSON.stringify(w));
    assert(S.song.sr.length === 1 && S.song.len === 32, 'the region is still there: ' + JSON.stringify(S.song.sr));
    assert(p[0] === 'T1 TAKEN OUT' && p[1] === 'U2 DELETED', 'popup ' + JSON.stringify(p));
    q = prompt();
    assert(q && q.lines[0] === 'EMPTY STEP', 'the hold is not a new one: ' + JSON.stringify(q));
    stepUp(4); flush();
});

step('⭐ an empty region\'s last track out: the region stays, empty', () => {
    regions([[5, 0, 32, 5, 2, [N, N, N, N, N, N, N, N]]]); rev++; digest(32); settle();
    take();
    stepDown(1);
    note(padFor(1, 0), 100); note(padFor(1, 0), 0);
    assert(!take().some(([k]) => k === 'song_out'), 'a unique region\'s track out without asking');
    note(padFor(1, 0), 100); note(padFor(1, 0), 0);   /* (the second tap: its copy goes) */
    const w = flush();
    assert(w.some(([k, v]) => k === 'song_out' && v === '0 1'), JSON.stringify(w));
    assert(S.song.sr.length === 1 && S.song.sr[0].tracks === 0, 'the empty region went: ' + JSON.stringify(S.song.sr));
    stepUp(1); flush();
    regions(S4L); rev++; digest(112); settle();
});

step('⭐⭐ the last track out of a region held mid-way: the hold is new at its start, a clip goes back there', () => {
    regions([[1, 0, 32, 0, 1, [0, N, N, N, N, N, N, N]]]); rev++; digest(32); settle();
    take();
    stepDown(1);                                   /* bar 2 of a 2-bar region, track 1 alone */
    note(padFor(0, 0), 100); note(padFor(0, 0), 0);
    let q = prompt();
    assert(q && q.title === 'TAKE OUT T1' && q.lines[0] === 'S1 IS DELETED', 'the last track of a linked region: not asked ' + JSON.stringify(q));
    assert(!take().some(([k]) => k === 'song_out'), 'out without asking');
    note(padFor(0, 0), 100); note(padFor(0, 0), 0);
    let w = flush();
    assert(w.some(([k, v]) => k === 'song_out' && v === '0 0'), JSON.stringify(w));
    assert(!S.song.sr.length, 'the region is still there');
    note(padFor(0, 0), 100); note(padFor(0, 0), 0);
    stepUp(1);
    w = flush();
    assert(w.some(([k, v]) => k === 'song_link' && v === '0 0 0'), 'not back at the region\'s start: ' + JSON.stringify(w));
    regions(S4L); rev++; digest(112); settle();
});

step('⭐⭐ the last track out, then a later step: an empty region from the region\'s start', () => {
    regions([[1, 0, 32, 0, 1, [0, N, N, N, N, N, N, N]]]); rev++; digest(32); settle();
    take();
    stepDown(1);
    note(padFor(0, 0), 100); note(padFor(0, 0), 0);
    note(padFor(0, 0), 100); note(padFor(0, 0), 0);   /* (asked, then out) */
    flush();
    stepDown(2); stepUp(2);
    stepUp(1);
    const w = flush();
    assert(w.some(([k, v]) => k === 'song_new' && v === '0 48'), JSON.stringify(w));
    regions(S4L); rev++; digest(112); settle();
});

step('⭐ a refused take-out of the last track: the hold gets its place back (a step tap resizes)', () => {
    regions([[1, 0, 32, 0, 1, [0, N, N, N, N, N, N, N]]]); rev++; digest(32); settle();
    take();
    stepDown(1);
    refuse.push(1);
    note(padFor(0, 0), 100); note(padFor(0, 0), 0);
    note(padFor(0, 0), 100); note(padFor(0, 0), 0);   /* (asked, then out) */
    let w = flush();
    assert(w.some(([k, v]) => k === 'song_out' && v === '0 0'), JSON.stringify(w));
    settle();
    assert(S.song.sr.length === 1, 'the region did not come back: ' + JSON.stringify(S.song.sr));
    stepDown(0); stepUp(0);
    w = flush();
    assert(w.some(([k, v]) => k === 'song_len' && v === '0 16') && !w.some(([k]) => k === 'song_new'), 'the hold lost its region: ' + JSON.stringify(w));
    waiting.push(0); answer();
    stepUp(1); flush();
    regions(S4L); rev++; digest(112); settle();
});

step('⭐ a take-out while a link is unanswered: TAP AGAIN, nothing sent', () => {
    take();
    stepDown(1);                                   /* inside S1 */
    defer = true;
    note(padFor(4, 0), 100); note(padFor(4, 0), 0);   /* a link out, its answer late */
    tick(6);
    note(padFor(0, 0), 100); note(padFor(0, 0), 0);
    const p = r.S.actionPopupLines.slice();
    tick(12);
    const w = take();
    assert(!w.some(([k]) => k === 'song_out'), 'sent behind a link: ' + JSON.stringify(w));
    assert(p[0] === 'CAN NOT TAKE OUT' && p[1] === 'TAP AGAIN', 'popup ' + JSON.stringify(p));
    defer = false;
    while (waiting.length) answer();
    stepUp(1); flush();
});

step('⭐⭐ a region two steps long, its second step tapped from its start: down to one step; longer ones end where the tap ends', () => {
    S.songZoom = 16; S.songPage = 0;
    regions([[1, 0, 32, 0, 1, [0, N, N, N, N, N, N, N]]]); rev++; digest(32); settle(); take();
    stepDown(0); stepDown(1); stepUp(1); stepUp(0);
    let w = flush();
    assert(w.some(([k, v]) => k === 'song_len' && v === '0 16') && S.song.sr[0].len === 16, 'two steps, the second tapped: ' + JSON.stringify(w));
    waiting.push(0); answer();
    regions([[1, 0, 48, 0, 1, [0, N, N, N, N, N, N, N]]]); rev++; digest(48); settle(); take();
    stepDown(0); stepDown(2); stepUp(2); stepUp(0);
    w = flush();
    assert(!w.some(([k]) => k === 'song_len') && S.song.sr[0].len === 48, 'three steps, the last tapped: nothing changes ' + JSON.stringify(w));
    stepDown(0); stepDown(1); stepUp(1); stepUp(0);
    w = flush();
    assert(w.some(([k, v]) => k === 'song_len' && v === '0 32'), 'three steps, the second tapped: two ' + JSON.stringify(w));
    waiting.push(0); answer();
    regions(S4L); rev++; digest(112); settle(); take();
});

step('⭐ after a resize cut the region short of the held step, the pads show the step\'s own place', () => {
    take();
    stepDown(1);                                   /* bar 2 of S1 */
    stepDown(0); stepUp(0);                        /* S1 cut to one bar: the held step is past it */
    const wl = flush();
    assert(wl.some(([k, v]) => k === 'song_len' && v === '0 16'), 'set up: the resize ' + JSON.stringify(wl));
    waiting.push(0); answer();                     /* (song_len answered: this fake answers only the links) */
    regions([[1, 0, 16, 0, 7, [0, 0, 0, N, N, N, N, N]], [2, 32, 32, 0, 3, [1, 2, N, N, N, N, N, N]]]); rev++; digest(64); settle();
    tick(2);
    assert(led(0, 0) === trackDimColor(0), 'S1\'s clip lit for a step past it: ' + led(0, 0));
    note(padFor(0, 0), 100); note(padFor(0, 0), 0);
    stepUp(1);
    const w = flush();
    assert(w.some(([k, v]) => k === 'song_link' && v === '16 0 0') && !w.some(([k]) => k === 'song_out'), JSON.stringify(w));
    regions(S4L); rev++; digest(112); settle();
});

step('⭐ a new hold\'s clip tapped again before the song shows its region: nothing is taken out', () => {
    take();
    defer = true;
    stepDown(9);                                   /* bar 10: a gap */
    note(padFor(0, 0), 100); note(padFor(0, 0), 0);
    tick(2);
    note(padFor(0, 0), 100); note(padFor(0, 0), 0);
    tick(24);
    const w = take();
    assert(!w.some(([k]) => k === 'song_out'), 'took out a region not there yet: ' + JSON.stringify(w));
    defer = false;
    while (waiting.length) answer();
    stepUp(9); flush();
});

step('⭐⭐ a refusal from the DSP: a popup says why, and takes back only its own link', () => {
    stepDown(2);                                   /* inside MIX */
    note(padFor(5, 0), 100); note(padFor(5, 0), 0);   /* accepted */
    refuse.push(3);
    note(padFor(6, 0), 100); note(padFor(6, 0), 0);   /* refused */
    flush();
    assert(S.actionPopupLines.join('|') === 'CAN NOT ASSIGN|TOO MANY AT ONCE', JSON.stringify(S.actionPopupLines));
    const l = list();
    assert(l && l.rows.length === 2 && l.rows[0].label === 'T6  Clip A', 'the refusal took the wrong clip back: ' + JSON.stringify(l && l.rows));
    stepUp(2); flush();
});

step('⭐⭐ a refusal then a success, answered back to back: both seen, in order', () => {
    S.actionPopupLines = [];
    stepDown(2);
    refuse.push(4);
    note(padFor(5, 0), 100); note(padFor(5, 0), 0);
    note(padFor(6, 0), 100); note(padFor(6, 0), 0);
    flush();
    assert(S.actionPopupLines.join('|') === 'CAN NOT ASSIGN|CLIP IS EMPTY', 'the refusal was not seen: ' + JSON.stringify(S.actionPopupLines));
    const l = list();
    assert(l && l.rows.length === 2 && l.rows[0].label === 'T7  Clip A', 'the wrong link was taken back: ' + JSON.stringify(l && l.rows));
    stepUp(2); flush();
});

step('⭐ a refusal answered after the same track was re-linked keeps the newer clip', () => {
    defer = true;
    stepDown(2);
    refuse.push(8);
    note(padFor(5, 0), 100); note(padFor(5, 0), 0);   /* refused, its answer late */
    note(padFor(5, 1), 100); note(padFor(5, 1), 0);   /* track 6 again, clip B */
    tick(8);
    answer(); tick(8);
    const l = list();
    defer = false;
    while (waiting.length) answer();
    stepUp(2); flush();
    assert(l && l.rows[0].label === 'T6  Clip B', 'the refusal took the newer clip back: ' + JSON.stringify(l && l.rows));
});

step('⭐⭐ a late refusal of a released hold never touches the next hold', () => {
    defer = true;
    stepDown(2);
    refuse.push(8);
    note(padFor(5, 0), 100); note(padFor(5, 0), 0);
    stepUp(2); tick(8);
    stepDown(3);
    note(padFor(5, 0), 100); note(padFor(5, 0), 0);
    tick(8);
    answer();                                      /* the first hold's refusal lands now */
    tick(8);
    const l = list();
    assert(l && l.rows[0].label === 'T6  Clip A', 'the next hold lost its clip: ' + JSON.stringify(l && l.rows));
    defer = false;
    while (waiting.length) answer();
    stepUp(3);
    const w = flush().filter(([k]) => /^song_link/.test(k)).map(([k, v]) => k + '=' + v);
    assert(JSON.stringify(w) === JSON.stringify(['song_link=32 5 0', 'song_link_done=', 'song_link=48 5 0', 'song_link_done=']), JSON.stringify(w));
    rev++; digest(112); settle();
});

step('⭐⭐ with no step held the pads play the active track, never the song', () => {
    take();
    S.lastPlayedNote = -1;
    note(68, 100);
    const played = S.lastPlayedNote, live = S.liveActiveNotes.size;
    note(68, 0); tick(2);
    const w = take();
    assert(!w.some(([k]) => /^song_/.test(k)), 'a pad reached the song: ' + JSON.stringify(w));
    assert(!S.songPadsDown.size, 'the song kept the pad');
    assert(played >= 0 && live > 0, 'the instrument heard nothing: ' + [played, live]);
});

step('⭐⭐ Play: from the song start with no loop', () => {
    rig.writes.length = 0;
    tap(PLAY);
    assert(rig.writes.some(([k, v]) => k === 'song_play' && v === '0'), JSON.stringify(rig.writes));
});

step('⭐ Loop + two steps sets the song loop (in song steps), and Play then starts at its start', () => {
    take();
    cc(LOOP, 127); stepDown(2); stepDown(3); stepUp(3); stepUp(2);
    const p = prompt();
    cc(LOOP, 0); tick();
    assert(p && p.title === 'SONG LOOP' && p.lines[0] === 'BARS 3-4', JSON.stringify(p));
    const w = take();
    assert(w.some(([k, v]) => k === 'song_loop' && v === '32 64'), JSON.stringify(w));
    rig.writes.length = 0;
    tap(PLAY);
    assert(rig.writes.some(([k, v]) => k === 'song_play' && v === '32'), JSON.stringify(rig.writes));
    assert(header() === 'SONG T1  LOOP | BAR 3/7', 'the header names where Play starts (and the loop): ' + header());
});

step('⭐ Loop + two steps at 1/4 note sets a loop on beats', () => {
    S.songZoom = 4; S.songPage = 0; tick();
    take();
    cc(LOOP, 127); stepDown(1); stepDown(6); stepUp(6); stepUp(1); cc(LOOP, 0); tick();
    assert(take().some(([k, v]) => k === 'song_loop' && v === '4 28'), 'quarter-note loop');
    S.songZoom = 16; tick();
    cc(LOOP, 127); cc(LOOP, 0); tick();            /* a tap: off */
    assert(!S.song.loopOn, 'Loop tap did not turn it off');
});

step('⭐⭐ hold a step + Play plays from that step, loop or not', () => {
    rig.writes.length = 0;
    stepDown(5); tap(PLAY); stepUp(5);
    assert(rig.writes.some(([k, v]) => k === 'song_play' && v === '80'), JSON.stringify(rig.writes));
    assert(!rig.writes.some(([k]) => k === 'song_link_done'), 'a Play hold ended a link gesture it never started');
});

step('⭐⭐ playing, hold a step + Play: the jump waits for Launch quantize (song_jump); Shift + Play jumps now', () => {
    S.playing = true; S.launchQuant = 5;
    /* the transport plays but the song does not run: the engine would start
     * it at once, so it is song_play, and no JUMP … AT NEXT BAR notice */
    S.song.run = false; S.actionPopupLines = []; rig.writes.length = 0;
    stepDown(5); tap(PLAY); stepUp(5);
    assert(rig.writes.some(([k, v]) => k === 'song_play' && v === '80') && !rig.writes.some(([k]) => k === 'song_jump'),
           'song not running: ' + JSON.stringify(rig.writes));
    assert(!/^JUMP/.test((S.actionPopupLines || []).join('|')), 'a jump notice with the song not running');
    S.song.run = true;
    rig.writes.length = 0;
    stepDown(5); tap(PLAY); stepUp(5);
    assert(rig.writes.some(([k, v]) => k === 'song_jump' && v === '80') && !rig.writes.some(([k]) => k === 'song_play'), JSON.stringify(rig.writes));
    assert((S.actionPopupLines || []).join('|') === 'JUMP TO BAR 6|AT NEXT BAR', (S.actionPopupLines || []).join('|'));
    S.launchQuant = 3; rig.writes.length = 0;
    stepDown(5); tap(PLAY); stepUp(5);
    assert((S.actionPopupLines || []).join('|') === 'JUMP TO BAR 6|AT NEXT BEAT', (S.actionPopupLines || []).join('|'));
    rig.writes.length = 0;
    stepDown(5); cc(SHIFT, 127); tap(PLAY); cc(SHIFT, 0); stepUp(5);
    assert(rig.writes.some(([k, v]) => k === 'song_play' && v === '80') && !rig.writes.some(([k]) => k === 'song_jump'), 'Shift: ' + JSON.stringify(rig.writes));
    S.launchQuant = 0; rig.writes.length = 0;
    stepDown(5); tap(PLAY); stepUp(5);
    assert(rig.writes.some(([k, v]) => k === 'song_play' && v === '80'), 'Launch Now: at once ' + JSON.stringify(rig.writes));
    S.playing = false; S.song.run = false; tick();
});

step('a plain Play while the song plays is the ordinary Stop', () => {
    S.playing = true;
    rig.writes.length = 0;
    cc(PLAY, 127); cc(PLAY, 0);
    assert(!rig.writes.some(([k]) => k === 'song_play'), JSON.stringify(rig.writes));
    S.playing = false; tick();
});

step('⭐⭐ hold Note/Session + Play from the song world: tracks back on the song, and the song world stays', () => {
    rig.dsp.song_pos = '1 40 4'; tick(8);
    assert(S.songView, 'setup');
    rig.writes.length = 0;
    cc(NOTE_SESSION, 127); cc(PLAY, 127); cc(PLAY, 0); cc(NOTE_SESSION, 0); tick();
    assert(rig.writes.some(([k]) => k === 'song_back'), JSON.stringify(rig.writes));
    assert(S.songView && !S.sessionView, 'the view moved: ' + [S.songView, S.sessionView]);
    rig.dsp.song_pos = '0 0 0'; tick(8);
});

step('⭐ Record in the song world records nothing (and says so)', () => {
    rig.writes.length = 0;
    tap(REC);
    assert(!S.recordArmed, 'it armed a record');
    assert(S.actionPopupLines.join('|') === 'CAN NOT RECORD|OPEN A REGION FIRST', JSON.stringify(S.actionPopupLines));
});

const S4 = [[1, 0, 32, 0, 7, [0, 0, 0, N, N, N, N, N]],
            [2, 32, 32, 0, 3, [1, 2, N, N, N, N, N, N]],
            [3, 64, 32, 1, 255, [N, N, N, N, N, N, N, N]],
            [4, 96, 16, 3, 1, [N, N, N, N, N, N, N, N]]];

step('⭐⭐ a held step is a place: < > and Shift + < > do nothing while it is down', () => {
    take();
    stepDown(8);                                   /* bar 9 */
    tap(RIGHT);
    cc(SHIFT, 127); tap(RIGHT); cc(SHIFT, 0); tick();
    assert(S.songPage === 0 && S.songZoom === 16, 'the steps moved under a held step: ' + [S.songPage, S.songZoom]);
    note(padFor(0, 0), 100); note(padFor(0, 0), 0);
    stepUp(8);
    const w = flush();
    assert(w.some(([k, v]) => k === 'song_link' && v === '128 0 0'), JSON.stringify(w));
});

step('⭐⭐ Loop + a step, page, another step: a loop across pages', () => {
    take();
    cc(LOOP, 127); stepDown(2);
    tap(RIGHT);
    assert(S.songPage === 1, 'Loop held blocks paging');
    stepDown(3); stepUp(3); stepUp(2);
    cc(LOOP, 0); tick();
    const w = take();
    assert(w.some(([k, v]) => k === 'song_loop' && v === '32 320'), JSON.stringify(w));
    S.songPage = 0;
    cc(DELETE, 127); cc(LOOP, 127); cc(LOOP, 0); cc(DELETE, 0); tick();
    take();
});

step('⭐⭐ a step whose start is a gap, with a region starting inside it, holds that region', () => {
    regions([[1, 40, 24, 0, 1, [0, N, N, N, N, N, N, N]]]); rev++; digest(64); settle();
    S.songZoom = 64; S.songPage = 0; tick();       /* step 1 = bars 1-4: a gap, then the region at 40 */
    take();
    stepDown(0);
    const o = overview();
    assert(o && o.regions[0].held, 'the step did not hold the region starting inside it: ' + JSON.stringify(prompt()));
    note(padFor(1, 0), 100); note(padFor(1, 0), 0);
    stepUp(0);
    const w = flush();
    assert(w.some(([k, v]) => k === 'song_link' && v === '40 1 0'), JSON.stringify(w));
    S.songZoom = 16; regions(S4); rev++; digest(112); settle();
});

step('⭐⭐ the screen is the page at the zoom: a region running past it is open at that side, its name still on the strip', () => {
    regions([[1, 8, 200, 0, 1, [0, N, N, N, N, N, N, N]]]); rev++; digest(208); settle();
    S.songZoom = 4; S.songPage = 1; tick();       /* steps of 1/4 from bar 5: inside the region from end to end */
    let o = overview();
    assert(o.page.start === 64 && o.page.end === 128, JSON.stringify(o.page));
    assert(o.regions.length === 1 && o.regions[0].openL && o.regions[0].openR && o.regions[0].x === 0 && o.regions[0].w === 128,
           JSON.stringify(o.regions));
    assert(o.regions[0].named, 'the name is not on the strip');
    assert(pix(0, 10) === 1 && pix(0, 13) === 0 && pix(127, 13) === 0, 'an open side drew an edge');
    S.songPage = 0; tick();                        /* its start on the page: 8 song steps = 2 steps in, its left edge closed */
    o = overview();
    assert(o.regions[0].x === 17 && !o.regions[0].openL && o.regions[0].openR, JSON.stringify(o.regions));
    S.songPage = 4; tick();                        /* past its end: nothing */
    assert(overview().regions.length === 0, 'a region off the page drawn');
    S.songZoom = 16; S.songPage = 0; regions(S4); rev++; digest(112); settle();
});

step('⭐⭐ the active track: named in the header, a mark at its row\'s left end (inverted over a region); the song loop as a line under the ticks', () => {
    const LANE = 19, ROWH = 5, LOOPY = 63;
    const keep = S.activeTrack;
    S.activeTrack = 2; tick();
    let o = overview();
    assert(/^SONG T3/.test(header()) && o.track === 2, 'header ' + header() + ' track ' + o.track);
    /* row 3: with the mark its first two pixels are the inverse of what is there without it */
    const y = LANE + 2 * ROWH;
    const under = [0, 1].map((x) => pix(x, y));
    S.activeTrack = 5; tick();
    const bare = [0, 1].map((x) => pix(x, y));
    assert(under[0] !== bare[0] && under[1] !== bare[1], 'no mark on row 3: ' + under + ' vs ' + bare);
    /* the loop: on = solid, off = dotted, ends ticked; none = nothing */
    S.songZoom = 16; S.songPage = 0;
    rev++; digest(112, { loopSet: 1, loopOn: 1, a: 16, b: 48 }); settle();
    o = overview();
    assert(o.loop && o.loop.x0 === 8 && o.loop.x1 === 23 && o.loop.on, 'loop ' + JSON.stringify(o.loop));
    assert(pix(8, LOOPY) && pix(9, LOOPY) && pix(23, LOOPY) && !pix(24, LOOPY) && !pix(7, LOOPY), 'the solid line: its last pixel the loop\'s own');
    assert(pix(8, LOOPY - 1) && pix(23, LOOPY - 1) && !pix(24, LOOPY - 1) && !pix(16, LOOPY - 1), 'the ends');
    rev++; digest(112, { loopSet: 1, loopOn: 0, a: 16, b: 48 }); settle();
    assert(pix(8, LOOPY) && !pix(9, LOOPY) && pix(10, LOOPY), 'the dotted line');
    rev++; digest(112, { loopSet: 1, loopOn: 1, a: 0, b: 512 }); settle();
    o = overview();
    assert(o.loop.x0 === 0 && o.loop.x1 === 127 && !pix(127, LOOPY - 1), 'a loop past the page has no end tick there: ' + JSON.stringify(o.loop));
    rev++; digest(112); settle();
    assert(overview().loop === null && !pix(40, LOOPY), 'no loop drew a line');
    S.activeTrack = keep; tick();
});

step('⭐⭐ lengths as the DSP makes them (song_cs): a 1/8-resolution clip, a drum clip\'s longest lane; the notches too', () => {
    const cs = new Array(128).fill(16);
    cs[0 * 16 + 0] = 8;                            /* track 1 clip A: loops every half bar */
    cs[1 * 16 + 1] = 128;                          /* track 2 clip B: 4 steps at 1/8 = 8 bars */
    cs[3 * 16 + 0] = 48;                           /* track 4 clip A: a drum clip, its longest lane 3 bars */
    rig.dsp.song_cs = cs.join(' ');
    tick(8);
    const o = overview();
    assert(JSON.stringify(o.lanes[0][0].notches) === JSON.stringify([4, 8, 12]), 'notches ' + JSON.stringify(o.lanes[0][0].notches));
    stepDown(10);                                  /* bar 11: open to the end */
    note(padFor(3, 0), 100); note(padFor(3, 0), 0);
    let l = list();
    assert(l && l.rows[0].value === '3 BARS' && l.rows[1].value === '3 BARS', 'drum ' + JSON.stringify(l && l.rows));
    note(padFor(1, 1), 100); note(padFor(1, 1), 0);
    l = list();
    assert(l.rows[0].value === '8 BARS' && l.rows[l.rows.length - 1].value === '8 BARS', '1/8 ' + JSON.stringify(l.rows));
    stepUp(10); flush();
    delete rig.dsp.song_cs; S.song.cs = null;
});

step('⭐ before song_cs is read, a clip\'s length counts its resolution', () => {
    S.clipTPS[2][0] = 48;                          /* track 3 clip A: 1 bar of steps at 1/8 = 2 bars */
    stepDown(10);
    note(padFor(2, 0), 100); note(padFor(2, 0), 0);
    const l = list();
    stepUp(10); flush();
    S.clipTPS[2][0] = 24;
    assert(l && l.rows[0].value === '2 BARS', 'resolution ignored: ' + JSON.stringify(l && l.rows));
});

step('⭐⭐ Shift + Step 11 with Shift let go first: its release is the shortcut\'s (the tap), not the song\'s', () => {
    cc(SHIFT, 127); stepDown(10); cc(SHIFT, 0);
    assert(S.shiftStep11Tick >= 0, 'setup: the shortcut took the press');
    stepUp(10);
    assert(S.shiftStep11Tick === -1, 'the song swallowed the shortcut\'s release');
    assert(!S.songHeld, 'the song took the press');
    cc(SHIFT, 127); stepDown(10); stepUp(10); cc(SHIFT, 0); tick();   /* the tap again: back as it was */
});

step('⭐⭐ Loop held: Shift + jog click opens no menu, and no loop hold outlives a dialog', () => {
    cc(LOOP, 127);
    cc(SHIFT, 127); cc(JOG, 127); cc(JOG, 0); cc(SHIFT, 0); tick();
    assert(!(S.songDlg && S.songDlg.kind === 'menu'), 'the menu opened under a Loop hold');
    cc(LOOP, 0); tick();
    assert(!S.songLoopHold, 'the loop hold stuck');
    cc(SHIFT, 127); cc(JOG, 127); cc(JOG, 0); cc(SHIFT, 0); tick();
    assert((S.songDlg && S.songDlg.kind === 'menu'), 'setup: the menu');
    S.songLoopHold = { abtn: -1, a: null, fired: false, used: false, swallow: false, t0: 0 };   /* a hold the menu came up over */
    cc(LOOP, 0); tick();
    assert(!S.songLoopHold, 'the menu swallowed the Loop release and the hold stuck');
    cc(BACK, 127); cc(BACK, 0); tick();
    assert(!(S.songDlg && S.songDlg.kind === 'menu'), 'setup: the menu closed');
});

step('⭐ entering with Loop held (Session perf): Loop is the song\'s once in', () => {
    tap(NOTE_SESSION); tick(2);
    assert(S.sessionView && !S.songView, 'setup: Session View');
    cc(LOOP, 127); tick();
    chord();
    assert(S.songView && !S.loopHeld && !S.perfViewLocked, 'the perf state came along: ' + [S.songView, S.loopHeld, S.perfViewLocked]);
    cc(LOOP, 0); tick();
    S.loopHeld = true;                             /* a stale flag must not take Loop from the song */
    take();
    cc(LOOP, 127); stepDown(4); stepUp(4); cc(LOOP, 0); tick();   /* one step: that step alone */
    const z = S.songZoom, a = (S.songPage * 16 + 4) * z;
    assert(take().some(([k, v]) => k === 'song_loop' && v === a + ' ' + (a + z)), 'Loop did not reach the song');
    S.loopHeld = false;
    cc(DELETE, 127); cc(LOOP, 127); cc(LOOP, 0); cc(DELETE, 0); tick();
    take();
});

step('⭐ zoom out and back in returns to the same place', () => {
    S.songZoom = 16; S.songPage = 1; tick();       /* bars 17-32 */
    cc(SHIFT, 127); tap(LEFT); tap(LEFT); tap(RIGHT); tap(RIGHT); cc(SHIFT, 0); tick();
    assert(S.songZoom === 16 && S.songPage === 1, 'lost the place: zoom ' + S.songZoom + ' page ' + S.songPage);
    S.songPage = 0; tick();
});

step('⭐ the Song menu: Follow, Flatten Song and Clear Song (after a confirm)', () => {
    cc(SHIFT, 127); cc(JOG, 127); cc(JOG, 0); cc(SHIFT, 0); tick();
    const l = list();
    assert((S.songDlg && S.songDlg.kind === 'menu') && l && l.rows.map((x) => x.label).join(',') === 'Follow,Flatten Song...,Clear Song...', JSON.stringify(l && l.rows));
    cc(JOG_TURN, 1); cc(JOG_TURN, 1); cc(JOG, 127); cc(JOG, 0); tick();
    assert((S.songDlg && S.songDlg.kind === 'confirm') && S.songDlg.what === 'clear', 'no confirm');
    rig.writes.length = 0;
    cc(JOG_TURN, 127); cc(JOG, 127); cc(JOG, 0); tick();
    assert(rig.writes.some(([k]) => k === 'song_clear'), JSON.stringify(rig.writes));
    cc(BACK, 127); cc(BACK, 0); tick();
    rev = 9; regions([]); digest(0); settle();
});

step('⭐ Clear Song drops the edits still queued (they named the song it clears)', () => {
    defer = true;
    stepDown(12); note(padFor(0, 0), 100); note(padFor(0, 0), 0);
    note(padFor(1, 0), 100); note(padFor(1, 0), 0); stepUp(12);   /* one link in flight, one queued */
    tick(2);
    cc(SHIFT, 127); cc(JOG, 127); cc(JOG, 0); cc(SHIFT, 0); tick();
    cc(JOG_TURN, 1); cc(JOG_TURN, 1); cc(JOG, 127); cc(JOG, 0); tick();
    rig.writes.length = 0;
    cc(JOG_TURN, 127); cc(JOG, 127); cc(JOG, 0); tick();
    rev++; regions([]); digest(0);                 /* (the engine's song, cleared) */
    defer = false;
    for (let i = 0; i < 10; i++) { while (waiting.length) answer(); tick(3); }
    /* past an unanswered link's wait (LINK_ANSWER_MS): a link still queued
     * would go out by then */
    {
        const f = S.clockFollowTicks; S.clockFollowTicks = true;
        for (let i = 0; i < 20; i++) { while (waiting.length) answer(); tick(10); }
        S.clockFollowTicks = f;
    }
    const w = rig.writes.map(([k]) => k);
    assert(w.includes('song_clear') && !w.slice(w.indexOf('song_clear')).some((k) => /^song_link/.test(k)),
           'a queued link went after the clear: ' + JSON.stringify(rig.writes.filter(([k]) => /^song_/.test(k))));
    cc(BACK, 127); cc(BACK, 0); tick();
    rev = 10; regions([]); digest(0); settle(); take();
});

step('⭐ inside the song world the step shortcuts still work (Shift + Step)', () => {
    const metro = S.metronomeOn;
    rig.writes.length = 0;
    cc(SHIFT, 127); stepDown(5); stepUp(5); cc(SHIFT, 0); tick();
    assert(S.metronomeOn !== metro, 'Shift + Step 6 did nothing in the song world');
    assert(!rig.writes.some(([k]) => /^song_/.test(k)), 'the chord also did a song gesture: ' + JSON.stringify(rig.writes));
});

step('the song world ends when something else moves the view to Session', () => {
    assert(S.songView, 'setup');
    S.sessionView = true;
    tick(8);
    assert(!S.songView, 'the song world outlived its view');
});

step('⭐⭐ back to the song works from the clip world too (the position is polled there)', () => {
    assert(!S.songView, 'setup: the clip world');
    rig.dsp.song_pos = '1 40 8';
    tick(8);
    assert(S.song.run && S.song.off === 8, 'the clip world did not read the position: ' + [S.song.run, S.song.off]);
    rig.writes.length = 0;
    cc(NOTE_SESSION, 127); cc(PLAY, 127); cc(PLAY, 0); cc(NOTE_SESSION, 0); tick();
    assert(rig.writes.some(([k]) => k === 'song_back'), JSON.stringify(rig.writes));
    rig.dsp.song_pos = '0 0 0'; tick(8);
});

step('⭐ a project switch drops the queued links; a link waits until an answer can be told apart', () => {
    if (!S.songView) chord();
    defer = true;
    stepDown(8);
    note(padFor(0, 0), 100); note(padFor(0, 0), 0);
    note(padFor(1, 0), 100); note(padFor(1, 0), 0);   /* waits behind the first */
    stepUp(8); tick(8);
    const keepUuid = S.currentSetUuid;
    S.currentSetUuid = 'test-switch';
    bridge.restoreUiSidecar(false);               /* the project switch */
    S.currentSetUuid = keepUuid;
    defer = false;
    while (waiting.length) answer();
    /* back in the song with the digest unreadable for a moment: the job
     * counter is unknown, so a link must wait to be told apart */
    const keepDigest = rig.dsp.song_digest;
    rig.dsp.song_digest = '';
    S.sessionView = false; tick(2);
    chord(); tick(2);
    assert(S.songView && S.song.jseq < 0, 'setup: in the song, the counter unknown ' + [S.songView, S.song.jseq]);
    take();
    stepDown(9);
    refuse.push(4);
    S.actionPopupLines = [];
    note(padFor(2, 0), 100); note(padFor(2, 0), 0);
    tick(8);
    rig.dsp.song_digest = keepDigest;
    stepUp(9);
    const w = flush().filter(([k]) => /^song_link/.test(k));
    assert(!w.some(([k, v]) => v === '128 1 0'), 'a link from the last project went out: ' + JSON.stringify(w));
    assert(S.actionPopupLines.join('|') === 'CAN NOT ASSIGN|CLIP IS EMPTY', 'a refusal sent before the counter was known was lost: ' + JSON.stringify(S.actionPopupLines) + ' ' + JSON.stringify(w));
});

finish('test_song');
}
main();
