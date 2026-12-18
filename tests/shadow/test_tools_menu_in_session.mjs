// Inside a live standalone session the Tools menu is only the way back.
//
// Suspending the session lands on this menu, and the menu is how the session
// resumes. A tool picked from it would take the one engine slot the session's
// engine lives in, and closing that tool would evict the parked session. So in
// a session the menu lists what the session parked and the session's own
// module (hidden from browsing; staged by its launcher), and nothing else, and
// launchToolConfirmed refuses any other tool by any path. The own module is
// listed with nothing parked too -- a load that failed, or an error the UI
// recovered from by parking on this menu -- or the menu is empty and the
// session has no way back but a restart.
//
// Runs the REAL enterToolsMenu (both halves: shadow_ui.js and the scan in
// shadow_ui_tools.mjs) and launchToolConfirmed out of shadow_ui.js,
// with each control (no session) beside the assertion it makes meaningful.
import { readFileSync } from 'node:fs';
import vm from 'node:vm';
import path from 'node:path';
import { fileURLToPath } from 'node:url';
const here = path.dirname(fileURLToPath(import.meta.url));
const repoRoot = path.resolve(here, '../..');
const source = readFileSync(path.join(repoRoot, 'src/shadow/shadow_ui.js'), 'utf8');
const toolsSource = readFileSync(path.join(repoRoot, 'src/shadow/shadow_ui_tools.mjs'), 'utf8');
function extractFn(name, src = source, as = name) {
    const re = new RegExp(`(^|\\n)(?:export\\s+)?function\\s+${name}\\s*\\(`);
    const m = re.exec(src);
    if (!m) throw new Error(`function ${name} not found`);
    const start = m.index + (m[1] ? 1 : 0);
    let i = src.indexOf('{', start);
    let depth = 1, pos = i + 1;
    while (depth > 0 && pos < src.length) {
        const c = src[pos++];
        if (c === '{') depth++;
        else if (c === '}') depth--;
    }
    return src.slice(start, pos).replace(/^(export\s+)?function\s+\w+/, 'function ' + as);
}

let failed = 0;
const ok = (l) => console.log(`  ok   — ${l}`);
const bad = (l, e) => { console.error(`  FAIL — ${l}: ${e}`); failed = 1; };
const step = (l, fn) => { try { fn(); ok(l); } catch (e) { bad(l, e.message || e); } };
const assert = (c, m) => { if (!c) throw new Error(m); };

const TOOLS = [
    { id: 'wave-edit', name: 'Wave Edit', tool_config: { interactive: true, skip_file_browser: true } },
    { id: 'davebox-sa', name: 'dAVEBOx', standalone: true },
    { id: 'davebox-sound', name: 'dAVEBOx', hidden: true,
      tool_config: { interactive: true, skip_file_browser: true, overtake: true } },
];
const BOOT_CMD = '/data/UserData/schwung/open_tool_cmd.json';
const STAGED = JSON.stringify({ tool_id: 'davebox-sound', file_path: '' });
const OVERTAKES = [
    { id: 'davebox', name: 'dAVEBOx' },
    { id: 'drum-machine', name: 'Drum Machine' },
];

function rig(session, parked, bootCmd = null) {
    const sb = { console, toolModules: [], toolsMenuIndex: 3, launched: [], said: [] };
    sb.globalThis = sb;
    sb.suspendedOvertakes = {};
    for (const id of parked) sb.suspendedOvertakes[id] = { dspPath: 'x' };
    sb.standaloneSessionActive = () => session;
    sb.scanForOvertakeModules = () => OVERTAKES.map((o) => Object.assign({}, o));
    sb.debugLog = () => {};
    sb.announce = (m) => sb.said.push(m);
    sb.loadOvertakeModule = (t) => sb.launched.push('overtake:' + t.id);
    sb.enterToolSetPicker = (t) => sb.launched.push('setpicker:' + t.id);
    sb.startInteractiveTool = (t) => sb.launched.push('interactive:' + t.id);
    sb.enterToolFileBrowser = (t) => sb.launched.push('browser:' + t.id);
    sb.host_system_cmd = (c) => sb.launched.push('cmd:' + c);
    sb.files = bootCmd === null ? {} : { [BOOT_CMD]: bootCmd };
    sb.host_read_file = (p) => (p in sb.files ? sb.files[p] : null);
    vm.createContext(sb);
    sb.scanList = TOOLS;
    sb.scanForToolModules = (includeHidden) => sb.scanList
        .filter((t) => includeHidden || !t.hidden).map((t) => Object.assign({}, t));
    vm.runInContext(
        'var toolModules = globalThis.toolModules, toolsMenuIndex = globalThis.toolsMenuIndex;\n' +
        'var ctx = { get toolModules() { return toolModules; }, set toolModules(v) { toolModules = v; },\n' +
        '  get toolsMenuIndex() { return toolsMenuIndex; }, set toolsMenuIndex(v) { toolsMenuIndex = v; },\n' +
        '  setView: function () {}, VIEWS: { TOOLS: 1 }, needsRedraw: false };\n' +
        'var setView = ctx.setView, VIEWS = ctx.VIEWS;\n' +
        extractFn('sessionBootToolId') + '\n' + extractFn('sessionToolsMenu') + '\n' +
        extractFn('parkOnToolsMenu') + '\n' +
        extractFn('enterToolsMenu', toolsSource, '_enterToolsMenu') + '\n' +
        extractFn('enterToolsMenu') + '\n' + extractFn('launchToolConfirmed') + '\n' +
        'globalThis.menu = function () { said.length = 0; enterToolsMenu(); return { list: toolModules, index: toolsMenuIndex, said: said.slice() }; };\n' +
        'globalThis.launch = launchToolConfirmed;\n' +
        'globalThis.park = function () { parkOnToolsMenu(); return { list: toolModules, index: toolsMenuIndex }; };', sb);
    return sb;
}
const ids = (m) => m.list.filter((e) => e.type !== 'divider').map((e) => e.id);

