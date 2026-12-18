/* ui_chain_host.mjs — a module's own CHAIN SCREEN (`ui_chain.js`), run the way
 * stock runs it.
 *
 * ⭐ WHAT IT CLOSES. Stock's component editor opens the shared grid when a
 * module publishes a `ui_hierarchy`, and otherwise loads the module's own
 * screen script — `ui_chain.js`, or whatever `"ui_chain"` in module.json names
 * — and hands it the screen, the knobs, the jog and (if it asks) the pads.
 * dAVEBOx only ever had the first half, so a module that relies on the second
 * opened here as a flat list of its params and none of its own behaviour: the
 * report that started this was 9W9's pads not selecting drums. Josh: "i just
 * want to make sure what happens on schwung also happens on davebox in terms of
 * module editing and behavior". So nothing here names a module.
 *
 * ⭐ THE CONTRACT IS THE HOST'S, NOT OURS (docs/MODULES.md, "Signal Chain UI
 * Shims"; src/shadow/shadow_ui.js loadModuleUi / unloadModuleUi):
 *
 *     globalThis.chain_ui = { init, tick, onMidiMessageInternal,
 *                             onMidiMessageExternal, handleBack,
 *                             onPresetsChanged, restorePage }
 *     — or plain init/tick/onMidiMessageInternal globals, which stock wraps
 *     tick()          draws; called once per frame from the draw path
 *     handleBack()    true = "I went up a level", else the host leaves
 *     host_pad_block  raised = the pads are the module's; it hands each one
 *                     back with move_midi_inject_to_move, which PLAYS it
 *     shadow_component_trailing_menus() / shadow_component_run_action(a)
 *                     the "My Presets" and "Module" pages stock appends to a
 *                     grid it draws itself, handed to a module that draws its
 *                     own (docs/API.md, "Trailing pages for a module-owned
 *                     param grid"). Here they are dAVEBOx's OWN rows and
 *                     actions — the ones its editor's last two pages offer.
 *     onPresetsChanged()  a Save / Save As changed what My Presets shows
 *     restorePage(name, { enter })  the module was reopened after a row took
 *                     it away (Load, Delete, Swap, Help): land on that page
 *     io.isAutomated (param_pages, upstream #541)  a module that draws its own
 *                     grid with the library builds its own controller, whose
 *                     io cannot know dAVEBOx's lanes. dAVEBOx's answer is the
 *                     library's host automation source for the duration of
 *                     each call (setHostAutomation), so the module's grid marks
 *                     what dAVEBOx automates; scoped like the shims below.
 *
 * ⚠⚠ THE SHIMS ARE SCOPED TO EACH CALL, NOT TO THE SCREEN'S LIFETIME. Stock
 * installs `host_module_get_param` & co. while the module's screen is up,
 * because nothing else in its JS context calls them then. dAVEBOx calls
 * `host_module_*` for its OWN DSP from every tick and every MIDI handler, so a
 * lifetime install would route dAVEBOx's sequencer writes into the module. They
 * are swapped in around each hosted call and restored in `finally`, honouring
 * whether each name existed (the same had/saved discipline as
 * engineLoadCanvasOverlay).
 *
 * ⚠⚠ AND A PAD THE MODULE HANDS BACK IS REPLAYED AFTER THE CALL, never inside
 * it: the replay runs dAVEBOx's own pad path, which writes dAVEBOx's DSP
 * through the very names that are shimmed during the call.
 *
 * ⭐ A PARAMETER THE SCRIPT WRITES IS AN EDIT, as a knob turn in dAVEBOx's own
 * editor is: a held step makes it a lock, Record makes it a take. A script may
 * write through `host_module_set_param` (bare key) or straight through
 * `shadow_set_param(slot, "comp:key")` — 9W9 does the latter — so both are
 * caught for this screen's slot and component. The write lands at once; the
 * EDIT is queued and handed to dAVEBOx after the call, for the same reason the
 * pad replay is (the automation path writes dAVEBOx's DSP). Which of those
 * writes is a parameter (and not a module's private key) is dAVEBOx's call.
 *
 * ⚠⚠ AND SO IS A ROW'S ACTION. A row may open a screen (the preset list, the
 * module picker, help), and that screen is dAVEBOx's: run inside the call, it
 * would read and write dAVEBOx's own DSP through the module's shims. The shim
 * only RECORDS the action; dAVEBOx takes it (chainUiTakeAction) after the call,
 * as it takes a swap. The menus are built by dAVEBOx too, so that one call is
 * made with dAVEBOx's own bindings back in place (`outside`).
 *
 * ⚠ ONE STRIKE, as on the canvas screen: a hook that throws disables the
 * script, the screen SAYS which hook died, and Back still leaves.
 */

