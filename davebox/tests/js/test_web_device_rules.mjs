/* tests/js/test_web_device_rules.mjs — THE BROWSER EDITOR OBEYS THE DEVICE'S
 * RULES for Key/Scale and a track's instrument.
 *
 * Every sequencer write from the browser is a raw engine parameter, so the
 * device UI's guards never ran for it: a Key/Scale change wrote `key`/`scale`
 * straight through (the notes stayed where they were, no "Transpose clips?"),
 * and the track menu could put a second track on a Move instrument another
 * track owns. On the device:
 *   - Key/Scale with melodic content raises TRANSPOSE CLIPS? (Yes/No, opens on
 *     Yes). Yes commits through the engine's transpose (t0_xpose_apply ... 1);
 *     No changes nothing. With no melodic content it commits at once, through
 *     the same transpose.
 *   - A Move instrument has one owner (moveInstrOwner): the picker shows who
 *     has it and does not offer it.
 *   - What plays a track is never written from here: the picker asks the
 *     device's UI (ui_ask), which converts the track, refuses or asks first.
 *
 * This runs the REAL renderGlobals / openTrackGear / requestKeyScale from
 * web_ui_seq.js and the picker's rows from web_ui_pick.js, with the REAL helpers from
 * web_ui_core.js, against a minimal fake DOM, and performs the user's gesture:
 * a change on the Key / Scale select, a pick in the Instrument picker. */
import { readFileSync } from 'node:fs';
import path from 'node:path';

const ROOT = path.resolve(process.cwd());   /* run.sh / run-one.sh cd to davebox/ */
const seq = readFileSync(path.join(ROOT, 'web_ui_seq.js'), 'utf8');
const core = readFileSync(path.join(ROOT, 'web_ui_core.js'), 'utf8');
const menuJs = readFileSync(path.join(ROOT, 'web_ui_menu.js'), 'utf8');
const pickJs = readFileSync(path.join(ROOT, 'web_ui_pick.js'), 'utf8');

let ok = 0, bad = 0;
const check = (cond, msg) => {
    if (cond) { console.log('  ok   — ' + msg); ok++; }
    else { console.log('  FAIL — ' + msg); bad++; }
};

/* `function name(` .. the closing brace at column 0 */
function fn(src, name) {
    const a = src.indexOf('\nfunction ' + name + '(');
    if (a < 0) return null;
    const b = src.indexOf('\n}\n', a);
    return b < 0 ? null : src.slice(a + 1, b + 2);
}
const need = [
    [core, 'escMix'], [core, 'moveBusForChannel'], [core, 'anyMelodicContent'], [core, 'moveOwner'],
    [seq, 'trackInstName'], [seq, 'renderGlobals'], [seq, 'requestKeyScale'],
    [seq, 'openTrackGear'], [seq, 'closeTrackGear'], [menuJs, 'menuPlace'],
    [pickJs, 'catalog'], [pickJs, 'catRows'], [pickJs, 'instrOf'], [pickJs, 'instrGroups'], [pickJs, 'setInstrument'],
];
const parts = [];
for (const [src, n] of need) {
    let f = fn(src, n);
    /* a one-liner (escMix) ends on its own line */
    if (!f) { const m = src.match(new RegExp('^function ' + n + '\\(.*$', 'm')); f = m && m[0]; }
    /* closeTrackGear spans two lines; take it with trackGearOutside after it */
    if (n === 'closeTrackGear') {
        const a = src.indexOf('function closeTrackGear('), b = src.indexOf('\nfunction openTrackGear(', a);
        f = a >= 0 && b > a ? src.slice(a, b) : null;
    }
    check(!!f, 'found ' + n + ' in the web UI source');
    if (f) parts.push(f);
}
if (bad) { console.log('test_web_device_rules: the functions moved — update this test'); process.exit(1); }

const instr = (pickJs.match(/^const INSTR = .*$/m) || [''])[0];

