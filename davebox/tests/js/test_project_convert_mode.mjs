/* tests/js/test_project_convert_mode.mjs — the Project menu's Convert to
 * Native... / Convert to Move... (ui_project_convert), driven from the menu:
 *
 *   - it asks, on screen, and opens on Cancel / No; Cancel and Back do nothing;
 *   - Freeze records EVERY take first, a follower's before the track it
 *     follows, with mutes and Clock Follow lifted and put back; then a
 *     snapshot, then the tracks, then the tag, then the restart;
 *   - Back while recording, a take that fails and a snapshot that fails leave
 *     the tracks and the tag alone;
 *   - Drop keeps the notes and leaves a follower following;
 *   - a tag that does not take restarts nothing.
 */
let failed = 0;
function ok(label) { console.log(`  ok   — ${label}`); }
function bad(label, e) { console.error(`  FAIL — ${label}: ${e && e.stack ? e.stack : e}`); failed = 1; }
function step(label, fn) { try { fn(); ok(label); } catch (e) { bad(label, e); } }
function assert(c, m) { if (!c) throw new Error(m); }

const sets = [];
const DIR = '/data/UserData/daveboxSA/projects/x/dAVEBOx/samples';
const GET = { 'resample_err': '0', save_refused: '0' };
for (let t = 0; t < 8; t++) { GET['t' + t + '_au_dir'] = DIR; for (let c = 0; c < 16; c++) GET['resample_bars_t' + t + '_c' + c] = '1'; }
const FILES = {}, cmds = [];
let TAG = 'move', TAG_STICKS = true, SNAP_FAILS = false, REFUSE = false;
const LIST = () => JSON.stringify({ current: 2, templates: [], projects: [{ uuid: 'proj-a', name: 'Song A', index: 2, color: 0, mode: TAG }] });
let SAMPLING = false;
globalThis.host_preview_play = () => {}; globalThis.host_preview_stop = () => {};
globalThis.host_ui_publish = () => false;   /* the Screen view: nobody watching */
globalThis.host_state_subdir = () => 'dAVEBOx';
globalThis.host_system_cmd = (c) => { cmds.push(String(c)); const m = /set-mode (\d+) (\w+)/.exec(c); if (m && TAG_STICKS) TAG = m[2]; return 0; };
globalThis.host_read_file = (p) => /projects\.json$/.test(p) ? LIST() : /slot_switch\.json$/.test(p) ? '{"ok":true,"slot":0,"slot_uuid":"slot-a"}'
    : FILES[p] !== undefined ? FILES[p] : /-state\.json$/.test(p) ? '{"v":46}' : '';
globalThis.host_file_exists = (p) => FILES[p] !== undefined || /seq8[a-z]*-(ui-)?state\.json$/.test(p);
globalThis.host_ensure_dir = () => true; globalThis.host_remove_dir = () => true;
let swallowed = null;
globalThis.host_write_file = (path, body) => {
    if (String(path).indexOf('jserr') >= 0 && swallowed === null) swallowed = String(body).slice(0, 900);
    if (SNAP_FAILS && /-snap-/.test(path)) return false;
    FILES[path] = String(body);
    return true;
};
globalThis.host_module_set_param = (k, v) => {
    sets.push([String(k), String(v)]);
    const m = /^t(\d)_convert_to_audio$/.exec(k); if (m && !REFUSE) GET['t' + m[1] + '_pad_mode'] = '3';   /* the engine's own answers */
    if (/^t\d_(route|midi_to|channel)$/.test(k)) GET[k] = String(v);
};
globalThis.host_module_get_param = (k) => (GET[k] !== undefined ? GET[k] : '');
globalThis.host_module_get_params = () => '';
globalThis.host_sampler_is_recording = () => SAMPLING;
globalThis.shadow_get_param = (slot, key) => (key === 'active_set_state' ? 'open\n\n0' : key === 'active_set' ? 'proj-a\nSong A' : '');
globalThis.shadow_set_param = () => 1;
globalThis.shadow_save_state_now = () => 1;
globalThis.host_vol_block = () => {}; globalThis.host_edit_cc_block = () => {};
const FB = new Uint8Array(128 * 64);
const _px = (x, y, c) => { x |= 0; y |= 0; if (x >= 0 && x < 128 && y >= 0 && y < 64) FB[y * 128 + x] = c ? 1 : 0; };
globalThis.clear_screen = () => { FB.fill(0); };
globalThis.print = (x, y, str) => { for (let i = 0; i < String(str).length; i++) _px((x | 0) + i * 6, (y | 0) + 3, 1); };
globalThis.fill_rect = (x, y, w, h, c) => { for (let j = 0; j < (h | 0); j++) for (let i = 0; i < (w | 0); i++) _px((x | 0) + i, (y | 0) + j, c); };
globalThis.draw_rect = () => {}; globalThis.stipple_rect = () => {}; globalThis.draw_line = () => {};
globalThis.text_width = (t) => Math.max(0, String(t).length * 6 - 1);
globalThis.set_pixel = _px;
globalThis.move_midi_internal_send = () => true;
globalThis.move_midi_external_send = () => {}; globalThis.set_led = () => {};
globalThis.host_ext_midi_remap_clear = () => {}; globalThis.host_ext_midi_remap_set = () => {};
globalThis.host_ext_midi_remap_enable = () => {};
globalThis.move_midi_inject_to_move = () => {};

