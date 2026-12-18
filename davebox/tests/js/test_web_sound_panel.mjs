/* tests/js/test_web_sound_panel.mjs — A MODULE'S OWN PANEL IN THE SOUND VIEW
 * is sandboxed as stock's Remote UI sandboxes it, and is as tall as what it
 * reports, not a fixed 60vh.
 *
 * Runs the REAL web_ui_sound.js (the whole file, in a vm, on a minimal fake
 * DOM) and performs what happens on the page: a card mounts a module's panel
 * (an effect at FX 3 — the fork's four blocks), the panel posts its height
 * (schwung-remote-api.js does it for every framed page), and a message from
 * anything that is not one of this view's panels is ignored. */
import { readFileSync } from 'node:fs';
import path from 'node:path';
import vm from 'node:vm';

const ROOT = path.resolve(process.cwd());   /* run.sh / run-one.sh cd to davebox/ */
const src = readFileSync(path.join(ROOT, 'web_ui_sound.js'), 'utf8');

let ok = 0, bad = 0;
const check = (cond, msg) => {
    if (cond) { console.log('  ok   — ' + msg); ok++; }
    else { console.log('  FAIL — ' + msg); bad++; }
};

/* ---- a minimal DOM: elements with attributes, children and style ---- */
const frames = [];
function el(tag) {
    const e = {
        tagName: String(tag).toUpperCase(), attrs: {}, style: {}, children: [], className: '',
        dataset: {}, _html: '',
        setAttribute(k, v) { this.attrs[k] = String(v); },
        getAttribute(k) { return k in this.attrs ? this.attrs[k] : null; },
        appendChild(c) { this.children.push(c); return c; },
        addEventListener() {}, removeEventListener() {},
        querySelector() { return null; }, querySelectorAll() { return []; },
        set innerHTML(v) { this._html = v; this.children = []; }, get innerHTML() { return this._html; },
    };
    if (e.tagName === 'IFRAME') { e.contentWindow = { name: 'panel window ' + frames.length }; frames.push(e); }
    return e;
}
const listeners = {};
const document = {
    getElementById() { return el('div'); },
    createElement: el,
    querySelectorAll(sel) { return sel === 'iframe.sndpanel' ? frames.filter(f => f.className === 'sndpanel') : []; },
    querySelector() { return null; },
};
const window = {
    addEventListener(type, fn) { (listeners[type] = listeners[type] || []).push(fn); },
    removeEventListener() {},
};
const ctx = vm.createContext({
    document, window, R: {}, menuFor() {}, setInterval() { return 0; }, setTimeout() { return 0; },
    clearTimeout() {}, location: { hash: '' }, localStorage: { getItem() { return null; }, setItem() {} },
    VIEWS: [], HUD_PAGE: false, setView() {}, console,
});
vm.runInContext(src, ctx, { filename: 'web_ui_sound.js' });
const post = (source, data) => (listeners.message || []).forEach(fn => fn({ source, data }));

check((listeners.message || []).length > 0, 'the Sound view listens for its panels\' messages');

/* a card at FX 3 whose module ships a panel */
const card = { slot: 2, comp: 'fx3', body: el('div'), panelUrl: '/api/remote-ui/module-assets/eq/web_ui.html' };
ctx.sndMountPanel(card, card.panelUrl);
const frame = card.body.children[0];
check(!!frame && frame.tagName === 'IFRAME' && frame.className === 'sndpanel', 'the card mounts the panel frame');
check(frame && frame.attrs.sandbox === 'allow-scripts allow-same-origin',
    'the frame is sandboxed as stock\'s Remote UI does it: ' + (frame && frame.attrs.sandbox));
check(frame && /[?&]component=fx3(&|$)/.test(frame.src) && /[?&]slot=2(&|$)/.test(frame.src),
    'and addresses its own position: ' + (frame && frame.src));

/* a second panel, so a height must reach the frame it came from */
const other = { slot: 2, comp: 'synth', body: el('div'), panelUrl: '/api/remote-ui/module-assets/inst/web_ui.html' };
ctx.sndMountPanel(other, other.panelUrl);
const otherFrame = other.body.children[0];

post(frame.contentWindow, { type: 'height', height: 642.4 });
check(frame.style.height === '643px' || frame.style.height === '642px',
    'the panel\'s reported height sizes its frame: ' + frame.style.height);
check(!otherFrame.style.height, 'and no other panel\'s');

post({ name: 'not a panel' }, { type: 'height', height: 900 });
check(frame.style.height !== '900px' && !otherFrame.style.height, 'a page that is not one of these panels moves nothing');

post(otherFrame.contentWindow, { type: 'height', height: 40000 });
check(otherFrame.style.height === '4000px', 'a runaway height is held to 4000px: ' + otherFrame.style.height);
post(otherFrame.contentWindow, { type: 'height', height: 12 });
check(otherFrame.style.height === '200px', 'a sliver is held to 200px: ' + otherFrame.style.height);
post(otherFrame.contentWindow, { type: 'height', height: 'NaN' });
post(otherFrame.contentWindow, { type: 'height', height: -5 });
check(otherFrame.style.height === '200px', 'a height that is not a number, or not positive, changes nothing');

console.log(bad ? 'test_web_sound_panel: ' + bad + ' FAILED' : 'test_web_sound_panel: all ' + ok + ' ok');
process.exit(bad ? 1 : 0);