/* ---- a minimal DOM: elements remember onchange/onclick/value by selector ---- */
function makeEl() {
    const kids = {};
    return {
        innerHTML: '', className: '', dataset: {}, style: {}, textContent: '',
        querySelector(sel) { return kids[sel] || (kids[sel] = { value: '', onchange: null, onclick: null,
            classList: { toggle() {} }, focus() {} }); },
        remove() {}, contains() { return false },
        getBoundingClientRect() { return { left: 0, bottom: 0 }; },
    };
}
const env = new Function('KEY_NAMES', 'SCALE_NAMES', `
  const P = "overtake_dsp:"; const PM_AUDIO = 3, PM_SLICER = 4; var MIX_MOVE_BUSES = 4;
  const mixKV = {}; let M = null; let trackGearEl = null;
  const writes = [], confirms = [], notices = [], asks = [], pickers = [];
  const DEV = { rui_cat: 'synth;dexed=Dexed;obxd=OB-Xd~fx;crest=Crest~midi;arp=Arp' };
  ${instr}
  const askDevice = (t) => asks.push(t), openInstrPicker = (t) => pickers.push(t), sndReload = () => {}, refresh = () => {};
  const R = { setParam: (k, v) => writes.push(k.replace(P, '') + '=' + v) };
  const afterEdit = () => {}, pullSoon = () => {}, layout = () => {}, draw = () => {}, renderSession = () => {};
  const sliderRow = () => '', bindSlider = () => {}, jumpTo = () => {};
  const showConfirm = (title, lines, onYes, onNo) => confirms.push({ title, lines, onYes, onNo });
  const showNotice = (t) => notices.push(t);
  const els = {};
  const document = {
    getElementById: id => els[id] || (els[id] = (${makeEl.toString()})()),
    createElement: () => (${makeEl.toString()})(),
    body: { appendChild() {} }, activeElement: null,
    addEventListener() {}, removeEventListener() {},
  };
  const window = { innerWidth: 1000, innerHeight: 700 };
  const setTimeout = () => 0;
  ${parts.join('\n')}
  return {
    load(m) { M = m; writes.length = 0; confirms.length = 0; notices.length = 0; asks.length = 0; pickers.length = 0; },
    get M() { return M; }, writes, confirms, notices, asks, pickers, DEV, groups: t => instrGroups(t),
    globals() { renderGlobals(); return document.getElementById('globalpanel'); },
    gear(t) { closeTrackGear(); openTrackGear(t, (${makeEl.toString()})()); return trackGearEl; },
  };`)(
    ['C','C#','D','D#','E','F','F#','G','G#','A','A#','B'],
    ['Major','Minor','Dorian','Phrygian','Lydian','Mixolydian','Locrian','Harm Min','Mel Min','Pent Maj','Pent Min','Blues','Whole Tone','Dim']);

const empty16 = () => Array(16).fill(false);
const track = (pm, route, chan, has) => ({ pm, route, chan, has: has || empty16(), mute: 0, solo: 0 });
function model({ melodic }) {
    const tracks = [
        track(1, 0, 1, melodic ? empty16() : [true, ...Array(15).fill(false)]),   /* a drum track with hits: never counts */
        track(0, 1, 2, melodic ? [true, ...Array(15).fill(false)] : empty16()),   /* T2 owns Move 2 */
        track(0, 0, 3), track(0, 2, 4), track(2, 0, 5), track(3, 0, 6), track(4, 0, 7), track(0, 0, 8),
    ];
    return { glob: { key: 9, scale: 1, swing: 0, swingRes: 0, quant: 0, scaleAware: false }, tracks,
             play: { bpm: 120 } };
}
const pick = (root, sel, value) => { const s = root.querySelector(sel); s.value = String(value); s.onchange({ target: s }); return s; };

