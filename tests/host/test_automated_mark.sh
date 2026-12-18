#!/usr/bin/env bash
set -euo pipefail

cd "$(dirname "$0")/../.."

# A SEQUENCER LANE GETS ITS OWN MARK: io.isAutomated (upstream #541).
#
# Upstream: io.isAutomated(fullKey) -> boolean is asked on the same rotation
# stop as isModulated; a lane drives the same motion (pointer on :base, dot on
# :effective) and wears its own 2x2 at the top-right of the label, beside any
# tilde. drawAutomatedMark is exported, and a module importing it by name must
# link here.
#
# Adapted to this fork, which already had a lane mark: a host that answers
# isModulated with "auto" / "auto-off" gets the filled / empty CIRCLE in the
# tilde position and no :base read (dAVEBOx writes the lane value itself).
# isAutomated may answer the same two strings, and then means exactly that, so
# one fact draws one mark on every screen; a BOOLEAN keeps upstream meaning.
# And a controller whose io has no isAutomated asks setHostAutomation, which a
# host installs while a module that built its own controller is drawing.
#
# NO APOSTROPHES inside the node script: single-quoted bash string.

if ! command -v node >/dev/null 2>&1; then
  echo "FAIL: node is required" >&2
  exit 1
fi

node --input-type=module -e '
const PC = await import("./src/shared/param_pages/page_controller.mjs");
const { createController, LAYOUT_MOVY } = PC;
const RPM = await import("./src/shared/param_pages/render_page_movy.mjs");
const { drawLabelCell, drawAutomatedMark } = RPM;
const { createFramebuffer, drawContext } = await import("./tools/param-pages/harness.mjs");

let fails = 0;
const check = (c, m) => { if (!c) { console.log("FAIL: " + m); fails++; } };

const G = { x0: 0, cellW: 32 };
const LBL = 20;
function band(showValue, modulated, automated, label = "CUT", value = "0.42") {
  const fb = createFramebuffer();
  drawLabelCell(drawContext(fb), G, 0, LBL, label, value, showValue, showValue, modulated, automated);
  return fb;
}
function diff(a, b) {
  const out = [];
  for (let i = 0; i < a.pixels.length; i++)
    if (a.pixels[i] !== b.pixels[i]) out.push([i % a.width, (i / a.width) | 0, b.pixels[i]]);
  return out;
}
const isBlock = (d, on) => {
  if (d.length !== 4) return false;
  const xs = d.map((p) => p[0]), ys = d.map((p) => p[1]);
  const x0 = Math.min(...xs), y0 = Math.min(...ys);
  return d.every(([x, y, c]) => x - x0 < 2 && y - y0 < 2 && c === on);
};
const rightmostLit = (fb, rows) => {
  let r = -1;
  for (const y of rows) for (let x = 0; x < fb.width; x++) if (fb.pixels[y * fb.width + x]) r = Math.max(r, x);
  return r;
};

/* ---- 1. the export and the 2x2 ------------------------------------------- */
check(typeof drawAutomatedMark === "function", "drawAutomatedMark is not exported: a module importing it fails to load");
if (typeof drawAutomatedMark === "function") {
  const fb = createFramebuffer();
  drawAutomatedMark(drawContext(fb), 10, 10, 1);
  check(isBlock(diff(createFramebuffer(), fb), 1), "drawAutomatedMark must draw a lit 2x2 at x,y");
}
{
  const plain = band(false, false, false), auto = band(false, false, true);
  const d = diff(plain, auto);
  check(isBlock(d, 1), "an automated cell at rest must add exactly one lit 2x2, got " + JSON.stringify(d));
  if (d.length) {
    const x = Math.min(...d.map((p) => p[0])), y = Math.min(...d.map((p) => p[1]));
    check(y === LBL, "the mark must sit on the band top row");
    check(x > rightmostLit(plain, [LBL + 1, LBL + 2, LBL + 3, LBL + 4, LBL + 5]), "the mark must sit past the text");
  }
  const mod = band(false, true, false), both = band(false, true, true);
  check(isBlock(diff(mod, both), 1), "modulated + automated must be the tilde plus the 2x2");
  const held = band(true, false, false), heldAuto = band(true, false, true);
  check(isBlock(diff(held, heldAuto), 1), "on an inverted strip the mark must still be a lit 2x2 beside it");
  const fbA = createFramebuffer(), fbB = createFramebuffer();
  drawLabelCell(drawContext(fbA), G, 0, LBL, "CUT", "0.42", false, false, "auto");
  drawLabelCell(drawContext(fbB), G, 0, LBL, "CUT", "0.42", false, false, "auto", false);
  check(diff(fbA, fbB).length === 0, "automated=false must be the pre-existing drawing");
}

/* ---- 2. the controller ------------------------------------------------- */
const CP = [
  { key: "cutoff", name: "Cutoff", type: "float", min: 0, max: 1, step: 0.01 },
  { key: "res",    name: "Res",    type: "float", min: 0, max: 1, step: 0.01 },
];
const HIER = { modes: null, levels: { root: { label: "T",
  knobs: ["cutoff", "res"], params: CP.map((p) => ({ key: p.key })) } } };