import { setLedGate } from '/data/UserData/schwung/shared/input_filter.mjs';
import { setHostAutomation } from '/data/UserData/schwung/shared/param_pages/page_controller.mjs';

/* The one open screen, or null. */
let H = null;

/*
 * ⭐ THE SURFACES THE MODULE TAKES — capabilities.claims_surface (Schwung's
 * contract, docs/MODULES.md "Claiming the pads and steps"). On stock a module
 * that declares ["pads"] or ["pads", "steps"] takes them from MOVE while its
 * screen is up: presses go to the module only, Move's LED writes for them are
 * stripped, Move's colours come back on every exit, and the module hears
 * onSurfaceClaimed(bits) when it gains one. In a dAVEBOx session the pads and
 * steps are dAVEBOx's, so it is dAVEBOx that stands aside: its own writes to
 * a claimed surface are refused (the gate below), presses go to the module,
 * and on release dAVEBOx repaints. A write the MODULE makes always passes:
 * the gate is open while a hosted call runs.
 *
 * The claim is RE-DERIVED each frame (chainUiReconcileSurface), never tracked
 * at exits, for stock's reason: the exits cannot be enumerated.
 */
export const SURFACE_PADS = 1, SURFACE_STEPS = 2;
const SURFACE_BITS = { pads: SURFACE_PADS, steps: SURFACE_STEPS };
let surfaceOwned = 0;     /* the bits in force this frame */
let callDepth = 0;        /* > 0 while a hosted call runs: the module paints */
const surfaceNote = (n, bits) =>
    ((bits & SURFACE_PADS) && n >= 68 && n <= 99) || ((bits & SURFACE_STEPS) && n >= 16 && n <= 31);
setLedGate((note) => surfaceOwned === 0 || callDepth > 0 || !surfaceNote(note, surfaceOwned));

/* The surface bits a module.json's capabilities declare; unknown names are
 * ignored, as stock ignores them. */
export function surfaceBitsOf(caps) {
    let bits = 0;
    const list = caps && caps.claims_surface;
    if (Array.isArray(list)) for (const n of list) bits |= SURFACE_BITS[String(n)] || 0;
    return bits;
}
/* The CCs a module claims (claims_ccs, plus claims_edit_ccs' Undo/Copy/Delete). */
function claimedCcsOf(caps) {
    const out = new Set();
    if (caps && Array.isArray(caps.claims_ccs)) for (const c of caps.claims_ccs) out.add(c | 0);
    if (caps && caps.claims_edit_ccs) { out.add(56); out.add(60); out.add(119); }
    return out;
}

/* The globals a script may assign at load, saved and restored around it. */
const LOAD_NAMES = ['init', 'tick', 'onMidiMessageInternal', 'onMidiMessageExternal', 'chain_ui'];

export function chainUiActive() { return H !== null; }

/*
 * Where a module's chain screen lives, or null — stock's getModuleUiPath.
 *
 * ⚠ ui_chain.js only, or the file module.json's `"ui_chain"` names. Stock also
 * falls back to a bare `ui.js`, but that is a module's STANDALONE screen,
 * written for a host that runs nothing else; in a dAVEBOx session it would
 * take over a sequencer that is still playing. A module that wants its ui.js
 * used as a chain screen says so with `"ui_chain": "ui.js"`, and that works.
 */
export function chainUiPathIn(dir, readFile, exists) {
    if (!dir) return null;
    let name = 'ui_chain.js';
    try {
        const mj = readFile(dir + '/module.json');
        const m = mj && String(mj).match(/"ui_chain"\s*:\s*"([^"]+)"/);
        if (m && m[1]) name = m[1];
    } catch (e) { /* no module.json: the default name */ }
    const path = name.startsWith('/') ? name : dir + '/' + name;
    return exists(path) ? path : null;
}

