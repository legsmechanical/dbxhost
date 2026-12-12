/* ui_automation.mjs — the push side of per-parameter automation (Front 3).
 *
 * The DSP evaluates automation and sends what it can reach itself: MIDI CCs
 * and aftertouch. Everything else — a chain slot's parameters, a bus level —
 * it cannot touch, because a module DSP is handed MIDI callbacks and nothing
 * more. Those values are staged in the DSP and pushed from here.
 *
 * ⚠ THE ONE OWNER. Every automation write from JS goes through this module.
 * The alternative — a push at each call site that needs one — is the shape
 * that has produced the same bug three times in this codebase.
 *
 * The budget is the whole design, and it comes from measurement rather than
 * argument. On device (OTLP, 2026-09-02): a parameter round-trip is 2852 us at
 * p50 whatever it carries, a tick is about 10.6 ms, and js.tick p95 is already
 * 37 ms. So nothing here crosses per parameter: see THE TRANSPORT below.
 */

import { S, noteUndoUnit, stepHoldEstablished, stepRevealAvailable } from './ui_state.mjs';
import { songLaneRecording } from './ui_song.mjs';
import { POLL_INTERVAL, SEQ_AUTO_TARGETS, seqAutoAutomatable, BANK_SHORT, BANKS, PAD_MODE_DRUM, midiTargetIsMidi, midiTargetName, midiTargetTo14 } from './ui_constants.mjs';
/* The move_fx: prefix has exactly one builder, and a source invariant pins
 * that (tests/test_move_fx_prefix_owner.sh). Build it here and the suite fails
 * — correctly: two builders are two things to keep in step. */
import { moveBusComp, engineLoadedModuleOrNull, engineModuleDisplayName } from './ui_engine.mjs';
import { formatValue } from './ui_cells.mjs';
/* The tick's prefetch (a cycle with ui_dsp_bridge, used only inside functions). */
import { dget, tickWants } from './ui_dsp_bridge.mjs';
/* The record notice (a cycle with ui_persistence, used only inside functions). */
import { showActionPopupFor } from './ui_persistence.mjs';

/* ------------------------------------------------------------------ */
/* THE TRANSPORT — everything crosses in BULK                           */
/*                                                                      */
/* A round-trip is an SPI frame (~2.9 ms) whatever it carries, and the  */
/* tick is ~10.6 ms with js.tick already at 6.9 ms p50. Per-parameter   */
/* round-trips were tried first and cost the device its playhead: three */
/* of them a tick, and the step display stalled while the tick waited.  */
/* So each direction crosses ONCE a tick:                               */
/*   - the drain is one bulk GET (pa_pending + the three warning flags) */
/*   - the module writes (rest, checkpoint, lock, live, release) are    */
/*     one bulk SET to the DSP, in order, live values coalesced         */
/*   - the pushes are one bulk SET per chain slot ("chain:" — the host  */
/*     lands each pair where shadow_set_param would)                    */
/* All of it blocking and ordered; the mailbox never sees two of ours   */
/* in flight, so nothing is stomped. Fire-and-forget stays banned here. */

/* SHADOW_BULK_MAX_ITEMS is 64 = 32 key/value pairs per request. */
const BULK_MAX_PAIRS = 32;
/* Chain-slot push requests per tick. One per slot with pending values;
 * a third slot waits a tick. */
const PUSH_REQUESTS_PER_TICK = 2;

export function bulkEncode(items) {
    let s = items.length + '\n';
    for (const it of items) s += it.length + '\n' + it;      /* ASCII: length == bytes */
    return s;
}
export function bulkDecode(blob) {
    const out = [];
    if (!blob) return out;
    let nl = blob.indexOf('\n');
    if (nl < 0) return out;
    const n = parseInt(blob.slice(0, nl), 10) || 0;
    let p = nl + 1;
    for (let i = 0; i < n; i++) {
        const e = blob.indexOf('\n', p);
        if (e < 0) break;
        const len = parseInt(blob.slice(p, e), 10) || 0;
        p = e + 1;
        out.push(blob.slice(p, p + len));
        p += len;
    }
    return out;
}
function bulkPairs(pairs) {
    const items = [];
    for (const [k, v] of pairs) { items.push(k); items.push(v); }
    return bulkEncode(items);
}

/* target -> pending 14-bit value. A map, not a queue: if a parameter moves
 * twice before we reach it, only the newer value has any worth. */
let pending = new Map();
/* Writes to the DSP, in order: [key, val]. Flushed as one bulk SET a tick.
 * A live value for a target that already has one queued REPLACES it in place
 * — a knob turned twice in a tick is one write, at the newer value. */
let moduleWrites = [];
let liveSlot = new Map();          /* "<track> <target>" -> index into moduleWrites */
/* The DSP-side flags come back with every drain; polled on their own only
 * when nothing has drained lately. */
let lastFlags = null;
let lastDrainTick = -1000;
/* After a gesture that may or may not have recorded anything, ask the DSP
 * once whether the project has automation, so the drain gate is exact again. */
let presenceStale = false;
/* "<slot>:<comp>" -> { key: {min,max,step,type,options} }, one fetch each. */
let metaCache = new Map();
/* "<slot>:<comp>|<key>" a miss has re-read the metadata for (paramMeta) —
 * once each, until the cache is dropped */
let metaMissReread = new Set();

/* Does this project have ANY automation?
 *
 * ⚠ This gate is the difference between a feature and a tax on every session.
 * Draining costs a get_param — 2852 us measured, a quarter of a tick — and
 * without this it would be paid on EVERY tick of EVERY session, whether or not
 * a single parameter is automated, against a tick already overrunning at p95.
 *
 * It is exact rather than a guess: automation can only come into being two
 * ways, and both are visible here. A project brings it in when it loads (the
 * DSP is asked once, on the sync), and JS creates it (every write goes through
 * this module). Nothing else can produce an entry. */
let anyAutomation = false;

/* Ticks left to keep draining after the transport stops. The DSP stages the
 * RESTING values on the stop edge, and S.playing is a mirror that pollDSP
 * clears — before this runs, on the same tick — so a drain gated on the mirror
 * alone misses the very thing the stop produced. See automationTick. */
let stopGrace = 0;
const STOP_GRACE_TICKS = 3;

/* ------------------------------------------------------------------ */
/* RESOLUTIONS — the engine writes these targets ITSELF                 */
/*                                                                      */
/* A staged value reaches its parameter a tick and a frame after the    */
/* engine produced it: late enough that a step's lock was heard on the  */
/* NEXT hit. The engine can write a chain parameter directly, in its    */
/* render, ahead of the step's notes — but only if it is told where the */
/* parameter lives and how its value scales, which only this side       */
/* knows (a module's chain_params). So every target that can be         */
/* described is described to it once (set_param "pa_resolve"); the ring */
/* and the push below stay for everything that cannot: mac: targets, a  */
/* parameter chain_params does not publish, a component whose metadata  */
/* has not been read yet.                                               */
/*                                                                      */
/* A seq: target (davebox's own bank knobs) needs no describing and     */
/* never takes the ring: those are the engine's own parameters, it      */
/* applies them at the tick from its own table. This side only MIRRORS  */
/* them for the screen — see seqMirrorApply.                            */
/*                                                                      */
/* `resolved`: target -> the descriptor the engine holds.               */
/* `unresolvable`: described as far as it can be, and it cannot.        */
let resolved = new Map();
let unresolvable = new Set();
let resolveStale = false;         /* the list or the metadata changed: look again */
let resolveRetryAt = 0;           /* tick; a component read failed, try later */
/* Ticks left to keep draining although every target is resolved: a value was
 * staged before its resolution landed, or the engine says one is waiting. */
let ringForce = 0;
const RING_FORCE_TICKS = 4;
/* Ticks since a description was sent during which a ring value for a
 * described target is expected (it was staged before the engine heard). */
let resolveGrace = 0;
const RESOLVE_RETRY_TICKS = 10;
let ringHeals = new Map();        /* target -> times a "resolved" target came by the ring */
const RING_HEAL_MAX = 3;
let ringNeedCache = { gen: -1, val: true };
/* A seq: target — the engine's own; neither described nor drained. */
function isSeqTarget(t) { return String(t).startsWith('seq:'); }
let resolveGen = 0;
/* Tests of the RING path — still what every unresolved target takes — drive a
 * stub engine that stages everything and writes nothing itself. They switch
 * resolution off so their targets stay on the ring, as a seq: target's does. */
let resolveOff = false;
export function automationResolveOffForTest(on) { resolveOff = !!on; resolveStale = true; }

export function automationResetCaches() {
    pending = new Map();
    metaCache = new Map(); metaMissReread = new Set();
    anyAutomation = false;
    stopGrace = 0;
    gestures = new Map();
    moduleWrites = [];
    liveSlot = new Map();
    lastFlags = null;
    lastDrainTick = -1000;
    presenceStale = false;
    listStale = false;
    stateByKey = new Map();
    listGen++;
    resolved = new Map(); unresolvable = new Set(); ringHeals = new Map();
    resolveStale = false; resolveRetryAt = 0; ringForce = 0; resolveGrace = 0; resolveGen++;
    seqMirrorGrace = 0; seqListedCache = { gen: -1, val: false };
}

/* An insert-FX REORDER moved position `from` to `to` (1-based). `scope` is the
 * slot NUMBER for a track chain (targets "<slot>:fx<K>:<key>") or a BUS prefix —
 * "master_fx:", "send_fx:a:", "move_fx:N:" — for a bus (targets
 * "<n>:<busprefix>fx<K>:<key>", any <n>). Same rule as the DSP's
 * pa_retarget_fx; every map here keyed by target text is renamed in ONE pass
 * (a bijection on K: no collisions). Returns the renamer so callers holding
 * target strings of their own apply the identical mapping. */
export function fxMoveRenamer(scope, from, to) {
    const map = [0, 1, 2, 3, 4];
    map[from] = to;
    if (to > from) { for (let k = from + 1; k <= to; k++) map[k] = k - 1; }
    else           { for (let k = to; k < from; k++) map[k] = k + 1; }
    const esc = String(scope).replace(/[.*+?^${}()|[\]\\]/g, '\\$&');
    const re = /^\d+$/.test(String(scope))
        ? new RegExp('^(' + esc + ':fx)([1-4])(:)')
        : new RegExp('^([^:]*:' + esc + 'fx)([1-4])(:)');
    return (target) => target.replace(re, (all, a, k, c) => a + map[+k] + c);
}
export function automationFxMoved(scope, from, to) {
    queueSet('t0_pa_fx_move', scope + ' ' + from + ' ' + to);
    const rn = fxMoveRenamer(scope, from, to);
    const remap = (m, keyOf) => {
        const out = new Map();
        for (const [k, v] of m) out.set(keyOf(k), v);
        return out;
    };
    /* "<track> <clip> <target>" / "<track> <target>" / "<target>" */
    const tailRename = (k) => { const i = k.lastIndexOf(' '); return i < 0 ? rn(k) : k.slice(0, i + 1) + rn(k.slice(i + 1)); };
    stateByKey = remap(stateByKey, tailRename);
    pending = remap(pending, rn);
    for (const g of gestures.values()) g.target = rn(g.target);
    gestures = remap(gestures, tailRename);
    /* NOT moduleWrites / liveSlot: a write already queued carries the OLD name
     * and reaches the DSP BEFORE pa_fx_move (queued after it), which renames it
     * with everything else; liveSlot is rebuilt at every flush. */
    automationInvalidateMeta(/^\d+$/.test(String(scope)) ? scope : undefined);
    listGen++;
    expectStaged();
}

/* Value metadata is per (slot, component) and lives as long as the module in
 * that slot does. Swapping the module — or loading a project, which can swap
 * every slot — must throw it away, or the next push maps into the OLD
 * module's range. No slot given = all of it. */
export function automationInvalidateMeta(slot) {
    const all = (slot === undefined || slot === null);
    /* The engine forgets with us: what it was told about that slot described
     * the OLD module. Until the targets are resolved again (resolveTick), their
     * values take the ring and the push below. */
    if (resolved.size || unresolvable.size) {
        const hit = (t) => all || resolveSlotOf(t) === String(slot);
        let any = false;
        for (const t of Array.from(resolved.keys())) if (hit(t)) { resolved.delete(t); any = true; }
        for (const t of Array.from(unresolvable)) if (hit(t)) unresolvable.delete(t);
        if (any) queueSet('pa_unresolve', all ? 'all' : String(slot));
        resolveGen++;
    }
    resolveStale = true;
    if (all) { metaCache = new Map(); metaMissReread = new Set(); return; }
    const pfx = String(slot) + ':';
    for (const k of Array.from(metaCache.keys())) if (k.startsWith(pfx)) metaCache.delete(k);
}

/* What is automated, per "<track> <clip> <target>": { flags, count }. Fed by
 * pa_list — ONE read for the whole project — on load, after a gesture ends
 * and after every edit that changes it; read by the display (circles, the
 * hold-Mute LED paint) and by the gestures that need to know whether a
 * parameter is automated before acting. */
let stateByKey = new Map();
const stateKey = (track, clip, target) => track + ' ' + clip + ' ' + target;
/* Bumped whenever the list may have changed — a successful pa_list read, a
 * lane cleared here, a reset. A reader that caches something DERIVED from the
 * points (the AUTOMATION bank's step map) keys its cache on this. */
let listGen = 0;
export function automationListGen() { return listGen; }

