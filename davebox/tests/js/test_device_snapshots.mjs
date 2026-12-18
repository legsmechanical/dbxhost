
import './_bulk_get_stub.mjs';   /* the bulk read, derived from this test's single-read stub *//* tests/js/test_device_snapshots.mjs — DEVICE-WIDE SNAPSHOTS (item 18b)
 * that a track's session-view level knob reaches whichever mixer position that
 * track occupies: a Schwung chain slot OR a Move FX bus.
 *
 * The bug (Josh, on hardware, 2026-08-13): "in session mode, the knobs don't
 * control move bus level." `_sessionKnobVolume` bailed unless the track was
 * Schwung-routed, and tracks 1-4 are Move-routed by DEFAULT — so half the
 * session view had no level control at all, silently. That predates the unified
 * slot model, where a Move bus is a mixer position exactly like a chain slot.
 *
 * A grep pin can only prove the gate is spelled a certain way. This drives
 * `globalThis.onMidiMessageInternal` — the entry point the host calls — and
 * then the tick that owns the engine writes, and watches which param key the
 * turn actually lands on.
 */

import * as os from 'os';

let failed = 0;
function ok(label) { console.log(`  ok   — ${label}`); }
function bad(label, e) { console.error(`  FAIL — ${label}: ${e && e.stack ? e.stack : e}`); failed = 1; }

/* Every shadow param read/write the modules make, in order. The whole point of
 * the test is WHICH KEY a turn reaches, so this is the observable. */
const reads = [], writes = [];
const PARAM_VALUES = {
    'move_fx:2:volume': '0.750',        /* track 1 plays Move 2 */
    'slot:volume': '1.000',
};

globalThis.host_system_cmd = () => 0;
globalThis.host_ui_publish = () => false;   /* the Screen view: nobody watching */
globalThis.host_read_file = () => '';
globalThis.host_file_exists = () => false;
globalThis.host_write_file = () => true;
globalThis.host_ensure_dir = () => true;
globalThis.host_state_subdir = () => 'dAVEBOx';   /* dbx_state_subdir.h's answer */
globalThis.host_remove_dir = () => true;
globalThis.host_module_set_param = (k, v) => { writes.push(k + '=' + v); };
globalThis.host_module_set_params = () => true;   /* the strip's turn reaches the automation owner (2026-09-04) */
globalThis.host_module_get_param = () => '';
globalThis.shadow_get_param = (slot, key) => {
    reads.push(key);
    if (PARAM_VALUES[slot + ':' + key] !== undefined) return PARAM_VALUES[slot + ':' + key];   /* per-slot override */
    return PARAM_VALUES[key] !== undefined ? PARAM_VALUES[key] : '';
};
globalThis.shadow_set_param = (slot, key, val) => { writes.push(key + '=' + val); };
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
globalThis.host_register_primary = () => true;   /* returning nothing reads as a FAILED registration */
globalThis.host_open_service = () => {};
globalThis.host_close_service = () => {};
globalThis.host_ext_midi_remap_clear = () => {};
globalThis.host_ext_midi_remap_set = () => {};
globalThis.host_ext_midi_remap_enable = () => {};

/* Item 18 (Josh, 2026-09-05): hold CAPTURE in session view → the 16 steps are
 * device snapshots: tap recalls, hold saves, Delete+step clears. The host half
 * (host_snapshot_take/recall/status) is stubbed here and its calls recorded. */
const snapCalls = [];
const files = {};
let recallPending = false;
globalThis.host_snapshot_take   = (dir, slot) => { snapCalls.push(['take', dir, slot]); return JSON.stringify({ ok: true, skipped: 0, positions: 12 }); };
/* The 3rd arg is the Undo before-image dir: the host takes it INSIDE the
 * recall, scoped to the positions the plan will write (2026-09-06), and
 * reports back whether it landed. The stub models both — a recall asked for a
 * before-image records the take, so a test can still see one happen. */
globalThis.host_snapshot_recall = (dir, slot, undoDir) => {
    /* The before-image is taken INSIDE the recall and strictly before any
     * write — record it in that order, so the ordering assertion below still
     * pins the real sequence of effects rather than the stub's convenience. */
    if (undoDir) snapCalls.push(['take', undoDir, slot]);
    snapCalls.push(['recall', dir, slot]);
    recallPending = true;
    return JSON.stringify({ ok: true, pending: true, undoOk: !!undoDir && !undoTakeFails, moved: recallMoved });
};
/* Insert FX the host MOVED back into the saved order during the recall. */
let recallMoved = [];
let statusSkipped = 1, statusAdded = 0;
let undoTakeFails = false;   /* the host could not write the before-image */
globalThis.host_snapshot_status = () => JSON.stringify({ pending: recallPending, skipped: statusSkipped, added: statusAdded, addedList: statusAdded ? ['master_fx:fx1'] : [] });
/* ⚠ A STAT, like the device's js_host_file_exists: an EMPTY file exists. The
 * old stub read `files[p] !== ''` and hid for a week that a cleared slot's
 * empty davebox.json still counted as a snapshot on the next open. */
