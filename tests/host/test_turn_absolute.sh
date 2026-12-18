#!/usr/bin/env bash
set -euo pipefail

cd "$(dirname "$0")/../.."

# A TWO-OPTION ENUM MAY DECLARE turn: "absolute" (upstream #543).
#
# Upstream's default for a boxed two-way is a TOGGLE, and the declaration opts
# one param into the switch's rule: clockwise lands on the second option and
# stays there, counter-clockwise on the first. This host's engine already
# turns EVERY two-way that way (four detents, by direction, no latch -- see
# test_two_way_knob_direction.sh), so a declaring module gets what it asked
# for with no branch of its own. This pins that it keeps getting it: the
# declared rule, and that declaring it changes nothing against the default.
#
# Adapted from upstream tests/host/test_turn_absolute.sh: its "the default
# still toggles" half is the one rule this host deliberately does not share.
#
# NO APOSTROPHES inside the node script: single-quoted bash string.

if ! command -v node >/dev/null 2>&1; then
  echo "FAIL: node is required for the turn:absolute test" >&2
  exit 1
fi

node --input-type=module -e '
import { knobInit, knobStep } from "./src/shared/knob_engine.mjs";

let fail = 0;
const bad = (m) => { console.log("FAIL: " + m); fail++; };

const choice = { type: "enum", kind: "enum", options: ["Chromatic", "In Key"], min: 0, max: 1, step: 1 };
const declared = { ...choice, turn: "absolute" };

/* A gesture is four detents one way, spaced like a hand turning. */
const gesture = (st, meta, dir, t0) => { let v; for (let i = 0; i < 4; i++) v = knobStep(st, meta, dir, t0 + i * 40); return v; };

/* DECLARED: direction decides, and a continued turn stays put. */
let st = knobInit(0);
let v = 0;
for (let g = 0; g < 4; g++) v = gesture(st, declared, 1, 1000 + g * 1000);
if (v !== 1) bad("turn:absolute clockwise landed on " + v + ", want 1");
for (let g = 0; g < 4; g++) v = gesture(st, declared, -1, 9000 + g * 1000);
if (v !== 0) bad("turn:absolute counter-clockwise landed on " + v + ", want 0");
/* A reversal inside one hand: turning back undoes it. */
st = knobInit(1);
v = gesture(st, declared, -1, 1000);
if (v !== 0) bad("turn:absolute ignored a counter-clockwise turn from 1");

/* Not on a brush: three detents leave it, the fourth switches it. */
st = knobInit(0);
for (let i = 0; i < 3; i++) v = knobStep(st, declared, 1, 1000 + i * 40);
if (v !== 0) bad("turn:absolute switched before four detents");
v = knobStep(st, declared, 1, 1200);
if (v !== 1) bad("turn:absolute did not switch on the fourth detent");

/* A two-value INT declares it too (a 0..1 int never enters the enum path):
 * it still lands by direction and stays, never creeping past 1. */
{
  const flag = { type: "int", min: 0, max: 1, step: 1, turn: "absolute" };
  const s2 = knobInit(0);
  let w = 0;
  for (let g = 0; g < 3; g++) w = gesture(s2, flag, 1, 1000 + g * 1000);
  if (w !== 1) bad("a declared 0..1 int clockwise landed on " + w + ", want 1");
  w = gesture(s2, flag, -1, 9000);
  if (w !== 0) bad("a declared 0..1 int counter-clockwise landed on " + w + ", want 0");
  const s3 = knobInit(0);
  for (let i = 0; i < 3; i++) w = knobStep(s3, flag, 1, 1000 + i * 40);
  if (w !== 0) bad("a declared 0..1 int switched before four detents");
}

/* THE DECLARATION IS WHAT THIS ENGINE ALREADY DOES: undeclared lands on the
 * same values, detent for detent, in every direction sequence. */
for (const seq of [[1, 1, 1, 1, 1, 1, 1, 1], [1, 1, 1, 1, -1, -1, -1, -1], [-1, 1, -1, 1, 1, 1, 1, 1]]) {
  for (const from of [0, 1]) {
    const a = knobInit(from), b = knobInit(from);
    let t = 1000;
    for (const d of seq) {
      t += 40;
      const va = knobStep(a, choice, d, t), vb = knobStep(b, declared, d, t);
      if (va !== vb) { bad("declared and undeclared parted at " + JSON.stringify(seq) + " from " + from); break; }
    }
  }
}

/* A TRIGGER is not a two-way, declared or not: the declaration must not move
 * it off whatever path an undeclared trigger takes. */
{
  const trig = { ...choice, writeOnly: true };
  const a = knobInit(0), b = knobInit(0);
  for (let i = 0; i < 8; i++) {
    if (knobStep(a, trig, 1, 1000 + i * 40) !== knobStep(b, { ...trig, turn: "absolute" }, 1, 1000 + i * 40))
      { bad("turn:absolute changed how a trigger turns"); break; }
  }
}

if (fail) process.exit(1);
console.log("PASS: turn:absolute steps by direction, and on this engine that is the default too");
'