function parseList(list) {
    /* ⚠ A FAILED READ IS NOT "NO AUTOMATION" (device, 2026-09-05). The read is
     * one param round-trip and it can time out (a busy frame, a backlog in the
     * mailbox); host_module_get_param then answers null. Treating that as an
     * empty list wiped the map while the DSP still held — and played — every
     * lane: the bank showed nothing, and "clear all" (which sends only what
     * the map lists) sent NOTHING, so the automation could never be cleared
     * again short of a reload. Keep what we know until a read SUCCEEDS; the
     * next refresh is one tick away. An empty STRING is a real answer
     * (the DSP terminates an empty list explicitly) and clears the map. */
    if (list === null || list === undefined) { listStale = true; return; }
    stateByKey = new Map();
    listGen++;
    resolveStale = true;         /* new lanes may need describing to the engine */
    if (!list) return;
    for (const line of list.split('\n')) {
        if (!line.length) continue;
        const f = line.split(' ');
        if (f.length < 5) continue;
        /* "<track> <clip> <flags> <count> <target> [<loop_len>]" — a target
         * never contains a space (the DSP reads it as one token). */
        /* The scale (2026-09-05) is the 8th field; an older DSP omits it and
         * that means 100 %. A present 0 is a real 0 %. */
        const sc = f.length > 7 ? parseInt(f[7], 10) : NaN;
        stateByKey.set(stateKey(f[0], f[1], f[4]),
                       { flags: parseInt(f[2], 10) | 0, count: parseInt(f[3], 10) | 0,
                         loop: parseInt(f[5], 10) | 0, res: parseInt(f[6], 10) | 0,
                         scale: isFinite(sc) ? sc : 100,
                         /* fields 9-10 (2026-09-25): the loop's START and the
                          * lane's STEP, in ticks — a drum lane's cycle. Absent
                          * on a lane that has neither. */
                         lo: parseInt(f[8], 10) | 0, st: parseInt(f[9], 10) | 0 });
    }
}

/* Called once when a project's contents arrive from the DSP — NOT per tick.
 * One round-trip per project load, against one per tick if we guessed. */
/* ⚠⚠ A `seq:` lane whose parameter is no longer automatable can neither PLAY nor
 * be EDITED: `pushPair` returns null for it, so the DSP keeps staging a value
 * that JS silently drops, and the row sits in the bank LISTED AND SILENT — the
 * exact shape of the resurrection bug, arrived at from the other direction.
 *
 * That happens whenever BANK_MACRO_ALLOW loses an entry. It did on 2026-09-12,
 * when ARP IN came off the list (its params are per-TRACK while a lane is
 * per-CLIP — see the note there), and any project recorded before that carries
 * lanes for it. So an unplayable lane is RETIRED the first time it is seen,
 * rather than left to look like automation that simply does not work.
 *
 * ⭑ Written against the allow-list rather than against ARP IN's keys, so the
 * next change to it is covered without anyone remembering to come back. */
function dropOrphanSeqLanes() {
    /* ⚠⚠ REFUSE TO RUN AGAINST AN EMPTY TABLE. This function's whole job is
     * deleting user data on the strength of "that key is not automatable", so if
     * SEQ_AUTO_TARGETS were ever empty when it ran — a bundle-order accident of
     * exactly the kind that has bitten this module before
     * ([[module-scope-registration-wiped-by-bundle-order]]) — it would retire
     * EVERY sequencer lane in the project. The table is a module-scope const
     * derived at import and should always be populated; this is the guard that
     * makes "should" not matter. */
    if (Object.keys(SEQ_AUTO_TARGETS).length === 0) return;
    let n = 0;
    for (const k of Array.from(stateByKey.keys())) {
        const sp = k.split(' ');                       /* "<track> <clip> <target>" */
        if (sp.length < 3) continue;
        const target = sp.slice(2).join(' ');
        if (target.indexOf('seq:') !== 0) continue;
        const key = target.split(':')[2];
        if (key && seqAutoAutomatable(key)) continue;  /* still automatable */
        queueSet('t' + sp[0] + '_pa_clear_key', sp[1] + ' ' + target);
        stateByKey.delete(k);
        n++;
    }
    if (n) {
        listGen++;
        console.log('[auto] retired ' + n + ' lane(s) whose parameter is no longer automatable');
    }
}

/* ⚠⚠ THE DSP'S LANE LIST CHANGED WITHOUT A WRITE FROM HERE — so re-read it.
 *
 * Josh, device, 2026-09-12: a clip COPIED to another slot "plays back the
 * automation from clip a but doesn't show it as a lane on the automation window",
 * and a bank reset on the copy "didn't clear the automation" until something else
 * had forced a refresh.
 *
 * `clip_copy` copies the lanes DSP-side (pa_copy_clip), but this module's mirror
 * is only ever fed by pa_list, and nothing asked for it. So the lane played while
 * `stateByKey` had never heard of it — and every gesture that consults the mirror
 * before acting (the bank clears ask automationStateFor first) silently did
 * NOTHING, which is indistinguishable from a broken clear.
 *
 * ⚠ copyClip DID call _markLocalTouch with the comment "dst automation copied
 * DSP-side; re-read to mirror" — but that path refreshes `clipAtHas`, the
 * AFTERTOUCH mirror. Two automation stores, one word, the second time that
 * conflation has bitten today. [[clip-clear-clears-aftertouch-not-parameters]]
 *
 * ⭑ A FLAG, not a read: this is called from on_midi context, where get_param
 * silently returns null — and parseList(null) would mark the list stale while
 * looking like a successful refresh. The tick does the reading. */
export function automationNoteListChangedElsewhere() {
    presenceStale = true;
}

/* ---- THE CARRY FILTER (cross-track clip copy) ---------------------------
 * A copied clip takes its automation with it, re-pointed at the destination
 * track (the DSP's pa_copy_clip). A level (volume, pan, sends) or a dAVEBOx
 * knob means the same thing on any track; a MODULE's parameter does only if
 * the destination has that same module in the same place (Josh, 2026-09-24:
 * not carrying module automation "makes sense", unlike "params constant
 * across the same clip-type"). The rest is cleared after the copy lands and
 * counted in a notice.
 *
 * The lanes are taken from the SOURCE's mirror at the gesture — a read after
 * the copy can fail (pa_list answers null), and a failed read would leave a
 * stranger's parameter playing. The modules are compared on the next TICK:
 * a slot read from inside the MIDI handler that made the gesture returns
 * nothing. A read that fails keeps the lane — never delete what could not
 * be checked. The clears ride the same ordered queue as the copy, so they
 * land after it and inside its undo. */
const carryPending = [];
function moduleCompOf(target) {
    const parts = String(target).split(':');
    if (parts.length < 3 || !/^\d+$/.test(parts[0])) return null;      /* seq:, cc:, at, pb */
    const comp = parts.slice(1, -1).join(':');
    return (comp === 'synth' || /^fx\d+$/.test(comp) || /^midi_fx\d+$/.test(comp)
            || /^move_fx:\d+:fx\d+$/.test(comp)) ? comp : null;
}
export function automationCarryFilter(srcT, srcC, dstT, dstC) {
    if (srcT === dstT) return;
    const lanes = [];
    for (const e of automationEntriesFor(srcT, srcC)) {
        const comp = moduleCompOf(e.target);
        if (comp) lanes.push({ rest: e.target.slice(e.target.indexOf(':') + 1), comp });
    }
    if (lanes.length) carryPending.push({ srcT, dstT, dstC, lanes });
}
function carryTick() {
    while (carryPending.length) {
        const job = carryPending.shift();
        let dropped = 0;
        for (const l of job.lanes) {
            const a = engineLoadedModuleOrNull(job.srcT, l.comp);
            const b = engineLoadedModuleOrNull(job.dstT, l.comp);
            if (a === null || b === null) continue;                 /* could not tell: keep */
            if (a && a === b) continue;                             /* the same module: it carries */
            S.pendingDefaultSetParams.push({ key: 't' + job.dstT + '_pa_clear_key',
                                             val: job.dstC + ' ' + job.dstT + ':' + l.rest });
            dropped++;
        }
        if (dropped) {
            showActionPopupFor(2000, 'AUTOMATION', dropped + (dropped === 1 ? ' LANE' : ' LANES') + ' NOT CARRIED');
            presenceStale = true;
        }
    }
}

export function automationRefreshPresence() {
    const list = host_module_get_param('pa_list');
    if (list !== null && list !== undefined) anyAutomation = !!(list && list.length);
    parseList(list);
    dropOrphanSeqLanes();
}

/* The lane flag bits — PA_FLAG_* in dsp/seq8_param_auto.h. UNLINKED is Link: Off
 * (set = off), so every lane written before Note link reads linked. (2 and 16
 * were Smooth and Punch, retired with pav:1.) */
const FLAG_ACTIVE = 1, FLAG_UNLINKED = 4, FLAG_WRAP_RESET = 8;
/* KEEP (PA_FLAG_KEEP): a lane emptied by Clear and kept — listed with no points. */
const FLAG_KEEP = 32;
const laneLive = (s) => !!s && (s.count > 0 || !!(s.flags & FLAG_KEEP));

/* null = not automated; else { active, wrapReset, linked, count, loop, … }. */
export function automationStateFor(track, clip, target) {
    const s = stateByKey.get(stateKey(track, clip, target));
    if (!laneLive(s)) return null;
    return { active: !!(s.flags & FLAG_ACTIVE),
             wrapReset: !!(s.flags & FLAG_WRAP_RESET),
             linked: !(s.flags & FLAG_UNLINKED),
             count: s.count, loop: s.loop | 0, res: s.res | 0,
             scale: isFinite(s.scale) ? s.scale : 100, lo: s.lo | 0, st: s.st | 0 };
}
/* Every automated target of one clip — the AUTOMATION bank's list. */
export function automationEntriesFor(track, clip) {
    const out = [];
    const pfx = track + ' ' + clip + ' ';
    for (const [k, s] of stateByKey) {
        if (k.indexOf(pfx) !== 0 || !laneLive(s)) continue;
        out.push({ target: k.slice(pfx.length), active: !!(s.flags & FLAG_ACTIVE),
                   wrapReset: !!(s.flags & FLAG_WRAP_RESET),
                   linked: !(s.flags & FLAG_UNLINKED),
                   count: s.count, loop: s.loop | 0, res: s.res | 0, scale: isFinite(s.scale) ? s.scale : 100,
                   lo: s.lo | 0, st: s.st | 0 });
    }
    return out;
}
/* What a target is CALLED on the AUTOMATION list: `Syn>Cutoff`, `FX2>Room
 * Size`, `Lvl>Volume`, `CC 74`, `Aftertouch`. The component's short form is
 * the sound menu's own (one table there, one here, both keyed on the bare id;
 * a Move bus's `move_fx:N:` prefix is the screen's context and is dropped). */
const COMP_SHORT = { synth: 'Syn', fx1: 'FX1', fx2: 'FX2', fx3: 'FX3', fx4: 'FX4',
                     midi_fx1: 'MFX1', midi_fx2: 'MFX2', slot: 'Lvl' };
const LEVEL_NAMES = { volume: 'Volume', pan: 'Pan', send_a: 'Send A', send_b: 'Send B', synth_volume: 'Module Level' };
export function automationTargetLabel(target) {
    const t = String(target || '');
    if (midiTargetIsMidi(t)) return midiTargetName(t);
    if (t.indexOf('seq:') === 0) {
        const key = t.split(':')[2];
        const st = SEQ_AUTO_TARGETS[key];
        return st ? (BANK_SHORT[st.bank] || 'Bank') + '>' + st.label : t;
    }
    if (t.indexOf('mac:') === 0) {
        /* The SnapMorph lane is the KNOB's: "SnapMorph K3". */
        const k = parseInt(t.split(':')[2], 10);
        return MAC_LANE_LABEL + (isFinite(k) ? ' K' + (k + 1) : '');
    }
    const i = t.indexOf(':');
    if (i < 0) return t;
    const slot = parseInt(t.slice(0, i), 10);
    const [comp, key] = splitFullKey(t.slice(i + 1));
    let bare = comp.replace(/^move_fx:\d+:?/, '');
    if (bare === '') bare = 'slot';
    const short = COMP_SHORT[bare] || bare.toUpperCase();
    let name = LEVEL_NAMES[key];
    if (!name && isFinite(slot)) {
        const p = componentMeta(slot, comp)[key];
        name = p && (p.name || p.label);
    }
    return short + '>' + (name || key);
}

/* ⭐ WHERE A LANE LIVES, IN FULL — for the Screen view's lane list, which
 * puts a heading over each run of lanes from one place (Josh, 2026-11-09).
 * `key` is the label's own prefix (Syn, FX1, Lvl, a bank's short name,
 * SnapMorph, MIDI), so a run on the OLED's sorted list is a run here and
 * the order is never changed; `name` names that place in full (the module's
 * declared name, "Levels", the bank's name); `param` is the parameter's own
 * name. A module's name costs a read, so answers are kept for the list
 * generation (a lane added or removed) and a few seconds (a module swapped). */
