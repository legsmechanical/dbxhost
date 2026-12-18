#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/../.."

#
# A knob turn steps FROM the value the editor front-end reports, not from the
# value the controller last stepped to.
#
# The unified knob model keeps a per-key knob state (accumulator + current
# value) so a continuous flick walks smoothly instead of re-reading on every
# detent. But an editor-attached parameter can change ON ITS OWN while the
# grid stands on the page: an internal transition or modulation reset, a
# quantizer snapping back, a routine guard that rewrites its own target. The
# read cursor re-reads that new value into s.values, the display follows --
# and the knob state still holds what the hand last stepped to. The next
# detent then steps FROM THE STALE STATE and writes the old number straight
# back over the new value the front-end now reports.
#
# revalue() exists for exactly this class ("a change made from OUTSIDE this
# controller"), but nobody calls it here: the change was CAUSED by a write
# this controller itself made (e.g. writing the parameter that triggers the
# reset), so there is no recall or preset load to hang on. Those handlers
# drop the whole maps because every value changed at once; here we do not
# know WHICH values changed, so instead of a page-wide read storm the fix
# reconciles ONE knob -- the one being turned -- against the value the read
# cursor already carries, and only where the knob state still disagrees.
#
# Guards, each load-bearing:
#   - settleUntil: a value inside its own settle window is the write this
#     gesture just made, still in flight -- adopting the last pre-write read
#     would undo the user's own detent.
#   - pendingWrite: same, before it even reaches the wire.
#   - no step held (io.heldStep): a turn under a held step edits the step's
#     LOCK, and what the module reports is not the lock -- reseeding from it
#     would put that value into the lock on the first pause.
#   - the difference must survive the wire format, or a sub-wire remainder
#     (a slow shift-fine turn) is thrown away on every pause.
#   - a realized difference ALWAYS reseeds to the reported value, for enums
#     (resolved through the wire format, unknown names ignored) and
#     floats/ints alike: the reported value is the truth, and knobInit's
#     homing state makes the first detent continue exactly from where the
#     sound is -- the same property the seeding branch above promises.
#
# This pins:
#   1. A float knob walked up, reset by the system to 0, then turned ONCE
#      steps from 0 (not from the stale value).
#   2. A mid-gesture value never reseeds INSIDE a settle window: the second
#      of two quick detents continues the first one (re-adopting the last
#      pre-write reading would undo the detent just made).
#   3. An enum walked to option C, snapped back by the system to A, walks to
#      B past the four-detents-per-option gate (not C).
#   4. Slow shift-fine detents finer than the wire's decimals still
#      accumulate.
#   5. Under a held step (io.heldStep >= 0) a pause does NOT reseed: the lock
#      continues from the hand, whatever the module reports meanwhile.
#   6. A module that ROUNDS what it reports ("%.2f", whole numbers, 7-bit
#      steps) does not stall or speed up a slow turn: the report that answers
#      the knob's own write is not the module moving the value. Reseeding
#      because the rounded report differs from the knob's finer value froze a
#      slow fine turn and doubled a coarse one on a whole-number printer.

if ! command -v node >/dev/null 2>&1; then echo "FAIL: node is required" >&2; exit 1; fi

node -e '
let failures = 0;
const fail = (m) => { console.error("FAIL: " + m); failures++; };
const ok = (m) => { console.error("ok: " + m); };

