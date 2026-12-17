// A project open through the select gate: when Move confirms the chosen set
// BEFORE the shim's launch trigger fires, the tool must resume at once, not
// wait out the quiet timer for a reload that already ran.
//
// The shim turns a replayed pad into the launch trigger only after a 700 ms
// quiet window, and Move usually confirms the set inside it, so the host's
// SET_CHANGED reload had already run. selectBeginLaunch cleared "seen" anyway,
// and about half of all opens on the device then held the loading screen ~6 s
// longer ("no set change materialized — resuming anyway").
//
// The hold must still apply when the reload that ran was NOT for the chosen
// set: a tap on one set and then another, or a reload published for a request
// Move had not yet confirmed.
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

// The SET_CHANGED handler must record the reload through the helper, or the
// index the launch compares against is never written.
step('processSetChangedFlag records the reload through noteSetChangeReloaded', () => {
    assert(/noteSetChangeReloaded\(\);/.test(extractFn('processSetChangedFlag')),
        'processSetChangedFlag no longer calls noteSetChangeReloaded()');
});

function rig() {
    const sb = { console, opened: 0, state: 'none\n\n-1', flags: 0 };
    sb.globalThis = sb;
    sb.getSlotParam = (slot, key) => (key === 'active_set_state' ? sb.state : '');
    sb.host_file_exists = () => false;           // no select hook: finish directly
    sb.host_read_file = () => null;
    sb.host_write_file = () => true;
    sb.debugLog = () => {};
    sb.shadow_get_ui_flags = () => sb.flags;
    sb.shadow_select_phase_end = () => {};
    sb.shadow_select_headless = () => -1;
    sb.selectOpenBootTool = () => { sb.opened++; sb.selectPhase.active = false; };
    sb.selectRefreshList = () => {};
    const src = `
        var VIEWS = { SELECT_PHASE: 99 }, view = 0;
        var SELECT_HOOK_SH = "hook.sh", SELECT_HOOK_JSON = "hook.json", SELECT_HOOK_TIMEOUT_TICKS = 100;
        var HOST_STATE_ROOT = "/x";
        var launchTrigger = -1;
        globalThis.shadow_select_get_launch = () => { const k = launchTrigger; launchTrigger = -1; return k; };
        var selectPhase = { active: false, current: 3, names: {}, launching: false, hookWaitTicks: 0,
                            awaitSetChange: false, setChangeSeen: false, setChangeSeenIndex: -1,
                            setWaitTicks: 0, setWaitHardTicks: 0 };
        globalThis.selectPhase = selectPhase;
        function processSetChangedFlag() {
            if (globalThis.flags & 0x20) { globalThis.flags &= ~0x20; noteSetChangeReloaded(); }
        }
        ${extractFn('noteSetChangeReloaded')}
        ${extractFn('enterSelectPhaseView')}
        ${extractFn('selectBeginLaunch')}
        ${extractFn('selectFinishLaunch')}
        ${extractFn('tickSelectPhase')}
        globalThis.enter = enterSelectPhaseView;
        globalThis.tick = tickSelectPhase;
        globalThis.trigger = (k) => { launchTrigger = k; };
    `;
    vm.createContext(sb);
    vm.runInContext(src, sb);
    sb.enter();
    return sb;
}
// Move confirms set `idx` (state open) and the host raises SET_CHANGED.
const reload = (sb, state, idx) => { sb.state = `${state}\n\n${idx}`; sb.flags |= 0x20; sb.tick(); };
const ticks = (sb, n) => { for (let i = 0; i < n && sb.opened === 0; i++) sb.tick(); };

step('reload for the chosen set ran BEFORE the trigger: resumes within a tick', () => {
    const sb = rig();
    reload(sb, 'open', 5);
    sb.trigger(5);
    ticks(sb, 2);
    assert(sb.opened === 1, `opened=${sb.opened} after 2 ticks (the quiet hold ran)`);
});

step('reload ran for ANOTHER set (tap one, then another): holds for the chosen one', () => {
    const sb = rig();
    reload(sb, 'open', 4);
    sb.trigger(5);
    ticks(sb, 20);
    assert(sb.opened === 0, 'resumed on the wrong set\'s reload');
    reload(sb, 'open', 5);
    ticks(sb, 2);
    assert(sb.opened === 1, 'did not resume after the chosen set\'s reload');
});

step('reload published for a still-PENDING request does not count', () => {
    const sb = rig();
    reload(sb, 'pending', 5);
    sb.trigger(5);
    ticks(sb, 20);
    assert(sb.opened === 0, 'resumed on a pending (unconfirmed) reload');
});

step('reload arrives AFTER the trigger: still resumes on it', () => {
    const sb = rig();
    sb.trigger(5);
    ticks(sb, 20);
    assert(sb.opened === 0, 'resumed before any reload');
    reload(sb, 'open', 5);
    ticks(sb, 2);
    assert(sb.opened === 1, 'did not resume after the reload');
});

step('a reload from a PREVIOUS phase does not carry into the next one', () => {
    const sb = rig();
    reload(sb, 'open', 5);
    sb.enter();                      // a new phase starts
    sb.trigger(5);
    ticks(sb, 20);
    assert(sb.opened === 0, 'a stale reload released the hold');
});

if (failed) process.exit(1);
console.log('select launch with the reload already run: all passed');