async function main() {
await import('../../ui/ui.js');
const { S } = await import('../../ui/ui_state.mjs');
const C = await import('../../ui/ui_constants.mjs');
const HC = await import('/data/UserData/schwung/shared/constants.mjs');
const render = await import('../../ui/ui_render.mjs');
const menu = await import('../../ui/ui_menu.mjs');
const fonts = await import('../../ui/ui_fonts_pp.mjs');
const conv = await import('../../ui/ui_project_convert.mjs');
const os = await import('os');

const fresh = (native) => {
    S.ledInitComplete = true; S.stateLoading = false; S.bootSplashMs = 0; S.awaitingProjectSelect = false;
    S.sessionView = false; S.nativeMode = !!native; TAG = native ? 'native' : 'move';
    TAG_STICKS = true; SNAP_FAILS = false; SAMPLING = false;
    for (let i = 0; i < 8; i++) {
        S.trackRoute[i] = 0; S.trackChannel[i] = 1; S.trackPadMode[i] = 0; S.trackMidiTo[i] = 0;
        S.trackMuted[i] = false; S.trackSoloed[i] = false;
        for (let c = 0; c < 16; c++) S.clipNonEmpty[i][c] = false;
    }
    S.bankParams = Array.from({ length: 8 }, () => Array.from({ length: C.BANKS.length }, () => new Array(8).fill(0)));
    Object.assign(S, { tickCount: 1000, pendingDspSync: 0, pendingSetLoad: false, playing: false, activeTrack: 6, activeBank: 0,
        currentSetUuid: 'proj-a', currentSetName: 'Song A', bpmMirror: 120, clockFollowOn: false, resampleState: 0,
        projectConvert: null, resampleTake: null, auConvert: null, auApply: null, pendingTrackConvert: null, menuAsk: null,
        pendingProjectRelaunch: null, switchLoading: null, pendingSnapshotCopy: null, pendingSuspendSave: false,
        forceRelaunchNextLoad: false, menuInfoLines: [], actionPopupLines: [] });
    S.song.sr = [];
    S.pendingDefaultSetParams.length = 0; S.flatPending.length = 0; S.auPicks.length = 0;
    sets.length = 0; cmds.length = 0; for (const k of Object.keys(FILES)) delete FILES[k];
    globalThis.__stubStdWritten = {}; for (let t = 0; t < 8; t++) Object.assign(GET, { ['t' + t + '_pad_mode']: '0', ['t' + t + '_route']: 'schwung', ['t' + t + '_midi_to']: '0', ['t' + t + '_channel']: '1' });
};
/* Move 1 on track 1 (notes in A), Move 2 on track 2 (none), track 3 follows track 1 (notes in B) */
const withMove = () => {
    fresh(false);
    S.trackRoute[0] = 1; S.trackChannel[0] = 1; S.trackRoute[1] = 1; S.trackChannel[1] = 2;
    S.trackRoute[2] = 2; S.trackMidiTo[2] = 1;
    S.clipNonEmpty[0][0] = true; S.clipNonEmpty[2][1] = true;
    Object.assign(GET, { t0_route: 'move', t1_route: 'move', t2_route: 'external', t0_channel: '1', t1_channel: '2', t2_midi_to: '1' });
};
const cc = (d1, d2) => globalThis.onMidiMessageInternal(new Uint8Array([0xB0, d1, d2]));
const ticks = (n) => { for (let i = 0; i < n; i++) { S.tickCount++; globalThis.tick(); }
    assert(swallowed === null, 'the tick threw: ' + swallowed); };
const click = () => { cc(3, 127); cc(3, 0); };
const jog = (d) => cc(14, d > 0 ? d : 128 + d);
const back = () => { cc(HC.MoveBack, 127); cc(HC.MoveBack, 0); };
const screen = () => { const t = []; fonts.setKitTextTrace((x) => t.push(x)); try { render.drawUI(); } finally { fonts.setKitTextTrace(null); } return t.join(' | '); };
const openRow = (label) => {
    menu.openGlobalMenu();
    const i = S.globalMenuItems.findIndex((x) => x.label === label);
    assert(i >= 0, 'no row ' + label);
    S.globalMenuState.selectedIndex = i;
    click();
};
const vals = (k) => sets.filter((x) => x[0] === k).map((x) => x[1]);
const at = (k) => sets.findIndex((x) => x[0] === k);
const setMode = () => cmds.filter((c) => /set-mode/.test(c));
/* The engine's half of a take: it runs, and the file is there. */
const take = () => {
    let n = 0;
    while (!(S.auConvert && S.auConvert.phase === 'run' && !S.pendingDefaultSetParams.length)) { ticks(1); assert(++n < 60, 'no take: ' + JSON.stringify(S.projectConvert)); }
    const p = S.auConvert.list[S.auConvert.i].path;
    S.resampleState = 3; ticks(1);
    globalThis.__stubStdWritten[p] = 'take';
    S.resampleState = 4; ticks(2); S.resampleState = 0;
    return p;
};
const untouched = (why) => {
    assert(S.trackRoute[0] === 1 && S.trackPadMode[0] === 0 && S.trackPadMode[2] === 0 && S.trackRoute[2] === 2, why + ': a track changed');
    assert(!sets.some((x) => /_convert_to_audio$/.test(x[0])), why + ': a track converted');
    assert(!setMode().length && TAG === 'move' && S.pendingProjectRelaunch === null, why + ': the mode changed');
    assert(!S.projectConvert && !S.resampleTake, why + ': still held');
};

step('⭐⭐ it asks, on screen, naming the tracks Move plays; opens on Cancel; Cancel and Back do nothing', () => {
    withMove(); openRow('Convert to Native...');
    const s = screen();
    assert(/CONVERT TO NATIVE/.test(s) && /TRACKS 1 3/.test(s) && !/TRACKS 1 2/.test(s), 'on screen: ' + s);
    assert(S.menuAskSel === 2, 'opens on ' + S.menuAskSel);
    jog(1); assert(S.menuAskSel === 2, 'the row wrapped');
    click(); ticks(5); untouched('Cancel');
    openRow('Convert to Native...'); back(); ticks(5);
    assert(!S.menuAsk && S.globalMenuOpen, 'Back did not close just the question'); untouched('Back');
});

step('⭐⭐⭐ Freeze: every take, then the snapshot, the tracks, the tag, the restart', () => {
    withMove(); S.trackMuted[0] = true; S.trackSoloed[4] = true; S.clockFollowOn = true;
    S.trackMacros[0] = new Array(8).fill(null);
    S.trackMacros[0][0] = { v: 0, legs: [{ kind: 'chain', comp: 'move_fx:1:fx1', key: 'mix', lo: 0, hi: 1 }] };
    S.trackMacros[0][1] = { v: 0, legs: [{ kind: 'level', key: 'volume', lo: 0, hi: 1 }] };
    openRow('Convert to Native...'); jog(-1); jog(-1); assert(S.menuAskSel === 0, 'not on Freeze'); click();
    assert(!S.globalMenuOpen && S.resampleTake, 'the menu is still up, or the surface is free');
    take();
    assert(vals('mute_all_clear').length === 1 && vals('clock_follow_on')[0] === '0', 'mutes / follow not lifted');
    assert(at('mute_all_clear') < at('resample_clip') && at('clock_follow_on') < at('resample_clip'), 'lifted after the take');
    assert(!sets.some((x) => /_convert_to_audio$/.test(x[0])), 'converted before every take was in');
    take();
    assert(vals('resample_clip').map((v) => v.split(' ').slice(0, 2).join(' ')).join() === '2 1,0 0', 'takes: ' + vals('resample_clip'));
    let n = 0; while (S.projectConvert && n++ < 200) ticks(1);
    assert(n < 200, 'stuck: ' + JSON.stringify(S.projectConvert));
    assert(vals('t0_mute').includes('1') && vals('t4_solo').includes('1') && vals('clock_follow_on').slice(-1)[0] === '1', 'mutes / follow not put back');
    const snap = Object.keys(FILES).filter((p) => /-snap-\d+-state\.json$/.test(p));
    assert(snap.length === 1 && /Move/.test(FILES[Object.keys(FILES).find((p) => /snap-index/.test(p))]), 'no snapshot: ' + Object.keys(FILES));
    assert(at('t0_mute') < at('save') && at('save') < at('t2_convert_to_audio'), 'the snapshot is not of the project as it was');
    assert(Object.keys(globalThis.__stubStdWritten).length === 2, 'a take the clips need was removed');
    assert(!S.trackMacros[0][0] && S.trackMacros[0][1], 'the macro on a Move effect stayed, or another went');
    assert(at('t2_convert_to_audio') >= 0 && at('t2_convert_to_audio') < at('t0_convert_to_audio'), 'the follower did not go first');
    assert(S.trackPadMode[0] === 3 && S.trackPadMode[2] === 3, 'not Audio: ' + S.trackPadMode);
    assert([0, 1, 2].every((t) => S.trackRoute[t] === 0), 'still routed: ' + S.trackRoute);
    assert(setMode().length === 1 && / 2 native$/.test(setMode()[0]) && TAG === 'native', 'the tag: ' + setMode());
    ticks(4);
    assert(cmds.some((c) => /project-cmd\.sh switch 2$/.test(c)), 'no restart: ' + cmds.join(' ; '));
    assert(cmds.findIndex((c) => /set-mode/.test(c)) < cmds.findIndex((c) => /switch 2$/.test(c)), 'restarted before the tag');
});

step('⭐⭐ Back while it records: the takes go, everything else is as it was', () => {
    withMove(); S.trackMuted[0] = true;
    openRow('Convert to Native...'); jog(-1); jog(-1); click();
    const p = take();
    let n = 0; while (!(S.auConvert && S.auConvert.phase === 'run') && n++ < 60) ticks(1);
    S.resampleState = 3; ticks(1); back(); ticks(2); S.resampleState = 5; ticks(3); S.resampleState = 0; ticks(5);
    untouched('Back'); assert(S.trackMuted[0] && vals('t0_mute').includes('1'), 'the mute did not come back');
    assert(S.actionPopupLines.join(' ').includes('NOT CONVERTED'), 'said: ' + S.actionPopupLines);
    assert(!(p in globalThis.__stubStdWritten), 'the first take is still there');
});

step('⭐ Back BETWEEN two tracks\' takes cancels too', () => {
    withMove(); openRow('Convert to Native...'); jog(-1); jog(-1); click(); take();
    back(); S.resampleState = 0; ticks(20); untouched('Back between');
});

step('⭐ a take that fails, and a snapshot that fails, change nothing', () => {
    withMove(); openRow('Convert to Native...'); jog(-1); jog(-1); click();
    let n = 0; while (!(S.auConvert && S.auConvert.phase === 'run') && n++ < 60) ticks(1);
    S.resampleState = 6; ticks(2); S.resampleState = 0; ticks(5); untouched('a failed take');
    withMove(); SNAP_FAILS = true; openRow('Convert to Native...'); jog(-1); click(); ticks(30); untouched('a failed snapshot');
});

step('⭐⭐⭐ the snapshot waits for the engine to finish the save; a refused save is no snapshot', () => {
    const snaps = () => Object.keys(FILES).filter((p) => /-snap-\d+-state\.json$/.test(p)).length;
    withMove(); GET.save_refused = null; openRow('Convert to Native...'); jog(-1); click(); ticks(20);
    assert(vals('save').length === 1 && !snaps() && S.pendingSnapshotCopy, 'copied before the save was over');
    assert(S.trackRoute[0] === 1, 'a track changed before there was a snapshot');
    GET.save_refused = '0'; ticks(2); assert(snaps() === 1, 'no snapshot once it was over');
    let n = 0; while (S.projectConvert && n++ < 100) ticks(1);
    withMove(); GET.save_refused = '1'; openRow('Convert to Native...'); jog(-1); click(); ticks(30);
    GET.save_refused = '0'; assert(!snaps(), 'a snapshot of the save before'); untouched('a refused save');
});

step('⭐⭐ another project opening under it ends it: no snapshot, no track, no tag', () => {
    for (const now of ['proj-b', '']) {
        withMove(); GET.save_refused = null; openRow('Convert to Native...'); jog(-1); click(); ticks(5);
        assert(S.projectConvert, 'not converting');
        const was = S.currentSetUuid; S.currentSetUuid = now; S.pendingSnapshotCopy = null; ticks(5);
        const left = S.projectConvert; S.currentSetUuid = was; GET.save_refused = '0'; ticks(20);
        assert(left === null && !S.projectConvert, 'still converting under ' + JSON.stringify(now));
        assert(S.trackRoute[0] === 1 && TAG === 'move' && !setMode().length, 'it changed the project');
    }
});

step('⭐⭐ a track the engine will not convert: it stops there, still a Move project, and says where the original is', () => {
    withMove(); REFUSE = true; openRow('Convert to Native...'); jog(-1); jog(-1); click(); take(); take();
    let n = 0; while (S.projectConvert && n++ < 200) ticks(1);
    REFUSE = false;
    const said = S.actionPopupLines.join(' ');
    assert(/NOT CONVERTED/.test(said) && /Track 3/.test(said) && /Load state/.test(said), 'said: ' + said);
    assert(TAG === 'move' && !setMode().length && S.pendingProjectRelaunch === null, 'the mode changed');
    assert(S.trackRoute[0] === 1 && S.trackPadMode[0] === 0, 'it went on to the next track: ' + S.trackRoute + ' | ' + S.trackPadMode + ' | ' + sets.filter((x) => /^t0_(route|conv|chan)/.test(x[0])).join(';'));
    assert(Object.keys(globalThis.__stubStdWritten).length === 2, 'takes a clip may hold were removed');
    assert(!S.resampleTake, 'the surface is still held');
});

step('⭐⭐ Drop: Schwung with nothing loaded, the notes kept, a follower left following', () => {
    withMove(); openRow('Convert to Native...'); jog(-1); assert(S.menuAskSel === 1); click();
    let n = 0; while (S.projectConvert && n++ < 100) ticks(1);
    assert(S.trackRoute[0] === 0 && S.trackRoute[1] === 0 && S.trackRoute[2] === 2 && S.trackMidiTo[2] === 1, 'routes: ' + S.trackRoute);
    assert(!sets.some((x) => /_convert_to_audio$|_hard_reset$|_clear$/.test(x[0])) && !vals('resample_clip').length, 'the notes were touched');
    assert(S.trackPadMode[0] === 0 && TAG === 'native', 'type ' + S.trackPadMode[0] + ', tag ' + TAG);
});

step('song regions with clips of their own are named before a Freeze', () => {
    withMove(); S.song.sr = [{ id: 1, start: 0, len: 16, flags: 1, tracks: 1, slot: new Array(8).fill(-1), color: 0 }];
    openRow('Convert to Native...'); jog(-1); jog(-1); click();
    assert(/SONG REGIONS/.test(screen()) && !S.projectConvert && S.menuAskSel === 1, 'not asked: ' + screen());
    click(); ticks(3); untouched('No');
});

step('no notes on Move: one Yes / No, no takes', () => {
    withMove(); S.clipNonEmpty[0][0] = false; S.clipNonEmpty[2][1] = false;
    openRow('Convert to Native...');
    assert(!S.menuAsk.buttons && S.menuAskSel === 1 && /TRACKS 1 2/.test(screen()), screen());
    jog(1); click(); let n = 0; while (S.projectConvert && n++ < 100) ticks(1);
    assert(TAG === 'native' && S.trackRoute[0] === 0 && S.trackRoute[1] === 0, 'not converted');
});

step('⭐ To Move: asks, then only the tag and the restart', () => {
    fresh(true); S.clipNonEmpty[0][0] = true;
    openRow('Convert to Move...'); assert(S.menuAskSel === 1 && /CONVERT TO MOVE/.test(screen()), screen());
    jog(1); click(); ticks(6);
    assert(TAG === 'move' && cmds.some((c) => /switch 2$/.test(c)), 'not restarted: ' + cmds.join(' ; '));
    assert(S.trackRoute.every((r) => r === 0) && !vals('resample_clip').length, 'a track changed');
});

step('⭐ a tag that does not take restarts nothing, and says so', () => {
    fresh(true); TAG_STICKS = false; openRow('Convert to Move...'); jog(1); click(); ticks(6);
    assert(!cmds.some((c) => /project-cmd\.sh switch /.test(c)) && S.actionPopupLines.join(' ').includes('NOT CONVERTED'), cmds.join(' ; '));
    assert(!S.projectConvert && !S.resampleTake && !S.forceRelaunchNextLoad, 'still held');
});

step('refused while it plays', () => {
    withMove(); S.playing = true; conv.requestProjectConvert();
    assert(!S.menuAsk && S.menuInfoLines.length, 'asked while playing'); S.playing = false;
});

console.log(failed ? 'FAIL: test_project_convert_mode' : 'PASS: test_project_convert_mode');
process.exit(failed);
}
main();