const COMP_LONG = { fx1: 'FX 1', fx2: 'FX 2', fx3: 'FX 3', fx4: 'FX 4', midi_fx1: 'MIDI FX 1', midi_fx2: 'MIDI FX 2' };
const sourceCache = new Map();
let sourceCacheGen = -1, sourceCacheAt = -1e9;
const SOURCE_TTL_MS = 3000;
function titleWord(s) { s = String(s || ''); return s ? s.charAt(0).toUpperCase() + s.slice(1).toLowerCase() : s; }
export function automationTargetSource(target) {
    const t = String(target || '');
    if (sourceCacheGen !== listGen || S.clockMs - sourceCacheAt > SOURCE_TTL_MS) {
        sourceCache.clear(); sourceCacheGen = listGen; sourceCacheAt = S.clockMs;
    }
    let r = sourceCache.get(t);
    if (r) return r;
    const label = automationTargetLabel(t);
    const gt = label.indexOf('>');
    const param = gt >= 0 ? label.slice(gt + 1) : label;
    if (midiTargetIsMidi(t)) r = { key: 'MIDI', name: 'MIDI', param: label };
    else if (t.indexOf('seq:') === 0) {
        const st = SEQ_AUTO_TARGETS[t.split(':')[2]];
        const bank = st && BANKS[st.bank];
        r = { key: gt >= 0 ? label.slice(0, gt) : label, name: bank && bank.name ? titleWord(bank.name) : (gt >= 0 ? label.slice(0, gt) : label),
              param: (st && st.label) || param };
    } else if (t.indexOf('mac:') === 0) r = { key: MAC_LANE_LABEL, name: MAC_LANE_LABEL, param: label.slice(MAC_LANE_LABEL.length).trim() || label };
    else {
        const i = t.indexOf(':');
        const key = gt >= 0 ? label.slice(0, gt) : label;
        let name = key;
        if (i > 0) {
            const slot = parseInt(t.slice(0, i), 10);
            const [comp] = splitFullKey(t.slice(i + 1));
            let bare = comp.replace(/^move_fx:\d+:?/, '');
            if (bare === '' || isLevelComponent(comp)) name = 'Levels';
            else {
                let id = '';
                try { id = moduleIdOfRaw(engineLoadedModuleOrNull(/^move_fx:/.test(comp) ? 0 : slot, comp)); } catch (e) { id = ''; }
                const mod = id ? engineModuleDisplayName(id) : '';
                const where = COMP_LONG[bare] || '';
                name = mod ? (where ? mod + ' · ' + where : mod) : (where || key);
            }
        }
        r = { key, name, param };
    }
    sourceCache.set(t, r);
    return r;
}
/* A chain slot reports a module id; a bus, the path it was loaded from. */
function moduleIdOfRaw(raw) {
    if (!raw) return '';
    if (raw.indexOf('/') < 0) return raw;
    const parts = raw.split('/').filter(Boolean);
    return parts.length >= 2 ? parts[parts.length - 2] : parts[parts.length - 1];
}
/* A 14-bit value of `target` as the parameter shows it — an enum's option, a
 * number in its own units (a knob cell's formatting), a percentage where no
 * units are known — or null. */
export function automationValueText(target, norm) {
    const tg = String(target || '');
    if (!(norm >= 0)) return null;
    const pct = () => Math.round(Math.max(0, Math.min(16383, norm)) / 16383 * 100) + '%';
    if (midiTargetIsMidi(tg)) return automationWireValue(tg, norm);
    if (tg.indexOf('mac:') === 0) return pct();
    let p;
    if (tg.indexOf('seq:') === 0) {
        const st = SEQ_AUTO_TARGETS[tg.split(':')[2]];
        const w = automationWireValue(tg, norm);
        if (!st || w == null) return pct();
        const pm = BANKS[st.bank] && BANKS[st.bank].knobs && BANKS[st.bank].knobs[st.k];
        if (pm && typeof pm.fmt === 'function' && !st.alt) { try { const s = pm.fmt(Number(w)); if (s != null && s !== '') return String(s); } catch (e) { /* plain number */ } }
        return formatValue({ min: st.min, max: st.max, type: 'int' }, Number(w));
    }
    const i = tg.indexOf(':');
    if (i < 0) return pct();
    const slot = parseInt(tg.slice(0, i), 10);
    const [comp, key] = splitFullKey(tg.slice(i + 1));
    if (!isFinite(slot)) return pct();
    p = paramMeta(slot, comp, key);
    const w = automationWireValue(tg, norm);
    if (!p || w == null) return pct();
    const opts = Array.isArray(p.options) ? p.options : null;
    if (opts && opts.length) { const k = Math.round(Number(w)); return opts[k] != null ? String(opts[k]) : String(w); }
    const min = typeof p.min === 'number' ? p.min : 0, max = typeof p.max === 'number' ? p.max : 1;
    /* a plain 0..1 amount with no unit reads as a percentage, not "0.62" */
    if (!p.unit && p.type !== 'int' && max - min <= 1 && max > min) return Math.round((Number(w) - min) / (max - min) * 100) + '%';
    const s = formatValue({ min, max, type: p.type }, Number(w));
    return p.unit ? s + ' ' + p.unit : s;
}

/* A write the DSP answers with a staged value (a rest on deactivate/clear):
 * keep draining for a moment even if the transport is stopped, and re-read
 * the list once the write has crossed. */
let listStale = false;
function expectStaged() { stopGrace = STOP_GRACE_TICKS; listStale = true; }
/* How long a stale presence may wait for the gate (gestures / writes / a
 * queued clear) before the refresh runs regardless. */
const PRESENCE_HOLD_MS = 1500;
let presenceHeldSince = 0;
export function automationPresenceStaleForTest() { return presenceStale || listStale; }

/* Every automation write goes through JS, so JS always knows when the first
 * one appears; P3's record and lock paths call this. */
export function automationNoteWrite() { anyAutomation = true; }

export function automationPresentForTest() { return anyAutomation; }

/* How many clip ticks one STEP of the row the user is looking at spans — the
 * unit a held-step lock is written in and a step is cleared in. A drum track's
 * step row is its ACTIVE LANE (S.drumLaneTPS), not the track's own clip, which
 * drum edits never touch: a lock written in that clip's 24 landed on the wrong
 * step at any other lane resolution (2026-09-11, with the drum clock fix —
 * the DSP's step map, tN_cC_pa_steps, uses the same lane). */
export function automationStepTicks(track, clip) {
    if (S.trackPadMode[track] === PAD_MODE_DRUM) return S.drumLaneTPS[track] || 24;
    return (S.clipTPS[track] && S.clipTPS[track][clip]) || 24;
}

/* ⭐ A LANE'S CYCLE — the one source of truth for "how long does this
 * automation loop, and on what grid" (Josh, 2026-09-24: every row shows it,
 * and the AUTO bank's grid, paging, page bar and playhead follow it).
 *
 *   { off, len, tps, pages, text, follows }
 *     off / len  — the window, in STEPS of `tps` ticks (off = first step)
 *     pages      — ceil(len / 16), the step-button pages it spans
 *     text       — the value column: "4 BAR", "13 ST", "13 ST/32", or
 *                  "CLIP" when the lane follows its clip
 *     follows    — true when the lane has no Loop of its own
 *
 * A lane with its own Loop is that window; one without follows the clip (a
 * melodic clip's loop window, or — today, on a drum track — the selected
 * pad's, which is what the step row and `_pa_steps` already use). When drum
 * automation gets per-lane cycles, only this function changes. Null for a
 * target the owner does not know. */
export function rowCycle(track, clip, target) {
    const s = stateByKey.get(stateKey(track, clip, target));
    if (!s) return null;
    return cycleOf(track, clip, s.loop | 0, s.lo | 0, s.st | 0);
}

/* The geometry behind rowCycle, for a lane whose own Loop is `loop` ticks
 * from `lo`, on a step of `st` ticks (0 = the clip's / pad's step). A drum
 * lane always has one (its CYCLE, set from the pad it was recorded on); a
 * lane with loop 0 follows the clip, or the selected pad before a drum lane
 * has been written. */
function cycleOf(track, clip, loop, lo, st) {
    let tps = automationStepTicks(track, clip);
    let off, len, follows;
    if (loop > 0) {
        if (st > 0) tps = st;
        off = Math.round((lo | 0) / tps); len = Math.max(1, Math.round(loop / tps)); follows = false;
    } else if (S.trackPadMode[track] === PAD_MODE_DRUM) {
        off = S.drumLaneLoopStart[track] | 0; len = S.drumLaneLength[track] || 16; follows = true;
    } else {
        off = (S.clipLoopStart[track] && S.clipLoopStart[track][clip]) | 0;
        len = (S.clipLength[track] && S.clipLength[track][clip]) || 16; follows = true;
    }
    return { off, len, tps, pages: Math.max(1, Math.ceil(len / 16)),
             text: follows ? 'CLIP' : cycleText(len, tps), follows };
}

/* The length a recording onto `target` runs over, always as a length — the
 * record notice exists because a set full of lanes at different lengths is
 * hard to keep in your head, so "CLIP" would answer nothing. A target with no
 * lane yet follows the clip (or pad) like any new lane. */
export function recordCycleText(track, clip, target) {
    const s = stateByKey.get(stateKey(track, clip, target));
    const cy = s ? cycleOf(track, clip, s.loop | 0, s.lo | 0, s.st | 0) : cycleOf(track, clip, 0, 0, 0);
    return cycleText(cy.len, cy.tps);
}

/* The step unit's name when it is not 1/16 — a step of `tps` ticks is a
 * 1/(384/tps) note (96 ticks per beat). */
const STEP_UNIT = { 12: '/32', 48: '/8', 96: '/4', 192: '/2', 384: '/1' };
/* "4 BAR" when the cycle is whole bars (16 sixteenths each), else its length
 * in its OWN steps, with the unit when it is not 1/16: "13 ST", "13 ST/32".
 * Never fractional bars: "0.81 BAR" says nothing about the grid. */
export function cycleText(steps, tps) {
    const ticks = steps * tps;
    if (ticks > 0 && ticks % 384 === 0) return (ticks / 384) + ' BAR';
    return steps + ' ST' + (tps === 24 ? '' : (STEP_UNIT[tps] || ''));
}

/* The mixer levels publish no chain_params — they are host strip state, not
 * a module's parameters — so their ranges are declared here, once, in the
 * host's own units: a slot or bus Volume is a 0..4 gain (unity 1), Pan 0..1
 * (centre 0.5), the sends 0..1, Module Level a 0..4 gain like Volume. These
 * are the SOUND + CONFIG bank's knobs (Josh, 2026-09-02), and the same keys
 * the host routes for `slot:` and `move_fx:N:`. */
const LEVEL_META = {
    volume:       { key: 'volume',       type: 'float', min: 0, max: 4, step: 0.01 },
    pan:          { key: 'pan',          type: 'float', min: 0, max: 1, step: 0.01 },
    send_a:       { key: 'send_a',       type: 'float', min: 0, max: 1, step: 0.01 },
    send_b:       { key: 'send_b',       type: 'float', min: 0, max: 1, step: 0.01 },
    synth_volume: { key: 'synth_volume', type: 'float', min: 0, max: 4, step: 0.01 },
    /* the channel strip (ui_strip.mjs): the EQ gains straddle 0 dB, so a lane
     * draws them bipolar around it (automationBipolarCenter) */
    eq_low:       { key: 'eq_low',       type: 'float', min: -15, max: 15, step: 0.1 },
    eq_mid:       { key: 'eq_mid',       type: 'float', min: -15, max: 15, step: 0.1 },
    eq_mid_freq:  { key: 'eq_mid_freq',  type: 'float', min: 0, max: 1, step: 0.005 },
    eq_high:      { key: 'eq_high',      type: 'float', min: -15, max: 15, step: 0.1 },
    comp:         { key: 'comp',         type: 'float', min: 0, max: 1, step: 0.01 },
};
function isLevelComponent(comp) {
    return comp === 'slot' || /^move_fx:[0-9]+$/.test(comp);
}
const MAC_META = Object.freeze({});
export const MAC_LANE_LABEL = 'SnapMorph';

/* chain_params for one component, fetched once. Costs a round-trip the first
 * time a parameter on that component is automated, then nothing. The mixer
 * components never round-trip: their metadata is LEVEL_META. */
function componentMeta(slot, comp) {
    /* A SEQUENCER target ("seq:<track>:<key>"): davebox's own bank knobs;
     * their ranges are declared in SEQ_AUTO_TARGETS, never fetched. */
    if (slot === 'seq') return SEQ_AUTO_TARGETS;
    /* A SNAPMORPH lane ("mac:<track>:<knob>"): the knob's own 0..1 position,
     * no metadata to fetch — the empty table makes normValue take the plain
     * 0..1 path (a morph is an amount: its lane glides). */
    if (slot === 'mac') return MAC_META;
    const id = slot + ':' + comp;
    let m = metaCache.get(id);
    if (m) return m;
    if (isLevelComponent(comp)) { metaCache.set(id, LEVEL_META); return LEVEL_META; }
    /* ⚠ A FAILED read must NOT be cached forever — only a read that actually
     * parsed gets remembered. Otherwise a component visited before its chain
     * was ready (or during a dropped round-trip) is stuck at {} (a plain 0..1
     * float) for the rest of the session, with no way to retry. */
    let raw;
    try { raw = shadow_get_param(slot, comp + ':chain_params'); }
    catch (e) { return {}; /* not cached: retry next visit */ }
    if (raw === null || raw === undefined || raw === '?') return {}; /* not cached: retry next visit */
    let parsed;
    try { parsed = JSON.parse(raw || '[]'); }
    catch (e) { return {}; /* not cached: retry next visit */ }
    m = {};
    /* ⚠⚠ THE HIERARCHY TOO, chain_params winning. A module may declare a
     * parameter ONLY in its ui_hierarchy — DR32's synth engine pads (`e8_decay` 0..127, `sm_decay` 10..2000 ms …) are in no
     * chain_params. With no metadata a value was read as 0..1, so every Decay
     * of 1 or more recorded as the top (16383) and played back as "1": every
     * lock the same. Engine keys also took a WRONG range by the suffix rule
     * (`sm_cutoff` matched `cutoff`), which the exact bare key now beats. */
    hierParams(slot, comp, m);
    for (const p of (parsed || [])) {
        if (p && p.key) m[p.key] = p;
    }
    metaCache.set(id, m);
    return m;
}
/* Every inline parameter object a module's served ui_hierarchy declares, by
 * its bare key (a child level's keys are bare; paramMeta matches
 * `pad5_e8_decay` to `e8_decay`). A failed read adds nothing. */
function hierParams(slot, comp, m) {
    let h;
    try {
        const raw = shadow_get_param(slot, comp + ':ui_hierarchy');
        if (!raw || raw === '?') return;
        h = JSON.parse(raw);
    } catch (e) { return; }
    const lv = h && h.levels;
    if (!lv || typeof lv !== 'object') return;
    for (const name in lv) {
        const ps = lv[name] && lv[name].params;
        if (!Array.isArray(ps)) continue;
        for (const p of ps)
            if (p && typeof p === 'object' && typeof p.key === 'string' && p.key &&
                    (p.type || typeof p.min === 'number' || Array.isArray(p.options)) && !m[p.key]) m[p.key] = p;
    }
}

