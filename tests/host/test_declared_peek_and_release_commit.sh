#!/usr/bin/env bash
set -euo pipefail

cd "$(dirname "$0")/../.."

# TWO DECLARATIONS A CONTRACT CAN MAKE ABOUT ONE ENUM, both inert when absent.
#
# `peek: false` -- this enum never raises the peek. The square already says
# everything for a short two-way ("UNI"/"BI", "FRE"/"SYN"), and the panel on
# every flip covers the page to show the one other word. allowEnumPeek is the
# HOST asking the same question; this one travels with the contract.
#
# `commit: "release"` -- the cell and the peek follow the knob, the WRITE waits
# for the hand to let go. An LFO target is the case: written per detent, a
# scroll from one routing to another drives every parameter in between. The
# release flushes it; with no release seen (a turn the cap sensor missed) it
# lands after RELEASE_COMMIT_IDLE_MS of stillness, never on the first detent.
# While it waits, the read rotation must not put the old device value back.
#
# The EDIT REPORT (io.onParamEdit, what a recorder writes down) follows the
# write, not the knob: one report, made just before the one write, carrying
# the value the turn started from. A recording of every option passed would
# replay exactly what the module asked never to hear. While a step is held
# each turn still reports at once (a step holds one value; the last wins).
#
# NO APOSTROPHES inside the node script: single-quoted bash string.

if ! command -v node >/dev/null 2>&1; then
  echo "FAIL: node is required" >&2
  exit 1
fi

node --input-type=module -e '
import { createController, RELEASE_COMMIT_IDLE_MS, AFTER_WRITE_HOLD_MS } from "./src/shared/param_pages/page_controller.mjs";

let fail = 0;
const bad = (m) => { console.log("FAIL: " + m); fail++; };

const OPTS = ["None", "A", "B", "C", "D", "E", "F", "G"];
function rig(extra) {
  const CHAIN = [
    Object.assign({ key: "tgt", name: "Targ", type: "enum", options: OPTS }, extra.tgt || {}),
    Object.assign({ key: "mode", name: "Mode", type: "enum", options: ["Unipolar", "Bipolar"] },
                  extra.mode || {}),
  ];
  const HIER = { modes: null, levels: { root: { label: "T", knobs: ["tgt", "mode"],
    params: CHAIN.map((p) => ({ key: p.key })) } } };
  const state = { clock: 1000, store: { tgt: "0", mode: "0" }, writes: [], step: -1, lag: 0, queue: [] };
  const io = {
    getParam: (k) => {
      const b = String(k).replace(/^[^:]+:/, "");
      if (b === "ui_hierarchy") return JSON.stringify(HIER);
      if (b === "chain_params") return JSON.stringify(CHAIN);
      return b in state.store ? state.store[b] : "";
    },
    setParam: (k, v) => {
      const b = String(k).replace(/^[^:]+:/, "");
      state.writes.push(b + "=" + v);
      if (state.lag) state.queue.push({ b, v: String(v), in: state.lag });
      else state.store[b] = String(v);
    },
    announce: () => {},
    now: () => state.clock,
    onParamEdit: (k, wire, prev) => {
      const b = String(k).replace(/^[^:]+:/, "");
      state.writes.push("edit:" + b + "=" + wire + "<" + prev);
    },
    heldStep: () => state.step,
  };
  const ctl = createController(io);
  ctl.load({ prefix: "synth" });
  for (let i = 0; i < 12; i++) ctl.tick();
  state.slot = (k) => (ctl.page.keys || []).indexOf(k);
  return { ctl, state };
}
const turn = (r, key, n) => {
  for (let i = 0; i < n; i++) { r.state.clock += 40; r.ctl.onKnobTurn(r.state.slot(key), 1, r.state.clock); }
};
const tgtWrites = (r) => r.state.writes.filter((w) => w.startsWith("tgt="));
const tgtEdits = (r) => r.state.writes.filter((w) => w.startsWith("edit:tgt="));
const tgtLog = (r) => r.state.writes.filter((w) => w.startsWith("tgt=") || w.startsWith("edit:tgt="));

/* ---- peek: false --------------------------------------------------------- */
{
  /* Mode is a two-way the square can show; the control is the same enum
   * undeclared. Four options on the target so the two-way flip is not what
   * declines it. */
  const plain = rig({ mode: { options: ["Uni", "Bi", "Mid", "Neg"] } });
  turn(plain, "mode", 6);
  if (!plain.ctl.enumPeek()) bad("an undeclared enum stopped raising the peek");
  const quiet = rig({ mode: { options: ["Uni", "Bi", "Mid", "Neg"], peek: false } });
  turn(quiet, "mode", 6);
  if (quiet.ctl.enumPeek()) bad("peek:false still raised the peek");
}