globalThis.host_file_exists = (p) => Object.prototype.hasOwnProperty.call(files, p);
/* The clear goes through host_system_cmd('rm -rf <dir>') — host_remove_dir is
 * fenced away from Sets on the device. The stub removes everything under the
 * path; any other command is the old no-op. */
const removedDirs = [];
globalThis.host_system_cmd = (cmd) => {
    const m = /^rm -rf (\S+)$/.exec(String(cmd));
    if (!m) return 0;
    removedDirs.push(m[1]);
    for (const k of Object.keys(files)) if (k.indexOf(m[1] + '/') === 0) delete files[k];
    return 0;
};
globalThis.host_remove_dir = () => false;                 /* as on the device, for a Sets path */
globalThis.host_write_file = (p, c) => { files[p] = c; writes.push('FILE ' + p); return true; };
globalThis.host_read_file = (p) => (files[p] !== undefined ? files[p] : '');
globalThis.host_ensure_dir = () => true;
globalThis.host_state_subdir = () => 'dAVEBOx';   /* dbx_state_subdir.h's answer */
const leds = {};
globalThis.set_led = (n, c) => { leds[n] = c; };
globalThis.move_midi_internal_send = (a) => { if ((a[1] & 0xF0) === 0x90) leds[a[2]] = a[3]; };