/*
 * Open the screen.
 *
 * `io` is dAVEBOx's half, so this file holds no dAVEBOx state:
 *   load(path) -> bool        evaluate the script (shadow_load_ui_module)
 *   shiftHeld() -> bool
 *   replayPad(status, d1, d2) play a pad the module handed back
 *   onParamEdit(bareKey, wire, prevWire)  the script changed a parameter
 *   wantsPrev(bareKey) -> bool (optional)  whether onParamEdit will need
 *                             prevWire for this write. Reading it is a blocking
 *                             round trip, so it is read only when wanted;
 *                             otherwise prevWire is ''.
 *   trailingMenus() -> [{name, entries}] (optional)  the rows for
 *                             shadow_component_trailing_menus; [] without it
 *   isAction(action) -> bool  (optional)  whether runAction knows this key —
 *                             what shadow_component_run_action answers
 *
 * Writes the script makes while it LOADS and in its init() are not edits: they
 * are the module setting itself up, not the user turning anything.
 *
 * Reads and writes go to the host's own shadow_get/set_param for `slot` and
 * `comp`, captured before the call's shims go in.
 */
export function chainUiOpen({ path, slot, comp, io, caps }) {
    if (!path || !io || typeof io.load !== 'function') return false;
    H = { path, slot, comp, io, ui: null, padBlock: false, dead: false,
          surface: surfaceBitsOf(caps), ccs: claimedCcsOf(caps),
          error: '', replay: [], edits: [], wantsSwap: false, action: null,
          lastTick: -Infinity, opening: true };
    const G = globalThis;
    const had = {}, saved = {};
    for (const n of LOAD_NAMES) { had[n] = Object.prototype.hasOwnProperty.call(G, n); saved[n] = G[n]; }
    G.chain_ui = null;
    let ok = false;
    scoped(() => {
        try { ok = !!io.load(path); }
        catch (e) { ok = false; H.error = 'load error: ' + e; }
        if (ok) {
            if (G.chain_ui && typeof G.chain_ui === 'object') H.ui = G.chain_ui;
            else {
                /* Standard globals: wrap the ones the script CHANGED, as stock does. */
                const w = {
                    init: G.init !== saved.init ? G.init : null,
                    tick: G.tick !== saved.tick ? G.tick : null,
                    onMidiMessageInternal: G.onMidiMessageInternal !== saved.onMidiMessageInternal
                        ? G.onMidiMessageInternal : null,
                };
                if (w.init || w.tick || w.onMidiMessageInternal) H.ui = w;
            }
        }
    });
    for (const n of LOAD_NAMES) {
        if (had[n]) G[n] = saved[n]; else { try { delete G[n]; } catch (e) {} }
    }
    drainAfterCall(H);
    if (!H.ui) {
        H.error = H.error || (ok ? 'set no chain_ui' : 'failed to load');
        H.dead = true;
        return true;           /* the screen still opens, carrying the reason */
    }
    invoke('init');
    if (H) H.opening = false;
    return true;
}

export function chainUiClose() {
    H = null;
}

/*
 * One frame: the script's tick, which is also its draw — at most once per
 * CHAIN_TICK_MS.
 *
 * ⚠⚠ THE SCRIPT SHARES dAVEBOx's JS THREAD. On stock it runs in the shadow
 * UI, apart from everything else; here every input dAVEBOx handles — the pad's
 * lights and page change, knobs, the jog — waits behind its tick. A grid
 * script's tick reads the engine (a blocking round trip, ~4 ms each), so at the
 * host's full rate it held the thread for ~40% of the time — measured on the
 * device, 2026-10-22: a frame went from 1.3 ms to 5.6 ms with the screen up.
 * ⚠ The SOUND of a pad never waits on it: the engine plays pads itself on the
 * audio thread (on_midi, once tN_padmap is in) and ignores the JS copy.
 * Josh: "i'm fine with some lag on the screen if that's the trade off".
 *
 * A skipped frame leaves the last one on screen: the script clears and draws
 * the whole frame itself, and nothing else draws over this view.
 */
export const CHAIN_TICK_MS = 40;
let clock = () => Date.now();
export function chainUiTick() {
    if (!H) return;
    const t = clock();
    /* A clock that stepped BACK (a time sync) ticks at once rather than
     * freezing the screen until it catches up. */
    if (t >= H.lastTick && t - H.lastTick < CHAIN_TICK_MS) return;
    H.lastTick = t;
    invoke('tick');
}

/* For tests: replace the clock the frame limit reads (null restores it). */
export function chainUiClockForTest(fn) { clock = fn || (() => Date.now()); }

/* Any MIDI the screen owns. */
export function chainUiMidi(status, d1, d2) {
    if (!H) return;
    invoke('onMidiMessageInternal', [status, d1, d2]);
}

/* Back: the module climbs first. True = it did, stay. */
export function chainUiBack() {
    if (!H) return false;
    return invoke('handleBack') === true;
}