Promise.all([
  import("./src/shared/param_pages/page_controller.mjs"),
]).then(([C]) => {
  const HIER = JSON.stringify({ modes: null, levels: { root: { label: "S",
      knobs: ["curve", "amount", "depth"],
      params: [{ key: "curve" }, { key: "amount" }, { key: "depth" }] } } });
  const CP = JSON.stringify([
    { key: "curve",  name: "Curve", type: "enum", options: ["A", "B", "C"] },
    { key: "amount", name: "Amount", type: "float", min: 0, max: 1 },
    { key: "depth",  name: "Depth",  type: "float", min: 0, max: 0.5 },
  ]);

  const store = { curve: "A", amount: "0", depth: "0.2" };
  const writes = [];
  let ticks = 0;
  const ctl = C.createController({
    getParam: (k) => {
      const b = String(k).replace(/^[^:]+:/, "");
      if (b === "ui_hierarchy") return HIER;
      if (b === "chain_params") return CP;
      return b in store ? String(store[b]) : "0";
    },
    setParam: (k, v) => {
      store[String(k).replace(/^[^:]+:/, "")] = v;
      writes.push([String(k).replace(/^[^:]+:/, ""), v]);
    },
    announce: () => {},
    now: () => ticks * 16,
  });
  ctl.load({ slot: 0, component: "synth" });
  /* One tick of the controller AND of the test clock: SETPARAM_THROTTLE_MS
   * and every settle window in here are wall-clock and tick-count based. */
  const T = () => { ticks++; ctl.tick(); };
  const slotOf = (key) => (ctl.page.keys || []).indexOf(key);
  const amtSlot = slotOf("amount"), curveSlot = slotOf("curve");
  if (amtSlot < 0 || curveSlot < 0) fail("fixture did not put the knobs on the grid");
  for (let i = 0; i < 16; i++) T();

  /* ---- 1. float: the system resets the value, the next detent follows --- */
  for (let d = 0; d < 20; d++) {
    T();
    ctl.onKnobTurn(amtSlot, 1);
    T();
  }
  { /* fly past the settle window and the announce throttle */
    for (let i = 0; i < 24; i++) T();
    const raised = Number(store.amount);
    if (!(raised > 0.05)) fail("the walk up did not raise amount at all: " + store.amount);
  }
  /* THE SYSTEM RESETS THE VALUE BY ITSELF (the internal transition re-began). */
  store.amount = "0";
  /* Enough ticks to expire the settle window and land a rotation stop on the
   * key (stops = 2 knobs + the preset stop). */
  for (let i = 0; i < 40; i++) T();

  writes.length = 0;
  ctl.onKnobTurn(amtSlot, 1);
  T(); T();
  const after = writes.filter(([k]) => k === "amount").map(([, v]) => Number(v));
  if (!after.length) fail("the detent wrote nothing");
  else if (after[0] > 0.05)
    fail("the first detent after the system reset stepped from the stale value " +
         after[0] + " -- a knob must follow the reported value");
  else ok("float: the first detent after a system-side reset stepped from the reported value " + after[0]);

  /* ---- 3. INSIDE a settle window, a mid-gesture value never reseeds ----- */
  /* Reset through the system again, then two QUICK detents while the settle
   * window is live: the second must step from the write the first one just
   * made, not re-adopt the last pre-write reading. */
  store.amount = "0";
  for (let i = 0; i < 40; i++) T();
  writes.length = 0;
  ctl.onKnobTurn(amtSlot, 1);
  T(); /* let its write land (throttle) */
  const first = store.amount;
  ctl.onKnobTurn(amtSlot, 1); /* settle window is still live */
  /* The write throttle holds the second detent pending; assert on the PENDING
   * value, which is what the hand is asking the device to become. */
  const second = ctl.state.pendingWrite["amount"];
  const n1 = Number(first), n2 = Number(second);
  if (!(n2 > n1) || !(n1 > 0))
    fail("two detents inside a settle window produced " + first + " then " + second +
         " -- the second detent must continue the first one");
  else ok("two detents mid-gesture walked " + first + " then " + second);

  /* ---- 2. enum: the walk to C must not relaunch from C after a reset ---- */
  store.curve = "A";
  for (let i = 0; i < 40; i++) T();
  writes.length = 0;
  for (let d = 0; d < 12; d++) { T(); ctl.onKnobTurn(curveSlot, 1); }
  T(); T();
  if (store.curve !== "C") fail("the enum walk did not reach C: " + store.curve);

  store.curve = "A"; /* the system reset it */
  for (let i = 0; i < 40; i++) T();

  writes.length = 0;
  for (let d = 0; d < 5; d++) {
    ctl.onKnobTurn(curveSlot, 1);
    T(); T();
  }
  T(); T();
  const afterEnum = writes.filter(([k]) => k === "curve").map(([, v]) => v).pop();
  if (afterEnum === undefined) fail("the enum detents wrote nothing");
  else if (afterEnum === "C")
    fail("after the system snapped curve back to A, the walk landed on C (the " +
         "stale knob state) instead of stepping from A");
  else if (afterEnum !== "B")
    fail("after the reset the walk resolved " + afterEnum + ", expected B");
  else ok("enum: stepping past the four-detent gate after a reset resolved " + afterEnum);

  /* ---- 4. a SLOW shift-fine walk accumulates below the wire precision --- */
  /* A fine detent on a 0..0.5 float is 0.00025, finer than the three
   * decimals the value is written with. The knob state carries the
   * sub-wire remainder; a reseed on every pause would compare 0.20025
   * against the "0.200" it just wrote, call that a difference, and throw the
   * remainder away -- so a slow fine turn never moves at all. A difference
   * is only real when it survives the wire format. */
  const depthSlot = slotOf("depth");
  for (let i = 0; i < 40; i++) T();
  for (let d = 0; d < 12; d++) {
    ctl.onKnobTurn(depthSlot, 1, undefined, { fine: true });
    for (let i = 0; i < 20; i++) T();      /* each pause outlives the settle window */
  }
  if (!(Number(store.depth) > 0.2015))
    fail("twelve slow fine detents left depth at " + store.depth +
         " -- a reseed threw away the sub-wire remainder");
  else ok("slow fine detents accumulated to " + store.depth);

  /* ---- 5. a HELD STEP keeps the hand value ---------------------------- */
  /* A host whose sequencer holds a step routes the turn to that step lock.
   * What the module reports is then not what the hand is editing, so the
   * reseed stands down for as long as io.heldStep() says a step is held. */
  {
    const st2 = { curve: "A", amount: "0", depth: "0.2" };
    const w2 = [];
    let held = -1, t2 = 0;
    const c2 = C.createController({
      getParam: (k) => {
        const b = String(k).replace(/^[^:]+:/, "");
        if (b === "ui_hierarchy") return HIER;
        if (b === "chain_params") return CP;
        return b in st2 ? String(st2[b]) : "0";
      },
      setParam: (k, v) => { const b = String(k).replace(/^[^:]+:/, ""); st2[b] = v; w2.push([b, v]); },
      announce: () => {},
      now: () => t2 * 16,
      heldStep: () => held,
    });
    c2.load({ slot: 0, component: "synth" });
    const T2 = () => { t2++; c2.tick(); };
    for (let i = 0; i < 16; i++) T2();
    const s2 = (c2.page.keys || []).indexOf("amount");
    held = 3;
    for (let d = 0; d < 20; d++) { T2(); c2.onKnobTurn(s2, 1); T2(); }
    for (let i = 0; i < 24; i++) T2();
    const lock = Number(st2.amount);
    st2.amount = "0";                    /* the module reports something else */
    for (let i = 0; i < 40; i++) T2();
    w2.length = 0;
    c2.onKnobTurn(s2, 1); T2(); T2();
    const v = w2.filter(([k]) => k === "amount").map(([, x]) => Number(x))[0];
    if (!(lock > 0.05)) fail("held: the walk under the hold did not move: " + lock);
    else if (v === undefined) fail("held: the detent wrote nothing");
    else if (!(v > lock)) fail("held: under a held step the detent stepped from the reported 0, wrote " + v + " (lock was " + lock + ")");
    else ok("held step: the detent continued the lock " + lock + " -> " + v);
    /* ...and once released, the same situation reseeds (the control). */
    held = -1;
    st2.amount = "0";
    for (let i = 0; i < 40; i++) T2();
    w2.length = 0;
    c2.onKnobTurn(s2, 1); T2(); T2();
    const v2 = w2.filter(([k]) => k === "amount").map(([, x]) => Number(x))[0];
    if (!(v2 < 0.05)) fail("held control: after release the detent did not follow the reported 0, wrote " + v2);
    else ok("held control: after release the detent followed the reported value " + v2);
  }

  /* ---- 6. a module that ROUNDS its report does not stall a slow turn -- */
  {
    const rounding = (label, report, fine, max, n, lo, hi) => {
      const HR = JSON.stringify({ modes: null, levels: { root: { label: "S",
          knobs: ["amount", "b"], params: [{ key: "amount" }, { key: "b" }] } } });
      const CR = JSON.stringify([
        { key: "amount", name: "Amount", type: "float", min: 0, max: max },
        { key: "b", name: "B", type: "float", min: 0, max: 1 } ]);
      const sr = { amount: 0.5 * max, b: 0 };
      let tr = 0;
      const cr = C.createController({
        getParam: (k) => {
          const b = String(k).replace(/^[^:]+:/, "");
          if (b === "ui_hierarchy") return HR;
          if (b === "chain_params") return CR;
          return b in sr ? report(Number(sr[b])) : "0";
        },
        setParam: (k, v) => { sr[String(k).replace(/^[^:]+:/, "")] = v; },
        announce: () => {}, now: () => tr * 16,
      });
      cr.load({ slot: 0, component: "synth" });
      const TR = () => { tr++; cr.tick(); };
      for (let i = 0; i < 40; i++) TR();
      const ks = (cr.page.keys || []).indexOf("amount");
      for (let d = 0; d < n; d++) {
        cr.onKnobTurn(ks, 1, undefined, fine ? { fine: true } : undefined);
        for (let i = 0; i < 40; i++) TR();   /* every pause outlives the settle window */
      }
      const v = Number(sr.amount);
      if (!(v >= lo && v <= hi)) fail("rounding " + label + ": " + n + " slow detents from " + (0.5 * max) + " reached " + v + ", expected " + lo + ".." + hi);
      else ok("rounding " + label + ": " + n + " slow detents reached " + v);
    };
    rounding("%.2f, fine", (v) => v.toFixed(2), true, 1, 60, 0.525, 0.535);
    rounding("%.2f, coarse", (v) => v.toFixed(2), false, 1, 60, 0.79, 0.81);
    rounding("whole numbers, fine", (v) => String(Math.round(v)), true, 100, 60, 52.5, 53.5);
    rounding("whole numbers, coarse (not double speed)", (v) => String(Math.round(v)), false, 100, 30, 64, 66);
    rounding("7-bit steps, fine", (v) => (Math.round(v * 127) / 127).toFixed(4), true, 1, 60, 0.525, 0.54);
    rounding("CONTROL: %.3f, fine", (v) => v.toFixed(3), true, 1, 60, 0.525, 0.535);
  }

  /* ---- 7/8. a module that HOLDS the value on a coarse grid ------------- */
  {
    const held = (label, store, pause, n) => {
      const HR = JSON.stringify({ modes: null, levels: { root: { label: "S",
          knobs: ["amount", "b"], params: [{ key: "amount" }, { key: "b" }] } } });
      const CR = JSON.stringify([
        { key: "amount", name: "Amount", type: "float", min: 0, max: 1 },
        { key: "b", name: "B", type: "float", min: 0, max: 1 } ]);
      const sr = { amount: 0.5, b: 0 };
      const ws = [];
      let tr = 0;
      const cr = C.createController({
        getParam: (k) => {
          const b = String(k).replace(/^[^:]+:/, "");
          if (b === "ui_hierarchy") return HR;
          if (b === "chain_params") return CR;
          return b in sr ? Number(sr[b]).toFixed(4) : "0";
        },
        setParam: (k, v) => {
          const b = String(k).replace(/^[^:]+:/, "");
          if (b === "amount") { ws.push(Number(v)); sr.amount = store(Number(v)); } else sr[b] = v;
        },
        announce: () => {}, now: () => tr * 16,
      });
      cr.load({ slot: 0, component: "synth" });
      const TR = () => { tr++; cr.tick(); };
      for (let i = 0; i < 40; i++) TR();
      const ks = (cr.page.keys || []).indexOf("amount");
      for (let d = 0; d < n; d++) { cr.onKnobTurn(ks, 1); for (let i = 0; i < pause; i++) TR(); }
      for (let i = 0; i < 40; i++) TR();
      return { v: Number(sr.amount), ws };
    };
    /* 7. A slow turn (every pause outlives the settle window) walks a
     *    16/32/64-position param as far as a brisk one. Reseeding on the
     *    snap stalled it on the position it started from. */
    for (const steps of [16, 32, 64]) {
      const snap = (v) => Math.round(v * steps) / steps;
      const slow = held(steps + " positions, slow", snap, 40, 60).v;
      const brisk = held(steps + " positions, brisk", snap, 2, 60).v;
      if (!(slow > 0.75) || Math.abs(slow - brisk) > 1 / steps + 1e-9)
        fail("a slow turn on a " + steps + "-position param reached " + slow + ", a brisk one " + brisk);
      else ok("a slow turn on a " + steps + "-position param reached " + slow + " (brisk " + brisk + ")");
    }
    /* 8. A write the module answers by putting the value FAR away (a guard
     *    that sends anything past 0.6 back to 0.2) still reseeds: the next
     *    detent continues from 0.2, not from where the hand was. */
    const r = held("guard", (v) => (v > 0.6 ? 0.2 : v), 40, 30);
    const past = r.ws.findIndex((w) => w > 0.6);
    const next = past >= 0 ? r.ws[past + 1] : undefined;
    if (past < 0) fail("guard: the turn never crossed 0.6: " + JSON.stringify(r.ws));
    else if (!(next < 0.3)) fail("guard: after the module put the value back at 0.2 the next detent wrote " + next);
    else ok("guard: after the module put the value back at 0.2 the next detent wrote " + next);
  }

  if (failures) process.exitCode = 1;
  else console.error("ALL PASS");
}).catch((e) => { console.error("FAIL: " + (e && e.stack || e)); process.exit(1); });
'
