/* tests/js/test_song_ui_trace.mjs — the song screen pinned for the refactor:
 * one fixed gesture script through the real ui.js (dispatch, tick, the song
 * world's draw and LEDs), against a small scripted engine that answers every
 * song edit at once and reads back two linked regions. Each tick it records
 * every DSP write, every pad and button LED that changed, and what the OLED
 * was asked to draw when that changed; the whole trace is held to
 * tests/goldens/song/ui_trace.txt, made on the code before the refactor.
 * The clock is faked (one tick = 10.64 ms, the device's ~94 Hz), so the trace
 * is the same every run. UPDATE_GOLDENS=1 rewrites the golden — read the diff
 * before committing. A mismatch writes the trace as ui_trace.txt.got. */
import fs from 'node:fs';
import { rig, bootSong, step, assert, finish, SHIFT, DELETE, COPY, LEFT, RIGHT, JOG, JOG_TURN, LOOP, BACK } from './_song_rig.mjs';
let fakeNow = 1_000_000;
Date.now = () => Math.floor(fakeNow);

const UNDO = 56, PLAY = 85;
const GOLDEN = 'tests/goldens/song/ui_trace.txt';

async function main() {
const r = await bootSong();
const { S, cc, note, chord, stepDown, stepUp, padFor } = r;

/* ---- the scripted engine ---- */
let rev = 1, seq = 1, ud = 0;
const N = -1;
const dsp = rig.dsp;
const digest = () => { dsp.song_digest = [rev, 96, 0, 0, 0, 0, 0, 0, seq, ud].join(' ') + '|'; };
const regions = (l) => {
    dsp.song_sr = l.length + '|' + l.map((w) => w.slice(0, 5).join(':') + ':' + w[5].join('.') + ':0;').join('');
};
/* region 1: Session row 1 on tracks 1-3, bars 1-2; region 2: row 2 on tracks 1-2, bars 5-6 */
regions([[1, 0, 32, 0, 7, [0, 0, 0, N, N, N, N, N]], [2, 64, 32, 0, 3, [1, 1, N, N, N, N, N, N]]]);
dsp.song_cs = new Array(8 * 16).fill(16).join(' ');
dsp.song_ms = '0 0 0 0 0 0';
dsp.song_pa = '0|';
dsp.song_comps = '0 0|';
dsp.song_pos = '0 0 0';
digest();
const ANSWERED = /^song_(link|link_row|len|clr|ins|rm|new|split|paste|unique|blank|color|undo|redo|combine|out)$/;
{
    const base = globalThis.host_module_set_param;
    globalThis.host_module_set_param = (k, v) => {
        base(k, v);
        if (ANSWERED.test(k)) { seq++; rev++; if (!/^song_(undo|redo)$/.test(k)) ud++; digest(); }
    };
}

/* ---- the trace ---- */
const out = [];
let lastLeds = new Map(), lastBtn = new Map(), lastDraw = '', n = 0;
const short = (v) => JSON.stringify(v, (k, x) => (typeof x === 'function' ? 'fn' : x));
const record = () => {
    const lines = [];
    for (const [k, v] of rig.writes) lines.push('  w ' + k + '=' + v);
    rig.writes.length = 0;
    const leds = [];
    for (const [k, v] of rig.leds) if (lastLeds.get(k) !== v) leds.push(k + ':' + v);
    if (leds.length) lines.push('  pad ' + leds.join(' '));
    const btn = [];
    for (const [k, v] of rig.btn) if (lastBtn.get(k) !== v) btn.push(k + ':' + v);
    if (btn.length) lines.push('  btn ' + btn.join(' '));
    lastLeds = new Map(rig.leds); lastBtn = new Map(rig.btn);
    if (rig.draw.length) {
        const d = rig.draw.map((x) => x.fam + ' ' + short(x.d)).join('\n    ');
        if (d !== lastDraw) lines.push('  draw\n    ' + d);
        lastDraw = d;
        rig.draw.length = 0;
    }
    if (lines.length) out.push('t' + n + '\n' + lines.join('\n'));
};
const realTick = globalThis.tick;
globalThis.tick = function () { fakeNow += 10.64; n++; realTick(); record(); };
const tick = (k) => { for (let i = 0; i < (k || 1); i++) globalThis.tick(); };
const say = (what) => { record(); out.push('## ' + what); };
const tap = (c) => { cc(c, 127); cc(c, 0); tick(); };
const jog = (k) => { for (let i = 0; i < Math.abs(k); i++) cc(JOG_TURN, k > 0 ? 1 : 127); tick(); };
const click = () => { cc(JOG, 127); cc(JOG, 0); tick(); };
const HOLD = 30;

step('the gesture script runs', () => {
    tick(20);
    say('into the song world (Shift + Note/Session)');
    chord(); tick(20);
    say('a region made: step 3 held, a pad, let go');
    stepDown(2); tick(); note(padFor(3, 0), 100); note(padFor(3, 0), 0); tick(4); stepUp(2); tick(10);
    say('step 1 held into its menu, jogged through, Back');
    stepDown(0); tick(HOLD); jog(1); jog(1); jog(1); jog(-2); tap(BACK); stepUp(0); tick(10);
    say('Make unique from the menu');
    stepDown(0); tick(HOLD); r.menuTo('unique'); click(); stepUp(0); tick(10);
    say('Copy: step 1, then step 7');
    cc(COPY, 127); tick(); stepDown(0); stepUp(0); tick(4); stepDown(6); stepUp(6); tick(4); cc(COPY, 0); tick(10);
    say('Delete held, step 5');
    cc(DELETE, 127); tick(); stepDown(4); stepUp(4); tick(4); cc(DELETE, 0); tick(10);
    say('Undo, Shift + Undo');
    tap(UNDO); tick(10); cc(SHIFT, 127); tap(UNDO); cc(SHIFT, 0); tick(10);
    say('the song loop: Loop held, steps 1 and 4');
    cc(LOOP, 127); tick(); stepDown(0); tick(2); stepUp(0); stepDown(3); tick(2); stepUp(3); cc(LOOP, 0); tick(10);
    say('zoom out and in, page right and left');
    cc(SHIFT, 127); tap(RIGHT); cc(SHIFT, 0); tick(6); cc(SHIFT, 127); tap(LEFT); cc(SHIFT, 0); tick(6);
    tap(RIGHT); tick(6); tap(LEFT); tick(6);
    say('the region color from the menu');
    stepDown(0); tick(HOLD); r.menuTo('color'); click(); jog(3); click(); stepUp(0); tick(10);
    say('Play: the playhead across bars 1-6, Stop');
    S.playing = true; dsp.song_pos = '1 0 0'; tap(PLAY);
    for (let p = 0; p < 96; p += 4) { dsp.song_pos = '1 ' + p + ' 0'; tick(2); }
    S.playing = false; dsp.song_pos = '0 0 0'; tap(PLAY); tick(10);
    say('the region clip editor: step 1 held, Edit, out with Back');
    stepDown(0); tick(HOLD); r.menuTo('edit'); click(); stepUp(0); tick(20);
    click(); tick(20);                                  /* T1 CLIP IS LINKED: Edit linked clip */
    stepDown(2); stepUp(2); tick(10);                   /* a step toggled in the clip */
    tap(BACK); tick(20); tap(BACK); tick(20);
    say('out of the song world');
    chord(); tick(20);
});

const text = out.join('\n') + '\n';
step('the trace is the golden', () => {
    if (process.env.UPDATE_GOLDENS) {
        fs.mkdirSync('tests/goldens/song', { recursive: true });
        fs.writeFileSync(GOLDEN, text);
        console.log('  [updated ' + GOLDEN + ']');
        return;
    }
    assert(fs.existsSync(GOLDEN), GOLDEN + ' is missing (UPDATE_GOLDENS=1 makes it)');
    const want = fs.readFileSync(GOLDEN, 'utf8');
    if (want === text) return;
    const a = want.split('\n'), b = text.split('\n');
    let i = 0;
    while (i < a.length && a[i] === b[i]) i++;
    fs.writeFileSync(GOLDEN + '.got', text);
    throw new Error('differs at line ' + (i + 1) + ': want "' + (a[i] || '') + '" got "' + (b[i] || '') + '" (the trace: ' + GOLDEN + '.got)');
});
finish('song UI trace golden');
}
main();
