/* tests/js/test_web_song.mjs — THE BROWSER'S SONG VIEW AND ITS REQUESTS.
 *
 * Runs the REAL web_ui_ask.js and web_ui_song.js against a small stand-in
 * page, and makes the person's gestures: what is asked of the device
 * (ui/ui_song_remote.mjs is the other end, tested in test_remote_ask), and
 * what the view makes of what the device sends. */
import { readFileSync } from 'node:fs';
import path from 'node:path';
import vm from 'node:vm';
import { SONG_COLORS } from '../../ui/ui_song_model.mjs';

const ROOT = path.resolve(process.cwd());
const src = f => readFileSync(path.join(ROOT, f), 'utf8');
let ok = 0, bad = 0;
const check = (c, m) => { if (c) { ok++; console.log('  ok   — ' + m); } else { bad++; console.log('  FAIL — ' + m); } };

function page() {
    const els = {}, docOn = {}, winOn = {};
    const el = (id) => {
        const on = {};
        const e = { id, style: {}, dataset: {}, innerHTML: '', textContent: '', scrollLeft: 0, clientWidth: 1000, clientHeight: 300, on,
            classList: { set: new Set(), toggle(c, v) { v ? this.set.add(c) : this.set.delete(c); } },
            addEventListener: (t, f) => { (on[t] = on[t] || []).push(f); }, setPointerCapture() {}, appendChild() {}, remove() {},
            get firstChild() { return this.innerHTML ? (e.kid = e.kid || {}) : null; },
            querySelector: q => e['q' + q] || (e['q' + q] = el(q)),
            getBoundingClientRect: () => ({ left: 0, top: 0, right: 1000, bottom: 300 }),
            fire(t, ev) { (on[t] || []).forEach(f => f(Object.assign({ preventDefault() {}, isPrimary: true, button: 0, pointerId: 1, pointerType: 'mouse' }, ev))); } };
        return e;
    };
    const G = {
        console, Math, JSON, Number, String, Object, Array, Set, parseInt, Infinity, NaN,
        P: 'overtake_dsp:', PM_AUDIO: 3, PM_SLICER: 4, SCENE_LETTERS: 'ABCDEFGHIJKLMNOP', phOff: Infinity, fastUntil: 0, clipDrag: null,
        selSet: new Set(), marquee: null, selNote: null, selDrum: null, selStep: -1, curView: 'song',
        writes: [], confirms: [], notices: [], selected: [], timers: [], clock: 1000, subs: [],
        requestAnimationFrame: () => 0, setInterval: (f) => { G.timers.push(f); return G.timers.length; }, clearInterval: () => {},
        setTimeout: (f) => { f(); return 1; }, clearTimeout() {},
        document: { getElementById: id => els[id] || (els[id] = el(id)), body: el('body'), activeElement: null, createElement: () => el('x'),
                    querySelector: () => null, addEventListener: (t, f) => { (docOn[t] = docOn[t] || []).push(f); } },
        localStorage: { getItem: () => null, setItem() {} },
        now: () => G.clock, refresh() {}, escMix: s => s, trackColor: () => '#0000FF', trackInstName: () => 'Synth',
        loopTicks: () => [0, 384], isDrum: () => false, layout() {}, draw() {}, jumpTo() {},
        showNotice: t => G.notices.push(t),
        menus: [], menuOn: {}, menuAte: false, clipClipboard: null, gears: [], views: [],
        openMenu: (at, title, items) => { G.menu = { title, at, items: items.filter(Boolean) }; G.menus.push(title); }, closeMenu: () => { G.menu = null; },
        menuFor: (sel, f) => { G.menuOn[sel] = f; }, openTrackGear: t => G.gears.push(t), viewClip: (t, c) => G.views.push(t + ':' + c),
        showConfirm: (title, lines, yes, no, labels) => G.confirms.push({ title, lines, yes, no, labels }),
        selectClip: (t, c) => { G.selected.push(t + ':' + c); G.M.sel = { t, c }; G.songSelected(t, c); },
        M: { sel: { t: 0, c: 0 }, play: { on: false }, clip: { dir: 0 },
             tracks: Array.from({ length: 8 }, (_, t) => ({ pm: t === 5 ? 3 : 0, ac: 2, has: Array(16).fill(t < 3) })) },
    };
    G.window = { innerWidth: 1200, devicePixelRatio: 1, addEventListener: (t, f) => { (winOn[t] = winOn[t] || []).push(f); } };
    G.R = { setParam: (k, v) => G.writes.push(k.replace('overtake_dsp:', '') + '=' + v), onParamChange: f => G.subs.push(f) };
    vm.createContext(G);
    vm.runInContext(src('web_ui_ask.js') + '\n' + src('web_ui_song.js') +
        '\nglobalThis.get = e => eval(e);', G);
    G.push = (o) => { const m = {}; for (const k in o) m['overtake_dsp:' + k] = o[k]; G.subs.forEach(f => f(m)); };
    G.asks = () => G.writes.filter(w => w.startsWith('ui_ask=')).map(w => w.slice(7).replace(/^\S+ /, ''));
    G.seq = () => G.writes.filter(w => w.startsWith('ui_ask=')).pop().slice(7).split(' ')[0];
    G.answer = (code, text, more) => G.push(Object.assign({ rui_ans: 'old1 0~' + G.seq() + ' ' + code + (text ? ' ' + text : '') }, more));
    G.els = els; G.winOn = winOn; G.docOn = docOn;
    return G;
}
/* S1 (tracks 1-3, row A) bars 1-4 · U2 (track 1, its copy on row 5) bars 5-6 · MIX bar 9-12 */
const song = {
    rui_song: '192:0:0:0:0', rui_song_pos: '0:0:0:0:0',
    rui_song_sr: '7:0:64:0:7:0;9:64:32:1:1:5;12:128:64:0:3:0;',
    rui_song_rg: '0:64:0:0:7:-1;64:32:0:-1:9:5;128:64:16:0:12:-1;/0:64:0:0:7:-1;128:64:0:3:12:-1;/0:64:0:0:7:-1;/////',
    rui_song_cs: Array(128).fill(16).join(' '),
    rui_song_pic: '0:0:16:' + 'A'.repeat(32) + ';0:22:32:' + '.'.repeat(32) + ';',
};
const X = s => 118 + s * 1.75, REG = 50, LANE = t => 72 + t * 26 + 10;
const load = () => { const g = page(); g.push(song); return g; };
const tap = (g, x, y, o) => { g.els.songcv.fire('pointerdown', { clientX: x, clientY: y, ...o }); g.els.songcv.fire('pointerup', { clientX: x, clientY: y, ...o }); };
const drag = (g, x0, x1, y, o) => { for (const [t, x] of [['pointerdown', x0], ['pointermove', x1], ['pointerup', x1]]) g.els.songcv.fire(t, { clientX: x, clientY: y, ...o }); };

