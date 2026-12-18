#!/usr/bin/env bash
set -euo pipefail

cd "$(dirname "$0")/../.."

# A SYNCED LFO RATE IS DRAWN AT THE SPEED IT PLAYS (upstream #562).
#
# A module LFO picture whose rate role is a division enum used to draw from
# the option INDEX -- a position in "16 bar".."1/32T", unrelated to the
# 0.1..20 Hz range a free rate spans -- so flipping the module's sync changed
# the picture for no reason the sound gave. At the nominal 120 BPM, 1/4 plays
# at 2 Hz and must draw exactly as 2 Hz does.
#
# Adapted from upstream: its params came from lfo_page.mjs (the host's own LFO
# page, not in this fork); a module declares the same two rates itself, so they
# are declared inline here.
#
# NO APOSTROPHES inside the node script: single-quoted bash string.

if ! command -v node >/dev/null 2>&1; then echo "FAIL: node required" >&2; exit 1; fi

node --input-type=module -e '
const R = process.cwd();
const { drawLfo } = await import(R + "/src/shared/param_pages/viz_draw.mjs");
const { buildMetaIndex } = await import(R + "/src/shared/param_pages/param_meta.mjs");

let fail = 0;
const bad = (m) => { console.log("FAIL: " + m); fail++; };

const DIVS = ["16 bar", "15 bar", "14 bar", "13 bar", "12 bar", "11 bar", "10 bar", "9 bar",
  "8 bar", "7 bar", "6 bar", "5 bar", "4 bar", "3 bar", "2 bar",
  "1/1", "1/1T", "1/2", "1/2T", "1/4", "1/4T", "1/8", "1/8T",
  "1/16", "1/16T", "1/32", "1/32T"];
const params = [
  { key: "lfo_shape", name: "Shape", type: "enum", options: ["Sine", "Triangle", "Saw", "Square"] },
  { key: "lfo_depth", name: "Depth", type: "float", min: 0, max: 1 },
  { key: "lfo_phase", name: "Phase", type: "float", min: 0, max: 1 },
  { key: "lfo_rate_hz", name: "Rate", type: "float", min: 0.1, max: 20, step: 0.1 },
  { key: "lfo_rate_div", name: "Rate", type: "enum", options: DIVS },
  { key: "lfo_rate_any", name: "Rate", type: "enum", options: ["Slow", "Medium", "Fast"] },
];
const mi = buildMetaIndex({ hierarchy: null, chainParams: params });
function draw(rateKey, rateVal) {
  const px = new Set();
  const put = (x, y) => px.add(Math.round(x) + "," + Math.round(y));
  const ctx = new Proxy({}, { get: (_, name) => (...a) => {
    if (name === "fillRect") { for (let i = 0; i < a[2]; i++) for (let j = 0; j < a[3]; j++) put(a[0] + i, a[1] + j); }
    else if (name === "drawLine" || name === "line") put(a[0], a[1]), put(a[2], a[3]);
    else if (typeof a[0] === "number" && typeof a[1] === "number") put(a[0], a[1]);
  } });
  const roles = { shape: "lfo_shape", depth: "lfo_depth", phase: "lfo_phase", rate: rateKey };
  const values = { lfo_shape: "0", lfo_depth: "1", lfo_phase: "0", [rateKey]: String(rateVal) };
  drawLfo(ctx, { x: 32, y: 34, w: 96, h: 14 }, roles, values, mi);
  return [...px].sort().join(" ");
}
const idx = (name) => DIVS.indexOf(name);
const quarter = draw("lfo_rate_div", idx("1/4"));
if (quarter !== draw("lfo_rate_hz", 2)) bad("a synced 1/4 does not draw as 2 Hz");
if (quarter === draw("lfo_rate_hz", 8)) bad("the comparison cannot tell 2 Hz from 8 Hz");
if (draw("lfo_rate_div", idx("1/16")) !== draw("lfo_rate_hz", 8)) bad("a synced 1/16 does not draw as 8 Hz");
/* An enum that is not a division keeps its index fraction, as before. */
if (draw("lfo_rate_any", 2) === draw("lfo_rate_any", 0)) bad("a non-division rate enum stopped moving the picture");

if (fail) process.exit(1);
console.log("PASS: a synced LFO rate draws at the rate it plays (1/4 = 2 Hz at 120 BPM)");
'
