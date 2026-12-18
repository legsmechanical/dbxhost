#!/usr/bin/env bash
set -euo pipefail

cd "$(dirname "$0")/../.."

# A "Head: Tail" VALUE GIVES UP ITS HEAD FIRST -- render_page.fitHeadTail.
#
# Exported by Schwung's param_pages (upstream #562), so a module that builds
# its own screen from the library can import it; a missing named export would
# fail that module's whole UI at link time. Measured through the ctx that
# draws it, never counted in characters.
#
# Adapted from upstream: its enum-list half (`shortenHead` on the LFO-target
# picker) is a host LFO screen this fork does not carry.
#
# NO APOSTROPHES inside the node script: single-quoted bash string.

if ! command -v node >/dev/null 2>&1; then echo "FAIL: node required" >&2; exit 1; fi

node --input-type=module -e '
const R = process.cwd();
const { fitHeadTail } = await import(R + "/src/shared/param_pages/render_page.mjs");

let fail = 0;
const bad = (m) => { console.log("FAIL: " + m); fail++; };
const narrow = { textWidth: (t) => String(t).length * 4 };
const wide = { textWidth: (t) => String(t).length * 6 };
const LONG = "Grand Piano Layered: Cutoff";

if (fitHeadTail(narrow, LONG, 200) !== LONG) bad("text that fits must be untouched");
const n = fitHeadTail(narrow, LONG, 64);
if (!/: Cutoff$/.test(n) || narrow.textWidth(n) > 64) bad("the param must survive, got " + n);
const w = fitHeadTail(wide, LONG, 64);
if (!/: Cutoff$/.test(w) || wide.textWidth(w) > 64) bad("measured per ctx: wide face got " + w);
if (n === w) bad("the two faces should fit different amounts of head");
if (fitHeadTail(narrow, "Cutoff Frequency", 40) !== "Cutoff Fre")
  bad("no separator: ordinary cut, got " + fitHeadTail(narrow, "Cutoff Frequency", 40));
if (fitHeadTail(narrow, "Head: Resonance", 24) !== fitHeadTail(narrow, "Resonance", 24))
  bad("a tail that cannot fit alone is cut like any text");

if (fail) process.exit(1);
console.log("PASS: a Head: Tail value keeps its tail, measured per face");
'