/* ---- Key/Scale with melodic content: the confirm, then the transpose ---- */
{
    env.load(model({ melodic: true }));
    pick(env.globals(), '#gKey', 2);                       /* A minor -> D minor */
    check(env.writes.length === 0, '⚠ nothing is written before the confirm is answered (' + env.writes.join(',') + ')');
    check(env.confirms.length === 1, 'a Key change on a project with melodic clips asks first');
    const c = env.confirms[0] || { lines: [] };
    check(/transpose clips\?/i.test(c.title || ''), 'the confirm is the device\'s TRANSPOSE CLIPS? (' + c.title + ')');
    check(c.lines[0] === 'To D Minor' && c.lines[1] === 'All melodic clips', 'it names the new key and scope: ' + JSON.stringify(c.lines));
    c.onYes && c.onYes();
    check(env.writes.length === 1 && env.writes[0] === 't0_xpose_apply=9 1 2 1 1 1',
          'Yes commits through the transpose, from the old key to the new, marked remote: ' + env.writes.join(','));
    check(!env.writes.some(w => /^(key|scale)=/.test(w)), '⚠ never a raw key/scale write');
    check(env.M.glob.key === 2 && env.M.glob.scale === 1, 'the page adopts the new key');
}
{
    env.load(model({ melodic: true }));
    pick(env.globals(), '#gScale', 0);                     /* A minor -> A major, then No */
    const c = env.confirms[0];
    check(!!c && c.lines[0] === 'To A Major', 'a Scale change asks too');
    c && c.onNo && c.onNo();
    check(env.writes.length === 0, 'No writes nothing');
    check(env.M.glob.key === 9 && env.M.glob.scale === 1, 'No leaves the key and scale as they were');
}
/* ---- no melodic content (a drum track's hits do not count): commit at once ---- */
{
    env.load(model({ melodic: false }));
    pick(env.globals(), '#gKey', 0);
    check(env.confirms.length === 0, 'with no melodic clips there is nothing to ask');
    check(env.writes.join(',') === 't0_xpose_apply=9 1 0 1 1 1', 'and the change still goes through the transpose: ' + env.writes.join(','));
}
/* ---- the same key again: nothing ---- */
{
    env.load(model({ melodic: true }));
    pick(env.globals(), '#gKey', 9);
    check(env.writes.length === 0 && env.confirms.length === 0, 'picking the current key does nothing');
}

/* ---- one owner per Move instrument: the picker's rows ---- */
{
    env.load(model({ melodic: false }));
    const g = env.gear(2);                                  /* T3, Schwung */
    check(/T3 synth|Synth/.test(g.innerHTML), 'the track menu names what plays the track');
    g.querySelector('#tgInst').onclick({});
    check(env.pickers.join() === '2', 'and its Instrument opens the picker for that track');
    const rows = t => env.groups(t).flatMap(([, items]) => items), row = (t, l) => rows(t).find(x => x.label === l);
    check(row(2, 'Move 2').off && /Track 2 has it/.test(row(2, 'Move 2').note), '\u26a0 a Move instrument another track has is shown with its owner, not offered');
    check(!row(2, 'Move 3').off && !row(1, 'Move 2').off && row(1, 'Move 2').cur, 'a free one is offered, and the owner sees its own');
    check(row(2, 'Conductor').off, 'nor is a second Conductor');
    check(!rows(2).some(x => x.label === 'Track 3' || x.label === 'Track 4' || x.label === 'Track 5'),
          'a track never plays itself, a MIDI track or the Conductor');
    row(2, 'Move 3').go(); row(2, 'Dexed').go(); row(2, 'None').go(); row(2, 'MIDI Ch 9').go(); row(2, 'Audio').go(); row(2, 'Track 2').go();
    check(env.asks.join(' | ') === 'inst 2 2 | inst 2 4 dexed | inst 2 40 - | inst 2 18 | inst 2 60 | inst 2 31',
          'picking asks the device, in its own numbers: ' + env.asks.join(' | '));
    check(env.writes.length === 0, 'and writes nothing itself');
    env.DEV.rui_nat = '1';
    check(!rows(2).some(x => /^Move [1-4]$/.test(x.label)), 'a project without Move is offered no Move instrument');
    check(!!row(2, 'Dexed') && !!row(2, 'MIDI Ch 9') && !!row(2, 'Audio'), '...and everything else');
    env.DEV.rui_nat = '0';
    check(!!row(2, 'Move 3'), 'and with Move they are there');
}

/* ---- nothing else in the web UI writes key/scale or a route raw ---- */
{
    const files = ['web_ui_seq.js', 'web_ui_core.js', 'web_ui_mix.js', 'web_ui_sound.js', 'web_ui_params.js',
        'web_ui_ask.js', 'web_ui_pick.js', 'web_ui_song.js', 'web_ui_menu.js'];
    const raw = [];
    for (const f of files) {
        const s = readFileSync(path.join(ROOT, f), 'utf8');
        if (/P\+"(key|scale)"/.test(s) || /setG\("(key|scale)"/.test(s)) raw.push(f + ': key/scale');
        const routes = s.match(/_(route|channel|midi_to|pad_mode)`/g) || [];
        if (routes.length) raw.push(f + ': ' + routes.length + ' route writes');
    }
    check(raw.length === 0, 'no raw key/scale write outside the transpose, no raw route write at all ' + JSON.stringify(raw));
}

console.log(bad ? 'test_web_device_rules: ' + bad + ' FAILED' : 'test_web_device_rules: all ' + ok + ' ok');
process.exit(bad ? 1 : 0);