/* ---- what the device sends ---- */
{
    const g = load();
    check(g.get('SONG.regs.map(r => r.name + r.start + "+" + r.len).join()') === 'S10+64,U264+32,MIX128+64', 'regions, with the device\'s names');
    check(g.get('SONG.regs[1].e[0].clip') === 22, 'a region\'s own copy is the clip its row holds (17 + row)');
    check(+/#define CLIP_HID0\s+(\d+)/.exec(src('dsp/seq8.c'))[1] === g.get('SONG_OWN'), 'and 17 is the engine\'s number');
    check(JSON.stringify(g.get('SONG_PAL.map(x => [x[0], x[1]])')) === JSON.stringify(SONG_COLORS.map(x => [x.c, x.name])), 'the colors offered are the device\'s, in its order');
    check(g.get('SONG_PAL.slice(1).every(x => /^#[0-9a-f]{6}$/.test(x[2]))'), 'each with a look');
}
/* ---- one request at a time, and only its own answer ---- */
{
    const g = load(), got = [];
    g.ask('loopon 1', (c) => got.push('a' + c)); g.ask('back', (c) => got.push('b' + c));
    check(g.asks().join() === 'loopon 1', 'the second waits for the first\'s answer');
    g.push({ rui_ans: 'zzz1 0~zzz2 1 NO' });
    check(got.length === 0, '⚠ another page\'s answer is not taken');
    g.answer(0);
    check(got.join() === 'a0' && g.asks().join() === 'loopon 1,back', 'answered: the next goes');
    g.clock += 8000; g.push({ rui_busy: 'MERGING' }); g.timers.forEach(f => f()); g.clock += 8000; g.timers.forEach(f => f());
    check(got.length === 1, '⚠ a long job on the Move is waited for');
    g.push({ rui_busy: '' }); g.clock += 10000; g.timers.forEach(f => f());
    check(got.join() === 'a0,b-1', 'and no answer at all is given up on');
}
{
    const g = load(), done = [];
    g.askDevice('mode 0 1', { title: 'Change?', done: o => done.push(o) });
    g.answer(2, 'Existing notes may be lost');
    check(g.confirms.length === 1 && g.confirms[0].lines[0] === 'Existing notes may be lost' && !done.length, 'the device\'s question is put to the person');
    g.confirms[0].yes(true);
    check(g.asks().pop() === 'mode 0 1 yes', 'yes: asked again with it');
    g.answer(1, 'CAN NOT CHANGE|T1 IS RECORDING');
    check(g.notices.pop() === 'Can not change. T1 is recording' && done.join() === 'false', 'a refusal is shown as a sentence');
    g.askDevice('inst 0 60', {}); g.answer(3, 'Its notes will be cleared'); g.confirms[1].yes('alt');
    check(g.asks().pop() === 'inst 0 60 resample', 'the second way to say yes');
}
/* ---- whether the project runs Move (the picker's groups read it) ---- */
{
    const g = load();
    check(g.get('DEV.rui_nat') === undefined, 'nothing is assumed before the Move says');
    g.push({ rui_nat: '1' }); check(g.get('DEV.rui_nat') === '1', 'a project without Move reaches the page');
    g.push({ rui_nat: '0' }); check(g.get('DEV.rui_nat') === '0', 'and so does one with it');
}
/* ---- a job that holds the Move ---- */
{
    const g = load(), made = [];
    const mk = g.document.createElement;
    g.document.createElement = (t) => { const e = mk(t); made.push(e); return e; };
    g.push({ rui_busy: 'RENDERING AUDIO|Track 3  40%|Back cancels' });
    const row = made[0]['q.dlgbtns'];
    row.firstChild.onclick();
    check(g.asks().pop() === 'bakecancel', 'which the Move is asked at once');
    check(/Cancel/.test(row.innerHTML) && !/Back/i.test(made[0].qp.textContent), 'one Back ends there has a Cancel here, and no word of Back');
    g.push({ rui_busy: 'MERGING' });
    check(g.get('busyEl') !== null, 'the card stays up for the next');
    g.push({ rui_busy: '' });
    check(g.get('busyEl') === null, 'and goes with the job');
}
/* ---- the roll is fitted to the clip's own notes ---- */
{
    const seq = src('web_ui_seq.js'), cut = (n) => { const a = seq.indexOf('function ' + n + '('); return seq.slice(a, seq.indexOf('\n}\n', a) + 2); };
    const el = { clientWidth: 800, clientHeight: 400, style: {}, getContext: () => ({ setTransform() {} }) };
    const G = { Math, RULER: 20, STEPBAND: 20, VW: 0, VH: 0, VVW: 0, VVH: 0, P: '', selNote: 0, selStep: 0, selDrum: 0, allLanes: 0,
        suppressRefreshUntil: 0, centerKey: '', fits: [], cv: el, vc: el, ctx: { setTransform() {} }, vctx: { setTransform() {} },
        window: {}, document: { getElementById: () => el }, R: { setParam() {} }, setTimeout() {}, refresh() {}, buildRows() {}, clampScroll() {},
        renderSession() {}, renderChrome() {}, songSelected() {}, isDrum: () => false, fitView: () => G.fits.push(G.M.notes), M: { sel: { t: 0, c: 0 }, notes: 'old' } };
    vm.createContext(G);
    vm.runInContext(cut('layout') + cut('selectClip'), G);
    G.layout(); G.selectClip(0, 22); G.layout();
    G.M = { sel: { t: 0, c: 22 }, notes: 'its own' }; G.layout(); G.layout();
    check(G.fits.join() === 'old,old,its own', '⚠ a layout before the clip\'s notes are in does not count: ' + G.fits.join());
}
/* ---- an open list goes with the view it was opened in ---- */
{
    const mix = src('web_ui_mix.js'), a = mix.indexOf('function setView('), body = mix.slice(a, mix.indexOf('\n}\n', a) + 2);
    const el = { style: {}, dataset: {}, classList: { toggle() {}, add() {}, remove() {} } };
    const G = { VIEWS: ['seq', 'sound', 'mix', 'song'], HUD_PAGE: false, curView: 'sound', closed: 0, location: { hash: '' }, localStorage: { setItem() {} },
        document: { getElementById: () => el, body: el }, closePicker() { G.closed++; }, closeMenu() {}, closeTrackGear() {} };
    for (const f of ['songClose', 'hudShow', 'songPanes', 'ensureMixSub', 'renderMixer', 'placeClipRibbon', 'renderMiniRibbon', 'renderSound', 'sndListen', 'layout', 'draw', 'fitView', 'renderSession', 'renderChrome', 'paint', 'mixSync', 'updateMixSub', 'syncMixSub']) G[f] = () => {};
    vm.createContext(G); vm.runInContext(body, G);
    G.setView('sound', true); check(G.closed === 0, 'the same view again leaves the list up');
    G.setView('mix', true); check(G.closed === 1, 'another view closes it');
}
/* ---- gestures on the timeline ---- */
{
    const g = load();
    tap(g, X(20), 10); check(g.asks().pop() === 'play 20', 'a click on the ruler plays from that beat');
    g.answer(0);
    tap(g, X(33), 10, { shiftKey: true });
    check(g.asks().length === 1 && g.get('songAt') === 32, 'Shift-click puts the playhead there, playing nothing');
    drag(g, X(20), X(70), 30); check(g.asks().pop() === 'loop 16 80', 'a drag along the Loop row: whole bars');
    g.answer(0);
    drag(g, X(64) - 4, X(90), REG); check(g.asks().length === 2, '⚠ a region can not be made longer into the next');
    drag(g, X(96) - 4, X(110), REG); check(g.asks().pop() === 'len 9 48', 'its right edge: the length, to the beat');
    g.answer(0);
    drag(g, X(70), X(106), REG); check(g.asks().pop() === 'move 9 96 0' && !g.confirms.length, 'a move onto free bars');
    g.answer(0);
    drag(g, X(70), X(6), REG, { altKey: true });
    check(g.confirms.length === 1, 'onto another region: asked');
    g.confirms[0].yes(true); check(g.asks().pop() === 'copy 9 0 1', 'Alt copies; Push later regions back');
    g.answer(0);
    drag(g, X(70), X(6), REG); g.confirms[1].yes('alt'); check(g.asks().pop() === 'move 9 0 0', 'or Overwrite');
    g.answer(0);
    const n = g.asks().length;
    drag(g, X(70), X(6), REG); g.confirms[2].no(); check(g.asks().length === n && g.get('songGhost') === null, 'Cancel asks nothing');
}
/* a finger scrolls; held, it drags */
{
    const g = load(); let held = null;
    g.setTimeout = f => { held = f; return 1; };
    g.els.songcv.fire('pointerdown', { clientX: X(70), clientY: REG, pointerType: 'touch' });
    g.els.songcv.fire('pointermove', { clientX: X(106), clientY: REG, pointerType: 'touch' });
    check(g.get('songDrag') === null, 'a finger moving at once does not drag a region');
    g.els.songcv.fire('pointercancel', {});
    g.els.songcv.fire('pointerdown', { clientX: X(70), clientY: REG, pointerType: 'touch' }); held();
    g.els.songcv.fire('pointermove', { clientX: X(106), clientY: REG, pointerType: 'touch' });
    g.els.songcv.fire('pointerup', { clientX: X(106), clientY: REG, pointerType: 'touch' });
    check(g.asks().pop() === 'move 9 96 0', 'held first, it does');
}
/* ---- the menus: right-click, or a finger held still ---- */
const menuAt = (g, x, y) => { g.menu = null; g.menuOn['#songcv'](null, { x, y }, { clientX: x, clientY: y, pointerType: 'mouse' }); return g.menu; };
const labels = g => g.menu.items.map(x => x.label).join('|');
const row = (g, l) => g.menu.items.find(x => x.label === l);
const choose = (g, l) => { const n = g.asks().length, x = row(g, l); if (!x || x.off) return 'not offered: ' + l; x.go(); const a = g.asks().slice(n).join(); g.answer(0); return a; };
{
    const g = load();
    menuAt(g, X(40), REG);
    check(g.menu.title === 'S1, bars 1-4' && g.get('songSel') === 7, 'a right-click on a region: picked, and its menu');
    check(labels(g) === 'Play from here|Loop this region|Edit clips|Copy|Duplicate|Make unique|Split at bar 3.3|Merge with next|Insert 1 bar before|Color…|Delete', 'what a linked region offers: ' + labels(g));
    check(choose(g, 'Split at bar 3.3') === 'split 7 40', 'Split cuts where it was pressed, on the beat');
    menuAt(g, X(40), REG); check(choose(g, 'Make unique') === 'uniq 7', 'Make unique');
    menuAt(g, X(40), REG); check(choose(g, 'Duplicate') === 'copy 7 64 1', 'Duplicate: right after it, later ones pushed back');
    menuAt(g, X(40), REG); check(choose(g, 'Loop this region') === 'loop 0 64', 'Loop this region');
    menuAt(g, X(40), REG); check(choose(g, 'Merge with next') === 'merge 7 9', 'Merge with next');
    menuAt(g, X(40), REG); row(g, 'Color…').go(); g.menu.items[0].go(5); check(g.asks().pop() === 'color 7 5' && g.menu.items[0].colors.length === SONG_COLORS.length + (SONG_COLORS.some(x => !x.c) ? 0 : 1), 'Color… puts up the colors'); g.answer(0);
    menuAt(g, X(40), REG); row(g, 'Copy').go(); check(/S1 copied/.test(g.notices.pop()), 'Copy says so');
    menuAt(g, X(100), REG); check(g.menu.title === 'Bar 7' && choose(g, 'Paste S1') === '' && /Copy S1 to bar 7/.test(g.confirms[0].title), '⚠ Paste where it does not fit asks, as a drop does');
    g.confirms[0].yes(true); check(g.asks().pop() === 'copy 7 96 1', 'and pushes later regions back'); g.answer(0);
    menuAt(g, X(200), REG); check(choose(g, 'Paste S1') === 'copy 7 192 0', 'on free bars it just lands');
    menuAt(g, X(70), REG); check(!row(g, 'Make unique') && choose(g, 'Paste S1 after') === 'copy 7 96 1', 'on another region: before or after it; a unique one is not made so again');
    menuAt(g, X(64), REG); check(row(g, 'Split at bar 5').off, 'no cut at its very start');
    g.push({ rui_song_sr: '9:64:32:1:1:5;' }); menuAt(g, X(200), REG); check(!/Paste/.test(labels(g)), '⚠ a copied region that is gone is not offered');
}
{
    const g = load();
    g.M.play.on = true; menuAt(g, X(40), REG);
    check(row(g, 'Make unique').off === 'Stop playback first' && row(g, 'Merge with next').off === 'Stop playback first', 'playing: what needs it stopped says so');
    g.M.play.on = false;
    menuAt(g, X(40), LANE(0)); check(g.menu.title === 'Track 1 in S1', 'on a clip in a region: that clip\'s menu');
    check(choose(g, 'Take out of S1') === 'out 7 0' && !g.confirms.length, 'taken out of a linked region at once');
    menuAt(g, X(40), LANE(0)); row(g, 'Show clip A in the sequencer').go(); check(g.views.pop() === '0:0', 'the Session clip it plays, in the sequencer');
    menuAt(g, X(40), LANE(0)); row(g, 'Edit clip').go(); check(/Session clip A/.test(g.confirms.pop().title), 'Edit clip: as a double-click');
    menuAt(g, X(40), LANE(0)); row(g, 'More for S1…').go(); check(/^S1, /.test(g.menu.title), 'and the region\'s own menu from there');
    menuAt(g, X(70), LANE(0)); row(g, 'Take out of U2').go(); check(/notes in U2 go/.test(g.confirms[0].lines[0]), '⚠ a unique region\'s own notes: asked first');
    menuAt(g, X(70), LANE(1)); check(choose(g, 'Add an empty clip') === 'blank 9 1', 'where it has none: an empty one');
    menuAt(g, X(70), LANE(5)); check(/on the Move/.test(row(g, 'Add an empty clip').off), 'not on an Audio track, and why');
    g.clipClipboard = { t: 1, c: 3 }; menuAt(g, X(70), LANE(1)); check(choose(g, 'Add clip D') === 'link 64 1 3', 'or the clip copied in the grid');
    menuAt(g, X(40), LANE(2)); check(!/Add clip|Replace/.test(labels(g)), 'on its own track only');
    menuAt(g, X(40), LANE(6)); check(labels(g) === 'More for S1…', 'a linked region has no empty clips to add');
}
{
    const g = load();
    menuAt(g, X(20), 10); check(g.menu.title === 'Bar 2' && choose(g, 'Play from here') === 'play 20', 'the ruler: play from there');
    menuAt(g, X(20), 10); row(g, 'Put the playhead here').go(); check(g.get('songAt') === 20, 'or put the playhead there');
    menuAt(g, X(20), 10); check(choose(g, 'Insert 1 bar here') === 'ins 16 16', 'or open a bar');
    menuAt(g, X(70), 30); check(labels(g) === 'Loop U2|Loop bar 5', 'the Loop row, no loop set: ' + labels(g));
    check(choose(g, 'Loop U2') === 'loop 64 96', 'the region there');
    g.push({ rui_song: '192:1:1:64:96' }); menuAt(g, X(20), 30);
    check(choose(g, 'Start at bar 2') === 'loop 16 96', 'a loop\'s start is moved');
    menuAt(g, X(130), 30); check(row(g, 'Start at bar 9').off && choose(g, 'End after bar 9') === 'loop 64 144', 'or its end, never past each other');
    menuAt(g, X(20), 30); check(choose(g, 'Clear loop') === 'loopclr', 'or the loop cleared');
    menuAt(g, 20, LANE(3)); check(g.gears.pop() === 3, 'a track\'s name has the track\'s menu');
    /* Ctrl-click: a press, the menu, then the button up */
    const n = g.asks().length;
    g.els.songcv.fire('pointerdown', { clientX: X(20), clientY: 10, ctrlKey: true }); menuAt(g, X(20), 10); g.els.songcv.fire('pointerup', { clientX: X(20), clientY: 10, ctrlKey: true });
    check(g.asks().length === n, '⚠ Ctrl-click opens the menu and plays nothing');
}
{
    const g = load(); let held = null;
    g.setTimeout = f => { held = f; return 1; };
    const fire = (t, x, y) => g.els.songcv.fire(t, { clientX: x, clientY: y, pointerType: 'touch' });
    fire('pointerdown', X(70), REG); held(); check(/^U2/.test(g.menu.title) && g.menuAte, 'held, a finger has the menu; its lifting chooses nothing');
    fire('pointermove', X(71), REG); fire('pointerup', X(71), REG); check(g.menu && !g.asks().length, 'lifted: it stays, nothing moved');
    fire('pointerdown', X(70), REG); held(); fire('pointermove', X(106), REG); check(g.menu === null, 'carried off: the menu goes'); fire('pointerup', X(106), REG);
    check(g.asks().pop() === 'move 9 96 0', 'and the region moves'); g.answer(0);
    const n = g.asks().length;
    fire('pointerdown', X(20), 30); held(); fire('pointerup', X(20), 30); check(g.menu.title === 'Loop' && g.asks().length === n, '⚠ held on the Loop row: the menu, no loop set');
}
{
    const g = load(); let held = null;
    g.setTimeout = f => { held = f; return 1; };
    g.els.songcv.fire('pointerdown', { clientX: X(70), clientY: REG, pointerType: 'pen' }); held && held();
    check(held && g.menu && /^U2/.test(g.menu.title), '⚠ a pen held still has the menu too');
}
/* ---- clips and scenes from the grid ---- */
{
    const g = load(), drop = (d, s) => { g.clipDrag = d; g.els.tl.fire('dragover', { clientX: X(s), clientY: 90 }); const at = { ...g.get('songGhost') }; g.els.tl.fire('drop', { clientX: X(s), clientY: 90 }); return at; };
    let at = drop({ t: 1, c: 3 }, 20); check(at.a === 0 && at.len === 64 && g.asks().pop() === 'link 0 1 3', 'a clip on a region: into it');
    g.answer(0);
    at = drop({ scene: 2 }, 100); check(at.a === 96 && at.len === 16 && g.asks().pop() === 'linkrow 96 2', 'a scene on free bars: a new region, its clips\' length');
    g.answer(0);
    drop({ t: 1, c: 3 }, 70); check(g.asks().pop() === 'link 64 1 3', 'on a unique region without that track: no question');
    g.answer(0);
    drop({ t: 0, c: 3 }, 70); check(g.confirms.length === 1, '⚠ with its own copy there: asked');
    g.songAdd({ t: 0, c: 1 }); check(g.asks().pop() === 'link 64 0 1' || g.confirms.length === 2, 'the menu: into the region picked');
    g.get('songSel = 0'); g.curView = 'seq'; g.songAdd({ scene: 1 }); check(g.asks().pop() === 'linkrow 192 1', 'or at the song\'s end');
}
/* ---- review fixes: a move while the song runs, two lengths at once, a drop mid-bar ---- */
{
    const g = load();
    g.els.songcv.fire('pointerdown', { clientX: X(136), clientY: REG });
    g.els.songcv.fire('pointermove', { clientX: X(152), clientY: REG });
    g.push({ rui_song_pos: '1:40:0:0:12000' });                /* the song runs: every region made anew */
    g.els.songcv.fire('pointerup', { clientX: X(152), clientY: REG });
    check(g.asks().pop() === 'move 12 144 0' && !g.confirms.length, '⚠ a move while the song runs: not into itself');
    g.answer(0);
    const later = [], gone = new Set();
    g.setTimeout = f => { later.push(f); return later.length; };
    g.clearTimeout = id => gone.add(id);
    g.get('songLen(SONG.regs[0], -1)'); g.get('songLen(SONG.regs[2], -1)');
    later.forEach((f, i) => { if (!gone.has(i + 1)) f(); });
    const sent = g.asks().filter(a => /^len /.test(a));
    check(sent.join() === 'len 7 48', 'two regions dialed: the first goes now (' + sent.join() + ')');
    g.answer(0);
    check(g.asks().filter(a => /^len /.test(a)).join() === 'len 7 48,len 12 48', 'and the second after it');
    g.answer(0);
    check(g.get('Object.keys(songLenWant).length') === 0, 'neither left showing a length never sent');
}
{
    const g = load(), drop = (d, s) => { g.clipDrag = d; g.els.tl.fire('dragover', { clientX: X(s), clientY: 90 }); const at = { ...g.get('songGhost') }; g.els.tl.fire('drop', { clientX: X(s), clientY: 90 }); return at; };
    g.push({ rui_song_sr: '7:0:64:0:7:0;9:64:40:1:1:5;12:128:64:0:3:0;' });  /* U2 ends at 104, inside bar 7 */
    const at = drop({ t: 1, c: 3 }, 108);
    check(at.a === 104 && g.asks().pop() === 'link 104 1 3', '⚠ a drop where a region ends inside the bar: after it (' + at.a + ')');
    g.answer(0);
    check(drop({ t: 1, c: 3 }, 116).a === 112, 'a bar of its own: from the bar line');
}
/* ---- a region's clips ---- */
{
    const g = load();
    tap(g, X(70), LANE(0)); tap(g, X(70), LANE(0));
    check(g.selected.pop() === '0:22' && g.asks().pop() === 'aud 9 1', 'a double-click opens the region\'s own copy, and Play loops the region');
    g.answer(0);
    check(g.document.body.classList.set.has('ed') && /Own copy/.test(g.els.songed.innerHTML), 'under the timeline, said to be its own');
    g.songOpen(g.get('SONG.regs[1]'), 5); check(/on the Move/.test(g.notices.pop()), 'no empty clip for an Audio track');
    g.songOpen(g.get('SONG.regs[1]'), 1); check(g.asks().pop() === 'blank 9 1', 'another track of it: an empty clip');
    g.answer(0, '', { rui_song_sr: '7:0:64:0:7:0;9:64:32:1:3:5;12:128:64:0:3:0;', rui_song_rg: song.rui_song_rg.replace('/0:64:0:0:7:-1;128', '/0:64:0:0:7:-1;64:32:0:-1:9:5;128') });
    check(g.selected.pop() === '1:22' && g.get('songEd.t') === 1, 'and it opens');
    const n = g.asks().length;
    g.songClose(); check(g.asks().length === n + 1 && g.asks().pop() === 'aud 0' && g.selected.pop() === '1:2', '⚠ Done: the loop goes, and a Session clip is selected again');
}
{
    const g = load();
    tap(g, X(10), LANE(0)); tap(g, X(10), LANE(0));
    const c = g.confirms[0];
    check(c && /Session clip A/.test(c.title) && /1 other region /.test(c.lines[0]) && !g.selected.length, '⚠ a linked clip is the Session\'s: said first, with where else it plays');
    check(c.labels[2] === 'Make unique first', 'Make unique first, stopped');
    c.yes(true); check(g.selected.pop() === '0:0', 'Edit linked clip opens it');
    g.answer(0);
    g.M.play.on = true; g.songOpen(g.get('SONG.regs[0]'), 1);
    check(g.confirms[1].labels[2] === '' && /Stop playback/.test(g.confirms[1].lines[1]), 'playing: no Make unique, and why');
    g.selectClip(3, 1); check(g.get('songEd') === null && g.M.sel.t === 3, 'another clip selected closes the editor, and stays selected');
}
{
    const g = load();
    g.songOpen(g.get('SONG.regs[1]'), 0); g.answer(0); g.selected.length = 0;
    g.push({ rui_song_sr: '7:0:64:0:7:0;12:128:64:0:3:0;' });
    check(g.get('songEd') === null && g.selected.join() === '0:2', 'its region gone (an Undo): closed');
    g.songOpen(g.get('SONG.regs[0]'), 2); g.confirms.pop().yes(true); g.answer(0);
    (g.winOn.pagehide || []).forEach(f => f()); check(g.asks().pop() === 'aud 0', 'the page closing ends the loop');
}
/* ---- the playhead ---- */
{
    const g = load();
    g.push({ rui_song_pos: '1:64:0:0:12000' }); g.clock += 1000;
    check(Math.abs(g.songPos() - 72) < 0.001, 'runs on at the song\'s tempo (2 beats a second at 120)');
    g.M.sel = { t: 0, c: 22 }; check(Math.abs(g.songRollTick() - 8 * 24) < 0.001, 'the open copy\'s line follows it');
    g.M.clip.dir = 1; check(Math.abs(g.songRollTick() - (384 - 8 * 24)) < 0.001, 'backwards in a clip that plays so');
    g.M.clip.dir = 0; g.M.sel = { t: 0, c: 0 }; check(Number.isNaN(g.songRollTick()), '⚠ a clip that is not what plays has no line');
    g.push({ rui_song_pos: '1:64:1:0:12000' }); check(Number.isNaN(g.songRollTick()), 'off the song, not the track\'s clip: none');
    g.M.sel = { t: 0, c: 2 }; check(g.songRollTick() === undefined, 'off the song, the track\'s clip: the track\'s own');
    g.push({ rui_song_pos: '1:128:0:0:12000' }); g.M.sel = { t: 0, c: 0 }; g.clock += 500;
    check(Math.abs(g.songRollTick() - (4 + 16) % 16 * 24) < 0.001, 'a clip entered partway starts partway');
    g.push({ rui_song: '192:1:1:64:80', rui_song_pos: '1:64:0:0:12001' }); g.clock += 2500;
    check(g.songPos() > 64 && g.songPos() < 80, 'round the loop');
    g.push({ rui_song_pos: '0:0:0:0:0' }); check(g.songPos() > 64 && g.songPos() < 80, 'stopped, it stays where it was');
}
console.log(bad ? 'test_web_song: ' + bad + ' FAILED' : 'test_web_song: all ' + ok + ' ok');
process.exit(bad ? 1 : 0);
