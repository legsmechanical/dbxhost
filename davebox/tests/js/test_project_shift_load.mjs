/* tests/js/test_project_shift_load.mjs — Shift+project-pad loads immediately,
 * and creates the project first when the pad is empty.
 *
 * Josh, 2026-08-26: "Project management: Shift+project-pad loads that project
 * IMMEDIATELY - and CREATES it first if the pad is empty."
 *
 * ⚠⚠ THE CONTROL IS THE POINT OF THIS FILE. A plain tap must STILL not load —
 * that is a deliberate spec (Josh, 2026-08-11: a stray finger on the picker must
 * not swap the project out from under you), and the obvious wrong implementation
 * of this request is to make the pad load unconditionally. That version passes
 * every positive assertion below while deleting the protection. So the plain-tap
 * case is asserted alongside the new one, not assumed.
 */

let failed = 0;
function ok(l) { console.log(`  ok   — ${l}`); }
function bad(l, e) { console.error(`  FAIL — ${l}: ${e && e.stack ? e.stack : e}`); failed = 1; }

const cmds = [];
/* The pad the create is allowed to succeed on; _pppRunList re-reads this. */
let projectsOnDisk = { projects: [
    { uuid: 'a', name: 'A', index: 0, color: 2 },
    { uuid: 'b', name: 'B', index: 1, color: 0 },
] };

globalThis.host_ui_publish = () => false;   /* the Screen view: nobody watching */
globalThis.host_system_cmd = (c) => {
    cmds.push(c);
    /* Model the create actually happening, so the "then load" half is reachable.
     * Without this the list never gains the pad and the code correctly reports
     * CREATE FAILED — which would look like the feature not working. */
    const m = /new-at (\d+)/.exec(c);
    if (m) projectsOnDisk.projects.push(
        { uuid: 'new' + m[1], name: 'NEW', index: Number(m[1]), color: 1 });
    return 0;
};
globalThis.host_read_file = (path) =>
    String(path).indexOf('projects') >= 0 ? JSON.stringify(projectsOnDisk) : '';
globalThis.host_file_exists = () => true;
globalThis.host_write_file = () => true;
globalThis.host_ensure_dir = () => true;
globalThis.host_remove_dir = () => true;
globalThis.host_module_set_param = () => {};
globalThis.host_module_get_param = () => '';
globalThis.shadow_get_param = () => '';
globalThis.shadow_set_param = () => {};
globalThis.shadow_save_state_now = () => true;
globalThis.host_vol_block = () => {};
globalThis.host_edit_cc_block = () => {};
globalThis.clear_screen = () => {};
globalThis.print = () => {};
/* Same host text subsystem as `print` above: proportional advance, so a
 * caller measuring before it draws needs both. 6px/char matches the
 * device atlas's widest cell + spacing — near enough for truncation. */
globalThis.text_width = (t) => Math.max(0, String(t).length * 6 - 1);
globalThis.fill_rect = () => {};
globalThis.draw_rect = () => {};
/* ⚠ The REAL semantics, not a no-op: `stipple_rect` REMOVES half the ink of
 * whatever is already drawn, so a rig that counts pixels must see that happen
 * or its thresholds mean something different here than on the device. */
globalThis.stipple_rect = (x, y, w, h, value, phase) => {
    for (let yi = y; yi < y + h; yi++)
        for (let xi = (((x + yi) & 1) === ((phase || 0) & 1)) ? x : x + 1; xi < x + w; xi += 2)
            globalThis.set_pixel(xi, yi, value);
};
globalThis.draw_line = () => {};
globalThis.set_pixel = () => {};
globalThis.flush_display = () => {};
globalThis.move_midi_internal_send = () => {};
globalThis.set_led = () => {};
globalThis.shadow_get_ui_flags = () => 0;
globalThis.host_register_primary = () => true;
globalThis.host_open_service = () => {};
globalThis.host_close_service = () => {};
globalThis.host_ext_midi_remap_clear = () => {};
globalThis.host_ext_midi_remap_set = () => {};
globalThis.host_ext_midi_remap_enable = () => {};
globalThis.shadow_get_shift_held = () => 1;
/* The tick's own reads/writes (the stop-before-save steps at the end drive it). */
globalThis.host_module_get_params = () => '';
globalThis.host_module_set_params = () => true;
globalThis.shadow_get_params = () => '';
globalThis.shadow_set_params = () => true;
globalThis.host_autosave_hold = () => {};
globalThis.pixel_print = () => {};
globalThis.move_midi_external_send = () => {};

/* ⚠ Everything below lives in main(): the bundler emits CJS, where a top-level
 * await is a build error, not a runtime one — the test simply never runs. */