/* Does the module hold the pads (host_pad_block raised, or claims_surface
 * "pads" in force, script alive)? */
export function chainUiHoldsPads() {
    return !!(H && !H.dead && (H.padBlock || (surfaceOwned & SURFACE_PADS)));
}
/* Does it hold the step buttons (claims_surface "steps" in force)? */
export function chainUiHoldsSteps() { return !!(H && !H.dead && (surfaceOwned & SURFACE_STEPS)); }
/* Did the module claim this CC (claims_ccs)? A claimed CC is the module's
 * alone; an unclaimed one it shares with dAVEBOx. */
export function chainUiClaimsCc(cc) { return !!(H && !H.dead && H.ccs.has(cc | 0)); }

/*
 * Once a frame: the surfaces in force are the module's claim while its screen
 * is ON SCREEN (`onScreen`) and alive, else none. Returns true when a surface
 * was RELEASED, which is dAVEBOx's cue to repaint. Gaining one calls the
 * module's onSurfaceClaimed(bits), its cue to repaint.
 */
export function chainUiReconcileSurface(onScreen) {
    const want = (onScreen && H && !H.dead) ? H.surface : 0;
    if (want === surfaceOwned) return false;
    const gained = want & ~surfaceOwned, released = surfaceOwned & ~want;
    surfaceOwned = want;
    if (gained) invoke('onSurfaceClaimed', want);
    return released !== 0;
}

/* The module asked to be swapped (host_swap_module). Consumed by the asking. */
export function chainUiTakeSwap() {
    if (!H || !H.wantsSwap) return false;
    H.wantsSwap = false;
    return true;
}

/* A trailing row's action the module asked for (shadow_component_run_action),
 * or null. Consumed by the asking. dAVEBOx runs it, outside any hosted call. */
export function chainUiTakeAction() {
    if (!H || !H.action) return null;
    const a = H.action;
    H.action = null;
    return a;
}

/* The module was reopened after a row's action took it away: hand it the page
 * to land on (stock's restoreModuleUiPage). Optional on the module's side. */
export function chainUiRestorePage(name, opts) {
    if (!H || !name) return;
    invoke('restorePage', String(name), opts || {});
}

/* What My Presets shows has changed under the module (a Save / Save As, a
 * Position flip): it rebuilds its own trailing pages. Optional. */
export function chainUiPresetsChanged() {
    if (!H) return;
    invoke('onPresetsChanged');
}

export function chainUiDead() { return !!(H && H.dead); }
export function chainUiError() { return H ? H.error : ''; }

/* For tests. */
export function chainUiStateForTest() {
    return H ? { path: H.path, slot: H.slot, comp: H.comp, padBlock: H.padBlock,
                 dead: H.dead, error: H.error, hasUi: !!H.ui } : null;
}

/* ── the scoped call ─────────────────────────────────────────────────────── */

function invoke(hook, ...args) {
    if (!H || H.dead || !H.ui) return undefined;
    const fn = H.ui[hook];
    if (typeof fn !== 'function') return undefined;
    let r;
    const h = H;
    scoped(() => {
        /* Called ON the chain_ui object, as stock calls loadedModuleUi.x(). */
        try { r = fn.apply(h.ui, args); }
        catch (e) { h.error = hook + ' error: ' + e; h.dead = true; h.padBlock = false; r = undefined; }
    });
    drainAfterCall(h);
    return r;
}

/* The host bindings a chain script expects, with dAVEBOx's meaning for each.
 * Installed for the duration of `body`, then restored exactly. */