/* One parameter's metadata. A REPEATED element's key (DR32's
 * `pad3_transpose`, minijv's `sram_part_0_partlevel`) is not in chain_params,
 * which publishes the BARE key (`transpose`) — see childSpec in ui_discover.
 * Missing that turned an int -48..48 into a 0..1 float, so a recorded
 * Transpose played back as 0 or 1 semitone (device, 2026-09-25). The exact
 * key wins; otherwise the longest bare key the full key ends with, after an
 * "_" and an element index. */
function paramMeta(slot, comp, key) {
    const m0 = componentMeta(slot, comp);
    let p = paramMetaIn(m0, key);
    /* A MISS RE-READS ONCE: DR32 serves an engine's pages only while the kit
     * uses that engine, so a pad switched to a new engine after the first
     * read has keys the cached copy never had. Once per key, until the cache
     * is dropped, so a key that truly has none costs one read, not one a push. */
    const id = slot + ':' + comp;
    /* "known" = the key itself or its bare key (past the element prefix,
     * `pad5_` / `sram_part_0_`) — a suffix match alone is not: `sm_cutoff`
     * would take `cutoff`'s range until its engine's page is read */
    const bare = key.replace(/^.*?\d+_/, '');
    if ((p && (m0[key] || m0[bare])) || slot === 'seq' || slot === 'mac' || isLevelComponent(comp) || !metaCache.has(id)) return p;
    const mk = id + '|' + key;
    if (metaMissReread.has(mk)) return p;
    metaMissReread.add(mk);
    const was = metaCache.get(id);
    metaCache.delete(id);
    p = paramMetaIn(componentMeta(slot, comp), key);
    if (!metaCache.has(id)) metaCache.set(id, was);   /* the re-read failed: keep what we had */
    return p;
}
function paramMetaIn(m, key) {
    if (m[key]) return m[key];
    let best = '';
    for (const k in m) {
        const cut = key.length - k.length - 1;
        if (cut > 0 && k.length > best.length && key.charCodeAt(cut) === 95 /* _ */ &&
                key.endsWith(k) && /\d/.test(key.slice(0, cut))) best = k;
    }
    return best ? m[best] : undefined;
}

/* Is `key` one of the component's published parameters (chain_params)? A
 * module's own screen also writes private keys — 9W9's silent-select window,
 * its lane-mute mask — and those are not automation targets. */
export function automationIsParam(slot, comp, key) {
    return !!paramMeta(slot, comp, key);
}

/* 14-bit normalized -> the string the parameter actually takes.
 *
 * The DSP stores automation normalized because only JS has the metadata that
 * says what a parameter's units are; this is where that knowledge is applied. */
function wireValue(slot, comp, key, norm) {
    const t = Math.max(0, Math.min(16383, norm)) / 16383;
    const p = paramMeta(slot, comp, key);
    if (!p) return String(Math.round(t * 100) / 100);      /* assume 0..1 */

    if (p.type === 'enum' && Array.isArray(p.options) && p.options.length) {
        return String(Math.round(t * (p.options.length - 1)));
    }
    const min = (typeof p.min === 'number') ? p.min : 0;
    const max = (typeof p.max === 'number') ? p.max : 1;
    const v = min + (max - min) * t;
    if (p.type === 'int') return String(Math.round(v));
    /* Quantize to the parameter's own step, so a value the UI can never show
     * is never written either. */
    const step = (typeof p.step === 'number' && p.step > 0) ? p.step : 0.01;
    const q = Math.round((v - min) / step) * step + min;
    return String(Math.round(q * 1e6) / 1e6);
}

/* A 14-bit value of `target` in the parameter's own units, as a string — what
 * a knob cell shows — or null when the target has no such form. */
export function automationWireValue(target, norm) {
    const tg = String(target);
    if (midiTargetIsMidi(tg)) {
        const n = Math.max(0, Math.min(16383, norm | 0));
        return String(tg === 'pb' ? n : Math.round(n * 127 / 16383));
    }
    const pr = pushPair(tg, norm);
    return pr && pr.val != null ? String(pr.val) : null;
}

/* "<slot>:<comp>:<key>" -> { slot, key, val } in the parameter's own units.
 * Bus levels ("bus:<n>:<field>") are the other shape; anything else is null
 * rather than guessed at. */
function pushPair(target, norm) {
    let m = target.split(':');
    if (m.length === 3 && m[0] === 'seq') {
        /* A sequencer param: applied by davebox itself (seqApplier), through
         * the bank's own write path — not a chain SET. */
        const track = parseInt(m[1], 10);
        if (isNaN(track) || !SEQ_AUTO_TARGETS[m[2]]) return null;
        return { slot: 'seq', track, key: m[2], val: wireValue('seq', m[1], m[2], norm), seq: true };
    }
    if (m.length === 3 && m[0] === 'mac') {
        /* A SnapMorph lane: the knob's position, applied by davebox's morph
         * engine (macApplier), which writes the chain itself. */
        const track = parseInt(m[1], 10), knob = parseInt(m[2], 10);
        if (isNaN(track) || isNaN(knob)) return null;
        return { slot: 'mac', track, knob, v: Math.max(0, Math.min(16383, norm)) / 16383, mac: true };
    }
    if (m.length >= 3 && m[0] !== 'bus') {
        /* The component is everything between the slot and the LAST colon: a
         * bus block is "move_fx:2:fx3", a send block "send_fx:a:fx1" — the
         * metadata lives at "<component>:chain_params", and a key never
         * carries a colon (child prefixes use "_"). */
        const slot = parseInt(m[0], 10);
        const comp = m.slice(1, -1).join(':');
        const key  = m[m.length - 1];
        if (isNaN(slot)) return null;
        return { slot, key: comp + ':' + key, val: wireValue(slot, comp, key, norm) };
    }
    if (m.length >= 3 && m[0] === 'bus') {
        const bus = parseInt(m[1], 10);
        const field = m.slice(2).join(':');
        if (isNaN(bus)) return null;
        const t = Math.max(0, Math.min(16383, norm)) / 16383;
        return { slot: 0, key: moveBusComp(bus) + ':' + field, val: String(Math.round(t * 1e4) / 1e4) };
    }
    return null;
}

/* The chain slot a target's value is written to, as a string — what
 * pa_unresolve takes. Bus levels live on slot 0 (pushPair). null: no slot. */
function resolveSlotOf(target) {
    const m = String(target).split(':');
    if (m[0] === 'bus') return '0';
    return /^\d+$/.test(m[0]) ? m[0] : null;
}

/* How the ENGINE should write `target`: "<slot> <chain key> <kind> <min> <max>
 * <step>" — kind 0 float, 1 int, 2 enum (max = last option index). The same
 * arithmetic as wireValue, stated instead of performed.
 *   null      = cannot be described (mac:, a key the module does not
 *               publish — wireValue would be guessing 0..1): stays on the ring
 *   undefined = not yet: its component's metadata has not been read
 * `budget.fetch` is how many component reads this call may still make. */
function resolveDescriptor(target, budget) {
    const m = String(target).split(':');
    if (m.length < 3 || m[0] === 'seq' || m[0] === 'mac') return null;
    if (m[0] === 'bus') {
        const bus = parseInt(m[1], 10);
        if (isNaN(bus)) return null;
        /* pushPair: the 0..1 position to four decimals. */
        return '0 ' + moveBusComp(bus) + ':' + m.slice(2).join(':') + ' 0 0 1 0.0001';
    }
    const slot = parseInt(m[0], 10);
    if (isNaN(slot)) return null;
    const comp = m.slice(1, -1).join(':');
    const key  = m[m.length - 1];
    if (!isLevelComponent(comp) && !metaCache.has(slot + ':' + comp)) {
        if (budget.fetch <= 0) return undefined;
        budget.fetch--;
        componentMeta(slot, comp);                       /* one blocking read, cached if it parsed */
        if (!metaCache.has(slot + ':' + comp)) return undefined;
    }
    const p = paramMeta(slot, comp, key);
    if (!p) return null;
    const head = slot + ' ' + comp + ':' + key + ' ';
    if (p.type === 'enum' && Array.isArray(p.options) && p.options.length)
        return head + '2 0 ' + (p.options.length - 1) + ' 0';
    const min = (typeof p.min === 'number') ? p.min : 0;
    const max = (typeof p.max === 'number') ? p.max : 1;
    if (!(max >= min)) return null;
    if (p.type === 'int') return head + '1 ' + min + ' ' + max + ' 0';
    const step = (typeof p.step === 'number' && p.step > 0) ? p.step : 0.01;
    return head + '0 ' + min + ' ' + max + ' ' + step;
}

/* Does `target`'s lane STEP (a choice: never glides) — as the engine decides
 * it (pa_target_stepped): a sequencer key by its table, a chain parameter by
 * the description it was resolved with (an enum, or an int spanning at most
 * one). False when unknown, which draws it as a glide. No read. */
export function automationTargetStepped(target) {
    const m = String(target).split(':');
    if (m[0] === 'seq') { const d = SEQ_AUTO_TARGETS[m[2]]; return !!(d && d.stepped); }
    const d = resolved.get(String(target));
    if (!d) return false;
    const f = d.split(' ');
    const kind = +f[2], min = +f[3], max = +f[4];
    return kind === 2 || (kind === 1 && max - min <= 1);
}

/* Every listed target the engine could be writing itself, described to it.
 * Runs only when the list or the metadata changed; at most ONE component read
 * a tick (each is a blocking round trip). */
function resolveTick() {
    if (resolveOff || !resolveStale || S.tickCount < resolveRetryAt) return;
    const budget = { fetch: 1 };
    let retry = false, sent = false;
    const seen = new Set();
    for (const k of stateByKey.keys()) {
        const target = k.slice(k.lastIndexOf(' ') + 1);
        if (seen.has(target)) continue;
        seen.add(target);
        if (resolved.has(target) || unresolvable.has(target) || midiTargetIsMidi(target)) continue;
        if (isSeqTarget(target)) continue;               /* the engine's own: nothing to describe */
        const d = resolveDescriptor(target, budget);
        if (d === undefined) { retry = true; continue; }
        if (d === null) { unresolvable.add(target); continue; }
        queueSet('pa_resolve', target + ' ' + d);
        resolved.set(target, d);
        sent = true;
    }
    resolveGen++;
    resolveStale = retry;
    if (retry) resolveRetryAt = S.tickCount + RESOLVE_RETRY_TICKS;
    /* What was staged before the engine heard this is still in the ring. */
    if (sent) { ringForce = RING_FORCE_TICKS; resolveGrace = RING_FORCE_TICKS; }
}

/* Is there anything the ring could be carrying? A listed target the engine
 * does not write itself, a resolution still owed, or a forced window. */
function ringNeeded() {
    if (resolveOff || ringForce > 0 || resolveStale) return true;
    const gen = listGen * 100003 + resolveGen;
    if (ringNeedCache.gen === gen) return ringNeedCache.val;
    let need = false;
    for (const k of stateByKey.keys()) {
        const target = k.slice(k.lastIndexOf(' ') + 1);
        if (midiTargetIsMidi(target)) continue;          /* the engine emits those */
        if (isSeqTarget(target)) continue;               /* ...and applies those */
        if (!resolved.has(target)) { need = true; break; }
    }
    ringNeedCache = { gen, val: need };
    return need;
}
export function automationResolvedForTest(target) { return resolved.has(target) ? resolved.get(target) : null; }
export function automationRingNeededForTest() { return ringNeeded(); }

/* The poll asks the engine whether a staged value is waiting (pa_ring_any)
 * when the per-tick drain is closed — so the day the engine stages something
 * we thought it would write (a refusal, its per-block cap), it is found within
 * a poll instead of never. */
export function automationWantsRingCheck() {
    return anyAutomation && !ringNeeded();
}
export const AUTOMATION_RING_KEY = 'pa_ring_any';

/* Who MIRRORS a sequencer lane's value on the screen: davebox's bank-knob
 * mirror (ui_sound registers it) — (track, key, intValue). It writes nothing
 * to the engine: the engine applied the value itself, at the tick. */
let seqApplier = null;
export function automationRegisterSeqApply(fn) { seqApplier = fn; }

/* THE SCREEN FOLLOWS THE ENGINE'S BANK KNOBS (pa_seq_vals).
 *
 * A sequencer lane's values used to come by the ring and be WRITTEN from here
 * — a tick and a frame after the engine worked them out, one step late on
 * anything a note is made with. The engine applies them now; what is left for
 * this side is to show them. So while the transport runs (and for a couple of
 * polls after it stops or a clip changes — the resting values land then) the
 * POLL carries one key: every driving sequencer lane's current value, on each
 * track's playing clip. The screen is at most a poll behind the sound; it no
 * longer costs a read every tick.
 *
 * A target under a hand is left alone: the hand's own write is the newer one. */
export const AUTOMATION_SEQ_KEY = 'pa_seq_vals';
let seqMirrorGrace = 0;
const SEQ_MIRROR_GRACE_TICKS = POLL_INTERVAL * 2;
let seqListedCache = { gen: -1, val: false };
function seqListed() {
    if (seqListedCache.gen === listGen) return seqListedCache.val;
    let any = false;
    for (const k of stateByKey.keys())
        if (isSeqTarget(k.slice(k.lastIndexOf(' ') + 1))) { any = true; break; }
    seqListedCache = { gen: listGen, val: any };
    return any;
}
export function automationWantsSeqVals() {
    return anyAutomation && (S.playing || seqMirrorGrace > 0) && seqListed();
}
function seqMirrorApply(raw) {
    if (!raw || !seqApplier) return;
    for (const line of raw.split('\n')) {
        const m = line.split(' ');
        if (m.length !== 3) continue;
        const track = parseInt(m[0], 10), val = parseInt(m[2], 10);
        if (isNaN(track) || isNaN(val)) continue;
        if (gestures.has(gestureKey(track, 'seq:' + track + ':' + m[1]))) continue;        /* touch wins */
        seqApplier(track, m[1], val);
    }
}
/* ...and a staged SNAPMORPH position: ui_snapmorph's applier — (track, knob,
 * v 0..1). ⚠ Registered from init() like the seq applier, for the same
 * bundle-order reason. */