function rig(io, slot = 0) {
  const reads = [];
  const store = { cutoff: "0.9", "cutoff:base": "0.2", "cutoff:effective": "0.9", res: "0.5" };
  const ctl = createController(Object.assign({
    getParam: (k) => {
      reads.push(k);
      const b = String(k).replace(/^[^:]+:/, "");
      if (b === "ui_hierarchy") return JSON.stringify(HIER);
      if (b === "chain_params") return JSON.stringify(CP);
      return b in store ? store[b] : "";
    },
    setParam: () => {}, announce: () => {},
  }, io));
  ctl.setLayout(LAYOUT_MOVY);
  ctl.load({ slot, prefix: "synth" });
  for (let i = 0; i < 40; i++) ctl.tick();
  const fb = createFramebuffer();
  ctl.render(drawContext(fb));
  return { ctl, reads, fb };
}
const none   = rig({ isModulated: () => false });
const lane   = rig({ isModulated: () => false, isAutomated: (k) => k === "synth:cutoff" });
const lfo    = rig({ isModulated: (k) => k === "synth:cutoff" });
const hostOn = rig({ isModulated: (k) => (k === "synth:cutoff" ? "auto" : false) });
const hostOff = rig({ isModulated: (k) => (k === "synth:cutoff" ? "auto-off" : false) });

/* upstream meaning for a boolean: motion from :base / :effective, own mark */
check(lane.reads.includes("synth:cutoff:base"), "a boolean lane must read its pointer from :base");
check(lane.reads.includes("synth:cutoff:effective"), "a boolean lane must read its riding dot from :effective");
check(typeof lane.ctl.isAutomatedCached === "function" && lane.ctl.isAutomatedCached("cutoff") && !lane.ctl.isModulatedCached("cutoff"),
      "the lane must be cached as automated and NOT as modulated");
check(!lane.reads.includes("synth:res:base"), "a key nobody drives must not pay the :base read");
check(diff(lane.fb, lfo.fb).length > 0, "a lane and an LFO rendered identically");
check(diff(lane.fb, none.fb).length > 0, "an automated cell rendered like an idle one");

/* the strings mean the host circle, from either hook, with no :base read */
const viaAuto = rig({ isModulated: () => false, isAutomated: (k) => (k === "synth:cutoff" ? "auto" : false) });
const viaAutoOff = rig({ isModulated: () => false, isAutomated: (k) => (k === "synth:cutoff" ? "auto-off" : false) });
check(diff(viaAuto.fb, hostOn.fb).length === 0, "isAutomated \"auto\" must draw what isModulated \"auto\" draws (the filled circle)");
check(diff(viaAutoOff.fb, hostOff.fb).length === 0, "isAutomated \"auto-off\" must draw the empty circle");
check(diff(viaAuto.fb, none.fb).length > 0, "control: the circle is visible");
check(!viaAuto.reads.includes("synth:cutoff:base"), "a host lane (string) must not pay a :base read nothing serves");

/* ONE fact, ONE mark: both hooks answering for the same lane never double-draw */
const twice = rig({ isModulated: (k) => (k === "synth:cutoff" ? "auto" : false),
                    isAutomated: (k) => (k === "synth:cutoff" ? "auto" : false) });
check(diff(twice.fb, hostOn.fb).length === 0, "isModulated and isAutomated both answering auto drew more than one mark");
/* an LFO under a host lane: the lane circle, as the host editor draws it */
const lfoAndHost = rig({ isModulated: (k) => k === "synth:cutoff", isAutomated: (k) => (k === "synth:cutoff" ? "auto" : false) });
check(diff(lfoAndHost.fb, hostOn.fb).length === 0, "a host lane over a modulated key must wear the one circle");

/* ---- 3. a controller with no hook asks the host ------------------------ */
check(typeof PC.setHostAutomation === "function", "setHostAutomation is not exported");
if (typeof PC.setHostAutomation === "function") {
  const asked = [];
  const prev = PC.setHostAutomation((k) => { asked.push(k); return k === "synth:cutoff" ? "auto" : false; });
  const hosted = rig({ isModulated: () => false });
  check(asked.includes("synth:cutoff"), "a controller with no isAutomated never asked the host");
  check(diff(hosted.fb, hostOn.fb).length === 0, "the host answer must draw the host circle");
  /* its own hook wins over the host */
  const own = rig({ isModulated: () => false, isAutomated: () => false });
  check(diff(own.fb, none.fb).length === 0, "a controller with its own isAutomated must not be overruled by the host");
  PC.setHostAutomation(prev);
  const after = rig({ isModulated: () => false });
  check(diff(after.fb, none.fb).length === 0, "with the host source removed, nothing is marked");
}

/* No hook, no host: the old controller, pixel for pixel. */
const old = rig({});
const old2 = rig({ isModulated: () => false });
check(diff(old.fb, old2.fb).length === 0, "an io without isAutomated must draw exactly as before");

if (fails) { console.log(fails + " failure(s)"); process.exit(1); }
console.log("PASS: io.isAutomated: upstream 2x2 + motion for a boolean, the host circle for auto/auto-off, one mark per fact, host source when the io has none");
'