function scoped(body) {
    callDepth++;
    try { scopedCall(body); } finally { callDepth--; }
}
function scopedCall(body) {
    const G = globalThis;
    const h = H;
    /* The host's real bindings, taken before the shims replace them. */
    const realGet = G.shadow_get_param, realSet = G.shadow_set_param;
    const pre = h.comp + ':';
    const read = (bare) => (typeof realGet === 'function' ? realGet(h.slot, pre + bare) : null);
    const write = (bare, v) => {
        const edit = !h.opening;
        const wants = edit && (typeof h.io.wantsPrev !== 'function' || h.io.wantsPrev(bare));
        const prev = wants ? read(bare) : null;
        const r = typeof realSet === 'function' ? realSet(h.slot, pre + bare, v) : false;
        if (edit) h.edits.push([bare, v, prev == null ? '' : String(prev)]);
        return r;
    };
    const shims = {
        host_module_get_param: (k) => read(String(k)),
        host_module_set_param: (k, v) => write(String(k), String(v)),
        /* A write on THIS screen's slot and component is the script editing
         * its module; anything else passes straight through. */
        shadow_set_param: (s, k, v) => {
            const key = String(k);
            if ((s | 0) === h.slot && key.startsWith(pre)) return write(key.slice(pre.length), String(v));
            return typeof realSet === 'function' ? realSet(s, k, v) : false;
        },
        /* The slot the script edits is the one it was opened on. A script
         * gating on "am I focused" (shadow_get_ui_slot() === my slot) must
         * read yes while its screen is up. */
        shadow_get_ui_slot: () => h.slot,
        /* The screen is up whenever it is being called. */
        shadow_get_display_mode: () => 1,
        shadow_get_shift_held: () => (h.io.shiftHeld() ? 1 : 0),
        /* dAVEBOx already owns the pads, so this is a flag, not the SHM byte
         * stock's shim reads. */
        host_pad_block: (on) => { h.padBlock = !!on; return true; },
        /* "Give the pad back to Move" — in a dAVEBOx session the pads are
         * dAVEBOx's, so the pad plays (and records) through dAVEBOx. */
        move_midi_inject_to_move: (pkt) => {
            const p = pkt || [];
            const st = p[1] | 0, d1 = p[2] | 0, d2 = p[3] | 0;
            const k = st & 0xF0;
            if ((k === 0x90 || k === 0x80 || k === 0xA0) && d1 >= 68 && d1 <= 99) h.replay.push([st, d1, d2]);
            return true;
        },
        host_swap_module: () => { h.wantsSwap = true; },
        /* Stock opens the tool and leaves the module's screen. Answered with
         * the API's own "not opened" here: a tool started inside a session
         * takes the one overtake-DSP slot dAVEBOx's engine lives in, and its
         * exit unloads the parked session (shadow_ui.js loadOvertakeModule /
         * exitToolOvertake), so nothing would come back to. */
        host_open_file_in_tool: () => false,
        /* The two trailing pages. The rows are dAVEBOx's, built with its own
         * bindings in place; [] when it offers none. */
        shadow_component_trailing_menus: () => {
            if (typeof h.io.trailingMenus !== 'function') return [];
            let m = null;
            try { m = outside(() => h.io.trailingMenus()); } catch (e) { m = null; }
            return Array.isArray(m) ? m : [];
        },
        /* true = the action is one dAVEBOx will run (stock's "a screen took
         * over" answer, given for every action it knows); it runs after the
         * call. A second ask in the same call replaces the first. */
        shadow_component_run_action: (action) => {
            if (!action || typeof action !== 'string') return false;
            if (typeof h.io.isAction === 'function' && !outside(() => h.io.isAction(action))) return false;
            h.action = action;
            return true;
        },
    };
    const had = {}, saved = {};
    /* dAVEBOx's own code, called from inside a hosted call, with its own
     * bindings back in place for the duration. */
    const outside = (fn) => {
        for (const n in shims) { if (had[n]) G[n] = saved[n]; else { try { delete G[n]; } catch (e) {} } }
        try { return fn(); }
        finally { for (const n in shims) G[n] = shims[n]; }
    };
    for (const n in shims) { had[n] = Object.prototype.hasOwnProperty.call(G, n); saved[n] = G[n]; G[n] = shims[n]; }
    /* dAVEBOx's lanes, answered with dAVEBOx's own bindings in place. */
    const prevAuto = setHostAutomation(typeof h.io.isAutomated === 'function'
        ? (fullKey) => outside(() => h.io.isAutomated(String(fullKey)))
        : null);
    try { body(); }
    finally {
        setHostAutomation(prevAuto);
        for (const n in shims) {
            if (had[n]) G[n] = saved[n]; else { try { delete G[n]; } catch (e) {} }
        }
    }
}

/* After every hosted call, outside its shims: the edits the script made, then
 * the pads it handed back, in that order (an edit dialled on a held step must
 * be booked before the step's release can read it as a tap). */
function drainAfterCall(h) {
    if (h.edits.length) {
        const q = h.edits; h.edits = [];
        for (const [k, v, prev] of q) {
            try { if (h.io.onParamEdit) h.io.onParamEdit(k, v, prev); } catch (e) { /* dAVEBOx logs its own */ }
        }
    }
    if (h.replay.length) {
        const q = h.replay; h.replay = [];
        for (const [st, d1, d2] of q) {
            try { h.io.replayPad(st, d1, d2); } catch (e) { /* dAVEBOx's own path logs its errors */ }
        }
    }
}