let macApplier = null;
export function automationRegisterMacApply(fn) { macApplier = fn; }

/* The drain: ONE bulk GET carrying the staged values and the three flags the
 * DSP can only report. */
const DRAIN_KEYS = ['pa_pending', 'pa_store_full', 'pa_ring_dropped', 'pa_owner_conflict'];
/* pa_store_full reason codes — PA_FULL_* in dsp/seq8_param_auto.h. */
export const AUTOMATION_FULL_REASONS = {
    1: 'too many lanes (160)',      /* PA_MAX_ENTRIES: (track, clip, param) triples */
    2: 'too many params (64)',      /* PA_MAX_TARGETS: distinct parameters in the project */
    3: 'lane full (512 points)',    /* PA_ENTRY_POINTS */
    4: 'too many hands (8)',        /* PA_LIVE_MAX per track */
};
const FLAG_KEYS  = DRAIN_KEYS.slice(1);

function takeFlags(vals, offset) {
    /* `full` is a REASON code since 2026-09-05 (1 pool, 2 targets, 3 points, 4
     * hands), not a bit — a refused write used to be one console line. */
    const f = { full: parseInt(vals[offset] || '0', 10) || 0, dropped: vals[offset + 1] === '1',
                owner: parseInt(vals[offset + 2] || '0', 10) || 0 };
    /* Sticky until reported: a flag seen on one drain and reported on a later
     * poll must not be lost to a drain in between. */
    if (!lastFlags) lastFlags = f;
    else { if (f.full) lastFlags.full = f.full; lastFlags.dropped = lastFlags.dropped || f.dropped;
           if (f.owner) lastFlags.owner = f.owner; }
}

/* Does the tick's prefetch need to carry the drain keys this tick? Asked by
 * tickPrefetch before it reads, so the drain rides the tick's ONE round-trip
 * instead of making its own. */
export function automationWantsDrain() {
    if (!anyAutomation) return false;
    if (!(S.playing || stopGrace > 0 || pending.size > 0)) return false;
    /* ...and only while the ring can be carrying something: with every target
     * resolved the engine writes them all itself, and reading an empty ring
     * every tick is a round trip a playing session does not need. */
    return pending.size > 0 || ringNeeded();
}

function drain() {
    /* The prefetch carried them (automationWantsDrain said so); dget answers
     * from it. If it did not — a caller outside the tick — dget reads them. */
    const vals = DRAIN_KEYS.map(dget);
    lastDrainTick = S.tickCount;
    if (vals.some(v => v === null || v === undefined)) return;
    takeFlags(vals, 1);
    const raw = vals[0];
    if (!raw || !raw.length) return;
    for (const line of raw.split('\n')) {
        if (!line.length) continue;
        const sp = line.lastIndexOf(' ');
        if (sp <= 0) continue;
        const target = line.slice(0, sp);
        const val = parseInt(line.slice(sp + 1), 10);
        if (isNaN(val)) continue;
        pending.set(target, val);       /* newest wins */
        /* A target we believe the engine writes itself came by the ring: the
         * engine does not hold that resolution (it was reset under us), or
         * refuses the write. Describe it again — a few times, then leave it
         * to the ring for good rather than re-send on every drain. */
        if (resolved.has(target) && resolveGrace <= 0) {
            const n = (ringHeals.get(target) || 0) + 1;
            ringHeals.set(target, n);
            resolved.delete(target);
            if (n >= RING_HEAL_MAX) unresolvable.add(target);
            else resolveStale = true;
            resolveGen++;
        }
    }
}

/* The module writes: one bulk SET, in order. A request the host refused
 * (timed out) is kept whole at the front for the next tick. */
function flushModuleWrites() {
    if (!moduleWrites.length) return;
    const batch = moduleWrites.slice(0, BULK_MAX_PAIRS);
    const ok = host_module_set_params(bulkPairs(batch));
    if (!ok) { console.log('[auto] bulk SET refused (' + batch.length + ' pairs) — retrying next tick'); return; }   /* same order */
    moduleWrites = moduleWrites.slice(batch.length);
    liveSlot = new Map();                    /* indices are stale either way */
    for (let i = 0; i < moduleWrites.length; i++)
        if (moduleWrites[i][2]) liveSlot.set(moduleWrites[i][2], i);
}

/* The pushes: pending values grouped by slot, one bulk SET per slot, at most
 * PUSH_REQUESTS_PER_TICK slots a tick. What does not go stays pending with
 * only its newest value. */
function pushPending() {
    if (!pending.size) return;
    const bySlot = new Map();               /* slot -> [[key,val,target,norm]...] */
    for (const [target, norm] of pending) {
        if (gestureOn(target)) { pending.delete(target); continue; }   /* touch wins */
        const p = pushPair(target, norm);
        if (!p) { pending.delete(target); continue; }
        if (p.seq) {
            /* The engine applies these itself and never stages them; one that
             * turns up here anyway is shown, not written. */
            pending.delete(target);
            if (seqApplier) seqApplier(p.track, p.key, parseInt(p.val, 10));
            continue;
        }
        if (p.mac) {
            /* A SnapMorph position: the morph engine writes the chain (its
             * own bulk SET, transient). */
            pending.delete(target);
            if (macApplier) macApplier(p.track, p.knob, p.v);
            continue;
        }
        let arr = bySlot.get(p.slot);
        if (!arr) { arr = []; bySlot.set(p.slot, arr); }
        if (arr.length >= BULK_MAX_PAIRS) continue;      /* this slot's next request, next tick */
        arr.push([p.key, p.val, target, norm]);
    }
    let requests = 0;
    for (const [slot, arr] of bySlot) {
        if (requests >= PUSH_REQUESTS_PER_TICK) break;
        requests++;
        for (const e of arr) pending.delete(e[2]);
        /* TRANSIENT: playback values, not edits. Without the flag every push
         * re-dirtied the slot, and the host's autosave then serialized the
         * whole slot on the SPI thread at its deferral cap for as long as
         * the transport ran (a 300 ms stall, the playhead sticking on one
         * step) — and wrote the mid-sweep value to disk as the resting one. */
        const ok = shadow_set_params(slot, 'chain:', bulkPairs(arr.map(e => [e[0], e[1]])), true);
        /* Refused (timed out): the DSP has recorded these as sent and will not
         * stage them again, so they must stay with us. Nothing newer can have
         * arrived since the delete — new values only land in the drain. */
        if (!ok) for (const e of arr) pending.set(e[2], e[3]);
    }
}

/* Called once per tick, in this order: gestures age; the module hears what
 * the hand did (one write); the DSP's staged values are drained (one read);
 * the chain slots get them (one write per slot). */
/* ⚠⚠ A CLIP CHANGE STAGES VALUES NOBODY WAS DRAINING (Josh, device, 2026-09-12:
 * "automation filter sweep on clip a. when i switch to clip b the filter value is
 * at the point it was on clip a when switched").
 *
 * The DSP releases the outgoing clip's lanes back to their resting values and
 * STAGES them on the ring (pa_release_track). But the drain below runs only when
 * the transport is playing, within the stop grace, or something is already
 * pending — and a clip change is none of those. So the resting values sat in the
 * ring until the next Play, and the parameter stayed wherever the old clip's
 * playhead left it.
 *
 * ⭑ Detected HERE rather than at the gesture, for two reasons: `launch_clip` has
 * six call sites, and the switch that matters most is not a gesture at all — a
 * queued clip becomes active on the DSP's own launch boundary while playing, and
 * JS only ever learns of it through this mirror. One watcher covers both. */
let lastClipSeen = null;
function clipChanged() {
    const now = S.trackActiveClip;
    if (!now) return false;
    if (!lastClipSeen) { lastClipSeen = now.slice(); return false; }
    let changed = false;
    for (let t = 0; t < now.length; t++) {
        if (lastClipSeen[t] !== now[t]) { lastClipSeen[t] = now[t]; changed = true; }
    }
    return changed;
}
export function automationForgetClipsForTest() { lastClipSeen = null; }

export function automationTick() {
    if (carryPending.length) carryTick();
    gesturesTick();
    resolveTick();              /* before the flush: its writes go out this tick */
    flushModuleWrites();
    /* ⚠ NOT while a pa-clear write is still queued — see queuedClearOutstanding.
     * The flags stay SET, so the refresh happens on the first tick after the
     * write has actually gone out, reading a DSP that agrees with the mirror. */
    if (presenceStale || listStale) {
        const clear = !gestures.size && !moduleWrites.length && !queuedClearOutstanding();
        /* ⚠ A refresh held back FOREVER is a lane that plays and is never
         * listed (Josh, device, 2026-09-13: a retrospectively captured
         * SnapMorph lane "plays back but doesn't show on the automation
         * bank"). The gate above waits for the mirror and the DSP to agree —
         * a moment, never a minute. Past PRESENCE_HOLD_MS the refresh runs
         * anyway and the log names what was holding it, so the mechanism is
         * on record rather than inferred. */
        if (!presenceHeldSince) presenceHeldSince = S.clockMs;
        const heldMs = S.clockMs - presenceHeldSince;
        if (clear || heldMs > PRESENCE_HOLD_MS) {
            if (!clear) console.log('[auto] presence refresh forced after ' + Math.round(heldMs) + ' ms — held by gestures=' +
                                    JSON.stringify(Array.from(gestures.keys())) + ' writes=' + moduleWrites.length +
                                    ' clearQueued=' + (queuedClearOutstanding() ? 1 : 0));
            presenceStale = false; listStale = false; presenceHeldSince = 0;
            automationRefreshPresence();
        }
    } else presenceHeldSince = 0;
    /* Nothing to drain unless this project has automation AND the transport is
     * running: staging only happens on a playing clip. Both are already-known
     * flags, so the common case costs nothing at all. */
    if (!anyAutomation) { if (pending.size) pending.clear(); return; }
    const switched = clipChanged();
    /* The bank-knob mirror: on the poll that carried it. */
    if (switched || S.playing) seqMirrorGrace = SEQ_MIRROR_GRACE_TICKS;
    else if (seqMirrorGrace > 0) seqMirrorGrace--;
    if (tickWants(AUTOMATION_SEQ_KEY)) seqMirrorApply(dget(AUTOMATION_SEQ_KEY));
    /* The stop EDGE stages too — the resting values — and S.playing has
     * already flipped by the time this sees it. Keep draining for a few ticks
     * past the edge so what the stop produced is pushed, not left in the ring
     * for the next Play to find. */
    /* A clip change opens the drain window even when stopped — see clipChanged. */
    if (switched) stopGrace = STOP_GRACE_TICKS;
    if (S.playing) stopGrace = STOP_GRACE_TICKS;
    else if (stopGrace > 0) stopGrace--;
    else if (!pending.size) return;

    /* The engine reports a staged value on the poll while the drain is closed. */
    if (tickWants(AUTOMATION_RING_KEY) && dget(AUTOMATION_RING_KEY) === '1') ringForce = POLL_INTERVAL + RING_FORCE_TICKS;
    /* Drain when this tick's prefetch carried the ring (it asked
     * automationWantsDrain before anything above ran, and the flags it read
     * clear on read, so a carried answer is always taken) — or when the ring
     * is needed and nothing carried it (a caller outside the tick). */
    if (tickWants(DRAIN_KEYS[0]) || ringNeeded()) drain();
    if (ringForce > 0) ringForce--;
    if (resolveGrace > 0) resolveGrace--;
    pushPending();
}

/* Diagnostics the DSP can only report, surfaced where a person can see them.
 * All clear on read, so each new occurrence is reported once. Returns popup
 * lines for the one a person must act on, or null — the caller owns the
 * popup, so this module stays free of the screen. */
/* The flags are wanted on a poll when automationPollWarnings would read them:
 * the tick's prefetch carries them then, so they cost no round trip of their
 * own. None at all for a project that has no automation and no hand on a
 * knob: the flags can only be raised by a write or a load, both visible here. */
export function automationWantsFlags() {
    return !!(anyAutomation || gestures.size || moduleWrites.length || presenceStale);
}
export const AUTOMATION_FLAG_KEYS = FLAG_KEYS;

export function automationPollWarnings() {
    /* The drain already carried the flags this poll window; otherwise this
     * tick's prefetch did (they clear on read, so a prefetched answer must be
     * taken whatever has changed since); otherwise one bulk GET. */
    if (lastDrainTick !== S.tickCount && tickWants(FLAG_KEYS[0])) {
        takeFlags(FLAG_KEYS.map(dget), 0);
    } else if (automationWantsFlags() && S.tickCount - lastDrainTick >= POLL_INTERVAL) {
        const vals = bulkDecode(host_module_get_params(bulkEncode(FLAG_KEYS)));
        if (vals.length >= 3) takeFlags(vals, 0);
    }
    const f = lastFlags;
    lastFlags = null;
    if (!f) return null;
    if (f.dropped) console.log('[dbx] automation queue overflowed — a staged value was dropped');
    if (f.owner > 8) return ['Already automated', 'by the song'];   /* a song lane holds it */
    if (f.owner > 0) { console.log('[auto] write REFUSED — target owned by track ' + f.owner); return ['Already automated', 'by track ' + f.owner]; }
    if (f.full) {
        /* ON THE SCREEN, not the log (Josh, 2026-09-05: "a lot of automation
         * isn't being recorded … sometimes it works"). Each limit has a name. */
        const why = AUTOMATION_FULL_REASONS[f.full] || 'store full';
        console.log('[auto] write REFUSED — ' + why);
        return ['Automation full', why];
    }
    return null;
}

