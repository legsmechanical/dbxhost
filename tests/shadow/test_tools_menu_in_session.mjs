// Inside a live standalone session the Tools menu is only the way back.
//
// Suspending the session lands on this menu, and the menu is how the session
// resumes. A tool picked from it would take the one engine slot the session's
// engine lives in, and closing that tool would evict the parked session. So in
// a session the menu lists what the session parked and nothing else, and
// launchToolConfirmed refuses any other tool by any path.
//
// Runs the REAL enterToolsMenu and launchToolConfirmed out of shadow_ui.js,
// with each control (no session) beside the assertion it makes meaningful.
import { readFileSync } from 'node:fs';
import vm from 'node:vm';
import path from 'node:path';
import { fileURLToPath } from 'node:url';
const here = path.dirname(fileURLToPath(import.meta.url));
const repoRoot = path.resolve(here, '../..');
const source = readFileSync(path.join(repoRoot, 'src/shadow/shadow_ui.js'), 'utf8');
function extractFn(name) {
    const re = new RegExp(`(^|\\n)function\\s+${name}\\s*\\(`);
    const m = re.exec(source);
    if (!m) throw new Error(`function ${name} not found`);
    const start = m.index + (m[1] ? 1 : 0);
    let i = source.indexOf('{', start);
    let depth = 1, pos = i + 1;
    while (depth > 0 && pos < source.length) {
        const c = source[pos++];
        if (c === '{') depth++;
        else if (c === '}') depth--;
    }
    return source.slice(start, pos);
}

let failed = 0;
const ok = (l) => console.log(`  ok   — ${l}`);
const bad = (l, e) => { console.error(`  FAIL — ${l}: ${e}`); failed = 1; };
const step = (l, fn) => { try { fn(); ok(l); } catch (e) { bad(l, e.message || e); } };
const assert = (c, m) => { if (!c) throw new Error(m); };

const TOOLS = [
    { id: 'wave-edit', name: 'Wave Edit', tool_config: { interactive: true, skip_file_browser: true } },
    { id: 'davebox-sa', name: 'dAVEBOx', standalone: true },
];
const OVERTAKES = [
    { id: 'davebox', name: 'dAVEBOx' },
    { id: 'drum-machine', name: 'Drum Machine' },
];

function rig(session, parked) {
    const sb = { console, toolModules: [], toolsMenuIndex: 3, launched: [], said: [] };
    sb.globalThis = sb;
    sb.suspendedOvertakes = {};
    for (const id of parked) sb.suspendedOvertakes[id] = { dspPath: 'x' };
    sb.standaloneSessionActive = () => session;
    sb._enterToolsMenu = () => { sb.toolModules = TOOLS.map((t) => Object.assign({}, t)); };
    sb.scanForOvertakeModules = () => OVERTAKES.map((o) => Object.assign({}, o));
    sb.scanForToolModules = () => TOOLS.map((t) => Object.assign({}, t));
    sb.debugLog = () => {};
    sb.announce = (m) => sb.said.push(m);
    sb.loadOvertakeModule = (t) => sb.launched.push('overtake:' + t.id);
    sb.enterToolSetPicker = (t) => sb.launched.push('setpicker:' + t.id);
    sb.startInteractiveTool = (t) => sb.launched.push('interactive:' + t.id);
    sb.enterToolFileBrowser = (t) => sb.launched.push('browser:' + t.id);
    sb.host_system_cmd = (c) => sb.launched.push('cmd:' + c);
    vm.createContext(sb);
    vm.runInContext(
        'var toolModules = globalThis.toolModules, toolsMenuIndex = globalThis.toolsMenuIndex;\n' +
        extractFn('enterToolsMenu') + '\n' + extractFn('launchToolConfirmed') + '\n' +
        'globalThis.menu = function () { enterToolsMenu(); return { list: toolModules, index: toolsMenuIndex }; };\n' +
        'globalThis.launch = launchToolConfirmed;', sb);
    return sb;
}
const ids = (m) => m.list.filter((e) => e.type !== 'divider').map((e) => e.id);

step('control: with no session the menu lists every tool and overtake module', () => {
    const m = rig(false, []).menu();
    assert(ids(m).join(',') === 'wave-edit,davebox-sa,davebox,drum-machine', 'listed: ' + ids(m));
});

step('⭐⭐ in a session the menu lists only the parked session', () => {
    const m = rig(true, ['davebox']).menu();
    assert(ids(m).join(',') === 'davebox', 'listed: ' + ids(m));
    assert(m.list[0].suspended === true, 'the entry is not marked as the parked one');
    assert(m.index === 0, 'the cursor was left at ' + m.index);
});

step('⭐ ...and with no overtake modules installed, the same', () => {
    const sb = rig(true, ['wave-edit']);
    sb.scanForOvertakeModules = () => [];
    sb._enterToolsMenu = () => { sb.toolModules = TOOLS.concat([{ id: 'sampler', name: 'Sampler' }]).map((t) => Object.assign({}, t)); };
    const m = sb.menu();
    assert(ids(m).join(',') === 'wave-edit', 'listed: ' + ids(m));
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

if (failed) { console.error('test_tools_menu_in_session: FAIL'); process.exit(1); }
console.log('test_tools_menu_in_session: PASS');