async function main() {
await import('../../ui/ui.js');
const { S } = await import('../../ui/ui_state.mjs');
const C = await import('../../ui/ui_constants.mjs');
const tickmod = await import('../../ui/ui_tick.mjs');
const D = await import('../../ui/ui_devsnap.mjs');
const P = await import('../../ui/ui_persistence.mjs');
const scene = await import('../../ui/ui_scene.mjs');
const E = await import('../../ui/ui_editops.mjs');
globalThis.__renderForTest = await import('../../ui/ui_render.mjs');
const { White, DarkGrey2: DarkGrey, Cyan } = await import('/data/UserData/schwung/shared/constants.mjs');

function ticks(n) { for (let i = 0; i < n; i++) tickmod._tickImpl(); }
/* The test clock FOLLOWS TICKS (S.clockFollowTicks): time moves by bumping
 * S.tickCount, and every duration the code reads through nowMs() follows. */
function advance(ms) { S.tickCount += Math.max(1, Math.round(ms / 10.6)); ticks(2); }
const cc = (d1, d2) => globalThis.onMidiMessageInternal(new Uint8Array([0xB0, d1, d2]));
const note = (n, v) => globalThis.onMidiMessageInternal(new Uint8Array([v ? 0x90 : 0x80, n, v]));
const capture = (down) => cc(52, down ? 127 : 0);      /* MoveCapture = 52 */
const del = (down) => cc(119, down ? 127 : 0);          /* MoveDelete = 119 */
const step = (i, down) => note(16 + i, down ? 127 : 0);   /* the step buttons are NOTES 16-31 */
/* ── THE STEP-SLOT GRAMMAR (Josh, 2026-09-06) ────────────────────────────────
 * plain press = RECALL (on the PRESS, not the release), Shift+press = SAVE,
 * Delete+press = CLEAR. It replaced tap/hold because a tap/hold decision
 * cannot commit on the press, so a recall could only fire on the RELEASE and
 * the work started after the finger left: "recall on note on is a must."
 * These two helpers are the gesture, so a future change to it edits one place. */
const snapRecall = (i) => { step(i, true); advance(20); step(i, false); advance(20); };
const snapSave   = (i) => { cc(49, 127); step(i, true); advance(20); step(i, false); cc(49, 0); advance(20); };
function step_(label, fn) { try { fn(); ok(label); } catch (e) { bad(label, e); } }

step_('setup: session view, a project, three kinds of track', () => {
    globalThis.init();
    S.awaitingProjectSelect = false; S.ledInitComplete = true; S.sessionView = true; S.activeTrack = 0;
    S.currentSetUuid = 'aaaa-bbbb'; S.clockFollowTicks = true;
    S.trackRoute[0] = 0; S.trackRoute[1] = 1; S.trackChannel[1] = 0; S.trackRoute[2] = 2;
    S.trackRoute[3] = 0; PARAM_VALUES['synth:module'] = 'nusaw'; PARAM_VALUES['3:synth:module'] = '';   /* track 4: a Schwung track with NO synth */
    PARAM_VALUES['slot:volume'] = '0.8'; PARAM_VALUES['slot:pan'] = '0.5'; PARAM_VALUES['slot:send_a'] = '0.1'; PARAM_VALUES['slot:send_b'] = '0';
    ticks(4);
    if (D.devSnapOpen()) throw new Error('layer open at rest');
});

step_('a Capture + row within the hold keeps its meaning — the layer does NOT open', () => {
    capture(true); advance(100);
    cc(40, 127); cc(40, 0);                              /* Capture + a track/row button = scene capture */
    if (!S.captureUsedAsModifier) throw new Error('control: Capture+row did not mark Capture used');
    advance(600);
    if (D.devSnapOpen()) throw new Error('the layer opened over a Capture+row gesture');
    capture(false); advance(20);
});

step_('⭑ holding Capture past the threshold OPENS the layer, and the release runs no tap action', () => {
    S.capturePending = 0;
    capture(true); advance(200);
    if (D.devSnapOpen()) throw new Error('opened too early (200 ms)');
    advance(300);
    if (!D.devSnapOpen()) throw new Error('the layer did not open after ' + D.DEVSNAP_HOLD_MS + ' ms');
    if (!S.captureUsedAsModifier) throw new Error('Capture not marked used — the release would run the tap');
    const h = JSON.stringify(D.devSnapHints());
    /* The footer is the layer's ONLY affordance, so it has to name the gesture
     * that actually saves. HOLD stopped saving on 2026-09-06 (Shift does). */
    if (h !== JSON.stringify([['STEP', 'RECALL'], ['SHFT', 'STORE']])) throw new Error('footer (Josh, 2026-09-06: Step:recall · Shift:store): ' + h);
    /* No entry flash (Josh, 2026-09-05): the SNAPSHOTS row + footer name the mode. */
    if (S.actionPopupEndTick >= 0 && S.actionPopupLines.some((l) => /SNAPSHOTS/.test(String(l))))
        throw new Error('the entry popup is back: ' + JSON.stringify(S.actionPopupLines));
});

step_('⭑ SHIFT+step = SAVE: the host takes into the slot dir and davebox writes its json (mixer, every kind of track)', () => {
    snapCalls.length = 0; writes.length = 0;
    S.trackMuted[1] = true; S.trackSoloed[3] = true;           /* mutes are NOT carried (Josh, 09-05 late) */
    PARAM_VALUES['synth:chain_params'] = JSON.stringify([{ key: 'cutoff', min: 0, max: 1 }, { key: 'reso', min: 0, max: 1 }]);
    PARAM_VALUES['synth:cutoff'] = '0.42'; PARAM_VALUES['synth:reso'] = '0.7';
    S.trackPadMode[0] = 0; S.bankParams[0][1][0] = 2;           /* track 1 MELODIC, NOTE FX Oct = +2 (a sequencer setting) */
    PARAM_VALUES['send_fx:a:return_level'] = '0.4'; PARAM_VALUES['send_fx:b:return_level'] = '';
    snapSave(2);
    const take = snapCalls.find(c => c[0] === 'take');
    if (!take) throw new Error('host_snapshot_take not called: ' + JSON.stringify(snapCalls));
    if (take[1] !== P.deviceSnapDir('aaaa-bbbb', 2)) throw new Error('wrong dir ' + take[1]);
    const json = JSON.parse(files[take[1] + '/davebox.json']);
    if (!json || !Array.isArray(json.mixer)) throw new Error('no davebox.json mixer');
    /* each Send's Return; one that did not answer is left out */
    if (JSON.stringify(json.ret) !== '{"send_fx:a":0.4}') throw new Error('Returns not captured: ' + JSON.stringify(json.ret));
    const t0 = json.mixer[0], t2 = json.mixer[2];
    if (t0.route !== 0 || t0.volume !== 0.8 || t0.send_a !== 0.1) throw new Error('Schwung track levels not captured: ' + JSON.stringify(t0));
    if (t2.route !== 2 || typeof t2.cc7 !== 'number') throw new Error('MIDI track cc7 not captured: ' + JSON.stringify(t2));
    if (json.mutes) throw new Error('mutes are in the snapshot — ruled OUT (Josh, 2026-09-05 late)');
    /* THE PARAM LIST (Josh: "any automatable param"): every loaded module's chain_params values, by slot and component… */
    const p0 = json.params && json.params[0] && json.params[0].synth;
    if (!p0 || p0.module !== 'nusaw' || p0.values.cutoff !== '0.42' || p0.values.reso !== '0.7') throw new Error('module params not captured: ' + JSON.stringify(json.params && json.params[0]));
    if (json.params[3] && json.params[3].synth) throw new Error('an EMPTY slot captured params');
    /* …and the sequencer's bank-knob settings per track. */
    if (!json.seq || json.seq[0].noteFX_octave !== 2) throw new Error('sequencer settings not captured: ' + JSON.stringify(json.seq && json.seq[0]));
    if (!D.devSnapState().slots[2]) throw new Error('slot 2 not marked filled');
});

step_('⭑ LEDs: the saved slot is WHITE (last), empties DIM', () => {
    scene.updateSceneMapLEDs();
    if (leds[18] !== White) throw new Error('slot 2 led ' + leds[18] + ' expected White ' + White);
    if (leds[16] !== DarkGrey) throw new Error('empty slot led ' + leds[16]);
});

step_('⭑ a bare PRESS on a filled step = RECALL (fires on the press): the host recalls that dir; davebox applies its mixer once the host says done', () => {
    snapCalls.length = 0; writes.length = 0;
    S.trackRoute[0] = 0;
    S.trackMuted[1] = false; S.trackSoloed[3] = false;         /* changed since the save — and must STAY so */
    S.bankParams[0][1][0] = 0;                                  /* the Oct setting moved since the save */
    snapRecall(2);
    const rc = snapCalls.find(c => c[0] === 'recall');
    if (!rc || rc[1] !== P.deviceSnapDir('aaaa-bbbb', 2)) throw new Error('host_snapshot_recall not called with the slot dir: ' + JSON.stringify(snapCalls));
    if (D.devSnapState().recalling !== 2) throw new Error('not recalling while the host is pending');
    if (writes.some(w => w.indexOf('slot:volume') >= 0)) throw new Error('mixer applied BEFORE the host finished');
    recallPending = false; advance(30);
    if (D.devSnapState().recalling !== -1) throw new Error('recall did not finish when the host said done');
    if (!writes.some(w => w.indexOf('slot:volume=0.800') >= 0)) throw new Error('Schwung level not re-applied: ' + JSON.stringify(writes.slice(0, 12)));
    if (!writes.includes('send_fx:a:return_level=0.400') || writes.some(w => w.startsWith('send_fx:b:return_level'))) throw new Error('the Returns: ' + JSON.stringify(writes.filter(w => /return/.test(w))));
    /* mutes are NOT touched by a recall (Josh, 2026-09-05 late) */
    if (writes.some(w => /_mute=|_solo=/.test(w)) || S.trackMuted[1] || S.trackSoloed[3]) throw new Error('a recall touched mutes: ' + JSON.stringify(writes.filter(w => /_mute=|_solo=/.test(w))));
    /* the sequencer setting comes back through the bank knob's own path */
    if (S.bankParams[0][1][0] !== 2) throw new Error('sequencer Oct setting not restored: ' + S.bankParams[0][1][0]);
    const lines = S.actionPopupLines.map(String);
    if (lines[0] !== 'SNAPSHOT 3' || lines[1] !== 'RESTORED' || lines[2] !== '1 skipped') throw new Error('RESTORED card: ' + JSON.stringify(lines));
    if (S.actionPopupEndTick < S.clockMs + D.DEVSNAP_CARD_MS - 50) throw new Error('the RESTORED card is a glance, not a card');
});

step_('⭑ a recall WARNS: fx added since the save are bypassed (the host count); a track that gained a synth is NOT muted (reverted, Josh 2026-09-05)', () => {
    statusSkipped = 0; statusAdded = 2;
    PARAM_VALUES['3:synth:module'] = 'braids';                 /* a synth landed on track 4 after the save */
    S.trackMuted[3] = false; writes.length = 0;
    snapRecall(2);
    recallPending = false; advance(30);
    if (writes.includes('t3_mute=1') || S.trackMuted[3]) throw new Error('track 4 was muted — that behaviour was reverted');
    const lines = S.actionPopupLines.map(String);
    if (JSON.stringify(lines) !== JSON.stringify(['SNAPSHOT 3', 'RESTORED', '2 new FX bypassed'])) throw new Error('warning card: ' + JSON.stringify(lines));
    if (S.actionPopupEndTick < S.clockMs + D.DEVSNAP_WARN_MS - 50) throw new Error('a warning must hold longer than a plain card');
    statusAdded = 0; PARAM_VALUES['3:synth:module'] = '';
});

step_('⭑ a recall is an UNDO unit: the live state was taken into the hidden before-dir first; Undo recalls it, Redo re-applies the slot (Josh, 2026-09-05)', () => {
    statusSkipped = 0; statusAdded = 0; snapCalls.length = 0; recallPending = false;
    S.undoAvailable = false; S.undoSnapshot = null; S.redoSnapshot = null;
    snapRecall(2);
    recallPending = false; advance(30);
    const undoDir = P.deviceSnapUndoDir('aaaa-bbbb');
    const take = snapCalls.findIndex(c => c[0] === 'take' && c[1] === undoDir);
    const rc = snapCalls.findIndex(c => c[0] === 'recall' && c[1] === P.deviceSnapDir('aaaa-bbbb', 2));
    if (take < 0 || rc < 0 || take > rc) throw new Error('the before-take did not precede the recall: ' + JSON.stringify(snapCalls));
    if (!S.undoAvailable || !S.undoSnapshot || S.undoSnapshot.n !== 2) throw new Error('recall did not register as an undo unit: ' + JSON.stringify(S.undoSnapshot));
    /* Undo: the before-dir comes back; no DSP undo is sent */
    snapCalls.length = 0; writes.length = 0;
    cc(56, 127); advance(20); recallPending = false; advance(30);   /* MoveUndo = 56 */
    if (!snapCalls.some(c => c[0] === 'recall' && c[1] === undoDir)) throw new Error('Undo did not recall the before-dir: ' + JSON.stringify(snapCalls));
    if (writes.includes('undo_restore=1')) throw new Error('Undo sent the DSP undo as well');
    if (S.undoAvailable || !S.redoAvailable || !S.redoSnapshot) throw new Error('undo/redo state after Undo: ' + S.undoAvailable + '/' + S.redoAvailable);
    /* Redo: the slot again */
    snapCalls.length = 0;
    cc(49, 127); cc(56, 127); cc(49, 0); advance(20); recallPending = false; advance(30);   /* Shift+Undo */
    if (!snapCalls.some(c => c[0] === 'recall' && c[1] === P.deviceSnapDir('aaaa-bbbb', 2))) throw new Error('Redo did not re-apply the slot: ' + JSON.stringify(snapCalls));
    if (!S.undoAvailable || S.redoAvailable) throw new Error('state after Redo');
    /* A DSP edit on top forgets the snapshot undo */
    E.noteUndoUnit();
    if (S.undoSnapshot) throw new Error('a DSP undo unit did not forget the snapshot undo');
});

/* A before-image that did not land must leave NO undo unit. The recall still
 * happens — a failed before-take never blocked it — but offering Undo when
 * there is nothing to go back to would restore whatever the undo dir last
 * held, which is a DIFFERENT project's state. The host reports `undoOk` for
 * exactly this; before it existed the davebox side inferred success from its
 * own take call, which no longer happens here. */
step_('⭑ a before-image that FAILED leaves no undo unit — the recall still runs', () => {
    statusSkipped = 0; statusAdded = 0; snapCalls.length = 0; recallPending = false;
    S.undoAvailable = false; S.undoSnapshot = null; S.redoSnapshot = null;
    undoTakeFails = true;
    snapRecall(2);
    recallPending = false; advance(30);
    undoTakeFails = false;
    if (!snapCalls.some(c => c[0] === 'recall' && c[1] === P.deviceSnapDir('aaaa-bbbb', 2)))
        throw new Error('the recall itself must still happen: ' + JSON.stringify(snapCalls));
    if (S.undoAvailable || S.undoSnapshot)
        throw new Error('a failed before-image still registered an undo unit: ' + JSON.stringify(S.undoSnapshot));
});

step_('⚠ RESTORED with NOTHING skipped: two lines, never the word "undefined" (device, 2026-09-05)', () => {
    statusSkipped = 0;
    snapRecall(2);   /* the stub marks the recall pending */
    recallPending = false; advance(30);                           /* the host says done */
    const lines = S.actionPopupLines.map(String);
    if (lines.length !== 2 || lines.some((l) => /undefined|null/.test(l))) throw new Error('card: ' + JSON.stringify(lines));
    statusSkipped = 1;
});

step_('a tap on an EMPTY step does nothing', () => {
    snapCalls.length = 0;
    snapRecall(5);
    if (snapCalls.length) throw new Error('recalled an empty slot: ' + JSON.stringify(snapCalls));
});

step_('⭑ DELETE + step clears the slot', () => {
    del(true); step(2, true); step(2, false); del(false); advance(20);
    if (D.devSnapState().slots[2]) throw new Error('slot 2 still filled');
    scene.updateSceneMapLEDs();
    if (leds[18] !== DarkGrey) throw new Error('cleared slot led ' + leds[18]);
    /* ⚠ THE DEVICE BUG (Josh, 2026-09-13): the LED came back lit on RE-ENTRY,
     * because the clear emptied davebox.json and host_file_exists is a stat.
     * The slot's whole directory goes now — the host's files with it, or a
     * press would still recall the old snapshot. */
    const dir = P.deviceSnapDir('aaaa-bbbb', 2);
    if (removedDirs.indexOf(dir) < 0) throw new Error('the slot dir was not removed: ' + JSON.stringify(removedDirs));
    if (Object.keys(files).some(k => k.indexOf(dir + '/') === 0)) throw new Error('files left under the slot dir');
    D.devSnapLeave(); D.devSnapEnter();
    if (D.devSnapState().slots[2]) throw new Error('slot 2 reads FILLED again on re-entry (the LED bug)');
    scene.updateSceneMapLEDs();
    if (leds[18] !== DarkGrey) throw new Error('re-entry led ' + leds[18]);
    snapCalls.length = 0;
    snapRecall(2);
    if (snapCalls.length) throw new Error('a press on the cleared slot still recalled: ' + JSON.stringify(snapCalls));
});

/* ⚠⚠ THE DEVICE'S PATHS (2026-10-04 review). Since 2026-09-22 a Sets entry is
 * a symlink into daveboxSA/projects/<id>/, so every slot dir RESOLVES there.
 * The clear's fence spelled out a Sets path, never matched on the device, fell
 * back to blanking davebox.json — and the slot read filled and recalled again.
 * The case above never resolves the symlink, so it could not see it. */
step_('⭑ DELETE + step clears the slot when the project resolves out of Sets (the device layout)', () => {
    os.__setRealpath({ '/data/UserData/UserLibrary/Sets/aaaa-bbbb': '/data/UserData/daveboxSA/projects/aaaa-bbbb' });
    try {
        const dir = P.deviceSnapDir('aaaa-bbbb', 6);
        if (dir.indexOf('/data/UserData/daveboxSA/projects/aaaa-bbbb/') !== 0) throw new Error('rig did not resolve: ' + dir);
        snapSave(6);
        if (!D.devSnapState().slots[6]) throw new Error('slot 7 did not save');
        files[dir + '/slot_0.json'] = '{}';           /* a host file, as the take leaves one */
        removedDirs.length = 0;
        del(true); step(6, true); step(6, false); del(false); advance(20);
        if (removedDirs.indexOf(dir) < 0) throw new Error('the resolved slot dir was not removed: ' + JSON.stringify(removedDirs));
        if (Object.keys(files).some(k => k.indexOf(dir + '/') === 0)) throw new Error('files left under the slot dir: ' + Object.keys(files).filter(k => k.indexOf(dir + '/') === 0));
        D.devSnapLeave(); D.devSnapEnter();
        if (D.devSnapState().slots[6]) throw new Error('slot 7 reads FILLED again on re-entry');
        snapCalls.length = 0;
        snapRecall(6);
        if (snapCalls.length) throw new Error('a press on the cleared slot still recalled: ' + JSON.stringify(snapCalls));
    } finally { os.__setRealpath(null); }
});

/* ⚠⚠ THE SCOPE TEST. muteSnapSave/Recall and perfPresetSave/Recall were first
 * declared inside _onPadRelease's body, so they were invisible to
 * _onStepButtons which calls them: every Mute+step and Loop+step press threw
 * ReferenceError and abandoned the whole MIDI dispatch. The suite was GREEN —
 * nothing drove either gesture, and the snapshot tests use the properly
 * imported devSnapSave/devSnapRecall. `node --check` parses a nested
 * declaration happily and the bundler does not care. Only exercising the
 * gesture finds it, so these two rows exist to exercise it. */
step_('⭑ MUTE+step is reachable: Shift saves, a bare press recalls (the helpers are at module scope)', () => {
    capture(false); advance(20);                       /* out of the snapshot layer */
    S.trackMuted[0] = true; S.trackMuted[1] = false;
    cc(88, 127); advance(10);                          /* MoveMute = 88, held */
    writes.length = 0;
    cc(49, 127); step(3, true); advance(20); step(3, false); cc(49, 0); advance(20);   /* Shift+step = SAVE */
    if (!S.snapshots[3]) throw new Error('Mute+Shift+step did not save a mute snapshot');
    if (S.snapshots[3].mute[0] !== true) throw new Error('the saved mute state is wrong');
    S.trackMuted[0] = false;                           /* change it, then recall */
    step(3, true); advance(20); step(3, false); advance(20);
    if (S.trackMuted[0] !== true) throw new Error('a bare Mute+step press did not recall the mute snapshot');
    cc(88, 0); advance(10);
});

step_('⭑ LOOP+step (perf presets) is reachable, and recall still toggles', () => {
    cc(58, 127); advance(10);                          /* MoveLoop = 58, held */
    S.perfModsToggled = 0; S.perfModsHeld = 5; S.perfRecalledSlot = -1;
    cc(49, 127); step(6, true); advance(20); step(6, false); cc(49, 0); advance(20);   /* Shift+step = SAVE */
    if (S.perfSnapshots[6] !== 5) throw new Error('Loop+Shift+step did not save a perf preset: ' + S.perfSnapshots[6]);
    S.perfModsToggled = 0;
    step(6, true); advance(20); step(6, false); advance(20);
    if (S.perfRecalledSlot !== 6 || S.perfModsToggled !== 5) throw new Error('Loop+step did not recall the perf preset');
    step(6, true); advance(20); step(6, false); advance(20);   /* the toggle */
    if (S.perfRecalledSlot !== -1 || S.perfModsToggled !== 0) throw new Error('pressing the recalled slot again should clear it');
    /* ⚠ Leave perf mode OFF. Releasing Loop is not enough — perfViewLocked can
     * latch and a LONG hold only clears loopHeld on the tap path, so a step
     * press then still reads as a perf slot rather than a
     * scene, which fails the NEXT row for a reason that has nothing to do with
     * it. A row that dirties shared state has to clean it. */
    cc(58, 0); advance(10);
    S.loopHeld = false; S.perfViewLocked = false;
    S.perfRecalledSlot = -1; S.perfModsToggled = 0; S.perfModsHeld = 0;
    advance(10);
});

step_('⭑ releasing Capture CLOSES the layer, and steps are scene rows again', () => {
    capture(false); advance(20);
    if (D.devSnapOpen()) throw new Error('layer still open after Capture release');
    /* ⚠ This used to assert S.sessionStepHeld === -1, i.e. that the tap/hold
     * DEFERRAL had not leaked past the layer. That state is gone — every
     * step-slot surface commits on the press now — so the assertion would be
     * checking an undefined field forever. The claim in the title is tested
     * directly instead: a step outside the layer is a SCENE, not a recall. */
    snapCalls.length = 0; writes.length = 0;
    step(2, true); advance(20); step(2, false); advance(20);
    if (snapCalls.some(c => c[0] === 'recall'))
        throw new Error('a step still recalled after the layer closed: ' + JSON.stringify(snapCalls));
    if (!writes.some(w => String(w).indexOf('launch_scene') >= 0))
        throw new Error('a step outside the layer should launch a scene: ' + JSON.stringify(writes));
});

step_('⭑ TRACK view: holding Capture opens THIS TRACK\'s layer; the header names it; hold a step = a track take (that slot only); tap = a track recall (Josh, 2026-09-05)', () => {
    S.sessionView = false; S.activeTrack = 0;
    capture(true); advance(700);
    if (!D.devSnapOpen() || D.devSnapTrack() !== 0) throw new Error('track layer did not open: open=' + D.devSnapOpen() + ' track=' + D.devSnapTrack());
    if (D.devSnapTitle() !== 'T1 SNAPSHOTS') throw new Error('title: ' + D.devSnapTitle());
    snapCalls.length = 0; writes.length = 0;
    snapSave(4);
    const take = snapCalls.find(c => c[0] === 'take');
    if (!take || take[1] !== P.trackSnapDir('aaaa-bbbb', 0, 4)) throw new Error('track take dir: ' + JSON.stringify(snapCalls));
    if (take[2] !== 0) throw new Error('the host take was not filtered to slot 0: ' + JSON.stringify(take));
    const json = JSON.parse(files[take[1] + '/davebox.json']);
    if (json.ret) throw new Error('a TRACK take holds the Sends\' Returns, which every track shares: ' + JSON.stringify(json.ret));
    if (json.track !== 0 || !json.mixer[0] || json.mixer[1] !== null || json.seq[1] !== null) throw new Error('a track take kept other tracks: ' + JSON.stringify(json).slice(0, 200));
    if (!D.devSnapState().slots[4]) throw new Error('slot 5 not marked filled on the track layer');
    snapCalls.length = 0;
    snapRecall(4); recallPending = false; advance(30);
    const rc = snapCalls.find(c => c[0] === 'recall');
    if (!rc || rc[1] !== P.trackSnapDir('aaaa-bbbb', 0, 4) || rc[2] !== 0) throw new Error('track recall: ' + JSON.stringify(snapCalls));
    if (!snapCalls.some(c => c[0] === 'take' && c[1] === P.trackSnapUndoDir('aaaa-bbbb', 0))) throw new Error('no before-take for the track recall');
    if (!S.undoSnapshot || S.undoSnapshot.track !== 0) throw new Error('track recall not registered for undo: ' + JSON.stringify(S.undoSnapshot));
    capture(false); advance(20);
    if (D.devSnapOpen()) throw new Error('track layer still open after Capture release');
    /* back in session view the DEVICE layer's slots are its own again */
    S.sessionView = true;
    capture(true); advance(700);
    if (D.devSnapTrack() !== -1) throw new Error('session layer opened as a track layer');
    if (D.devSnapState().slots[4]) throw new Error('the device layer shows the track slot');
    capture(false); advance(20);
});

step_('⭑ the layer COVERS sound mode while open, and a store/recall card draws above ANY screen (Josh, 2026-09-05)', () => {
    const R = globalThis.__renderForTest;
    S.sessionView = false; S.activeTrack = 0;
    capture(true); advance(700);
    if (!D.devSnapOpen()) throw new Error('layer did not open');
    if (!R.soundModeCovered()) throw new Error('an open layer does not cover sound mode — its steps would go to the editor');
    capture(false); advance(20);
    /* a card notice, then a frame drawn in TRACK view on a bank screen: the card's box is drawn */
    P.showActionPopupFor(1500, 'SNAPSHOT 1', 'SAVED');
    let boxes = 0; const _dr = globalThis.draw_rect; globalThis.draw_rect = (x, y, w, h, c) => { if (x === 6 && w === 116) boxes++; _dr(x, y, w, h, c); };
    S.activeBank = 1; R.drawUI();
    S.sessionView = true; R.drawUI();
    globalThis.draw_rect = _dr;
    if (boxes < 2) throw new Error('the card was not drawn above both views: ' + boxes);
    /* a plain popup is a card too (every timed notice is), but it DEFERS to a
     * held step or knob — the one thing that still separates it */
    P.showActionPopup('UNDO');
    if (!S.actionPopupCard) throw new Error('a plain popup was not flagged as a card');
    if (!S.actionPopupDefers) throw new Error('a plain popup does not defer to held gestures');
});

step_('⭐ insert FX the recall MOVED back: macro legs follow each move (chain on its track, bus on every track)', () => {
    S.trackMacros = S.trackMacros || [];
    S.trackMacros[3] = [{ v: 0.5, legs: [{ kind: 'chain', comp: 'fx2', key: 'mix' }] }];
    S.trackMacros[0] = [{ v: 0.1, legs: [{ kind: 'chain', comp: 'master_fx:fx1', key: 'size' },
                                         { kind: 'chain', comp: 'fx2', key: 'tone' }] }];
    recallMoved = [{ scope: '3:', from: 2, to: 1 }, { scope: 'master_fx:', from: 1, to: 2 }];
    recallPending = false; advance(30);                         /* nothing left in flight */
    S.sessionView = true; D.devSnapLeave(); D.devSnapEnter();     /* the SESSION layer, open */
    snapSave(5);
    const before = snapCalls.length;
    try {
        snapRecall(5);
        if (!snapCalls.slice(before).some(c => c[0] === 'recall')) throw new Error('rig: the press recalled nothing');
        recallPending = false; advance(30);
    } finally { recallMoved = []; }
    if (S.trackMacros[3][0].legs[0].comp !== 'fx1')
        throw new Error('track 4\'s leg on fx2 did not follow the move to fx1: ' + S.trackMacros[3][0].legs[0].comp);
    if (S.trackMacros[0][0].legs[0].comp !== 'master_fx:fx2')
        throw new Error('the master leg did not follow: ' + S.trackMacros[0][0].legs[0].comp);
    if (S.trackMacros[0][0].legs[1].comp !== 'fx2')
        throw new Error('track 1\'s CHAIN leg moved on another track\'s move: ' + S.trackMacros[0][0].legs[1].comp);
});

if (failed) process.exit(1);
console.log('PASS: test_device_snapshots.mjs');
}
main().catch((e) => { console.error(e && e.stack ? e.stack : e); process.exit(1); });