/* ------------------------------------------------------------------ */
/* THE WRITE SIDE — record, p-lock, override                            */
/*                                                                      */
/* Fed by the chain editor's two host hooks (io.onParamEdit and         */
/* io.onParamTouch, bound in ui_sound.mjs). The grammar is the spec's:  */
/*                                                                      */
/*   a step held + a turn      = a p-lock on that step (playing or not) */
/*   playing, Record on, turn  = recorded along the playhead until the  */
/*                               hand comes off                         */
/*   playing, Record off, turn = an override; automation resumes on     */
/*                               release                                */
/*   stopped, no step held     = just a knob turn — and, if the param  */
/*                               is automated, its new resting value    */
/*                                                                      */
/* The DSP holds the authority on "recording": JS sends the live value  */
/* (tN_pa_live) and the DSP's own recording/playing flags decide whether */
/* it is written along the playhead or merely overrides. JS decides the */
/* rest: the resting value (from the edit BEFORE the first one), the    */
/* one undo checkpoint per gesture, and the lock writes.                */
/*                                                                      */
/* ⚠ Everything here runs from the MIDI handler, where get_param        */
/* silently returns null and a set_param cannot be made — so writes are */
/* buffered and go out as ONE bulk SET on the next tick (see the        */
/* transport note at the top). NOT the one-per-tick deferred queue step */
/* record uses: a recording is dozens of edits a second, and that queue */
/* delivered the release seconds after the hand let go.                 */

/* Idle ticks after which a gesture that never got a touch-down is ended
 * on its own. A capacitive sensor can miss a touch; without this the target
 * would stay "live" and its automation would never resume. */
/* A gesture with no touch (an injected CC, a hand already on the knob) ends
 * when its edits go quiet for this long — the controller's own gap. In
 * MILLISECONDS off the one clock (2026-09-04; it was 25 ticks = ~270 ms at the
 * old tick rate and ~70 ms after the speed-up). */
const SYNTHETIC_GESTURE_IDLE_MS = 270;

/* target -> gesture state */
let gestures = new Map();

/* Ordered module write. `coalesce` names a slot a later write may replace in
 * place (a live value for one target); everything else appends. */
function queueSet(key, val, coalesce) {
    if (coalesce) {
        const at = liveSlot.get(coalesce);
        if (at !== undefined && moduleWrites[at] && moduleWrites[at][0] === key) {
            moduleWrites[at][1] = val;
            return;
        }
        liveSlot.set(coalesce, moduleWrites.length);
    }
    moduleWrites.push([key, val, coalesce || null]);
}

/* The parameter's wire string -> 14-bit normalized. The inverse of wireValue. */
function normValue(slot, comp, key, wire) {
    const p = paramMeta(slot, comp, key);
    let v = parseFloat(wire);
    if (isNaN(v)) v = 0;
    let t;
    if (p && p.type === 'enum' && Array.isArray(p.options) && p.options.length > 1) {
        /* ⚠ An enum can arrive as its NAME: the editor sends option names to a
         * module that reports its enums by name (param_format.mjs
         * enumWiresNames). Look the name up first — parseFloat would read a
         * name that starts with a digit as that digit ("2B" -> 2 -> "1C"), and
         * every other name as 0. */
        const named = p.options.indexOf(String(wire));
        if (named >= 0) v = named;
        t = v / (p.options.length - 1);
    } else if (p) {
        const min = (typeof p.min === 'number') ? p.min : 0;
        const max = (typeof p.max === 'number') ? p.max : 1;
        t = (max > min) ? (v - min) / (max - min) : 0;
    } else {
        t = v;                                     /* assume 0..1 */
    }
    return Math.round(Math.max(0, Math.min(1, t)) * 16383);
}

function splitFullKey(fullKey) {
    const i = fullKey.lastIndexOf(':');          /* see pushPair: the key has no colon */
    return i < 0 ? [fullKey, ''] : [fullKey.slice(0, i), fullKey.slice(i + 1)];
}

/* A gesture is one parameter of ONE TRACK: a MIDI target is bare (`cc:7`,
 * `pb`), so two tracks' share its name and a hand can be on both at once (two
 * Session strips, a global macro's two legs). */
const gestureKey = (track, target) => track + ' ' + target;
function gestureOn(target) {
    for (const g of gestures.values()) if (g.target === target) return true;
    return false;
}
function gestureFor(target, track, clip, synthetic) {
    const k = gestureKey(track, target);
    let g = gestures.get(k);
    if (!g) {
        g = { target, track, clip, rest: false, ckpt: false, live: false, lock: false, norm: null, tps: 0, synthetic, idle: 0, lastEditMs: S.clockMs, group: null, knob: -1 };
        gestures.set(k, g);
    }
    if (editGroup) g.group = editGroup;
    return g;
}

/* ONE KNOB, SEVERAL PARAMETERS (a macro's legs, on one track or several): the
 * turn is one undo unit, taken over every clip its legs write in. Without the
 * group each leg booked its own checkpoint, the next replacing the last, and
 * Undo brought back one leg of a turn that had moved them all.
 * `id` names the knob; `clips` is [[track, clip], ...]. Edits and touches made
 * inside `fn` belong to it. */
let editGroup = null;
export function automationGrouped(id, clips, fn) {
    const was = editGroup;
    editGroup = { key: id + '|' + clips.map((c) => c.join(' ')).join(','), clips };
    try { return fn(); } finally { editGroup = was; }
}
function groupBooked(g) {
    for (const o of gestures.values()) if (o !== g && o.ckpt && o.group && o.group.key === g.group.key) return true;
    return false;
}

/* Once per gesture: the resting value is what the parameter held BEFORE the
 * first edit — that is what a stop or a clear puts back. The DSP keeps the
 * first one it hears, so a second send is harmless but a round-trip. */
function ensureRest(g, target, prevNorm) {
    if (g.rest) return;
    g.rest = true;
    queueSet('t' + g.track + '_pa_rest', g.clip + ' ' + target + ' ' + prevNorm);
}

/* THE one way this file books an undo unit: the DSP checkpoint AND the UI's
 * "there is something to undo". Booking only the checkpoint left Undo saying
 * NOTHING TO UNDO (or taking back an older JS-only unit) after the AUTOMATION
 * bank's Delete / Clear / Mute / Smooth / Wrap / Mode / Link / Loop / Rate /
 * Scale — only Clear Clip's caller raised it (2026-10-04 review). */
function bookUndoCheckpoint(track, clip) {
    queueSet('t' + track + '_c' + clip + '_undo_checkpoint', '1');
    noteUndoUnit();
}
/* ...and over several tracks' clips at once, [[track, clip], ...]. */
export function automationCheckpointClips(clips) {
    const u = [];
    for (const c of clips) if (!u.some((x) => x[0] === c[0] && x[1] === c[1])) u.push(c);
    if (!u.length) return;
    if (u.length === 1) { bookUndoCheckpoint(u[0][0], u[0][1]); return; }
    queueSet('undo_checkpoint_clips', u.map((c) => c[0] + ' ' + c[1]).join(' '));
    noteUndoUnit();
}

/* Once per gesture: the undo unit, same shape as step record's session. */
function ensureCheckpoint(g) {
    if (g.ckpt) return;
    g.ckpt = true;
    /* An AUTOMATION hold is one undo, whatever it does — a lock turned after
     * an extend (or before it) shares the hold's unit. */
    if (S.heldStepAuto && S.heldStep >= 0) {
        if (S.stepHoldCkpt) return;
        S.stepHoldCkpt = true;
    }
    if (!g.group) { bookUndoCheckpoint(g.track, g.clip); return; }
    if (!groupBooked(g)) automationCheckpointClips(g.group.clips);
}

/* EXTEND (Josh, 2026-10-20): "holding a step with an automation point and
 * touching a subsequent step carries that value across all steps. Works like
 * note length extender and works across bars". The held step's value — what
 * the lane plays there, or the value turned in this hold — runs through the
 * END of `toStep`; an earlier step wraps round the lane's window. One engine
 * op writes the span (tN_pa_hold_write, as a turn does). The checkpoint and
 * the write ride the SAME queue, in that order, so undo snapshots before the
 * write; one per hold, shared with any lock turned in it. */
/* The same from the NOTE grid (Josh, 2026-10-20: "make it so that it works
 * outside of automation if the last gesture while step is held was to create
 * or modify an automation point"): when the held step's last gesture was a
 * lock, a later step extends THAT lock's lane instead of the note. True when
 * it took the press. */
/* The span a press of `abs` asks for, given what this hold already extended
 * (window [off, off + len)). Like the note gesture: a new step is the new end;
 * the CURRENT end pressed again shortens by one (back to the held step = no
 * extend at all). */
export function automationExtendTarget(abs, off, len) {
    const x = S.heldExtend;
    if (!x || x.step !== S.heldStep || x.to !== abs || x.to === x.step) return abs;
    return x.to - 1 < off ? off + len - 1 : x.to - 1;
}

export function automationExtendFromLock(track, abs, off, len) {
    const L = S.heldLockLast;
    if (!L || S.heldStepAuto || L.track !== track || L.step !== S.heldStep || abs === S.heldStep) return false;
    automationExtendPress(L.track, L.clip, L.target, abs, off, len, L.tps);
    return true;
}

/* A press of step `abs` while a step is held, on `target`'s lane: extend,
 * re-extend or shorten (see automationExtendTarget). */
export function automationExtendPress(track, clip, target, abs, off, len, tps) {
    const x = S.heldExtend;
    const again = !!(x && x.step === S.heldStep && x.target === target && x.track === track);
    automationExtendLock(track, clip, target, S.heldStep, automationExtendTarget(abs, off, len), tps,
                         again);
}

export function automationExtendLock(track, clip, target, fromStep, toStep, tps, rebase) {
    const g = gestures.get(gestureKey(track, target));
    if (!(S.heldStepAuto && S.stepHoldCkpt) && !(g && g.ckpt && g.lock)) {
        bookUndoCheckpoint(track, clip);
        if (S.heldStepAuto) S.stepHoldCkpt = true;
    }
    /* A turn already in this hold: its value, across the span. None yet: -1,
     * the value the held step plays (the engine reads it off the lane). */
    const turned = !!(g && g.lock && g.norm != null);
    sendHoldWrite(track, clip, target, fromStep, toStep, tps, turned ? g.norm : -1, rebase || turned);
    S.autoLockLast = null;           /* the values read, not a dialled lock, says what plays now */
    /* toStep === fromStep (shortened all the way back): nothing extended now,
     * but the base stays — a press can grow it again from the original. */
    S.heldExtend = { step: fromStep, to: toStep, track, clip, target, tps };
    presenceStale = true;
    console.log('[auto] extend t' + track + ' c' + clip + ' ' + target + ' ' + fromStep + '->' + toStep);
}

/* The footer pair for a held step: what a Shift tap switches the hold's
 * writes TO (every hold starts PUNCH, so it first says POINT). */
export function autoShiftHint() {
    return ['SHFT', (S.heldWrite && S.heldWrite.type === 0) ? 'PUNCH' : 'POINT'];
}
/* THE HELD-STEP FOOTER, one rule for every screen: null until the press is a
 * HOLD (a tap may still toggle the step, so the footer does not flicker), then
 * the Shift tap's POINT/PUNCH first (it has no on-screen trace) and JOG STEP
 * where the jog reveals the step's page. No BACK pill: the 86px a BACK leaves
 * holds only one of the two, and both say what the hold does (hints audit,
 * 2026-11-16 — SHFT POINT was being cut on every bank card). */
export function heldStepHints() {
    if (!stepHoldEstablished()) return null;
    return stepRevealAvailable() ? [autoShiftHint(), ['JOG', 'STEP']] : [autoShiftHint()];
}

/* THE SHIFT TAP (Josh, 2026-10-21: "how about hold step, and tapping
 * shift(or something else) toggles between point or punch" · "yeah, we can
 * [have a] flash pop up when you change between them"): the hold's write type
 * flips, a popup names it, and whatever the hold already wrote is written
 * again as the other type — same value, same span, from the hold's base. */
export function automationShiftTap() {
    if (S.heldStep < 0) return;
    const type = (S.heldWrite && S.heldWrite.type === 0) ? 1 : 0;
    S.heldWrite = { type };
    showActionPopupFor(700, type ? 'PUNCH' : 'POINT');
    const x = S.heldExtend;
    let xDone = false;
    for (const g of gestures.values()) {
        const target = g.target;
        if (!g.lock || g.norm == null) continue;
        const stretched = !!(x && x.step === S.heldStep && x.track === g.track && x.target === target);
        if (stretched) xDone = true;
        sendHoldWrite(g.track, g.clip, target, S.heldStep, stretched ? x.to : S.heldStep,
                      stretched ? x.tps : g.tps, g.norm, true);
    }
    /* A stretch made with no turn: the held step's own value, re-spread. */
    if (x && !xDone && x.step === S.heldStep && x.to !== x.step)
        sendHoldWrite(x.track, x.clip, x.target, x.step, x.to, x.tps, -1, true);
    presenceStale = true;
    console.log('[auto] shift tap: ' + (type ? 'PUNCH' : 'POINT'));
}

/* THE HOLD WRITE (tN_pa_hold_write): every write a held step makes — a turn,
 * a stretch press, a type flip — is ONE engine op over the span, recomputed
 * from the lane as it was before the hold (rebase 0 takes that base, 1 builds
 * on it). The type is the hold's: PUNCH (a flat run with hard edges, the
 * default each hold) or POINT (one point the envelope glides through). */
function sendHoldWrite(track, clip, target, fromStep, toStep, tps, norm, rebase) {
    const type = (S.heldWrite && S.heldWrite.type === 0) ? 0 : 1;
    queueSet('t' + track + '_pa_hold_write', clip + ' ' + target + ' ' + fromStep + ' ' + toStep + ' ' + tps +
             ' ' + norm + ' ' + type + ' ' + (rebase ? 1 : 0));
}

/* The store's target for a (slot, fullKey) pair: a MIDI target is RAW —
 * "cc:74" / "at" / "pb", no slot prefix (the DSP emits it on the track's
 * route); every other target is "<slot>:<fullKey>". `slot === 'midi'`. */