/* ---- commit: release ----------------------------------------------------- */
{
  /* Control: undeclared, the turn writes as it goes. */
  const plain = rig({});
  plain.ctl.onKnobTouch(plain.state.slot("tgt"), true);
  turn(plain, "tgt", 16);
  plain.ctl.tick();
  if (tgtWrites(plain).length < 2) bad("an undeclared enum stopped writing per detent: " + tgtWrites(plain));
  if (tgtEdits(plain).length < 8) bad("an undeclared enum stopped reporting every edit: " + tgtEdits(plain));

  const r = rig({ tgt: { commit: "release" } });
  const slot = r.state.slot("tgt");
  r.ctl.onKnobTouch(slot, true);
  turn(r, "tgt", 16);
  const shown = r.ctl.enumPeek();
  if (!shown || shown.index < 1) bad("the peek did not follow the turn while the write waited");
  for (let i = 0; i < 20; i++) { r.state.clock += 100; r.ctl.tick(); }
  if (tgtWrites(r).length) bad("a release-committed key wrote while held: " + tgtWrites(r));
  if (tgtEdits(r).length) bad("a release-committed key reported edits while held: " + tgtEdits(r));
  /* The rotation must not undo the turn from the device, which still says 0. */
  if (!r.ctl.state || !r.ctl.state.values) bad("the test cannot see the cell value");
  else if (r.ctl.state.values.tgt === "0") bad("the read rotation put the old value back mid-turn");
  r.ctl.onKnobTouch(slot, false);
  const w = tgtWrites(r);
  if (w.length !== 1) bad("the release should write exactly once, got " + JSON.stringify(w));
  else if (w[0] === "tgt=0") bad("the release wrote the old value");
  /* ONE report, right before the write, from where the turn began. */
  const log = tgtLog(r);
  if (log.length !== 2 || log[0] !== "edit:" + w[0] + "<0" || log[1] !== w[0])
    bad("the release should report once, then write: " + JSON.stringify(log));

  /* No release ever seen: the idle backstop lands it, and not before. */
  const n = rig({ tgt: { commit: "release" } });
  turn(n, "tgt", 8);
  n.state.clock += RELEASE_COMMIT_IDLE_MS - 200; n.ctl.tick();
  if (tgtWrites(n).length) bad("the backstop fired before RELEASE_COMMIT_IDLE_MS");
  n.state.clock += 400; n.ctl.tick();
  if (tgtWrites(n).length !== 1) bad("with no release the value never landed: " + tgtWrites(n));
  if (tgtEdits(n).length !== 1) bad("the backstop write was not reported once: " + JSON.stringify(tgtLog(n)));

  /* A step held: each turn reports at once (the step keeps the last one). */
  const h = rig({ tgt: { commit: "release" } });
  h.state.step = 3;
  h.ctl.onKnobTouch(h.state.slot("tgt"), true);
  turn(h, "tgt", 16);
  if (tgtEdits(h).length < 8) bad("with a step held the turn stopped reporting: " + tgtEdits(h));
  h.ctl.onKnobTouch(h.state.slot("tgt"), false);
  if (tgtWrites(h).length !== 1) bad("with a step held the write stopped waiting for release: " + tgtWrites(h));

  /* The step lifted BEFORE the knob: the waiting write was the lock, and the
   * recorder already has it. Written now it would land as the parameter s own
   * value, so nothing is written, and the next turn starts from the device. */
  const l = rig({ tgt: { commit: "release" } });
  l.state.step = 3;
  l.ctl.onKnobTouch(l.state.slot("tgt"), true);
  turn(l, "tgt", 16);
  const lockEdits = tgtEdits(l).length;
  l.state.step = -1;
  l.ctl.onKnobTouch(l.state.slot("tgt"), false);
  for (let i = 0; i < 20; i++) { l.state.clock += 100; l.ctl.tick(); }
  if (tgtWrites(l).length) bad("a lock turned under a step was written as the base once the step lifted: " + tgtWrites(l));
  if (tgtEdits(l).length !== lockEdits) bad("the lifted lock reported again as a base edit: " + JSON.stringify(tgtLog(l)));
  l.ctl.onKnobTouch(l.state.slot("tgt"), true);
  turn(l, "tgt", 4);
  l.ctl.onKnobTouch(l.state.slot("tgt"), false);
  const after = tgtWrites(l);
  if (after.length !== 1 || after[0] !== "tgt=1")
    bad("the turn after a lifted lock did not start from the device value 0: " + JSON.stringify(after));

  /* The module takes a write some time after it is sent (on its next
   * render, or later). The turn itself is covered by the settle window, but
   * its write goes out at the release or after RELEASE_COMMIT_IDLE_MS of
   * stillness, past that window: the next read put the old value back on the
   * cell until the module caught up, and the knob could reseed from it. A
   * settle window counted in ticks is not enough on its own -- the length of a tick
   * on the device depends on the reads it waits for -- so the second pair
   * takes the write 300 ms late, well past 9 ticks. */
  const CASES = [
    { how: "release", lag: 4, dt: 50 }, { how: "idle", lag: 4, dt: 50 },
    { how: "release", lag: 15, dt: 20 }, { how: "idle", lag: 15, dt: 20 },
  ];
  for (const c of CASES) {
    const tag = c.how + " (taken " + c.lag * c.dt + " ms late)";
    const m = rig({ tgt: { commit: "release" } });
    m.state.lag = c.lag;
    const ms = m.state.slot("tgt");
    const lagTick = () => {
      for (const q of m.state.queue) if (--q.in === 0) m.state.store[q.b] = q.v;
      m.state.queue = m.state.queue.filter((q) => q.in > 0);
      m.ctl.tick();
    };
    if (c.how === "release") m.ctl.onKnobTouch(ms, true);
    turn(m, "tgt", 16);
    for (let i = 0; i < 12; i++) { m.state.clock += c.dt; lagTick(); }
    if (c.how === "release") m.ctl.onKnobTouch(ms, false);
    else { m.state.clock += RELEASE_COMMIT_IDLE_MS; lagTick(); }
    const first = tgtWrites(m);
    const want = first.length === 1 ? first[0].slice(4) : "";
    if (first.length !== 1 || want === "0") bad(tag + ": the setup did not write a new value once: " + first);
    const seen = [];
    for (let i = 0; i < 2 * c.lag + 12; i++) { m.state.clock += c.dt; lagTick(); seen.push(m.ctl.state.values.tgt); }
    if (m.state.store.tgt !== want) bad(tag + ": the module never took the write: " + m.state.store.tgt);
    if (seen.some((v) => v !== want))
      bad(tag + ": a module slow to take the write " + want + " showed the old value after it: " + seen.join(","));
    m.ctl.onKnobTouch(ms, true);
    turn(m, "tgt", 16);
    m.ctl.onKnobTouch(ms, false);
    const last = tgtWrites(m).slice(-1)[0].slice(4);
    if (!(Number(last) > Number(want))) bad(tag + ": the next turn did not continue from " + want + ": wrote " + last);
  }

  /* ...but a module that does NOT take the value -- it holds another one -- is
   * shown as it is once the hold runs out, not held on the written value. */
  {
    const r = rig({ tgt: { commit: "release" } });
    r.ctl.onKnobTouch(r.state.slot("tgt"), true);
    turn(r, "tgt", 16);
    r.state.lag = 0;
    r.ctl.onKnobTouch(r.state.slot("tgt"), false);
    const w = tgtWrites(r);
    const want = w.length ? w[w.length - 1].slice(4) : "";
    r.state.store.tgt = "0";             /* the module refused it */
    const early = [], late = [];
    const t0 = r.state.clock;
    for (let i = 0; i < 40; i++) {
      r.state.clock += 20; r.ctl.tick();
      (r.state.clock - t0 < AFTER_WRITE_HOLD_MS ? early : late).push(r.ctl.state.values.tgt);
    }
    if (!want || want === "0") bad("refused: the setup did not write a new value: " + w);
    if (early.some((v) => v !== want)) bad("refused: the written value " + want + " was not held while the module might still take it: " + early.join(","));
    if (late[late.length - 1] !== "0") bad("refused: the value the module holds (0) never came back once the hold ran out: " + late.join(","));
  }

  /* ...and once a read HAS answered the write, the hold is over: a change the
   * module makes next (an LFO, a recall) shows at once, not half a second on. */
  {
    const r = rig({ tgt: { commit: "release" } });
    r.ctl.onKnobTouch(r.state.slot("tgt"), true);
    turn(r, "tgt", 16);
    r.ctl.onKnobTouch(r.state.slot("tgt"), false);
    const t0 = r.state.clock;
    for (let i = 0; i < 15; i++) { r.state.clock += 10; r.ctl.tick(); }
    r.state.store.tgt = "0";
    let shown = -1;
    for (let i = 0; i < 25; i++) {
      r.state.clock += 10; r.ctl.tick();
      if (shown < 0 && r.ctl.state.values.tgt === "0") shown = r.state.clock - t0;
    }
    if (shown < 0 || shown >= AFTER_WRITE_HOLD_MS)
      bad("answered: a change after the module took the write was held back: shown at " + shown + " ms");
  }

  /* Same, with no release seen: the idle backstop must not write it either. */
  const b = rig({ tgt: { commit: "release" } });
  b.state.step = 3;
  turn(b, "tgt", 16);
  b.state.step = -1;
  for (let i = 0; i < 20; i++) { b.state.clock += 100; b.ctl.tick(); }
  if (tgtWrites(b).length) bad("the backstop wrote a lifted lock as the base: " + tgtWrites(b));
}

if (fail) process.exit(1);
console.log("PASS: peek:false declines the peek; commit:release writes and reports once, where the hand stops");
'