async function main() {
await import('../../ui/ui.js');
const { S } = await import('../../ui/ui_state.mjs');
/* ⚠ pendingProjectSwitch is a RECORD now — { pad, uuid, name } — because the
 * SLOT to press is decided at the drain, immediately before the press, not at
 * the pick. The PAD is still what these cases are about, so read it out rather
 * than comparing the whole value. */
const _pendPad = () => (S.pendingProjectSwitch && typeof S.pendingProjectSwitch === 'object')
    ? S.pendingProjectSwitch.pad : S.pendingProjectSwitch;
const { projectPadPickerTap, projectPadPickerClick, projectPadPickerRotate, projectPadPickerBack } = await import('../../ui/ui_dialogs.mjs');

function mkPicker(currentIdx) {
    return {
        projects: [], current: currentIdx,
        byIndex: {
            0: { uuid: 'a', name: 'A', index: 0, color: 2 },
            1: { uuid: 'b', name: 'B', index: 1, color: 0 },
            /* pad 2 deliberately EMPTY */
        },
        touchedIdx: -1, copySrcIdx: -1, deleteIdx: -1,
        menu: null, colorPick: null, confirmNew: null,
        renameActive: false, restarting: false,
    };
}
function step(l, fn) {
    try { fn(); ok(l); } catch (e) { bad(l, e); }
}

/* CONTROL FIRST — the protection this feature must not remove. */
step('control: a PLAIN tap still does not load (2026-08-11 spec)', () => {
    S.projectPadPicker = mkPicker(0);
    S.shiftHeld = false;
    S.pendingProjectSwitch = null;
    projectPadPickerTap(1);
    if (_pendPad() === 1)
        throw new Error('a plain tap loaded the project — the accidental-load guard is gone');
    if (!S.projectPadPicker.menu)
        throw new Error('a plain tap on an occupied pad should open its menu');
});

step('control: a plain tap on an EMPTY pad still asks before creating', () => {
    S.projectPadPicker = mkPicker(0);
    S.shiftHeld = false;
    cmds.length = 0;
    projectPadPickerTap(2);
    if (cmds.some((c) => c.indexOf('new-at') >= 0))
        throw new Error('a plain tap created a project without asking');
    if (!S.projectPadPicker.confirmNew)
        throw new Error('a plain tap on an empty pad should raise the create confirm');
});

step('Shift+tap on an OCCUPIED pad loads it immediately', () => {
    S.projectPadPicker = mkPicker(0);
    S.shiftHeld = true;
    S.pendingProjectSwitch = null;
    projectPadPickerTap(1);
    if (_pendPad() !== 1)
        throw new Error('Shift+tap did not request the switch; pending=' + JSON.stringify(S.pendingProjectSwitch));
    /* ⚠ CONTROL for the create case below: a PRE-EXISTING project must keep using
     * the select actuator. Josh verified this half on hardware too — "switching
     * between pre-existing projects is fine" — so routing everything through a
     * relaunch would be a regression, not a safer fix. */
    if (S.pendingProjectRelaunch !== null)
        throw new Error('a pre-existing project should NOT need a relaunch; Move already ' +
                        'has it in its set list');
});

step('Shift+tap on an EMPTY pad asks the mode, then CREATES it and loads it', () => {
    S.projectPadPicker = mkPicker(0);
    S.shiftHeld = true;
    S.pendingProjectSwitch = null;
    cmds.length = 0;
    projectPadPickerTap(2);
    if (cmds.some((c) => c.indexOf('new-at') >= 0)) throw new Error('created without asking the mode');
    projectPadPickerClick();                    /* Move */
    if (!cmds.some((c) => c.indexOf('new-at 2') >= 0))
        throw new Error('no create was issued for the empty pad: ' + JSON.stringify(cmds));
    /* ⭐ THE NORMAL SWITCH, not a relaunch — the INVERSE of what this step
     * asserted until 2026-09-21. Under one library entry per project Move only
     * discovered a new entry at launch, so a project created mid-session had to
     * restart Move to be reachable (Josh, on hardware 2026-08-27: "new project
     * doesn't exist" in Move's overview). Under two fixed slots there is
     * nothing to discover: the new project is just a folder behind the idle
     * slot. And the restart was what broke it — the module came back with no
     * memory of having asked, so every first load of a new project landed on
     * the picker (Josh, on hardware 2026-09-21, three times over). */
    if (S.pendingProjectRelaunch !== null)
        throw new Error('a just-created project RESTARTED Move to load; pendingRelaunch=' +
                        S.pendingProjectRelaunch);
    if (_pendPad() !== 2)
        throw new Error('a just-created project did not take the normal switch; pending=' +
                        _pendPad());
});

step('a create that FAILS reports it and does not load', () => {
    S.projectPadPicker = mkPicker(0);
    S.shiftHeld = true;
    S.pendingProjectSwitch = null;
    S.actionPopupEndTick = -1;
    const realCmd = globalThis.host_system_cmd;
    globalThis.host_system_cmd = (c) => { cmds.push(c); return 1; };   /* creates nothing */
    try {
        projectPadPickerTap(3); projectPadPickerClick();
        if (_pendPad() === 3)
            throw new Error('loaded a project the create never made');
        if (S.actionPopupEndTick < 0)
            throw new Error('a failed create said nothing');
    } finally { globalThis.host_system_cmd = realCmd; }
});

/* Delete and Copy are checked BEFORE Shift, so a held Delete keeps its meaning
 * rather than becoming ambiguous with the new gesture. */
step('a held Delete still wins over Shift', () => {
    S.projectPadPicker = mkPicker(0);
    S.shiftHeld = true;
    S.deleteHeld = true;
    S.pendingProjectSwitch = null;
    projectPadPickerTap(1);
    if (_pendPad() === 1)
        throw new Error('Shift+Delete+tap loaded the project instead of arming the delete');
    S.deleteHeld = false;
});

/* 2026-09-04 (sequence item 6) — Josh, 2026-09-02: "loading a new project
 * should immediately stop transport on current project." The stop must reach
 * the DSP on a tick of its OWN, ahead of the save; the switch follows the save.
 * ⚠ tick() swallows errors, so every assertion here is POSITIVE (a set_param
 * that was SENT), never "nothing happened". */
const sent = [];
globalThis.host_module_set_param = (k, v) => { sent.push(k + '=' + v); };
globalThis.shadow_select_arm = () => {};
globalThis.host_suspend_overtake = () => {};
const { _tickImpl } = await import('../../ui/ui_tick.mjs');
const { BANKS } = await import('../../ui/ui_constants.mjs');
if (!S.bankParams) S.bankParams = Array.from({ length: 8 }, () => Array.from({ length: BANKS.length }, () => new Array(8).fill(0)));
function tickOnce() { sent.length = 0; _tickImpl(); return sent.slice(); }
function settle() {
    S.projectPadPicker = null; S.awaitingProjectSelect = false; S.bootSplashMs = 0;
    S.pendingSuspendSave = false; S.pendingStopBeforeSave = false;
    S.pendingProjectSwitch = null; S.pendingProjectRelaunch = null;
    S.pendingExitAfterSave = false; S.pendingHideAfterSave = false;
    S.ledInitComplete = true; S.exitFarewell = 0;
}

step('control: switching while STOPPED saves on the first tick, no transport write', () => {
    settle();
    S.projectPadPicker = mkPicker(0); S.shiftHeld = true; S.playing = false;
    projectPadPickerTap(1);
    if (_pendPad() !== 1) throw new Error('no switch requested');
    if (S.pendingStopBeforeSave) throw new Error('a stop was queued while stopped');
    const t1 = tickOnce();
    if (t1.indexOf('save=1') < 0) throw new Error('tick 1 did not save: ' + JSON.stringify(t1));
    if (t1.some((s) => s.indexOf('transport=') === 0)) throw new Error('a transport write while stopped: ' + JSON.stringify(t1));
    S.pendingProjectSwitch = null;       /* do not let the rig park itself */
});

step('switching while PLAYING: stop on tick 1 (alone), save on tick 2, switch on tick 3', () => {
    settle();
    S.projectPadPicker = mkPicker(0); S.shiftHeld = true; S.playing = true;
    projectPadPickerTap(1);
    if (_pendPad() !== 1) throw new Error('no switch requested');
    if (!S.pendingStopBeforeSave) throw new Error('the stop was not queued');
    const t1 = tickOnce();
    if (t1.indexOf('transport=stop') < 0) throw new Error('tick 1 did not stop: ' + JSON.stringify(t1));
    if (t1.indexOf('save=1') >= 0) throw new Error('the save shared the stop\'s tick (coalescing): ' + JSON.stringify(t1));
    if (S.playing) throw new Error('the JS mirror still says playing');
    if (_pendPad() !== 1) throw new Error('the switch fired before the save');
    const t2 = tickOnce();
    if (t2.indexOf('save=1') < 0) throw new Error('tick 2 did not save: ' + JSON.stringify(t2));
    if (_pendPad() !== 1) throw new Error('the switch fired with the save');
    tickOnce();
    if (S.pendingProjectSwitch !== null) throw new Error('tick 3 did not fire the switch');
});

/* The RELAUNCH door is now reached only after PROJECT DID NOT OPEN -> Back
 * (forceRelaunchNextLoad). A project created this session no longer takes it:
 * with two fixed slots it loads through the normal switch. */
step('the RELAUNCH door (after a failed open) stops first too', () => {
    settle();
    S.projectPadPicker = mkPicker(0); S.shiftHeld = true; S.playing = true;
    S.forceRelaunchNextLoad = true;
    projectPadPickerTap(1);
    if (S.pendingProjectRelaunch !== 1) throw new Error('no relaunch requested');
    if (!S.pendingStopBeforeSave) throw new Error('the stop was not queued on the relaunch door');
    const t1 = tickOnce();
    if (t1.indexOf('transport=stop') < 0) throw new Error('tick 1 did not stop: ' + JSON.stringify(t1));
    S.forceRelaunchNextLoad = false; S.pendingProjectRelaunch = null;
});

/* A project that runs without Move (mode "native"): the session has to start a
 * different program, or has no Move to press a set pad on. Either way it is the
 * relaunch, never the in-place switch. */
for (const [label, from, to, relaunch] of [
    ['Move to Move switches in place', 'move', 'move', false],
    ['a list with no modes in it switches in place', undefined, undefined, false],
    ['Move to native relaunches', 'move', 'native', true],
    ['native to Move relaunches', 'native', 'move', true],
    ['native to native relaunches', 'native', 'native', true],
]) step(label, () => {
    settle();
    const p = S.projectPadPicker = mkPicker(0); S.shiftHeld = true; S.playing = false;
    p.byIndex[0].mode = from; p.byIndex[1].mode = to;
    S.nativeMode = from === 'native';
    projectPadPickerTap(1);
    if ((from || 'move') !== (to || 'move')) {
        /* the other mode asks first, and nothing has started */
        if (!p.confirmMode || S.pendingProjectRelaunch !== null || S.pendingProjectSwitch !== null) throw new Error('it did not ask');
        projectPadPickerClick();
    } else if (p.confirmMode) throw new Error('it asked within one mode');
    S.nativeMode = false;
    const got = [S.pendingProjectRelaunch, _pendPad()];
    S.pendingProjectRelaunch = null; S.pendingProjectSwitch = null;
    if (relaunch ? (got[0] !== 1 || got[1] === 1) : (got[0] !== null || got[1] !== 1))
        throw new Error('relaunch/switch = ' + JSON.stringify(got));
});
step('the native project already open is not relaunched, only closed over', () => {
    settle();
    const p = S.projectPadPicker = mkPicker(0); S.shiftHeld = true; S.playing = false;
    p.byIndex[0].mode = 'native'; S.nativeMode = true;
    projectPadPickerTap(0);
    S.nativeMode = false;
    if (S.pendingProjectRelaunch !== null || S.pendingProjectSwitch !== null) throw new Error('it asked for a load');
});

step('⭐ opening one of the other mode: No, or Back, leaves everything as it was', () => {
    for (const no of [() => { projectPadPickerRotate(1); projectPadPickerClick(); }, () => projectPadPickerBack()]) {
        settle();
        const p = S.projectPadPicker = mkPicker(0); S.shiftHeld = true; p.byIndex[1].mode = 'native';
        projectPadPickerTap(1); S.shiftHeld = false;
        no();
        if (S.projectPadPicker !== p || p.confirmMode || !p.menu || p.menu.k !== 1) throw new Error('not back on its menu: ' + JSON.stringify([p.confirmMode, p.menu]));
        if (S.pendingProjectRelaunch !== null || S.pendingProjectSwitch !== null) throw new Error('it loaded');
    }
});
step('⭐ one just made in the mode picked loads without asking again', () => {
    settle();
    projectsOnDisk.projects = projectsOnDisk.projects.filter((x) => x.index < 2);
    const p = S.projectPadPicker = mkPicker(0); S.shiftHeld = true; cmds.length = 0;
    const was = globalThis.host_system_cmd;
    globalThis.host_system_cmd = (c) => { const r = was(c); if (/DBX_MODE=native .*new-at/.test(c)) projectsOnDisk.projects[2].mode = 'native'; return r; };
    projectPadPickerTap(2); projectPadPickerRotate(1); projectPadPickerClick();
    globalThis.host_system_cmd = was; S.shiftHeld = false;
    const got = [S.pendingProjectRelaunch, S.pendingProjectSwitch, !!p.confirmMode]; S.pendingProjectRelaunch = null;
    if (got[0] !== 2 || got[1] !== null || got[2]) throw new Error(JSON.stringify(got) + ' ' + JSON.stringify(cmds));
});

if (failed) process.exit(1);
console.log('test_project_shift_load: PASS');
}

main().catch((e) => { bad('unhandled', e); process.exit(1); });