function targetOf(slot, fullKey) { return slot === 'midi' ? fullKey : slot + ':' + fullKey; }
/* A MIDI wire value -> the store's 14 bits (7-bit CC/AT scaled; pb whole). */
function midiNorm(target, wire) {
    const v = parseFloat(wire);
    return midiTargetTo14(target, isNaN(v) ? 0 : v);
}

/* CAPTURE (plan 6e) — the Capture tap's automation half.
 *
 * The DSP has been keeping every knob sweep it heard while Record was off;
 * this turns them into real lanes in the clip they were heard in. One undo
 * checkpoint first, so a capture is one undo like every other automation
 * write — and it must be QUEUED AHEAD of the commit, which is why this lives
 * here rather than pushing a raw set_param from the button handler.
 *
 * ⚠ Playing only: the DSP drops captured sweeps at every transport edge, so
 * there is nothing to commit when stopped. */
export function automationCaptureCommit(track, clip) {
    bookUndoCheckpoint(track, clip);
    queueSet('t' + track + '_pa_capture_commit', String(clip));
    presenceStale = true;
}

/* The automation half of a Capture tap that ALSO commits notes. The note
 * commit rides S.pendingDefaultSetParams and takes the undo snapshot itself —
 * before anything is written, knob automation included. A separate checkpoint
 * on the automation queue could land AFTER that commit and overwrite the
 * snapshot with a post-write one, so Undo left the notes in. So: no checkpoint,
 * and the sweep commit goes on the SAME ordered queue, behind the notes. */
export function automationCaptureCommitAfterNotes(track, clip) {
    S.pendingDefaultSetParams.push({ key: 't' + track + '_pa_capture_commit', val: String(clip) });
    presenceStale = true;
}

/* Shift+Capture's automation half: drop this track's captured sweeps. */
export function automationCaptureClear(track) {
    queueSet('t' + track + '_pa_capture_clear', '1');
}

export function automationParamTouch(track, clip, slot, fullKey, down) {
    const target = targetOf(slot, fullKey);
    if (down) { gestureFor(target, track, clip, false).knob = handKnob; return; }
    const g = gestures.get(gestureKey(track, target));
    if (!g) return;
    if (g.lock && S.heldStep >= 0) return;      /* the step holds it, not the touch */
    endGesture(g);
}

/* WHICH KNOB opened a gesture, so letting go of it ends it.
 *
 * Every screen ends a touch by asking what the knob controls NOW. A page, a
 * track or a knob's second parameter (touch + click) changed under the finger
 * answers with another parameter, and the one that was touched was never let
 * go: the engine went on writing it, lap after lap and take after take, at the
 * value the hand had left. The entry file names the knob around the dispatch
 * of its touch and reports its release after everyone else has had it. */
let handKnob = -1;
export function automationKnobDispatch(k) { handKnob = k; }
export function automationKnobReleased(k) {
    for (const g of Array.from(gestures.values())) {
        if (g.knob !== k) continue;
        g.knob = -1;
        if (g.lock && S.heldStep >= 0) continue;                       /* the step holds it */
        if (g.target === 'pb' && S.pbSpring && S.pbSpring[g.track]) continue;   /* its return ends it */
        endGesture(g);
    }
}

function endGesture(g) {
    const target = g.target;
    if (g.live) { queueSet('t' + g.track + '_pa_live_end', target); presenceStale = true; }
    /* A turn while playing that recorded nothing and overrode nothing is a
     * plain turn: where the hand left the knob is the new RESTING value, as a
     * turn while stopped is (the manual's rule). The engine refuses it while
     * the track records or its playing clip drives the parameter — then the
     * turn was automation, or an override, and the rest stays (pa_rest_move).
     * Without this the rest stayed where the FIRST playing turn found it, and
     * Stop after a later take put the knob back there. */
    if (g.live && !g.lock && g.liveNorm != null)
        queueSet('t' + g.track + '_pa_rest_move', g.clip + ' ' + target + ' ' + g.liveNorm);
    gestures.delete(gestureKey(g.track, target));
}

/* Whether automationParamEdit, called now for this parameter, would read its
 * prevWire: only the first edit of a gesture names the resting value, and only
 * while a step is held or the transport plays. Lets a caller skip the blocking
 * read it would take to supply it. */
export function automationNeedsPrev(slot, fullKey) {
    if (S.heldStep < 0 && !S.playing) return false;
    const target = targetOf(slot, fullKey);
    for (const g of gestures.values()) if (g.target === target && g.rest) return false;
    return true;
}

/* SONG LANES: a parameter no track owns — a bus's (Master / Send FX, a Move
 * bus insert) — is automated by the song. While it plays with Record on, a
 * turn is a point where the song is; stopped, the turn is where the parameter
 * rests, which is what the song gives back when it stops. */
/* Master and Send FX only: a Move bus's inserts are its track's automation
 * (ruled 2026-11-24), never the song's. */
const SONG_LANE_TARGET = /^\d+:(master_fx:|send_fx:[ab]:)/;
const songLaneRested = new Set();
export function automationSongLaneEdit(slot, fullKey, wire, prevWire) {
    const target = targetOf(slot, fullKey);
    if (!SONG_LANE_TARGET.test(target)) return false;
    const [comp, key] = splitFullKey(fullKey);
    const norm = normValue(slot, comp, key, wire);
    if (!songLaneRested.has(target)) {
        songLaneRested.add(target);
        queueSet('song_pa_rest', target + ' ' + normValue(slot, comp, key, prevWire));
    }
    if (S.playing && songLaneRecording()) {
        queueSet('song_pa_rec', target + ' ' + norm, 'song_pa_rec ' + target);
        automationNoteWrite();
    } else if (!S.playing) {
        queueSet('song_pa_rest', target + ' ' + norm + ' 1', 'song_pa_rest ' + target);
    }
    return true;
}

export function automationParamEdit(track, clip, slot, fullKey, wire, prevWire) {
    /* No track: a bus. Its automation is the song's. */
    if (track < 0) { automationSongLaneEdit(slot, fullKey, wire, prevWire); return; }
    const target = targetOf(slot, fullKey);
    const [comp, key] = splitFullKey(fullKey);
    const g = gestureFor(target, track, clip, true);
    g.idle = 0;
    g.lastEditMs = S.clockMs;
    const isMidi = slot === 'midi';
    const norm = isMidi ? midiNorm(target, wire) : normValue(slot, comp, key, wire);
    const prevNorm = () => (isMidi ? midiNorm(target, prevWire) : normValue(slot, comp, key, prevWire));

    /* A held step wins over everything: the turn writes that step, playing or
     * not. Stepped hold means the lock lasts until the next point. */
    if (S.heldStep >= 0) {
        /* A step held on the AUTOMATION grid is a step of THAT lane's cycle,
         * on its own grid (a drum lane's step need not be the pad's). */
        const tps = (S.heldStepAuto && S.autoCycle && S.autoCycle.t === track)
                  ? S.autoCycle.tps : automationStepTicks(track, clip);
        ensureRest(g, target, prevNorm());
        ensureCheckpoint(g);
        /* Playback keeps its hands off the target while the lock is being
         * dialled (the DSP stops staging it; JS stops pushing it), and the
         * gesture lives as long as the STEP is held — see gesturesTick. A
         * knob-touch may never reach the editor while a pad is down, so the
         * step is the hand here, not the touch sensor. */
        if (!g.live) { g.live = true; queueSet('t' + track + '_pa_hold', target); }
        /* The hold's span for this lane: the held step, or the stretch already
         * pressed on it. The first write of the hold takes the base. */
        const x = S.heldExtend;
        const stretched = !!(x && x.step === S.heldStep && x.track === track && x.target === target);
        const rebase = g.lock || stretched;
        g.lock = true;
        g.norm = norm;
        g.tps = tps;
        /* Turning a knob on a pressed step makes it a HOLD, however quickly the
         * finger came back up — otherwise a fast press-turn-release writes the
         * lock and then the release tap-toggles the note it was written on. The
         * tick's hold-threshold check consumes this and does the rest (closes
         * the tap window, auto-assigns an empty step's note). */
        S.stepHoldPromote = true;
        sendHoldWrite(track, clip, target, S.heldStep, stretched ? x.to : S.heldStep, stretched ? x.tps : tps, norm, rebase);
        /* What the jump destination shows for the held step until the next
         * values read catches up (autoLaneFocus). */
        S.autoLockLast = { track, clip, target, step: S.heldStep, norm, at: S.clockMs };
        S.heldLockLast = { track, clip, target, step: S.heldStep, tps };
        automationNoteWrite();
        console.log('[auto] p-lock t' + track + ' c' + clip + ' step ' + S.heldStep + ' ' + target + ' = ' + norm);
        return;
    }

    if (!S.playing) {
        /* A plain knob turn — but if this parameter has automation, the knob
         * is now its RESTING value: what Stop restores and what the file
         * keeps. Without this the stopped-time edit lived until the next
         * Play and was then thrown away by the next Stop. The DSP ignores it
         * for a parameter with no automation (and creates nothing). */
        if (anyAutomation) queueSet('t' + track + '_pa_rest_move', clip + ' ' + target + ' ' + norm);
        return;
    }

    /* Playing: the DSP decides record vs override from its own flags. What JS
     * must do either way is name the resting value, and — when this is going
     * to be recorded — book the one undo for the gesture. */
    ensureRest(g, target, prevNorm());
    /* Another track's parameter (a Session mixer strip, a global macro)
     * records as long as its clip plays — the DSP's pa_hand_records. */
    const recs = S.recordArmed && (track === S.recordArmedTrack || !!S.trackClipPlaying[track]);
    if (recs) ensureCheckpoint(g);
    /* Every recording start says how long the lane it lands on is (Josh,
     * 2026-09-24): lanes at many different lengths are hard to keep track of.
     * Not the parameter — you just turned it. */
    if (!g.live && recs) showActionPopupFor(1000, '\u25CF LANE: ' + recordCycleText(track, clip, target));
    /* The DSP may be recording whatever our Record mirror says, so the drain
     * gate opens now and is corrected by one presence read when the gesture
     * ends (endGesture) — a wrong "no automation" here would leave a fresh
     * recording silent until the next project sync. */
    automationNoteWrite();
    if (!g.live) console.log('[auto] live t' + track + ' c' + clip + ' ' + target + ' rec=' + (recs ? 1 : 0) + ' playing=' + (S.playing ? 1 : 0));
    g.live = true;
    g.liveNorm = norm;
    queueSet('t' + track + '_pa_live', target + ' ' + norm, track + ' ' + target);
}

/* ---- the P4 gestures: every one a module write, every one through here ---- */

/* Mute + knob: keep the automation, stop playing it (the parameter goes back
 * to rest), or the reverse. Returns the new state, or null if nothing is
 * automated there. */
export function automationToggleActive(track, clip, target, checkpoint) {
    const s = automationStateFor(track, clip, target);
    if (!s) return null;
    const on = !s.active;
    if (checkpoint !== false) bookUndoCheckpoint(track, clip);   /* every edit is an undo unit */
    queueSet('t' + track + '_pa_active', clip + ' ' + target + ' ' + (on ? 1 : 0));
    const cur = stateByKey.get(stateKey(track, clip, target));
    if (cur) cur.flags = on ? (cur.flags | FLAG_ACTIVE) : (cur.flags & ~FLAG_ACTIVE);
    expectStaged();
    return on;
}

/* Delete + knob: all of one parameter's automation in the clip, locks and
 * recorded alike; the parameter goes back to rest.
 *
 * ⚠ `checkpoint: false` for a caller that has ALREADY booked one — a clear
 * gesture that takes notes AND automation is ONE undo, not two. Booking a
 * second here would let an undo bring half the clear back, which is worse
 * than either outcome. Same shape as automationSetLoop/automationSetRate. */
export function automationClearKey(track, clip, target, checkpoint) {
    if (!automationStateFor(track, clip, target)) return false;
    if (checkpoint !== false) bookUndoCheckpoint(track, clip);
    queueSet('t' + track + '_pa_clear_key', clip + ' ' + target);
    stateByKey.delete(stateKey(track, clip, target));
    listGen++;
    expectStaged();
    return true;
}

/* The AUTOMATION bank's Clear (Josh, 2026-09-25): every point of the lane
 * goes, the lane and its settings stay (pa_clear_points, PA_FLAG_KEEP), so new
 * automation can be added to it. One undo. */
export function automationClearPoints(track, clip, target) {
    if (!automationStateFor(track, clip, target)) return false;
    bookUndoCheckpoint(track, clip);
    queueSet('t' + track + '_pa_clear_points', clip + ' ' + target);
    const s = stateByKey.get(stateKey(track, clip, target));
    if (s) { s.count = 0; s.flags |= FLAG_KEEP; }
    listGen++;
    expectStaged();
    return true;
}

/* The AUTOMATION list's "+ Add lane": an EMPTY lane for `target` (pa_add,
 * PA_FLAG_KEEP), listed at once so its settings can be chosen before anything
 * is written into it. False when the clip already has that lane. A target
 * another track owns is refused by the DSP: the re-read drops the row and the
 * poll's warning names the owner. One undo. */
export function automationAddLane(track, clip, target) {
    if (!target || automationStateFor(track, clip, target)) return false;
    bookUndoCheckpoint(track, clip);
    queueSet('t' + track + '_pa_add', clip + ' ' + target);
    const k = stateKey(track, clip, target);
    const s = stateByKey.get(k);
    if (s) { s.count = 0; s.flags |= FLAG_KEEP | FLAG_ACTIVE; }
    else stateByKey.set(k, { flags: FLAG_ACTIVE | FLAG_WRAP_RESET | FLAG_KEEP, count: 0, loop: 0, res: 0, scale: 100, lo: 0, st: 0 });
    anyAutomation = true;
    listGen++;
    expectStaged();
    return true;
}