step('control: with no session the menu lists every tool and overtake module', () => {
    const m = rig(false, []).menu();
    assert(ids(m).join(',') === 'wave-edit,davebox-sa,davebox,drum-machine', 'listed: ' + ids(m));
    assert(m.said.join('|') === 'Tools, Wave Edit', 'spoken: ' + JSON.stringify(m.said));
});

step('⭐⭐ in a session the menu lists only the parked session', () => {
    const m = rig(true, ['davebox']).menu();
    assert(ids(m).join(',') === 'davebox', 'listed: ' + ids(m));
    assert(m.list[0].suspended === true, 'the entry is not marked as the parked one');
    assert(m.index === 0, 'the cursor was left at ' + m.index);
    assert(m.said.join('|') === 'Tools, dAVEBOx', 'spoken (once, the entry shown): ' + JSON.stringify(m.said));
});

step('⭐ ...and with no overtake modules installed, the same', () => {
    const sb = rig(true, ['wave-edit']);
    sb.scanForOvertakeModules = () => [];
    sb.scanList = [{ id: 'sampler', name: 'Sampler' }].concat(TOOLS);
    const m = sb.menu();
    assert(ids(m).join(',') === 'wave-edit', 'listed: ' + ids(m));
    assert(m.said.join('|') === 'Tools, Wave Edit', 'spoken: ' + JSON.stringify(m.said));
});

step('control: with no session a tool launches', () => {
    const sb = rig(false, []);
    sb.launch(Object.assign({ kind: 'tool' }, TOOLS[0]));
    sb.launch(Object.assign({ kind: 'overtake' }, OVERTAKES[1]));
    assert(sb.launched.join(' ') === 'interactive:wave-edit overtake:drum-machine', 'launched: ' + sb.launched);
});

step('⭐⭐ in a session any other tool is refused, by any path, before anything starts', () => {
    const sb = rig(true, ['davebox']);
    sb.launch(Object.assign({ kind: 'tool' }, TOOLS[0]));
    sb.launch(Object.assign({ kind: 'overtake' }, OVERTAKES[1]));
    assert(!sb.launched.length, 'launched: ' + sb.launched);
    assert(sb.said.length === 2, 'the refusal was not announced: ' + JSON.stringify(sb.said));
});

step('⭐ in a session the parked session itself still resumes', () => {
    const sb = rig(true, ['davebox']);
    sb.launch(Object.assign({ kind: 'overtake' }, OVERTAKES[0]));
    assert(sb.launched.join(' ') === 'overtake:davebox', 'launched: ' + sb.launched);
});

step('control: a session with nothing parked and nothing staged has no entry to offer', () => {
    const m = rig(true, []).menu();
    assert(ids(m).join(',') === '', 'listed: ' + ids(m));
});

step('⭐⭐ in a session with NOTHING parked the menu still offers the session own module', () => {
    const m = rig(true, [], STAGED).menu();
    assert(ids(m).join(',') === 'davebox-sound', 'listed: ' + ids(m));
    assert(m.list[0].suspended === false, 'an unparked module was marked parked');
    assert(m.said.join('|') === 'Tools, dAVEBOx', 'spoken: ' + JSON.stringify(m.said));
});

step('⭐ ...and selecting it starts it, where any other tool is still refused', () => {
    const sb = rig(true, [], STAGED);
    const m = sb.menu();
    sb.launch(m.list[0]);
    sb.launch(Object.assign({ kind: 'tool' }, TOOLS[0]));
    assert(sb.launched.join(' ') === 'interactive:davebox-sound', 'launched: ' + sb.launched);
});

step('⭐ parked AND staged, the session own module is listed once, as the parked one', () => {
    const m = rig(true, ['davebox-sound'], STAGED).menu();
    assert(ids(m).join(',') === 'davebox-sound', 'listed: ' + ids(m));
    assert(m.list[0].suspended === true, 'the parked entry is not marked parked');
});

step('control: with no session an error park lists the browsable tools', () => {
    const p = rig(false, [], STAGED).park();
    assert(ids(p).join(',') === 'wave-edit,davebox-sa', 'listed: ' + ids(p));
});

step('⭐⭐ in a session an error park lists the way back and nothing it would refuse', () => {
    const p = rig(true, [], STAGED).park();
    assert(ids(p).join(',') === 'davebox-sound', 'listed: ' + ids(p));
});

if (failed) { console.error('test_tools_menu_in_session: FAIL'); process.exit(1); }
console.log('test_tools_menu_in_session: PASS');