/* Delete + step: every parameter's points in that step. */
/* `queue`: the caller's ordered queue to go BEHIND (S.pendingDefaultSetParams).
 * ⚠ The melodic step clear rides that one-per-tick queue and is what takes the
 * undo snapshot; this file's own writes flush a tick EARLY, so without `queue`
 * the lock clear landed first and Undo brought the note back without its locks
 * (2026-10-04 review). Without `queue` it goes on this file's flush — right
 * only when the caller's clear has already been SENT (the drum lane's is). */
export function automationClearStep(track, clip, step, queue) {
    const tps = automationStepTicks(track, clip);
    const from = step * tps, to = from + tps - 1;
    if (queue) queue.push({ key: 't' + track + '_pa_clear_step', val: clip + ' ' + from + ' ' + to, _local: true });
    else queueSet('t' + track + '_pa_clear_step', clip + ' ' + from + ' ' + to);
    listGen++;
    expectStaged();
}

/* Wrap: what a lane does at the loop end — Carry glides from its last point
 * into its start, Reset (a new lane's default) holds the last value and then
 * jumps back. Returns the new state (true = Reset), or null if nothing is
 * automated there. */
export function automationToggleWrap(track, clip, target) {
    const s = automationStateFor(track, clip, target);
    if (!s) return null;
    const reset = !s.wrapReset;
    bookUndoCheckpoint(track, clip);
    queueSet('t' + track + '_pa_wrap', clip + ' ' + target + ' ' + (reset ? 1 : 0));
    const cur = stateByKey.get(stateKey(track, clip, target));
    if (cur) cur.flags = reset ? (cur.flags | FLAG_WRAP_RESET) : (cur.flags & ~FLAG_WRAP_RESET);
    return reset;
}

/* Link (plan 6c, Josh 2026-09-11): On — the lane moves when its clip's notes
 * move (Resolution, Clock Shift, Nudge, Beat Stretch, Double loop, step copy) —
 * or Off, and it stays where it is. On is the default. Returns the new state
 * (true = linked), or null if nothing is automated. */
export function automationToggleLink(track, clip, target) {
    const s = automationStateFor(track, clip, target);
    if (!s) return null;
    const linked = !s.linked;
    bookUndoCheckpoint(track, clip);
    queueSet('t' + track + '_pa_link', clip + ' ' + target + ' ' + (linked ? 1 : 0));
    const cur = stateByKey.get(stateKey(track, clip, target));
    if (cur) cur.flags = linked ? (cur.flags & ~FLAG_UNLINKED) : (cur.flags | FLAG_UNLINKED);
    return linked;
}

/* The AUTOMATION bank's Loop row: an entry's own loop window, in TICKS (0 =
 * follow the clip). A lane with one runs on the master clock, drum or melodic,
 * and may be shorter or longer than its clip. */
export function automationSetLoop(track, clip, target, loopTicks, checkpoint) {
    const s = automationStateFor(track, clip, target);
    if (!s) return false;
    const len = Math.max(0, loopTicks | 0);
    if (checkpoint !== false) bookUndoCheckpoint(track, clip);
    /* The start and step ride along unchanged (a drum lane's cycle keeps its
     * place and its grid when only its length is dialled). */
    queueSet('t' + track + '_pa_loop', clip + ' ' + target + ' ' + len + ' ' + (s.lo | 0) + ' ' + (s.res | 0) + ' ' + (s.st | 0));
    const cur = stateByKey.get(stateKey(track, clip, target));
    if (cur) cur.loop = len;
    return true;
}
/* A drum lane's Match pad: its cycle becomes the selected pad's — start,
 * length and step (pa_loop with length 0 on a drum track). The mirror takes
 * the pad's geometry now, so the row reads right before the next list. */
export function automationMatchPad(track, clip, target) {
    const s = automationStateFor(track, clip, target);
    if (!s || S.trackPadMode[track] !== PAD_MODE_DRUM) return false;
    bookUndoCheckpoint(track, clip);
    queueSet('t' + track + '_pa_loop', clip + ' ' + target + ' 0 0 ' + (s.res | 0));
    const cur = stateByKey.get(stateKey(track, clip, target));
    if (cur) {
        const p = padCycle(track);
        cur.loop = p.len * p.tps; cur.lo = p.off * p.tps; cur.st = p.tps;
    }
    return true;
}
/* The selected pad as a cycle, in its own steps. */
export function padCycle(track) {
    const tps = S.drumLaneTPS[track] || 24;
    return { off: S.drumLaneLoopStart[track] | 0, len: S.drumLaneLength[track] || 16, tps };
}
/* The AUTOMATION bank's Rate row: the lane's playback rate as a CODE, 1 (/16)
 * … 5 (x1) … 9 (x16); 0 = unset = x1. Rides pa_loop's third field, with the
 * entry's own loop length kept. */
export const AUTOMATION_RATES = ['/16', '/8', '/4', '/2', 'x1', 'x2', 'x4', 'x8', 'x16'];
export function automationRateText(code) { return AUTOMATION_RATES[(code >= 1 && code <= 9 ? code : 5) - 1]; }
export function automationSetRate(track, clip, target, code, checkpoint) {
    const s = automationStateFor(track, clip, target);
    if (!s) return false;
    const c = Math.max(1, Math.min(9, code | 0));
    if (checkpoint !== false) bookUndoCheckpoint(track, clip);
    queueSet('t' + track + '_pa_loop', clip + ' ' + target + ' ' + (s.loop | 0) + ' ' + (s.lo | 0) + ' ' + c + ' ' + (s.st | 0));
    const cur = stateByKey.get(stateKey(track, clip, target));
    if (cur) cur.res = c;
    return true;
}
/* THE SCALE (Josh, 2026-09-05): 0..200 %, applied by the DSP at playback and
 * export; the points stay as recorded, so 100 % is exactly what was there. */
/* A BIPOLAR parameter's centre, 14-bit, or null for a unipolar one (Josh,
 * 2026-09-05, automating pan: "scale toward center and out rather than full
 * knob travel"). Only JS has the metadata, so JS names the centre and the DSP
 * scales the lane's distance from it. Bipolar means: a mixer PAN (0..1,
 * centre 0.5), pitch bend (centre 8192), a parameter whose declared range
 * straddles zero (centre 0), or one that declares a `center`. */
export function automationBipolarCenter(target) {
    if (midiTargetIsMidi(target)) return target === 'pb' ? 8192 : null;
    const m = target.split(':');
    if (m.length < 3 || m[0] === 'seq' || m[0] === 'bus') return null;
    const slot = parseInt(m[0], 10);
    const comp = m.slice(1, -1).join(':');
    const key  = m[m.length - 1];
    if (isNaN(slot)) return null;
    if (key === 'pan' && isLevelComponent(comp)) return normValue(slot, comp, key, '0.5');
    const p = paramMeta(slot, comp, key);
    if (!p) return null;
    if (typeof p.center === 'number') return normValue(slot, comp, key, String(p.center));
    if (typeof p.min === 'number' && typeof p.max === 'number' && p.min < 0 && p.max > 0)
        return normValue(slot, comp, key, '0');
    return null;
}

export function automationSetScale(track, clip, target, pct, checkpoint) {
    const s = automationStateFor(track, clip, target);
    if (!s) return false;
    const v = Math.max(0, Math.min(200, pct | 0));
    if (checkpoint !== false) bookUndoCheckpoint(track, clip);
    const ctr = automationBipolarCenter(target);
    queueSet('t' + track + '_pa_scale', clip + ' ' + target + ' ' + v + (ctr === null ? '' : ' ' + ctr));
    const cur = stateByKey.get(stateKey(track, clip, target));
    if (cur) cur.scale = v;
    return true;
}
/* The AUTOMATION bank's Clear all: every parameter's automation in the clip,
 * everything back to rest. ⚠ `checkpoint: false` — see automationClearKey. */
export function automationClearClip(track, clip, checkpoint) {
    const entries = automationEntriesFor(track, clip);
    if (!entries.length) return false;
    if (checkpoint !== false) bookUndoCheckpoint(track, clip);
    queueSet('t' + track + '_pa_clear', String(clip));
    for (const e of entries) stateByKey.delete(stateKey(track, clip, e.target));
    listGen++;
    expectStaged();
    return true;
}

/* ==========================================================================
 * AUTOMATION FOLLOWS WHAT IT AUTOMATES (Josh, 2026-09-12)
 *
 * "clip reset and sequence clear should also clear all automation - as should
 * bank param clear on the automation bank. bank param clear elsewhere should
 * clear automation associated with params on that bank."
 *
 * ⚠⚠ WHY THESE PUSH ONTO THE CALLER'S QUEUE INSTEAD OF USING queueSet.
 *
 * The undo unit is the thing at risk. `undo_begin_single` snapshots the clip
 * INCLUDING its automation (pa_undo_capture, seq8.c), and the clears we are
 * joining already call it — `tN_cC_clear` / `_hard_reset` (sp_track_clip.c)
 * and every `pfx_reset` (sp_track_misc.c). So the automation clear needs NO
 * checkpoint of its own; what it needs is to arrive AFTER the write that took
 * the snapshot.
 *
 * queueSet cannot give that. It appends to `moduleWrites`, flushed by
 * automationTick LATE in the tick, while the clears ride
 * S.pendingDefaultSetParams, drained ONE PER TICK earlier in the same tick —
 * and clearClip defers that drain a further tick (clearDrainHold). The
 * automation clear would therefore land a tick or more BEFORE the note clear,
 * the snapshot would capture automation that was already gone, and an undo
 * would bring the notes back WITHOUT it. Half the clear, restored.
 *
 * So the caller hands us its own ordered queue and we append. One queue, one
 * order, one undo unit.
 * ========================================================================== */

/* ⚠⚠ THE RESURRECTION RACE — device, Josh, 2026-09-12: *"lanes still there …
 * but none of the automated sequencer params are playing back."*
 *
 * These helpers delete the lane from the mirror at once (so the screen updates
 * on the gesture) and mark the list stale. But the WRITE they queue is drained
 * ONE PER TICK, behind the note clear, a few ticks later. The refresh fired
 * first, re-read `pa_list` from a DSP nobody had told anything yet, and put
 * every deleted row BACK — permanently, because no later refresh was due. The
 * DSP then cleared them for real, which is why the rows were listed and silent
 * at the same time. ONE bug, both symptoms.
 *
 * ⭑ The gate is the QUEUE ITSELF, not a tick count: while a pa-clear write is
 * still sitting in `pendingDefaultSetParams`, a refresh can only read staleness,
 * so it is postponed (the stale FLAG stays set, so it runs on the first tick
 * after the queue drains). A guessed delay would be wrong the moment the queue
 * has anything else in it. */
function queuedClearOutstanding() {
    const q = S.pendingDefaultSetParams;
    if (!q || !q.length) return false;
    for (let i = 0; i < q.length; i++) {
        const k = q[i] && q[i].key;
        if (k && (k.endsWith('_pa_clear') || k.endsWith('_pa_clear_key') || k.endsWith('_pa_clear_step'))) return true;
    }
    return false;
}
export function automationQueuedClearOutstandingForTest() { return queuedClearOutstanding(); }

/* Every parameter's automation in this clip, queued behind the caller's own
 * clear. For a NOTE clear: the clip is being emptied, so all of it goes
 * (Josh's ruling, 2026-09-12 — "all of the clip/row ones").
 *
 * ⚠ A drum track's automation is ONE timeline for the whole clip
 * (pa_drum_window), not per-lane, so there is nothing lane-scoped to take —
 * which is why a per-LANE clear must call none of this. Taking the clip's
 * automation on a single lane's clear would destroy the lanes you kept. Same
 * reasoning as the 2026-09-11 ruling that only an ALL LANES op may move a
 * drum track's lanes. */
export function automationClearClipQueued(queue, track, clip) {
    const entries = automationEntriesFor(track, clip);
    if (!entries.length) return false;
    queue.push({ key: 't' + track + '_pa_clear', val: String(clip), _local: true });
    for (const e of entries) stateByKey.delete(stateKey(track, clip, e.target));
    listGen++;
    expectStaged();
    return true;
}

/* The automation for the params `banks` owns, queued behind the caller's own
 * param reset — the general rule the other three are instances of.
 *
 * ⭑ SEQ_AUTO_TARGETS is the ownership table and the only one: it is derived
 * from BANK_MACRO_ALLOW, which is derived from BANKS[b].knobs[k], so "which
 * params does this bank own" is answered by the same declaration the knobs
 * themselves come from rather than by a second list that could drift.
 *
 * ⚠ Only BANK params. A chain/synth lane ("0:synth:cutoff") is owned by the
 * sound chain, not by a davebox bank, and no bank reset touches it. */
export function automationClearBanksQueued(queue, track, clip, banks) {
    let any = false;
    for (const key in SEQ_AUTO_TARGETS) {
        const st = SEQ_AUTO_TARGETS[key];
        if (banks.indexOf(st.bank) < 0) continue;
        const target = 'seq:' + track + ':' + key;
        if (!automationStateFor(track, clip, target)) continue;
        queue.push({ key: 't' + track + '_pa_clear_key', val: clip + ' ' + target, _local: true });
        stateByKey.delete(stateKey(track, clip, target));
        any = true;
    }
    if (any) { listGen++; expectStaged(); }
    return any;
}

/* Per tick, from automationTick: end gestures that never had a touch and
 * have gone quiet. */
function gesturesTick() {
    if (!gestures.size) return;
    for (const g of gestures.values()) {
        /* A lock gesture is held by the STEP: alive while it is down, over the
         * tick it comes up — whatever the touch sensor said. */
        if (g.lock) {
            if (S.heldStep >= 0) { g.idle = 0; continue; }
            endGesture(g);
            continue;
        }
        if (!g.synthetic) continue;
        if ((S.clockMs - (g.lastEditMs || 0)) < SYNTHETIC_GESTURE_IDLE_MS) continue;
        endGesture(g);
    }
}

export function automationGestureCountForTest() { return gestures.size; }

/* For tests. */
export function automationPendingSizeForTest() { return pending.size; }
export function automationModuleWriteCountForTest() { return moduleWrites.length; }
